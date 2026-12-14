"""
Converters between VCL9 and Parquet, Arrow IPC (.arrow/.feather), CSV and JSON lines. Needs pyarrow.

    to_vcol(src, dst, ...)     Parquet / Arrow IPC / CSV / JSONL  ->  .vcol   (streams: memory depends on the chunk size, not the file)
    from_vcol(src, dst, ...)   .vcol  ->  Parquet / Arrow IPC / CSV / JSONL   (streams in batches)

Supported column types: integers, floats, booleans, strings, timestamps without a time zone (s, ms, us, ns), date32
(kept as a 'D' datetime) and dictionary-encoded columns of those. Anything else (decimal, list, struct, binary, time,
duration, time zones) is refused with the column name, or dropped with skip_unsupported=True. Nulls are kept as nulls;
a float NaN stays a NaN. The output is written to a temporary name and renamed when complete.
"""
import json
import os

import numpy as np

import vcol9_stream as vs
import vcol9_table as vt

BATCH = 1 << 18
FORMATS = {".vcol": "vcol", ".parquet": "parquet", ".pq": "parquet", ".arrow": "arrow", ".feather": "arrow", ".ipc": "arrow",
           ".csv": "csv", ".jsonl": "jsonl", ".ndjson": "jsonl", ".json": "jsonl"}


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
def _supported(t, pa):
    if pa.types.is_dictionary(t):
        return _supported(t.value_type, pa)
    if pa.types.is_timestamp(t):
        return t.tz is None
    return (pa.types.is_integer(t) or pa.types.is_floating(t) or pa.types.is_boolean(t) or pa.types.is_string(t)
            or pa.types.is_large_string(t) or pa.types.is_date32(t)) and not pa.types.is_float16(t)


def _column(col, pa):
    """pyarrow array -> what write_table takes: ndarray, masked array or list of str/None."""
    t = col.type
    if pa.types.is_dictionary(t):
        col, t = col.dictionary_decode(), t.value_type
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


def to_vcol(src, dst, fmt=None, skip_unsupported=False, level=None, profile="default", threads=None, force=False):
    """Converts a Parquet / Arrow IPC / CSV / JSONL file into a .vcol file. Returns {rows, columns, skipped}."""
    pa = _arrow()
    fmt = format_of(src, fmt)
    if fmt == "vcol":
        raise ConvertError("the input is already a .vcol file")
    if os.path.exists(dst) and not force:
        raise ConvertError(f"{dst} exists (use force to overwrite)")
    schema, factory = _batches(src, fmt, pa)
    keep, skipped = _check_schema(schema, skip_unsupported, pa)
    if not keep:
        raise ConvertError("no supported columns")
    seen = {"rows": 0}

    def source():
        seen["rows"] = 0
        for b in factory():
            if b.num_rows == 0:
                continue
            seen["rows"] += b.num_rows
            yield {n: _column(b.column(n), pa) for n in keep}
    tmp = f"{dst}.tmp{os.getpid()}"
    kw = {} if level is None else {"final_level": level}
    try:
        vs.write_stream(source, tmp, profile=profile, threads=threads or 0, **kw)
        os.replace(tmp, dst)
    except BaseException:
        if os.path.exists(tmp):
            os.remove(tmp)
        raise
    return {"rows": seen["rows"], "columns": len(keep), "skipped": skipped}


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


def _vcol_batches(t, pa, names):
    n = t.nrows
    for lo in range(0, n, BATCH):
        ids = np.arange(lo, min(n, lo + BATCH), dtype=np.int64)
        yield pa.record_batch([_arrow_array(t.take(c, ids), pa) for c in names], names=names)


def from_vcol(src, dst, fmt=None, columns=None, force=False, compression="zstd"):
    """Converts a .vcol file into Parquet / Arrow IPC / CSV / JSONL. Returns {rows, columns}."""
    pa = _arrow()
    fmt = format_of(dst, fmt)
    if fmt == "vcol":
        raise ConvertError("the output is already a .vcol file")
    if os.path.exists(dst) and not force:
        raise ConvertError(f"{dst} exists (use force to overwrite)")
    tmp = f"{dst}.tmp{os.getpid()}"
    try:
        with vt.Table(src) as t:
            names = columns or t.names
            for c in names:
                if c not in t.names:
                    raise ConvertError(f"no such column: {c}")
            it = _vcol_batches(t, pa, names)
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
                with ipc.new_file(tmp, schema, options=ipc.IpcWriteOptions(compression=compression if compression != "none" else None)) as w:
                    w.write_batch(first)
                    for b in it:
                        w.write_batch(b)
            elif fmt == "csv":
                import pyarrow.csv as pcsv
                with pcsv.CSVWriter(tmp, schema) as w:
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


def convert(src, dst, **kw):
    sf, df = format_of(src, kw.pop("from_format", None)), format_of(dst, kw.pop("to_format", None))
    if df == "vcol":
        return to_vcol(src, dst, fmt=sf, **{k: v for k, v in kw.items() if k in ("skip_unsupported", "level", "profile", "threads", "force")})
    if sf == "vcol":
        return from_vcol(src, dst, fmt=df, **{k: v for k, v in kw.items() if k in ("columns", "force", "compression")})
    raise ConvertError("one side must be a .vcol file")
