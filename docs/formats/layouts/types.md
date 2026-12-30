# Types

How the values of each type are split into stored columns.

> **Status:** draft. The rules are those of the format specification. They have not been compared line by line with the code of a release.

Numbers are little-endian. "Refused" means that a reader does not use the file. MUST, MUST NOT and MAY are used as in RFC 2119.

Every stored column is a list of rows of one width. A type that does not fit is split into several such columns, each with a *role* that says what it is for its parent. The roles are listed under [Metadata](metadata.md), the codes under [Type codes](metadata.md#type-codes).

## Diagram

```text
text column "city"                 stored columns
Oslo                               ends    4  8  8 12      one per row
Rome                      ->       units   OsloRomeLima    one per byte
(null)                             valid   1  1  0  1      one per row
Lima
```

## Types

| type | columns |
|---|---|
| numbers, bool, char, decimal, nominal, ordinal | the column itself; a datetime is `0x43` with `{"datetime": unit, "timetree": 1}` stored as *index* (role 4, `u1`/`u2`/`u4` per row; `U` denotes `NaT`) + *unique* (role 5, `u1` bytes of the `DTR5` dynamic time-tree). Legacy flat `i64` datetime columns remain readable. |

*Dynamic time-tree (`DTR5`).* Header (16 bytes LE): `DTR5`, version u8 = 1, unit u8 (0..12 = Y, M, W, D, h, m, s, ms, us, ns, ps, fs, as), `level_mask` u16, `n_unique` u32 (`U`), flags u32 (bit 0 = `has_nat`). Levels: 0 year (16 bits: bit 15 = leap year, bit 14 = BCE, bits 13..10 = millennium 0..15, bits 9..8 = 256-year timeframe 0..3, bits 7..0 = offset 0..255), 1 month (4b), 2 day (5b), 3 hour (5b), 4 minute (6b), 5 second (6b), 6 ms (10b), 7 us (10b), 8 ns (10b), 9 ps (10b), 10 fs (10b), 11 as (10b). Only levels present/non-zero in the data have their bit set in `level_mask` (year always set). After the header come `D = popcount(level_mask)` node counts (`u32` LE each, last = `U`), then for each active level: `ceil(count * bits / 8)` bytes of LSB-first bit-packed sorted node values, followed (for non-leaf levels) by `count` ULEB128 child counts (`>= 1`, summing to the next level's count). Enables O(depth · log fanout) forward lookups/ranges and O(depth) reverse lookups via parent pointers.
| text, files | *ends* (role 2, u64, rising, last = rows of the child space) + *units* (role 3, u1); or *index* (role 4) + *unique* (role 5), which is a text column in its own space |
| vector, matrix, tensor, image, video, audio of one shape | one row per value; large ones *ends* + *units*, a tile or segment per row; tiles at the edges are filled with the last line; equal rows or tiles once, through index + unique. An index of `unique rows + k` is patch `k`: unique[base] + step x unique[difference] modulo 2^bits, from the columns of roles 11 (u32), 12 (u32) and 13 (i8), which share one row space |
| video | a unit is up to 32 whole frames (at most 1 MiB), or 8 x 64 x 64 tiles when two frames are larger |
| image, video, audio files | as files, also a *format* column (role 14, u1, one per row): 0 no file, else the number of the format (png 1, jpeg 2, .., raw 255), found from the first bytes. |
| the same with several shapes | also a *shape* column (role 8) |
| video with audio | two hidden columns, video and audio, each with a shape column. If the *ends* column belongs to the clip itself, unit `k` of both belongs to the same moment, and both lie in one partition with one stream group each; the shorter one is filled up and its shape says where it stops. Otherwise they are independent columns |
| table | *ends* + one column per field in the child space |
| struct `0xF1`, complex `0xA1`-`0xAF`, fraction `0xB0`-`0xB3` | one column per part in the same row space: [Struct, complex, fraction, bytes, enum](#struct-complex-fraction-bytes-enum) |
| byte `0x80`, bytes `0x99` | as `u1`, or `u1` with one shape; as text: [Struct, complex, fraction, bytes, enum](#struct-complex-fraction-bytes-enum) |
| enum `0xF2` | numbers of names, which stand in the tail: [Struct, complex, fraction, bytes, enum](#struct-complex-fraction-bytes-enum) |
| a Vcol file `0xF3` | as files, and a *use* column (role 14, u1, one per row): [Types](types.md#bytes-of-the-type-vcol) |
| tree | *ends* + link or depth, and one column per field in the child space: [Trees](trees-and-graphs.md#trees) |
| graph | *nodes* + *edges*, two tables: [Graphs](trees-and-graphs.md#graphs) |
| state machine | *states* + *transitions* and up to three more tables: [State machines](trees-and-graphs.md#state-machines) |
| code | *methods*, *words*, *catches*, *names*, *constants*, five tables: [Code](code.md#code) |
| json, yaml | text; or a *skeleton* (the JSON text with holes) + one column per path and type (role 6); hashed: also a *key index* |

Nulls: a validity column (role 1, bool) for any type; a null has value 0 or no children.

*Skeleton holes:* `\x01 n ;` the next value of path column `n`; `\x02 n , m ;` a list, its length from path column `n`, its values from `m`. Path columns are numbered in column order. A path joins names with dots; a name with `.`, `"` or `[`, and the empty name, is written as a JSON string.

*Key index* (role 10, tail: 16 byte seed, bits u8): the hash is BLAKE2b-64 keyed by the seed over `s` + UTF-8 or `i` + i128; its top bits are the bucket; *ends* per bucket, then (lowest byte of the hash u8, row u32). The real key is compared at the end.

## Struct, complex, fraction, bytes, enum

`P` is the row space of the column; row `r` of every part belongs to row `r` of the column.

| dtype | type |
|---|---|
| `0x80` | bytes, as many in every row |
| `0x99` | bytes of any length |
| `0xA1` `0xA2` `0xA3` | complex, two `f2`, `f4`, `f8` |
| `0xA8` .. `0xAB`; `0xAC` .. `0xAF` | complex, two `i1` .. `i8`; two `u1` .. `u8` |
| `0xB0` .. `0xB3` | fraction, of two `u1` .. `u8` |
| `0xF1` | struct |
| `0xF2` | enum |

**Struct.** Element 0, rank 0, no rows of its own. Children: *valid* (role 1) when a struct is null; one column with role 0 in `P` for each field, of any type, 1 to 65,535 of them, at most 64 structs inside each other. Tail exactly `{"struct": 1}` or `{"struct": 1, "name": "Point"}`. Names of fields as in tables (`00 struct 00 field`), different, not empty. In place of the fields: *index* (role 4) and *unique* (role 5), a struct without *valid* in a space of its own; a null has index 0.

*Nulls.* Where the struct is null every part has value 0 or no children, and *valid* of a field, if there is one, says 0. A field has *valid* only when it is null in a row whose struct is not. A date in a null struct has value 0.

**Complex.** Element 0, rank 0, no tail. Children with role 0: `re` and `im`, of the number type that the dtype says, or both a vector, matrix or tensor (`0xE4` .. `0xE6`) of it with equal shapes in every row. They have no *valid* of their own; the column may. Every bit of a float is kept.

**Fraction.** Element 0, rank 0, no tail. Children with role 0: `neg` (bool), `num`, `den`. Reduced: the greatest common divisor of `num` and `den` is 1; zero is 0, 0, 1; a null is 0, 0, 0 with *valid* 0. The order `a/b < c/d` is that of `a d < c b` in 128 bits.

**Bytes.** `0x80`: element `u1`, rank 0, or rank 1 with shape `n`; also *index* + *unique*. `0x99`: as text (*ends* + *units*, or *index* + *unique*), without a check for UTF-8. Order: byte by byte, unsigned, then by length.

**Enum.** Element `u1`, `u2` or `u4`, rank 0: the place of the name in the list; a null has 0. Tail:

| size | field |
|---|---|
| 4 | `ENM5` |
| 1+1+2 | flags (1: names have numbers of their own); bytes `w` of a name length, 1 or 2; 0 |
| 4 | number of names `n`, at least 1 |
| | per name: state u8 (0 in use, 1 withdrawn), its number i64 (only with flag 1), length (`w`), name |
| 4 | `enm5` |

Names are UTF-8, not empty, different; so are the numbers. Segments of one table may have lists of different length: each MUST be a beginning of the longest one, which holds. A name withdrawn in one of them is withdrawn. A writer refuses a name that is not in the list, or withdrawn, in new rows, but when it is told to add names (`new_names`), at the end. Order: that of the numbers, else that of the list.

*Value for people and JSON* (informative): struct `{"x": 4.9, "city": "Amsterdam"}`, complex `{"re": 1.5, "im": -2.0}`, fraction `"1/3"`, enum its name, bytes base64 (in tables for people and in CSV hexadecimal, in filters `x'0a1b'`). Parts are named with a dot: `place.x`, `z.re`, `price.num`.

*Arrow* (informative): struct; complex: a list of two with the extension name `vcol.complex`, or a struct of two for arrays; fraction: struct `neg`, `num`, `den`, `vcol.fraction`; bytes: fixed-size or large binary; enum: dictionary.

*Not written:* a compression step for common denominators; changing the name of a name in an enum; old values ([Changes and versions](containers.md#changes-and-versions)) of structs and enums as differences: their columns are kept whole.

## Web addresses, e-mail addresses, telephone numbers

Text columns with web addresses, e-mail addresses or telephone numbers (named by the caller, or found by the writer) may be stored as a `0x90` parent column with standard v5 children: *unique* (role 5, `0x50`, the blob below) and *index* (role 4, `0x50`/`0x51`/`0x52`, a number per row). Because only standard v5 child roles are used, existing readers and checkers validate the entire file with zero format breaks.

- **`HST5` (Shared Host Registry):** Deduplicates `public_suffixes` (PSL multi-label subset with last-label fallback), `domains` (`suffix_id`, `domain_name`), right-to-left `subdomains` prefix trie (`parent_sub_domain_id`, `UINT32_MAX` = NULL, `sub_domain_name`), and `hosts` (`host_type`: `0=DOMAIN`, `1=IPV4`, `2=IPV6`, `3=LOCALHOST`, `4=NONE`; `domain_id`; `leaf_sub_domain_id`; `raw_host`). Host reconstruction walks `parent_sub_domain_id` from leaf to root in O(depth).
- **`URL5`:** RFC 3986 decomposition (`scheme_id`, `host_id`, optional `userinfo`, `port`, `path`, `query`, `fragment`, `flags`). Non-canonical or unparseable rows use raw fallback flag `0x80` for bit-exact round-trip.
- **`EML5`:** Splits on last `@` into `email_name` and `host_id` (supporting bracketed IP literals). Raw fallback flag `0x80` guarantees bit-exact round-trip.
- **`PHN5`:** ITU-T E.164 decomposition into `country_calling_codes`, `countries` (ISO 3166-1 alpha-2, NULL for shared codes like `+1`/`+44`/`+7`), and unique phone entries (`calling_code_id`, optional `country_id`, `number_type`, `national_number` as string to preserve leading zeros, optional `extension`, format tag). Raw fallback flag `0x80` guarantees bit-exact round-trip.

## Documents

Columns of JSON and YAML that are split into path columns (role 6) may use these on top of the skeleton:

- **Schema-churn guard & column cap (256 columns unless the caller says otherwise):** Objects containing dynamic/high-entropy keys (UUIDs, long hex strings, long numeric map keys) are kept in the residual skeleton/pool rather than creating unbounded path columns. New path promotion stops once this cap is reached.
- **Uniform object-array lifting (`TableRef` hole `\x04`):** Homogeneous arrays of `>= 2` scalar-valued objects with matching key sets are lifted into path columns (`path[]` length + `path[].<field>` columns) referenced by a single skeleton hole `\x04<len_path>,<f0>,<f1>,...;`. Lifted paths are exempt from rare-path inlining.
- **Subtree deduplication pool (`DPL5` / `"vcol.docpool"`):** Residual subtrees of `>= 32` bytes occurring `>= 2` times are deduplicated into a Zstd-compressed `DPL5` extension record (`critical = 0, follows = 1`) and referenced by skeleton hole `\x03<pool_id>;`. Singletons are inlined back into the skeleton.
- **Lossless YAML sidecar (`RYM5` / `"vcol.rawyaml"`):** When it is asked for, verbatim YAML strings (including comments and formatting) are stored in a Zstd-compressed `RYM5` extension record.
- **Searching by path (`vcol doc-find`):** Evaluates `[low, high]` predicates directly against path columns (including `orders[].sku`, brought back to the rows by *ends*); only paths without a column of their own are read from the documents.

## What a value of the type `vcol` may be

- A complete file with byte 53 = 0: data of any use.
- Or a package `*.pkg.vcol` (53 = 5). **This is the form for files that need others**: a database with its programs, a dataset with its pages, a family of versions, a set of partitions. A bare file has no place for its `Config.vcol`.
- Null.

Refused when written, `VU_E_DATA`: a `Config.vcol`, `.qvcol`, `.dvcol`, history or lookup file alone; a part of a package; a diff alone; a partition file alone; a file with a log beside it that is not emptied (the writer empties it first, as a backup does); a file that fails its own checks.

Encrypted files (`.vcolx`) are allowed. They stay closed until somebody gives the key.

## Bytes of the type `vcol`

Type code **`0xF3`**; name `vcol`; types bitmap of the header ([Header](header.md#header), at 56): **bit 32**. A reader that does not know the code refuses the file.

The columns are those of files ([Types](#types)):

| role | |
|---|---|
| 2 + 3 | *ends* and *units*: the bytes of the files |
| 4 + 5 | instead, when files are equal: each once |
| 14 | *use*, u1, one per row: 0 none, 1 dataset, 2 database, 3 version, 4 file system, 5 archive, 6 package. A file system is written as 2 |
| 1 | validity |

- **From 1 MiB on:** not compressed (it is already). This holds for the whole column.
- **Below:** many together in one group, as with small files, with zstd where it helps: small Vcol files have much in common. They are unpacked into memory to be opened.
- The use is also in the first bytes of each value. When both differ: `VU_E_CORRUPT`.

---

[Back to the overview](README.md)
