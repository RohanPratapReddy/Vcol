# Installation

How to install the library, the program `vcol` and each SDK.

> **Status:** draft for version 0.0.0. Vcol has had no release yet: every way below builds it from the source code. The way with Make was run on Linux. The other ways follow the build files and the project's automatic builds, and were not tried step by step for this page.

## Requirements

| What | Why |
|---|---|
| A C11 compiler: GCC, Clang, or MSVC with `clang-cl` | The library is written in C. |
| Rust 1.89 or newer, with `cargo` | Files from other people are checked by a reader in Rust before anything else sees them. There is no build without it. |
| zstd, with its header `zdict.h` | Compression. |
| zlib | Excel files, and packed files inside archives. |
| OpenSSL 3 (`libcrypto`) | Signatures and encryption. |
| CMake, or GNU Make | To build it. |
| `pkg-config` | So that the Go, Java and JavaScript packages find the library. |

A graphics card is never needed.

The repository uses SHA-256 for its commits, so it needs a recent Git:

```bash
git clone https://github.com/RohanPratapReddy/Vcol.git
cd Vcol
```

## Linux

Debian and Ubuntu:

```bash
sudo apt-get install gcc cmake pkg-config zlib1g-dev libzstd-dev libssl-dev
curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh    # Rust, if it is not there
```

Then [build from source](#building-from-source).

## macOS

```bash
brew install cmake pkg-config zstd openssl@3 rust
```

Then [build from source](#building-from-source). CMake is told where Homebrew keeps the two libraries:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
      -DOPENSSL_ROOT_DIR="$(brew --prefix openssl@3)" -DVCOL_ZSTD_PREFIX="$(brew --prefix zstd)"
```

## Windows

Two tool sets are supported:

- **MSYS2, environment UCRT64**, for the C library and the program `vcol`:

  ```bash
  pacman -S mingw-w64-ucrt-x86_64-{gcc,cmake,zlib,zstd,openssl,rust} make
  ```

- **Visual Studio C++ tools with LLVM (`clang-cl`)**, for the Python package. zlib and OpenSSL come from vcpkg with the triplet `x64-windows-static-md`; the variables `VCOL_ZLIB_PREFIX`, `VCOL_OPENSSL_PREFIX` and `VCOL_ZSTD_PREFIX` say where they are.

In WSL, follow the steps for Linux.

## Docker

An image with the program `vcol`, built from the repository:

```bash
docker build -f vcol/src/backend/porting/docker/Dockerfile -t vcol .
docker run --rm -v "$PWD:/data" --user "$(id -u):$(id -g)" vcol head sales.vcol
```

Everything behind the name of the image is a command of `vcol`; the folder of the computer is `/data` inside.

## Building from source

With CMake, on every system:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
sudo cmake --install build
```

This installs the shared and the static library, the headers, the programs `vcol` and `vcol-query`, and files with which CMake (`vcol::vcol`) and `pkg-config` (`vcol`) find them. `-DCMAKE_INSTALL_PREFIX=FOLDER` in the first command takes another folder than `/usr/local`.

| Option of CMake | Default | Meaning |
|---|---|---|
| `VCOL_BUILD_SHARED` | `ON` | the shared library |
| `VCOL_BUILD_STATIC` | `ON` | the static library |
| `VCOL_BUILD_CLI` | `ON` | the programs `vcol` and `vcol-query` |
| `VCOL_HARDENING` | `ON` | protection by the compiler and the linker |
| `VCOL_FOLDER` | `OFF` | one folder: the programs, `LICENSE`, `NOTICE`, `README.md` and `config/` side by side |

One folder of its own, for one account, without `sudo`:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DVCOL_FOLDER=ON
cmake --build build --parallel
cmake --install build --prefix ~/Vcol
```

`config/` holds `settings.json`, `addon.json`, `commands.json`, `allowlist.json` and `denylist.json`; an update never writes over them. See [`vcol setup`](../reference/cli/program.md#vcol-setup).

With Make, on Linux, macOS, BSD and MSYS2:

```bash
make -f vcol/Makefile all
sudo make -f vcol/Makefile install PREFIX=/usr/local
make -f vcol/Makefile install-folder FOLDER=~/Vcol           # or: one folder of its own
```

The SDKs:

| Language | How | Needs the installed library |
|---|---|---|
| [C and C++](../sdk/c.md#install) | the installation above | yes |
| [Python](../sdk/python.md#install) | `pip install .` | no, it is built in |
| [Rust](../sdk/rust.md#install) | a path in `Cargo.toml` | no, it is built in |
| [Go](../sdk/go.md#install) | `replace` in `go.mod` | yes |
| [Java](../sdk/java.md#install) | `mvn install` | yes |
| [JavaScript](../sdk/javascript.md#install) | `npm install FOLDER` | yes |

## Checking the installation

```bash
vcol --version
pkg-config --modversion vcol
```

Both answer with `0.0.0` in this version. If the program is found but says that `libvcol.so` is missing, the folder is not known to the linker of the system: run `sudo ldconfig`, or set `LD_LIBRARY_PATH`. If `pkg-config` finds nothing, set `PKG_CONFIG_PATH` to the folder `lib/pkgconfig` of the installation.

## Removing it

CMake lists what it installed in `build/install_manifest.txt`:

```bash
xargs -d '\n' sudo rm -- < build/install_manifest.txt      # GNU xargs
pip uninstall vcol                                          # the Python package
```

Your `.vcol` files are not touched.

---

[Back to the overview](README.md)
