"""Bridges between .vcol files and pandas, polars, pyarrow, DuckDB and plain numpy.

    import vcol
    df  = vcol.read("t.vcol", engine="pandas", columns=["id", "city"], where={"city": "lima"})
    tbl = vcol.read("t.vcol", engine="arrow")
    vcol.write(df, "t.vcol")                     # a DataFrame, a pyarrow Table, a polars DataFrame, anything with __arrow_c_stream__, or a dict of arrays

`where` is a filter ({column: value}, None matches nulls, vcol.Range(lo, hi) for between) answered by the file's zone maps and dictionaries; only matching rows are decoded.
Everything except numpy needs pyarrow; pandas / polars are imported only when asked for.
"""

from . import convert as vc
from .core import LayoutError

ENGINES = ("numpy", "arrow", "pandas", "polars")


def _need(module, extra=None):
    try:
        return __import__(module)
    except ImportError:
        raise ImportError(f"{module} is required for this ({extra or 'pip install ' + module})")


def _arrow_table(t, names, where, text):
    """pyarrow.Table of the (filtered) columns. text: "dictionary" (cheapest) or "string"."""
    pa = vc._arrow()
    names = list(names) if names else list(t.names)
    if not where:
        return t.to_arrow(names, text="dictionary" if text == "dictionary" else "string")
    rows = t.fetch(where)
    cols = [vc._arrow_array(t.take(n, rows), pa) for n in names]
    return pa.table(cols, names=names)


_NULLABLE = None


def _nullable_types(pd, pa):
    global _NULLABLE
    if _NULLABLE is None:
        _NULLABLE = {pa.int8(): pd.Int8Dtype(), pa.int16(): pd.Int16Dtype(), pa.int32(): pd.Int32Dtype(), pa.int64(): pd.Int64Dtype(),
                     pa.uint8(): pd.UInt8Dtype(), pa.uint16(): pd.UInt16Dtype(), pa.uint32(): pd.UInt32Dtype(), pa.uint64(): pd.UInt64Dtype(),
                     pa.bool_(): pd.BooleanDtype()}
    return _NULLABLE


def to_pandas(t, names=None, where=None, text="object", nullable=True):
    """pandas.DataFrame. text: "object" (Python strings), "category" (fastest: no Python string per row) or "string" (pyarrow-backed string dtype).
    nullable: integer and boolean columns that contain nulls become pandas' nullable dtypes (Int64, boolean); otherwise they would turn into
    float / object. Float nulls are NaN."""
    pd, pa = _need("pandas"), vc._arrow()
    if text not in ("object", "category", "string"):
        raise ValueError('text must be "object", "category" or "string"')
    tbl = _arrow_table(t, names, where, "dictionary" if text == "category" else "string")
    mapper = _nullable_types(pd, pa).get
    cols = {}
    for n in tbl.column_names:
        col = tbl[n]
        if nullable and col.null_count and (pa.types.is_integer(col.type) or pa.types.is_boolean(col.type)):
            s = col.to_pandas(types_mapper=mapper)
        else:
            s = col.to_pandas()
        if pa.types.is_string(col.type) or pa.types.is_large_string(col.type):
            s = s.astype(object) if text == "object" else s.astype("string[pyarrow]") if text == "string" else s
        cols[n] = s
    return pd.DataFrame(cols)


def to_polars(t, names=None, where=None, text="string"):
    """polars.DataFrame (text as polars strings by default; "dictionary" gives Categorical)."""
    pl = _need("polars")
    return pl.from_arrow(_arrow_table(t, names, where, "dictionary" if text == "dictionary" else "string"))


def to_columns(obj, nan_as_null=True, index=False, skip_unsupported=False):
    """Anything table-like -> {name: ndarray | masked array | list} for write_table.
    pandas: NaN in float columns is stored as null when nan_as_null (pandas' own meaning of NaN); pass False to keep NaN values."""
    if isinstance(obj, dict):
        return obj
    pa = vc._arrow()
    if type(obj).__module__.split(".")[0] == "pandas" and hasattr(obj, "columns"):
        df = obj.reset_index() if index else obj
        if len({str(c) for c in df.columns}) != len(df.columns):
            raise LayoutError("duplicate column names")
        arrays = {}
        for c in df.columns:
            s = df[c]
            arrays[str(c)] = pa.array(s, from_pandas=nan_as_null) if str(s.dtype) != "category" else pa.array(s)
        tbl = pa.table(arrays)
    elif isinstance(obj, pa.Table):
        tbl = obj
    elif isinstance(obj, pa.RecordBatch):
        tbl = pa.Table.from_batches([obj])
    elif hasattr(obj, "__arrow_c_stream__") or hasattr(obj, "__arrow_c_array__"):
        tbl = pa.table(obj)
    elif hasattr(obj, "to_arrow"):                                            # e.g. a vcol Table, duckdb relations
        tbl = obj.to_arrow()
    else:
        raise TypeError(f"cannot write a {type(obj).__name__}: pass a pandas / polars / pyarrow table or a dict of arrays")
    keep, skipped = vc._check_schema(tbl.schema, skip_unsupported, pa)
    return {n: vc._column(tbl[n].combine_chunks() if tbl[n].num_chunks != 1 else tbl[n].chunk(0), pa) for n in keep}


def write(obj, path, nan_as_null=True, index=False, skip_unsupported=False, **kw):
    """Writes a table-like object to a .vcol file (see to_columns). Extra keywords go to write_table (level, profile, raw_text, cluster_by, ...)."""
    from . import table as vt
    return vt.write_table(to_columns(obj, nan_as_null, index, skip_unsupported), path, **kw)


def read(path, columns=None, where=None, engine="pandas", text=None, nullable=True, backend="auto"):
    """Reads (part of) a .vcol file. engine: "pandas", "polars", "arrow" or "numpy" (a dict of arrays / masked arrays / object arrays)."""
    from . import table as vt
    if engine not in ENGINES:
        raise ValueError(f"engine must be one of {ENGINES}")
    with vt.Table(path, backend=backend) as t:
        if engine == "numpy":
            if not where:
                return t.read_all(columns)
            rows = t.fetch(where)
            return {n: t.take(n, rows) for n in (columns or t.names)}
        if engine == "arrow":
            return _arrow_table(t, columns, where, text or "dictionary")
        if engine == "polars":
            return to_polars(t, columns, where, text or "string")
        return to_pandas(t, columns, where, text or "object", nullable)
