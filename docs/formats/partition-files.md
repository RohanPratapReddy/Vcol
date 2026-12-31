# Files of a partitioned table

The members of a set.

> **Status:** draft.

| | |
|---|---|
| files | `NAME.ptn.lku` in the [`Config.vcol`](config-vcol.md), and the data files beside it |
| first bytes of a data file | as a `.vcol`, byte 50 with bit 2 |
| commands | `vcol partitions` |
| safe to delete | no: each data file holds rows that stand nowhere else |


## Names

A table that is too large for one file, or that several programs write at once, can lie in many files: a *set*. Rows are cut in order, by ranges, by a hash or as the caller says; columns can be cut too. The whole set is opened by the name of its lookup file.

Data files are known by their header and not by their name. They can be renamed, and are then found again in the folder. A copy of one that lies in the folder gets a uid of its own with the next change of the set.

```sh
vcol partitions add sales.ptn.lku orders orders.csv --rows 1M     # files of a million rows
vcol partitions list sales.ptn.lku
```

## Header

Each data file is a complete `.vcol` file with a uid of its own and, behind that, the number of the partition, the id of the set, and a checksum. [Header](layouts/header.md) has the fields.

A data file can be read alone, but it shows only its own rows. It must not be changed alone.

## Lookups

`NAME.ptn.lku` says which rows and columns stand in which file, and optionally the smallest and largest values, so that a search opens only the files it needs. Its size follows from the number of files, not from the number of rows. It has repair bytes, up to 80 percent, and can be made again from the data files when it is lost. Bytes: [Sets of partitions](layouts/partition-sets.md).

## Changes

A change is written to the data files first and to the lookup file last. That last write makes it count, in all files at once: after a crash there is the old or the new state. Readers do not wait; there is one writer at a time for a set.

---

[Back to the overview](README.md)
