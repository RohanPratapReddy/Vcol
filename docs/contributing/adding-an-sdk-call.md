# Adding a call to every SDK

From the C function to all languages.

> **Status:** draft.

Always begin in C, and end with all languages.

## C

1. Write the function, with a code as its result and a text in `err`.
2. Declare it in the public header, with a comment for callers: what it does, who owns the memory, which errors.
3. Test it in `vcol/src/tests`.

Work that takes long, or has many options, becomes a task in `workers/workport.c` as well: then every language has it at once.

## Python

`vcol/src/backend/porting/python/pyport.c` turns the values, `vcol/src/py/vcol.py` has the method with its text. Release the lock of Python around work in C.

## Rust

Declare the function in `crates/vcol-sys`, and write the safe call in `crates/vcol`. Handles close themselves; errors are a `Result`.

## Go

The call goes into `go/`. Pointers of Go must not be kept in C after the call.

## Java

The native half is in `porting/java`. Errors are a `VcolException`. What has to be closed is `AutoCloseable`.

## JavaScript

Every call that reads or writes a file has two forms: one that gives a promise, and one with `Sync`. Add its types to `index.d.ts`.

## Tests and documents

- The same small test in every language, with the same result.
- The page of each language, and the [table of features](../sdk/feature-matrix.md).
- The [C API](../reference/c-api/README.md).

If a language does not get the call, the table says so.

---

[Back to the overview](README.md)
