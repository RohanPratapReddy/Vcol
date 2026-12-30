# Repository layout

Where to find what.

> **Status:** draft for version 0.0.0.

## Top level

| Folder | What is in it |
|---|---|
| `vcol/` | the C library, its tests, the Python package, the frontend |
| `crates/` | the crates `vcol` and `vcol-sys` for Rust |
| `go/` | the module for Go |
| `docs/` | this documentation |
| `cmake/`, `packaging/` | files for building and packaging |
| `.github/` | automatic builds |
| `LICENSE`, `NOTICE`, `SECURITY.md` | licence, notices, security |
| `CMakeLists.txt`, `Cargo.toml`, `pyproject.toml`, `setup.py` | the builds |

## C library

`vcol/src/backend/vcol.h` is the main header, `vcol.c` includes all other files. The folders are described under [Architecture](architecture.md#modules-of-the-c-library). `vcol/Makefile` lists every target.

## SDKs

| Language | Folder |
|---|---|
| Python | `vcol/src/py`, and `vcol/src/backend/porting/python` for the C half |
| Rust | `crates/`, and `porting/rust` |
| Go | `go/`, and `porting/golang` |
| Java | `vcol/src/backend/porting/java` |
| JavaScript | `vcol/src/backend/porting/javascript` |

## Frontends

`vcol/src/frontend/schema-viewer` is the page of `vcol app`, written with Angular.

## Tests

`vcol/src/tests`: programs in C, scripts in Python, and `fuzz/`. The Rust parts have tests of their own in `vcol/src/backend/_safe`.

## Packaging

`packaging/` has recipes for vcpkg, Conan and Homebrew, and the logo. The files for containers are in `vcol/src/backend/porting/docker`.

---

[Back to the overview](README.md)
