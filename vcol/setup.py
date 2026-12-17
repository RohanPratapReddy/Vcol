"""Builds the C extension vcol._vcolc: the VCL9 reader, engine and writer plus native/vcol9_py.c, the module that parses Python objects and builds the results
(NumPy / Arrow). The build is optional (unless VCOL_REQUIRE_C=1): without a C compiler, zlib headers or NumPy headers the wheel is still
complete and the pure-Python reader is used (slower, same results; writing needs the extension)."""
import os
import sys

from setuptools import Extension, setup

WIN = sys.platform == "win32"
LIBS = [] if WIN else ["z", "m"] + (["dl", "pthread"] if sys.platform.startswith("linux") else [])     # macOS has dlopen and pthreads in libSystem; on Windows
# the C runtime has the math functions and native/v9os.h supplies threads and files; zlib and zstd are linked statically (MSYS2 packages)


def static_zstd():
    """VCOL_STATIC_ZSTD=1 (release wheels) links libzstd into the extension instead of loading libzstd.so by name when it is first needed: the wheel then does
    not depend on what is installed on the machine, nor on which library the dynamic loader would find. VCOL_ZSTD_PREFIX names a prefix with lib/libzstd.a and
    include/zstd.h (packaging/build_static_zstd.sh makes one); without it the usual system directories are searched. Windows always links it (MSYS2's libzstd.a).
    Returns (link objects, link args, include dirs), all empty when it is not requested."""
    if WIN:
        return [], ["-l:libzstd.a"], []
    if os.environ.get("VCOL_STATIC_ZSTD") != "1":
        return [], [], []
    prefix = os.environ.get("VCOL_ZSTD_PREFIX", "")
    if prefix:
        lib = os.path.join(prefix, "lib", "libzstd.a")
        if not os.path.isfile(lib):
            raise SystemExit("VCOL_ZSTD_PREFIX=%s has no lib/libzstd.a" % prefix)
        return [lib], [], [os.path.join(prefix, "include")]
    for d in ("/usr/lib64", "/usr/lib", "/usr/lib/x86_64-linux-gnu", "/usr/lib/aarch64-linux-gnu", "/usr/local/lib", "/opt/homebrew/lib", "/opt/homebrew/opt/zstd/lib", "/usr/local/opt/zstd/lib"):
        if os.path.isfile(os.path.join(d, "libzstd.a")):
            return [os.path.join(d, "libzstd.a")], [], []
    raise SystemExit("VCOL_STATIC_ZSTD=1 but no libzstd.a was found (run packaging/build_static_zstd.sh PREFIX and set VCOL_ZSTD_PREFIX=PREFIX)")


def extensions():
    import numpy
    zobj, zargs, zinc = static_zstd()
    # Windows is built with MinGW-w64 (the sources use GCC extensions: __int128, __atomic, __builtin): no extra DLL is needed, zlib is linked statically
    # and every function is exported so that ctypes can reach the same object (vcol/fast.py)
    return [Extension("vcol._vcolc", sources=["native/vcol9_read.c", "native/vcol9_engine.c", "native/vcol9_write.c", "native/vcol.c", "native/vcol9_py.c"],
                      depends=["native/v9os.h", "native/vcol9_read.h", "native/vcol9_engine.h", "native/vcol9_write.h", "native/vcol.h"], libraries=LIBS,
                      include_dirs=[numpy.get_include()] + zinc,
                      extra_compile_args=["-O2", "-std=gnu11"] + ([] if WIN else ["-fvisibility=default"]),
                      extra_objects=zobj,
                      extra_link_args=(["-static-libgcc", "-Wl,--export-all-symbols"] + zargs + ["-l:libz.a"]) if WIN else [],
                      define_macros=[("NPY_NO_DEPRECATED_API", "NPY_1_7_API_VERSION")] + ([("VCOL_STATIC_ZSTD", "1")] if (WIN or zobj) else []),
                      optional=os.environ.get("VCOL_REQUIRE_C") != "1")]            # release builds set VCOL_REQUIRE_C=1: a missing extension is an error there


setup(ext_modules=extensions(), **({"options": {"build_ext": {"compiler": "mingw32"}}} if WIN else {}))
