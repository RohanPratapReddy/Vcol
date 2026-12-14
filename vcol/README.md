# vcol (VCL9)

A columnar file format for tables: small files, fast column reads and equality lookups, and files that are safe to open. Every block,
the header, the footer and the table of contents carry a checksum; a reader rejects a damaged or malicious file instead of guessing.
The byte layout is in [SPEC.md](SPEC.md).

```
pip install vcol                 # numpy + zstandard; a prebuilt C reader is included when the wheel matches your system
pip install "vcol[convert]"      # adds pyarrow for Parquet / Arrow / CSV / JSONL conversion

vcol convert data.parquet data.vcol
vcol inspect data.vcol
vcol verify data.vcol
vcol dump data.vcol --where city=lima --columns city,price --limit 10
vcol convert data.vcol data.csv
```

```python
import vcol9_table as vt
vt.write_table({"id": ids, "city": cities, "price": prices}, "t.vcol")
with vt.Table("t.vcol") as t:                 # C reader when available, Python reader otherwise
    rows = t.fetch({"city": "lima"})          # row numbers
    price = t.take("price", rows)
    everything = t.read_all()
```

Large inputs stream: `vcol9_stream.write_stream(source, path)` takes a function that returns an iterator of column chunks and keeps memory
bounded. Supported column types: integers, floats, booleans, strings, datetimes (no time zone), with nulls.

Notes: Linux only (the C reader uses POSIX mmap and pthreads; the Python reader is portable but untested elsewhere). Tested on Python 3.14.
The modules are installed at the top level (`vcol9`, `vcol9_table`, `vcol9_fast`, `vcol9_stream`, `vcol_convert`, `vcol_cli`).
