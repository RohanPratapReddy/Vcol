#!/usr/bin/env python3
"""Build a static, position-independent libzstd from the official source release.

Works on Linux, macOS, BSD, and Windows: Python 3.9+ standard library plus a C
compiler (cc/gcc/clang, or MSVC ``cl``). No shell, curl, sha256sum, or make.

    python vcol/src/py/libzstd.py PREFIX

Installs ``PREFIX/lib/libzstd.a`` and ``PREFIX/include/zstd.h`` (plus
``zdict.h`` and ``zstd_errors.h``). Release wheels then use::

    VCOL_STATIC_ZSTD=1 VCOL_ZSTD_PREFIX=PREFIX python -m build

The tarball is checked against a pinned SHA-256 (the one the zstd project
publishes next to the release), so a changed download stops the build.
"""
import hashlib
import os
import platform
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
from urllib.request import urlopen

VER = "1.5.7"
SHA256 = "eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3"
URL = "https://github.com/facebook/zstd/releases/download/v%s/zstd-%s.tar.gz" % (VER, VER)
SRC_DIRS = ("common", "compress", "decompress", "dictBuilder", "legacy")
HEADERS = (
    ("zstd.h", "zstd.h"),
    ("zstd_errors.h", "zstd_errors.h"),
    ("zdict.h", "zdict.h"),
    (os.path.join("dictBuilder", "zdict.h"), "zdict.h"),
)


def die(msg):
    sys.stderr.write(msg + "\n")
    raise SystemExit(1)


def download(url, dest, retries=3):
    last = None
    for attempt in range(retries):
        try:
            resp = urlopen(url, timeout=60)
            try:
                data = resp.read()
            finally:
                resp.close()
            with open(dest, "wb") as fh:
                fh.write(data)
            return
        except Exception as exc:
            last = exc
            time.sleep(1 + attempt)
    die("download failed after %d tries: %s" % (retries, last))


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 16), b""):
            h.update(chunk)
    return h.hexdigest()


def safe_extract(archive, dest):
    dest = os.path.abspath(dest)
    with tarfile.open(archive, "r:gz") as tar:
        for member in tar.getmembers():
            target = os.path.abspath(os.path.join(dest, member.name))
            if target != dest and not target.startswith(dest + os.sep):
                die("unsafe path in tarball: %s" % member.name)
        kwargs = {}
        if sys.version_info >= (3, 12):
            kwargs["filter"] = "data"
        tar.extractall(dest, **kwargs)


def which_compiler():
    env = os.environ.get("CC", "").strip()
    if env:
        return env.split()
    names = ("cl", "gcc", "clang", "cc") if sys.platform == "win32" else ("cc", "gcc", "clang")
    for name in names:
        path = shutil.which(name)
        if path:
            return [path]
    die("no C compiler found (set CC, or install cc/gcc/clang/cl)")


def is_msvc(cc):
    base = os.path.basename(cc[0]).lower()
    return base in ("cl", "cl.exe")


def lib_sources(libdir):
    sources = []
    for name in SRC_DIRS:
        folder = os.path.join(libdir, name)
        if not os.path.isdir(folder):
            continue
        for entry in sorted(os.listdir(folder)):
            if entry.endswith(".c"):
                sources.append(os.path.join(folder, entry))
    if not sources:
        die("no zstd library sources under %s" % libdir)
    return sources


def unix_cflags(libdir, disable_asm=False):
    flags = ["-O2", "-fPIC", "-I" + libdir, "-I" + os.path.join(libdir, "common")]
    if disable_asm:
        flags.append("-DZSTD_DISABLE_ASM")
    return flags


def compile_unix_one(cc, src, obj, cflags):
    subprocess.check_call(cc + cflags + ["-c", src, "-o", obj])


def asm_sources(libdir):
    # zstd enables this GAS file on Linux, macOS, and Win32 GNU toolchains for x86-64.
    # BSD builds leave assembly off, so the C fallback is used there.
    machine = platform.machine().lower()
    if machine not in ("x86_64", "amd64"):
        return []
    if sys.platform not in ("linux", "darwin", "win32"):
        return []
    path = os.path.join(libdir, "decompress", "huf_decompress_amd64.S")
    return [path] if os.path.isfile(path) else []


def compile_unix(cc, libdir, sources, objdir):
    if sys.platform == "darwin":
        os.environ.setdefault("MACOSX_DEPLOYMENT_TARGET", "11.0")
    asm = asm_sources(libdir)
    try:
        return _compile_unix(cc, libdir, sources, objdir, asm, disable_asm=False)
    except subprocess.CalledProcessError:
        if not asm:
            raise
        sys.stderr.write("assembling zstd amd64 helpers failed; rebuilding with ZSTD_DISABLE_ASM\n")
        for name in os.listdir(objdir):
            os.remove(os.path.join(objdir, name))
        return _compile_unix(cc, libdir, sources, objdir, [], disable_asm=True)


def _compile_unix(cc, libdir, sources, objdir, asm, disable_asm):
    objects = []
    cflags = unix_cflags(libdir, disable_asm=disable_asm)
    for src in list(sources) + list(asm):
        # Keep object names unique across directories.
        rel = os.path.relpath(src, libdir).replace(os.sep, "_")
        obj = os.path.join(objdir, os.path.splitext(rel)[0] + ".o")
        compile_unix_one(cc, src, obj, cflags)
        objects.append(obj)
    return objects


def compile_msvc(cc, libdir, sources, objdir):
    objects = []
    cflags = [
        "/nologo",
        "/c",
        "/O2",
        "/DZSTD_DISABLE_ASM",
        "/I" + libdir,
        "/I" + os.path.join(libdir, "common"),
    ]
    for src in sources:
        rel = os.path.relpath(src, libdir).replace(os.sep, "_")
        obj = os.path.join(objdir, os.path.splitext(rel)[0] + ".obj")
        cmd = cc + cflags + [src, "/Fo" + obj]
        subprocess.check_call(cmd)
        objects.append(obj)
    return objects


def archive_unix(objects, dest):
    ar = shutil.which("ar") or "ar"
    if os.path.exists(dest):
        os.remove(dest)
    subprocess.check_call([ar, "rcs", dest] + objects)
    ranlib = shutil.which("ranlib")
    if ranlib:
        subprocess.check_call([ranlib, dest])


def archive_msvc(objects, dest):
    lib = shutil.which("lib") or shutil.which("lib.exe")
    if not lib:
        die("MSVC lib.exe not found on PATH")
    if os.path.exists(dest):
        os.remove(dest)
    subprocess.check_call([lib, "/nologo", "/OUT:" + dest] + objects)


def install_headers(libdir, incdir):
    if not os.path.isdir(incdir):
        os.makedirs(incdir)
    for src_rel, name in HEADERS:
        src = os.path.join(libdir, src_rel)
        if os.path.isfile(src):
            shutil.copy2(src, os.path.join(incdir, name))
    zstd_h = os.path.join(incdir, "zstd.h")
    if not os.path.isfile(zstd_h):
        die("zstd.h was not installed into %s" % incdir)


def main(argv):
    if len(argv) != 2 or argv[1] in ("-h", "--help"):
        sys.stderr.write("usage: libzstd.py PREFIX\n")
        return 2
    prefix = os.path.abspath(argv[1])
    lib_out = os.path.join(prefix, "lib")
    inc_out = os.path.join(prefix, "include")
    static_lib = os.path.join(lib_out, "libzstd.a")

    work = tempfile.mkdtemp(prefix="zstd-static-")
    try:
        tarball = os.path.join(work, "zstd.tar.gz")
        download(URL, tarball)
        got = sha256_file(tarball)
        if got != SHA256:
            die("zstd-%s.tar.gz has SHA-256 %s, expected %s" % (VER, got, SHA256))
        safe_extract(tarball, work)
        libdir = os.path.join(work, "zstd-%s" % VER, "lib")
        if not os.path.isdir(libdir):
            die("extracted tree is missing %s" % libdir)
        objdir = os.path.join(work, "obj")
        os.makedirs(objdir)
        cc = which_compiler()
        sources = lib_sources(libdir)
        if is_msvc(cc):
            objects = compile_msvc(cc, libdir, sources, objdir)
        else:
            objects = compile_unix(cc, libdir, sources, objdir)
        if not os.path.isdir(lib_out):
            os.makedirs(lib_out)
        if is_msvc(cc):
            archive_msvc(objects, static_lib)
        else:
            archive_unix(objects, static_lib)
        install_headers(libdir, inc_out)
    finally:
        shutil.rmtree(work, ignore_errors=True)

    if not os.path.isfile(static_lib):
        die("static library was not written: %s" % static_lib)
    print(static_lib)
    print(os.path.join(inc_out, "zstd.h"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
