# Vcol and other formats

When Vcol fits and when something else does.

> **Status:** draft for version 0.0.0. The sizes and times come from the project's own measurements; see [Measurements](benchmarks.md).

## Parquet and Arrow

| | Vcol | Parquet, Arrow |
|---|---|---|
| Read by other tools | no | by very many |
| Size | smaller than or equal to both in the project's 26 datasets | |
| Single rows and columns | usually faster | |
| Whole columns of long texts | slower, up to three times | faster |
| Writing | several times slower | faster |
| Changing rows | yes | by writing the file again |
| Checksums | always, read by default | optional or none |

Arrow is above all a layout in memory. Vcol gives tables to Arrow libraries and takes them from there.

## SQLite and other databases

| | Vcol | SQLite |
|---|---|---|
| Maturity | in development | decades of use |
| Tables for evaluation (few columns of many rows) | made for this | reads whole rows |
| Many small changes of single rows | slower | made for this |
| Documents, keys, versions, live copies | built in | with other tools |
| Readers during a write | never wait | depends on its mode |

A server such as PostgreSQL is better when many programs on many computers write at once.

## Archives

`vcol archive` packs similar files together and changes single files in place. `zip` and `tar` can be opened by everybody, everywhere. For passing on files to people without Vcol, take those.

## When not to use Vcol

- You need a format that is stable today.
- Other tools have to read the files directly.
- Many computers write to one file, or it lies on a network drive.
- Your work consists of thousands of small separate commits in a second.

---

[Back to the overview](README.md)
