# Safe files

Which files a safe reader takes, and what it checks.

> **Status:** draft. The rules are those of the format specification. They have not been compared line by line with the code of a release.

Numbers are little-endian. "Refused" means that a reader does not use the file. MUST, MUST NOT and MAY are used as in RFC 2119.

An overview for users: [Safe files](../safe-files.md). A safe file is an ordinary `.vcol` file that keeps to more rules, so every reader can read it. The names in brackets are those of the errors.

Integers are little-endian. `up(n, a)` rounds up to a multiple of `a`. A reader MUST check a number before using it, and MUST NOT add or multiply without checking for overflow. An *image* is one file of footer version 5 or 6, from header to footer. `H` is the length of its header.

## Order of blocks

    image | SIG5 block (optional) | seal (optional, 9) | FEC5 block (optional, Repair bytes)

A reader takes FEC5 off the end first, then the seal, then SIG5; what is left MUST be an image, or a container or database as in [Files with more than one image](#files-with-more-than-one-image). `total` in the header and the footer is the length of the image alone.

**With FEC5** nobody protects the block, the size of the file and the places of the repair bytes in the prefix ([Header](header.md#header), bytes 88 .. 95 and 208 .. 255); the digest of the header takes them as zero. A safe reader compares them with the real size and with the block it found by its footer ([Repair bytes](partitions.md#repair-bytes)), whose numbers MUST fit the file, with up to 7 zero bytes in front of the block. It never repairs. A detached signature is one over the file as it stands on the disk, with FEC5.

## Structure of a safe file

A safe reader MUST refuse a file that breaks a rule of [`.vcol`: tables and databases](../vcol.md) or one of these. The names in brackets are those of the errors.

| rule | |
|---|---|
| S1 | The file is one image, after [Order of blocks](#order-of-blocks). With a container trailer (`TRLCVCLV`) [Files with more than one image](#files-with-more-than-one-image) holds; a second FEC5 block is refused [UnsupportedProfile] |
| S2 | Bytes 34..49 are a version this reader knows; now only `v0000.0000.00000` [BadVersion]. Bytes 50..55: bit 0 of byte 51 is set, no bit that must be 0, no pair that is refused ([Header](header.md#header)) [UnsupportedProfile, MalformedStructure, NonZeroPadding] |
| S3 | The size at 88 is that of the whole file as it lies there, and the places at 208 are those of the repair bytes, or `0, 0, 0, 0, size, 0`. In a file that grows these and rows, columns and digests of metadata and data are zero. An id at 288 has a right CRC and the kind of the file [BadExtent, MalformedStructure, NonZeroPadding, CrcMismatch] |
| S4 | The two footers are equal, and every field of the footer is the one that follows from the header and the length [FooterMismatch] |
| S5 | All digests and CRCs of header, metadata, master table and programs are right [DigestMismatch, CrcMismatch] |
| S6 | What the prefix says about rows, columns, types and the digests of metadata and data is what the image has [DigestMismatch, MalformedStructure] |
| S7 | Metadata parts 1, 2 and 3 are present, 6 MAY be; 4 and 5 are refused [UnsupportedProfile] |
| S8 | Part 6 holds only records for the file (column `0xFFFFFFFF`), each at most once: `vcol.hashes` with flags 2, which MUST be the first; `vcol.part` and `vcol.part.table` with flags 0, in any order, of the form of [`vcol.part` and `vcol.part.table`](#vcolpart-and-vcolparttable); `vcol.rowids.raw` with flags 2 ([`vcol.rowids.raw`](#vcolrowidsraw)). In a segment with a change, and only there, `vcol.change` with flags 0 [UnsupportedProfile] |
| S9 | The extras in part 2 follow each other in the order of the columns, without gaps, from `40 x nc` to the end of the part [BadExtent] |
| S10 | No models [UnsupportedProfile] |
| S11 | The special-values table is `00 5C`, 1 if a validity column exists else 0, then zeros [MalformedStructure] |
| S12 | The stage flags of every column are 1 (raw), also of those without rows of their own [UnsupportedProfile] |
| S13 | Every partition has one program and no row map (flags 0 or 4, without the upper 5 bits of version 6) [UnsupportedProfile] |
| S14 | The program is the one of [The program](#the-program) [UnsupportedProfile] |
| S15 | Visible names are unique, 1 to 65,535 bytes of UTF-8 without a zero byte. Hidden columns have a parent [MalformedStructure] |
| S16 | All padding is zero, also inside and behind blocks, as far as the bytes are read (all of it in whole mode) [NonZeroPadding] |

### The program

A partition with `n` columns `c1 < c2 < .. < cn` has `2n` instructions, `n` streams and `n` groups; the first stream of group `k` is `k`. For `k` = 0 .. n-1:

    LOAD  out = k, a = 0, b = 0, arg = 0
    EMIT  out = 0, a = k, b = 0, arg = c(k+1)

`n` is at most 127. Equal programs are stored once ([Models, programs, master table, footer](footer.md#models-programs-master-table-footer)). A chunk then holds a CRC per column, `n` stream lengths and the plain rows of each column. Stream length MUST be rows of the chunk x width of the column [BadExtent]. `lw` is 1, 2 or 4.

### Files with more than one image

A table with new rows or changes ([Container](containers.md#container), [List in pages](containers.md#list-in-pages), [Changes and versions](containers.md#changes-and-versions)) and a database ([Database files](database.md)) are in the safe class when all of this holds. A reader judges the whole file, one image after the other. Whatever it reads again later must be compared with what it judged.

- Trailer version 3, 4, 6 or 5, with right CRC, length and places. All lists, pages, roots and heads have right CRCs and lengths and only allowed numbers.
- Every segment is an image by S2 to S16 and [Types](#types). The segments of a group have the same names, types and shapes, and cover the rows of the table once; names are unique over all groups.
- Nothing that is alive lies over anything else: segments, lists, pages, heads, and the dead ranges of a database.
- Bounds in a list are true for every value of the segment (a null counts with its zeros, NaN does not count). Bounds of kind 3 are refused.
- No old versions: entries with flags 2, and changes with `version`, are refused.
- Every waiting change is played: `vcol.change` is JSON without repeated names; its kind is `update`, `delete`, `insert` or `drop`; its row numbers rise and are there at that moment; its columns have the name and type of one of the table.
- Database: file root version 2 with salt 0 (nothing waits in the write-ahead log); heads are JSON objects; names are unique, not empty and without control characters; the table that a part belongs to is there.

Bytes that nothing names (older generations) are not looked at: no reader looks at them either. The hashes of names in a database are not compared.

Archives are never in the safe class: what they hold is packed. A reader may have such files, and tables outside of the class, unpacked by a process that can do nothing but send bytes back, and judge the safe file that comes out. A signature, a secret and a seal are proven by the checker in Rust before that process sees a byte: of a signed image the digests of [Digests of the data](header.md#digests-of-the-data) are compared with every block and model, packed or not.

### `vcol.rowids.raw`

The ids of the rows, as `vcol.rowids` ([Changes and versions](containers.md#changes-and-versions)) but not compressed: next free id u64, then pairs of first id u64 and number u64. The numbers add up to the rows of the image, and every id is below the next free one. A safe table has this record instead of the other.

## Types

| type | stored as |
|---|---|
| bool, i1-i8, u1-u8, f2-f8, char | the column itself |
| decimal | i64, with its number of places in the dtype |
| datetime | dtype `0x43`, tail `{"datetime":"<unit>"}`, i64 |
| any of these with a shape (rank 1..8) | one row per value, all of one shape, no size 0 |
| text; files | parent without rows; ends (role 2, u64) in the same row space; bytes (role 3, u1) in a space of their own |
| bytes | `0x80`: the column itself, `u1`, with a shape `n` or none; `0x99`: as text, without the check for UTF-8 |
| struct, complex, fraction | parent without rows, element 0; its parts (role 0) in the same row space, by [Struct, complex, fraction, bytes, enum](types.md#struct-complex-fraction-bytes-enum). A part may be any type of this table, also a struct, at most 64 deep. Complex numbers whose parts have a shape too |
| enum | the column itself, `u1`, `u2` or `u4`, tail `ENM5` |
| nulls in any of them | validity (role 1, bool, bytes 0 or 1) in the row space of the parent |

*index* and *unique* (equal structs or bytes once) are refused. Every other role, dtype or combination is refused [UnsupportedProfile]. Quality is 0.

When values are read, a reader MUST check: ends never fall, and the last equals the rows of the space of the bytes; validity and bool bytes are 0 or 1; a null has value 0 or no bytes; the number of nulls is the one in the metadata; text is UTF-8; under a null struct all parts are 0 or empty and their own validity, if any, is 0; the parts of a null complex number are 0; a fraction is in lowest terms, with 0, 0, 0 for a null; a number of an enum is below the number of its names [MalformedStructure, DataHygiene]. On request it refuses NaN and infinities in columns of floats [DataHygiene].

Level tables (minimum and maximum) MAY be present. A reader MUST NOT use one before it is checked under [What must be checked before use](#what-must-be-checked-before-use). In whole mode with `verify` they are compared with the values.

## What must be checked before use

**Whole mode.** The reader copies the image to private memory, compares the digest of all data (bytes 136..167) and those of all partitions, and uses only this copy. In version 6 ([Digests of the data](header.md#digests-of-the-data)) the first is made of the others, so each byte is hashed once and by all threads.

**Parts mode.** Only with `vcol.hashes`. At open the reader reads header, metadata, master table and programs, and compares the programs with the hash in the record. Afterwards it reads whole groups into private memory, compares the hash and uses these bytes. For bytes read again later the comparison is made again.

A program that asks for a signature gets values only after the signature was checked, in both modes.

### `vcol.hashes`

Extension record of the file ([Metadata](metadata.md#metadata), part 6), flags 2. MAY be used in every image.

| offset | size | field |
|---|---|---|
| 0 | 4 | `HSH5` |
| 4 | 1+1+2 | version: 1 in an image of footer version 5, 2 in one of 6; hash 1 (SHA-256); 0 |
| 8 | 4 | partitions, as in the header |
| 12 | 4 | 0 |
| 16 | 32 | SHA-256 of the program area; in version 2 its leaf ([Digests of the data](header.md#digests-of-the-data)) |
| 48 | 16 each | per partition: number of its first hash u64, count u32, `s` u8 (0..16), 3 zero bytes |
| | 32 each | the hashes |

The hashes of a partition with `C` chunks:

- hash 0: SHA-256 of the block from its start to the first chunk (level tables, row map, chunk table, padding);
- hash `1 + g`, `g` = 0 .. `ceil(C / 2^s) - 1`: SHA-256 of the bytes from the start of chunk `g x 2^s` to the start of chunk `(g + 1) x 2^s`, for the last one to the end of the block.

So every byte of a block is in exactly one hash. `count` = `1 + ceil(C / 2^s)`. The first hash of a partition follows the last of the one before; the record ends with the last hash. Anything else is refused.

**Version 2** is the list of the leaves of [Digests of the data](header.md#digests-of-the-data): `s` MUST be that of the partition record, every hash is the leaf with this number, and SHA-256 of `01` and the hashes of a partition MUST be the digest in its record. A reader compares this at open, before it reads any block.

The writer takes the smallest `s`, one for all partitions (in version 2 no larger than a partition needs), with which the record has at most 16 MiB. `s` cannot rise above the point where every partition has 2 hashes; a file that is still too large is written without the record. The size of the record depends on the chunk counts only, so its place is kept free and filled in when the blocks are written; after that come the CRCs and digests of the metadata and the header.

Models are not in the record; the master table has their SHA-256.

### `vcol.part` and `vcol.part.table`

What a file of a partitioned table says about itself, so that a lost lookup file can be made again. A safe reader checks the form below and uses neither for the values; whoever uses the numbers and texts MUST check them first.

`vcol.part`:

| offset | size | field |
|---|---|---|
| 0 | 4 | version 1 |
| 4 | 4 | number of the table |
| 8 | 4 | columns `c`, MAY be 0 |
| 12 | 4 | tiles `t`, MAY be 0 |
| 16 | `up(4c, 8)` | numbers of the columns, u32 each, then zeros |
| | 72 or 136 each | the tiles; 136 when the group of the tile (64) follows each. One size for all |

`vcol.part.table`:

| offset | size | field |
|---|---|---|
| 0 | 4 | version 1 |
| 4 | 4 | how the table is cut |
| 8 | 4+4 | length of the name; length of the rule |
| 16 | | the name, then the rule |

Each record ends with its last field: another length is refused.

## Limits

Defaults of a safe reader; the caller MAY change them. Beyond one: [LimitExceeded], before memory is taken for it.

| | default | |
|---|---|---|
| file, whole mode | 4 GiB | more needs parts mode or the caller's word |
| header; metadata; master table; programs | 64 MiB each | |
| columns, hidden ones too | 65,536 | the format allows 2^20 |
| partitions | 65,536 | |
| images in a file by [Files with more than one image](#files-with-more-than-one-image); tables in a database | 65,536 each | |
| chunks, all partitions | 2^24 | |
| one column in one chunk | 16 MiB | the format's own limit |
| one group in parts mode | 64 MiB | |
| tail of a column | 4 KiB | of a struct or enum 1 MiB |
| one row | 16 MiB | |
| signatures; attributes | 8; 4 KiB | |

---

[Back to the overview](README.md)
