# vcol (VCL9)

A columnar file format for tables: small files, fast column reads and equality lookups, and files that are safe to open. Every block,
the header, the footer and the table of contents carry a checksum; a reader rejects a damaged or malicious file instead of guessing.
The byte layout is in [SPEC.md](SPEC.md).

```
pip install vcol                 # numpy + zstandard; a prebuilt C reader is included in the Linux wheels
pip install "vcol[convert]"      # adds pyarrow: Parquet / Arrow / CSV / JSONL conversion
pip install "vcol[excel]"        # adds pyarrow + openpyxl: also .xlsx

vcol convert data.parquet data.vcol          # also .arrow .csv .jsonl .xlsx (either direction)
vcol append data.vcol more.parquet           # add rows (the file is rewritten atomically)
vcol inspect data.vcol
vcol verify data.vcol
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

Large inputs stream: `vcol.stream.write_stream(source, path)` takes a function that returns an iterator of column chunks and keeps memory
bounded. Supported column types: integers, floats, booleans, strings, datetimes (no time zone), with nulls.

Support and testing
- Tested: Linux x86_64, Python 3.10, 3.11, 3.12, 3.13, 3.14 (full test suite), the manylinux wheel installed in clean `python:3.10-slim` and
  `python:3.12-slim` containers without a compiler, with and without libzstd (without it the pure-Python reader is used).
- Defined in `.github/workflows/ci.yml` but not run by the author: Linux aarch64 and macOS (tests, sanitizers, fuzz, wheels). Windows gets a
  pure-Python wheel (no C reader); it is not tested.
- The C reader needs `libzstd` at run time (loaded with dlopen); without it, or without the C library, `Table` falls back to the Python reader.
- Appending rewrites the file (the header holds every column's block table). Clustered files (`cluster_by`) cannot be appended to.
- Excel cannot hold everything: see the docstring of `vcol.convert` (row limit, integers beyond 2^53, NaN and "" become empty cells).
