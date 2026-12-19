"""
Converters between VCL9 and Parquet, Arrow IPC (.arrow/.feather), CSV, JSON lines and Excel (.xlsx). Needs pyarrow (Excel also openpyxl).

    to_vcol(src, dst, ...)     Parquet / Arrow IPC / CSV / JSONL  ->  .vcol   (streams: memory depends on the chunk size, not the file)
    from_vcol(src, dst, ...)   .vcol  ->  Parquet / Arrow IPC / CSV / JSONL   (streams in batches)

Supported column types: integers, floats, booleans, strings, timestamps without a time zone (s, ms, us, ns), date32
(kept as a 'D' datetime) and dictionary-encoded columns of those. Anything else (decimal, list, struct, binary, time,
duration, time zones) is refused with the column name, or dropped with skip_unsupported=True.

Excel (.xlsx) cannot hold everything a .vcol file can, so exporting refuses what it cannot keep exactly (more than 1,048,575 data rows,
integers beyond 2^53, strings over 32,767 characters) and, by the nature of the format, maps NaN/inf and nulls to empty cells and "" to
an empty cell (read back as null). Floats are written with 17 digits and come back bit-for-bit. Reading uses cached formula results,
infers one type per column, and refuses columns that mix text and numbers. Open only .xlsx files you trust: they are zip archives. Nulls are kept as nulls;
a float NaN stays a NaN. The output is written to a temporary name and renamed when complete.
"""
import json
import os

import numpy as np

from . import stream as vs
from . import table as vt
from ._files import temp_path

BATCH = 1 << 18
FORMATS = {".vcol": "vcol", ".parquet": "parquet", ".pq": "parquet", ".arrow": "arrow", ".feather": "arrow", ".ipc": "arrow",
           ".csv": "csv", ".jsonl": "jsonl", ".ndjson": "jsonl", ".json": "jsonl", ".xlsx": "xlsx"}
XLSX_MAX_ROWS, XLSX_MAX_COLS, XLSX_MAX_CELL, EXACT_INT = 1_048_575, 16_384, 32_767, 1 << 53


class ConvertError(ValueError):
    pass


def _arrow():
    try:
        import pyarrow as pa
        return pa
    except ImportError:
        raise ConvertError("converting needs pyarrow (pip install pyarrow)")


def format_of(path, forced=None):
    if forced:
        return forced
    ext = os.path.splitext(path)[1].lower()
    if ext not in FORMATS:
        raise ConvertError(f"cannot tell the format of {path!r}: use a known extension {sorted(FORMATS)} or pass the format")
    return FORMATS[ext]


# ----------------------------------------------------------------------------- arrow -> numpy columns
def _is_view(t, pa):
    return hasattr(pa.types, "is_string_view") and pa.types.is_string_view(t)          # polars exports strings this way


def _supported(t, pa):
    if pa.types.is_dictionary(t):
        return _supported(t.value_type, pa)
    if pa.types.is_timestamp(t):
        return t.tz is None
    return (pa.types.is_integer(t) or pa.types.is_floating(t) or pa.types.is_boolean(t) or pa.types.is_string(t)
            or pa.types.is_large_string(t) or _is_view(t, pa) or pa.types.is_date32(t)) and not pa.types.is_float16(t)


def _column(col, pa):
    """pyarrow array -> what write_table takes: ndarray, masked array or list of str/None."""
    t = col.type
    if pa.types.is_dictionary(t):
        col, t = col.dictionary_decode(), t.value_type
    if _is_view(t, pa):
        col, t = col.cast(pa.large_string()), pa.large_string()
    nulls = col.null_count
    if pa.types.is_string(t) or pa.types.is_large_string(t):
        return col.to_pylist() if nulls else np.asarray(col.to_numpy(zero_copy_only=False), dtype=object)
    if pa.types.is_date32(t):
        v = col.to_numpy(zero_copy_only=False).astype("datetime64[D]")
        return v                                           # nulls come out as NaT
    if pa.types.is_timestamp(t):
        return col.to_numpy(zero_copy_only=False)          # datetime64[unit]; nulls come out as NaT
    if nulls:
        mask = np.asarray(col.is_null())
        vals = np.asarray(col.fill_null(False if pa.types.is_boolean(t) else 0).to_numpy(zero_copy_only=False))
        return np.ma.masked_array(vals, mask=mask)
    return np.asarray(col.to_numpy(zero_copy_only=False))


def _check_schema(schema, skip, pa):
    bad = [(f.name, str(f.type)) for f in schema if not _supported(f.type, pa)]
    if bad and not skip:
        raise ConvertError("unsupported column types: " + ", ".join(f"{n} ({t})" for n, t in bad) + " (use skip_unsupported to drop them)")
    return [f.name for f in schema if _supported(f.type, pa)], [n for n, _ in bad]


def _batches(src, fmt, pa):
    """-> (schema, callable returning a fresh iterator of record batches)."""
    if fmt == "parquet":
        import pyarrow.parquet as pq
        return pq.ParquetFile(src).schema_arrow, lambda: pq.ParquetFile(src).iter_batches(batch_size=BATCH)
    if fmt == "arrow":
        import pyarrow.ipc as ipc

        def gen():
            r = ipc.open_file(pa.memory_map(src))
            for i in range(r.num_record_batches):
                yield r.get_batch(i)
        return ipc.open_file(pa.memory_map(src)).schema, gen
    if fmt == "csv":
        import pyarrow.csv as pcsv
        ro = pcsv.ReadOptions(block_size=1 << 24)
        return pcsv.open_csv(src, read_options=ro).schema, lambda: pcsv.open_csv(src, read_options=ro)
    if fmt == "jsonl":
        import pyarrow.json as pjson
        return pjson.open_json(src).schema, lambda: pjson.open_json(src)
    raise ConvertError(f"cannot read {fmt}")


# ----------------------------------------------------------------------------- Excel
def _openpyxl():
    try:
        import openpyxl
        return openpyxl
    except ImportError:
        raise ConvertError("Excel files need openpyxl (pip install openpyxl)")


def _xlsx_scan(src):
    """One pass over the first sheet: header names and the set of value types per column. -> (names, {col: set of type names}, rows)."""
    ox = _openpyxl()
    wb = ox.load_workbook(src, read_only=True, data_only=True)       # data_only: cached formula results, not the formulas
    try:
        ws = wb.worksheets[0]
        it = ws.iter_rows(values_only=True)
        head = next(it, None)
        if head is None:
            raise ConvertError("the sheet is empty")
        names = []
        for j, h in enumerate(head):
            if h is None or str(h) == "":
                break                                                   # the header ends at the first empty cell
            names.append(str(h))
        if not names:
            raise ConvertError("the first row has no column names")
        if len(set(names)) != len(names):
            raise ConvertError("column names in the first row are not unique")
        types = {j: set() for j in range(len(names))}
        rows = 0
        for r in it:
            rows += 1
            for j in range(len(names)):
                v = r[j] if j < len(r) else None
                if v is not None:
                    types[j].add(type(v).__name__)
        return names, types, rows
    finally:
        wb.close()


def _xlsx_kinds(names, types):
    """Decides each column's type or refuses mixed ones: -> {index: 'int'|'float'|'bool'|'text'|'datetime'|None (all empty)}."""
    kinds = {}
    for j, ts in types.items():
        t = set(ts)
        if not t:
            kinds[j] = None
        elif t == {"bool"}:
            kinds[j] = "bool"
        elif t == {"int"}:
            kinds[j] = "int"
        elif t <= {"int", "float"}:
            kinds[j] = "float"
        elif t == {"str"}:
            kinds[j] = "text"
        elif t <= {"datetime", "date"}:
            kinds[j] = "datetime"
        else:
            raise ConvertError(f"column {names[j]!r} mixes value types {sorted(t)}; Excel allows that, a typed column does not")
    return kinds


def _xlsx_array(values, kind, name):
    if kind == "text":
        return np.array(values, dtype=object)
    mask = np.array([v is None for v in values], dtype=bool)
    if kind == "int":
        arr = np.array([0 if v is None else v for v in values], dtype=object)
        if len(arr) and (max(arr) > 2**63 - 1 or min(arr) < -2**63):
            raise ConvertError(f"column {name!r}: integer outside the 64-bit range")
        arr = arr.astype(np.int64)
    elif kind == "float":
        arr = np.array([0.0 if v is None else v for v in values], dtype=np.float64)
    elif kind == "bool":
        arr = np.array([False if v is None else v for v in values], dtype=bool)
    else:                                                               # datetime / date
        import datetime
        arr = np.array([np.datetime64("1970-01-01T00:00:00", "us") if v is None else np.datetime64(v if isinstance(v, datetime.datetime) else datetime.datetime(v.year, v.month, v.day), "us")
                        for v in values], dtype="datetime64[us]")
        arr[mask] = np.datetime64("NaT")
        return arr
    return np.ma.masked_array(arr, mask=mask) if mask.any() else arr


def _xlsx_source(src, names, kinds):
    keep = [j for j in range(len(names)) if kinds[j] is not None]

    def source():
        ox = _openpyxl()
        wb = ox.load_workbook(src, read_only=True, data_only=True)
        try:
            it = wb.worksheets[0].iter_rows(values_only=True)
            next(it, None)
            buf = {j: [] for j in keep}
            n = 0
            for r in it:
                for j in keep:
                    buf[j].append(r[j] if j < len(r) else None)
                n += 1
                if n == 100_000:
                    yield {names[j]: _xlsx_array(buf[j], kinds[j], names[j]) for j in keep}
                    buf, n = {j: [] for j in keep}, 0
            if n:
                yield {names[j]: _xlsx_array(buf[j], kinds[j], names[j]) for j in keep}
        finally:
            wb.close()
    return source, [names[j] for j in keep], [names[j] for j in range(len(names)) if kinds[j] is None]


class _exact_floats:
    """openpyxl writes numbers with '%.16g', which drops the 17th digit some doubles need (0.1 + 0.2 comes back as 0.3). The .xlsx format
    holds 17 digits, so for the duration of an export floats are written with repr(). If a future openpyxl is laid out differently
    the export stops instead of silently rounding."""

    def __enter__(self):
        try:
            import openpyxl.cell._writer as w
            self.w, self.old = w, w.safe_string
        except (ImportError, AttributeError):
            raise ConvertError("this openpyxl version cannot write exact floats; refusing to round values silently")
        old = self.old

        def exact(v):
            return repr(float(v)) if isinstance(v, float) and v == v and v not in (float("inf"), float("-inf")) else old(v)
        self.w.safe_string = exact
        return self

    def __exit__(self, *a):
        self.w.safe_string = self.old


FORMULA_START = ("=", "+", "-", "@", "\t", "\r")      # a spreadsheet program evaluates a cell that begins with one of these (OWASP: CSV injection)


def _escape_cell(s):
    return "'" + s if s[:1] in FORMULA_START and s else s


def _escape_arrow(arr, pa):
    """String array with a leading apostrophe on every value that a spreadsheet would read as a formula."""
    import pyarrow.compute as pc
    if not (pa.types.is_string(arr.type) or pa.types.is_large_string(arr.type)):
        return arr
    risky = pc.fill_null(pc.match_substring_regex(arr, r"^[=+\-@\t\r]"), False)
    return pc.if_else(risky, pc.binary_join_element_wise(pa.scalar("'", arr.type), arr, pa.scalar("", arr.type)), arr)


def _xlsx_cell(ws, x, escape):
    """A string that would be read as a formula is stored as a text cell, whatever it begins with."""
    if escape and isinstance(x, str) and x[:1] in FORMULA_START and x:
        from openpyxl.cell import WriteOnlyCell
        c = WriteOnlyCell(ws, value=x)
        c.data_type = "s"
        return c
    return x


def _to_xlsx(t, names, tmp, escape=False):
    """Writes a vcol table to an .xlsx file, refusing whatever Excel cannot hold exactly. With escape, text that Excel would evaluate as a formula is stored as text."""
    ox = _openpyxl()
    if len(names) > XLSX_MAX_COLS:
        raise ConvertError(f"Excel holds at most {XLSX_MAX_COLS} columns")
    if t.nrows > XLSX_MAX_ROWS:
        raise ConvertError(f"Excel holds at most {XLSX_MAX_ROWS:,} data rows; the file has {t.nrows:,}")
    with _exact_floats():                                        # rows are serialised as they are appended
        wb = ox.Workbook(write_only=True)
        ws = wb.create_sheet("data")
        ws.append([_xlsx_cell(ws, n, escape) for n in names])
        for lo in range(0, t.nrows, BATCH // 4):
            ids = np.arange(lo, min(t.nrows, lo + BATCH // 4), dtype=np.int64)
            cols = []
            for c in names:
                v = t.take(c, ids)
                if isinstance(v, np.ma.MaskedArray):
                    m, d = np.ma.getmaskarray(v), np.ma.getdata(v)
                else:
                    m, d = np.zeros(len(v), bool), v
                if d.dtype.kind in "iu" and len(d) and (int(d[~m].max(initial=0)) > EXACT_INT or int(d[~m].min(initial=0)) < -EXACT_INT):
                    raise ConvertError(f"column {c!r} has integers beyond 2^53, which Excel cannot hold exactly")
                if d.dtype == object:
                    if any(x is not None and len(x) > XLSX_MAX_CELL for x in d):
                        raise ConvertError(f"column {c!r} has a string longer than Excel's {XLSX_MAX_CELL}-character cell limit")
                    cols.append([None if x is None else x for x in d.tolist()])
                elif d.dtype.kind == "M":
                    unit = np.datetime_data(d.dtype)[0]
                    py = d.astype("datetime64[us]").astype(object) if unit != "D" else d.astype("datetime64[D]").astype(object)
                    cols.append([None if (x is None or (isinstance(x, float))) else x for x in py.tolist()])
                elif d.dtype.kind == "f":
                    cols.append([None if (mm or x != x or x in (float("inf"), float("-inf"))) else x for x, mm in zip(d.tolist(), m.tolist())])   # NaN / inf: empty cell
                else:
                    cols.append([None if mm else x for x, mm in zip(d.tolist(), m.tolist())])
            for row in zip(*cols):
                ws.append([_xlsx_cell(ws, x, escape) for x in row] if escape else list(row))
        wb.save(tmp)


def to_vcol(src, dst, fmt=None, skip_unsupported=False, level=None, profile="default", threads=None, force=False, raw_text=False, cluster_by=None):
    """Converts a Parquet / Arrow IPC / CSV / JSONL / Excel file into a .vcol file. Returns {rows, columns, skipped}."""
    fmt = format_of(src, fmt)
    pa = _arrow() if fmt != "xlsx" else None
    if fmt == "vcol":
        raise ConvertError("the input is already a .vcol file")
    if os.path.exists(dst) and not force:
        raise ConvertError(f"{dst} exists (use force to overwrite)")
    seen = {"rows": 0}
    if fmt == "xlsx":
        names, types, nrows = _xlsx_scan(src)
        kinds = _xlsx_kinds(names, types)
        inner, keep, skipped = _xlsx_source(src, names, kinds)
        if not keep:
            raise ConvertError("every column is empty")

        def source():
            seen["rows"] = 0
            for ch in inner():
                seen["rows"] += len(next(iter(ch.values())))
                yield ch
    else:
        schema, factory = _batches(src, fmt, pa)
        keep, skipped = _check_schema(schema, skip_unsupported, pa)
        if not keep:
            raise ConvertError("no supported columns")

        def source():
            seen["rows"] = 0
            for b in factory():
                if b.num_rows == 0:
                    continue
                seen["rows"] += b.num_rows
                yield {n: _column(b.column(n), pa) for n in keep}
    tmp = temp_path(dst, "tmp")
    small = profile == "small"
    kw = {} if level is None or small else {"final_level": level}
    try:
        vs.write_stream(source, tmp, profile="default" if small else profile, threads=threads or 0, raw_text=raw_text, cluster_by=cluster_by, **kw)
        os.replace(tmp, dst)
    except BaseException:
        if os.path.exists(tmp):
            os.remove(tmp)
        raise
    out = {"rows": seen["rows"], "columns": len(keep), "skipped": skipped}
    if small:                                  # the destination is complete; a convert call returns only when the level-19 pass is done too
        from . import table as vt
        out["compaction"] = vt.compact(dst, level=19 if level is None else level, threads=threads or None)
    return out


# ----------------------------------------------------------------------------- vcol -> arrow
def _arrow_array(v, pa):
    """Decoded column (ndarray / masked array / object array of str|None) -> pyarrow array."""
    if isinstance(v, np.ma.MaskedArray):
        return pa.array(np.ma.getdata(v), mask=np.ma.getmaskarray(v))
    if v.dtype == object:
        return pa.array(v.tolist(), type=pa.string())
    if v.dtype.kind == "M":
        unit = np.datetime_data(v.dtype)[0]
        if unit == "D":
            return pa.array(v, type=pa.date32())
        if unit in ("s", "ms", "us", "ns"):
            return pa.array(v, type=pa.timestamp(unit))
        raise ConvertError(f"datetime unit {unit!r} cannot be exported (use s, ms, us, ns or D)")
    return pa.array(v)


def _json_value(v):
    if hasattr(v, "isoformat"):
        return v.isoformat()
    if isinstance(v, float) and v != v or v in (float("inf"), float("-inf")):
        return None                                        # JSON has no NaN/Infinity: written as null
    return v


def _vcol_batches(t, pa, names, escape=False):
    n = t.nrows
    out_names = [_escape_cell(c) for c in names] if escape else names
    for lo in range(0, n, BATCH):
        ids = np.arange(lo, min(n, lo + BATCH), dtype=np.int64)
        arrays = [_arrow_array(t.take(c, ids), pa) for c in names]
        yield pa.record_batch([_escape_arrow(a, pa) for a in arrays] if escape else arrays, names=out_names)


def from_vcol(src, dst, fmt=None, columns=None, force=False, compression="zstd", escape_formulas=False):
    """Converts a .vcol file into Parquet / Arrow IPC / CSV / JSONL / Excel. Returns {rows, columns}.

    escape_formulas: for CSV and Excel output that will be opened in a spreadsheet program. Text (and column names) beginning with = + - @ tab or carriage return
    would be evaluated there as a formula (data theft, links): with this flag CSV cells get a leading apostrophe and Excel cells are stored as text. It is off by
    default because it changes the data: a CSV written with it no longer reads back to the same strings."""
    fmt = format_of(dst, fmt)
    pa = _arrow() if fmt != "xlsx" else None
    if fmt == "vcol":
        raise ConvertError("the output is already a .vcol file")
    if os.path.exists(dst) and not force:
        raise ConvertError(f"{dst} exists (use force to overwrite)")
    tmp = temp_path(dst, "tmp")
    try:
        with vt.Table(src) as t:
            names = columns or t.names
            for c in names:
                if c not in t.names:
                    raise ConvertError(f"no such column: {c}")
            if fmt == "xlsx":
                if t.nrows == 0:
                    raise ConvertError("the file has no rows")
                _to_xlsx(t, names, tmp, escape_formulas)
                os.replace(tmp, dst)
                return {"rows": t.nrows, "columns": len(names)}
            it = _vcol_batches(t, pa, names, escape_formulas and fmt == "csv")
            first = next(it, None)
            if first is None:
                raise ConvertError("the file has no rows")
            schema = first.schema
            if fmt == "parquet":
                import pyarrow.parquet as pq
                with pq.ParquetWriter(tmp, schema, compression=compression) as w:
                    w.write_batch(first)
                    for b in it:
                        w.write_batch(b)
            elif fmt == "arrow":
                import pyarrow.ipc as ipc
                with pa.OSFile(tmp, "wb") as sink, ipc.new_file(sink, schema, options=ipc.IpcWriteOptions(compression=compression if compression != "none" else None)) as w:
                    w.write_batch(first)                    # the sink is closed here, not when the writer is collected: Windows cannot rename an open file
                    for b in it:
                        w.write_batch(b)
            elif fmt == "csv":
                import pyarrow.csv as pcsv
                with pa.OSFile(tmp, "wb") as sink, pcsv.CSVWriter(sink, schema) as w:
                    w.write_batch(first)
                    for b in it:
                        w.write_batch(b)
            elif fmt == "jsonl":
                with open(tmp, "w", encoding="utf-8") as out:
                    for b in [first, *it]:
                        for row in b.to_pylist():
                            out.write(json.dumps({k: _json_value(v) for k, v in row.items()}, ensure_ascii=False) + "\n")
            else:
                raise ConvertError(f"cannot write {fmt}")
            rows = t.nrows
        os.replace(tmp, dst)
    except BaseException:
        if os.path.exists(tmp):
            os.remove(tmp)
        raise
    return {"rows": rows, "columns": len(names)}


def append_file(dst, src, fmt=None, skip_unsupported=False, level=None, profile="default", threads=None):
    """Appends the rows of a Parquet / Arrow IPC / CSV / JSONL file to the existing .vcol file `dst` (which is rewritten atomically)."""
    fmt = format_of(src, fmt)
    if fmt == "xlsx":
        names, types, _ = _xlsx_scan(src)
        source, keep, _ = _xlsx_source(src, names, _xlsx_kinds(names, types))
    else:
        pa = _arrow()
        schema, factory = _batches(src, fmt, pa)
        keep, _ = _check_schema(schema, skip_unsupported, pa)
        if not keep:
            raise ConvertError("no supported columns")

        def source():
            for b in factory():
                if b.num_rows:
                    yield {n: _column(b.column(n), pa) for n in keep}
    kw = {} if level is None else {"final_level": level}
    return vt.append_stream(dst, source, profile=profile, threads=threads or 0, **kw)


def convert(src, dst, **kw):
    sf, df = format_of(src, kw.pop("from_format", None)), format_of(dst, kw.pop("to_format", None))
    if df == "vcol":
        return to_vcol(src, dst, fmt=sf, **{k: v for k, v in kw.items() if k in ("skip_unsupported", "level", "profile", "threads", "force", "raw_text", "cluster_by")})
    if sf == "vcol":
        return from_vcol(src, dst, fmt=df, **{k: v for k, v in kw.items() if k in ("columns", "force", "compression", "escape_formulas")})
    raise ConvertError("one side must be a .vcol file")
