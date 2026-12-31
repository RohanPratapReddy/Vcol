# What each SDK offers

The same features side by side.

> **Status:** draft for version 0.0.0. Every row was compared with the source code of the SDKs.

**yes**: a call of its own. **task**: as a [task](#operating-it), with options in JSON. **—**: not there. What an SDK does not have, the [program `vcol`](../reference/cli/README.md) can do from every language.

## Tables

| | C | Python | Rust | Go | Java | JavaScript |
|---|---|---|---|---|---|---|
| Write, append, update, delete, upsert | yes | yes | yes | yes | yes | yes |
| Many changes as one (`apply`) | yes | yes | yes | yes | yes | yes |
| Read columns, ranges of rows | yes | yes | yes | yes | yes | yes |
| Search by value, filter with several tests | yes | yes | yes | yes | yes | yes |
| Search inside documents | yes | yes | yes | yes | yes | yes |
| Read in batches, write in batches | yes | yes | yes | yes | yes | yes |
| One long value in pieces | yes | yes | yes | yes | yes | yes |
| Add columns | yes | yes | — | — | yes | yes |
| Remove columns | yes | yes | yes | yes | yes | yes |
| Table from CSV or JSON lines | task | yes | task | task | yes | yes |
| Excel files (`.xlsx`) | yes | yes | yes | yes | yes | yes |
| Parquet | — | with pyarrow | — | — | — | — |
| Arrow streams | yes | yes | — | — | — | — |
| pandas, NumPy, PyTorch | — | yes | — | — | — | — |
| A column into the memory of an NVIDIA card | yes | yes | yes | yes | — | — |
| Several tables in one file; tables cut into many files | yes | yes | yes | yes | yes | yes |
| Formulas, groups, pivots, data of charts | yes | yes | yes | yes | yes | yes |

## Databases

| | C | Python | Rust | Go | Java | JavaScript |
|---|---|---|---|---|---|---|
| SQL with parameters | yes | yes | yes | yes | yes | yes |
| Transactions, savepoints | yes | yes | yes | yes | yes | yes |
| Document commands | yes | yes | yes | yes | yes | yes |
| Key commands | yes | yes | yes | yes | yes | yes |
| Write-ahead log, checkpoint, vacuum | yes | yes | yes | yes | yes | yes |
| Backup while others work | yes | yes | yes | yes | yes | yes |
| Dumps of other databases, in and out | yes | yes | yes | yes | yes | yes |
| Triggers, functions, procedures: save, check, approve | yes | yes | yes | yes | yes | yes |

## Archives and file systems

| | C | Python | Rust | Go | Java | JavaScript |
|---|---|---|---|---|---|---|
| A folder as one file | yes | yes | yes | yes | yes | yes |
| A file system in one file | yes | yes | yes | yes | yes | yes |
| Code in it, with the Git you installed | yes | yes | yes | yes | yes | yes |

Rust and Go have calls of their own for folders, files and versions; rights, users and tenants go through `ask` there, with options in JSON.

## Viewers

| | C | Python | Rust | Go | Java | JavaScript |
|---|---|---|---|---|---|---|
| Text, Markdown, bytes, Word, PDF, tables, pictures, sound | yes | yes | yes | yes | yes | yes |
| Open a file of a `.vcol` in its own program, and take it back | yes | yes | yes | yes | yes | yes |
| The LibreOffice and ffmpeg you installed | yes | yes | yes | yes | yes | yes |
| Search with patterns in files, archives, file systems, tables | yes | yes | yes | yes | yes | yes |

## Safety

| | C | Python | Rust | Go | Java | JavaScript |
|---|---|---|---|---|---|---|
| Open a file from somebody else (`open_safe`) | yes | yes | yes | yes | yes | yes |
| Check a seal while opening | yes | yes | yes | yes | yes | yes |
| Make keys | yes | yes | — | — | yes | yes |
| Signature in a file beside it | yes | yes | task | task | yes | yes |
| Signature inside the file | yes | yes | yes | yes | yes | yes |
| Encrypt a file with 32 secret bytes | yes | yes | yes | yes | yes | yes |
| Repair bytes | yes | yes | yes | yes | yes | yes |
| Permissions of a file | yes | yes | yes | yes | yes | yes |

Seals are made with the program: `vcol seal`.

## Versions

| | C | Python | Rust | Go | Java | JavaScript |
|---|---|---|---|---|---|---|
| Versions inside a file: keep, open, compare, restore | yes | yes | yes | yes | yes | yes |
| Changes that can be undone for some days | yes | yes | yes | yes | yes | yes |
| Branches beside a file: commit, merge, compare | yes | yes | yes | yes | yes | yes |

## Operating it

| | C | Python | Rust | Go | Java | JavaScript |
|---|---|---|---|---|---|---|
| Tasks on the threads of the library | yes | yes | yes | yes | yes | yes |
| Log, measurements | yes | yes | yes | yes | yes | yes |
| Audit trail | yes | yes | yes | yes | yes | yes |
| Crash reports | yes | yes | yes | — | — | — |
| History of a file | task | yes | yes | yes | yes | yes |
| Autosave | task | yes | yes | yes | yes | yes |
| Files on another machine (`vcol net serve`) | task | task | task | task | task | task |

A task is one call with a name and options in JSON, for example `{"op": "count", "path": "sales.vcol"}`. It is called `vcol_port_work` in C, `vcol.work` in Python and JavaScript, `vcol::workers::start` in Rust, `vcol.Work` in Go and `Workers.start` in Java.

Replication, and the service for the browser, are commands of the program: see [commands for databases](../reference/cli/databases.md) and [the program itself](../reference/cli/program.md).

---

[Back to the overview](README.md)
