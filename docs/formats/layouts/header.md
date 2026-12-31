# Header of a `.vcol` file

What stands in the first 256 bytes, and in the header of an image behind them.

> **Status:** draft. The rules are those of the format specification. They have not been compared line by line with the code of a release.

Numbers are little-endian. "Refused" means that a reader does not use the file. MUST, MUST NOT and MAY are used as in RFC 2119.

The prefix says what the file is, how large it is and what it may contain. A program can answer "what is this?" from these 256 bytes alone. `k` kind, `s` state, `p` permissions, `u` use.

## Diagram

```text
byte 0     34               50 51 52 53  56       88     96        112      144      176      208       256
| magic    | version text   | k| s| p| u| types  | size | rows,   | SHA-256| SHA-256| digest | repair  | header of
|          |                |  |  |  |  |        |      | columns | header | metad. | data   | bytes   | the image
```

## File order

`header | leading footer (72) | metadata | partition blocks | models | program area | master table | footer (72)`. The leading footer is a copy of the footer. The metadata ends at a multiple of 64, where the partition blocks start. Blocks, models and programs follow each other without gaps.

## Header

Files with the older header (byte 51 = 0) are refused by name.

A file begins with a **prefix** of 256 bytes, which speaks about the file. Behind it stands the header of the image, at `B`: 384 when 128 bytes with an identity stand between them, 320 with 64 bytes of salt and id, else 256.

| offset | size | field |
|---|---|---|
| 0 | 34 | `volumetric columnar storage format` |
| 34 | 16 | version `vDDDD.DDDD.DDDDD`: byte 0 is `v`, bytes 5 and 10 are `.`, every other byte is an ASCII digit. This version writes `v0000.0000.00000` |
| 50 | 1 | kind. Bits 0-1: encrypted, 0 no, 1 structure only, 3 everything, 2 refused. Bit 2 partition file, 3 archive (only with 5), 4 file system (only with 5, never with 3), 5 database, 6 log, 7 checkpoint |
| 51 | 1 | state. Bit 0 always 1; 1 the file grows; 2 external version; 3 diff (only with 2); 4 it keeps no versions inside; 5 it has an identity; the others 0 |
| 52 | 1 | permissions, a bit each: 0 read, 1 write, 2 append, 3 create, 4 delete, 5 update, 6 version, 7 partitions |
| 53 | 1 | 0. 1: a file of programs, `.qvcol` ([`.qvcol`](qvcol.md)); a reader of data refuses it |
| | | 2: a history ([History](history.md)). 3 `.dvcol` ([`.dvcol`](dvcol.md)), 4 `Config.vcol`, 5 package, 6 part of a package ([`Config.vcol` and packages](config-and-packages.md)), 7 `.ptn.lku` ([Sets of partitions](partition-sets.md)), 8 `.ver.lku` ([Versions beside a file](version-files.md)), 9 `.avcol`, 10 `.vvcol`, 11 `.fvcol` ([Descriptions](descriptions.md)), 12 `.vcol.log` ([Log of a file](file-log.md)) |
| 54 | 2 | 0 |
| 56 | 32 | types that may be in the file, bit `i` at byte `56 + i / 8`: 0 uint, 1 int, 2 float, 3 bool, 4 char, 5 complex, 6 struct, 7 enum, 8 byte, 9 fraction, 10 text, 11 nominal, 12 ordinal, 13 image, 14 video, 15 audio, 16 video with audio, 17 vector, 18 matrix, 19 tensor, 20 graph, 21 tree, 22 state machine, 23 json, 24 yaml, 25 datetime, 26 decimal, 27 table, 28 code, 29 URL, 30 e-mail, 31 phone, 32 `vcol` |
| 88 | 8 | size of the file with everything in it |
| 96 | 8+8 | rows; columns that a user sees |
| 112 | 32 | SHA-256 of the header (below) |
| 144 | 32 | SHA-256 of the metadata |
| 176 | 32 | digest of all data ([Digests of the data](#digests-of-the-data)) |
| 208 | 3 x (8+8) | repair bytes ([Repair bytes](partitions.md#repair-bytes)) of header, metadata and data: start and size of each |
| 256 | 64+64 | only with bit 5 of byte 51: uid; zeros, or in a partition file and an external version its 32-byte id and 32 zeros (*Identity*, below) |
| 256 | 32+32 | only in an older partition file or external version, without bit 5: salt and id |

*Header of the image,* from `B`:

| from `B` | size | field |
|---|---|---|
| 0 | 8+8 | `H`: where the metadata's leading footer begins, counted from byte 0 of the image (multiple of 8, at least `B` + 224); length of this image alone |
| 16 | 32 | digest of all data of this image |
| 48 | 8+8 | number of columns `nc` (hidden ones too, 1 .. 2^20); rows of the table |
| 64 | 1 | `(dw << 6) \| (nw << 4) \| (iw << 2) \| 2`: widths `1 << w` of dtype, name length, column number |
| 65 | 1 | `pw` (0..3): width `1 << pw` of a partition number |
| 66 | 1 | content: 0 structured, 1 with documents, 2 documents only, 3 documents and more |
| 67 | 1 | most levels of any partition (1 without partitions) |
| 68 | 4+4+4 | bytes of the column table, bytes of the partition table, number of partitions |
| 80 | 36 | special-values table, starts with `00 5C` (rows 5-8 of [Special values](metadata.md#special-values) stay reserved) |
| 116 | 1+3 | all stage flags OR-ed; 0 |
| 120 | 8+8+32 | `H` again (the metadata starts at `H` + 72), length of the metadata, its SHA-256 |
| 168 | 32 | SHA-256 of the master table |
| 200 | | column table, stage flags (1 byte per column), partition table, padding to `H` |

*SHA-256 of the header:* bytes 0 .. `H`, with 88 .. 95 (size), 112 .. 143 (itself), 208 .. 255 (repair bytes) and the salt as zero. In a database file, a log and an encrypted file: bytes 0 .. 256, 0 .. 320 with salt and id, 0 .. 384 with an identity (0 .. 512 in a file beside the data).

*Size and repair bytes.* Always: start + size of the third part = size of the file. Without `FEC5`: `0, 0, 0, 0, size, 0`. With it the parts touch: start + size of one is the start of the next. A size that is not the real one means that the file was cut off, or that something was put behind it. In a small file one stripe of repair bytes covers several parts; then an earlier part has size 0 or reaches up to the next one.

*Files beside the data* (1, 2, 3 and 9 to 12 at 53) have **512 bytes** before their content, when the data they are about have a uid. Bit 5 of byte 51 is set, and the digest covers bytes 0 .. 512:

| at | bytes | |
|---|---|---|
| 256 | 64 | own uid, not zero. It stays the same with every change |
| 320 | 64 | 0 |
| 384 | 64 | **uid of the data file**, not zero |
| 448 | 8+8 | revision, from 1, one more with every change; time of the change, ms since 1970 |
| 464 | 8+8 | start (512) and size of the list |
| 480 | 8+8 | start and size of the contents |
| 496 | 16 | 0 |

In a history 448 .. 511 are 0. For data without a uid (from before there were uids) these files have the older form, with 320 bytes (256 in a history) and the id of the database; the page of each file says which. When data get a uid, the next change writes the new form; a history keeps the form it began with.

*A file that grows* (bit 1 of byte 51): a table with changes behind it, a database file, a log that is being written. Bytes 88 .. 111, 144 .. 207 and 208 .. 255 are 0. A writer sets the bit, in one write of 256 bytes, and flushes, before the first append; writing the file anew clears it. A database file always has it.

*Images that are not at byte 0* (a change, a segment, a table of a database) have a prefix too, about themselves: only bit 0 of byte 51 may be set, or bit 1 too when it was one that grew, whose size and repair fields nobody uses; all permissions are 1. What a file is and allows is only said at its byte 0.

*Types.* A writer MUST name every type of a column with role 0 or 6. A type that is there and not named: the file is refused. One too many is allowed, and so is an unknown bit.

*Encrypted files:* types, rows, columns and the digests of metadata and data are 0; permissions, size, repair bytes, salt and id can be read.

*Identity* (bit 5 of byte 51). 128 bytes stand between the prefix and what follows, so `B` = 384. Every new file has it.

| offset | size | field |
|---|---|---|
| 256 | 32 | uid, upper half: the *first hash*, the SHA-256 of the header as it was first written, with the uid as zeros |
| 288 | 32 | uid, lower half: a counter of the computer that made the file, little-endian. It begins at a random number and is never given twice |
| 320 | 32 | the id of a partition file or an external version (below); else 0 |
| 352 | 32 | 0; anything else is refused |

The uid says which file this is. It stays the same whatever is changed in the file: changes, folds, joins, vacuum, other rows written over it. It MUST NOT be all zeros. The digest of the header covers it, and so do signatures. An image or a table inside of another file has none (bit 5 is 0 there): whoever puts a file into another one takes the 128 bytes out, and corrects every place that counts from the start of the image. A copy made byte by byte has the same uid. Programs from before 2026-12-31 refuse files with bit 5.

*Partition files and external versions.* The id, 32 bytes at 320. In files from before there were uids it stands at 288, behind a random salt of 32 bytes; these keep their form when they are changed:

| in the id | size | partition file (bit 2 of byte 50) | external version (bit 2 of byte 51) |
|---|---|---|---|
| 0 | 8+16 | partition number u64; set id | version number u64; family id |
| 24 | 1+1+2 | 1 one image or container, 2 database file; form 1; flags | 1 table, 2 database, 3 set of partition files; form 1; 0 |
| 28 | 4 | CRC-32 of the 28 bytes before | the same |

A file is never both. In the older form the salt is random and can be changed without touching the data: digests, signatures, seals and repair bytes take it as zero. Changes, folds, joins and vacuum keep salt and id. In a `FEC5` block of such a file flag 1 is set (byte 5 of its header): the salt counts as zero in shards, parity and the copy of the header, and a repair leaves the salt of the file alone. A database file has no image at byte 0: its first block may begin at `B`.

*Column table:* `CTB5`, per column (number, name length, dtype), `ctb5`. Dtype codes and their widening to 2 or 4 bytes are those of [Type codes](metadata.md#type-codes).

*Stage flags:* bit 0 raw, 1 GS-RVQ, 2 sparse dictionary, 3 Huffman, 4 Markov, 5 zstd and copies, 6 patch store, 7 ANS; bit 4 also covers the range coder and the text model; LZMA uses bits 4 and 5. A program MUST NOT use a stage that one of its columns does not name.

*Partition table:* `PTB5`, entries, `ptb5`. Entry: partition number (`pw`), first row u64, rows u64, chunk size `a` u8, grain `g` u8, levels u8, number of columns (`iw`), column numbers rising (`iw` each). A count of 0 is followed by the number (`pw`) of an earlier partition with the same columns. With `g = 0` every chunk has `2^a` rows (the last may be shorter); with `g` in 8..16, `a = 0` and chunks are whole numbers of `2^g` row grains. Levels is the smallest `N >= 2` with `chunks <= 256^(N-1)`.

**Partition rule.** All columns of an entry have the same row space. The entries of one column, in table order, start at row 0, touch, never overlap and end at the row count of its space. So no value is ever stored twice. This is checked at open, from the tables alone.

## Digests of the data

*Version 6.* The digests of the data form a tree, so every byte is hashed once and by any number of threads. `|` joins bytes, a number in hexadecimal is one byte:

    leaf(bytes) = SHA-256(00 | bytes)
    partition   = SHA-256(01 | leaf 0 | leaf 1 | .. | leaf G)
    model       = leaf(stored bytes)
    all data    = SHA-256(02 | leaf(program area) | SHA-256 of the master table)

- Leaf 0 of a partition is the block from its start to the first chunk. Leaf `1 + g`, `g` = 0 .. `G - 1`, goes from the start of chunk `g x 2^s` to that of chunk `(g + 1) x 2^s`, the last one to the end of the block. With `C` chunks, `G = ceil(C / 2^s)`. So every byte of a block is in exactly one leaf.
- `s` (0 .. 31) lies in the upper 5 bits of the flags byte of the partition record (`flags = byte & 7`, `s = byte >> 3`). `s` is 0 or `C > 2^(s - 1)`: no larger than one group needs. Else the file is refused.
- The first byte keeps the kinds apart: no leaf can pass for a partition or for all data.
- The master table holds the digests of the partitions and models with the places and lengths of their bytes, and CRC-32 of the programs. The digest of all data therefore depends on every byte but the zeros behind a model, which a check of the whole file looks at. It is compared at open, without reading the data.
- The writer takes the smallest `s` with which a group has 256 KiB or more on average; with `vcol.hashes` that of [`vcol.hashes`](safe-class.md#vcolhashes). Readers take any.

*Version 5.* All of these are plain SHA-256: a partition over its block, a model over its stored bytes, all data over the bytes from the first partition block to the footer. The upper 5 bits of the flags byte are 0.

---

[Back to the overview](README.md)
