class Vcol < Formula
  desc "Volumetric columnar storage format (.vcol v5) C11/C99/Go/Rust library for high-performance time-series and log data"
  homepage "https://github.com/RohanPratapReddy/Vcol"
  url "https://github.com/RohanPratapReddy/Vcol/archive/refs/tags/v0.0.0.tar.gz"
  sha256 "REPLACE_WITH_RELEASE_TARBALL_SHA256"
  license "Apache-2.0"

  depends_on "cmake" => :build
  depends_on "rust" => :build
  depends_on "openssl@3"
  depends_on "zstd"

  uses_from_macos "zlib"

  def install
    system "cmake", "-S", ".", "-B", "build",
           "-DVCOL_BUILD_SHARED=ON",
           "-DVCOL_BUILD_STATIC=ON",
           "-DOPENSSL_ROOT_DIR=#{Formula["openssl@3"].opt_prefix}",
           "-DVCOL_ZSTD_PREFIX=#{Formula["zstd"].opt_prefix}",
           *std_cmake_args
    system "cmake", "--build", "build"
    system "cmake", "--install", "build"
  end

  test do
    (testpath/"test.c").write <<~EOS
      #include <vcol.h>
      int main(void) {
        (void)v9_get_default_limit();
        return 0;
      }
    EOS
    system ENV.cc, "test.c", "-I#{include}", "-L#{lib}", "-lvcol", "-o", "test"
    system "./test"
  end
end
