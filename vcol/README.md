# vcol (VCL9)

A columnar file format for tables: small files, fast column reads and equality lookups, and files that are rejected, not trusted, when they are malformed (see [.dmp/docs/SECURITY.md](../.dmp/docs/SECURITY.md) for what that does and does not mean). Every block,
the header, the footer and the table of contents carry a checksum; a reader rejects a damaged or malicious file instead of guessing.
The byte layout is in [SPEC.md](SPEC.md).

```
pip install vcol                 # numpy + zstandard; a prebuilt C reader is included in the Linux wheels
pip install "vcol[convert]"      # adds pyarrow: Parquet / Arrow / CSV / JSONL conversion
pip install "vcol[excel]"        # adds pyarrow + openpyxl: also .xlsx

vcol convert data.parquet data.vcol          # also .arrow .csv .jsonl .xlsx (either direction)
vcol append data.vcol more.parquet           # add rows (the file is rewritten atomically)
vcol inspect data.vcol
vcol verify data.vcol                        # memory use is one block per column, not one column
vcol compact data.vcol                       # re-encode at zstd level 19: write fast now, compact later (replaces the file only if smaller)
vcol convert in.parquet out.vcol --profile small   # the same in one command: written at the default level, then re-encoded at level 19
vcol dump data.vcol --where city=lima --columns city,price --limit 10
```

```python
from vcol import Table, write_table
write_table({"id": ids, "city": cities, "price": prices}, "t.vcol")
with Table("t.vcol") as t:                 # C reader when available, Python reader otherwise (same results)
    rows = t.fetch({"city": "lima"})          # row numbers
    price = t.take("price", rows)
    everything = t.read_all()
append_table("t.vcol", {"id": more_ids, "city": more_cities, "price": more_prices})   # rewrites the file; column types must match
```

Containers, new columns and repair: `vcol.append_chunk(path, rows)` adds rows after the last byte of the file (a container, SPEC section 15) without rewriting it; `vcol.add_columns(path, cols)` adds columns as a new column group; `vcol.compact(path)` folds the segments back into one. After an interrupted append, `vcol repair FILE` reports what is left over and `--fix [--backup P]` cuts the file back to its last good end (readers never repair). `vcol advise FILE` says, from the file's shape, whether to compact; it changes nothing. A dataset takes a container with `Dataset.append_container`.

Columns that are almost all one value (0, 1, -1, NaN, NaT, +/-Inf) are stored sparse (SPEC section 16): only the exceptions are kept, and an equality lookup scans only those. The writer picks this by itself. `write_table(..., merge=[["country", "city"]])` adds a hidden key column so that an AND of equalities on those columns is one equality (SPEC section 17). Components can be text, bool, integer, datetime, decimal or float columns (floats only when every value is an exact decimal of at most 9 places), with or without nulls (`None` in the condition matches the null). Datasets rewrite all of these but float groups; a single file answers float groups too. `vcol inspect` shows both, and the special values in use.

Why vcol and when not to use it: [.dmp/docs/WHY_VCOL.md](../.dmp/docs/WHY_VCOL.md) (including where it loses to Parquet and Arrow).

Range conditions: `t.fetch({"age": vcol.Range(lo=30, hi=39), "city": "lima"})`, also in `vcol.read(..., where=...)` and `Reader.rows`; `lo_open` / `hi_open` exclude a bound; numbers, dates, scaled decimals, bools and text (bytewise order) are supported.

Large inputs stream: `vcol.stream.write_stream(source, path)` takes a function that returns an iterator of column chunks and keeps memory
bounded. Supported column types: integers, floats, booleans, strings, datetimes (no time zone), with nulls.

Support and testing
- Tested on Linux x86_64: Python 3.10, 3.11, 3.12, 3.13, 3.14 (full suite); the same suite with no C library and no compiler (pure-Python
  reader only, C-specific tests skipped); the manylinux wheel installed in a clean `python:3.12-slim` container with no compiler and no source tree,
  running the full suite against the installed package; TSan, ASan/UBSan and a 60 s fuzz run (the commands in the CI workflow); the C reader builds
  warning-free with gcc and with clang (`-Wall -Wextra -Wshadow -Werror`).
- Defined in `.github/workflows/ci.yml` and first run by CI, not by the author: Linux aarch64, macOS and Windows (tests and wheels).
  Windows: the C sources go through `src/backend/vcol.h` (threads, locks, mapping, files built on Win32; no pthreads DLL), the extension is built with MinGW-w64 (UCRT) with zlib and
  zstd linked statically. Before CI it was cross-compiled and the unit tests were run on Windows Python 3.12 under Wine (numpy 1.26); the real Windows runners were not tried.
  Limits on Windows: a file that is mapped by an open reader cannot be replaced or deleted (append, compact and convert replace the file: close readers first); paths must be
  representable in the ANSI code page of the process (C opens paths as bytes).
  No ARM or macOS machine or emulator was available; the clang build is only a stand-in for Apple's compiler.
- The C reader needs `libzstd` at run time (loaded with dlopen); without it, or without the C library, `Table` falls back to the Python reader.
- **Clustering streams**: `write_stream(source, path, cluster_by="col")` and `vcol convert SRC DST --cluster-by col` sort the rows of a stream by a column (lookups on it skip blocks; reading restores the original row order). Appending to or compacting a clustered file above 256 MB streams the old rows in batches instead of loading the table; on 4M rows x 21 columns an append took 29 s and 2.2 GB instead of 101 s and 3.9 GB. The sort still holds about 27 bytes per row in memory.
- **Kernels and threads**: the hot loops have versions for the processor they run on (AVX2, NEON), chosen when the program starts; every version, and any number of threads, gives the same bytes. For tests and comparisons: `VCOL_KERNELS=plain` (also `sse2`, `avx2`, `neon`) asks for one version, `VCOL_THREADS=n` limits the threads of a call that does not name a number itself.
- **Onto an NVIDIA card**: `VColio(path).to_cuda("col")` returns a column as a PyTorch tensor on the card (numbers, times, decimals, codes of labels, arrays of one shape). What makes many bytes of few is done by the card, so less has to be copied: columns of 64 MB took 1.2 to 3.6 times less time than reading and copying them; below about 10 MB there is no gain. In C: `w5set_card_ask` tells how much memory is needed, `w5set_card_read` fills memory that the caller has taken; Vcol takes and frees none. Only the driver is needed, no toolkit. Without a card the call is refused and everything else works as before.
- **Onto a Vulkan device (AMD, Intel)**: `w5vk_open` and `w5set_card_read_vk` in the C library do the same for a program that has its own Vulkan device, queue and memory. Right on an NVIDIA card, on Intel graphics and on the processor (llvmpipe), but never run on an AMD card: it is refused unless the environment has `VCOL_UNTESTED=vulkan`.
- **Small profile**: `write_table(cols, path, profile="small")` (also `write_stream`, `vcol convert --profile small`) writes at the default level and returns at once, then re-encodes at zstd level 19 on a background thread (`summary["compaction"]` is a Future; the file is replaced atomically only if smaller, and must not be appended to before it is done). The result is byte-identical to writing at level 19 directly. Measured on Higgs: usable after 3.8 s instead of 25 s, though the two passes together take longer than one level-19 pass.
- **libvcol, a C library, and `load` / `dumps` over it**: `src/backend/vcol.h` is a small C API in the manner of a JSON library (`vcol_open_path`, `vcol_open_mem`, `vcol_read_columns`, `vcol_table_add`, `vcol_write_path`, `vcol_write_mem`); `make lib` builds `build/lib/libvcol.so`, `libvcol.a` and `vcol.pc`, and `make install PREFIX=...` installs them with the header. It needs only libc and zlib (libzstd is found at run time). `src/examples/head.c` is a complete reader. Every offset and length in a file is checked before use, and `make libcheck` (also under ASan/UBSan) round-trips every column type and feeds damaged files to it. The Python module is a thin layer over the same functions: `vcol.load(path_or_file)` and `vcol.loads(bytes)` return a dict of NumPy arrays (masked arrays for nulls, `str` objects for text), `vcol.dump(cols, path_or_file)` and `vcol.dumps(cols)` write one (`level=`, `profile="zero"`, `cluster_by=`). Containers and virtual columns are read with `Table`.
- pandas, polars, pyarrow, DuckDB: `vcol.read(path, engine="pandas"|"polars"|"arrow"|"numpy", columns=[...], where={"city": "lima"})` and `vcol.write(obj, path)` (a DataFrame, a pyarrow or polars table, anything with `__arrow_c_stream__`, or a dict of arrays). `Table.to_pandas()`, `to_polars()`, `to_arrow()` do the same from an open table, and a `Table` is readable directly by `pyarrow.table(t)`, `polars.DataFrame(t)` and DuckDB through the Arrow PyCapsule protocol. Nulls become pandas nullable `Int64` / `boolean` (or NaN for floats); `text="category"` gives the fast path. pandas NaN is stored as null unless `nan_as_null=False`.
- `vcolio` (separate package in `../vcolio`): the same thing shaped like the json module: `vcolio.dump / dumps / load / loads`.
- `Table.to_arrow()` returns a pyarrow table with text as dictionary arrays and no Python string objects (the fast way to read text-heavy tables). `write_table(..., raw_text=True)` / `vcol convert --raw-text` stores string tables uncompressed: bigger files, no decompression on read.
- `vcol.compact(path)` / `compact_async(path)` does the slow level-19 encoding after the fast write (verified before it replaces the file).
- Appending rewrites the file (the header holds every column's block table); a dataset (a directory of segment files, `vcol.engine`) appends without rewriting. Clustered files (`cluster_by`) record their key, so `append_table` and `compact` rewrite them with the same clustering (the whole table is held in memory while they do).
- `Table.count({...})` answers a count from stored value counts when one dictionary column decides it (no block is read); `Table.cluster_key` names the clustering column.
- Excel cannot hold everything: see the docstring of `vcol.convert` (row limit, integers beyond 2^53, NaN and "" become empty cells).
