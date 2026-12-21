"""Build the CPython extension ``vcol._vcol`` (pyport.c + vcol.c).

This file lives next to the Python package. The repository-root ``setup.py`` is a
trampoline so ``pip install .`` and ``python -m build`` still find a setup script
beside ``pyproject.toml``.

Needs a C11 compiler, zstd headers (with ZDICT), zlib, and OpenSSL libcrypto.
Release wheels set ``VCOL_STATIC_ZSTD=1`` and ``VCOL_ZSTD_PREFIX`` to a prefix
produced by ``vcol/src/py/libzstd.py``. ``VCOL_OPENSSL_PREFIX``
points at a keg-only OpenSSL (Homebrew ``openssl@3``).
"""
import os
import sys

from setuptools import Extension, setup
from setuptools.command.build_py import build_py

if sys.platform == "win32":
    raise SystemExit("vcol's C sources are POSIX-only")

HERE = os.path.abspath(os.path.dirname(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
SRC = os.path.join("vcol", "src", "vcol")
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
    """Return (extra_objects, include_dirs) when linking libzstd.a, else empty."""
    if os.environ.get("VCOL_STATIC_ZSTD") != "1":
        return [], []
    prefix = os.environ.get("VCOL_ZSTD_PREFIX", "").strip()
    if prefix:
        lib = os.path.join(prefix, "lib", "libzstd.a")
        if not os.path.isfile(lib):
            raise SystemExit("VCOL_ZSTD_PREFIX=%s has no lib/libzstd.a" % prefix)
        return [lib], [os.path.join(prefix, "include")]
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
        "(run vcol/src/py/libzstd.py PREFIX and set VCOL_ZSTD_PREFIX=PREFIX)"
    )


class BuildPy(build_py):
    """Keep build helpers out of the installed ``vcol`` package."""

    def find_package_modules(self, package, package_dir):
        modules = build_py.find_package_modules(self, package, package_dir)
        return [m for m in modules if m[1] not in ("setup", "libzstd")]


zobj, zinc = static_zstd()
zstd_prefix = _darwin_prefix("zstd", "VCOL_ZSTD_PREFIX")
ossl_prefix = _darwin_prefix("openssl@3", "VCOL_OPENSSL_PREFIX")

include_dirs = [SRC]
library_dirs = []
define_macros = []
libraries = ["z", "crypto", "m"]
if sys.platform.startswith("linux"):
    libraries += ["dl", "pthread"]

if zstd_prefix:
    include_dirs.append(os.path.join(zstd_prefix, "include"))
    library_dirs.append(os.path.join(zstd_prefix, "lib"))
if ossl_prefix:
    include_dirs.append(os.path.join(ossl_prefix, "include"))
    library_dirs.append(os.path.join(ossl_prefix, "lib"))
include_dirs += zinc

if zobj:
    define_macros.append(("VCOL_STATIC_ZSTD", "1"))
else:
    libraries.append("zstd")

ext = Extension(
    "vcol._vcol",
    sources=[
        "vcol/src/vcol/pyport.c",
        "vcol/src/vcol/vcol.c",
    ],
    include_dirs=include_dirs,
    library_dirs=library_dirs,
    libraries=libraries,
    extra_objects=zobj,
    extra_compile_args=["-std=gnu11", "-ffp-contract=off"],
    define_macros=define_macros,
)

setup(
    ext_modules=[ext],
    packages=["vcol"],
    package_dir={"vcol": "vcol/src/py"},
    cmdclass={"build_py": BuildPy},
)
