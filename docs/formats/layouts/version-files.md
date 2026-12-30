# Versions beside a file

Bytes of the lookup file `NAME.ver.lku` and of the files with differences.

> **Status:** draft. The tables of fields of the lookup file are made from the source code; the other rules are those of the format specification.

Numbers are little-endian. "Refused" means that a reader does not use the file. MUST, MUST NOT and MAY are used as in RFC 2119.

## Diagram

```text
| header 144 | directory | sections | repair bytes | log record | repair bytes | ..     NAME.ver.lku
| complete version |  <-  | diff |  <-  | diff |                                        NAME.versions/
```

## Files

| file | what it is |
|---|---|
| `NAME.ver.lku` | the lookup file: all versions, branches and labels of one dataset |
| `NAME.versions/` | the files of the versions |

A version is either *complete* (an ordinary copy of the data) or a *diff* (only what changed against the version below it). A diff is a small [database file](database.md) with bits 2 and 3 of byte 51 set; a reader that is asked for data refuses it.

The lookup file lies in the [`Config.vcol`](../config-vcol.md) of the folder. One that stands beside the data is still read.

## Lookup file

It has the same form as that of a [set of partitions](partition-sets.md): header, directory, sections, repair bytes, log. "None" is a number with all bits 1.

### Header, 144 bytes

| offset | size | field | |
|---|---|---|---|
| 0 | 16 | `magic` | `vcol.ver.lku`, then 4 zero bytes |
| 16 | 16 | `version` | `v0001.0000.00000` |
| 32 | 16 | `family` | id of the family: random, the same in all its versions |
| 48 | 8 | `state` | one more with every record |
| 56 | 8 | `time` | time of it, ms since 1970 |
| 64 | 8 | `base_len` | length of the base |
| 72 | 8 | `next_version` | next version number; numbers are never given twice |
| 80 | 8 | `most_diffs` | most diffs in a row |
| 88 | 8 | `most_percent` | most bytes of diffs in a row, in percent of the complete file |
| 96 | 32 | `sha` | SHA-256 of the base, these 32 bytes as zero |
| 128 | 4 | `sections` | number of entries in the directory |
| 132 | 1 | `width` | as in a set of partitions |
| 133 | 1 | `h` | the hash table has 2^h slots |
| 134 | 2 | `zero` | 0 |
| 136 | 4 | `flags` | 0 |
| 140 | 4 | `ecc` | level of the repair bytes: 0, 20, 50, 80 |

### Sections

| number | section | bytes of a row |
|---|---|---|
| 1 | slots | 1, 2, 4 or 8 |
| 2 | branches | 96 |
| 3 | files | 168 |
| 4 | versions | 112 |
| 5 | labels | 40 |
| 6 | changes | 64 |
| 7 | texts | 1 |

### Branches, 96 bytes

| offset | size | field | |
|---|---|---|---|
| 0 | 4 | `id` | number of the branch: its row. Never used twice |
| 4 | 4 | `prime` | branch it was made from; none |
| 8 | 8 | `newest` | newest version |
| 16 | 8 | `stands` | version of the prime on which it stands; none without a prime |
| 24 | 8 | `work` | file index of its working file; none |
| 32 | 8 | `time` | last change, ms since 1970 |
| 40 | 8 | `made` | when the branch was made |
| 48 | 8 | `forward` | versions it has and its prime has not |
| 56 | 8 | `backward` | versions its prime has and it has not |
| 64 | 8 | `versions` | all versions that can be reached from the newest one, itself included |
| 72 | 8 | `name_off` | where the name begins in *texts* |
| 80 | 4 | `name_len` | its length in bytes |
| 84 | 4 | `flags` | below |
| 88 | 8 | `zero` | 0 |

Flags: 1 protected, 2 closed, 4 its working file is complete, 8 opened when none is named, 16 a stash, 32 removed. Versions that came by a merge count too.

### Files, 168 bytes

| offset | size | field | |
|---|---|---|---|
| 0 | 32 | `hash` | header hash: the digest of the header of the file ([Header](header.md#header)) |
| 32 | 32 | `id` | bytes 288 .. 319 of a version file, below |
| 64 | 8 | `size` | size of the file |
| 72 | 8 | `end` | logical end: without signature and repair bytes |
| 80 | 8 | `gen` | generation in its trailer; 0: one image alone |
| 88 | 32 | `end_hash` | hash of its end |
| 120 | 4 | `tail_crc` | CRC-32 of the 72 bytes before the logical end |
| 124 | 4 | `flags` | below |
| 128 | 8 | `state` | state of the family when it changed last |
| 136 | 8 | `time` | time of that, ms since 1970 |
| 144 | 8 | `name_off` | last known name in *texts*, relative to the folder; only a hint |
| 152 | 4 | `name_len` | its length |
| 156 | 4 | `tiles` | number of diffs that are laid over it directly |
| 160 | 8 | `current` | flag 64: index of the file it is laid over, always a smaller one; flag 32: of the current file; else none |

Flags: 1 container, 2 database file, 4 sealed, 8 removed, 32 a copy, 64 a diff, 128 a set of partitions, 256 an ordinary file without salt and id, 512 a working file.

### Versions, 112 bytes

| offset | size | field | |
|---|---|---|---|
| 0 | 8 | `number` | version number, from 1 |
| 8 | 8 | `file` | file index |
| 16 | 8 | `parent` | first parent; none |
| 24 | 8 | `base` | version whose complete file is at the bottom |
| 32 | 8 | `steps` | diffs over that one; 0: complete |
| 40 | 8 | `time` | ms since 1970 |
| 48 | 8 | `rows` | rows of all tables |
| 56 | 4 | `tables` | number of tables |
| 60 | 4 | `columns` | number of columns |
| 64 | 8 | `bytes` | bytes of all files that are needed to read it |
| 72 | 8 | `note_off` | note, then author, in *texts* |
| 80 | 4 | `note_len` | length of the note |
| 84 | 4 | `author_len` | length of the author |
| 88 | 4 | `flags` | below |
| 92 | 4 | `branch` | branch on which it was made |
| 96 | 8 | `second` | second parent, after a merge; none |
| 104 | 8 | `again` | version it was made again from; none |

Flags: 1 complete, 2 diff, 4 checkpoint, 8 removed, 16 keep, 32 merge.

### Labels, 40 bytes

| offset | size | field | |
|---|---|---|---|
| 0 | 8 | `version` | version; none: the label was taken away |
| 8 | 8 | `name_off` | where the name begins in *texts* |
| 16 | 4 | `name_len` | its length in bytes |
| 20 | 4 | `zero` | 0 |
| 24 | 8 | `time` | ms since 1970 |
| 32 | 8 | `zero2` | 0 |

### Changes, 64 bytes

| offset | size | field | |
|---|---|---|---|
| 0 | 8 | `version` | version |
| 8 | 4 | `table` | number of the table |
| 12 | 4 | `flags` | 1 new, 2 gone, 4 renamed, 8 rules changed |
| 16 | 8 | `rows_in` | rows that came |
| 24 | 8 | `rows_out` | rows that went |
| 32 | 8 | `cells` | cells that changed |
| 40 | 4 | `cols_in` | columns that came |
| 44 | 4 | `cols_out` | columns that went |
| 48 | 8 | `name_off` | `table`, or `database.table` |
| 56 | 4 | `name_len` | its length |
| 60 | 4 | `zero` | 0 |

Optional: what a version changed.

## The id of a diff, bytes 256 to 319

| offset | size | field |
|---|---|---|
| 256 | 32 | salt: random |
| 288 | 8 | version number |
| 296 | 16 | id of the family |
| 312 | 1 | kind of the dataset: 1 table, 2 database, 3 set of partition files |
| 313 | 1 | form of these 64 bytes: 1 |
| 314 | 2 | 0 |
| 316 | 4 | CRC-32 of bytes 288 .. 315 |

A complete version is an ordinary copy without these bytes. Its record stands beside it, in `NAME.versions/<number>.about`.

## Record `vcol.version`

An extension record of the file ([Metadata](metadata.md)), flags 0, in every diff; in a database file it stands in the head of the first database. With it the lookup file can be made again when it is lost.

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | `VER5` |
| 4 | 4 | flags: 1 complete, 2 diff, 32 merge |
| 8 | 8 | version number; 0 in a diff, where only the id at 288 has it |
| 16 | 8 | first parent; all bits 1: none |
| 24 | 8 | second parent, of a merge; all bits 1: none |
| 32 | 64 | diff: key of the file it is laid over; complete: 0 |
| 96 | 8 | time, ms since 1970 |
| 104 | 4 | length of the name of the branch |
| 108 | 4 | length of the author |
| 112 | 4 | length of the note |
| 116 | 4 | 0 |
| 120 | .. | branch, author, note, UTF-8, back to back |

The parent of a diff is always the file it is laid over. After a merge that is the first parent.

## Diffs

A diff is a **small database file** (byte 50 bit 5) with byte 51 bits 2 and 3 set. A database, because the added parts have different lengths: 500 new rows, 3 new prices and one new column do not fit into one table.

| Table in it | Content |
|---|---|
| `vcol.diff` | one row, column `list`: the [list](#the-list) |
| `t<table>.rows` | new rows, all columns of that table |
| `t<table>.c<column>` | new values of one column |
| `t<table>.e<column>` | in place of `.c<column>` when that is smaller: what changed inside of each cell, byte by byte ([below](#changes-inside-a-cell)) |
| `t<table>.new` | a new table, or new columns of a table |

- **Added** values are ordinary Vcol columns: every type, every compression, checksums and repair bytes as everywhere.
- **Taken away** is only a place and a number. No old value is stored.
- Names, types and rules that changed (a column renamed, a new check) stand as JSON in the note of `vcol.diff`: `{"renamed": [..], "types": [..], "rules": [..], "order": [..]}`. Unknown members are refused.

## The list

`DIF5`, number of groups u32, then the groups. A group = entries with the same sign, file, table and column.

**Head of a group, 24 bytes:**

| Offset | Size | Field |
|---:|---:|---|
| 0 | 1 | **sign: 0 added, 1 taken away** |
| 1 | 1 | what: 1 rows, 2 cells of one column, 3 a column, 4 a table, 5 cells of one column, changed inside (only sign 0; its values are in `t<table>.e<column>`) |
| 2 | 1 | bytes of a partition index: 0, 1, 2, 4, 8 |
| 3 | 1 | chunk levels: 0 .. 4, one byte each |
| 4 | 1 | bytes of a row index: 1, 2, 4, 8 |
| 5 | 1 | bytes of a number: 1, 2, 4, 8 |
| 6 | 2 | file: 0 the complete one, k the k-th diff behind it |
| 8 | 4 | table id |
| 12 | 4 | column index; all bits 1: all columns |
| 16 | 8 | number of entries |

**Entries**, field by field and not entry by entry, because equal things then stand together. Each field is padded to 8.

| Field | Bytes per entry |
|---|---:|
| partition index | 0, 1, 2, 4, 8 |
| chunk index, highest level first | 1 per level |
| row index inside the chunk | 1, 2, 4, 8 |
| how many rows follow without a gap | 1, 2, 4, 8 |

### The chunk address

It is the address of a [partition block](partitions.md#partition-block). Row `r` of a partition: `x = r - first row`; chunk `q = x >> a`; the digits of `q` to the base 256 are the level indices. Row inside the chunk: `x - (q << a)`. In a partition with a row map (grain `g` > 0) `q` comes from the map, and the row counts from the first row of that chunk.

| Levels | Chunks |
|---:|---:|
| 1 | 256 |
| 2 | 65,536 |
| 3 | 16,777,216 |
| 4 | 4,294,967,296 |

(The number of levels in the partition table of the [header](header.md#header) is one higher: it counts the rows as a level.)

In a diff over a set of partition files the first field is the file index in the `*.ptn.lku`, levels are 0, and the row index is the row inside that file.

### Example

`orders`, 1,000,000 rows, one partition, chunks of 16,384 rows (`a` = 14), so 62 chunks and 1 level. Rows 40,000 to 40,499 go away.

```text
q = 40000 >> 14 = 2          row inside = 40000 - 2 * 16384 = 7232
head:  sign 1 | what 1 | 1 | 1 | 2 | 2 | file 0 | table 1 | all columns | 1 entry
entry: partition 0 (1 byte) | chunk 2 (1) | row 7232 (2) | number 500 (2)      = 6 bytes
```

## Rules

1. All groups with sign 1 stand before those with sign 0, and are laid over first. Places of sign 1 are places in the files that are there **before** the diff.
2. Sign 0 has no partition and no levels: its row index is the place in the **new** version. Its values stand in the order of the entries, so no start is stored.
3. A changed value is an entry with 1 and one with 0 for the same cell. Both groups must have the same number of cells.
4. Entries of a group rise and do not overlap. A run may go on into the next chunks and partitions: the place is that of its first row.
5. For all columns at once, chunks differ between columns, so the address is the one in the visible column with the lowest number.
6. A column or a table taken away: `what` 3 or 4 with no entries.
7. A nested value that changes (struct, list, document split into columns, tree, picture) is replaced as a whole cell, unless its bytes are compared ([below](#changes-inside-a-cell)).
8. The writer takes the smallest widths that fit the group, or cuts one long run into several, whichever is smaller. The list itself is never compressed.

**Checked before anything is laid over:** the key and the hash of the end of the file below; levels and widths fit its partitions; every place and every run lies inside; the numbers with sign 0 are those of the tables in the diff; the rows of the result are those that the lookup file says. One mistake: the whole diff is refused.

**Why a place is enough.** The files below never change, and key and end hash are compared first. The old value can therefore always be read there. The other side of it: a diff alone cannot give back what it took away.

## Reading a version

1. The complete file, then the diffs 1, 2, 3 .. in order.
2. For each table one list of runs is made: "rows a .. b of file k". Only runs, never one entry per row.
3. A row is found by binary search in that list, a cell in the newest diff that has it.
4. Filters use the bounds of the chunks in every file; chunks from which everything was taken away are not read.
5. Nothing is written, nothing is unpacked to disk. Many readers can do this at once.

Cost: one more search and one more open file per diff. Therefore there is a limit for diffs in a row, `most_diffs` in the header.

## Changes inside a cell

Compared are the bytes of the **values** (as a reader gets them), not the compressed bytes of the file: there one changed letter alters a whole block. The place of the cell (table, column, partition, chunk, row) is its entry in the list; inside of the cell each change is

| Kind | Stored |
|---|---|
| removal | start, number of bytes that go |
| addition | start, number of bytes that come, these bytes |
| update | start, number that go, number that come, the bytes that come |

As bytes: `2`, the number of changes, then for each change three varints: bytes that stay the same since the last change (so the start), bytes that go, bytes that come; then all bytes that come, back to back. The kind follows from the numbers: none come = removal, none go = addition. What stays the same is not stored.

- Starts count in the value of the version **below**. A reader takes that value and lays the changes over it, only for cells that are asked for.
- The same bytes are used inside a file (`vcol.old.*`, [Changes and versions](containers.md#changes-and-versions)): there the value below is the next newer one, because a file keeps its newest state whole.
- Texts, documents and files have this form. Numbers, dates and arrays: the difference of each element, as [there](containers.md#changes-and-versions). Labels and nested values: the whole cell.
- A column is written like this only when it becomes smaller, and each cell is made back and compared before it is written. When pieces of a value changed their order, the form with copies is taken if it is far smaller.

**The added bytes are one group.** The table `t<table>.e<column>` has two columns: `changes` (the numbers of every cell), which is never compressed, and `added` (the bytes that come in, of all cells, back to back), which is packed in blocks. A reader finds the bytes of a cell by its end in the group and unpacks only the blocks with them.

---

[Back to the overview](README.md)
