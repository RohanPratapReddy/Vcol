# Partitions

Where the data stands.

> **Status:** draft. The rules are those of the format specification. They have not been compared line by line with the code of a release.

Numbers are little-endian. "Refused" means that a reader does not use the file. MUST, MUST NOT and MAY are used as in RFC 2119.

A partition holds whole columns for a range of rows. It is cut into chunks, and each chunk can be unpacked without any other. Which columns and rows a partition holds is said in the [header](header.md); how a chunk is unpacked is said by its [program](programs.md).

## Diagram

```text
partition block
| level tables | row map | chunk table | zeros to 64 | chunk 0 | chunk 1 | .. | zeros to 64 |

chunk
| CRC-32 per group | first row | stream lengths | streams | zeros |
```

## Partition block

`level tables | row map | chunk table | padding to 64 | chunks | padding to 64`; offsets inside are relative.

*Address.* Row `r` has `x = r - first row`, chunk `q = x >> a`. The base 256 digits of `q` are the level indices; they are the address and are not stored.

*Level tables* (optional): number of columns u8, 7 zero bytes, column numbers u32 each, padding to 8; then for level `N-1` down to 1 and each column, per node (minimum, maximum) as 8 byte i64, u64 or f64. A node of level `k` covers `256^(k-1)` chunks. NaN is ignored; a node of NaN only holds (+Inf, -Inf).

*Row map* (only with a grain), per 256 grains 260 bytes: chunk of the first grain u32, 256 x (chunk - that chunk) u8; padding to 8.

*Chunk table,* per 256 chunks: base u64, ends (`ow` bytes each, from the base, in units of `2^su` bytes), then program numbers u8 each if the partition has more than one program. The last node holds only existing chunks. `su` is 0, or 6 when the chunks are 64-aligned.

*Chunk:* CRC-32 per stream group; first row u32 (only with a row map); stream lengths (`lw` bytes each); streams; padding to `2^su`. The CRC of a group covers the first row field, all stream lengths and the streams of the group. A chunk is decoded without any other chunk.

## Equal stretches once

A column with one value per row of the nodes, edges or parts of a tree, a graph or a state machine (roles 0, 9, 15 to 19, 22 to 27, 29 to 31, 50 to 61, and the validity (1) or index (4) of such a column) may have no blocks although it has rows. It then has exactly three children, all with rank 0, no tail, no nulls, no children of their own, dtype = element:

| Child | Role | Space | Element | Value |
|---|---|---|---|---|
| *parts* | 32 | `Q` | that of the column | the different stretches, one after the other |
| *runs* | 37 | `R` | u4 or u8 | row of the column at which run k begins |
| *ref* | 33 | `R` | u4 or u8 | row of `Q` where run k begins |

The parent of `Q` and of `R` is the space of the column. `runs[0] = 0`, runs rise, the last is below the number of rows. Run k covers `runs[k] .. runs[k + 1]` (the last one: to the end of the column) and lies inside `Q`: `ref[k] + length <= rows of Q`. Row i, with r the last run that begins at or before i, is `parts[ref[r] + i - runs[r]]`. There is no second step: the three children have blocks of their own. The column keeps its element, rank 0, tail and null count; everything that reads its rows reads through the runs. *ends* columns, and columns of any other kind of parent, never have runs.

*Writer* (informative). Values are cut where a hash of the last four says so (16 to 512 values, 64 on average), so that a value put in moves no cut behind it. A stretch that is in *parts* already is compared value by value and made as long as it goes in both directions; from 48 equal values on it becomes a run. So a changed value inside an equal stretch costs itself and two runs. Runs are kept when they take less than 0.85 of the plain column, both estimated with zstd level 1 over chunks of the size this write uses: repeats inside one chunk are found by zstd without them, and with *optimize* the chunks are larger.

## Repair bytes

Optional systematic Cauchy Reed-Solomon over GF(2^8) (primitive polynomial `0x11d`) appended at the end of the file (`vcol convert --fec PCT`). Healthy reads have zero overhead: readers detect the trailing 72-byte `FEC5` footer (`"FEC5"`, version `1`, `fec_start`, `data_end`, `fec_len`, SHA-256 of FEC body, `"CEFVCEFV"`) and restrict the logical file length to `[0 .. data_end)`. Each stripe stores `(k + m)` SHA-256 shard digests so corrupted shards are treated as known erasures (doubling RS recovery capacity) and repaired in place, including corruption in the file header or footer. In a sealed file ([Seals](seals.md#seals)) they stand behind the seal and cover it.

---

[Back to the overview](README.md)
