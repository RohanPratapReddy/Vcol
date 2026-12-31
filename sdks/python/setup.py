"""Build the CPython extension ``vcol._vcol`` (pyport.c + vcol.c).

This file lives next to the Python package. The repository-root ``setup.py`` is a
trampoline so ``pip install .`` and ``python -m build`` still find a setup script
beside ``pyproject.toml``.

Needs a C11 compiler, zstd headers (with ZDICT), zlib, and OpenSSL libcrypto.
Release wheels set ``VCOL_STATIC_ZSTD=1`` and ``VCOL_ZSTD_PREFIX`` to a prefix
produced by ``sdks/python/libzstd.py``. ``VCOL_OPENSSL_PREFIX``
points at a keg-only OpenSSL (Homebrew ``openssl@3``).

``open_safe`` has every file checked by a reader in Rust (vcol/src/backend/_safe) before C code sees it, so cargo (Rust 1.89 or
newer, https://rustup.rs) is needed too. There is no build without it. ``VCOL_RUST_TARGET``: another target than that of cargo.
"""
import glob
import os
import shutil
import subprocess
import sys

from setuptools import Extension, setup
from setuptools.command.build_ext import build_ext
from setuptools.command.build_py import build_py

HERE = os.path.abspath(os.path.dirname(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", ".."))
SRC = os.path.join("vcol", "src", "backend")
# setuptools requires /-separated paths relative to the project root (where pyproject.toml lives).
os.chdir(REPO)


def _prefix(env_name):
    p = os.environ.get(env_name, "").strip()
    return p if p and os.path.isdir(p) else ""


def _darwin_prefix(formula, env_name):
    p = _prefix(env_name)
    if p:
        return p
    if sys.platform != "darwin":
        return ""
    for cand in (
        os.path.join("/opt/homebrew/opt", formula),
        os.path.join("/usr/local/opt", formula),
    ):
        if os.path.isdir(cand):
            return cand
    return ""


def static_zstd():
    """Return (extra_objects, include_dirs) when linking libzstd.a / zstd.lib, else empty."""
    if os.environ.get("VCOL_STATIC_ZSTD") != "1":
        return [], []
    prefix = os.environ.get("VCOL_ZSTD_PREFIX", "").strip()
    if prefix:
        for name in ("libzstd.a", "zstd.lib", "zstd_static.lib"):
            lib = os.path.join(prefix, "lib", name)
            if os.path.isfile(lib):
                return [lib], [os.path.join(prefix, "include")]
        raise SystemExit("VCOL_ZSTD_PREFIX=%s has no lib/libzstd.a or lib/zstd.lib" % prefix)
    for d in (
        "/usr/lib64",
        "/usr/lib",
        "/usr/lib/x86_64-linux-gnu",
        "/usr/lib/aarch64-linux-gnu",
        "/usr/local/lib",
        "/opt/homebrew/lib",
        "/opt/homebrew/opt/zstd/lib",
        "/usr/local/opt/zstd/lib",
    ):
        lib = os.path.join(d, "libzstd.a")
        if os.path.isfile(lib):
            inc = os.path.join(os.path.dirname(d), "include")
            return [lib], [inc] if os.path.isdir(inc) else []
    raise SystemExit(
        "VCOL_STATIC_ZSTD=1 but no libzstd.a was found "
        "(run sdks/python/libzstd.py PREFIX and set VCOL_ZSTD_PREFIX=PREFIX)"
    )


def rust_check():
    """The static library of the safe reader in Rust, built from _safe/."""
    cargo = shutil.which("cargo") or shutil.which("cargo", path=os.path.join(os.path.expanduser("~"), ".cargo", "bin"))
    if not cargo:
        raise SystemExit("vcol needs Rust for its safe reader, and cargo was not found: https://rustup.rs")
    out = os.environ.get("CARGO_TARGET_DIR") or os.path.join(REPO, "build", "vcol-safe")
    cmd = [cargo, "build", "--release", "--locked", "-p", "vcol-safe-ffi", "--target-dir", out,
           "--manifest-path", os.path.join(REPO, "vcol", "src", "backend", "_safe", "Cargo.toml")]
    target = os.environ.get("VCOL_RUST_TARGET", "").strip() or ("x86_64-pc-windows-gnu" if is_mingw else "")
    if target:
        cmd += ["--target", target]
        out = os.path.join(out, target)
    env = dict(os.environ)
    cl = shutil.which("cl") if sys.platform == "win32" and not is_mingw else None
    link = os.path.join(os.path.dirname(cl), "link.exe") if cl else ""
    if os.path.isfile(link):                     # in the shell of Git, "link.exe" is another program
        env.setdefault("CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_LINKER", link)
    if subprocess.call(cmd, env=env):
        raise SystemExit("vcol: the safe reader in Rust could not be built")
    for name in ("libvcol_safe_ffi.a", "vcol_safe_ffi.lib"):
        lib = os.path.join(out, "release", name)
        if os.path.isfile(lib):
            return lib
    raise SystemExit("vcol: cargo built no static library in " + out)


class BuildPy(build_py):
    """Keep build helpers out of the installed ``vcol`` package."""

    def find_package_modules(self, package, package_dir):
        modules = build_py.find_package_modules(self, package, package_dir)
        return [m for m in modules if m[1] not in ("setup", "libzstd")]


class BuildExt(build_ext):
    """On Windows MSVC, use clang-cl when available (supports __int128 and _Float16)."""

    def build_extensions(self):
        if sys.platform == "win32" and not is_mingw:
            clang_cl = shutil.which("clang-cl")
            if not clang_cl:
                cand = r"C:\Program Files\LLVM\bin\clang-cl.exe"
                if os.path.isfile(cand):
                    clang_cl = cand
            if clang_cl:
                self.compiler.initialize()
                self.compiler.cc = clang_cl
                if hasattr(self.compiler, "compile_options"):
                    self.compiler.compile_options = [
                        f for f in self.compiler.compile_options if f != "/GL"
                    ]
                if hasattr(self.compiler, "compile_options_debug"):
                    self.compiler.compile_options_debug = [
                        f for f in self.compiler.compile_options_debug if f != "/GL"
                    ]
        lib = rust_check()                       # here, so that sdist and metadata do not need cargo
        for e in self.extensions:
            e.extra_objects = list(e.extra_objects) + [lib]
            if sys.platform == "win32":          # what Rust's standard library asks for
                e.libraries = list(e.libraries) + ["kernel32", "ntdll", "userenv", "ws2_32", "dbghelp", "synchronization", "shell32", "ole32", "uuid"]
            elif sys.platform.startswith("linux"):
                e.libraries = list(e.libraries) + ["gcc_s"]
            elif sys.platform == "darwin":       # which programs open a file (utils/viewers/linker.c)
                e.extra_link_args = list(e.extra_link_args or []) + ["-framework", "CoreServices", "-framework", "Security"]
        build_ext.build_extensions(self)


zobj, zinc = static_zstd()
zstd_prefix = _darwin_prefix("zstd", "VCOL_ZSTD_PREFIX")
ossl_prefix = _darwin_prefix("openssl@3", "VCOL_OPENSSL_PREFIX")
zlib_prefix = _prefix("VCOL_ZLIB_PREFIX")

include_dirs = [SRC]
library_dirs = []
define_macros = [("VCOL_SAFE_RUST", "1")]
is_win = sys.platform == "win32"
is_bsd = sys.platform.startswith(("freebsd", "openbsd", "netbsd", "dragonfly"))
is_mingw = is_win and (os.environ.get("CC", "").endswith("gcc") or os.environ.get("VCOL_MINGW") == "1")

def _find_win_lib(prefixes, candidates, default):
    for prefix in prefixes:
        if not prefix:
            continue
        libdir = os.path.join(prefix, "lib")
        for name in candidates:
            if os.path.isfile(os.path.join(libdir, name + ".lib")):
                return name
        # the name changed between zlib releases (zlib, z, zs, zlibstatic): take what is there
        if os.path.isdir(libdir):
            for f in sorted(os.listdir(libdir)):
                stem, ext = os.path.splitext(f)
                if ext.lower() == ".lib" and stem.lower().startswith(("z", "libz")) and "zstd" not in stem.lower() and default == "zlib":
                    return stem
    return default


if is_win and not is_mingw:
    define_macros.extend([
        ("_CRT_SECURE_NO_WARNINGS", "1"),
        ("_CRT_NONSTDC_NO_DEPRECATE", "1"),
    ])
    fallback_vcpkg = r"C:\vcpkg\installed\x64-windows"
    zlib_prefixes = [zlib_prefix, fallback_vcpkg]
    ossl_prefixes = [ossl_prefix, fallback_vcpkg]
    zlib_lib = _find_win_lib(zlib_prefixes, ("zlibstatic", "zlib", "z", "zlib1", "zs", "libzs", "libz"), "zlib")
    crypto_lib = _find_win_lib(ossl_prefixes, ("libcrypto_static", "libcrypto", "crypto"), "libcrypto")
    if os.path.isdir(fallback_vcpkg) and not zlib_prefix:
        include_dirs.append(os.path.join(fallback_vcpkg, "include"))
        library_dirs.append(os.path.join(fallback_vcpkg, "lib"))
    libraries = [zlib_lib, crypto_lib, "advapi32", "crypt32", "ws2_32", "bcrypt", "user32"]
    compile_args = ["/std:c11", "/fp:precise"]
elif is_win:
    libraries = ["z", "crypto", "m", "advapi32"]
    compile_args = ["-std=gnu11", "-ffp-contract=off"]
elif sys.platform.startswith("linux"):
    libraries = ["z", "crypto", "m", "dl", "pthread"]
    compile_args = ["-std=gnu11", "-ffp-contract=off"]
elif is_bsd:
    libraries = ["z", "crypto", "m", "pthread"]
    compile_args = ["-std=gnu11", "-ffp-contract=off"]
    for p in ("/usr/local/include",):
        if os.path.isdir(p):
            include_dirs.append(p)
    for p in ("/usr/local/lib",):
        if os.path.isdir(p):
            library_dirs.append(p)
else:
    libraries = ["z", "crypto", "m"]
    compile_args = ["-std=gnu11", "-ffp-contract=off"]

# against overwritten stacks and changed return addresses; _FORTIFY_SOURCE is set in vcol.c
link_args = []
if not is_win:
    compile_args.append("-fstack-protector-strong")
if sys.platform.startswith("linux"):
    machine = os.uname().machine
    if machine in ("x86_64", "aarch64"):
        compile_args += ["-fstack-clash-protection", "-fcf-protection=full" if machine == "x86_64" else "-mbranch-protection=standard"]
    link_args = ["-Wl,-z,relro,-z,now,-z,noexecstack"]

if zstd_prefix:
    include_dirs.append(os.path.join(zstd_prefix, "include"))
    library_dirs.append(os.path.join(zstd_prefix, "lib"))
if ossl_prefix:
    include_dirs.append(os.path.join(ossl_prefix, "include"))
    library_dirs.append(os.path.join(ossl_prefix, "lib"))
if zlib_prefix:
    include_dirs.append(os.path.join(zlib_prefix, "include"))
    library_dirs.append(os.path.join(zlib_prefix, "lib"))
include_dirs += zinc

if zobj:
    define_macros.append(("VCOL_STATIC_ZSTD", "1"))
else:
    libraries.append("zstd")

ext = Extension(
    "vcol._vcol",
    sources=[
        "vcol/src/backend/porting/python/pyport.c",
        "vcol/src/backend/vcol.c",
    ],
    # vcol.c includes all the others
    depends=sorted(f for d in ("", "core/", "kernels/", "kernels/*/", "kernels/*/*/", "codec/", "parse/", "write/", "read/", "table/", "safe/", "utils/", "utils/sys/", "utils/os/", "utils/replication/", "utils/checkpoints/", "utils/recovery/", "utils/cleanup/", "utils/partitions/", "utils/history/", "utils/config/", "utils/package/", "utils/nested/", "utils/viewers/", "utils/viewers/md/", "utils/viewers/md/viewer/", "utils/viewers/md/editor/", "utils/viewers/hex/", "utils/viewers/hex/viewer/", "utils/viewers/hex/viewer/exotic/", "utils/viewers/hex/viewer/exotic/base/", "utils/viewers/hex/viewer/exotic/structured/", "utils/viewers/hex/viewer/exotic/text/", "utils/viewers/hex/editor/", "utils/viewers/text/", "utils/viewers/text/viewer/", "utils/viewers/text/editor/", "utils/viewers/docx/", "utils/viewers/docx/viewer/", "utils/viewers/docx/editor/", "utils/viewers/pdf/", "utils/viewers/pdf/viewer/", "utils/viewers/pdf/editor/", "utils/viewers/data/", "utils/viewers/data/*/", "utils/viewers/media/", "utils/viewers/media/*/", "utils/viewing/", "utils/viewers/external/", "utils/viewers/external/libreoffice/", "utils/viewers/external/ffmpeg/", "utils/versioning/external/", "utils/versioning/external/git/", "utils/viewers/hex/tables/", "utils/dataset/", "utils/addons/", "utils/autosave/", "utils/partitions/lookups/", "utils/archive/", "utils/archive/algo/", "utils/seal/", "utils/seal/*/", "utils/seal/*/*/", "utils/seal/*/*/*/", "utils/blocks/", "utils/graphs/", "utils/statemachine/", "utils/versioning/", "utils/versioning/lookups/", "utils/perms/", "utils/socks/", "utils/app/", "utils/users/", "workers/", "fs/", "fs/*/", "logging/", "logging/*/", "db/", "db/exec/", "db/sql/", "db/nosql/", "porting/tools/*/", "porting/python/", "porting/golang/", "porting/rust/")
                   for f in glob.glob("vcol/src/backend/" + d + "*.[ch]")),
    include_dirs=include_dirs,
    library_dirs=library_dirs,
    libraries=libraries,
    extra_objects=zobj,
    extra_compile_args=compile_args,
    extra_link_args=link_args,
    define_macros=define_macros,
)

setup(
    ext_modules=[ext],
    packages=["vcol"],
    package_dir={"vcol": "sdks/python"},
    cmdclass={"build_py": BuildPy, "build_ext": BuildExt},
)
