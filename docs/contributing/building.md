# Building

Build every part from source.

> **Status:** draft for version 0.0.0. The way with Make on Linux was run; the others follow the build files.

How to install for use is on the page [Installation](../getting-started/installation.md). This one is for working on Vcol.

## Tools

A C compiler (GCC or Clang), GNU Make, Rust 1.89 or newer, zstd, zlib and OpenSSL 3, with their headers. For the packages also Python, Go 1.24, Java 17 with Maven, or Node.js 18.17.

## C library

```bash
make -f vcol/Makefile B="$PWD/build" lib       # libvcol.a, libvcol.so, vcol.pc
make -f vcol/Makefile B="$PWD/build" cli       # vcol and vcol-query
```

The whole library is one unit for the compiler, so every change compiles all of it. That takes a few minutes and more than a gigabyte of memory. While you work, `CFLAGS=-O0` is much faster.

## SDKs

| Language | Build |
|---|---|
| Python | `pip install .` |
| Rust | `cargo build -p vcol` |
| Go | install the library, then `go build ./...` in `go/` |
| Java | install the library, then `mvn install` in `vcol/src/backend/porting/java` |
| JavaScript | install the library, then `npm ci` in `vcol/src/backend/porting/javascript` |

## Program and app

`make .. cli` builds the program. The page of the app is built in `vcol/src/frontend/schema-viewer` with `npm ci` and `npm run build`. Always `npm ci`, never `npm install`: it takes exactly the packages of the lock file.

## Windows and macOS

Windows: MSYS2 with UCRT64 for the library, `clang-cl` for the Python package. macOS: Homebrew for the libraries, and CMake is told where they are. See [Installation](../getting-started/installation.md#windows).

## Common errors

| Message | Reason |
|---|---|
| `zdict.h` not found | the headers of zstd are missing |
| an older Rust is named | `rustup update`; packages of some systems are too old |
| many errors with `-std=c11` | take `-std=gnu11` |
| the compiler is killed | too little memory: build with one job |

---

[Back to the overview](README.md)
