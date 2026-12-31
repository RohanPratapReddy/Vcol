# Configuration and packages

`Config.vcol`, and folders as one package.

> **Status:** draft for version 0.0.0. The commands on this page were run on Linux.

## What belongs in `Config.vcol`

A folder with data has at most one `Config.vcol`. It holds what belongs to the data and is not data: programs, pages, histories, lookup files of versions and partitions, signatures, times for saving. Vcol makes and reads it by itself.

What never goes into it: `.wal`, locks, the state of live copies, private keys, the file of users, and approvals of programs.

**When you copy data with ordinary tools, take `Config.vcol` along.** `vcol cp`, `vcol mv`, `vcol backup` and packages do it by themselves.

## Reading and changing it

```text
$ vcol config
name	kind	bytes	belongs to
items.ver.lku	versions	77592	items.vcol
items.vcol.hist	history	31336	items.vcol
items.vcol.save	autosave	59	items.vcol
```

`vcol config check` tests it. `out` copies a file out of it, `take` puts one in, `rename` gives one to other data. `drop` removes one: a history, or what belongs to data that are not there any more; everything else is part of its data. You may rename a data file by hand in its folder: what belongs to it is still found. A copy that you make by hand gets its own programs, pages and history before their first change.

## Making a package

```text
$ vcol pkg items.vcol
items.pkg.vcol
148 KB
besides the data, whoever gets it can read:
  older states of the data
  who changed what, and when
```

Read these lines before you send it. A package holds data, what belongs to them, and their versions, in one file. `vcol pkg folder -o march.pkg.vcol` takes a whole folder. Others can go on working meanwhile. A package is never changed; make a new one.

## Parts

`vcol pkg big.vcol --part 2G` makes `big-1-of-4.pkg.vcol` and so on. Every part has checksums and repair bytes of its own, so only a damaged one has to be sent again. Put all of them into one folder; they are read as one.

## Unpacking

```bash
vcol pkg list   items.pkg.vcol
vcol pkg check  items.pkg.vcol
vcol pkg unpack items.pkg.vcol folder
```

All of it is checked first, and nothing is written over. Programs in a package run only after you have [approved](programs.md#approval-before-anything-runs) them. Take `--untrusted` for a package from a stranger.

---

[Back to the overview](README.md)
