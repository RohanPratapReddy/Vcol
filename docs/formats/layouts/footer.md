# Footer

The end of a file, where reading begins.

> **Status:** draft. The rules are those of the format specification. They have not been compared line by line with the code of a release.

Numbers are little-endian. "Refused" means that a reader does not use the file. MUST, MUST NOT and MAY are used as in RFC 2119.

A reader looks at the last 72 bytes first. They lead to the master table, and that leads to every block. A file that ends in `TRLCVCLV` instead is a [container](containers.md) or a [database file](database.md).

## Diagram

```text
| models | program area | master table | footer (72) |
                             ^                 |
                             +-----------------+
```

## Fields

| offset | size | field |
|---|---|---|
| 0 | 4 | `VCLF` |
| 4 | 2 | version: 5 or 6 |
| 6 | 2 | 0 |
| 8 | 8 | size of the image |
| 16 | 8 | `H`: where the metadata's leading footer begins |
| 24 | 8 | start of the data: the end of the metadata |
| 32 | 8 | end of the data |
| 40 | 8 | offset of the master table: the end of the data |
| 48 | 8 | its length |
| 56 | 4 | CRC-32 of the master table |
| 60 | 4 | CRC-32 of footer bytes 0 .. 60 |
| 64 | 8 | `FLCVFCLV` |

The leading footer behind the header is a copy of these 72 bytes.

## Versions of the footer

| version | |
|---|---|
| 6 | what writers make. The digests of the data form a tree ([Digests of the data](header.md#digests-of-the-data)) |
| 5 | the same layout with plain digests. Readers MUST read it |
| 1 to 4 | older layouts, refused |

## Models, programs, master table, footer

*Models* are padded to 8. Kinds: 1 value table (width u32, count u32, values), 3 zstd dictionary, 4 context table (256 rows of 256 u16, each with sum 4096 or 0), 7 tensor head (the tables that the blocks of one column share), 8 atoms, 9 waves, 10 vocabulary, 11 sizes.

*Vocabulary:* entries `n` u32 (at most 65536), classes `K` u8 (1..128), precision `c` of the classes u8 (7..14), 2 zero bytes; precision of every class u8 x K (0..16, the sum of all 2^precision at most 2^20); number of entries of every class u32 x K (at least 1, together `n`); weight codes of class b after class a, u8 x K x K, row by row; weight codes of the entries u8 x n; their lengths u16 x n (at least 1); their texts back to back. Entries stand in the order of their classes. An entry may be a character, a word, a phrase, a sentence or a paragraph.

A weight code `q` (below 64) is the weight `q` for q < 4, else `(4 + (q mod 4)) << (q div 4 - 1)`. The `m` weights `w` of a row, or of the entries of a class, become whole frequencies that sum to `2^k` (k: the precision of the classes or of that class, `m <= 2^k`): `f = 1 + floor(w * (2^k - m) / sum of w)`, with f = 1 when all weights are 0; what is left to 2^k goes to the first of the largest codes. So every entry can follow every other one.

*SYMBOLS:* p(entry | entry before) = p(its class | class before) x p(entry | its class). With count `N`, state j (0..3) holds the entries from `j * (N div 4)` on, N div 4 of them; state 3 also has the rest. The states take turns (first entry of states 0, 1, 2, 3, then the second ones ...); the rest comes last. The class before the first entry of a state is class 0. One entry: take the class from `x mod 2^c` in the row of the class before and set `x = f * (x >> c) + (x mod 2^c) - start of its range`; take the entry from `x mod 2^k` in that class, the same way; if then `x < 2^32`, `x = x * 2^32 + next word`. States MUST be at least 2^32 at the start and equal 2^32 at the end, with all words used.

*Sizes:* form u8 (1 picture, 2 sound), width u8 (1 or 2 bytes), `near` u8 (1..15, the channels), zero byte, `far` u32 (form 1: elements per line, near < far < 2^24; form 2: 0), tables `T` u32 (1..64), u32 = 0; the table of each of 1024 contexts, u8 x 1024; weight codes u8 x T x 32 (width 1) or 64 (width 2). Every table is a row of weights as in the vocabulary, with k = 12.

*SIZES:* p(difference | size of its neighbours). The size number of a difference `v` (signed) is `u = 2v` for v >= 0, else `-2v - 1`. Its token is `u` for u < 16, else `16 + 4(n - 4) + (the two bits after the top one)` with n = the place of the top bit (bit 0 = 0); the `n - 2` bits below follow as they are. With count `N` and `Q = (N div 4 div near) * near`, state j (0..3) holds the values from `jQ` on, Q of them; state 3 also has the rest. They take turns as in SYMBOLS. `ch` is the place of a value in its part modulo `near`, and only values of the same part count as neighbours; those before its start have size number 0. With `bits(v)` = length of v in bits (0 for 0):
form 1: `s = 2 left + 2 up + upper left + upper right` (size numbers, `near` and `far` back); context = `min(ch, 3) * 256 + h(s) * 8 + (0 if ch = 0, else min(bits(size number just before), 7))`, where h(s) = s below 2, else `min(2n + next bit, 31)`.
form 2: per channel a running mean `m` (0 at first) and the last size number `l`; context = `g(m) * 8 + clamp(bits(l) - bits(m >> 4) + 4, 0, 7)`, where g(m) = m below 4, else `4(n - 1) + next two bits`; after the value `m = m + u - (m >> 4)`.
One value: take the token from `x mod 4096` in the table of the context and set `x = f * (x >> 12) + (x mod 4096) - start of its range`; if then `x < 2^16`, `x = x * 2^16 + next word`; a token from 16 on takes its `n - 2` bits from the bottom of x, then the same check again. States MUST be at least 2^16 at the start and equal 2^16 at the end, with all words used.

*FILTER:* the samples lie channel after channel within a moment. Weights `c` stand per channel, per block of `2^log2` moments, the newest sample first. Sample = difference + `(sum of c[i] * sample[i + 1 moments back] + 2^(shift - 1)) >> shift`, samples signed, the sum modulo 2^32 and taken as signed, the shift arithmetic, the result modulo 2^16; samples before the first are 0.

*Atoms:* form u8 (1 whole, 2 sum of `r` products of vectors, 3 Tucker, 4 sparse), axes u8 (1..4), width of an id u8 (1, 2), terms per row u8, atoms u32, the four axes u32 (0 when unused), `r` u32; then f32 per atom: form 1 all elements; 2 for each of the `r` products one vector per axis; 3 the core `r^axes`, then per axis a matrix (axis x `r`); 4 `r` pairs (position u32, value).

*Waves:* kind u8 (1 picture, 2 sound), log2 of `n` u8, element type u8, channels u8, height u16, width u16 (0 for sound), colour u8, 7 zero bytes; then steps u16 per channel and coefficient (sound: per frequency), in eighths for pictures.

*Program area,* per distinct program list: length u16 per program, padding to 8, the programs (1..256 per partition).

*Master table:* `MST5`, partitions u32, models u32, CRC-32 of the program area, its offset u64 and length u64, records, `mst5`, padding to 8.
Partition record, 80 bytes: block offset u64, length u64, chunks u32, `ow \| su << 4` u8, flags u8 (1 program numbers, 2 row map, 4 level tables; upper 5 bits: `s` of [Digests of the data](header.md#digests-of-the-data)), number of programs u16, offset of the program list in the area u32, offsets in the block of level tables, row map, chunk table u32 each and of the first chunk u64, digest of the partition.
Model record, 64 bytes: offset u64, stored length u64, raw length u64, kind u8, packing u8 (0 raw, 1 zstd, 2 digits: only a value table of width 1, 2, 4 or 8 without `earlier`; its first 8 bytes, then its values as the bytes of RADIX), u16 = 0, earlier u32, digest of the stored bytes. With `earlier` = 1 + number of an earlier model, packing is 1 and the raw bytes of that model are the zstd prefix; at most 4 such steps.

---

[Back to the overview](README.md)
