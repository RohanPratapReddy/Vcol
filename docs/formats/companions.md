# `.wal`, `.lock`, `.repl` and other companions

Files that Vcol makes for itself.

> **Status:** draft.

They begin with the name of the data file, for example `sales.vcol.lock`. Vcol removes most of them when the last program closes the file. After a crash they stay until the next time.

## Write-ahead log

`FILE.wal` holds commits that are confirmed but not yet in the file. It exists only for databases that have the log switched on. **It is part of the data.** It is emptied into the file at 4 MiB, after 1,000 transactions, or when the last program closes the file. Bytes: [Write-ahead log](layouts/database.md#write-ahead-log-filewal).

## Lock

| file | |
|---|---|
| `FILE.lock`, `FILE.lock.next` | the writers' turn: one writes, the others wait in order. The first also says which state is finished |
| `FILE.commit` | on Windows: which state is finished |
| `FILE.readers`, `FILE.readers.next` | who is reading, so that old bytes are not taken away too early |
| `FILE.rows` | locks on single rows |
| `NAME.qvcol.lock`, `NAME.qvcol.run.lock` | a change of the programs; the run of a text of commands |

A lock is a lock of the operating system. It ends with its program, so a file that is left over blocks nobody.

## Replication

`FILE.repl` says that the file is a copy of another one, or that it has copies, and how far they are. It belongs to this computer. Without it a replica no longer follows its source.

## Temporary files

| file | |
|---|---|
| `FILE.undo` | old bytes while a sealed file is changed. **Needed** to go back after a crash |
| `FILE.ckpt` | the last whole state, while a change is written. It is used to go back after a crash |
| `FILE.lease` | a lock that runs out by itself, for programs that ask for one |
| `FILE.new`, `.next`, `.part`, `FILE.stream-..` | a file that is being written, before it gets its name |
| `FILE.tx-..` | parts of a large transaction before its commit |
| `FILE.import/` | the report of an import, and the statements it left out |

## In Config.vcol

What belongs to the data lies in the [`Config.vcol`](config-vcol.md) of the folder: `NAME.qvcol` programs, `NAME.dvcol` pages, `NAME.avcol`, `NAME.vvcol` and `NAME.fvcol` [descriptions](layouts/descriptions.md) of an archive, of versions and of a file system, `NAME.vcol.hist` the history, `NAME.vcol.log` the [log](layouts/file-log.md), and the lookup files. Each says inside which file it is about, by the uid of that file: so it is found again after somebody gave the file another name. Only the history and the log can be thrown away with a command: `vcol history FILE discard`, `vcol filelog FILE discard`. Both are off until somebody switches them on.

## What can be deleted

| | |
|---|---|
| never | `.wal`, `.undo`, `.ckpt`, `.repl` |
| when no program has the file open | `.lock`, `.lock.next`, `.commit`, `.readers`, `.readers.next`, `.rows`, `.lease` |
| after you have read it | `.import/` |

There is seldom a reason to: opening and closing the file with Vcol cleans up. None of these files goes into a `Config.vcol` or a package.

---

[Back to the overview](README.md)
