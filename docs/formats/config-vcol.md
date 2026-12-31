# `Config.vcol`: configuration of a folder

What belongs to the data beside it.

> **Status:** draft, in development. This format is in no release yet.

| | |
|---|---|
| first bytes | as a `.vcol`, byte 53 = 4 |
| name | exactly `Config.vcol`, one for each folder |
| commands | `vcol config`, `vcol config out`, `take`, `rename`, `drop`, `check`, `tidy` |
| safe to delete | no: with it go rights, histories, lists of versions and lists of sets |


## Purpose

A table can have programs, pages, a history, versions and a signature. In place of a file for each of them, a folder has one file that holds them all.

```text
before                                       after
sales.vcol   sales.qvcol   sales.dvcol       sales.vcol
sales.vcol.hist   sales.ver.lku              sales.versions/
sales.versions/                              Config.vcol
```

The files inside keep their bytes and their checks. Whoever takes one out has the file that stood there before. A file beside the data, from an older version, is still read, and moves in with its next change. When both are there and differ, Vcol says so and guesses nothing.

Who moves `sales.vcol` by hand leaves its descriptions behind. `vcol mv` and `vcol cp` take them along, and so does a [package](pkg-vcol.md).

## The reserved name

- Data cannot be written under the name `Config.vcol`, and names that end in `.pkg.vcol` are kept for packages. Vcol refuses this before it reads or writes anything.
- Capital C, the rest small. `config.vcol` is an ordinary name. Where capitals do not count, as on Windows and most Macs, both would be the same file; Vcol looks for that and refuses to write over either of them.
- When `Config.vcol` is damaged or was replaced, the data can still be read but not written: there could be rights or triggers that nobody sees.

## Order in the file

```text
| header 384 | zeros | root A at 4096 | root B at 8192 | files and lists from 12288 .. |
```

There are two roots, written by turns. After a power cut the last good one counts, so there is the old or the new state and never a mixture.

## Header

Written once and never changed. It has a uid and a digest. Bytes: [`Config.vcol` and packages](layouts/config-and-packages.md).

## Entries

| kind | file | kind | file |
|---|---|---|---|
| 1 | `.ptn.lku` | 5 | `.vcol.hist` |
| 2 | `.ver.lku` | 6 | `.vcol.sig` |
| 3 | `.qvcol` | 7 | `.vcol.db` |
| 4 | `.dvcol` | 255 | any other description, such as `.vcol.save` |

Each entry has its name, place, length, time of the last change, a digest, and the uid of the data file that it belongs to. By this uid the programs, pages, history and notes of a data file are found, also when somebody has renamed the file by hand. At most 100,000 files, with names of at most 1,000 bytes.

## What never goes in

| | |
|---|---|
| data | `.vcol`, `.vcolx`, files of a set, files of versions |
| files of a running program | `.wal`, `.lock`, `.readers` and others: [Companions](companions.md) |
| what belongs to this computer | `.repl`, approvals, settings of the account |
| secrets | keys, passwords, `ucred.vcol` |

What a file in it held before a change stays in free room until the room is used again. `vcol config tidy` removes it at once.

---

[Back to the overview](README.md)
