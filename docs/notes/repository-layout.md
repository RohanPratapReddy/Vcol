# Repository layout

Where to find what.

> **Status:** draft for version 0.0.0.

## Top level

| Folder | What is in it |
|---|---|
| `vcol/` | the C library and its tests |
| `apps/` | the apps with pages, the terminal interface and the desktop program |
| `packages/` | what several apps have in common |
| `sdks/` | the packages for Python, JavaScript and Java |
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
| Python | `sdks/python`, and `vcol/src/backend/porting/python` for the C half |
| Rust | `crates/`, and `porting/rust` |
| Go | `go/`, and `porting/golang` |
| Java | `sdks/java` |
| JavaScript | `sdks/js` |

## Apps

| Folder | What it is |
|---|---|
| `apps/database` | the app for databases |
| `apps/dataset`, `apps/versions`, `apps/archive`, `apps/files` | the apps for tables, versions, archives and file systems |
| `apps/hub` | all of them in one window |
| `apps/desktop` | the program with a window of its own around them |
| `apps/terminal` | `vcol tui`, written in Rust |
| `packages/common` | the frame, controls, viewers and the connection that the apps share |

The pages are written with Angular, and `vcol app` serves them.

## Tests

`vcol/src/tests`: programs in C, scripts in Python, and `fuzz/`. The Rust parts have tests of their own in `vcol/src/backend/_safe`.

## Packaging

`packaging/` has recipes for vcpkg, Conan and Homebrew, and the logo. The files for containers are in `vcol/src/backend/porting/docker`.

---

[Back to the overview](README.md)
