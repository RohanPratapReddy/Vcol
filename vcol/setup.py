"""Builds libvcol9.so (the C reader) next to the Python modules. The build is optional: without a C compiler or zlib headers the
wheel is still complete and the pure-Python reader is used (slower, same results)."""
from setuptools import Extension, setup
from setuptools.command.build_ext import build_ext
from wheel.bdist_wheel import bdist_wheel


class BuildLib(build_ext):
    def get_ext_filename(self, ext_name):
        return "libvcol9.so"                                  # loaded with ctypes, not imported

    def get_export_symbols(self, ext):
        return ext.export_symbols


class PlainWheel(bdist_wheel):
    """The C library is loaded with ctypes, so the wheel does not depend on the Python version."""
    def get_tag(self):
        return "py3", "none", self.plat_name.replace("-", "_").replace(".", "_")


setup(
    ext_modules=[Extension("libvcol9", sources=["vcol9_read.c"], depends=["vcol9_read.h"], libraries=["z", "m", "dl", "pthread"],
                           extra_compile_args=["-O2", "-std=gnu11", "-fvisibility=default"], optional=True)],
    cmdclass={"build_ext": BuildLib, "bdist_wheel": PlainWheel},
)
