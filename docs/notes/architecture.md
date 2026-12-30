# Architecture

How the parts fit together.

> **Status:** draft for version 0.0.0.

## One core, thin SDKs

```text
 Python   Rust   Go   Java   JavaScript        program vcol     page of vcol app
    \       |     |     |        /                  |                  |
     \______|_____|_____|_______/                   |         service (in vcol)
                    |                               |                  |
                    +-----------  C library libvcol  ------------------+
                                        |
                              checks in Rust (_safe)
```

A rule for all of it: logic is in C, the checking of bytes from strangers in Rust, and the packages only pass calls on. So every language gives the same results.

## Modules of the C library

The compiler sees one file, `vcol.c`, which includes the others in the order in which they need each other.

| Folder in `vcol/src/backend` | What it does |
|---|---|
| `core`, `codec`, `parse` | base, compression, reading of texts such as JSON |
| `read`, `write`, `table` | tables: reading, writing, changing |
| `db` | databases, SQL, documents, keys, programs |
| `fs` | file systems and mounting |
| `kernels` | fast loops for each kind of processor and card |
| `workers` | tasks and threads |
| `safe`, `_safe` | the way to the checks in Rust |
| `utils` | versions, seals, packages, network, archives and more |
| `logging` | logs, audit trail, crash reports |
| `porting` | the halves of the packages that are written in C or belong to a language |
| `cmd` | the program |

## The checks in Rust

[Safe files](../formats/safe-files.md) are read first by a reader in Rust without `unsafe` code. Only what it accepts reaches the C code. The same holds for messages between processes, file systems from strangers, and add-ons. A second reader in C, written without shared code, compares both in the tests.

## Program, app and service

`vcol` is the library with a command line. `vcol app` starts a service in the same program and opens a page, which talks to it by [messages](../reference/app-protocol.md). `vcol net serve` is another service, for other computers, with a [protocol of its own](../reference/network-protocol.md).

## Processes and threads

- Different processes can use one file. Locks of the operating system order the writers; readers take none that a writer waits for.
- Inside a process, tasks run on threads that the library starts when they are needed and ends when they are idle.
- Files from strangers and add-ons are unpacked in processes of their own that may do almost nothing.

---

[Back to the overview](README.md)
