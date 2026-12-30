# `.pkg.vcol`: packages

A folder as one file, or as parts.

> **Status:** draft, in development. This format is in no release yet.

| | |
|---|---|
| first bytes | as a `.vcol`, byte 53 = 5; a part 6 |
| name | `NAME.pkg.vcol`; parts `NAME-1-of-3.pkg.vcol` |
| commands | `vcol pkg`, `vcol pkg list`, `check`, `unpack`, `join` |
| safe to delete | when its contents are elsewhere |


## Purpose

One file to send or to keep: the data, the `Config.vcol` that belongs to them, the files of the versions and, when asked for, logs. The data are taken in one state while others go on working, with every confirmed change.

```sh
vcol pkg sales.vcol                       # sales.pkg.vcol
vcol pkg list sales.pkg.vcol
vcol pkg unpack sales.pkg.vcol FOLDER
```

A package is not compressed again, because Vcol files are compressed already. Files of other kinds stay out and are named; for these there are [archives](archive.md).

**A package can tell more than the data:** old values in versions, names of people and computers in the history, formulas of pages. `vcol pkg` lists this when it ends. `--no-history` and `--no-versions` leave them out.

## Order in the file

```text
| header 320 | list | Config.vcol | file | file | .. | repair bytes |
```

Repair bytes are 5 percent unless `--repair` says otherwise. Bytes: [`Config.vcol` and packages](layouts/config-and-packages.md).

## Kinds

| kind | |
|---|---|
| 32 | `Config.vcol` |
| 33 | data |
| 34 | a version that holds only differences; those it needs are there too |
| 35 | a log, below `logs/` |
| 36 | `state.json`: in which state the data were when they were packed |

## Parts

`vcol pkg sales.vcol --part 2G` makes `sales-1-of-3.pkg.vcol` and so on, at most 10,000. Each part has its own header, checksums and repair bytes, so only a damaged one has to be sent again. Parts are found by their header and not by their name. A missing one is named. Reading works over all parts without joining them.

Parts are for the way only and cannot be changed. A table that lives in several files is something else: [Files of a partitioned table](partition-files.md).

## Unpacking

- A package can be opened in place, for reading only.
- `unpack` checks everything first. Then it compares all names with the target: when one of them is there already, nothing is written.
- Names cannot lead out of the folder.
- **Nothing in a package may run.** A `.qvcol` arrives without approval.
- For a package from a stranger there is `--untrusted`: the data are checked as [safe files](safe-files.md) before anything is written. Compressed data are not in that class, so most ordinary packages are refused this way.

## Limits

| | |
|---|---|
| files | 100,000 |
| parts | 10,000, of 64 KiB or more |
| not packed | keys, `ucred.vcol`, approvals, data that are encrypted with the users file |

---

[Back to the overview](README.md)
