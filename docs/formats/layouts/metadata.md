# Metadata

Names, types and places of the columns.

> **Status:** draft. The rules are those of the format specification. They have not been compared line by line with the code of a release.

Numbers are little-endian. "Refused" means that a reader does not use the file. MUST, MUST NOT and MAY are used as in RFC 2119.

The metadata stands behind the leading footer and says what the stored columns mean. Parts 1 to 3 are always there.

## Diagram

```text
| META | version, parts, CRC | directory, 32 bytes a part | 1 names | 2 columns | 3 row spaces | 4 | 5 | 6 |
                                                                                    clustering, paths, records
```

## Metadata

`META`, version u16 = 2, number of parts u16, CRC-32 of the 8 bytes before it and the directory, u32 = 0; directory entries of 32 bytes (part u32 rising, u32 = 0, offset from the section start u64, length u64, CRC-32, u32 = 0); the parts, each padded to 8. Parts 1-3 are required, every other number than 1-6 is refused.

1. **Names:** `CNM5`, per column (number, name), `cnm5`. A name that starts with a zero byte is hidden.
2. **Columns,** 40 bytes each: number u32; parent u32 (smaller, or `0xFFFFFFFF`); row space u32; element dtype u32 (0: no rows of its own); role u8; rank u8 (0..8); quality kind u8 (0 lossless, 2 root mean square error); order u8; quality target f32; nulls u64; extra offset u32 (from the part start), extra length u32. The extras follow: `rank` u32 (shape of one row), then a tail: JSON settings, or the label table `CLB4` of [Label table](#label-table). A row is `element width x shape` bytes; multiplied from left to right, the product MUST never be larger than 2^40, also in a column without rows.
   *Roles:* 0 values, 1 validity of the parent, 2 ends, 3 units, 4 index, 5 unique values, 6 document path, 7 skeleton, 8 shape, 9 row order, 10 key index, 11 base, 12 difference and 13 step of a patch, 14 format of a file. Trees ([Trees](trees-and-graphs.md#trees)): 15 link, 16 reach, 17 kind, 18 slot, 19 key, 31 depth. Equal stretches ([Equal stretches once](partitions.md#equal-stretches-once)): 32 parts, 33 ref, 37 runs. Graphs ([Graphs](trees-and-graphs.md#graphs)): 20 nodes, 21 edges, 22 source, 23 target, 24 out, 25 in, 26 back, 27 directed. State machines ([State machines](trees-and-graphs.md#state-machines)): 20, 21, 9, 19, 23, 24 again, and 47 events, 48 functions, 49 variables, 50 is, 51 enter, 52 stay, 53 exit, 54 rule, 55 event, 56 value, 57 after, 58 guard, 59 action, 60 priority, 61 internal, 62 about, 63 for. Code ([Code](code.md#code)): 19, 62 again, and 64 methods, 65 words, 66 catches, 67 names, 68 constants, 69 word, 70 line, 71 to 74 ends of a method, 75 from, 76 until, 77 handler, 78 depth, 79 source, 80 inner.
3. **Row spaces,** 24 bytes each: number u32, parent space u32, rows u64, ends column u32, u32 = 0. Space 0 is the table. In every other space the rows are children: lists, tiles, unique values.
4. **Clustering** (optional): column the rows are sorted by u32, order column u32 (role 9, u64: the number each row had before).
5. **Paths and history** (optional): `PTH5`, nodes u32, events u32, bytes of names u32; nodes; events; the names, in the order of their use and without gaps.
   *Node,* 16 bytes: parent node u32 (smaller, or `0xFFFFFFFF`), column u32, offset of its name u32, length of its name u16, kind u8, 0. Kind 0: a json or yaml column, no parent, no name. Kind 1: one step of a path (a key, or `[]` for the items of a list), column `0xFFFFFFFF`. Kind 2: the values at the path of its parent, column = the path column (role 6), no name, no children. Every path column of the file is named exactly once, below its own document column. The path of a node MUST be the one in the name of its path column. A writer may leave the part out; then the names of the path columns say the same.
   *Event,* 32 bytes: number of the change u32 (from 1, never falling; events of one change share it), kind u8 (1 type changed, 2 path added, 3 path gone), 3 zero bytes, old dtype u32, new dtype u32, rows of the table then u64, offset and length u32 of the name: the column, and for kinds 2 and 3 a zero byte and the path.
6. **Extension records** (optional): `XTN5`, records u32 (not 0), bytes of names and data u32, u32 = 0; records of 24 bytes; then name and data of every record, without gaps. Record: column u32 (one with a name, or `0xFFFFFFFF` for the file), flags u32, offset and length (1..255) of the name u32 each, offset and length of the data u32 each. Flag 1, critical: a reader that does not know the name MUST refuse the file. Flag 2, follows: the data describe the values, so a program that changes these MUST drop or renew the record.

   *Optional hash directory (`vcol.hashdir`, flags 2 = follows, non-critical).* Built per column when asked for (`vcol convert --hash-dir`). Payload: 24-byte header (`HDI5`, version u8 = 1, chunk-id width `cw` u8 in {1, 2, 4}, bucket exponent `bits` u8 in 0..20, flags u8 = 0, entries `nentries` u32, `total_chunks` u32, 8-byte BLAKE2b seed); `(2^bits + 1)` monotonic bucket offsets u32 (first 0, last `nentries`); then `nentries` deduplicated `(tag u8, chunk_id of cw bytes LE)` records sorted by `(bucket, tag, chunk_id)`. Canonical value key for keyed BLAKE2b-64: signed int/datetime/decimal `'i'` + i64 LE; unsigned int/bool/char/labels `'u'` + u64 LE; float `'f'` + f64 LE (`-0.0` normalized to `+0.0`, NaN skipped); text `'s'` + UTF-8 bytes (target column: `INDEX` child if dictionary-encoded, else `ENDS`). Nulls are skipped. Bucket is the top `bits` bits of the hash (0 when `bits = 0`); `tag` is the lowest byte. Readers validate header, exact length and `total_chunks`, and fall back to a normal scan if absent or invalid.

## Special values

36 bytes in the header of the image, at `B` + 80 ([Header](header.md#header)). Bytes 0 and 1 are the magic flag: byte 0 is the number of rows beyond the first 16 that the writer defines (0 to 255, so the table has 16 to 271 rows), byte 1 is `0x5C`. Bytes 2 to 35 are a bitmap of 272 bits: bit *n* (byte `2 + n/8`, bit `n % 8`) is 1 (active) when row *n* is in use in this file and 0 (passive) when it is not. A reader rejects a file in which a bit at or beyond the defined row count is 1, or in which an active bit names a row this revision does not define (only rows 0 to 4 and 9 to 11 can be active). Rows:

| Row | Name | Stored as |
|---|---|---|
| 0 | NULL | a validity column exists; no stored value |
| 1 | NaN | quiet NaN of the column's float type (f2 `7E00`, f4 `7FC00000`, f8 `7FF8000000000000`) |
| 2, 3 | +Inf, -Inf | infinities of a float column |
| 4 | Zero | all bytes 0, any column |
| 5 to 8 | None, NIL, Undefined, NA | defined, never active: a null is stored as row 0, and a reader rejects a file that sets these bits |
| 9 | NaT | the i64 minimum, in an i8 column that is not decimal |
| 10, 11 | One, -One | 1 and -1 in an integer or float column (-1 not in an unsigned column; neither in a decimal column) |
| 12 to 15 | reserved | never active |

Bit 0 is 1 if and only if a validity column exists. A file cannot use a row that its table does not declare.

## Type codes

A code has 1, 2 or 4 bytes. A code stored in more bytes than it needs is widened: `0xTV` becomes `0xT00V` or `0xT000000V`.

| code | type | code | type |
|---|---|---|---|
| `0x30` | bool | `0xE2` | video |
| `0x40` to `0x43` | i1, i2, i4, i8 | `0xE3` | audio |
| `0x50` to `0x53` | u1, u2, u4, u8 | `0xE4` | vector |
| `0x61` to `0x63` | f2, f4, f8 | `0xE5` | matrix |
| `0x70` to `0x72` | char of 1, 2, 4 bytes | `0xE6` | tensor |
| `0x80` | bytes, as many in every row | `0xE7` | video with audio |
| `0x90` | text | `0xE8` | nominal |
| `0x99` | bytes of any length | `0xE9` | ordinal |
| `0xA1` to `0xAF` | complex | `0xEA` | json |
| `0xB0` to `0xB3` | fraction | `0xEB` | yaml |
| `0xC0004000 + p` | decimal with `p` places (0 to 18) | `0xEC` | table |
| `0xE1` | image | `0xED` to `0xEF` | tree, graph, state machine |
| `0xF1` | struct | `0xF2` | enum |
| `0xF3` | a Vcol file | | |

How each of them is split into stored columns: [Types](types.md).

## Label table

The names of a nominal or ordinal column: `CLB4`, width of a label u8 (1, 2), width of the length of a name u8 (1, 2, 4), u16 = 0; for each label: label, length of the name, name; `clb4`. Labels rise strictly, names are unique.

---

[Back to the overview](README.md)
