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
    exports_sources = "CMakeLists.txt", "LICENSE", "NOTICE", "cmake/*", "vcol/src/backend/vcol.c", "vcol/src/backend/vcol.h", "vcol/src/backend/internal.h", "vcol/src/backend/cmd.manifest", "vcol/src/backend/cmd.ico", "vcol/src/backend/cmd.rc", "vcol/src/backend/cmd/*", "vcol/src/backend/kernels/*", "vcol/src/backend/core/*", "vcol/src/backend/codec/*", "vcol/src/backend/parse/*", "vcol/src/backend/write/*", "vcol/src/backend/read/*", "vcol/src/backend/table/*", "vcol/src/backend/safe/*", "vcol/src/backend/logging/*", "vcol/src/backend/utils/*", "vcol/src/backend/workers/*", "vcol/src/backend/db/*", "vcol/src/backend/porting/*", "vcol/src/backend/_safe/*"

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
