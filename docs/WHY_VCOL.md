# Why vcol, and why not Parquet (or Arrow)

Short answer: use Parquet or Arrow when you need the ecosystem (Spark, DuckDB, warehouses, every language). Use vcol when the file itself is the
product: it is read by code that does not trust it, it is small, and the questions are "give me these columns" and "which rows have this value".

All numbers below are from `bench/SCOREBOARD.md` and `bench/CONCURRENCY.md` (this machine, 6 cores, 26 real datasets, Parquet with zstd, Arrow IPC with
zstd). They are one machine and one set of datasets; run `bench/scoreboard.py` and `bench/concurrency.py` to repeat them.

## Where vcol is better

| | vcol | Parquet (zstd) | Arrow IPC |
|---|---|---|---|
| **Damage is detected.** 60 single-bit flips in each of 26 files (1560 flips) | 1560 detected | 1124 gave silently wrong data (default settings) | 1246 (zstd) / 1553 (uncompressed) silent |
| Size | smallest or tied in 26 of 26 files | | |
| Read one column | fastest or tied in 22 of 26 | | |
| Equality lookup (`WHERE col = v`) | fastest or tied in 64 of 77 cases | | |
| Lookups under concurrency (6 workers, 512 MB heap) | 2.4 to 5.8 times the queries per second of the best other format on 7 of 9 datasets; about equal on imdb and ag_news | | |

Why: every block, the header, the footer and the table of contents carry a checksum and a reader rejects damage instead of repairing it; columns are
stored as 64 KiB blocks with zone maps, dictionaries, bit packing, delta and byte-split encodings chosen per column by trial, so most of a lookup is
skipped, not decoded. Optional per-block filters and a sorted-column marker let a lookup skip blocks that a min/max cannot exclude.

## Where vcol is worse (measured, not hidden)

- **Writing is slower**: 3 to 10 times slower than Parquet at default settings (Higgs 3.1 s against 1.2 s). `vcol compact` moves the expensive part to later.
- **Reading a whole table** is fastest or tied in only 13 of 26 datasets. With long text (ag_news, imdb) it is
  1.3 to 2 times slower than Parquet and Arrow; short-text tables are fine.
- **Arrow IPC uncompressed, memory-mapped**, reads faster than anything compressed and needs no decoding; it is also several times larger and has no integrity checks.
- **The ecosystem**: Parquet is read by everything. vcol has a Python/C reader, converters (Parquet, Arrow, CSV, JSONL, Excel), pandas/polars/pyarrow/DuckDB bridges
  through Arrow, and nothing else. There is no native DuckDB or Spark integration.
- **Appending** rewrites the file (datasets of segment files give cheap appends; one file does not).
- **Nested types and time zones** are not supported; they are refused by name when converting. Decimals (decimal64, up to 18 places) and 16-bit floats are supported since format revision 2.
- Linux (x86_64, aarch64), macOS and Windows are tested in CI. On Windows a file that an open reader has mapped cannot be replaced or deleted (close readers before append, compact or convert).
- **Not independently audited.** The checksums detect accidental damage, not tampering; see [SECURITY.md](SECURITY.md) for the trust model, `vcol.untrusted()` and signatures.

## When to pick which

| Need | Pick |
|---|---|
| Interchange with other tools and languages | Parquet |
| Zero-copy in-memory sharing, no compression | Arrow IPC |
| Files that must prove they are intact (checksums; signatures for who made them) | vcol |
| Smallest files with fast column reads and lookups | vcol |
| Huge tables written once by a distributed job | Parquet |
