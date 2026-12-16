"""Builds the C extension vcol._vcolc: the VCL9 reader, engine and writer plus native/vcol9_py.c, the module that parses Python objects and builds the results
(NumPy / Arrow). The build is optional (unless VCOL_REQUIRE_C=1): without a C compiler, zlib headers or NumPy headers the wheel is still
complete and the pure-Python reader is used (slower, same results; writing needs the extension)."""
import os
import sys

from setuptools import Extension, setup

WIN = sys.platform == "win32"
LIBS = [] if WIN else ["z", "m"] + (["dl", "pthread"] if sys.platform.startswith("linux") else [])     # macOS has dlopen and pthreads in libSystem; on Windows
# the C runtime has the math functions and native/v9os.h supplies threads and files; zlib and zstd are linked statically (MSYS2 packages)


def extensions():
    import numpy
    # Windows is built with MinGW-w64 (the sources use GCC extensions: __int128, __atomic, __builtin): no extra DLL is needed, zlib is linked statically
    # and every function is exported so that ctypes can reach the same object (vcol/fast.py)
    return [Extension("vcol._vcolc", sources=["native/vcol9_read.c", "native/vcol9_engine.c", "native/vcol9_write.c", "native/vcol.c", "native/vcol9_py.c"],
                      depends=["native/v9os.h", "native/vcol9_read.h", "native/vcol9_engine.h", "native/vcol9_write.h", "native/vcol.h"], libraries=LIBS,
                      include_dirs=[numpy.get_include()],
                      extra_compile_args=["-O2", "-std=gnu11"] + ([] if WIN else ["-fvisibility=default"]),
                      extra_link_args=["-static-libgcc", "-Wl,--export-all-symbols", "-l:libzstd.a", "-l:libz.a"] if WIN else [],
                      define_macros=[("NPY_NO_DEPRECATED_API", "NPY_1_7_API_VERSION")] + ([("VCOL_STATIC_ZSTD", "1")] if WIN else []),
                      optional=os.environ.get("VCOL_REQUIRE_C") != "1")]            # release builds set VCOL_REQUIRE_C=1: a missing extension is an error there


setup(ext_modules=extensions(), **({"options": {"build_ext": {"compiler": "mingw32"}}} if WIN else {}))
