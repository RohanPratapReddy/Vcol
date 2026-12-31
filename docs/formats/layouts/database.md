# Database files

Many databases with many tables in one file.

> **Status:** draft. The rules are those of the format specification. They have not been compared line by line with the code of a release.

Numbers are little-endian. "Refused" means that a reader does not use the file. MUST, MUST NOT and MAY are used as in RFC 2119.

A database file stands above [containers](containers.md): every table has segments, and new are only the lists above them.

## Where a table is

A table is found from the end of the file:

1. the trailer names the file root;
2. the file root names the database pages, and one of them the database root;
3. the database root names the table pages, and one of them the head and the segment list of the table.

## Structure

The file begins with the prefix of [Header](header.md#header) (bit 5 of byte 50, bit 1 of byte 51), 256 bytes, 320 with salt and id, or 384 with an identity; its digest covers only these. The first block may begin there.

```
trailer (72) -> file root -> database pages -> database root -> table pages -> head of a table (JSON, vcol.db block)
                                                                            -> segment list -> segments
```

Every block starts at a multiple of 8 and is named by offset, length and CRC-32 (as in [Container](containers.md#container), not CRC-32C). A commit writes new blocks behind the old ones, flushes, writes the trailer and flushes again.

## Trailer, version 5 (72 bytes, at the end of the file)

As versions 3 and 4 ([Container](containers.md#container)) up to offset 32; then:

| offset | size | field |
|---|---|---|
| 32 | 8 | offset of the file root (multiple of 8) |
| 40 | 4 | number of databases, at least 1 |
| 44 | 4 | number of database pages |
| 48 | 4 | number of pages of dead ranges ([Storage, partitions, dead space](#storage-partitions-dead-space)); 0 with file root version 1 |
| 52 | 4 | 0 |
| 56 | 4 | CRC-32 of the file root |
| 60 | 4 | CRC-32 of trailer bytes 0..60 |
| 64 | 8 | `TRLCVCLV` |

## File root, database page, database root

*File root:*

| offset | size | field |
|---|---|---|
| 0 | 4 | `VREG` |
| 4 | 4 | version u32: 2. Version 1 is read: its dead ranges stand in the file head ([Storage, partitions, dead space](#storage-partitions-dead-space)); the next commit writes version 2 |
| 8 | 16 | file id: random, made once |
| 24 | 4 | next database number (numbers are never used twice) |
| 28 | 4 | flags: 1 = small commits go to a WAL ([Write-ahead log: `<file>.wal`](#write-ahead-log-filewal)) |
| 32 | 8 | offset of the file head: JSON with what belongs to the whole file |
| 40 | 4 | its length |
| 44 | 4 | its CRC-32 |
| 48 | 8 | dead bytes in the file ([Storage, partitions, dead space](#storage-partitions-dead-space)) |
| 56 | 8 | salt of the WAL that is open, 0: none |
| 64 | .. | per database page 16 bytes: offset u64, entries u32, CRC-32 u32 |
| .. | .. | version 2: per page of dead ranges the same 16 bytes |

*Database page:* at most 64 entries of 64 bytes, rising by database number.

| offset | size | field |
|---|---|---|
| 0 | 16 | database id: random, made once |
| 16 | 4 | database number |
| 20 | 4 | flags: 0 |
| 24 | 8 | generation of this database: one more with every change in it |
| 32 | 8 | offset of the database root |
| 40 | 4 | its length |
| 44 | 4 | its CRC-32 |
| 48 | 8 | live bytes of its tables |
| 56 | 8 | hash of its name (BLAKE2b-64) |

*Database root:*

| offset | size | field |
|---|---|---|
| 0 | 4 | `VDBR` |
| 4 | 4 | version u32: 1 |
| 8 | 16 | database id, as in the page |
| 24 | 4 | next table number, counted per database, never used twice |
| 28 | 4 | number of tables, partitions counted; may be 0 |
| 32 | 8 | offset of the database head: JSON with name, default form and storage, free numbers for the program (`"app"`) |
| 40 | 4 | its length |
| 44 | 4 | its CRC-32 |
| 48 | 4 | number of table pages |
| 52 | 12 | 0 |
| 64 | .. | per table page 16 bytes: offset u64, entries u32, CRC-32 u32 |

## Table page: at most 64 entries of 96 bytes, rising by table number

| offset | size | field |
|---|---|---|
| 0 | 16 | table id: random, made once |
| 16 | 4 | table number |
| 20 | 4 | number of the table this is a partition of, `0xFFFFFFFF`: none |
| 24 | 8 | generation of this table: one more with every change of it |
| 32 | 8 | rows, may be 0 |
| 40 | 8 | offset of its segment list, or of the root of the list; 0: no segments |
| 48 | 4 | segments |
| 52 | 4 | column groups |
| 56 | 4 | CRC-32 of the list or of the root |
| 60 | 4 | CRC-32 of the head |
| 64 | 8 | offset of the head |
| 72 | 4 | length of the head |
| 76 | 4 | pages of the segment list; 0: the list is in one piece (tables that were not changed since file root version 1) |
| 80 | 8 | bytes of its segments |
| 88 | 8 | hash of its name (BLAKE2b-64): finds a table without reading all heads; the name in the head decides |

The segment list, its pages and its bounds are those of [Container](containers.md#container) and [List in pages](containers.md#list-in-pages) (flags 0 data, 1 change, 2 history), with the same checks, per table; only its pages need not stand next to each other. No two
live ranges in the file may overlap; opening checks that for the table that is opened, `verify` for all.

**Head of a table:** u32 length of the JSON, u32 length of the block, the JSON, the `vcol.db` block ([The `vcol.db` block](#the-vcoldb-block)). The JSON has the
name, the storage ([Storage, partitions, dead space](#storage-partitions-dead-space)), and the columns with their types **only while the table has no segment**: an image needs at least one row,
so an empty table lives in the registry alone. From the first row on the types come from the segments.

## The `vcol.db` block

One per table, in the head of the table ([Table page: at most 64 entries of 96 bytes, rising by table number](#table-page-at-most-64-entries-of-96-bytes-rising-by-table-number)). All numbers little-endian.

| offset | size | field |
|---|---|---|
| 0 | 4 | `VDB5` |
| 4 | 1 | version of this layout: 1 |
| 5 | 1 | `form`: 1 SQL, 2 NoSQL |
| 6 | 1 | `outer`: 1 table, 2 stream |
| 7 | 1 | `inner`: 1 structured, 2 unstructured, 3 both |
| 8 | 16 | table id: random, made once, never changed |
| 24 | 8 | schema version u64: from 1, one more with every change of the block |
| 32 | 4 | flags u32: 2 = a companion file is expected; others 0 |
| 36 | 4 | length of the body u32, at most 1 MiB |
| 40 | 8 | time of this schema version, i64, ms since 1970 |
| 48 | .. | body: UTF-8 JSON, no byte after it |

No checksum of its own: the head of the table is covered by one ([Table page: at most 64 entries of 96 bytes, rising by table number](#table-page-at-most-64-entries-of-96-bytes-rising-by-table-number)). The table id is the one of the registry.
A reader refuses the block when the layout version is higher than it knows, an enum or flag is unknown, or the length does not
fit. The table can then still be read, but not written.

**The body**

```json
{
  "name": "events",
  "key": ["id"],
  "unique": [["camera_id", "frame"], {"columns": ["split"], "test": ["eq", {"col": "verified"}, true]}],
  "columns": {
    "id":       {"not_null": true},
    "camera_id":{"not_null": true},
    "frame":    {"not_null": true},
    "verified": {"default": false},
    "split":    {"not_null": true, "values": ["train", "val", "test"]},
    "risk":     {"values": ["low", "medium", "high", "critical"], "ordered": true},
    "emb":      {"shape": [1536]}
  },
  "checks": [
    {"name": "confidence_range", "test": ["between", {"col": "confidence"}, 0, 1]},
    {"name": "has_version",      "test": ["not_null", {"col": "meta", "path": ["schema_ver"]}]}
  ],
  "view": {
    "select": [{"col": "id"}, {"col": "risk"}, {"col": "meta", "path": ["camera", "zone"], "as": "zone"}],
    "where": ["not_null", {"col": "risk"}]
  }
}
```

- Every member is optional. An unknown member makes the block read-only for that program: it may be a rule it cannot check.
- **Types are not repeated.** They are in the segments; two places could disagree. Columns are named, and every name must exist.
- `key`: at most one, not null and unique. `ordered`: the list is the order, lowest first.
- `foreign` (not in the example): `{"columns": ["camera_id"], "table": 7, "to": ["id"], "on_delete": "restrict"}`, for tables of the
  same database, by table number so that a new name breaks nothing.
- A default is used when an insert leaves the column out, not when it says null.
- An entry of `unique` is a list of columns, or `{"columns", "test"}`: then it holds only among the rows for which the test is true.
- `"computed": {"as": text, "from": [columns]}` of a column: its value is made from the others of the row whenever the row is written, and is stored. It cannot be written directly. A program that does not know the member may read the table, not write it.
- **Tests are a small tree, not SQL text.** The block needs no SQL parser, SQL and NoSQL share it, and it cannot run code.
  Operators: `and or not`, `eq ne lt le gt ge between in`, `is_null not_null`, `prefix`, `length`, `type` (of a JSON value).
  At most 256 nodes, 32 deep. As in SQL, a check that comes out as "unknown" because of a null passes.
- The main view has columns, paths and one test. Joins, groups and further views belong outside.
- `"as"` of a column: what the stored values stand for where the file has no type of its own, for example `{"as": "bytes"}`,
  `{"as": "uuid"}`, `{"as": "decimal", "digits": 38, "places": 10}`. `"source"`: the type it had in another database
  (`"timestamptz"`), for the way back; it is a note and no rule.
- Integers beyond i64 and decimals are written as text, so that nothing is rounded.

## Storage, partitions, dead space

- `"storage"` in the head: `{"layout": "contiguous" | "chunked", "chunk_bytes", "partition_rows", "level"}` or `{"layout": "partitioned", "by", "kind": "range" | "list" | "hash", "step", "parts", "part": {..}}`. It takes effect with the next fold.
- A partition is a table of its own, named `table#part`, with its parent's number in its entry, `{"name", "bounds": {"low", "high"}}` as its head and a copy of the block under its own id. The parent has no segments. `high` is not included. Range: the start of the step (`2024-05`, `3000`, `null`); list: the values as text, joined by `/`, with `%XX` for bytes that would be misread (`%00` alone: null); hash: BLAKE2b-64 of the key columns modulo `parts`.
- A key of a partitioned table contains its partition columns.
- A fold writes one new segment behind the others; the old ones are dead. Dead ranges stand in pages of their own: 1 to 256 pairs offset u64, length u64 (at least 1), rising over all pages and never overlapping. A commit writes only the pages that changed. The pages of a segment list that a commit replaces are dead ranges too, because a bound can be a deleted value; so are the lists of the older generations when a plain file becomes a database file. In file root version 1 they stand in the file head as `"dead": [[offset, length], ..]`. They are overwritten with zeros once nobody holds `<file>.readers` or `<file>.readers.next`. A reader holds one of the two shared, before it looks at the file; it takes the second when the first is held alone for more than 20 ms. A writer looks at both, each alone for an instant, after its state is on the disk.

- A writer may use a dead range again: only one that nobody can read any more and that is all zeros, so that the state on the disk calls it dead. The first bytes of what is written there are on the disk before the rest, otherwise a crash could leave a range that looks wiped and is not. The writer does this for ranges of 4096 bytes and more, starts at a multiple of 4096 and takes the smallest range that fits. It does not do so while `<file>.repl` is there: replicas are sent only what is appended.

## Write-ahead log: `<file>.wal`

Only with flag 1 of the file root. Header, 64 bytes: `VWL5`, version u32 1, file id (16), salt u64, generation u64, u64 0, number of the first transaction u64, u32 0, CRC-32 of the 60 bytes before. The salt is the one in the file root; a file whose root names a salt without such a log is refused.

Records, padded to 8 bytes: kind u8, three zero bytes, CRC-32 (of the salt, the CRC of the record before, this head without the CRC, and the payload), transaction u64, length of the payload u64, table u32, database u32, payload.

| kind | payload |
|---|---|
| 1, a segment | flags u32, group u32, row_start u64, nrows u64, CRC-32 of its footer u32, u32 0, then the image |
| 5, a commit | per changed table 40 bytes: database u32, table u32, rows u64, generation u64, generation of the database u64, groups u32, u32 0 |

Records count up to the last valid commit. Changes of 1 MiB and more go to the file itself. A checkpoint, at 4 MiB or 1000 transactions, before such a change, on command or at a clean close, moves the segments into the file.

## Addresses and rules

The address of a table is `file`, byte 0x1F, `database`, byte 0x1F, `table`. Functions that take the path of a table take an address too, and the rules hold for all of them: they are tested inside the commit, under the writers' lock, on the newest state. Both sides of a foreign key may be written in any order within one commit.

## Companion file: `<file>.db`

This file lies in the [`Config.vcol`](../config-vcol.md) of the folder, with the same bytes. One that stands beside the data is still read; its next change moves it in.

`{"vcol.db": 1, "file": id, "databases": {id: {"name", "note", "tables": {id: {"name", "version", "note"}}}}}`. What does not belong inside: triggers, views, checks beyond the test tree. This library runs nothing of it.

The note of a database holds its views, `{"views": {name: ..}}`: `{"sql": text}` for a view of SQL, `{"on": collection, "pipeline": [..]}` for one of documents. They are read by the commands of this library only when somebody names them.

**Keys.** A database of keys is one table: key, type, value, time of expiry. The value of a hash is a JSON list of `[field, value]`; a field that expires has the time as a third member, `[field, value, ms since 1970]`. An estimated count (`PFADD`) is a text that begins with `VHLL` and the byte 1. A packet of `DUMP` begins with `VKEY1`; both forms are Vcol's own.

**Collections of documents** keep what the commands on documents know in `"app"` of the block: `"validator"`, `"indexes"` (as given to `createIndexes`), and

| member | meaning |
|---|---|
| `"expireAfterSeconds"` of an index on one field | a document whose date in that field (of a list: the earliest) is that old is gone. Commands on documents do not show it from that moment on; what is left in the file goes with later writes: those that are met, all of them at most once a minute. Until then SQL and other ways of reading the table still see it |
| `"capped": true, "size", "max"` | after a write the oldest documents go until the rest has at most `size` bytes (as JSON text, with `_id`) and `max` documents |
| `"timeseries": {"timeField", "metaField", "granularity"}`, `"expireAfterSeconds"` | every document has a date in `timeField`, by which it can expire. The other members are kept and change nothing |

## Tables changed inside a transaction, locks on rows, temporary tables

- **A state nobody else sees.** The first command of a transaction that creates or changes a table takes the lock of the writers. The state it makes is written behind the end of the file like any other, but its trailer begins with `VCLL` and ends with `TRLCVCLL`, so that nobody else takes it for a finished one (nothing of it is flushed yet: after a power cut the trailer can be there without the rest), followed by 8 bytes that are no trailer, and the note in `<file>.lock` goes on naming the state before it: others read that one. Every later step of the transaction writes another such state. The commit publishes the last one; after a rollback, or the death of the program, the next writer cuts everything behind the published state off.
- **One set of flushes for many commits.** Without a log, when threads of the same program already wait for the lock, a commit is written as such a state and the lock goes to the next thread together with it. The last one (at most 64, 16 MiB, 50 ms) publishes for all; until then nobody is told that a commit is made. If the publishing fails, none of them is made. Not with a replica or a history.
- **`<file>.rows`** has no content. A lock on a row is a lock of the system on one byte of it: `(t mod 2^30) * 2^32 + h mod 2^32`, with `t` the first 8 bytes of the table id (of the table, for a partition) and `h` the BLAKE2b-64 of the key of the row, or of all its values when the table has no key. Exclusive for `FOR UPDATE`, shared for `FOR SHARE`. A transaction with more than 4096 locks takes the whole range of a table. Whoever updates or deletes a row looks, with the lock of the writers, whether somebody else has its place. Two rows with one place only wait for each other. The file can be deleted when no program has the database open.
- **Temporary tables** are in a second database file beside the first, which belongs to one connection and is deleted with it.

## The log of changes

A collection whose block has `"app": {"changeStreamPreAndPostImages": {"enabled": true}}` writes each change into the collection `system.changes` of its database, in the same commit. A reader that does not know this rule must not write to such a collection. One document per change, in the order of the commits:

- `_id`: `{"_data": <32 hex digits>}`: 16 of the time in ms, 8 of the place within its commit (from 0), 8 random ones, the same for one commit;
- `op`: `insert`, `update`, `delete`; `tab`: the id of the table (32 hex digits); `db`, `coll`: names at that time; `wt`: the time;
- `key`: the `_id`; `before`, `after`: the whole document, where there is one. A change that changes nothing is not written.

A token given to a program is the `_data`, followed by the id of the table when the stream is about one collection. `t` and 31 hex digits (ms) in place of the first 32: the log was empty then. Changes older than the index `wt_1` of the log says (`expireAfterSeconds`, 604800 when it is made) are taken out with later writes; the newest of them stays, since programs that wait stand there. Dumps leave the log out unless it is named.

---

[Back to the overview](README.md)
