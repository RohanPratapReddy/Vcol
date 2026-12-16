"""Builds the C extension vcol._vcolc: the VCL9 reader, engine and writer plus native/vcol9_py.c, the module that parses Python objects and builds the results
(NumPy / Arrow). The build is optional (unless VCOL_REQUIRE_C=1): without a C compiler, zlib headers or NumPy headers (and on Windows) the wheel is still
complete and the pure-Python reader is used (slower, same results; writing needs the extension)."""
import os
import sys

from setuptools import Extension, setup

LIBS = ["z", "m"] + (["dl", "pthread"] if sys.platform.startswith("linux") else [])     # macOS has dlopen and pthreads in libSystem


def extensions():
    if sys.platform == "win32":
        return []
    import numpy
    return [Extension("vcol._vcolc", sources=["native/vcol9_read.c", "native/vcol9_engine.c", "native/vcol9_write.c", "native/vcol.c", "native/vcol9_py.c"],
                      depends=["native/vcol9_read.h", "native/vcol9_engine.h", "native/vcol9_write.h", "native/vcol.h"], libraries=LIBS, include_dirs=[numpy.get_include()],
                      extra_compile_args=["-O2", "-std=gnu11", "-fvisibility=default"],
                      define_macros=[("NPY_NO_DEPRECATED_API", "NPY_1_7_API_VERSION")],
                      optional=os.environ.get("VCOL_REQUIRE_C") != "1")]            # release builds set VCOL_REQUIRE_C=1: a missing extension is an error there


setup(ext_modules=extensions())
