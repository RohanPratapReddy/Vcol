import os

from conan import ConanFile
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.files import copy


class VcolConan(ConanFile):
    name = "vcol"
    version = "0.0.0"
    description = "Volumetric columnar storage format (.vcol v5) C11/C99/Go/Rust library for high-performance time-series and log data"
    homepage = "https://github.com/RohanPratapReddy/Vcol"
    url = "https://github.com/RohanPratapReddy/Vcol"
    license = "Apache-2.0"
    settings = "os", "compiler", "build_type", "arch"
    options = {"shared": [True, False], "fPIC": [True, False]}
    default_options = {"shared": False, "fPIC": True}
    exports_sources = "CMakeLists.txt", "LICENSE", "NOTICE", "cmake/*", "vcol/src/vcol/vcol.c", "vcol/src/vcol/vcol.h", "vcol/src/vcol/internal.h", "vcol/src/vcol/cmd.manifest", "vcol/src/vcol/cmd.rc", "vcol/src/vcol/cmd/*", "vcol/src/vcol/kernels/*", "vcol/src/vcol/core/*", "vcol/src/vcol/codec/*", "vcol/src/vcol/parse/*", "vcol/src/vcol/write/*", "vcol/src/vcol/read/*", "vcol/src/vcol/table/*", "vcol/src/vcol/safe/*", "vcol/src/vcol/logging/*", "vcol/src/vcol/utils/*", "vcol/src/vcol/workers/*", "vcol/src/vcol/db/*", "vcol/src/vcol/porting/*", "vcol/src/vcol/_safe/*"

    def config_options(self):
        if self.settings.os == "Windows":
            self.options.rm_safe("fPIC")

    def configure(self):
        if self.options.shared:
            self.options.rm_safe("fPIC")
        self.settings.rm_safe("compiler.cppstd")
        self.settings.rm_safe("compiler.libcxx")

    def requirements(self):
        self.requires("zlib/[>=1.2.13 <2]")
        self.requires("openssl/[>=3 <4]")
        self.requires("zstd/[>=1.5 <2]")

    def layout(self):
        cmake_layout(self)

    def generate(self):
        tc = CMakeToolchain(self)
        tc.variables["VCOL_BUILD_SHARED"] = bool(self.options.shared)
        tc.variables["VCOL_BUILD_STATIC"] = not bool(self.options.shared)
        tc.generate()
        deps = CMakeDeps(self)
        deps.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def package(self):
        cmake = CMake(self)
        cmake.install()
        copy(self, "LICENSE", self.source_folder, os.path.join(self.package_folder, "licenses"))
        copy(self, "NOTICE", self.source_folder, os.path.join(self.package_folder, "licenses"))

    def package_info(self):
        self.cpp_info.libs = ["vcol"]
        self.cpp_info.set_property("cmake_file_name", "vcol")
        self.cpp_info.set_property("cmake_target_name", "vcol::vcol")
        self.cpp_info.set_property("pkg_config_name", "vcol")
        if self.settings.os == "Linux":
            self.cpp_info.system_libs = ["m", "dl", "pthread"]
        elif self.settings.os == "Windows":
            self.cpp_info.system_libs = ["advapi32"]
        elif self.settings.os in ("Macos", "FreeBSD"):
            self.cpp_info.system_libs = ["m", "pthread"]
