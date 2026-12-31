# Sets of partitions

Bytes of the lookup file `NAME.ptn.lku` of a table that lies in several files.

> **Status:** draft. The tables of fields are made from the source code; the other rules are those of the format specification.

Numbers are little-endian. "Refused" means that a reader does not use the file. MUST, MUST NOT and MAY are used as in RFC 2119.

## Diagram

```text
| 512 bytes | own fields 64 | directory | sections | repair bytes | log record | repair bytes | log record | ..
|<-------------------- base -------------------->|
```

## Order in the file

A set of partitions is one lookup file `NAME.ptn.lku` and the files that hold the data. Every one of these is a complete `.vcol` file with a uid and an id in its header ([Header](header.md#header)). The lookup file says which rows and columns stand in which file.

- Bytes on the disk are the structs in memory: every field stands at a multiple of its width, and no row has holes. So the file can be mapped and used in place.
- The base is never changed in place. Changes go into the log.
- "None" is a number with all bits 1.

## Header

The first 512 bytes are those of [a file beside the data](header.md#header), with 7 at 53 and bits 0, 1 and 5 at 51.

| offset | size | field | |
|---|---|---|---|
| 112 | 32 | digest | SHA-256 of bytes 0 .. 511, these 32 as zero |
| 144 | 32 | digest | SHA-256 of bytes 512 up to the end of the directory |
| 176 | 32 | digest | SHA-256 of the sections |
| 256 | 64 | uid | of this lookup file |
| 384 | 64 | | 0: the set is known by its id |
| 448 | 8+8 | state, time | state of the base, one more with every change of the set; time of it, ms since 1970 |
| 464 | 8+8 | | start (576) and size of the directory |
| 480 | 8+8 | | start and size of the sections. Their end is the end of the base: repair bytes begin there, then the log |
| 512 | 16 | `set` | id of the set: random, the same in all its files |
| 528 | 8 | `next_part` | next partition number; numbers are never given twice |
| 536 | 8 | `limit_bytes` | a new file begins above so many bytes; 0: no limit |
| 544 | 8 | `limit_rows` | the same in rows |
| 552 | 4 | `sections` | number of entries in the directory |
| 556 | 1 | `width` | of a file index: 0, 1, 2, 3 for 1, 2, 4, 8 bytes |
| 557 | 1 | `h` | the hash table has 2^h slots |
| 558 | 2 | | 0 |
| 560 | 4 | `flags` | 1: old values are to be gone at once |
| 564 | 4 | `ecc` | level of the repair bytes in percent: 0, 20, 50, 80 |
| 568 | 8 | | 0 |

*Older lookup files* begin with `vcol.ptn.lku` and a header of 144 bytes, and their rows of files have 168 bytes, without the uid. They are read as before; the first change writes the file anew in this form.

## Directory

One entry of 32 bytes for each section: section u32, bytes of one row u32 (1 for plain bytes), offset u64, length u64, number of rows u64. Sections rise by number, begin at a multiple of 8 and follow without gaps. An unknown section is refused.

## Sections

| number | section | bytes of a row |
|---|---|---|
| 1 | slots | 1, 2, 4 or 8 |
| 2 | files | 232 |
| 3 | tables | 64 |
| 4 | columns | 32 |
| 5 | column sets | 24 |
| 6 | numbers | 4 |
| 7 | tiles | 72 |
| 8 | groups | 64 |
| 9 | zones | 40 |
| 10 | places | 40 |
| 11 | texts | 1 |

### Slots

A hash table from a file (header hash, then id) to its index. A slot is 0 (empty) or the index + 1; at most half of the slots are used. The first slot to look at is the top `h` bits of number x `0x9E3779B97F4A7C15` modulo 2^64, with the number from the first 8 bytes of the id; when it is taken, the next one, and after the last one the first.

### Files, 232 bytes

| offset | size | field | |
|---|---|---|---|
| 0 | 32 | `hash` | header hash: the digest of the header of the file ([Header](header.md#header)) |
| 32 | 32 | `id` | partition id ([Header](header.md#header)) |
| 64 | 64 | `uid` | which file it is; zeros: a file from before there were uids |
| 128 | 8 | `size` | size of the file |
| 136 | 8 | `end` | logical end: without signature and repair bytes |
| 144 | 8 | `gen` | generation in its trailer; 0: one image alone |
| 152 | 32 | `end_hash` | hash of its end |
| 184 | 4 | `tail_crc` | CRC-32 of the 72 bytes before the logical end |
| 188 | 4 | `flags` | below |
| 192 | 8 | `state` | state of the set when it changed last |
| 200 | 8 | `time` | time of that, ms since 1970 |
| 208 | 8 | `name_off` | last known name in *texts*, relative to the folder; only a hint |
| 216 | 4 | `name_len` | its length |
| 220 | 4 | `tiles` | number of its tiles; a copy has none |
| 224 | 8 | `current` | flag 32: index of the current file; else none |

Flags: 1 container, 2 database file, 4 sealed, 8 removed, 16 holds maps of groups, 32 a copy (an older state of another file).

### Tables, 64 bytes

| offset | size | field | |
|---|---|---|---|
| 0 | 4 | `id` | number of the table |
| 4 | 4 | `columns` | number of its columns |
| 8 | 8 | `first_column` | its first row in *columns* |
| 16 | 8 | `rows` | rows that are there now |
| 24 | 8 | `next_row` | next row id |
| 32 | 4 | `first_set` | its first column set |
| 36 | 4 | `sets` | number of column sets |
| 40 | 8 | `name_off` | in *texts*: name, then the name of its database, then the rule, back to back |
| 48 | 4 | `name_len` | length of the name |
| 52 | 4 | `db_name_len` | length of the name of the database; 0: none |
| 56 | 4 | `cut` | how it is cut: 0 in order, 1 ranges, 2 lists, 3 hash, 4 shuffled, 5 by the caller |
| 60 | 4 | `rule_len` | length of the rule: JSON as in [Storage](database.md#storage-partitions-dead-space) |

### Columns, 32 bytes

| offset | size | field | |
|---|---|---|---|
| 0 | 4 | `id` | number of the column |
| 4 | 4 | `dtype` | [type code](metadata.md#type-codes) |
| 8 | 4 | `set` | its column set |
| 12 | 4 | `flags` | 1: cells may be missing (null) |
| 16 | 8 | `name_off` | where the name begins in *texts* |
| 24 | 4 | `name_len` | its length in bytes |
| 28 | 4 | `table` | its table |

### Column sets, 24 bytes

| offset | size | field | |
|---|---|---|---|
| 0 | 4 | `table` | table |
| 4 | 4 | `columns` | number of columns |
| 8 | 4 | `first` | first column number, or a place in *numbers* |
| 12 | 4 | `flags` | 1: the column numbers follow each other from `first` |
| 16 | 4 | `first_tile` | first tile |
| 20 | 4 | `tiles` | number of tiles |

Columns that are always cut together. Section 6, *numbers*, holds the column numbers of the sets without flag 1, u32 each.

### Tiles, 72 bytes

| offset | size | field | |
|---|---|---|---|
| 0 | 4 | `file` | file index |
| 4 | 4 | `set` | column set |
| 8 | 8 | `first_row` | first row id; in a group: its first place |
| 16 | 8 | `row_ids` | number of row ids, those of deleted rows too |
| 24 | 8 | `rows` | rows that are there now |
| 32 | 8 | `first_local` | number of its first row inside the file |
| 40 | 4 | `db` | database number inside the file; none: the file is one table |
| 44 | 4 | `table` | table number inside the file |
| 48 | 8 | `image_off` | offset of the image that holds the whole tile; 0: open the table as usual |
| 56 | 8 | `image_len` | length of that image |
| 64 | 4 | `group` | group; none: a plain tile |
| 68 | 4 | `slot` | its place in the group |

A tile is a range of rows of one column set that stands in one file.

### Groups, 64 bytes

| offset | size | field | |
|---|---|---|---|
| 0 | 4 | `set` | column set |
| 4 | 4 | `kind` | 1 a formula says where a row is, 2 a map |
| 8 | 8 | `first_row` | first row id |
| 16 | 8 | `n` | number of row ids |
| 24 | 8 | `rows` | rows that are there now |
| 32 | 8 | `seed` | seed of the formula, else 0 |
| 40 | 4 | `files` | number of files `F` |
| 44 | 4 | `first_tile` | first of its tiles, one for each file |
| 48 | 4 | `map_file` | file with the map; none: there is none |
| 52 | 4 | `map_table` | number of the table with the map there |
| 56 | 8 | `zero` | 0 |

Rows that are scattered over several files.

### Zones, 40 bytes

| offset | size | field | |
|---|---|---|---|
| 0 | 4 | `tile` | tile |
| 4 | 4 | `column` | column number |
| 8 | 8 | `least` | smallest value |
| 16 | 8 | `most` | largest value |
| 24 | 8 | `nulls` | number of nulls |
| 32 | 4 | `kind` | 1 i64, 2 u64, 3 f64, 4 text: its first 8 bytes |
| 36 | 4 | `zero` | 0 |

Optional: they let a search pass over a file.

### Places, 40 bytes

| offset | size | field | |
|---|---|---|---|
| 0 | 4 | `tile` | tile |
| 4 | 4 | `column` | column number |
| 8 | 4 | `part` | partition number inside the file |
| 12 | 4 | `zero` | 0 |
| 16 | 8 | `first_local` | number of its first row |
| 24 | 8 | `off` | offset of the partition block |
| 32 | 8 | `len` | its length |

Optional, for sealed files.

## Log of changes

A change is one record at the end of the file: 32 bytes, then its items.

| field | type |
|---|---|
| `PLOG` | 4 bytes |
| CRC-32 of the rest of the record, begun with the CRC of the record before (the first: bytes 112 .. 115 of the header) | u32 |
| state | u64 |
| time | i64 |
| length of the items | u64 |

An item:

| field | type |
|---|---|
| section | u32 |
| what: 1 a row is put in place, 2 bytes come behind, 4 a [seal](seals.md#sets-of-partitions) | u32 |
| row number, or length so far | u64 |
| length | u64 |
| the bytes, padded with zeros to 8 | |

- Section 0 is bytes 528 .. 551, the next number and the limits. The hash table is never in the log: readers make it anew.
- Reading ends at the last whole record. The next writer cuts off what a crash left behind it.
- When the log is larger than 1 MiB and than a quarter of the base, the file is written anew beside the old one and takes its place in one step.

## Repair bytes

The base and every log record are followed by repair bytes of their own: a Reed-Solomon code in two directions, over GF(2^8) with the polynomial `0x11d`. The level says how much of the file, repair bytes included, may be lost: 0 (none), 20, 50 (the default) or 80 percent.

- They are read only when a checksum is wrong. What was mended goes through all checks again and counts only when the SHA-256 is right.
- A reader mends in memory. A writer puts the mended file in place of the damaged one and keeps that one.
- A guide of pieces of at most 512 bytes, each beginning with `PECC`, says what is broken. It is spread over the file, and its last pieces stand at the very end.
- They help against damage, not against somebody who changes the file on purpose: for that there are [seals](seals.md).

## Checks of a reader

- Sizes, sections and offsets lie inside the file; the SHA-256 of the base and the CRCs of the log are right.
- Every index leads to a row that exists. Partition numbers of current files differ.
- No cell is there twice and none is missing: the tiles and groups of a column set begin at row id 0, touch, and end at the next row id.
- Names have no `..`, no absolute path and no zero byte. A name is only a hint: a file is known by its key.
- The lookup file grants nothing. Every file of the set passes all its own checks when it is opened.

## When the lookup file is lost

Every image in a file of a set has the record `vcol.part`, which says what the file holds ([Safe files](safe-class.md#vcolpart-and-vcolparttable)). With these records the lookup file can be made again from the data files.

---

[Back to the overview](README.md)
