"""Nothing in Vcol may run what a file says (SPEC 19.23). This looks for the ways it could: names in the sources of the library, the ports and the Python package,
and names that the compiled library asks the system for. Which names, and who may use one and why, stands in _safe/addons/lists/denylist.json and allowlist.json.   forbidden.py [OBJECT_FILE...]"""
import io
import json
import os
import re
import subprocess
import sys
import tokenize

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.dirname(HERE)
REPO = os.path.dirname(os.path.dirname(SRC))
LISTS = os.path.join(SRC, "backend", "_safe", "addons", "lists")
KINDS = {".c": "c", ".h": "c", ".hpp": "c", ".cpp": "c", ".py": "python", ".rs": "rust", ".go": "go", ".java": "java", ".kt": "java", ".js": "javascript", ".mjs": "javascript", ".ts": "javascript", ".rb": "ruby"}


def one(name):
    """a name of denylist.json as a pattern: * stands for the rest of a word"""
    return re.escape(name).replace(r"\*", r"\w*")


def load():
    """What is forbidden, and what may: denylist.json and allowlist.json as Vcol comes with them ("code"). Never the lists of this computer's user"""
    with open(os.path.join(LISTS, "denylist.json"), encoding="utf-8") as f:
        deny = {e["language"]: e for e in json.load(f)["code"]}
    with open(os.path.join(LISTS, "allowlist.json"), encoding="utf-8") as f:
        allow = json.load(f)["code"]
    symbols = set(deny.pop("symbols of the compiled library")["words"])
    find = {}
    for language, e in deny.items():
        parts = [r"(?<![\w.>])(?:%s)\s*\(" % "|".join(map(one, e["calls"]))] if e.get("calls") else []
        parts += [(r"\b" if w[0].isalnum() or w[0] == "_" else "") + one(w) + (r"\b" if w[-1].isalnum() or w[-1] == "_" else "") for w in e.get("words", [])]
        find[language] = re.compile("|".join(parts))
    assert set(find) == set(KINDS.values()) and all(e.get("note") for e in allow), "denylist.json lacks a language, or an entry of allowlist.json its reason"
    return find, set(deny["python"]["words"]), symbols, {(e["file"], e["name"]) for e in allow}


FIND, PYTHON, SYMBOLS, MAY = load()


def without_text(s):
    """C, Rust, Go, Java, JavaScript without comments (their lines stay); the texts stay, a name in one can matter"""
    return re.sub(r'"(?:\\.|[^"\\\n])*"|//[^\n]*|/\*.*?\*/', lambda m: m.group(0) if m.group(0)[0] == '"' else "\n" * m.group(0).count("\n"), s, flags=re.S)


def without_hashes(s):
    """Ruby without the lines and ends that are comments"""
    return re.sub(r"(?m)(^|\s)#(?!\{).*$", r"\1", s)


def main():
    found, files, used = [], 0, set()

    def may(path, what):
        """an exception goes for one name in one file: by its whole path in the repository, or by the name of the file"""
        rel = os.path.relpath(path, REPO).replace(os.sep, "/")
        rel = rel[len("vcol/src/"):] if rel.startswith("vcol/src/") else rel
        for key in ((rel, "*"), (os.path.basename(path), what)):
            if key in MAY:
                used.add(key)
                return True
        return False

    for top in (os.path.join(SRC, "backend"), os.path.join(REPO, "sdks"), os.path.join(REPO, "crates")):
        for folder, inside, names in os.walk(top):
            inside[:] = [d for d in inside if d not in ("target", "node_modules", "__pycache__", "tests", "test", "fuzz", "examples", "benches")]
            for name in names:
                kind, path = os.path.splitext(name)[1], os.path.join(folder, name)
                if kind not in KINDS or name == "hosts_data.h" or may(path, ""):      # hosts_data.h: the bytes of the hosts, which are looked at themselves
                    continue
                with open(path, encoding="utf-8") as f:
                    text = f.read()
                files += 1
                if kind == ".py":
                    was = ""
                    for t in tokenize.generate_tokens(io.StringIO(text).readline):
                        if t.type == tokenize.NAME and t.string in PYTHON and not (was == "." and t.string in ("compile", "eval")) and not may(path, t.string):      # re.compile, DataFrame.eval
                            found.append((path, t.start[0], t.string))
                        was = t.string
                    continue
                text = without_hashes(text) if kind == ".rb" else without_text(text)
                for m in FIND[KINDS[kind]].finditer(text):
                    if may(path, m.group(0).strip(" (")):
                        continue
                    if KINDS[kind] != "c" or text[max(0, m.start() - 1)] not in '"':
                        found.append((path, text.count("\n", 0, m.start()) + 1, m.group(0)))
    for path in sys.argv[1:]:
        for line in subprocess.run(["nm", "-u", path], check=True, capture_output=True, text=True).stdout.splitlines():
            name = line.split()[-1].split("@")[0]
            if name in SYMBOLS:                                       # posix_spawn is not among them: the sources above say who asks for it
                found.append((path, 0, "asks for " + name))
    for path, line, what in found:
        print("%s:%d: %s" % (os.path.relpath(path, REPO), line, what))
    for file, what in sorted(MAY - used):
        found.append((os.path.join(LISTS, "allowlist.json"), 0, "nothing needs the exception %s in %s any more" % (what, file)))
        print("allowlist.json: nothing needs the exception '%s' in %s any more" % (what, file))
    print("forbidden names: %d files, %d object files, %d found" % (files, len(sys.argv) - 1, len(found)))
    return bool(found) or files < 100


if __name__ == "__main__":
    sys.exit(main())
