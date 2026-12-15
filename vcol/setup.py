"""Builds libvcol9.so (the C reader) inside the vcol package. The build is optional (unless VCOL_REQUIRE_C=1): without a C compiler or zlib headers (and on Windows)
the wheel is still complete and the pure-Python reader is used (slower, same results)."""
import os
import sys

from setuptools import Extension, setup
from setuptools.command.build_ext import build_ext
from wheel.bdist_wheel import bdist_wheel


class BuildLib(build_ext):
    def get_ext_filename(self, ext_name):
        return "libvcol9.so"                                   # loaded with ctypes, not imported; lands inside the vcol package (same name on every platform)

    def get_export_symbols(self, ext):
        return ext.export_symbols


class PlainWheel(bdist_wheel):
    """The C library is loaded with ctypes, so the wheel does not depend on the Python version."""
    def get_tag(self):
        return "py3", "none", self.plat_name.replace("-", "_").replace(".", "_")


LIBS = ["z", "m"] + (["dl", "pthread"] if sys.platform.startswith("linux") else [])     # macOS has dlopen and pthreads in libSystem
EXT = [] if sys.platform == "win32" else [
    Extension("vcol.libvcol9", sources=["native/vcol9_read.c", "native/vcol9_engine.c", "native/vcol9_write.c"], depends=["native/vcol9_read.h", "native/vcol9_engine.h", "native/vcol9_write.h"], libraries=LIBS,
              extra_compile_args=["-O2", "-std=gnu11", "-fvisibility=default"],
              optional=os.environ.get("VCOL_REQUIRE_C") != "1")]            # release builds set VCOL_REQUIRE_C=1: a missing C reader is an error there

setup(ext_modules=EXT, cmdclass={"build_ext": BuildLib, "bdist_wheel": PlainWheel})
