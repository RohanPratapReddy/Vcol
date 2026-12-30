# File types

Every ending in one table.

> **Status:** draft for version 0.0.0. More: [File types](../formats/README.md).

## Files you make

| Ending | What it is |
|---|---|
| `.vcol` | a table, several tables, a database, an archive or a file system |
| `.vcolx` | an encrypted file |
| `.pkg.vcol` | a package: data and what belongs to them |
| `.dvcol` | summaries, inputs, sheets and pages of data |
| `.qvcol` | programs, users and rights of a database |
| `.ptn.lku` | the lookup file of a table in many files |
| `.key`, `.pub` | a private and a public key |

## Files that Vcol makes beside them

| Name | What it is |
|---|---|
| `Config.vcol` | what belongs to the data of a folder |
| `NAME.vcol.wal` | confirmed commits that are not yet in the file |
| `NAME.versions/` | versions beside the file |
| `NAME.vcol.sig` | a signature |
| `NAME.vcol.hist` | the history |
| `NAME.vcol.repl` | the state of a live copy |
| `.lock`, `.readers`, `.rows`, `.commit` | locks |
| `.undo`, `.ckpt`, `.next`, `.tx-..` | a change that is being made |
| `ucred.vcol` | the users of this installation, in the data folder |

## What to back up

The data, `Config.vcol`, `NAME.versions/`, `NAME.vcol.sig`, and your keys, those in another place. `vcol backup` and `vcol pkg` take care of `.wal`.

## What can be deleted

| | |
|---|---|
| never | `.wal`, `.undo`, `.ckpt`, `.repl` |
| when no program has the file open | the locks. There is seldom a reason: opening the file cleans up |
| after a decision | `NAME.versions/`, `NAME.vcol.hist`: the past of the data |

---

[Back to the overview](README.md)
