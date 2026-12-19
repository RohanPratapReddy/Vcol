# VCL9 format specification

Status: current. VCL9 is the only format; the earlier VCL7/VCL8 formats were removed (see git history before commit "Remove VCL7/VCL8"). Reference implementation (Python package `vcol`): `vcol/core.py` (physical layer, reader and writer), `vcol/table.py` (logical columns, append), `vcol/stream.py` (bounded-memory writer). Fast reader: `native/vcol9_read.c` (section 11). Sections 1-9 are normative; sections 10-12 describe the reference writer, parser and engines (informative); section 13 lists what the format does not have. All integers are little-endian. All offsets and lengths are in bytes unless stated. A file is read from its end: footer, then master table, then header.

## 1. File order

```
[ header | data region | master table | footer(72) ]
  0         hdr_len      master_off     size-72
```

`hdr_len`, `data_end` (= `master_off`) and `master_off` are multiples of 8. Every byte of the data region that is not owned by a stream or blob is alignment padding and MUST be zero.

**Identification.** File extension `.vcol`. Media type `application/vnd.vcol` (proposed: it is not registered with IANA; `packaging/vcol-mime.xml` is a shared-mime-info entry). A file starts with the bytes `VCL9` and ends with the 8 bytes `FLCVFCLV`; `vcol.MEDIA_TYPE` holds the media type and `mimetypes.guess_type("x.vcol")` knows it once `vcol` is imported.

## 2. Footer (72 bytes, at `size-72`)

| Off | Size | Field |
|---|---|---|
| 0 | 4 | `VCLF` |
| 4 | 2 | footer version (1 or 2 in older files, section 14; 3 in every file the current writer produces, section 16) |
| 6 | 2 | reserved (0) |
| 8 | 8 | file size |
| 16 | 8 | `hdr_len` |
| 24 | 8 | data start (= `hdr_len`) |
| 32 | 8 | data end |
| 40 | 8 | `master_off` (= data end) |
| 48 | 8 | master length |
| 56 | 4 | CRC-32 of the master table |
| 60 | 4 | CRC-32 of footer bytes 0..60 |
| 64 | 8 | `FLCVFCLV` |

Reader checks, in this order: size at least 56+32+72; end magic and `VCLF`; footer CRC; footer file size equals the real size; `hdr_len % 8 == 0`, `data_start == hdr_len`, `data_end == master_off`, `master_off % 8 == 0`, `master_off + master_len + 72 == size`, `hdr_len <= data_end`; master CRC.

## 3. Header

| Off | Size | Field |
|---|---|---|
| 0 | 4 | `VCL9` (56 43 4C 39) |
| 4 | 4 | flags: bytes `00 10 00 00` exactly for footer version 1, `00 20 00 00` for version 2, `00 30 00 00` for version 3; any other value is rejected |
| 8 | 8 | file size (must equal footer) |
| 16 | 8 | `hdr_len` (must equal footer) |
| 24 | 32 | SHA-256 of header bytes `56..hdr_len` |
| 56 | 8 | `ncols` |
| 64 | 8 | `nrows` |
| 72 | 1 | column flag: `(nlw << 2) \| 1`; name-length width is `1 << nlw` bytes |
| 73 | 1 | partition flag: `cw`; index width is `1 << cw` bytes |
| 74 | 1 | reserved (0) |
| 75 | 4 | column table size `csz` |
| 79 | 4 | partition table size `psz` |
| 83 | 4 | transform table size `xsz` (0 unless the file has virtual columns, section 14; footer version 2 and up) |
| 87 | 36 | special-values table (footer version 3 only, section 16); in versions 1 and 2 `CTAB` starts here |
| 87 | 4+csz+4 | `CTAB`, column table, `ctab` |
| .. | 4+psz+4 | `PTAB`, partition table, `ptab` |
| .. | 4+xsz+4 | `XTAB`, transform table, `xtab` (only when `xsz` > 0) |
| .. | 32 | SHA-256 of the master table |
| .. | .. | zero padding up to `hdr_len` |

Column entry: `name_len` (`1<<nlw` bytes), `dtype` (1), `flags` (1: must be 0, except for dtype 12 where it is the number of decimal places, section 14), name (UTF-8, not empty, unique). The entries must fill `csz` exactly.

dtype codes: 1 i1, 2 i2, 3 i4, 4 i8, 5 u1, 6 u2, 7 u4, 8 u8 (values below 2^63), 9 f4, 10 f8; with footer version 2 or 3 also 11 f2 (IEEE 754 binary16) and 12 decimal64 (section 14).

Partition entry (one per column, in column order): `n_cols` (`1<<cw` bytes, must be 1), `col_index` (`1<<cw`, must equal the entry's position), `kind` (1, must be 0), `enc` (1), `codec` (1, 255), `block_flag` (1; 16 when the column has more than one block, else 0), `item_width` (1), `levels` (1, must be 1), `level_width` (1, 0), `values_per_block` (u32).

## 4. Encoding byte

`enc = dictionary(0x20) | byte_split(0x10) | packing(low nibble)`; bits 6 and 7 must be 0.

| Packing | Meaning | Block payload |
|---|---|---|
| 0 plain | values | `count * itemsize` bytes (byte-split: all byte 0s, then all byte 1s, ...) |
| 3 constant | one value, dictionary only | no blocks; the dictionary holds exactly one value |
| 4 delta | wrapped differences | i64 first value, then `count` differences as unsigned integers of the item size (byte-split optional) |
| 5 bit-packed | `min` + packed offsets | i64 min, then `(count*bits+7)/8` bytes, little-endian bit order |
| 6 delta + bit-packed | zigzag differences | i64 first value, then zigzag(difference) in `bits` bits |
| 7 sparse (footer version 3, section 16) | every value but a default | u32 payload length in front of the block, then the exceptions only |

With the dictionary bit set, the stream holds ids (u1 if the dictionary has up to 256 values, u2 up to 65536, else u4) and the dictionary stream holds the sorted, strictly increasing values with its own encoding byte and bit width in the master record. `item_width` is the bit width when packing is 5 or 6, otherwise the id or value width. Blocks hold `65536 / itemsize` values (the last block fewer). A block is **stored raw** when its stored length equals its payload length; otherwise it is a zstd frame whose decompressed length must equal the payload length.

## 5. Master table

`MLKP`, `ncols` (u32), `ext_off` (u32, 0 if none), 4 zero bytes, then for each column a 40-byte short record, followed immediately by a 40-byte long record when the short record's bit 0 is set. After the records comes the arrays area (each array padded to 8 bytes), then the optional extension section at `ext_off` (multiple of 8).

Short record: `flags`(1: bit0 long form, bit1 stream arrays present, bit2 dictionary arrays present, bit4 always set), `dtype`(1, equals column table), `item_width`(1, equals partition table), `size_width`(1: 2 or 4), `stream_off`(u32, units of 8 bytes from data start), `stream_len`(u32), `dict_off`(u32, units of 8), `dict_len`(u32), `dict_count`(u32), `stream_crc`(u32), `dict_crc`(u32), `hist_off`(u32, 0), `dict_enc`(1), `dict_bits`(1), padding.

A column with exactly one block per stream uses the short form: its CRCs are in the record and there are no zone maps (one block cannot be pruned). A column with more blocks uses the long form: `n_blocks`, `arrays_off` (offset inside the master), and `n_dict_blocks` (the other long-record fields are 0). Arrays at `arrays_off`, in order: stream block sizes (`u{size_width}`), stream CRC-32s (u4), zone minimum, zone maximum (f8 for non-dictionary float columns, otherwise i8; for dictionary columns the zone covers ids), then, if there is a dictionary: dictionary block sizes, dictionary CRC-32s, first value of each dictionary block (f8 for floats, else i8).

Readers verify that the summed block sizes equal the stream length, block counts equal `ceil(count / values_per_block)`, streams lie inside the data region, and that dictionaries are strictly increasing.

## 6. Extension section (logical columns)

`XTBL`, record count (u32), then 48-byte records: `col_index`(u32), `kind`(1), `flags`(1, 0), reserved(2), `param`(i32), `valid_index`(u32, `0xFFFFFFFF` if none), `count`(u32), `blob_off`(u64, from data start, multiple of 8), `blob_len`(u64), `blob_crc`(u32), `raw_len`(u32), 4 padding. At most one logical record (kinds 0 to 5) and at most one record of each optional kind (6 to 11) per column; all indices must be valid; blobs lie in the data region. `flags` is 0, or 1 for an *optional* record, which carries an accelerator only: a reader that does not know its kind skips it (it still checks the indices, the blob range and that the blob lies in the data region, and the blob is covered by the padding check), and ignoring it never changes an answer. The record count is at most six times the column count.

| kind | Meaning | Physical column |
|---|---|---|
| 0 | plain | any numeric |
| 1 | text | unsigned ids into the string blob; `count` strings |
| 2 | datetime | i8; `param` indexes `[Y,M,W,D,h,m,s,ms,us,ns]`; NaT is the i64 minimum |
| 3 | scaled float | i8; value = integer / 10^`param`, `param` 0..6, written only when bit-exact |
| 4 | bool | u1 holding 0 or 1 |
| 5 | row permutation | u4 column named `\0perm`: physical row i holds original row perm[i]; must be a bijection |

**Block filter (kind 6, optional, `flags` = 1).** One record per column that has at least two blocks in its value stream (not constant columns). It lets an equality scan skip blocks the zone map cannot exclude (values spread over the whole range, but few per block). `param` = `mode | (probes << 8)`: mode 1 is an exact bitmap of dictionary ids (only dictionary columns with at most 4096 entries; probes 0), mode 2 is a Bloom filter (probes 3). `count` = bits per block: mode 1 `(dict_count + 63) & ~63`, mode 2 a power of two from 64 to 8192. `valid_index` = `0xFFFFFFFF`; `blob_off`/`blob_len` locate the filters (stored raw, `raw_len == blob_len`, CRC-32 in `blob_crc`): `n_blocks` filters of `count / 8` bytes each, in block order. The key of a value is its dictionary id for a dictionary column; otherwise its value: an integer as a signed 64-bit number, a float (32-bit widened) as the bits of its double with -0.0 replaced by +0.0 (NaN is never a key: no equality predicate matches it). Mode 1: bit `id` of the block's filter is set when the id occurs in the block. Mode 2: `h = fmix(key)` with `fmix(z)`: `z += 0x9E3779B97F4A7C15; z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9; z = (z ^ (z >> 27)) * 0x94D049BB133111EB; return z ^ (z >> 31)` (64-bit wrapping); `h1` = the low 32 bits of `h`, `h2` = its high 32 bits OR 1; probe `j` (0, 1, 2) sets bit `(h1 + j * h2) mod 2^32 & (count - 1)`. A filter must hold every key of its block (no false negatives; false positives are allowed): `verify` rejects a file in which a block holds a key that its filter excludes. A reader tests the filter after the zone map and decodes only the blocks that pass. The writer builds a filter only when it pays: a Bloom filter needs at most 819 distinct keys in every block (sized to the largest, about 10 bits per key), and it is dropped when a value the column holds would pass more than half of the blocks on average. Random columns, and columns in which every block holds every value, get none.

**Sorted column (kind 7, optional, `flags` = 1).** One record per column that has at least two blocks in its value stream and whose stored values never decrease from one row to the next (for a dictionary column: the ids; floats hold no NaN). Every other field is 0 (`valid_index` `0xFFFFFFFF`, no blob). It says that the zone arrays of the column (section 5) ascend, so the blocks that can hold a value are one contiguous run, found by two binary searches over the block maximums and minimums instead of a pass over all of them. Clustering a table by a column (`cluster_by`, section 10) makes that column sorted, and so does writing rows in order. `verify` rejects a file in which a column marked sorted decreases anywhere. A reader that ignores the record scans the zone arrays as before.

**Value counts (kind 8, optional, `flags` = 1).** One record per dictionary column (not constant ones) that has a dictionary written by the writer's analysis: the number of rows that hold each dictionary value, in dictionary order. `param` = bytes per count (4, or 8 when the table has 2^32 rows or more), `count` = dictionary entries, `valid_index` `0xFFFFFFFF`, `blob_len` = `count * param` (raw, `raw_len == blob_len`, CRC-32 in `blob_crc`), little-endian. The counts add up to the row count; a reader rejects a file where they do not. They count stored values: for a nullable column the null slots hold forward-filled values, so a reader may answer a count from them only when the condition does not involve a validity column. They give the exact number of rows for an equality, and for a range the sum over its ids, without reading a block (`v9_count`, `Table.count`).

**Histogram (kind 11, optional, `flags` = 1).** One record per column that is not a dictionary column, not constant, has no validity column, has no extension record other than datetime (kind 2) or scaled (kind 3), has a name that does not start with NUL, is not u8, has at least 1024 rows and (for a float column) holds no NaN and no infinity and has a smallest value below its largest. `param` = bytes per count (4, or 8 when the table has 2^32 rows or more), `count` = the number of buckets (the writer uses 64; a reader accepts 2 to 4096), `valid_index` `0xFFFFFFFF`, `blob_len = 16 + count * param` (raw, `raw_len == blob_len`, CRC-32 in `blob_crc`, little endian): the column's smallest value, its largest value (each 8 bytes: a signed 64-bit integer for an integer, datetime, decimal or scaled column, the bits of an IEEE double for a float column; f2 and f4 values are widened), then the row count of each bucket. The values are the stored ones (the scaled and decimal integers, the datetime ticks). An integer value `v` belongs to bucket `floor((v - min) * count / (max - min + 1))`, computed without overflow; a float value to bucket `min(count - 1, floor(((v - min) / (max - min)) * count))` in IEEE double arithmetic, each operation rounded on its own (no fused multiply-add). The counts add up to the row count and `min <= max` (`min < max` for floats); a reader rejects a file where they do not. `verify` recounts every histogram from the column and rejects one that differs. The histogram gives bounds without reading a block: the buckets a range covers entirely are a lower bound, the buckets it touches (plus the neighbours of the end buckets for floats, whose bucket rule is arithmetic on doubles) an upper bound, and they are equal when the range ends on bucket edges or misses or covers the column (`Table.estimate`, `Table.histogram`). A reader that does not know the kind ignores it.

**Clustering key (kind 9, optional, `flags` = 1).** On the row-permutation column (kind 5) of a clustered file: the blob is the UTF-8 name of the column the rows were sorted by (1 to 65535 bytes, raw, CRC-32 in `blob_crc`, `count` 0, `param` 0). It names a column that exists. It changes no value; it lets append and compact rewrite the file with the same clustering.

**Upper-level zone maps (kind 10, optional, `flags` = 1).** A second level of chunking: one record for a column that has zone maps (not a constant column) and 256 or more blocks. `param` = blocks per group (the writer uses 64), `count` = groups = `ceil(blocks / param)`, `valid_index` `0xFFFFFFFF`, blob = the minimum of every group's block minimums, then the maximum of every group's block maximums (`count` 8-byte values each, int64, or doubles where the zone maps are doubles), raw, CRC-32 in `blob_crc`, `blob_len = 16 * count`. A reader checks that each value is exactly the extreme of its group's block zone maps and rejects the file otherwise (a forged bound would hide blocks); a reader that does not know the kind ignores it. A scan compares the group's bounds first and skips all its blocks at once when they exclude the value or range.

String blob (stored raw when `blob_len == raw_len`, else zstd): `count+1` u32 offsets starting at 0 and ending at the byte length, then UTF-8 bytes. Strings are sorted by their UTF-8 bytes and unique. Nulls: `valid_index` names a u1 column called `\0valid:<name>`; 1 = value present. Null slots in the data column hold an arbitrary value (writers forward-fill). Column names starting with `\0` are reserved for hidden columns.

## 7. Reader obligations

1. Never read outside the file; every offset, length, count and width is checked before use.
2. Reject, never repair: any failed check in sections 2, 3, 5 and 6 makes the file invalid.
3. Per-block CRC-32 is checked on every block read unless the caller explicitly opts out after an earlier full verification.
4. `verify` additionally checks: all blocks, padding bytes are zero, dictionaries strictly sorted, text ids in range, validity values 0 or 1, permutation is a bijection.

## 8. Equality fetch (informative)

A predicate is an equality or a range (lower and upper bound, each open, inclusive or exclusive; NaN and nulls are in no range). A range on a dictionary column becomes the ids from the first value that satisfies the lower bound to the last that satisfies the upper bound (binary searches over the dictionary blocks' first keys, then inside one block); on a text column the bounds are looked up bytewise in the sorted string table (`v9_text_bound`); on a scaled-decimal column a bound that is not a multiple of the scale falls between two stored values and is rounded inward; on a datetime column the bounds are converted to the column's unit (a bound that cannot be converted exactly is an error, not an empty answer) and NaT is never in a range. Zone maps keep the blocks whose [min, max] meets the range; for a sorted column (kind 7) the blocks are one run found by binary search; block filters are used for equality only. Translate each predicate into a physical id or value; skip blocks whose zone map excludes it, then blocks whose filter (section 6, kind 6) excludes it; order predicates by estimated matches (dictionary: rows / dictionary count; otherwise surviving blocks times block rows); decode only the surviving blocks of the first predicate, then check later predicates only at the surviving rows. For nullable columns add `valid == 1`; a null predicate becomes `valid == 0`. With a row permutation, map physical rows back through the permutation and sort.

## 9. Conformance

`conformance/` holds vectors (`*.vcol` with expected values in `*.json`) that every reader must decode identically, and `conformance/make_vectors.py` regenerates them. A conforming reader must also reject every file produced by flipping any single bit of any vector.

## 10. Writers (informative)

Nothing in this section is needed to read a file. The reference stream writer (`vcol/stream.py`) works in three passes over its source (logical decisions, physical statistics, encoding), regroups rows into chunks of 262,144 rows so block boundaries never depend on how the source was chunked, encodes blocks on a thread pool, spills them to a file next to the output, and writes the header last. Memory is bounded by the chunk size and the number of distinct values (at most 2^20 per dictionary column, 2^23 distinct strings). Encodings are chosen by trial compression of a sample of 65,536-row units (the first four, every 8th, at most 24 more, and the last), using whole-column facts (value span, delta width, distinct values) from the statistics pass; the result depends only on the data, never on chunking or thread count. Row clustering needs a global sort and is therefore only available when the whole table is in memory.

**C writer** (`native/vcol9_write.c`, header `vcol9_write.h`; `stream.write_stream` and `write_table` use it when the library and libzstd are present ; there is no other writer: without the library and libzstd writing raises an error, reading still has the Python reader). One C call, `v9t_write`, takes the user's columns as they are (numbers, bools, datetimes, text as Arrow or UCS-4 buffers, null masks) and does everything else in C on up to 64 threads: string tables and ids (per-range hash tables, merged, sorted with a parallel merge sort), validity columns and forward fill under nulls, datetime ticks, exact decimal scaling of doubles (the smallest exact scale, kept only when the integers compress smaller on the first 100,000 rows), row clustering with the permutation column (stable radix sort, nulls last, NaN / NaT last), per-column statistics and distinct values (radix sort), trial compression of every candidate encoding on a sample of section 10, dictionary against raw, block encoding and compression, concurrent compression of the string tables (big ones on several zstd threads), CRCs, the master table, the SHA-256 header and the file. Python objects are parsed in C: the library is a real CPython extension (`vcol._vcolc`, `native/vcol9_py.c`, built against the Python and NumPy C APIs) and `write_columns` / `SpillWriter` read ndarrays, masked arrays, lists, tuples, object arrays, NumPy scalars and Arrow arrays (`__arrow_c_array__`, zero copy for `large_string`) directly, converting `str`, `int`, `float`, `bool`, `None` and datetimes there. Tables larger than 2 GiB are written by the same C code through a spill: `v9s_push` appends each chunk to files next to the output (numbers as they are, text as rebased Arrow offsets and UTF-8, nulls as bytes), `v9s_finish` maps them and calls `v9t_write`, so the input is paged by the operating system and the file is byte-identical to the in-memory result (`tests/table_check.c` compares them). Clustering works the same way: each reordered column is written to a mapped temporary file as soon as it is produced (columns of at least `VCOL_SPILL_MB`, default 256, MB), with the stage's working memory gated, so a clustered table larger than memory is written column by column. Chunks must keep their column types (the front end rejects a type change between chunks for in-memory and spilled writes alike, since NumPy would otherwise promote silently). The statistics pass bounds its key arrays to `VCOL_MEM_MB` (default 2048) MB in flight, and columns that need no change (plain numbers without nulls, datetimes) are encoded straight from the caller's buffer without a copy. An 80-million-row, 4-column table (2.5 GiB) was written and verified in 36 s with 6 GB peak resident (including the mapped spill pages). The conformance vectors (made by the earlier Python writer) are reproduced byte for byte. Compressed bytes can differ between zstd versions, and string tables compressed on several zstd threads differ slightly from single-thread frames. A nullable text column always carries the empty string in its table (nulls are stored as ""). Clustering by a nullable column fills nulls after sorting. Dictionaries are never used for float columns that contain NaN (a dictionary may not hold one, section 7) or -0.0 (it would return as +0.0). Checked with ASan/UBSan and TSan on every dtype and value pattern (`tests/writer_check.c`) and on the logical layer with nulls, text, datetimes, scaling and clustering (`tests/table_check.c`). The decision level (zstd level of the trial compressions) defaults to the write level; `VCOL_DECIDE_LEVEL` lowers it (level 1: Higgs 2.6 to 1.9 s, +0.6% size).

## 11. Parser (informative; C reader `native/vcol9_read.c`, header `vcol9_read.h`)

One parser implements sections 1-7; the Python reader (`vcol/core.py`) is the reference it must agree with, and the conformance vectors (section 9) plus a libFuzzer harness (`fuzz/`) keep them in step.

- **Open order**: footer, master table (CRC), header (SHA-256 of the header and of the master), column and partition tables, master records, extension records. Any failure rejects the file; nothing is repaired. Footer, header and master are always checked. Per-block CRC-32 is checked on every block read unless the caller opens with `V9_SKIP_CRC` after a full `v9_verify`.
- **Input**: a memory image (`v9_open_buf`, caller keeps it alive) or a read-only mapping (`v9_open_path`; with `v9_set_no_mmap(1)` or `VCOL_NO_MMAP=1` the file is read into private memory instead, which a concurrent truncation or rewrite cannot affect). The file is never written.
- **Compression**: blocks stored raw need no library. zstd blocks need libzstd, loaded at run time with dlopen (`v9_have_zstd()`; fixed system directories first, `VCOL_ZSTD_LIBRARY` pins one path) or linked statically (`VCOL_STATIC_ZSTD`, release wheels); without it the reader reports the file as unusable and the package falls back to the Python reader.
- **Limits**: any single decoded column or full-table result is capped (default 4 GiB; `v9_set_limit` for one handle, `v9_set_default_limit` or `VCOL_LIMIT_MB` for files opened afterwards); the cap also applies to string-table blobs. Counts, offsets and widths are range-checked before allocation.
- **Operations**: metadata (`v9_nrows`, `v9_ncols`, column name, dtype, kind, param, validity index, string count, `v9_find_col`); `v9_read_column` and `v9_read_columns` (columns and blocks decoded on up to 8 threads straight into the caller's buffers); `v9_take` (values at given rows, each block decoded once per run of rows); `v9_fetch` (section 8, equality predicates, ascending physical rows); `v9_text_table` (verified string table, cached for the life of the file) and `v9_text_find` (binary search by UTF-8 bytes); `v9_verify` (section 7.4; memory is one block per column plus the dictionaries and one bit per row for a permutation, whatever the row count); `v9_text_tables` (prepares several string tables on several threads).
- **Dictionary cache**: a column's decoded dictionary is cached per open file under a mutex, so repeated `take` and `fetch` calls do not reload it.
- **Threads**: `v9_read_columns`, the first-predicate scan of `v9_fetch` and `v9_text_tables` use several threads internally (checked with ThreadSanitizer and AddressSanitizer on multi-block files, `tests/threads_check.c`). A `V9File` keeps one scratch buffer for the single-threaded paths, so calls on the same handle must not overlap; use one handle per thread (a file may be opened several times). Concurrent use of `take`, `fetch` and text lookups on one handle from several caller threads is not part of the contract.
- **Safety checks run in CI**: AddressSanitizer/UBSan, ThreadSanitizer, a 60 s fuzz run of the reader, one of the writer (spill writer equals memory writer, round trip) and one of the engine's manifests and lock files (`docs/SECURITY.md`). The C file builds without warnings under gcc and clang (`-Wall -Wextra -Werror`).

## 12. Engines (informative)

Both engines use the same layout and the same parser; they differ in how a file is produced or consumed.

**Small engine (read side, tables up to about 1 GB, file mapped)**
- Whole-table read: C decode into the caller's arrays, one task per column or block range; blocks stored raw are copied without decompression.
- Equality fetch: section 8, in C, including zone-map pruning and packed compares; text predicates use `v9_text_find`. When 6 or more blocks of the first predicate survive the zone map they are scanned on up to 8 threads (contiguous runs of blocks, own scratch buffers, row lists joined in block order, so the result is identical to a single-threaded scan).
- `Table.take(column, rows)`: sparse selections use `v9_take`; selections touching 4 or more blocks (and a column of at most 256 MiB) decode the column in parallel and index it.
- Text columns: string table cached in C, strings built lazily in Python; many ids share objects.
- `Table.to_arrow(text="dictionary"|"string")` returns a pyarrow table without creating Python strings: a text column becomes a dictionary array whose dictionary is the verified string table used as Arrow buffers (offsets as int32, or int64 when the bytes reach 2 GiB). Measured (best of 7, ms, Parquet zstd `read_table` in brackets): ag_news 66 [37], imdb 85 [38], data_jobs 112 [447], wikitext 3.9 [2.8], adult 3.3 [12.3].
- Raw string tables (`raw_text=True`, `--raw-text`, and the profile `zero`): the blob is stored uncompressed (`blob_len == raw_len`, section 6), which skips decompression on read. Same data, `to_arrow` dictionary: ag_news 28 ms, imdb 32 ms (both ahead of Parquet), data_jobs 102; files are 3x larger for text-heavy tables (ag_news 29.1 MB against 9.2 MB, Parquet 18.6 MB).
- Without the C library the Python reader gives identical results, more slowly.
- A compressed string table is one zstd stream: one frame, or several independent frames back to back (the writer uses frames of 4 MiB of content for tables of 8 MiB or more, so the reader can decode them on up to 8 threads; each frame declares its content size, otherwise the reader decodes the stream in one call). A reader must accept both; the sizes of the frames add up to `raw_len`. ag_news whole-table read 113 ms -> 78 ms, file 1% larger.
- String tables are decoded and checked once per open file; a table of 4 MiB or more is checked on up to 8 threads, and `read_all` prepares the tables of several text columns concurrently while the main thread builds the Python strings of the finished ones. The remaining cost of `read_all` on long strings is one zstd frame per table (sequential, ag_news 48 ms) and creating Python `str` objects (holds the GIL, ag_news 58 ms); Parquet returns Arrow buffers and creates none, so the like-for-like comparison is `to_arrow`.

**Concurrent engine (`native/vcol9_engine.c`, header `vcol9_engine.h`; Python front end `vcol/engine.py`)**
- A *dataset* is a directory of immutable segment files (`seg-<16 hex>.vcol`, ordinary VCL9 files with the same columns; or a copy of a container file (section 15) whose segments are listed one by one as byte ranges, `seg FILE ROWS BYTES OFFSET LENGTH`, so the file is never changed while the manifest lists it; `Dataset.append_container`) and one text manifest per version (`MANIFEST-<8 digits>.txt`, never modified; the highest number is current). Readers work on one version and never block, or are blocked by, writers.
- **Commit**: a writer builds its segment away from every lock, then publishes it by creating the next manifest with `link()`, which fails if the file exists (compare-and-swap). *Optimistic* mode retries the commit only (re-read the manifest, create the next one) when it loses a race; *pessimistic* mode holds an exclusive dataset lock from reading the manifest to the commit and never retries. Both give one new version per commit, with no commit lost or repeated (tests with threads and with separate processes).
- **Locks and deadlocks** (`v9e_txn_begin`, `v9e_lock`, `v9e_unlock_all`): locks of one process are exclusive in memory with a waits-for graph; a wait that closes a cycle aborts the youngest transaction of the cycle (`V9E_DEADLOCK`, the caller releases and retries); other processes are excluded by a `.lock` file (`O_EXCL`) with timeouts, and files left by dead processes are broken. Taking locks in sorted path order cannot deadlock.
- **Workers and heap**: `v9e_open(dir, workers, cache_bytes)` starts a pool of C threads, each with its own file handle per segment. A byte-budgeted LRU heap, shared by the workers, caches per-segment predicate results, decoded columns and string tables; a miss is loaded by one worker while the others wait for it (single flight), and entries in use are pinned.
- **Operations** (all spread over segments, and for `v9e_fetch_jobs` over queries, on the workers): `v9e_fetch_jobs` (equality scans), `v9e_take` (values at ascending global rows), `v9e_take_text` (strings in Arrow layout from the shared string tables), `v9e_text_find`, `v9e_read_column`, `v9e_vacuum`.
- Checked with ASan/UBSan and TSan (`tests/engine_check.c`: concurrent publishers, shared readers, text gathers, deadlock) and `tests/test_engine9.py`.
- Queries by name (`v9e_query_many`): column lookup, translation of values (scaled decimals, datetimes, booleans, nulls through the validity columns), string-table lookups in every segment and the scans of all segments of all queries run in C. The reader is the C type `vcol._vcolc.Reader`: it parses the condition dicts and column lists, builds the NumPy arrays, masked arrays, `datetime64` views, `str` objects and Arrow `large_string` arrays (through the Arrow C data interface) itself, and releases the GIL around every engine call. What stays in Python: `Dataset` / transactions (ctypes calls into the same loaded extension, so locks and caches are shared), the exception classes, and the single-file `Table` reader. Lists and object arrays of `int` / `float` / `bool` / `None` are converted by C too (`v9p_numbers`, exact types recognised by their type object); other object types go through NumPy. Datetime query values (ISO 8601 text, `datetime64` of any unit, dates) are parsed and rescaled to the column's unit in C (`parse_iso`, `time_convert`).
- Warm-up and queries on one engine: queries hold the read side of a lock and `v9e_warm` (`Reader.warm()`) the write side, so a warm-up waits for running queries and queries wait for a running warm-up; they never overlap. Checked with ASan/UBSan and TSan in `tests/engine_check.c`.
- Warm-up (`v9e_warm`, `Reader(..., warm=True)`, the default): opening a reader is the slow, one-time stage. It opens every segment for every worker (master table, column types, block tables, zone maps), checks the CRC of every block once and remembers it (later reads skip it; the flags are one reference-counted array per stream, shared by the handles of a file), prefaults the mapping, decodes dictionaries and string tables (string tables go into the heap), and loads decoded columns into the heap until `warm_fraction` (default 0.5) of it is used: the columns named in `warm_columns` first, then the others from the smallest up. After that, column lookup is a hash probe, equality scans over a cached column run over its decoded memory (`v9_fetch_dec`; the encoded blocks are used only when a predicate column is not in the heap), `take` of a dense selection indexes the cached column, and nothing is decompressed twice. A corrupt block is reported at open. `warm=False` opens lazily; `warm="lazy-verify"` opens without the block check and without preloading columns, and a background thread (private handles) checks every block: `Reader.verification()` returns `('running' | 'ok' | 'corrupt', message)` and once corruption is found every call of the reader raises. `Reader.warm(verify, fraction, columns)` repeats the stage (not while queries run on the reader) and `Reader.warmed` reports what was loaded. `Table(path, warm=True)` / `Table.warm()` do the same for one file (blocks checked, dictionaries and string tables decoded, permutation verified); `warm="background"` returns at once and the first call that reads data waits for it.

**Stream engine (write side, tables larger than RAM)**
- `vcol/stream.py`, section 10. Output is byte-identical whatever the chunking or thread count. Verified at 40M rows with a peak of about 300 MB.
- `append`: rewrite to a temporary file next to the original (old rows in batches, then the new rows), then an atomic rename. Output equals writing all rows at once. Column types must match (same text or numeric kind, safe same-kind casts only, integer to float refused, datetime unit must match). A clustered file (row permutation) is rewritten with the clustering key it records (kind 9): the old rows come first, then the new rows, then all rows are sorted again by the key; the whole table is held in memory for that. Files that do not record their key are refused. Cost grows with file size. `append_chunk` (section 15) appends without rewriting.
- `compact(path, level=19)` / `vcol compact FILE`: re-encodes a file at a higher zstd level (write fast now, compact later; `compact_async` runs it on a background thread). The new file is written next to the old one, fully verified, and replaces it only if it is smaller. Same restrictions as append (a clustered file keeps its key and is held in memory while it is rewritten).
- Interop (`vcol/interop.py`): `read` / `write` and `Table.to_pandas`, `to_polars`, `to_arrow`, `__arrow_c_stream__` bridge to pandas, polars, pyarrow and DuckDB; a `where` filter uses the equality fetch of section 8 so only matching rows are decoded. Anything that is not representable (time-zone timestamps, nested types, decimals) is refused by name, or dropped on request. The package `vcolio` (separate distribution) is a json-shaped front end (`dump`, `dumps`, `load`, `loads`) over these functions.
- Converters (`vcol/convert.py`): Parquet, Arrow IPC, CSV, JSONL and Excel (.xlsx) in and out, streaming, atomic output; unsupported types are refused by name or dropped on request. Excel limits: 1,048,575 rows, integers up to 2^53, cells up to 32,767 characters, one type per column.

## 13. Not in VCL9

These were designed in the earlier layout notes. Their fields are fixed (rejected if set), so a later version can add them. Status as of this version:

| Feature | Where it is fixed in VCL9 | Status |
|---|---|---|
| Per-block filters | | **done**: optional record kind 6 (section 6) |
| Sorted-column marker | | **done**: optional record kind 7 |
| Exact match counts | master `hist_off` is 0 | **done**: optional record kind 8 (counts per value) for dictionary columns, and kind 11 (64 equi-width buckets) for the other numeric columns, datetimes and decimals of 1024 rows and more; `hist_off` stays 0 (the records are in the extension section) |
| Range predicates | | **done** in the readers and engine (section 8), not a format feature |
| Clustering key | | **done**: optional record kind 9; append and compact keep the clustering |
| Transform table and virtual columns | header transform table size `xsz` | **done** (section 14): eight transforms (year, month, day, hour, weekday of a datetime column; bucket of an integer column; length and UTF-8 byte count of a text column) computed at read time; the writer takes the definitions from the caller. Transforms that return text (case folding, prefix) and hidden sub-columns are not defined |
| Multi-level chunking (upper levels) | partition `levels` must be 1 | **done as an optional record** (kind 10, section 6): zone maps of groups of 64 blocks. The partition table's `levels` field stays 1: no new block level is stored, only a second level of bounds over the existing blocks |
| Merged multi-column partitions (tuple dictionaries) | partition `n_cols` must be 1 | **done as hidden key columns** (section 17), chosen by the caller (`merge=`); `n_cols` stays 1. The engine rewrites `where` per segment (end of section 17), streaming writes build the keys. Nullable, datetime, decimal and exact-decimal float components are included (the engine rewrites all but float groups) |
| Decimal dtype, 16-bit floats | dtype codes stop at f8 (10) | **done** in revision 2 (section 14): dtype 11 f2, dtype 12 decimal64. 2-byte dtype codes are not needed (12 types) |
| Implicit column and partition indexes | indexes are always written | rejected: it would save about 8 bytes per column and make the tables harder to validate |
| In-place append, row-group container | append is a rewrite (section 12) | **done** as the container of section 15 (footer-less trailer chain, revision 3): segments appended after the last byte, column groups for new columns, `repair`. The engine lists a container's segments as dataset segments (section 12, `Dataset.append_container`). Not built: one global dictionary over chunks (benchmarked: string lookup is at most 7.5% of a lookup at 256 chunks, compaction fixes the rest) |
| Row clustering of streamed data | clustering needs a global sort | **done**: `write_stream(cluster_by=)`, `vcol convert --cluster-by`, and appending to or compacting a clustered file stream through the C writer (spilled to disk); the sort holds about 27 bytes per row in memory, so memory is bounded by the row count, not by the table's width. A clustered file at most 256 MB wide is still rewritten in memory (faster there) |

Optional records (section 6) need no new version: a reader that does not know a kind skips it, and ignoring one never changes an answer.

## 14. Format revision 2

A file whose footer version is 2 may use the features below; a footer version 1 file may not (a reader rejects it). The writer stamps version 2 only when a column needs it, so a file without these features is byte for byte what version 1 produces and stays readable by version 1 readers. A version 1 reader rejects a version 2 file at the footer ("unsupported footer version"); it never misreads one.

- **Header flags** are `00 20 00 00` instead of `00 10 00 00` for footer version 2.
- **dtype 11, f2**: IEEE 754 binary16, two bytes, little endian. It is a float type like f4 and f8: zone maps hold doubles, `-0.0` and NaN keep a column out of a dictionary, a dictionary of f2 holds neither NaN nor `-0.0`, equality compares values (`+0` equals `-0`; NaN equals nothing), and a query value that is not exactly a binary16 number (0.1) matches nothing. The master table and partition table record f2 as dtype 11 with item width 2.
- **dtype 12, decimal64**: a signed 64-bit integer holding value times 10^scale, with the scale (0 to 18) in the **flags byte of the column entry**. The master and partition tables record the column as dtype 4 (i8) with item width 8, so every encoding, zone map, dictionary and block filter works as for i8 and orders values the way the decimals compare. Validity (nulls) works as for any column, through the plain extension record that names the validity column; a decimal column has no other kind of extension record (a reader rejects one). A reader returns exact decimals (`decimal.Decimal` in Python, `decimal128(38, scale)` in Arrow); a predicate value with more decimal places than the column has matches nothing, and a range bound rounds inward. The writer picks the largest number of places any value needs and refuses a value that does not fit eight bytes or needs more than 18 places. Datasets (section 12) hold decimal columns: every segment of a dataset uses the same number of places (the writer takes it from the first segment), the engine parses a condition value exactly (the text of a `decimal.Decimal`, an integer, or a float's shortest text), and returns `decimal.Decimal` values. A table written in several chunks (a stream) needs one number of places for the whole column, so the writer makes one pass over the source to find the largest before the first chunk is written.

- **Transform table: virtual columns.** A virtual column has a name, is not stored and is computed when read from one stored column. `xsz` (header offset 83) is the size of the table; it must be 0 in a footer version 1 file. When `xsz` > 0 the header holds `XTAB`, the entries, `xtab` between the partition table and the master SHA-256. Each entry is: name length (`nlw` bytes, the width the column table uses), op (1 byte), source name length (`nlw` bytes), step (int64), name, source name (UTF-8, no NUL byte, no terminator). Entries follow each other and fill the table exactly. The name must not equal a stored column's name or an earlier entry's, and the source must be a stored column: a datetime column for ops 1 to 5, a plain integer column (any integer type except u8) for op 6, a text column for ops 7 and 8. The step is 0 for every op but 6, where it is at least 1. A reader that finds anything else rejects the file.

  | op | name | value (of a datetime column in unit U, or an integer) | type |
  |---|---|---|---|
  | 1 | year | calendar year in the proleptic Gregorian calendar (unit Y: 1970 + tick) | int32 |
  | 2 | month | 1 to 12 | int8 |
  | 3 | day | day of the month, 1 to 31 | int8 |
  | 4 | hour | 0 to 23 (0 for units coarser than hours) | int8 |
  | 5 | weekday | Monday = 0 to Sunday = 6 (1970-01-01 is a Thursday) | int8 |
  | 6 | bucket | floor(value / step), rounding towards negative infinity | int64 |
  | 7 | length | number of Unicode code points of a text column's string (the empty string is 0) | int32 |
  | 8 | bytes | number of bytes of its UTF-8 encoding | int32 |

  A null source gives a null for ops 7 and 8. A datetime value gives a null for ops 1 to 5 when it is NaT (the smallest int64), or when it is more than 2^31 years, 2^35 months, 2^37 weeks, 2^40 days, 2^40 x 24 hours, 2^40 x 1440 minutes or 2^40 x 86400 seconds from the epoch, or (op 1) when its year does not fit int32; so does a null source. A bucket has no nulls of its own. A condition on a length or a byte count is checked on the computed values (no zone map or filter prunes it). Ops 7 and 8 are not known to readers of the first revision 2 files: they reject a table that has them ("bad virtual column entry"). Weeks (unit W) start at the epoch, so a tick of W is 7 days. A reader exposes virtual columns next to the stored ones; they cannot be written to, and a rewrite (append, compact) keeps the table. A condition on a year or a bucket is a condition on its source column (year 2023 is the range from 2023-01-01 up to but excluding 2024-01-01 in the unit of the column; bucket b is the range b x step up to but excluding (b + 1) x step), so zone maps and block filters prune it; a condition on another transform is checked on the computed values of the rows the other conditions leave.

Conformance vectors: `conformance/revision2.vcol`, `conformance/virtual.vcol`, `conformance/virtual_text.vcol` (the expected virtual values are in the `.json` under `$virtual`).

## 15. Container files (format revision 3)

A container is a file that holds a sequence of complete VCL9 images, **segments**, followed by a list of them and a trailer. Appending rows or adding columns writes new segments, a new list and a new trailer after the last byte of the file; no byte that is already there is changed, moved or reinterpreted. A segment is an ordinary VCL9 file of this specification (header, data, master, footer; footer version 1, 2 or 3) that happens to lie inside a larger file, so it carries its own dictionaries, zone maps, filters, counts and checksums: a chunk of appended rows is self-contained, and everything in sections 1 to 14 applies to it unchanged. A reader opens a segment as the byte range `[off, off + len)` of the file (`off` a multiple of 8).

```
[ segment 0 | (pad) segment 1 | ... | list | trailer(72) | (pad) segment k | ... | list | trailer(72) ]
  VCL9 image                                 generation 1                         generation g (the last)
```

A file that was written as a plain VCL9 file becomes a container by its first append: segment 0 is the original file, byte for byte, and the first trailer follows the new segments. A container starts with `VCL9` like any VCL9 file but ends with `TRLCVCLV` instead of `FLCVFCLV`, so a reader of footer versions 1 and 2 rejects it at the footer and never misreads it.

**Trailer (72 bytes, at the end of the file).**

| Off | Size | Field |
|---|---|---|
| 0 | 4 | `VCLT` |
| 4 | 2 | version (3) |
| 6 | 2 | reserved (0) |
| 8 | 8 | file size (the end of this trailer) |
| 16 | 8 | generation number (1 for the first trailer, then one more each) |
| 24 | 8 | end of the previous generation: the size of the file before this append (for generation 1 the size of the original plain file, which is segment 0) |
| 32 | 8 | offset of the segment list (multiple of 8) |
| 40 | 4 | number of segments `n` |
| 44 | 4 | number of column groups |
| 48 | 8 | total rows |
| 56 | 4 | CRC-32 of the segment list |
| 60 | 4 | CRC-32 of trailer bytes 0..60 |
| 64 | 8 | `TRLCVCLV` |

**Segment list** (`n` entries of 48 bytes, ending exactly where the trailer starts): `off`, `len`, `row_start`, `nrows` (u64 each), `group` (u32), `flags` (u32, 0), `footer_crc` (u32: CRC-32 of the segment's last 72 bytes, which binds the list to the segment's master checksum), reserved (u32, 0). The list holds every segment of the file, the older ones first, unchanged.

**Column groups.** The segments of one group hold the same columns, in the same order and with the same decoded types, and tile the rows `0..total` in order (the first starts at row 0, each next starts where the previous ended). Several groups hold different columns of the same rows: adding columns appends one segment holding only the new columns for all existing rows, as a new group; appending rows afterwards writes one segment per group. A column name is in exactly one group (virtual columns of section 14 belong to the group of their source column). A segment never refers to another segment: a virtual column reads a column of its own segment.

**Reader checks** (a failed check rejects the file): the trailer fields and both CRCs; the list ends where the trailer starts; every entry lies inside `[0, list offset)`, the entries do not overlap, `row_start + nrows` is within the total, the group number is below the group count, `flags` and the reserved field are 0, and `footer_crc` matches the segment's footer; every group tiles the rows; each segment opens as a VCL9 image with `nrows` rows; the segments of a group agree on column names, order and decoded types (a column may be stored scaled in one segment and plain in another when both decode to the same type). A reader never repairs a file: one that does not end in a trailer or a footer is refused.

**Full check (`verify`).** Walks the chain: the previous end of each generation is the end of an earlier valid trailer, or (for generation 1) of segment 0; each older list is a prefix of the next; every byte of the file is a segment, a list or trailer of some generation, or zero padding; every segment verifies as in section 7.

**Appending.** The writer takes the writers' lock (`<file>.lock`, one appender at a time; a second one is refused) and then an exclusive advisory lock on the file itself, which readers hold shared only while they open it, so that nobody opens a half-written append; it checks that the file still ends where it started, then writes, in this order: the new segments, the new list, then (after the data is on disk) the trailer. A crash before the trailer is complete leaves a file that does not end in a valid trailer; readers refuse it and `repair` fixes it. Rows are appended in the types of the existing columns (a type change is refused before anything is written); a text column in a chunk without any value is written as a text column. Compaction rewrites a container as one plain VCL9 file.

**Repair** is a separate function (`vcol.repair(path, fix=False, backup=None)`); readers and writers never call it. It finds the newest end of the file at which a trailer (or the original file's footer) is valid and every segment verifies, and reports the bytes after it as an incomplete append; with `fix=True` it cuts the file back there (after copying it to `backup` when given). When the only fault is a stale trailer checksum (the fields are sane and the list parses with the checksums recomputed), and every segment verifies, it recomputes the two trailer CRCs. A checksum is never recomputed over data that fails its own checks: repair falls back to an earlier generation, or reports that none verifies and changes nothing.

**Not in this revision.** One global dictionary over all chunks (each chunk has its own; a lookup checks every chunk of the group), the special-values table and sparse columns, and the engine and datasets (section 12) reading containers: the engine opens plain files only.

Conformance vector: `conformance/container.vcol`.

## 16. Special values and sparse columns (format revision 4, footer version 3)

Every file the current writer produces has footer version 3 and header flags `00 30 00 00`. Versions 1 and 2 stay valid for readers of this revision; a reader of an older revision rejects a version 3 file at the footer ("unsupported footer version") and never misreads it. Version 3 includes everything of revision 2.

**Special-values table** (36 bytes at header offset 87, before `CTAB`, so a version 3 header's column table starts at offset 123). Bytes 0 and 1 are the magic flag: byte 0 is the number of rows beyond the first 16 that the writer defines (0 to 255, so the table has 16 to 271 rows), byte 1 is `0x5C`. Bytes 2 to 35 are a bitmap of 272 bits: bit *n* (byte `2 + n/8`, bit `n % 8`) is 1 (active) when row *n* is in use in this file and 0 (passive) when it is not. A reader rejects a file in which a bit at or beyond the defined row count is 1, or in which an active bit names a row this revision does not define (only rows 0 to 4 and 9 to 11 can be active). Rows:

| Row | Name | Stored as |
|---|---|---|
| 0 | NULL | a validity column (section 6) exists; no stored value |
| 1 | NaN | quiet NaN of the column's float type (f2 `7E00`, f4 `7FC00000`, f8 `7FF8000000000000`) |
| 2, 3 | +Inf, -Inf | infinities of a float column |
| 4 | Zero | all bytes 0, any column |
| 5 to 8 | None, NIL, Undefined, NA | defined, never active: a null is stored as row 0 and a reader rejects a file that sets these bits. Decided to keep them so (measured on 5 million rows): a column that is 99% null already costs 0.84 MB with its validity column stored sparse (0.06 MB) and a null count of about 1 ms, so a null-default sparse column would save at most about 8% (only above 95% nulls), and null flavours need a caller API and an output in every reader that no reader uses. Reopen with a consumer that needs them |
| 9 | NaT | the i64 minimum, in an i8 column that is not decimal |
| 10, 11 | One, -One | 1 and -1 in an integer or float column (-1 not in an unsigned column; neither in a decimal column) |
| 12 to 15 | reserved | never active |

The bitmap is exact: bit 0 is 1 if and only if a column named `\0valid:...` exists, and bit *n* (1 to 11) is 1 if and only if some column is sparse with default row *n*. A reader computes this from the column and partition tables and rejects the file when the bitmap differs, so a forged file cannot use a row that its table does not declare, and a reader can skip every check for a passive row.

**Sparse column** (packing 7, no dictionary, no byte-split). The partition entry's `level_width` byte, which is 0 for every other packing, holds the column's default row (1 to 11, with a value for the column's dtype by the table above); `item_width` is the value size. The writer uses it when at least 95% of a sample equals the default and the sampled stored size is smaller than the best other encoding. A block holds `65536 / itemsize` values as usual. Its stored bytes are a u32 payload length, then the payload, stored raw when it is that long, else as one zstd frame. The payload is either a u32 `w` = `k | (split << 30)` (`k` at most the block's value count; `split` 0 or 1, and 0 when the item size is 1), then the `k` low bytes of the gaps, then the `k` high bytes, then the `k` exception values, in order (`split` 0) or as byte planes, all first bytes, then all second bytes, and so on (`split` 1): position of exception *i* = position of exception *i-1* + 1 + gap, the first previous position being -1; a position must be below the block's value count, and an exception never equals the default bit for bit; the length is `4 + k * (2 + itemsize)`; or `w = 0xFFFFFFFF` followed by every value, when that is not larger than the first form. The writer tries plain and byte-split values on its sample and uses the smaller for the whole column (a reader accepts either in every block). Against the first version of this layout (16-bit gaps, plain values) the gap planes and byte-split values save 9% (normal floats) to 17% (small integers). Zone maps, filters, counts and checksums are those of the decoded values; the block CRC covers the stored bytes including the length.

## 17. Merged-key columns (multi-column partitions)

A **merged-key column** lets a condition on several columns be one equality on one column. It is an ordinary hidden column: dtype u8 (8), no extension record, no validity column, named `\0merge:` followed by a JSON array `[[column, kind, minimum, radix(, nullable(, places))], ...]` with at least two entries (UTF-8, no spaces). `column` names a stored column (not hidden, not twice in the array). `kind` says how the column's values become **codes**:

| kind | column | code of a value |
|---|---|---|
| `"t"` | text | the string's index in the column's sorted string table (section 6); `minimum` is 0 |
| `"b"` | bool | the value; `minimum` 0, radix 2 (3 when nullable) |
| `"i"` | integer of any type except u8 | the value minus `minimum` |
| `"d"` | datetime | the tick (in the column's unit) minus `minimum`; NaT is the null |
| `"m"` | decimal64 | the unscaled integer minus `minimum`; `places` equals the column's number of decimal places |
| `"f"` | float64 (plain or scaled) | `round(value * 10^places)` minus `minimum`, where every value of the column is the nearest double to `n / 10^places` (`places` 0 to 9; no NaN, no infinity, so a float column of arbitrary doubles cannot be merged) |

`nullable` (the fifth element, 0 or 1; absent means 0) says the component has nulls: its code 0 is the null and every other code is one higher, so `radix` counts the null code. A column that has a validity column must be flagged nullable, and one that has none must not be; a datetime column has no validity column (NaT is its null) and may be flagged or not. A text column with nulls has the empty string in its string table (the writer adds it when there are nulls), so its codes are the table index plus one, whether or not the empty string is also a real value. `places` (the sixth element) is present for kinds `"m"` and `"f"`, whose entries always have six elements; entries of the other kinds have four, or five when nullable. A merged key that uses only text, bool and integer components without nulls is written as in the first revision of this section (four elements per entry), byte for byte.

`radix` is at least 1 and the product of the radixes is below 2^63. The key of a row is the mixed-radix number of its component codes, the first component the most significant: `key = ((c1 * r2 + c2) * r3 + c3) ...`. Every key lies in `[0, product)`, and two rows have the same key if and only if they hold the same value in every component (a null equals a null).

Files may hold any number of merged-key columns; the names are reserved (the reader's rule in section 5 that a hidden column is the permutation or a validity column gets this third case). A reader checks the name, the component kinds and the radix product when it opens the file, and rejects the file when they are wrong; `verify` additionally recomputes the key of every row from the component columns and rejects the file when one differs, so a forged key column cannot make a condition miss rows without being found. A file whose merged-key column uses a feature of this section that a reader does not know (a kind other than `t`, `b`, `i`, a fifth element) is rejected by that reader as a bad merged-key column. A reader that does not use the column ignores it; it changes no value of any other column.

A condition `c1 = x1 and c2 = x2 ...` on every component of a merged-key column is answered as one equality on the key (the values are translated to codes; a value that is not in the string table, or outside the range of the codes, or a float that is not an exact decimal at `places`, matches nothing; `None` is the null code of a nullable component, and a null condition on any other component leaves the group alone). The key column is dictionary-coded by the usual rules, so its zone maps, block filters and value counts apply: a count of one combination is read from the value counts without a block (`count` on 10 million rows with 300 x 300 text values: 30.6 ms to 0.2 ms; `fetch` of 129 rows: 30.5 to 8.1 ms; the file grows 23% and the write takes 8.6 s instead of 3.7 s). Appended chunks and column groups (section 15) carry their own merged-key columns, computed from the chunk's own string tables; a condition is rewritten inside a segment, so it needs all its columns in one column group.

**Streaming writes.** `write_stream(source, path, merge=[[...], ...])` and the appends and `compact` of a file that has merged keys (they rewrite the file by streaming) build the keys without holding the table: one extra pass over the source collects each component's distinct strings (text), or its smallest and largest value (integer), the keys are computed chunk by chunk from those ranks, and the source must return the same data in every pass (a value the first pass did not see is an error). A text id is the rank of the string among the distinct strings in bytewise order, as the writer assigns it.

**Datasets.** The engine rewrites conditions on groups of kinds `t`, `b`, `i`, `d` and `m`; a group with a float component is answered by the Python layer of a single file or container only (the engine treats its conditions as plain ones, which is always correct). The segments of a dataset (section 12) may carry merged-key columns whose radices and minimums differ from segment to segment (each comes from the segment's own dictionaries), so their names differ too. A segment is accepted when its merged-key columns name the same component columns and kinds in the same places as the dataset's (the radix and the minimum are left out of the comparison). The engine reads each segment's own key columns when it opens the dataset and, for each segment, replaces equality conditions on all the components of a group by one equality on that segment's key (the codes are the segment's own ids). A group with only some of its columns in the conditions, a range, or a null test is left as it is. A container added to a dataset is copied and its segments are listed as byte ranges when it has one column group (every segment holds every column); a container with several column groups (columns added later) is rewritten, streaming, as one plain segment, because a dataset segment is one file with every column.


## 18. Compound layout (footer version 4)

A version 4 file keeps the column streams, master records and footer of version 3 and adds a typed column table, a metadata section, array columns, file and document values, codec columns and blob columns. Writer and reader: `native/vcol9v4.c` (Python `vcol/v4.py`). Second reader, pure Python, profiles 0 and 1: `vcol/v4py.py`. Sections 1-9 apply where this section does not say otherwise.

### 18.1 File order

```
[ header | metadata section | data region | master table | footer(72) ]
  0        hdr_len            data_start    data_end
```

The footer is that of section 2 with version 4 and a non-zero `data_start` = `hdr_len` + metadata length (`data_start` is a multiple of 64). Offsets in extension records, stream records and recipes are relative to `data_start`; chunk directory entries hold absolute offsets.

### 18.2 Header

| offset | size | field |
|---|---|---|
| 0 | 4 | `VCL9` |
| 4 | 4 | flags, the bytes `00 40 00 00` |
| 8 | 8 | file length |
| 16 | 8 | `hdr_len` (multiple of 8) |
| 24 | 32 | SHA-256 of bytes 56 .. `hdr_len` |
| 56 | 8 | number of columns |
| 64 | 8 | number of rows (1 .. 2^32-1) |
| 72 | 1 | column magic: `(dw << 6) \| (nlw << 4) \| (iw << 2) \| 2`; the widths are `1 << w` bytes for column id, name length and dtype |
| 73 | 1 | `cw`: partition table counts are `1 << cw` bytes |
| 74 | 1 | content: 0 columns only, 1 with a `json` or `yaml` column, 2 collection (the columns `_id` and `doc` only), 3 collection with more (nested tables, more columns) |
| 75 | 4 | column table length |
| 79 | 4 | partition table length |
| 83 | 4 | 0 (transform tables) |
| 87 | 36 | special-values table (section 16); rows 5-8 are reserved and inactive; bit 0 of its third byte says validity columns exist |
| 123 | 40 | coded region: offset u64, length u64, codebook directory offset u64 (= offset), codebooks u32 = 0, their CRC u32 = 0, number of columns with a dtype `0xE?` u32, flags u32 = 0 |
| 163 | 8+8+32 | metadata offset (= `hdr_len`), length, SHA-256 |
| 211 | | `CTB4`, one entry (id, name length, dtype) per column, `ctb4`; `PTAB`, one entry per column, `ptab`; SHA-256 of the master table; zero padding |

A partition entry is: entry count (1), column id (`cw` bytes each), kind u8 (0 stream, 1 chunks), encoding u8, codec u8 (255 none; for chunks 0 files, 1 image codec, 2 tensor codec), block flag u8, item width u8, levels u8, label width u8, values per block u32.

**Dtype codes.** `0x30` bool; `0x40`-`0x43` i1 i2 i4 i8; `0x50`-`0x53` u1 u2 u4 u8; `0x61`-`0x63` f2 f4 f8; `0x70`-`0x72` char of 1, 2, 4 bytes; `0x90` text; `0xC0004000 + p` decimal with `p` places (0..18); `0xE1` image, `0xE2` video, `0xE3` audio, `0xE4` vector, `0xE5` matrix, `0xE6` tensor, `0xE7` video with audio, `0xE8` nominal, `0xE9` ordinal, `0xEA` json, `0xEB` yaml, `0xEC` table. A code stored in 2 or 4 bytes is widened: `0xTV` becomes `0xT00V` or `0xT000000V`.

### 18.3 Metadata section

`META`, version u16 = 1, parts u16 = 5, CRC-32 of the whole section with this field as zero, u32 = 0; five directory entries of 32 bytes (kind u32 = 1..5, u32 = 0, offset from the section start u64, length u64, u64 = 0); the parts, each padded with zeros to 8.

1. **Names:** `CNM4`, per column (id, name bytes), `cnm4`. Names are unique UTF-8 of 1..65535 bytes. A name that starts with a zero byte is hidden: `\0valid:<column>` (u1, 1 = present) and `\0perm` (u4).
2. **Column metadata,** 64 bytes per column: id u32; flags u32 (1 has a validity column, 8 dtype `0xE?`, 16 stored as chunks); rows u64; nulls u64; blocks u64; raw bytes u64 (arrays and chunk columns, else 0); first extension record u32; number of records u32; validity column u32 (`0xFFFFFFFF` none); u32 = `0xFFFFFFFF`; **stored type** u64.
   *Stored type:* for a column whose values are a version 3 stream (scalar, text and label columns) the low byte is the version 3 dtype code of that stream (section 3; 12 = decimal64), the next byte is the version 3 column flags byte (the decimal places), and the other bytes are 0. For every other column it is 0. A reader MUST check that the stored type and the column kind are allowed for the column's dtype.
3. **Row metadata:** rows u64, rows per group u32 = 65536, groups u32, permutation column u32 (`0xFFFFFFFF` none), number of clustering columns u32 (0 or 1); if 1: the column the rows are sorted by u32, u32 = 0; per group: first row u64, rows u32, u32 = 0. With clustering, column `\0perm` holds at row `i` the number that row had before sorting; a reader returns rows in stored (sorted) order.
4. **Extension records:** `XTBL`, count u32, the records of section 6 (48 bytes), ordered by column. Kind 12 (recipe) and kind 19 (label table) belong to this section; other kinds belong to the version 3 streams.
5. **Digests,** 48 bytes per data region: offset u64 (absolute), length u64, SHA-256. Regions are ordered, do not overlap and lie in the data region. Every stream, blob, directory, chunk, recipe and payload is one region; all other bytes of the data region are zero.

### 18.4 Column kinds

A column is one of the following. Every column that is not a stream of version 3 has a validity column when, and only when, some row is null.

**Scalar, text, label.** The streams and master records of version 3. A reader may rebuild a version 3 image from them (header with `CTAB`/`PTAB`, the regions at the same relative offsets, the records). A nominal or ordinal column stores labels (u1 or u2) and has a kind 19 record: `CLB4`, label width u8 (1, 2), name length width u8 (1, 2, 4), u16 = 0, per label (label, name length, name) with strictly increasing labels and unique names, `clb4`.

**Array** (vector, matrix, tensor, image, video, audio). A kind 12 record points to a recipe of 144 bytes: version u16 = 1, dtype low nibble u8, rank u8, fixed shape u8 (0, 1), 3 zero bytes, element dtype u64, shape 8 x u64 (row shape; all zero when not fixed), tile 32 bytes = 0, u32 = 0, chunk bytes u32, chunk rows u32, quality kind u8 (0 lossless, 2 RMSE limit), zstd level u8, 3 zero bytes, **mode** u8 at offset 129, 2 zero bytes, error limit f32, 8 zero bytes. Ranks: vector 1, matrix 2, tensor 1..8, image 2 or 3 (h, w, c), video 4, audio 1 or 2. When the shape is not fixed, `rank x rows` u32 dimensions follow the 144 bytes (zeros for a null row).

* Mode 4, *element stream:* one plain stream (section 3) of blocks of `max(1, 65536 / row bytes)` whole rows, each stored raw or as one zstd frame (byte-split when encoding bit `0x10` is set), a CRC-32 per block. With varying shapes the stream rows are single elements.
* Mode 0, *codec chunks:* a chunk directory; each chunk holds one archive of the image codec (the present rows of the chunk) or the tensor codec (all rows of the chunk, nulls as zeros). A lossy chunk is kept only when its measured RMSE is within the limit, otherwise the chunk is stored lossless.

**Files** (image, video, audio as encoded files; json, yaml as text). Recipe mode 5 (144 bytes), or for documents a 32-byte record: mode u8 = 0, yaml u8, 6 zero bytes, 24 zero bytes. Values are in chunks; an item is at most 1 GiB; its format id is that of `vcol.media` (json 48, yaml 49).

**Blob.** A 32-byte record: mode u8 (1, or 2 for hashed documents), yaml u8, 6 zero bytes, payload offset u64 (relative), payload length u64, u64 = 0. The payload is one region. Its master record is 40 bytes: flags 0, the dtype byte, zeros. A payload is `magic | u32 length | JSON | pad to 8 | (u64 length | bytes | pad to 8)*`:

* `VTB1` (table): JSON `{"columns": {name: type}}`; part 1: `rows + 1` u64 offsets; part 2: a version 4 image of all child rows (empty when there are none). Row `r` is child rows `offset[r] .. offset[r+1]`.
* `VAV1` (video with audio): JSON `{"fps", "sample_rate"}`; part 1: a version 4 image with the columns `video` and `audio`.
* `VDX1` (documents by field): JSON `{"key", "types": {path: type}, "missing": {path: rows}}`; part 1: a version 4 image with one column per typed path (empty when none); part 2: a document store (`vcol.docs`), in input order, or hashed by the key column's value. A document that has typed paths or a key is stored as an object with the extra members `\x01r` (row) and `\x01k` (key).

### 18.5 Chunks

A chunk directory is one region of 80-byte entries: first row u64, rows u32, u32 = 0, absolute offset u64, length u64, raw bytes u64, CRC-32 of the chunk u32, units u32 (files: rows; codec: 1), codec u8 (5 files, 1 image, 2 tensor), quality kind u8 (0, 2), flags u16 (bit 0 lossless, bit 2 all null), error limit, MSE, largest error (f32 each), 16 zero bytes. Entries cover all rows in order. The master record is 40 bytes: flags 18, dtype, item width, 2, directory offset / 8 u32, directory length u32, 12 zero bytes, CRC-32 of the directory u32, 12 zero bytes.

A chunk starts at a multiple of 64: `VCCK`, version u16 = 1, codec u8, flags u8 (1 for files), archive length u64, offset of the CRC array u32 (= `32 + archive length` rounded up to 8), units u32, u32 = 0, CRC-32 of the first 28 bytes; the archive; zero padding; one CRC-32 per unit.

A files archive is one 24-byte item per row (offset u64 in the payload, stored length u32, format u16, compressed u8, duplicate u8, XXH64 of the value u64), then, if any item is compressed, one raw length u32 per row, then the payload. Identical values of a chunk are stored once.

### 18.6 Reader obligations and profiles

A reader reads the header, metadata and master table when it opens a file, checks them, and checks every data region against its digest when it first reads it, on the same bytes it then decodes. `verify` reads every region, decodes every value and checks that all other bytes are zero.

Profile 0 runs no decoder: every stream and text table is stored uncompressed, and there is no file, document, blob or codec column. Profile 1 adds zstd and still refuses those columns. Profile 2 reads everything. A reader refuses a file above its profile when it opens it.

### 18.7 Appending

`append` adds a complete version 4 image as a new segment of a container (section 15), with the same column names and dtypes and one column group; nothing already written is changed. `compact` rewrites the segments as one file and replaces the old one atomically; lossy codec values are stored lossless then, so they do not degrade twice. A lookup by key returns the newest segment that has the key.
