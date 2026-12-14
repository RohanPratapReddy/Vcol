# .vcol Format Specification — VCL7 (binary header) / VCL8 (row-group container)

Status: implemented by `vcol_format.py` (Python), `volumetric_engine.py` and `vcol_core.c` (header validation, writer). It replaces the VCL5 JSON header with a fixed-record binary header. Files written as VCL5 will not load in VCL7 readers.

Goals: speed (no text parsing, direct record indexing), efficiency (fixed-width records, string pool), safety (every offset and length is bounds-checked before use; no parser for untrusted text on the hot path).

## 1. Conventions

- All integers are **little-endian**. Floats are IEEE 754.
- All sections and data blobs start at an offset that is a multiple of **8** (zero padding between).
- All offsets in the header are relative to the **start of the header** (section offsets) or the **start of the data region** (blob offsets).
- Reserved fields MUST be written as zero. Readers MUST ignore reserved fields but MUST reject non-zero `flags` bits they do not know.
- CRC32 is IEEE 802.3 (zlib `crc32`).

## 2. File layout

```
+--------------------+  offset 0
| Prefix (32 bytes)  |
+--------------------+  offset 32
| Header             |  header_len bytes (section directory + sections)
+--------------------+  offset 32 + header_len (8-aligned)
| Data region        |  data_len bytes (column blobs, chunk blobs)
+--------------------+
```

### 2.1 Prefix (32 bytes)

| Off | Size | Field | Meaning |
|---|---|---|---|
| 0 | 4 | `magic` | ASCII `VCL7` |
| 4 | 2 | `version_minor` | Minor version of this format; major is encoded in the magic |
| 6 | 1 | `default_codec` | 0 none, 1 zstd, 2 zlib (see §6) |
| 7 | 1 | `flags` | bit0 = parquet-fallback payload (data region is a Parquet file, header empty); other bits reserved, must be 0 |
| 8 | 8 | `header_len` | Bytes in the header (multiple of 8) |
| 16 | 8 | `data_len` | Bytes in the data region |
| 24 | 4 | `header_crc32` | CRC32 of the header bytes |
| 28 | 4 | `reserved` | 0 |

Reader checks, in order: `magic` known; `32 + header_len + data_len == file_size`; `header_len <= 64 MiB`; `header_crc32` matches.

### 2.2 Header: section directory

The header starts with a section directory, followed by the sections.

```
u32 n_sections        (<= 32)
u32 reserved
SectionEntry[n_sections]   (32 bytes each)
```

`SectionEntry`:

| Off | Size | Field |
|---|---|---|
| 0 | 4 | `kind` (see §3) |
| 4 | 4 | `flags` (0 for now) |
| 8 | 8 | `offset` (from header start, 8-aligned) |
| 16 | 8 | `length` in bytes |
| 24 | 4 | `count` (records) |
| 28 | 4 | `record_size` |

Rules: `length == count * record_size` for record sections; every section lies fully inside the header; sections do not overlap; each `kind` appears at most once; unknown `kind` values with the high bit (`0x80000000`) set are optional and MUST be skipped; unknown required kinds make the file invalid.

## 3. Sections

| Kind | Name | Record size | Required |
|---|---|---|---|
| 1 | `STRINGS` | 1 (raw bytes) | yes |
| 2 | `TABLES` | 32 | yes |
| 3 | `COLUMNS` | 64 | yes |
| 4 | `CHUNKS` | 40 | yes (may be empty) |
| 5 | `MSB_DIR` | 32 | yes (may be empty) |
| 6 | `CHUNK_REFS` | 4 | yes (may be empty) |
| 7 | `TRANSFORMS` | 16 | optional |
| 8 | `TRANSFORM_COLS` | 4 | optional |
| 9 | `ROW_PERM` | 32 | optional |
| `0x80000001` | `META_JSON` | 1 | optional, UTF-8 JSON object, <= 1 MiB, never required to read data. Only `{"tz": {"<raw column>": "<label>"}}` is defined (§3.6); readers ignore other keys |

### 3.1 STRINGS

Concatenated UTF-8, no terminators. Referenced as `(off: u32, len: u32)` pairs. Every reference must lie inside the section and be valid UTF-8 (strict RFC 3629: no overlong forms, no surrogates, nothing above U+10FFFF). The C and Python validators both check every column and transform name.

### 3.2 TABLES (32 bytes)

Describes each sub-table (the engine's table ids, with table 0 as the unique/continuous-column table).

| Off | Size | Field |
|---|---|---|
| 0 | 4 | `table_id` |
| 4 | 1 | `lookup_mode` (0 nibble, 1 vector, 2 volumetric, 3 unique) |
| 5 | 1 | `index_bytes` (1, 2 or 4) |
| 6 | 1 | `n_breaks` (<= 8) |
| 7 | 1 | `is_linked` (1 if the table is a dimension of the linker) |
| 8 | 8 | `bit_breaks[8]` (u8 each, first `n_breaks` used) |
| 16 | 4 | `first_col` (index into COLUMNS) |
| 20 | 4 | `n_cols` |
| 24 | 8 | `n_unique` |

Table ids are unique. Columns of one table are contiguous in COLUMNS. Table 0 (`unique`, not linked) holds per-row columns, so each of its columns has `n_values == row count`. Auxiliary columns that belong to no table (the row permutation) use `table_id = 0xFFFFFFFF` and are not covered by any TABLES record.

The file row count is the sum of chunk `n_rows`; when there are no chunks it is table 0's `n_unique`. If both exist they must agree.

### 3.3 COLUMNS (64 bytes)

| Off | Size | Field |
|---|---|---|
| 0 | 4 | `name_off` (into STRINGS) |
| 4 | 4 | `name_len` |
| 8 | 4 | `table_id` |
| 12 | 4 | `local_col` (index within the table) |
| 16 | 1 | `logical_type` (§5) |
| 17 | 1 | `codec` (§6) |
| 18 | 1 | `col_flags`: bit0 sorted, bit1 has validity bitmap |
| 19 | 1 | `decimal_exp` (for logical type 14: stored integer / 10^`decimal_exp`; 0 to 18; must be 0 for other types) |
| 20 | 4 | `blob_crc32` (CRC32 of the stored blob) |
| 24 | 8 | `blob_off` (from data region start) |
| 32 | 8 | `blob_len` (stored bytes) |
| 40 | 8 | `n_values` |
| 48 | 8 | `raw_len` (decoded bytes; reader enforces a cap against decompression bombs) |
| 56 | 4 | `validity_col` (index into COLUMNS of the validity bitmap column, or `0xFFFFFFFF`) |
| 60 | 4 | reserved |

### 3.4 CHUNKS (40 bytes)

| Off | Size | Field |
|---|---|---|
| 0 | 4 | `chunk_id` (must equal the record index) |
| 4 | 4 | `n_rows` |
| 8 | 8 | `blob_off` |
| 16 | 8 | `blob_len` |
| 24 | 8 | `start_row` (physical position of the first row) |
| 32 | 4 | `blob_crc32` |
| 36 | 4 | reserved |

Chunks are ordered by `start_row`, do not overlap, and their `n_rows` sum to the file row count.

### 3.5 MSB_DIR and CHUNK_REFS

`MSB_DIR` is sorted by `(table_id, msb[0], msb[1], msb[2], msb[3])` so readers can binary-search it. 32 bytes per record:

| Off | Size | Field |
|---|---|---|
| 0 | 4 | `table_id` |
| 4 | 4 | `n_msb` (<= 4) |
| 8 | 16 | `msb[4]` (u32 each; unused entries 0) |
| 24 | 4 | `first_ref` (index into CHUNK_REFS) |
| 28 | 4 | `n_refs` |

`CHUNK_REFS` is an array of `u32` chunk ids. Every id must be `< CHUNKS.count`, and every `first_ref + n_refs` must be `<= CHUNK_REFS.count`.

### 3.6 TRANSFORMS and TRANSFORM_COLS

Record 16 bytes: `raw_name_off u32, raw_name_len u32, kind u8, n_subcols u8, param u16, first_subcol u32` (index into TRANSFORM_COLS, a `u32` array of COLUMNS indices). Records appear in the original input column order. `kind`: 0 datetime split, 1 scaled float (dictionary), 2 int delta, 3 raw numeric, 4 text, 5 float byte-stream-split, 6 scaled float byte-stream-split. For scaled floats the scale is `10^decimal_exp` of the sub-column. `param` (u16) is a bit field: bits 0-7 `step`, bits 8-11 `orig_ltype`, bit 12 `tz_aware`, all other bits must be zero. For `int_delta`, `step` is the base step (currently always 21): `value = base + delta`, where `base = floor((value + step/2) / step) * step` (exact integer arithmetic, so `delta` is in `[-10, 10]`). `orig_ltype` is the logical type code (§5) of the caller's dtype, used to restore it on read (0 means int64 for integer transforms and float64 for float transforms; 11 means bool, stored as 0/1 in an unsigned 8-bit column). `tz_aware` marks a datetime column whose values are UTC instants; its label is in META_JSON. A transform's validity bitmap, if any, is the `validity_col` of its first sub-column (§5). Datetime sub-columns are named `<col>__year`, `__month`, `__day`, `__hour`, `__minute`, `__second`, `__ms`, `__us`; absent parts are zero. Values are calendar fields of the UTC instant (naive datetimes are treated as UTC).

### 3.7 ROW_PERM (single record, 32 bytes)

Maps physical row position to original row number **within this file**. A VCL7 file is one row group, so the permutation is always local to it. In a VCL8 container the original row number of a result is `row_offset(row_group) + perm[i]`, where `row_offset` comes from the footer entry.

| Off | Size | Field |
|---|---|---|
| 0 | 4 | `col_index` (COLUMNS entry holding the permutation, uint32; named `__row_perm__`, `table_id = 0xFFFFFFFF`) |
| 4 | 1 | `mode` (0 identity, 1 plain permutation, 2 delta-coded permutation) |
| 5 | 3 | reserved |
| 8 | 8 | `n_rows` |
| 16 | 16 | reserved |

If `ROW_PERM` is absent or `mode == 0`, physical order equals input order. For `mode == 1` the column holds `perm[i]` directly. For `mode == 2` it holds first differences: `d[0] = perm[0]`, `d[i] = (perm[i] - perm[i-1]) mod 2^32`, and a reader recovers `perm = cumsum(d) mod 2^32`. Writers sort rows stably within a chunk path, so `perm` is a series of ascending runs and the deltas compress far better (about 3x on random data). The column may use codec 16 (byte-stream split). Zero-copy (codec 0) files use mode 1 so the permutation stays directly mappable. In both modes the result must be a bijection on `[0, n_rows)`; readers check this when loading it. Row-group size is chosen by the writer (recommended 1M rows or fewer) so a permutation stays small and local, and row groups can be written one at a time.

## 4. Data region

Blobs are referenced only through COLUMNS and CHUNKS. A blob is `blob_len` stored bytes, optionally followed by zero padding to 8 bytes. Validity: every `[blob_off, blob_off + blob_len)` lies inside `data_len`. Overlaps are allowed only if byte-identical references are intentional; writers should not emit them.

## 5. Logical types

| Code | Type |
|---|---|
| 1 | int8 · 2 int16 · 3 int32 · 4 int64 |
| 5 | uint8 · 6 uint16 · 7 uint32 · 8 uint64 |
| 9 | float32 · 10 float64 |
| 11 | bool (1 byte per value, 0 or 1) |
| 12 | utf8 string |
| 13 | timestamp, int64 nanoseconds since the Unix epoch, UTC |
| 14 | scaled decimal: stored as int32 or int64 according to the column's `raw_len / n_values`; real value = stored / 10^`decimal_exp` (fixed field in the COLUMNS record) |
| 15 | validity bitmap (1 bit per row, 1 = present) |

Nulls: validity is tracked per raw (input) column, not per stored sub-column. If a raw column has nulls, the first sub-column of its transform has `col_flags` bit1 set and `validity_col` pointing at a validity column; columns without nulls have no bitmap. A validity column has logical type 15, `table_id` `0xFFFFFFFF`, `n_values` = the file's row count, and `raw_len` = `ceil(n_values / 8)`. Bit `i` (least-significant bit first within each byte) is 1 when physical row `i` is present; padding bits must be 0. It is stored in the same physical row order as every other column and compressed with the file codec. A validity column has no validity of its own. Slots of null rows in the data columns hold an arbitrary valid value (writers repeat the first non-null value) and carry no meaning.

Query semantics: an equality predicate never matches a null; a `col IS NULL` predicate matches exactly the null rows. NaN is a value, not a null: a NaN predicate matches NaN values. Floats containing NaN or -0.0 are stored as raw bit patterns (`float_bss`, byte-stream-split) so the round trip is bit-exact.

Time zones: timezone-aware datetimes are stored as UTC instants with `tz_aware` set, and a label (IANA key, `UTC`, or a fixed offset such as `+05:30`) in META_JSON. Readers return the UTC instant; the label is metadata only. Naive datetimes carry no label. A column cannot mix naive and aware values.

## 6. Codecs

| Code | Name | Notes |
|---|---|---|
| 0 | none | Raw bytes. Enables zero-copy mmap access |
| 1 | zstd | Standard zstd frame |
| 2 | zlib | Standard zlib stream |
| 16 | bss | Byte-stream splitting of fixed-width values, applied before the file codec |
| 17 | nibble | Two 4-bit values per byte, **high nibble first** (element 0 in bits 7-4); an odd count leaves the last low nibble zero |
| 18 | text_zstd_dict | Text column compressed with zstd and an embedded dictionary (§6.1) |
| 19 | blocked | Numeric column stored as independently compressed blocks behind a checked index (§6.2) |

Code 20 and above are reserved. The Python `AdaptiveTextCodec` (Huffman plus LZMA) is not part of VCL7.

A reader MUST reject a file that uses a codec it does not implement. `raw_len` is checked against a reader-configured cap before decoding.

### 6.1 Text columns (`text_zstd_dict`)

Decoded form (`raw_len` bytes). `n_values` comes from the COLUMNS record, and the decoded bytes are:

```
u32 offsets[n_values + 1]   (offsets[0] = 0, non-decreasing, offsets[n] = total_bytes)
u8  bytes[total_bytes]      (UTF-8, concatenated values)
```

Stored blob:

```
u32 dict_len            (0 means no dictionary)
u8  dict[dict_len]      (zstd dictionary, <= 128 KiB)
u8  frame[...]          (one zstd frame of the decoded form, compressed with the dictionary)
```

A reader checks `dict_len` against the blob length, `offsets` monotonic and in range, and each value is valid UTF-8.

### 6.2 Blocked columns (`blocked`)

For numeric columns (not text, not validity) that are large enough for random access to matter. A reader can
answer a lookup by decoding one block instead of the whole column. The decoded form is the same as for the
other numeric codecs: `n_values` values of the logical type, `raw_len = n_values * itemsize`.

Stored blob (all integers little-endian):

```
u32 version        (1)
u32 block_values   (MUST equal 65536 / itemsize)
u32 n_blocks       (MUST equal ceil(n_values / block_values))
u32 flags          bit0 = values are byte-stream-split inside each block
                   bit1 = FIRST keys present      bit2 = PREFIX keys present   (bits 1 and 2 are exclusive)
u32 index_crc32    CRC-32 of everything from `offsets` to the end of `keys`
u32 offsets[n_blocks + 1]   (offsets[0] = 0, non-decreasing, offsets[n_blocks] = payload length; relative to the payload)
u32 crcs[n_blocks]          CRC-32 of each compressed block
u64 keys[n_blocks]          only when bit1 or bit2 is set
u8  payload[...]            the blocks, each one a complete file-codec frame (zstd or zlib)
```

Block `b` decodes to `block_values` values (the last block holds the remainder). Blocks use the file codec,
so there is no reason to write a blocked column into a file whose file codec is `none` (those files are read in place); a reader still decodes one correctly, treating each block as stored.

- **FIRST keys**: `keys[b]` is the first value of block `b`, widened to 64 bits. Used only for a column with the SORTED flag,
  so a reader binary-searches the keys, then searches inside one block.
- **PREFIX keys**: only for the row-permutation column in delta mode (mode 2). `keys[b]` is the running sum, modulo 2^32, of all
  stored deltas before block `b`. Decoding block `b` therefore starts from `keys[b]`.

A reader that answers a query from a blocked column checks the index CRC and the CRC of each block it reads. The
whole-blob CRC in the COLUMNS record is still the CRC of the stored blob and is checked by full verification.

Consequence: when the row permutation is blocked, a query checks that each permutation value it reads is in range, but the
check that the permutation is a bijection happens when the column is decoded in full (`verify`, `dump`, or a full read).

A writer should use this codec only when the blocked form is not much larger than the single-blob form (the
reference writer allows 6%) and only for columns of at least 256 KiB raw.

## 7. Validation (reader MUST enforce)

1. Prefix and CRC checks from §2.1.
2. Every section, string reference, blob and chunk lies inside its region; no arithmetic overflow (use checked 64-bit math).
3. Counts times record sizes equal section lengths; counts capped (columns <= 65,535, chunks <= 2^28).
4. Table ids unique; `first_col + n_cols` within COLUMNS; each column's `table_id` matches its table.
5. CHUNKS ordering, `chunk_id == index`, and total rows match.
6. MSB_DIR sort order and CHUNK_REFS range checks.
7. Blob CRCs verified on first access (or all at open in strict mode).
8. Decompressed size must equal `raw_len`. Blocked columns (§6.2): geometry fixed by the format, index CRC, offsets monotonic and ending at the payload length, per-block CRC and decoded size; the codec is not allowed on text or validity columns.
9. Validity: `has_validity` agrees with `validity_col`; the target is a validity column (logical type 15, `table_id` `0xFFFFFFFF`, `n_values` = row count, `raw_len` = `ceil(n / 8)`, zero padding bits); transform `param` has no unknown bits and `orig_ltype <= 13`; every transform has at least one sub-column; META_JSON, when read, is a bounded JSON object whose `tz` keys name existing columns.

## 8. Versioning

- `magic` carries the major version. A reader rejects any unknown magic.
- `version_minor` increases when optional sections or optional codecs are added. Readers accept any minor version of a known major.
- New required features raise the major version.

## 9. Row-group container (VCL8, streaming)

A sequence of complete VCL7 files (row groups) followed by a binary footer and a trailer. It replaces the VCL6 JSON directory.

```
[Container prefix, 32 bytes: "VCL8", u16 version = 8, zeros]
[row group 0: a full VCL7 file, zero-padded to 8 bytes]
[row group 1 ...]
[Footer]
[Trailer, 32 bytes]
```

Trailer (read first, from the end of the file): `footer_off u64, footer_len u64, footer_crc32 u32, n_row_groups u32, reserved u32 (0), reserved u32 (0), end_magic "8LCV"`. Readers check `end_magic`, that `footer_off >= 32` and `footer_off + footer_len == file_size - 32`, and the CRC.

Footer: `u32 n_rg, u32 n_stats, u32 strings_len, u32 reserved`, then `n_rg` entries of 64 bytes, then `n_stats` stat records of 32 bytes, then the string pool (padded to 8).

- Row-group entry: `offset u64, length u64, row_offset u64, n_rows u64, first_stat u32, n_stats u32, crc32 u32` (CRC of the row group's bytes), 20 reserved bytes.
- Stat record: `name_off u32, name_len u32, kind u8 (0 int64, 1 float64), 7 pad, min 8 bytes, max 8 bytes`. Only numeric columns have stats; text columns are not pruned.

Reading: a row group is a self-contained VCL7 file, so a reader opens it in place at `[offset, offset + length)` of the container (mapped, no copy). Every row group's own header CRC and every column and chunk CRC are checked before the data is used. The row-group `crc32` also covers padding and is checked in strict mode (`verify()`) or on request when opening.

Rules: offsets are 8-aligned, ascending, non-overlapping and lie before the footer; `row_offset` values are contiguous from 0. A global row number is `row_offset + (original row within the group)`.

## 10. Decisions

1. Row permutation is per row group: a VCL7 file is one row group and may carry its own permutation (§3.7); VCL8 containers combine row groups with `row_offset`.
2. Decimal scale is a fixed field (`decimal_exp`) in the COLUMNS record.
3. Text columns use zstd with an embedded dictionary (codec 18); the legacy adaptive text codec is out of the format.
4. Magic numbers VCL7 (file) and VCL8 (container) are confirmed.
5. Nulls use per-raw-column validity bitmaps (§5); queries use SQL-style null semantics.
6. NaN and -0.0 are preserved exactly; NaN predicates match NaN.
7. The caller's integer, float and bool dtypes are restored on read (`orig_ltype`); Python lists read back as int64 / float64 / bool.
8. Time zones are normalised to UTC instants plus a label in META_JSON.
9. The streaming cursor and the container reader verify the CRC of every chunk before scanning it.
10. Strings are stored exactly, including trailing NUL characters. Numpy str arrays cannot hold them, so the Python engine appends one SOH (0x01) to any in-memory string ending in NUL or SOH and removes it at the file boundary; the file never contains the marker. Readers return a numpy `str` array, or an `object` array when some value ends in NUL or SOH.
11. The C validator mirrors the Python one: UTF-8 names, column ownership, row-count and validity-size consistency, MSB directory order, transform and row-permutation records. A randomized test checks that C never accepts a header Python rejects.
12. The writer chooses between two layouts of the same format: grouped (rows ordered by chunk path, needs a row permutation) and flat (input order, one chunk, no permutation). Both are ordinary VCL7 files; `auto` keeps the smaller one.
13. Files written by the first VCL7 build stay readable: the old transform `param` (21 for `int_delta`, else 0) is the same value as the new bit field with `orig_ltype = 0` and `tz_aware = 0`.

## C reader and CLI

`vcol_read.c` / `vcol_cli.c` decode VCL7 files and VCL8 containers without Python (`make vcol`; needs zlib, and libzstd.so.1 at run time for zstd/text columns).
`vcol inspect|verify|dump`; dump emits CSV or JSONL in original input order, with `--columns`, `--where col=value` (equality, `null` matches nulls), `--limit`, `--row-id`.
Allocation is capped by `--max-column-bytes` (default 1 GiB). Parquet-fallback files are rejected. Floats print as the shortest string that round-trips; datetimes as `YYYY-MM-DDTHH:MM:SS.ffffff` (`Z` when tz-aware).
