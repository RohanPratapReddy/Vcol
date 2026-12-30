# Containers, changes and versions

A file that grows: appended rows, added columns, changes and old versions.

> **Status:** draft. The rules are those of the format specification. They have not been compared line by line with the code of a release.

Numbers are little-endian. "Refused" means that a reader does not use the file. MUST, MUST NOT and MAY are used as in RFC 2119.

A change never touches the bytes that are there. It writes new images behind the old end, then a new list, then a new trailer.

## Diagram

```text
| segment 0 | segment 1 | list | trailer | segment 2 | list | trailer |
  first image   generation 1               generation 2 (the last counts)
```

## Container

A seal can stand behind the last trailer ([Seals](seals.md#seals)). A reader takes it off the end before it looks for the trailer.

A container is a file that holds a sequence of complete images, **segments**, followed by a list of them and a trailer. Appending rows or adding columns writes new segments, a new list and a new trailer after the last byte of the file; no byte that is already there is changed, moved or reinterpreted. A segment is an ordinary file (header, data, master table, footer) that happens to lie inside a larger file, so it carries its own dictionaries, zone maps, filters, counts and checksums: a chunk of appended rows is self-contained. A reader opens a segment as the byte range `[off, off + len)` of the file (`off` a multiple of 8).

```
[ segment 0 | (pad) segment 1 | ... | list | trailer(72) | (pad) segment k | ... | list | trailer(72) ]
  image                                      generation 1                         generation g (the last)
```

A file that was written as a plain file becomes a container by its first append: segment 0 is the original file, byte for byte, and the first trailer follows the new segments. A container begins like any `.vcol` file but ends with `TRLCVCLV` instead of `FLCVFCLV`.

Writers make trailer version 6: the list stands in pages ([List in pages](#list-in-pages)). Versions 3 and 4 have the list in one piece, as described here; readers read them, and the next append writes version 6. Version 4 (3 with flagged segments) is described in [Changes and versions](#changes-and-versions), version 5 (many tables in one file) in [Database files](database.md).

**Trailer (72 bytes, at the end of the file).**

| Off | Size | Field |
|---|---|---|
| 0 | 4 | `VCLT` |
| 4 | 2 | version (3, 4 or 6) |
| 6 | 2 | reserved (0) |
| 8 | 8 | file size (the end of this trailer) |
| 16 | 8 | generation number (1 for the first trailer, then one more each) |
| 24 | 8 | end of the previous generation: the size of the file before this append (for generation 1 the size of the original plain file, which is segment 0) |
| 32 | 8 | offset of the segment list, in version 6 of its root (multiple of 8) |
| 40 | 4 | number of segments `n` |
| 44 | 4 | number of column groups |
| 48 | 8 | total rows |
| 56 | 4 | CRC-32 of the segment list, in version 6 of its root |
| 60 | 4 | CRC-32 of trailer bytes 0..60 |
| 64 | 8 | `TRLCVCLV` |

**Segment list** (`n` entries of 48 bytes, ending exactly where the trailer starts): `off`, `len`, `row_start`, `nrows` (u64 each), `group` (u32), `flags` (u32, 0), `footer_crc` (u32: CRC-32 of the segment's last 72 bytes, which binds the list to the segment's master checksum), reserved (u32, 0). The list holds every segment of the file, the older ones first, unchanged.

**Column groups.** The segments of one group hold the same columns, in the same order and with the same decoded types, and tile the rows `0..total` in order (the first starts at row 0, each next starts where the previous ended). Several groups hold different columns of the same rows: adding columns appends one segment holding only the new columns for all existing rows, as a new group; appending rows afterwards writes one segment per group. A column name is in exactly one group. A segment never refers to another segment.

**Reader checks** (a failed check rejects the file): the trailer fields and both CRCs; the list ends where the trailer starts; every entry lies inside `[0, list offset)`, the entries do not overlap, `row_start + nrows` is within the total, the group number is below the group count, `flags` and the reserved field are 0, and `footer_crc` matches the segment's footer; every group tiles the rows; each segment opens as an image with `nrows` rows; the segments of a group agree on column names, order and decoded types (a column may be stored scaled in one segment and plain in another when both decode to the same type). The last two checks may wait until a segment is first used: then damage in a segment that nobody reads does not stop the file from opening, reading that segment fails, and `verify` finds it. The first segment of every group is checked at once. A reader never repairs a file: one that does not end in a trailer or a footer is refused.

**Full check (`verify`).** Walks the chain: the previous end of each generation is the end of an earlier valid trailer, or (for generation 1) of segment 0; each older list is a prefix of the next; every byte of the file is a segment, a list or trailer of some generation, or zero padding; every segment passes the checks of an image.

**Appending.** The writer takes the writers' lock (`<file>.lock`, one at a time, first come, first served: who waits draws a number in `<file>.lock.next`) and writes a mark into `<file>.lock` (on Windows `<file>.commit`): 32 bytes, `VNP1`, u32 CRC of the boot id (0: not known), u64 length of the last finished state, u64 number (odd while a writer is at work, larger with every step), u32 CRC-32 of the last 72 bytes of that state, u32 CRC-32 of bytes 0 to 27. Readers take no lock: with an odd number whose length and CRC fit the file they read that state, else the whole file, and look at the number again. A writer that died leaves it odd; the next one cuts the file back to that length. It checks that the file still ends where it started, then writes, in this order: the new segments, the new list, then (after the data is on disk) the trailer. A crash before the trailer is complete leaves a file that does not end in a valid trailer; readers use the mark, and without one they refuse it and `repair` fixes it. The mark is never flushed, so after a crash of the system the one on the disk can be older than finished changes: when the boot id is another one, readers and the next writer take the last whole trailer behind the length in the mark, if there is one. The trailer itself is flushed after the lock is given back; whoever made the change is told only then. The segments of a group stand in the list in the order of their rows. Rows are appended in the types of the existing columns (a type change is refused before anything is written); a text column in a chunk without any value is written as a text column. Compaction rewrites a container as one plain VCL9 file.

**Joining small segments** (a writer may do it; nothing in the format shows it). With a WAL the writer joins those that are still in the WAL right before a checkpoint copies them, so the single ones never reach the file. Neighbouring segments of a group can be replaced by one segment with the same rows. The writer does so by size, in steps of 8 (1 to 7 rows, 8 to 63, and so on): when the last segments of up to one size have together enough rows for the next size, they become one, up to 64 MiB. A segment that has 125,000 rows or 16 MB is not joined any more. It leaves alone: the first segment (row ids count from it), segments with a row id record of their own, tables with waiting changes or versions, segments that brought new paths, and rows on two sides of the point where a column group was added. In a database file the old segments become dead space. A container of its own only grows, so it is written again as a new file (kept segments byte for byte, then one list and one trailer, generation 2: the end of the first segment is no state of the table that one could go back to) and takes the place of the old one; that happens when a group has more than 64 segments and one for every MiB.

**Repair** is a separate call (`vcol repair`); readers and writers never call it. It finds the newest end of the file at which a trailer (or the original file's footer) is valid and every segment verifies, and reports the bytes after it as an incomplete append; with `--fix` it cuts the file back there (after copying it when asked to). When the only fault is a stale trailer checksum (the fields are sane and the list parses with the checksums recomputed), and every segment verifies, it recomputes the two trailer CRCs. A checksum is never recomputed over data that fails its own checks: repair falls back to an earlier generation, or reports that none verifies and changes nothing.

## List in pages

An append writes the pages that changed and the root, not 48 bytes for every segment of the table.

**Root:** 24 bytes for each page, ending exactly where the trailer starts:

| Off | Size | Field |
|---|---|---|
| 0 | 8 | offset of the page (multiple of 8) |
| 8 | 4 | its length |
| 12 | 4 | its entries, 1 to 64 |
| 16 | 4 | its CRC-32 |
| 20 | 4 | 0 |

**Page:** its entries (48 bytes each, as in [Container](#container), but the field at 44 is the number of bounds of this segment, 0 to 8), then the bounds of all its entries in the same order. The length of the page is exactly that. Flagged segments ([Changes and versions](#changes-and-versions)) have no bounds.

**Bound** (24 bytes): the smallest and the largest stored value of one column in one segment.

| Off | Size | Field |
|---|---|---|
| 0 | 8 | smallest value |
| 8 | 8 | largest value, not below the smallest |
| 16 | 4 | number of the column among the named columns of the group, rising within a segment |
| 20 | 1 | kind: 0 i64, 1 u64, 2 f64 (not NaN), 3 i64 of a column that is kept as a tree of times |
| 21 | 1 | unit: 0 to 9 for Y M W D h m s ms us ns, 255: none |
| 22 | 2 | 0 |

A null counts with the value that is stored for it; NaN does not count, and a column with nothing but NaN has no bound. A bound may be wider than the values, never narrower. Decimals are given as their stored whole numbers. A segment without bounds is right too: bounds only save opening it. The writer keeps bounds for up to 8 number, decimal and time columns among the first 256; when there are more, those come first whose values rise.

**Using them.** A search for a range may pass over a segment whose bound for that column, with the same kind and unit as the first segment of the group, does not touch the range. Everything else opens the segment.

**Where pages stand.** The new pages of a generation stand one after the other, without a gap, directly before its root. Every other page lies before the end of the previous generation and is the page with the same first entry in that generation's root: the same offset, length, number and CRC.

**Checks when opening** (beside those of [Container](#container)): the root ends at the trailer; every page is at a multiple of 8, lies before the root, has the right CRC, 1 to 64 entries and the exact length; the bounds have known kinds and units, rising columns, zeros where zeros belong, and no smallest value above the largest; all pages together have the `n` entries of the trailer. Before anything is reserved for them: `n` is at most 64 for each page and at most the size of the file / 208 (the least a segment takes with its entry); the same holds for a table of a database file. **`verify` in addition:** every bound holds for the values of its segment, and the pages stand where they must. An older generation's entries come back unchanged in the next one; only bounds may be new.

## Tables in pieces

Nothing in the format shows this; it is what the writer does, and any reader of [Container](#container) reads it. A table with more than 250,000 rows is written as several segments of about the same number of rows, at most 250,000 each, or fewer when a segment would have more than about 16 MB. Segments below 512 KB are not made for it: they take more rows. Those of 256 KB and more begin at a multiple of 4096 bytes (zeros before them), smaller ones at a multiple of 8.

A clean-up writes only the segments again in which rows or cells were changed; the others are copied byte for byte (plain file) or stay where they are (database file). It does not matter how many values of a segment are old: one is enough. A plain file made like this has generation 2.

**Small blobs.** Instead, a table can stand in segments of about 1/16 of that size (about 16,000 rows or 1 MB), 16 of which are called a cluster and are written next to each other. Each is a complete image: no value, list or dictionary is shared, so any of them can be written again alone. The first image of such a table has the extension record `vcol.blobs` (flags 0, no column; u64: rows of a small segment). It is a hint for writers, readers ignore it: a clean-up, a joining of small segments and a large append keep to that size. The value 0 says large segments. Without the record the writer decides when a new table is cut: it writes the first large segment and four small ones of the same rows, and takes the small ones when they need at most 1 % more bytes for a row. A caller who gives the record decides himself.

One segment for the whole table: safe files, files with hashes, sorted tables (`cluster_by`), collections, stamped files, and whenever the caller asks for `partition_rows` of 2^31 or more (`"layout": "contiguous"`). A file with several segments cannot be added to another one as a segment.

## Column groups added later

Containers ([Container](#container)) can hold several independent column groups. `vcol append-cols` appends a new segment containing only the new columns as a further group, and the new trailer counts one group more; no earlier byte is touched. Appending rows writes one segment for each group in one commit. `vcol compact` joins all groups in one image again.

## Changes and versions

A container ([Container](#container)) may have flagged segments in its list. Trailer version 6 says so only in the entries; older files have trailer version 4 when there is a flagged segment and 3 without one. The `flags` of a list entry: 0 data, 1 a waiting change, 2 history. A flagged segment is an ordinary version 5 image with group 0, `row_start` 0 and `nrows` = its own rows; it takes no part in the tiling of the rows. The first entry is data (group 0, row 0) and all history entries come before all waiting changes.

**The log.** The flagged entries and the data entries after the first segment, in list order, are a log. Row numbers in a log entry are rows of the table as it was at the time of that change. A reader shows the table by replaying waiting changes forwards over the stored rows; an older version by replaying history backwards from the first segment.

**Images.** Columns: `vcol.c.row` (u64, strictly rising: the rows touched), the values under the names of the table's columns, `vcol.c.id` (u64 row ids, where rows leave or enter), `vcol.set.<column>` (one byte per row, 1 = the version keeps this cell). Document columns in images are stored as text (mode 0). The extension record `vcol.change` holds JSON: `kind` (`update`, `delete`, `insert`, `append`, `add`, `drop`, `scopes`), `what`, `time` (ms since 1970), `version`, `until` (ms since 1970: the version ends then), `label`, `scope`, `names` (columns dropped or added), `lost` (columns whose old values were not kept), `rows`, `scopes`, `dummy` (the image has one row without meaning), `with` (the data entry after it belongs to the same version). In a waiting change the values are the new ones; in history they are the old ones.

**Old values as differences.** A history image of kind `update` may hold a column `vcol.old.<column>` in place of `<column>`: what turns the next newer value of the cell (in a later change, or in the table) into the old one. Whole numbers, datetimes, decimals and chars: new - old, wrapping. Floats and bools: the xor of the bits, stored unsigned. Arrays and clips: the same for each element. Texts, files and documents (as text): bytes, stored as files; empty: the values are the same; 0 then the old value; or 1 then a patch: varints for the length of the old value, the common start and the common end, then runs of literals and of copies from the newer value. Or 2 then a list of changes: varint number of changes; for each the varints: bytes that stay the same since the last change, bytes of the newer value that go, bytes that come; then all bytes that come, back to back (none come: a removal, none go: an addition, both: an update). Beside a column `vcol.old.<column>` of this kind (texts, files, documents) may stand `vcol.add.<column>` with the same rows and without nulls: the bytes of a cell are then those of `vcol.old` followed by those of `vcol.add`. Writers put the numbers of form 2 (and all of form 1) into the first and the bytes that come, or the old value after a 0, into the second, so that all added bytes are one group; its units are cut into blocks of 1 MiB from 256 KiB on. Where the newer value is null or an array has another shape, the entry is the old value itself. Never more than 16 (automatic) or the number asked for (at most 1000) of differences follow each other for one cell. When a permanent change removes a newer value, the fold writes the older history again without needing it. The writer stores `vcol.old.*` as it is (the bytes, and the ends of the rows with the front bytes left out that are 0 in a whole chunk): no step, no coder, equal lists not merged; its full size counts when the smaller form is chosen. `vcol.add.*` is an ordinary column. The same holds for the column `changes` and for `vcol.diff` of a diff file. A reader needs none of this.

**Packs.** A history image with the record `{"kind":"pack","parts":[...]}` holds several changes, oldest first: each part is the record of one change with `n` (its rows in the image, back to back) and `cols` (the image columns it has). Columns a part lacks have rows without meaning there. Folds pack small images when more than 64 lie loose; a pack on command takes all history and picks whole values or differences by the fewest bytes under the depth limit.

**Paths in scopes.** A scope column that is no column but `<document column>.<path>` (`doc.orders[].sku`) keeps the whole old document where the values at that path change. Names that fit nothing keep nothing.

**Versions that end.** A version is over when every image of it has an `until` that has passed and no older version is left that is not over. A reader does not open it and does not list it; the next writer that writes the table again leaves it out. A reader that does not know `until` shows it until then.

**Versions.** Version `v` is the table right before change `v`. Numbers rise by one and start again at 1 when no version is left. The entries of one version are adjacent. A cell whose first overwrite since `v` was not kept is lost for `v`: reading it is an error, never a wrong value. A column dropped without keeping it does not come back in older versions.

**Row ids.** Row `k` of the first segment has id `k`, or the ids of the record `vcol.rowids` (u64 raw size, then zstd of: u64 next free id, then pairs u64 first, u64 count). Rows of a segment without the record get the next ids in order, from the next free id of the segments before it. Any segment may have the record: it gives the ids of its own rows (the counts add up to them), and the next free id is from there on the larger one of its number and the one so far. So a segment in the middle of a table can be replaced by one with fewer rows and the ids of all others stay. When rows at the end of a segment without a record behind it are gone, a record has to say the next free id, or the rows after it would move. An id is never given twice while the file has flagged segments. A safe file ([`vcol.rowids.raw`](safe-class.md#vcolrowidsraw)) has `vcol.rowids.raw` instead: the same numbers, not compressed.

**Fold.** Writes the shown table as one segment, copies history segments byte for byte, and turns waiting versioned changes into history. A file that needs no history becomes a plain version 5 file. Values that no version keeps are not in the new file.

**Error correction** ([Repair bytes](partitions.md#repair-bytes)). Bytes 10..11 of the `FEC5` header hold the percentage asked for (0 in older files). Writers build the block again after every append, change and fold.

## Streams and many operations at once

This section is about the library, not the bytes: files written this way are ordinary files of this layout, and any reader of them can read these.

**Batches out.** A scan gives the rows `start .. start + count` in order, `batch_rows` at most in a batch (65536 if not given). With `batch_bytes` a batch also ends before its values pass that many bytes, but it has at least one row. The bytes of texts and files are known from their ENDS column before anything is read; for documents split into columns, arrays of varying shape and clips the mean of the rows read so far is used, so there the limit is an estimate. A filter is evaluated once, when the scan is opened, and its row numbers stay in memory (8 bytes each). A seek goes to a row, or to the next one that passes the filter. The table handle must stay open as long as the scan.

**One state.** A handle shows the table as it was when it was opened. Threads that read columns at the same time open the file again; such a handle is used only when it is the same file (inode), the same generation of the trailer and has the same rows and columns. Otherwise the first handle reads the column itself. So a scan never mixes two states, whatever writers do meanwhile.

**Batches in.** Pushed rows are gathered until there are `batch_rows` (2^20) or `batch_bytes` (64 MiB), then written as one segment (new, append) or one change (upsert, update). Deleted rows are gathered until the end and go as one change. A new table is written beside the old one as `<name>.stream-<hex>` and takes its name at the end. In the other modes each batch is a commit of its own: after an abort or an error the batches already written stay. In one stream the last value for a cell or key counts. After an error every later call fails.

**One value in pieces.** A read of a part decodes only the chunks that hold the piece. Documents split into columns and repeated values stored once are put together whole when they are opened. When writing, a row is opened, bytes are added to a text or file column of it, and it is closed; the row is held in memory until its segment is written.

**Many operations in one call.**

- *Reading ranges:* the rows of many ranges, one range after another. Ranges that lie near each other are read together. Single row numbers are turned into ranges first.
- *Finding many keys:* one pass over the column in batches of 2^20 rows, with the keys in a hash table. A null key finds nothing. For a few keys in a large table single searches, which skip chunks by their bounds, read less.
- *Applying changes:* operations append, update, delete and upsert as one change ([Changes and versions](#changes-and-versions)), so all of it is seen or none, and `versioned = 1` makes one version. Row numbers are those of the table before the call. The operations count in their order: the last value of a cell stays; an appended or upserted row gives way to a later upsert with the same key; a row that is deleted, or replaced by an upsert, stays gone whatever updates it was given. All upserts of a call use one key column. A mistake in any operation refuses the whole call before anything is written.

**Changes prepared before the lock.** Encoding and compressing happen before the writers' lock is taken. Under it a writer looks at what others committed meanwhile, finds its rows again by their ids and adds the finished bytes. Two changes of the same row: the later one gets a conflict and has to read again. Large transactions keep finished segments in files `<file>.tx-<16 hex digits>` until the commit. The format does not change; nobody else reads these files, and they go into no package, archive or `Config.vcol`.

**Autosave.** `vcol_autosave` sets for a file how long after the last change (at least 1 s), and at the latest how often, waiting changes are saved: of a mounted file system, and in the page of `vcol app` where somebody has switched it on for the file. It never commits an open transaction and is no version of its own. The times go with the file: `<name>.vcol.save` in the `Config.vcol` of its folder, `{"autosave":{"on","after_ms","every_ms"}}`; copies, backups, packages and `vcol mv` take it along. The default for all other files belongs to the account (`autosave.json`), and so do the times of a file that cannot hold them (another ending, no right to write). An entry of the account for a file counts before that of the file.

---

[Back to the overview](README.md)
