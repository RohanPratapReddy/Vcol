"""Nothing in Vcol may run what a file says (SPEC 19.23). This looks for the ways it could: names in the sources of the library, the ports and the Python package,
and names that the compiled library asks the system for.   forbidden.py [OBJECT_FILE...]"""
import io
import os
import re
import subprocess
import sys
import tokenize

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.dirname(HERE)
REPO = os.path.dirname(os.path.dirname(SRC))
CALL = r"(?<![\w.>])(?:%s)\s*\("
C = re.compile(CALL % r"system|popen|_popen|exec[lv]p?e?|execveat|fexecve|v?fork|posix_spawnp?|mprotect|dlmopen|WinExec|ShellExecute\w*|CreateProcess\w*|VirtualProtect\w*|_w?spawn\w+|_w?exec[lv]\w*"
               + r"|\bPROT_EXEC\b|\bPAGE_EXECUTE\w*|\bMAP_JIT\b|\bPy_(?:CompileString|Eval)\w*|\bPyEval_EvalCode\w*|\bPyRun_\w+|\bPyMarshal_\w+|\bPy(?:Unstable_)?Code_New\w*|\bPyFunction_New\w*|\bPyImport_ExecCode\w*")
PYTHON = {"eval", "exec", "compile", "__import__", "marshal", "pickle", "cPickle", "cloudpickle", "dill", "jsonpickle", "shelve", "CodeType", "FunctionType", "LambdaType", "import_module", "run_module", "run_path", "runpy",
          "exec_module", "subprocess", "os.system", "popen", "execv", "execve", "spawnv", "fork"}
OTHER = {".rs": re.compile(r"\bprocess::Command\b|\bCommand::new\b|\blibc::(?:exec\w+|fork|system|popen|posix_spawn\w*|mprotect)\b"), ".go": re.compile(r'"os/exec"|"plugin"|\bsyscall\.(?:Exec|ForkExec|Mprotect)\b'),
         ".java": re.compile(r"\bProcessBuilder\b|\bRuntime\.getRuntime\(\)\.exec|\bdefineClass\b|\bObjectInputStream\b"), ".js": re.compile(r"\bchild_process\b|(?<![\w.])eval\s*\(|\bnew\s+Function\b|require\(['\"]vm['\"]\)")}
# exact places that may, with the reason
MAY = {("backend", "docker.c"): "a program of its own, no part of the library: starts the program vcol in a container", ("crates", "build.rs"): "compiles the library when the crate is built", ("sdks", "setup.py"): "builds the package", ("sdks", "libzstd.py"): "builds zstd for wheels"}
# exact names in exact files: the locked process that unpacks files from others (SPEC-SAFE) is the program vcol itself, which the caller names; the other is what its filter forbids
# and vcol app opens the browser with the address it has just made (the user, 2026-12-28: the ban is on running what is stored in a file). That is in the program, not in the library
# add-ons (the user, 2026-12-29): decoders that the owner of the account has registered by hand, never anything that a file names. The port in Rust starts only the program vcol; that one sets the locks
# and becomes the add-on. launch.c is in the program too, not in the library
# mounting (the user, 2026-12-29): fuse.c starts fusermount3, nfs.c starts mount_nfs and umount of macOS. Always from fixed paths of the system, never what a file names
MAY_NAME = {("box.c", "posix_spawn"), ("box.c", "PROT_EXEC"), ("browse.c", "posix_spawnp"), ("browse.c", "ShellExecuteExW"), ("browse.c", "CreateProcessW"),      # the browser, or vcol-desktop beside this program
           
            ("process.rs", "Command::new"), ("launch.c", "execve"), ("launch.c", "fork"), ("launch.c", "CreateProcessW"),
            ("fuse.c", "posix_spawn"), ("nfs.c", "posix_spawn"),
            ("tui.c", "execvp"), ("tui.c", "_wspawnvp"),                        # vcol tui (the user, 2026-12-29) becomes the program vcol-tui beside vcol or in PATH; a file names nothing of it. In the program, not in the library
            ("term.c", "posix_spawn"), ("term.c", "CreateProcessW"),        # the terminal of a page: only this program itself with "tui"
            ("extern.c", "posix_spawn"), ("extern.c", "CreateProcessW"),        # LibreOffice, ffmpeg and git of the user, only after they were switched on
            ("work.c", "execve"), ("work.c", "fork"), ("work.c", "CreateProcessW"),      # compilers of the user (the user, 2026-12-31): only linked ones, only for a folder that the user has said yes to, locked in. In the program, not in the library
            ("linker.c", "posix_spawnp"), ("linker.c", "ShellExecuteW"),        # "open with": a program that the user picks from the list of this computer; never one that a file names, and never a file that runs itself
            ("host.py", "import_module")}        # the host of vcol addon attach loads the library that the user attached, by its file name, in the add-on's own locked process; never in Vcol, never code from a file of data
MAY_ASK = {"posix_spawn", "posix_spawnp"}                                               # so the library asks the system for it; the sources above say that nobody else does
SYMBOLS = {"system", "popen", "execl", "execlp", "execle", "execv", "execvp", "execve", "execvpe", "execveat", "fexecve", "fork", "vfork", "posix_spawn", "posix_spawnp", "mprotect", "dlmopen", "pkey_mprotect",
           "PyMarshal_ReadObjectFromString", "PyEval_EvalCode", "Py_CompileString", "PyRun_StringFlags", "PyCode_New", "PyUnstable_Code_New", "PyFunction_New", "PyImport_ExecCodeModule"}


def without_text(s):
    """C, Rust, Go, Java, JavaScript without comments (their lines stay); the texts stay, a name in one can matter"""
    return re.sub(r'"(?:\\.|[^"\\\n])*"|//[^\n]*|/\*.*?\*/', lambda m: m.group(0) if m.group(0)[0] == '"' else "\n" * m.group(0).count("\n"), s, flags=re.S)


def main():
    found, files = [], 0
    for top in (os.path.join(SRC, "backend"), os.path.join(REPO, "sdks"), os.path.join(REPO, "crates")):
        for folder, inside, names in os.walk(top):
            inside[:] = [d for d in inside if d not in ("target", "node_modules", "__pycache__", "tests", "test", "fuzz", "examples", "benches")]
            for name in names:
                kind = os.path.splitext(name)[1]
                if (os.path.basename(top), name) in MAY or kind not in (".c", ".h", ".py", *OTHER):
                    continue
                path = os.path.join(folder, name)
                with open(path, encoding="utf-8") as f:
                    text = f.read()
                files += 1
                if kind == ".py":
                    was = ""
                    for t in tokenize.generate_tokens(io.StringIO(text).readline):
                        if t.type == tokenize.NAME and t.string in PYTHON and not (was == "." and t.string in ("compile", "eval")) and (name, t.string) not in MAY_NAME:      # re.compile, DataFrame.eval
                            found.append((path, t.start[0], t.string))
                        was = t.string
                    continue
                text = without_text(text)
                for m in (C if kind in (".c", ".h") else OTHER[kind]).finditer(text):
                    if (name, m.group(0).strip(" (")) in MAY_NAME:
                        continue
                    if kind not in (".c", ".h") or text[max(0, m.start() - 1)] not in '"':
                        found.append((path, text.count("\n", 0, m.start()) + 1, m.group(0)))
    for path in sys.argv[1:]:
        for line in subprocess.run(["nm", "-u", path], check=True, capture_output=True, text=True).stdout.splitlines():
            name = line.split()[-1].split("@")[0]
            if name in SYMBOLS - MAY_ASK:
                found.append((path, 0, "asks for " + name))
    for path, line, what in found:
        print("%s:%d: %s" % (os.path.relpath(path, REPO), line, what))
    print("forbidden names: %d files, %d object files, %d found" % (files, len(sys.argv) - 1, len(found)))
    return bool(found) or files < 100


if __name__ == "__main__":
    sys.exit(main())
