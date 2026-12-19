# vcolio

`load`, `loads`, `dump`, `dumps` for `.vcol` columnar files, shaped like the `json` module.

```python
import vcolio

vcolio.dump(df, "prices.vcol")                # pandas / polars / pyarrow table, or a dict of arrays
df = vcolio.load("prices.vcol")               # pandas DataFrame (a dict of numpy arrays if pandas is not installed)

blob = vcolio.dumps(df)                       # bytes: the content of a .vcol file
df = vcolio.loads(blob)

vcolio.load("prices.vcol", columns=["id", "city"], where={"city": "lima"})   # decode only the matching rows
vcolio.load("prices.vcol", engine="polars")   # "pandas" | "polars" | "arrow" | "numpy"
vcolio.load("prices.vcol", verify=True)       # check every block and checksum first
```

- Damaged or foreign input raises `vcolio.VcolDecodeError` (a `ValueError`); a bad checksum is never read as data.
- Objects that cannot be stored raise `vcolio.VcolEncodeError`; a failed `dump` never leaves a partial file and never damages an existing one.
- `dump`/`load` take a path or a binary file object. `dumps`/`loads` use a temporary file (set `TMPDIR` to choose where).
- Text comes back as Python strings for pandas by default; `text="category"` (pandas), `"dictionary"` (arrow) and `"string"` (polars) avoid creating a Python string per row and are much faster on text-heavy tables.
- pandas `NaN` is stored as null by default (`nan_as_null=False` keeps NaN as a value); `index=True` stores the index.
- Writer options pass through: `level`, `profile="zero"`, `raw_text=True`, `cluster_by="col"`.
- `vcolio.open(path)` gives the underlying `vcol.Table` (`fetch`, `take`, `verify`, `to_arrow`, `to_pandas`, `to_polars`). A `Table` also speaks the Arrow PyCapsule protocol, so `pyarrow.table(t)`, `polars.DataFrame(t)` and DuckDB can read it directly.

The format, the readers (C and Python) and the converters are in the `vcol` package; `vcolio` is the small front door. Needs `vcol>=0.10`.
