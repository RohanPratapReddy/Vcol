# Coding style

How the code is written.

> **Status:** draft.

Write like the code around you. What follows describes the code that is there.

## C

- C11 with the extensions of GCC, compiled with `-Wall -Wextra -Werror`.
- A module is a `.c` file that `vcol.c` includes. What is only for the inside is `static`.
- Functions that can fail return 0 or a `VU_E_` code and write a text into `err`.
- Never trust a number from a file: test it before memory is taken or an offset is used.
- No global state that two calls could share without a lock.
- `goto` only to the end of the function, to give memory back.

## Rust

- The reader of safe files has `#![forbid(unsafe_code)]`. The bridge to C is the only place with `unsafe`, and says at each one why it holds.
- No `unwrap` on anything that came from outside.
- `cargo build --locked`: versions change only on purpose.

## SDKs

- **No logic.** A package turns values of its language into those of C and back. If you need an `if` about data, it belongs into C.
- Names follow the language: `deleteRows` in Java, `delete_rows` in Python.

## Comments

- Say why, or what a caller has to know; not what the line does.
- The header of a file says what it is for.
- No names of people, no dates, no remarks about who asked for it.

## Names

Each module has its own beginning, such as `vdb_` for databases or `vsl_` for seals. Public names in C begin with `w5`, `v9_`, `vu_`, `vdb_` or `vcol_`. New ones must not collide with those of systems.

---

[Back to the overview](README.md)
