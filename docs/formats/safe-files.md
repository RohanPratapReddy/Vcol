# Safe files

What a file from others may contain.

> **Status:** draft.

| | |
|---|---|
| made with | `safe=True` in the libraries |
| read with | `open_safe`, or any other call |


## Purpose

A `.vcol` file from a stranger is input that somebody may have built to do harm. A *safe file* is an ordinary `.vcol` file that uses only the simplest parts of the format. A small checker, written in Rust without `unsafe` code of its own, can prove every byte and every value of it before other code sees them.

`open_safe` takes only such files. No option goes around that. What it protects against and what not is said under [Security](../../SECURITY.md).

## Allowed parts

| | |
|---|---|
| layout | one image, or a table with changes, or a database that keeps to further rules |
| packing | none: the values stand as they are |
| types | bool, whole numbers, floats, chars, decimals, dates, bytes, texts, files, struct, complex, fraction, enum, and arrays of one shape |
| hidden columns | only those the types above need |
| optional | checksums of parts, a signature, a seal, repair bytes |

Not allowed are compressed columns, models, documents split into columns, trees, graphs, state machines, code, and old versions. Archives are never safe files.

## Checks before use

| mode | when | what is checked before the first value is given out |
|---|---|---|
| whole | small files | the file is copied to private memory and every byte and value is checked |
| in parts | files written with checksums of parts (`hashes=True`) | the description at open, each group of rows when it is read |

When a signature is asked for, it is checked first.

A file that is not in this class can still be opened in two ways: with `--untrusted`, by a separate process that can do nothing but send values back; or, when it is sealed, by somebody who says that they trust whoever sealed it.

## Limits

| | default |
|---|---|
| file, whole mode | 4 GiB |
| columns, partitions, images in a file | 65,536 each |
| one row, one column in a chunk | 16 MiB each |
| one group in parts mode | 64 MiB |

The caller can change them. All rules: [Safe files](layouts/safe-class.md).

---

[Back to the overview](README.md)
