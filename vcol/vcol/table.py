"""
VCL9 table layer: logical columns on top of the numeric core in core.py.

  text        sorted string table (extension blob) + integer ids          -> object array of str
  nulls       hidden u1 validity column  "\\x00valid:<name>"               -> numpy masked array / None in text
  datetime64  int64 in the column's unit (NaT is the int64 minimum)        -> datetime64[unit]
  scaled f8   int64 m with value == m / 10**k, only when bit-exact         -> float64
  bool        u1                                                           -> bool
  row order   optional clustering by one column; hidden u4 "\\x00perm"      -> every result is in original row numbers
"""

import decimal
import math
import os
import struct

import numpy as np

from . import core, hist
from .core import LayoutError
from ._files import temp_path

K_PLAIN, K_TEXT, K_DATETIME, K_SCALED, K_BOOL, K_PERM = 0, 1, 2, 3, 4, 5
UNITS = ["Y", "M", "W", "D", "h", "m", "s", "ms", "us", "ns"]
VALID, PERM, MERGE = "\x00valid:", "\x00perm", "\x00merge:"
MAX_SCALE = 6


def _is_text(a):
    return a.dtype.kind in "US" or (a.dtype == object and any(isinstance(x, str) for x in a[:1000]))


def _split_nulls(vals):
    """-> (ndarray without Nones, valid mask or None)."""
    if isinstance(vals, np.ma.MaskedArray):
        valid = ~np.ma.getmaskarray(vals)
        return np.ma.getdata(vals), (valid if not valid.all() else None)
    a = np.asarray(vals, dtype=object) if isinstance(vals, (list, tuple)) else np.asarray(vals)
    if a.dtype == object:
        valid = np.not_equal(a, None)
        if not valid.all():
            first = a[valid][0] if valid.any() else None
            fill = "" if isinstance(first, str) else (False if isinstance(first, (bool, np.bool_)) else 0)
            a = np.where(valid, a, fill).astype(object)
            return a, valid
    return a, None


def _typed(a):
    if a.dtype == object:
        if len(a) and set(map(type, a)) == {str}:
            return a
        try:
            return np.array(a.tolist())
        except Exception as e:
            raise LayoutError(f"unsupported object column: {e}")
    return a


def _ffill(a, valid):
    """Replace invalid slots with the previous valid value so deltas and zone maps stay small."""
    idx = np.where(valid, np.arange(len(a)), 0)
    np.maximum.accumulate(idx, out=idx)
    out = a[idx]
    if not valid[0]:
        first = np.flatnonzero(valid)
        out[:first[0] if len(first) else len(a)] = a[first[0]] if len(first) else a[0]
    return out


def _try_scaled(a):
    """Largest-benefit exact decimal scale for a float64 column, or None."""
    if a.dtype != np.float64 or not np.isfinite(a).all() or len(a) == 0:
        return None
    for k in range(MAX_SCALE + 1):
        m = np.rint(a * 10.0 ** k)
        if np.abs(m).max() >= 2.0 ** 52:
            return None
        mi = m.astype(np.int64)
        if np.array_equal((mi / 10.0 ** k).view(np.uint64), a.view(np.uint64)):
            return k, mi
    return None


def _smaller(a, b, level):
    n = min(len(a), 100_000)
    sa = core.size_of(core._best_stream(a[:n], core.kinds_for(a[:n], True, True, 0, False), level)[1])
    b = b[:n]
    bits = max(1, int(b.max() - b.min()).bit_length()) if b.dtype.kind in "iu" else 0
    sb = core.size_of(core._best_stream(b, core.kinds_for(b, True, True, bits, False), level)[1])
    return sb < sa


def _decimals(data, scale, valid=None):
    """Object array of decimal.Decimal from int64 unscaled values (None where invalid)."""
    import decimal
    q = decimal.Decimal(1).scaleb(-scale)
    out = np.empty(len(data), dtype=object)
    vals = data.tolist()
    for i, v in enumerate(vals):
        out[i] = decimal.Decimal(v).scaleb(-scale) if scale else decimal.Decimal(v)
    if valid is not None:
        out[~valid] = None
    return out


VIRTUAL_OPS = {"year": 1, "month": 2, "day": 3, "hour": 4, "weekday": 5, "bucket": 6, "length": 7, "bytes": 8}


def _xforms(virtual):
    """{name: ("year" | "month" | "day" | "hour" | "weekday", source)} or {name: ("bucket", source, step)} -> [(name, op code, source, param)] for the writer.
    A list of such tuples (as Table.transforms returns it) passes through."""
    if not virtual:
        return None
    out = []
    items = virtual.items() if isinstance(virtual, dict) else [(x[0], x[1:]) for x in virtual]
    for name, spec in items:
        op, src = spec[0], spec[1]
        op = VIRTUAL_OPS.get(op) if isinstance(op, str) else op
        if op not in VIRTUAL_OPS.values() or not isinstance(src, str) or not isinstance(name, str):
            raise ValueError(f"bad virtual column {name!r}: use (\"year\" | \"month\" | \"day\" | \"hour\" | \"weekday\", source) or (\"bucket\", source, step) or (\"length\" | \"bytes\", text source)")
        if isinstance(spec[0], str) and len(spec) > 2 and spec[0] != "bucket":
            raise ValueError(f"bad virtual column {name!r}: only a bucket has a step")
        out.append((name, op, src, int(spec[2]) if len(spec) > 2 else 0))
    return out


MERGE_KINDS = "tbidmf"
MAX_FLOAT_SCALE = 9
_NAT = int(np.iinfo(np.int64).min)


def _float_scale(a):
    """Smallest number of decimal places (0..9) at which every value of the float64 array `a` is an exact decimal (the nearest double to some n / 10^k), or None."""
    if not len(a):
        return 0
    if not np.isfinite(a).all():
        return None
    for k in range(MAX_FLOAT_SCALE + 1):
        p = 10.0 ** k
        m = np.rint(a * p)
        if float(np.abs(m).max()) < 2.0 ** 52 and np.array_equal(m / p, a):
            return k
    return None


def _merge_classify(n, v):
    """(kind, values, valid, scale) of a column that may be merged (SPEC section 17). kind: "t" text, "b" bool, "i" integer (not u8: its values may not fit a
    signed key), "d" datetime (ticks; NaT is a null), "m" decimal (unscaled int64 with `scale` places), "f" float64 whose values are exact decimals (`scale` = the
    least number of places that makes them so), or None for a column that is all null. valid: bool array, None when there is no null. Values under a null are
    fillers."""
    valid = None
    dscale = None
    if isinstance(v, np.ma.MaskedArray):
        m = np.ma.getmaskarray(v)
        dscale = getattr(v, "_vcol_scale", None)
        if m.any():
            valid = ~m
        v = np.ma.getdata(v)
    a = v if isinstance(v, np.ndarray) else np.asarray(v)
    if isinstance(a, core.DecimalColumn) or dscale is not None:
        return "m", np.asarray(a).astype(np.int64), valid, int(dscale if dscale is not None else a._vcol_scale)
    if a.dtype == object:
        items = a.tolist()
        isnull = np.fromiter((x is None for x in items), bool, len(items))
        if isnull.any():
            valid = ~isnull if valid is None else valid & ~isnull
        nn = [x for x in items if x is not None]
        if not nn:
            return None, a, valid if valid is not None else np.zeros(len(items), bool), None
        import decimal
        if all(isinstance(x, str) for x in nn):
            a = np.array(["" if x is None else x for x in items], dtype=object)
        elif all(isinstance(x, (bool, np.bool_)) for x in nn):
            a = np.array([False if x is None else bool(x) for x in items], bool)
        elif all(isinstance(x, (int, np.integer)) and not isinstance(x, (bool, np.bool_)) for x in nn):
            try:
                a = np.array([0 if x is None else int(x) for x in items], np.int64)
            except OverflowError:
                raise ValueError(f"column {n!r} has integers that do not fit eight bytes")
        elif any(isinstance(x, decimal.Decimal) for x in nn) and all(isinstance(x, (decimal.Decimal, int)) and not isinstance(x, bool) for x in nn):
            d = core.decimal_column(np.array(nn, dtype=object))
            full = np.zeros(len(items), np.int64)
            full[valid if valid is not None else slice(None)] = np.asarray(d).astype(np.int64)
            return "m", full, valid, int(d._vcol_scale)
        elif all(isinstance(x, (float, np.floating)) for x in nn):
            a = np.array([0.0 if x is None else float(x) for x in items], np.float64)
        else:
            raise ValueError(f"column {n!r} cannot be merged (text, bool, integer, datetime, decimal and exact-decimal float columns)")
    k = a.dtype.kind
    if k == "O" or k == "U":
        return "t", a.astype(object) if k == "U" else a, valid, None
    if k == "b":
        return "b", a, valid, None
    if k in "iu":
        if a.dtype == np.dtype("u8"):
            raise ValueError(f"column {n!r}: a uint64 column cannot be merged (its values may not fit a signed key)")
        return "i", a, valid, None
    if k == "M":
        if np.datetime_data(a.dtype)[0] not in UNITS:
            raise ValueError(f"column {n!r}: datetime unit {np.datetime_data(a.dtype)[0]!r} is not supported")
        t = a.view("i8")
        nat = t == _NAT
        if nat.any():
            valid = ~nat if valid is None else valid & ~nat
        return "d", t, valid, None
    if k == "f" and a.dtype == np.dtype("f8"):
        sc = _float_scale(a[valid] if valid is not None else a)
        if sc is None:
            raise ValueError(f"column {n!r} cannot be merged: its values are not exact decimals of at most {MAX_FLOAT_SCALE} places (NaN and infinity are not allowed)")
        return "f", a, valid, sc
    raise ValueError(f"column {n!r} cannot be merged (text, bool, integer, datetime, decimal and exact-decimal float columns)")


def _merge_spec_entry(name, kind, mn, radix, nullable, scale):
    """The JSON element of one component: [column, kind, minimum, radix], with the null flag when the component is nullable, and the flag and the decimal
    places for decimal and float components."""
    e = [name, kind, mn, radix]
    if kind in "mf":
        e += [1 if nullable else 0, scale]
    elif nullable:
        e += [1]
    return e


def _merge_keys(cols, groups):
    """Hidden merged-key columns (SPEC section 17): for each group of columns, one u8 column holding the mixed-radix key of the group's components, so a condition
    on every column of the group is one equality on one column. The column's name records the components. Returns {hidden name: keys}."""
    from .stream import _merged
    ch = next(iter(_merged(lambda: iter([cols]), [list(g) for g in groups])()))
    return {k: v for k, v in ch.items() if k.startswith(MERGE)}


def write_table(columns, path, level=None, profile="default", allow=("bss", "delta", "bits"), final_level=None, cluster_by=None,
                threads=None, raw_text=False, virtual=None, merge=None):
    """columns: dict name -> list / ndarray / masked array. Returns a summary dict. Everything happens in C (see stream.py).
    profile: "default", "zero", or "small" (written at the default level and returned at once; a background compaction at `level`, default 19, replaces the file
    when it finishes, if smaller: summary["compaction"] is its Future, and the file must not be appended to before it is done).
    cluster_by: sort rows by this column and store the permutation (results stay in original row numbers).
    raw_text: store the string tables of text columns uncompressed (the profile "zero" does this too): bigger file, no decompression when reading.
    virtual: computed columns recorded in the file (format revision 2), evaluated when read and never stored: {"year": ("year", "ts"), "day": ("bucket", "id", 1000)}.
    A datetime column gives "year", "month", "day", "hour", "weekday" (Monday = 0); an integer column gives "bucket" (floor(value / step)). Conditions on "year" and
    "bucket" become ranges on the source column, so blocks are skipped by the zone maps as for any stored column.
    merge: groups of columns that are queried together, [["country", "city"]]: each group adds a hidden key column (SPEC section 17) so that a condition on all
    its columns is one equality, answered from the value counts without reading a block when the keys are a dictionary. Text, bool and integer columns without nulls."""
    from . import fast, stream as vs
    if not fast.writer_available():
        raise LayoutError("writing needs the C extension (vcol._vcolc) and libzstd")
    cols = {k: (np.asarray(v, dtype=object) if isinstance(v, (list, tuple)) else v) for k, v in columns.items()}
    if merge:
        cols.update(_merge_keys(cols, merge))
    if profile not in vs.PROFILES:
        raise ValueError(f"profile must be one of {', '.join(vs.PROFILES)}")
    small = profile == "small"
    if small:                                  # written fast now, re-encoded at level 19 by a background compaction (summary["compaction"] is its Future)
        profile, small_level, level = "default", (19 if level is None else level), None
    zero = profile == "zero"
    lvl = None if zero else (core.LEVEL if level is None else level)
    store = lvl if final_level is None or lvl is None else final_level
    out = vs._write_c(None, path, lvl, store, allow, zero, threads, raw_text or zero, columns=cols, cluster_by=cluster_by, transforms=_xforms(virtual))
    if small:
        out["compaction"] = vs._compact_later(path, small_level, allow, threads)
    return out


APPEND_BATCH = 1 << 18


def _first_row_types(t):
    """{name: (kind, dtype or None, masked)} of an open Table, taken from its first row."""
    out = {}
    for n in t.names:
        v = t.take(n, np.array([0], dtype=np.int64))
        if t._rec(n)[1]["kind"] == core.K_DECIMAL:
            out[n] = ("decimal", None, True)
            continue
        out[n] = ("text" if v.dtype == object else "num", None if v.dtype == object else v.dtype, isinstance(v, np.ma.MaskedArray))
    return out


def _conform(chunk, types, names):
    """Reorders and casts one chunk of new rows to the column types of the existing file; refuses anything that would change a type."""
    if set(chunk) != set(names):
        missing, extra = sorted(set(names) - set(chunk)), sorted(set(chunk) - set(names))
        raise LayoutError("appended columns differ from the file" + (f"; missing {missing}" if missing else "") + (f"; unexpected {extra}" if extra else ""))
    out = {}
    for n in names:
        v = chunk[n]
        a = np.asarray(v, dtype=object) if isinstance(v, (list, tuple)) else v
        kind, dt, _ = types[n]
        if kind == "decimal":
            import decimal
            if a.dtype != object or not all(x is None or (isinstance(x, (decimal.Decimal, int)) and not isinstance(x, bool)) for x in a):
                raise LayoutError(f"{n}: appended values must be decimal.Decimal (or int) for a decimal column")
            out[n] = a
            continue
        is_text = a.dtype.kind in "USO" and (a.dtype != object or _is_text(a) or len(a) == 0 or all(x is None for x in a[:1000]))
        if (kind == "text") != is_text:
            raise LayoutError(f"{n}: appended values are {'text' if is_text else 'not text'} but the column is {'text' if kind == 'text' else 'numeric'}")
        if kind == "num" and a.dtype != dt:
            if a.dtype.kind == "M" or dt.kind == "M" or not np.can_cast(a.dtype, dt, "safe") or (a.dtype.kind in "iu" and dt.kind == "f"):
                raise LayoutError(f"{n}: appended values are {a.dtype} but the column is {dt}")
            a = a.astype(dt)
        out[n] = a
    return out


def _rewrite(path, new_source, tmp, level, profile, allow, final_level, threads, raw_text=False):
    """Writes the rows of `path` followed by the rows of `new_source` to `tmp`. Returns (rows_before, rows_added)."""
    from . import stream as vs
    if profile == "small":
        raise ValueError('profile "small" is for new files: append at the default profile and call compact() afterwards')
    added = {"n": 0}
    with Table(path) as t:
        names, before = list(t.names), t.nrows
        types = _first_row_types(t)
        if t.perm_col is not None:                              # held in memory: clustering needs a global sort
            return _rewrite_clustered(t, names, before, types, new_source, tmp, level, profile, allow, final_level, threads, raw_text)

        def source():
            added["n"] = 0
            for lo in range(0, before, APPEND_BATCH):
                ids = np.arange(lo, min(before, lo + APPEND_BATCH), dtype=np.int64)
                yield {n: t.take(n, ids) for n in names}
            for ch in new_source():
                ch = _conform(ch, types, names)
                added["n"] += len(ch[names[0]])
                yield ch
        try:
            vs.write_stream(source, tmp, level=level, profile=profile, allow=allow, final_level=final_level, threads=threads, raw_text=raw_text, transforms=_xforms(t.transforms),
                            merge=[[c[0] for c in comps] for comps in t.merges.values()] or None)      # merged keys are rebuilt over the old and the new rows
        except BaseException:
            if os.path.exists(tmp):
                os.remove(tmp)
            raise
    return before, added["n"]


CLUSTER_MEMORY = 256 << 20          # a clustered file whose columns fit in this many bytes is rewritten in memory; a larger one is streamed (spilled to disk by the C writer)
CLUSTER_BATCH_BYTES = 256 << 20    # memory for one batch of old rows while streaming


def _rewrite_clustered(t, names, before, types, new_source, tmp, level, profile, allow, final_level, threads, raw_text):
    """A clustered file is rewritten with the same clustering key (the file records it), the old rows first and the new rows after them, then sorted again.
    Small tables are held in memory for that. A table above CLUSTER_MEMORY bytes is streamed: the old rows are read in their original order in batches (a
    batch of ORIGINAL row numbers is scattered over the clustered file, so batches are large and few) and the C writer spills and sorts on disk."""
    key = t.cluster_key
    if key is None and t.perm_col is not None:
        raise LayoutError("this clustered file does not record its key (written by an older version); rewrite it with write_table and cluster_by")
    isz = sum(t.r.parts[t.r.idx[n]].dtype.itemsize if n in t.r.idx else 8 for n in names)
    if before * isz > CLUSTER_MEMORY:
        return _rewrite_clustered_stream(t, names, before, types, key, new_source, tmp, level, profile, allow, final_level, threads, raw_text, isz)
    parts = {n: [t.column(n)] for n in names}
    added = 0
    for ch in new_source():
        ch = _conform(ch, types, names)
        added += len(ch[names[0]])
        for n in names:
            parts[n].append(ch[n])
    cols = {}
    for n in names:
        ps = parts[n]
        if any(isinstance(x, np.ma.MaskedArray) for x in ps):
            cols[n] = np.ma.concatenate([np.ma.asarray(x) for x in ps])
        else:
            cols[n] = np.concatenate([np.asarray(x) for x in ps]) if len(ps) > 1 else ps[0]
    write_table(cols, tmp, level=level, profile=profile, allow=allow, final_level=final_level, cluster_by=key, threads=threads, raw_text=raw_text, virtual=t.transforms,
                merge=[[c[0] for c in comps] for comps in t.merges.values()] or None)
    return before, added


def _rewrite_clustered_stream(t, names, before, types, key, new_source, tmp, level, profile, allow, final_level, threads, raw_text, isz):
    from . import stream as vs
    added = {"n": 0}
    batch = max(APPEND_BATCH, CLUSTER_BATCH_BYTES // max(isz, 1))

    def source():
        added["n"] = 0
        for lo in range(0, before, batch):
            ids = np.arange(lo, min(before, lo + batch), dtype=np.int64)
            yield {n: t.take(n, ids) for n in names}
        for ch in new_source():
            ch = _conform(ch, types, names)
            added["n"] += len(ch[names[0]])
            yield ch
    try:
        vs.write_stream(source, tmp, level=level, profile=profile, allow=allow, final_level=final_level, threads=threads, raw_text=raw_text, transforms=_xforms(t.transforms),
                        merge=[[c[0] for c in comps] for comps in t.merges.values()] or None, cluster_by=key)
    except BaseException:
        if os.path.exists(tmp):
            os.remove(tmp)
        raise
    return before, added["n"]


def append_stream(path, new_source, level=None, profile="default", allow=("bss", "delta", "bits"), final_level=None, threads=None, raw_text=False):
    """Appends rows to an existing file. `new_source` is a function returning an iterator of dicts {column: values} (it is called twice or more).
    The file is rewritten (the header holds every column's block table, so rows cannot be added in place): the old rows are decoded in batches
    and written together with the new ones to a temporary file that replaces `path` only when complete. A clustered file (cluster_by) is
    rewritten with the same key, with the whole table held in memory (older files that do not record their key are refused). Returns {rows_before, rows_added, rows}."""
    tmp = temp_path(path, "append")
    before, added = _rewrite(path, new_source, tmp, level, profile, allow, final_level, threads, raw_text)
    os.replace(tmp, path)
    return {"rows_before": before, "rows_added": added, "rows": before + added}


def compact(path, level=19, profile="default", allow=("bss", "delta", "bits"), threads=None):  # a container is rewritten as one plain file whatever its size
    """Re-encodes a file at a higher compression level (the slow part of the 'small' profile, moved off the write path):
    write fast now, compact later. The new file is written next to the old one, fully verified, and replaces it only if it is smaller;
    otherwise the old file is kept. Same rows, same values; a clustered file keeps its key (the whole table is held in memory while it is rewritten). Returns {bytes_before, bytes_after, replaced}.
    On Windows the replace fails while another process has the file open."""
    tmp = temp_path(path, "compact")
    before = os.path.getsize(path)
    from . import container
    was_container = container.is_container(path)
    _rewrite(path, lambda: iter(()), tmp, level, profile, allow, None, threads)
    try:
        with Table(tmp) as t:
            t.verify()
        after = os.path.getsize(tmp)
        if after >= before and not was_container:
            os.remove(tmp)
            return {"bytes_before": before, "bytes_after": before, "replaced": False}
        os.replace(tmp, path)
    except BaseException:
        if os.path.exists(tmp):
            os.remove(tmp)
        raise
    return {"bytes_before": before, "bytes_after": after, "replaced": True}


def compact_async(path, **kw):
    """Runs compact() on a background thread (the encoder and zstd release the GIL). Returns a concurrent.futures.Future."""
    from concurrent.futures import ThreadPoolExecutor
    ex = ThreadPoolExecutor(1)
    fut = ex.submit(compact, path, **kw)
    ex.shutdown(wait=False)
    return fut


def append_table(path, columns, **kw):
    """Appends the rows of `columns` (dict name -> list / ndarray / masked array) to an existing file. See append_stream."""
    cols = {k: (np.asarray(v, dtype=object) if isinstance(v, (list, tuple)) else v) for k, v in columns.items()}
    return append_stream(path, lambda: iter([cols]), **kw)


class Table:
    def __new__(cls, path=None, *args, **kw):
        if cls is Table and path is not None and kw.get("_range") is None:       # a container (SPEC section 15) opens as a ContainerTable
            from . import container
            try:
                if container.is_container(path):
                    return object.__new__(ContainerTable)
            except OSError:
                pass
        return object.__new__(cls)

    def __init__(self, path, crc=True, backend="auto", warm=False, _range=None):
        """warm=True: the first stage (see warm()) runs before the constructor returns; warm="background": it runs on a thread, names / nrows / dtypes are
        available at once and the first call that reads data waits for it."""
        """backend: "c" (C reader, parallel decode), "python" (reference reader), "auto" (C when it can be loaded)."""
        from . import container
        with container.read_lock(None if _range else path):        # an appender holds the exclusive lock until its trailer is written
            if _range is None and type(self) is Table and container.is_container(path):      # the first append turned the file into a container while we waited
                self.__class__ = ContainerTable
                ContainerTable._open_locked(self, path, crc, backend)
                return
            self._open(path, crc, backend, warm, _range)

    def _open(self, path, crc, backend, warm, _range):
        self.r = None
        if backend in ("auto", "c"):
            try:
                from . import fast
                self.r = fast.CoreC(path, crc=crc, offset=_range[0], length=_range[1]) if _range else fast.CoreC(path, crc=crc)
            except fast.Unavailable:
                if backend == "c":
                    raise
        if self.r is None:
            self.r = core.Reader(path, crc=crc, offset=_range[0], length=_range[1]) if _range else core.Reader(path, crc=crc)
        try:
            self._init()
            self._warm_thread = self._warm_error = None
            if warm == "background":
                import threading
                self._warm_thread = threading.Thread(target=self._warm_run, daemon=True)
                self._warm_thread.start()
            elif warm:
                self.warm()
        except Exception:
            self.r.close()
            raise

    def _init(self):
        r = self.r
        self.nrows = r.nrows
        self.names = [x for x in r.names if x[0] != "\x00"]
        self.perm_col = None
        self.merges = self._parse_merges(r)
        self._strs, self._text, self._perm, self._inv = {}, {}, None, None
        self.transforms = [tuple(x) for x in getattr(r, "transforms", ())]          # virtual columns (format revision 2): (name, op, source column, step)
        self.virtual = {}
        for name, op, src, pm in self.transforms:
            sk = r.ext.get(r.idx[src], {}).get("kind", K_PLAIN)
            if op >= VIRTUAL_OPS["length"]:
                if sk != K_TEXT:
                    raise LayoutError("a virtual column reads a column of the wrong kind")
            elif op == VIRTUAL_OPS["bucket"]:
                if sk != K_PLAIN or r.parts[r.idx[src]].dtype.kind not in "iu" or r.parts[r.idx[src]].dtype == np.dtype("u8"):
                    raise LayoutError("a virtual column reads a column of the wrong kind")
            elif sk != K_DATETIME:
                raise LayoutError("a virtual column reads a column of the wrong kind")
            self.virtual[name] = (op, src, pm)
        for ci, e in r.ext.items():
            k = e["kind"]
            if k not in (K_TEXT, K_DATETIME, K_SCALED, K_BOOL, K_PERM, K_PLAIN, core.K_DECIMAL):
                raise LayoutError("unknown column kind")
            if k == K_PERM:
                if r.names[ci] != PERM or r.parts[ci].dtype != np.dtype("u4") or r.parts[ci].pack == core.P_CONST and self.nrows > 1:
                    raise LayoutError("bad row permutation column")
                self.perm_col = ci
            if k == K_DATETIME and (not 0 <= e["param"] < len(UNITS) or r.parts[ci].dtype != np.dtype("i8")):
                raise LayoutError("bad datetime column")
            if k == K_SCALED and (not 0 <= e["param"] <= MAX_SCALE or r.parts[ci].dtype != np.dtype("i8")):
                raise LayoutError("bad scaled column")
            if k == K_TEXT and r.parts[ci].dtype.kind != "u":
                raise LayoutError("bad text column")
            v = e["valid"]
            if v != core.NO_COL and (r.names[v] != VALID + r.names[ci] or r.parts[v].dtype != np.dtype("u1")):
                raise LayoutError("bad validity column")

    @staticmethod
    def _parse_merges(r):
        """{hidden name: [(column, kind, minimum, radix, nullable, scale), ...]} of the merged-key columns (SPEC section 17); every check a reader needs before it
        trusts the name."""
        import json
        out = {}
        for ci, name in enumerate(r.names):
            if not name.startswith(MERGE):
                continue
            try:
                spec = json.loads(name[len(MERGE):])
                comps = []
                for c in spec:
                    kind = str(c[1])
                    if kind not in MERGE_KINDS or not 4 <= len(c) <= 6 or len(c) > 4 and c[4] not in (0, 1) or (kind in "mf") != (len(c) == 6) or kind not in "mf" and len(c) == 6:
                        raise ValueError
                    comps.append((str(c[0]), kind, int(c[2]), int(c[3]), bool(c[4]) if len(c) > 4 else False, int(c[5]) if len(c) > 5 else 0))
            except (ValueError, TypeError, IndexError):
                raise LayoutError("bad merged-key column name")
            total = 1
            if len(comps) < 2 or len({c[0] for c in comps}) != len(comps) or r.parts[ci].dtype != np.dtype("u8") or ci in r.ext:
                raise LayoutError("bad merged-key column")
            for n, kind, mn, radix, null, scale in comps:
                j = r.idx.get(n)
                e = r.ext.get(j, dict(kind=K_PLAIN, valid=core.NO_COL, param=0)) if j is not None else None
                if e is None or n[0] == "\x00" or radix < 1 or (kind in "tb" and mn != 0) or total * radix >= 1 << 63:
                    raise LayoutError("bad merged-key column")
                ck, dt = e["kind"], r.parts[j].dtype
                ok = {"t": ck == K_TEXT, "b": ck == K_BOOL and radix == 2 + null, "i": ck == K_PLAIN and dt.kind in "iu" and dt != np.dtype("u8"), "d": ck == K_DATETIME,
                      "m": ck == core.K_DECIMAL and e["param"] == scale, "f": (ck == K_PLAIN and dt == np.dtype("f8") or ck == K_SCALED) and 0 <= scale <= MAX_FLOAT_SCALE}[kind]
                has_valid = e["valid"] != core.NO_COL
                if not ok or (kind != "d" and has_valid != null) or (kind == "d" and has_valid):
                    raise LayoutError("bad merged-key column")
                total *= radix
            out[name] = comps
        return out

    def _merge_code(self, n, kind, mn, radix, null, scale, v):
        """The code of the value `v` of component `n`: an int, None when no row can hold the value, or False when this component's condition cannot be turned into a
        code (the group is then left alone)."""
        import decimal
        if v is None:
            return 0 if null else False
        shift = 1 if null else 0
        if kind == "t":
            t = self._translate(n, v)
            if t is None or n not in t:
                return None
            base = int(t[n])
        elif kind == "b":
            if not isinstance(v, (bool, np.bool_, int)) or v not in (0, 1):
                return None
            base = int(v)
        elif kind == "i":
            if isinstance(v, (bool, np.bool_)) or not isinstance(v, (int, np.integer)):
                return False
            base = int(v) - mn
        elif kind == "d":
            try:
                t = np.datetime64(v, UNITS[self._rec(n)[1]["param"]])
            except (ValueError, TypeError):
                return False
            if np.isnat(t):
                return 0 if null else None
            base = int(t.astype("i8")) - mn
        elif kind == "m":
            try:
                d = v if isinstance(v, decimal.Decimal) else decimal.Decimal(str(v)) if isinstance(v, float) else decimal.Decimal(v)
            except (decimal.InvalidOperation, TypeError, ValueError):
                return False
            u = d.scaleb(scale)
            if not u.is_finite() or u != u.to_integral_value():
                return None
            base = int(u) - mn
        else:                                                    # "f": the value must be the nearest double to n / 10^scale
            if isinstance(v, (bool, np.bool_)) or not isinstance(v, (int, float, np.integer, np.floating)):
                return False
            x, p = float(v), 10.0 ** scale
            m = float(np.rint(x * p)) if np.isfinite(x) else float("nan")
            if not np.isfinite(m) or abs(m) >= 2.0 ** 52 or m / p != x:
                return None
            base = int(m) - mn
        return base + shift if 0 <= base < radix - shift else None

    def _merge_rewrite(self, preds):
        """Conditions on every column of a merged group become one equality on its key column. -> (conditions, True when no row can match)."""
        if not self.merges:
            return preds, False
        preds = dict(preds)
        for mname, comps in self.merges.items():
            if not all(c[0] in preds for c in comps):
                continue
            vals = [preds[c[0]] for c in comps]
            if any(isinstance(v, core.Range) for v in vals):
                continue
            key, ok = 0, True
            for (n, kind, mn, radix, null, scale), v in zip(comps, vals):
                code = self._merge_code(n, kind, mn, radix, null, scale, v)
                if code is None:
                    return preds, True
                if code is False:
                    ok = False
                    break
                key = key * radix + code
            if ok:
                for c in comps:
                    del preds[c[0]]
                preds[mname] = key
        return preds, False

    def _component_codes(self, n, kind, mn, radix, null, scale):
        """int64 codes of component `n` in the stored row order, recomputed from the column (what verify compares the key column with)."""
        i, e = self._rec(n)
        r = self.r
        bad = LayoutError("a merged-key component is outside its range")
        valid = self._valid(e)
        if kind == "d":
            base = np.asarray(r.column(n)).astype(np.int64)
            valid = base != _NAT
            if not null and not valid.all():
                raise bad
        elif kind == "f":
            raw = np.asarray(r.column(n))
            x = raw / 10.0 ** e["param"] if e["kind"] == K_SCALED else raw.astype(np.float64)
            p = 10.0 ** scale
            xv = x[valid] if valid is not None else x
            m = np.rint(xv * p)
            if len(xv) and (not np.isfinite(xv).all() or float(np.abs(m).max()) >= 2.0 ** 52 or not np.array_equal(m / p, xv)):
                raise bad
            base = np.zeros(len(x), np.int64)
            base[valid if valid is not None else slice(None)] = m.astype(np.int64) - mn
            mn = 0
        else:
            base = np.asarray(r.column(n)).astype(np.int64)
        if kind in "tb":
            mn = 0
        if kind != "f":
            base = base - mn
        shift = 1 if null else 0
        bv = base[valid] if valid is not None else base
        if len(bv) and (int(bv.min()) < 0 or int(bv.max()) >= radix - shift):
            raise bad
        if kind == "t" and null and int(e["count"]) + 1 != radix:
            raise bad
        if valid is None:
            return base + shift
        out = np.zeros(len(base), np.int64)
        out[valid] = bv + shift
        return out

    def _verify_merges(self):
        for mname, comps in self.merges.items():
            key = None
            for n, kind, mn, radix, null, scale in comps:
                a = self._component_codes(n, kind, mn, radix, null, scale)
                key = a if key is None else key * radix + a
            if not np.array_equal(np.asarray(self.r.column(mname)).astype(np.uint64), key.astype(np.uint64)):
                raise LayoutError("a merged-key column does not match its components")

    def _warm_run(self):
        try:
            self.warm()
        except Exception as e:                       # reported by the first call that waits for it
            self._warm_error = e

    def _wait(self):
        """Data calls come here first: when a background warm-up is running they wait for it (it uses the file's buffers)."""
        t = getattr(self, "_warm_thread", None)
        if t is not None:
            t.join()
            self._warm_thread = None
            if self._warm_error is not None:
                e, self._warm_error = self._warm_error, None
                raise e

    def warm(self):
        """The slow first stage: every block is checked once (CRC), dictionaries and string tables are decoded, the row permutation is verified and the file
        is read into the page cache. Later reads find all of it cached. -> what was loaded (C backend only; the Python reader returns None)."""
        if not getattr(self.r, "native", False):
            return None
        return self.r.f.warm()

    def close(self):
        t = getattr(self, "_warm_thread", None)
        if t is not None:
            t.join()
            self._warm_thread = None
        self.r.close()

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()

    def _rec(self, name):
        if name not in self.r.idx or name[0] == "\x00":
            raise KeyError(name)
        i = self.r.idx[name]
        return i, self.r.ext.get(i, dict(kind=K_PLAIN, param=0, valid=core.NO_COL))

    def strings(self, i):
        """(offsets, body bytes, count) of a text column. The C reader has verified (and caches) the table; the Python reader checks it here."""
        self._wait()
        if getattr(self.r, "native", False) and i not in self._strs:
            offs, body, cnt = self.r.f.strings(i)
            self._strs[i] = (offs, body, cnt)
        if i not in self._strs:
            e = self.r.ext[i]
            cnt = e["count"]
            c_side = hasattr(self.r, "text_table")
            raw = self.r.text_table(i) if c_side else self.r.blob(e)
            if len(raw) < 4 * (cnt + 1):
                raise LayoutError("string table too short")
            offs = np.frombuffer(raw, "<u4", cnt + 1).copy()    # never keep a view into memory the C reader owns
            body = bytes(raw[4 * (cnt + 1):])
            if offs[0] != 0 or int(offs[-1]) != len(body) or (np.diff(offs.astype(np.int64)) < 0).any():
                raise LayoutError("bad string offsets")
            if not c_side:
                try:
                    body.decode()
                except UnicodeDecodeError:
                    raise LayoutError("string table is not UTF-8")
            self._strs[i] = (offs, body, cnt)
        return self._strs[i]

    def _object_table(self, i):
        """All strings of a column as an object array (built once per open table; rows then share these objects)."""
        tab = self._text.get(i)
        if tab is None:
            offs, body, cnt = self.strings(i)
            items = [body[a:b].decode() for a, b in zip(offs[:-1].tolist(), offs[1:].tolist())]    # measured faster than one decode plus slicing, even for ASCII
            tab = self._text[i] = np.empty(cnt, dtype=object)
            tab[:] = items
        return tab

    def _string_at(self, i, ids):
        """Python strings for the given ids (object array). Many ids: index the cached table. A few ids: decode only their own bytes."""
        offs, body, cnt = self.strings(i)
        if len(ids) * 4 >= cnt:
            return self._object_table(i)[ids]
        u, inv = np.unique(ids, return_inverse=True)
        vals = np.empty(len(u), dtype=object)
        vals[:] = [body[a:b].decode() for a, b in zip(offs[u].tolist(), offs[u + 1].tolist())]
        return vals[inv]

    def _find_string(self, i, b):
        """Index of the UTF-8 string b in the sorted table, or -1."""
        if hasattr(self.r, "text_find"):
            return self.r.text_find(i, b)
        offs, body, cnt = self.strings(i)
        lo, hi = 0, cnt
        while lo < hi:
            mid = (lo + hi) // 2
            if body[offs[mid]:offs[mid + 1]] < b:
                lo = mid + 1
            else:
                hi = mid
        return lo if lo < cnt and body[offs[lo]:offs[lo + 1]] == b else -1

    def _decode(self, i, e, data, valid):
        k = e["kind"]
        if k == K_TEXT:
            cnt = e["count"]
            if len(data) and int(data.max()) >= cnt:
                raise LayoutError("text id out of range")
            ids = data.astype(np.int64)
            out = self._string_at(i, ids) if cnt else np.array([None] * len(data), dtype=object)
            if valid is not None:
                out = out.copy()
                out[~valid] = None
            return out
        if k == K_DATETIME:
            return data.view(f"M8[{UNITS[e['param']]}]")
        if k == core.K_DECIMAL:
            out = _decimals(data, e["param"], valid)
            return out
        if k == K_SCALED:
            out = data / 10.0 ** e["param"]
        elif k == K_BOOL:
            out = data.astype(bool)
        else:
            out = data
        return np.ma.MaskedArray(out, mask=~valid) if valid is not None else out

    def _valid(self, e, rows=None):
        v = e["valid"]
        if v == core.NO_COL:
            return None
        arr = self.r.column(self.r.names[v]) if rows is None else self._phys(self.r.names[v], rows)
        return arr.astype(bool)

    def perm(self):
        if self._perm is None and self.perm_col is not None:
            p = self.r.column(PERM).astype(np.int64)
            if len(p) and (p.min() < 0 or p.max() >= self.nrows or len(np.unique(p)) != len(p)):
                raise LayoutError("row permutation is not a bijection")
            self._perm = p
        return self._perm

    def _inverse(self):
        if self._inv is None:
            p = self.perm()
            self._inv = np.empty_like(p)
            self._inv[p] = np.arange(len(p))
        return self._inv

    def column(self, name):
        self._wait()
        if name in self.virtual:
            return self._virtual_values(name, self.column(self.virtual[name][1]))
        if getattr(self.r, "native", False):
            self._rec(name)
            return self.r.f.column(name)
        i, e = self._rec(name)
        data, valid = self.r.column(name), self._valid(e)
        p = self.perm()
        if p is not None:
            o = np.empty_like(data)
            o[p] = data
            data = o
            if valid is not None:
                o2 = np.empty_like(valid)
                o2[p] = valid
                valid = o2
        return self._decode(i, e, data, valid)

    def _read_physical(self, names, threads=0):
        """-> (physical arrays by name, row permutation or None) for the logical columns `names` (their validity columns included)."""
        need = []
        for n in names:
            i, e = self._rec(n)
            need.append(n)
            if e["valid"] != core.NO_COL:
                need.append(self.r.names[e["valid"]])
        if self.perm_col is not None:
            need.append(PERM)
        need = list(dict.fromkeys(need))
        phys = self.r.columns(need, threads) if hasattr(self.r, "columns") else {k: self.r.column(k) for k in need}
        p = None
        if self.perm_col is not None:
            p = phys[PERM].astype(np.int64)
            if len(np.unique(p)) != len(p) or p.max() >= self.nrows:
                raise LayoutError("row permutation is not a bijection")
            self._perm = p
        return phys, p

    def _unpermute(self, n, e, phys, p):
        """-> (data, valid or None) of one logical column in original row order."""
        data = phys[n]
        valid = phys[self.r.names[e["valid"]]].astype(bool) if e["valid"] != core.NO_COL else None
        if p is not None:
            o = np.empty_like(data)
            o[p] = data
            data = o
            if valid is not None:
                o2 = np.empty_like(valid)
                o2[p] = valid
                valid = o2
        return data, valid

    def _start_tables(self, ids):
        """Starts preparing the string tables of text columns `ids` on C threads (GIL released). -> (pool, {id: future}) or (None, {})."""
        if not (hasattr(self.r, "text_tables") and ids):
            return None, {}
        from concurrent.futures import ThreadPoolExecutor
        pool = ThreadPoolExecutor(max_workers=min(4, len(ids)))
        return pool, {i: pool.submit(self.r.text_tables, [i], 0) for i in ids if i not in self._strs}

    def read_all(self, names=None, threads=0):
        """Logical columns as {name: array}; the C backend decodes all physical columns in parallel.
        Text columns come back as object arrays of Python strings (see to_arrow for a form that creates no Python objects)."""
        self._wait()
        names = list(names or self.names)
        if any(n in self.virtual for n in names):
            stored = [n for n in names if n not in self.virtual]
            need = stored + [self.virtual[n][1] for n in names if n in self.virtual and self.virtual[n][1] not in stored]
            got = self.read_all(need, threads)
            return {n: (self._virtual_values(n, got[self.virtual[n][1]]) if n in self.virtual else got[n]) for n in names}
        if getattr(self.r, "native", False):
            for n in names:
                self._rec(n)
            return self.r.f.read_all(names, threads, "object")
        phys, p = self._read_physical(names, threads)
        text_ids = [self._rec(n)[0] for n in names if self._rec(n)[1]["kind"] == K_TEXT]
        pool, pending = self._start_tables(text_ids)   # C threads prepare the string tables while this thread builds the strings of finished ones
        try:
            out = {}
            for n in names:
                i, e = self._rec(n)
                if i in pending:
                    pending.pop(i).result()
                data, valid = self._unpermute(n, e, phys, p)
                out[n] = self._decode(i, e, data, valid)
            return out
        finally:
            if pool is not None:
                pool.shutdown(wait=True)

    def to_arrow(self, names=None, text="dictionary", threads=0):
        """The table as a pyarrow.Table without creating Python objects for strings.
        text="dictionary": a text column becomes a dictionary array (ids + the string table as Arrow buffers; cheapest);
        text="string": plain Arrow strings. Nulls stay null. Needs pyarrow."""
        self._wait()
        import pyarrow as pa
        from . import convert as vc
        if text not in ("dictionary", "string"):
            raise ValueError('text must be "dictionary" or "string"')
        names = list(names or self.names)
        if any(n in self.virtual for n in names):         # virtual columns (revision 2) are computed from their source columns
            stored = [n for n in names if n not in self.virtual]
            base = self.to_arrow(stored, text, threads) if stored else None
            return pa.table({n: (vc._arrow_array(self.column(n), pa) if n in self.virtual else base[n]) for n in names})
        decs = [n for n in names if self._rec(n)[1]["kind"] == core.K_DECIMAL]
        if decs:                                          # decimal64 columns (revision 2) become Arrow decimal128(38, scale)
            rest = [n for n in names if n not in decs]
            base = self.to_arrow(rest, text, threads) if rest else None
            cols = {}
            for n in names:
                if n in decs:
                    cols[n] = pa.array(self.column(n).tolist(), type=pa.decimal128(38, self._rec(n)[1]["param"]))
                else:
                    cols[n] = base[n]
            return pa.table(cols)
        if getattr(self.r, "native", False):
            for n in names:
                self._rec(n)
            return self.r.f.to_arrow(names, text, threads)
        phys, p = self._read_physical(names, threads)
        text_ids = [self._rec(n)[0] for n in names if self._rec(n)[1]["kind"] == K_TEXT]
        pool, pending = self._start_tables(text_ids)
        try:
            cols = []
            for n in names:
                i, e = self._rec(n)
                data, valid = self._unpermute(n, e, phys, p)
                if e["kind"] != K_TEXT:
                    cols.append(vc._arrow_array(self._decode(i, e, data, valid), pa))
                    continue
                if i in pending:
                    pending.pop(i).result()
                cnt = e["count"]
                if len(data) and int(data.max()) >= cnt:
                    raise LayoutError("text id out of range")
                if cnt == 0:
                    dic = pa.array([], pa.string())
                    offs, body = np.zeros(1, np.uint32), b""
                else:
                    offs, body, _ = self.strings(i)
                if cnt == 0:
                    pass
                elif len(body) < 2 ** 31:
                    dic = pa.StringArray.from_buffers(cnt, pa.py_buffer(offs.astype("<i4").tobytes()), pa.py_buffer(body))
                else:
                    dic = pa.LargeStringArray.from_buffers(cnt, pa.py_buffer(offs.astype("<i8").tobytes()), pa.py_buffer(body))
                idx = pa.array(data.astype(np.int32 if cnt < 2 ** 31 else np.int64), mask=None if valid is None else ~valid)
                arr = pa.DictionaryArray.from_arrays(idx, dic)
                cols.append(arr.dictionary_decode() if text == "string" else arr)
            return pa.table(cols, names=names)
        finally:
            if pool is not None:
                pool.shutdown(wait=True)

    def to_pandas(self, names=None, where=None, text="object", nullable=True):
        """pandas.DataFrame (see vcol.interop.to_pandas). where={column: value} reads only the matching rows."""
        from . import interop
        return interop.to_pandas(self, names, where, text, nullable)

    def to_polars(self, names=None, where=None, text="string"):
        """polars.DataFrame (see vcol.interop.to_polars)."""
        from . import interop
        return interop.to_polars(self, names, where, text)

    def __arrow_c_stream__(self, requested_schema=None):
        """Arrow PyCapsule interface: pyarrow.table(t), polars.DataFrame(t), duckdb and pandas (>= 2.2) read a Table directly."""
        return self.to_arrow(text="string").__arrow_c_stream__(requested_schema)

    PARALLEL_BLOCKS = 4              # a selection that touches at least this many blocks is read as a whole column (decoded in parallel), then indexed
    DENSE_MAX_BYTES = 256 << 20      # ... unless that column would be larger than this

    def _phys(self, name, rows):
        """Physical values at physical rows. Selections inside a few blocks decode only those blocks; wider ones use the parallel column read."""
        r = self.r
        if hasattr(r, "columns") and len(rows):
            isz = r.parts[r.idx[name]].dtype.itemsize
            if self.nrows * isz <= self.DENSE_MAX_BYTES:
                bv = 65536 // isz                       # values per block (an upper bound on block span for dictionary columns)
                blk = rows // bv
                if len(blk) >= self.PARALLEL_BLOCKS * 2 and int(blk.max()) - int(blk.min()) + 1 >= self.PARALLEL_BLOCKS:
                    ordered = bool(np.all(blk[1:] >= blk[:-1]))           # fetch results are sorted: count block changes instead of sorting
                    touched = 1 + int(np.count_nonzero(blk[1:] != blk[:-1])) if ordered else len(np.unique(blk))
                    if touched >= self.PARALLEL_BLOCKS:
                        return r.column(name)[rows]
        return r.take(name, rows)

    def take(self, name, rows):
        """Values at ORIGINAL row numbers."""
        self._wait()
        if name in self.virtual:
            return self._virtual_values(name, self.take(self.virtual[name][1], rows))
        i, e = self._rec(name)
        if getattr(self.r, "native", False):
            return self.r.f.take(name, rows, "object")
        rows = np.asarray(rows, dtype=np.int64)
        if len(rows) and (rows.min() < 0 or rows.max() >= self.nrows):
            raise IndexError("row out of range")
        ph = self._inverse()[rows] if self.perm_col is not None else rows
        return self._decode(i, e, self._phys(name, ph), self._valid(e, ph))

    def _virtual_values(self, name, src):
        """The virtual column `name` from the values of its source column (datetime64 ticks or integers; nulls stay masked)."""
        op, _, pm = self.virtual[name]
        if op >= VIRTUAL_OPS["length"]:
            return self._text_virtual(op, src)
        mask = np.ma.getmaskarray(src) if isinstance(src, np.ma.MaskedArray) else None
        data = np.ma.getdata(src) if mask is not None else np.asarray(src)
        unit = UNITS.index(np.datetime_data(data.dtype)[0]) if op != 6 else 0
        ticks = data.view("i8") if op != 6 else data.astype(np.int64)
        if getattr(self.r, "native", False):
            from . import fast
            out, bad = fast.ext().transform(op, pm, ticks, unit)
        else:
            out, bad = core.virtual_values(op, pm, ticks, unit)
        if bad is not None:
            mask = bad if mask is None else (mask | bad)
        return out if mask is None else np.ma.masked_array(out, mask=mask)

    def _text_virtual(self, op, src):
        """Length in characters (op 7) or UTF-8 bytes (op 8) of a text column; a null stays null."""
        mask = np.ma.getmaskarray(src) if isinstance(src, np.ma.MaskedArray) else None
        data = np.ma.getdata(src) if mask is not None else np.asarray(src, dtype=object)
        if getattr(self.r, "native", False):
            from . import fast
            out, bad = fast.ext().text_transform(op, data)
        else:
            bad = np.array([not isinstance(s, str) for s in data], bool)
            out = np.array([0 if b else len(s) if op == 7 else len(s.encode()) for s, b in zip(data, bad)], np.int32)
            bad = bad if bad.any() else None
        if bad is not None:
            mask = bad if mask is None else (mask | bad)
        return out if mask is None else np.ma.masked_array(out, mask=mask)

    def _virtual_preds(self, preds):
        """Conditions on virtual columns -> (conditions on stored columns, [(virtual name, condition)] to check on the computed values). A year or a bucket
        becomes a range on its source column (the zone maps and filters work on it); the other transforms are checked on the computed values."""
        out = {k: v for k, v in preds.items() if k not in self.virtual}
        scan = []
        for k, v in preds.items():
            if k not in self.virtual:
                continue
            op, src, pm = self.virtual[k]
            if op not in (1, 6) or v is None:
                scan.append((k, v))
                continue
            rg = v if isinstance(v, core.Range) else core.Range(lo=v, hi=v)
            lo = hi = None
            try:
                if rg.lo is not None:
                    lo = math.floor(rg.lo) + 1 if rg.lo_open and float(rg.lo) == math.floor(rg.lo) else math.ceil(rg.lo)
                if rg.hi is not None:
                    hi = math.ceil(rg.hi) - 1 if rg.hi_open and float(rg.hi) == math.ceil(rg.hi) else math.floor(rg.hi)
            except (TypeError, ValueError, OverflowError):
                scan.append((k, v))
                continue
            if not isinstance(v, core.Range) and (lo is None or lo != v):    # a non-integer value equals no year / bucket
                return None, None
            if lo is not None and hi is not None and lo > hi:
                return None, None
            if op == 1:
                unit = UNITS[self.r.ext[self.r.idx[src]]["param"]]
                if (lo is not None and not 0 <= lo <= 9999) or (hi is not None and not -1 <= hi <= 9998):      # outside the four-digit years: check the computed values
                    scan.append((k, v))
                    continue
                a = np.datetime64(f"{lo:04d}", unit) if lo is not None else None
                b = np.datetime64(f"{hi + 1:04d}", unit) if hi is not None else None
                sr = core.Range(lo=a, hi=b, hi_open=True) if a is not None and b is not None else core.Range(lo=a) if a is not None else core.Range(hi=b, hi_open=True)
            else:
                sr = core.Range(lo=None if lo is None else lo * pm, hi=None if hi is None else (hi + 1) * pm, hi_open=True)
            if src in out and out[src] != sr:
                scan.append((k, v))
            else:
                out[src] = sr
        return out, scan

    def _translate(self, name, v):
        """-> dict of physical predicates, or None when nothing can match."""
        i, e = self._rec(name)
        k, vi = e["kind"], e["valid"]
        out = {}
        if v is None:
            if k == K_DATETIME:
                return {name: int(np.iinfo(np.int64).min)}
            return {self.r.names[vi]: 0} if vi != core.NO_COL else None
        if vi != core.NO_COL:
            out[self.r.names[vi]] = 1
        if k == K_TEXT:
            if not isinstance(v, str):
                return None
            try:
                b = v.encode()
            except UnicodeEncodeError:
                return None
            j = self._find_string(i, b)
            if j < 0:
                return None
            out[name] = j
        elif k == K_DATETIME:
            t = np.datetime64(v, UNITS[e["param"]])
            if np.isnat(t):
                return {name: int(np.iinfo(np.int64).min)}
            out[name] = int(t.astype("i8"))
        elif k == K_SCALED:
            m = float(np.rint(float(v) * 10.0 ** e["param"]))
            if not np.isfinite(m) or abs(m) >= 2.0 ** 62 or np.float64(m / 10.0 ** e["param"]) != np.float64(v):
                return None
            out[name] = int(m)
        elif k == K_BOOL:
            if not isinstance(v, (bool, np.bool_, int)) or v not in (0, 1):
                return None
            out[name] = int(v)
        else:
            out[name] = v
        return out

    def _decimal_preds(self, preds, ranges_too):
        """Conditions on decimal columns in the stored (unscaled int64) domain: a value that has no exact representation at the column's scale matches
        nothing; a range bound rounds inward. Returns the new dict, or None when some condition can match no row."""
        import decimal
        out = dict(preds)
        for name, v in preds.items():
            if name in self.merges:
                continue
            e = self._rec(name)[1]
            if e["kind"] != core.K_DECIMAL:
                continue
            s = e["param"]

            def unscaled(x, mode):
                try:
                    d = x if isinstance(x, decimal.Decimal) else decimal.Decimal(str(x)) if isinstance(x, float) else decimal.Decimal(x)
                except (decimal.InvalidOperation, TypeError, ValueError):
                    return None
                u = d.scaleb(s)
                if not u.is_finite():
                    return None
                return int(u.to_integral_value(rounding=mode))
            if v is None:
                continue
            if isinstance(v, core.Range):
                if not ranges_too:
                    continue
                lo = hi = None
                if v.lo is not None:
                    lo = unscaled(v.lo, decimal.ROUND_CEILING if not v.lo_open else decimal.ROUND_FLOOR)
                    if lo is not None and v.lo_open:
                        lo += 1
                if v.hi is not None:
                    hi = unscaled(v.hi, decimal.ROUND_FLOOR if not v.hi_open else decimal.ROUND_CEILING)
                    if hi is not None and v.hi_open:
                        hi -= 1
                out[name] = core.Range(lo, hi)
            else:
                try:
                    d = v if isinstance(v, decimal.Decimal) else decimal.Decimal(str(v)) if isinstance(v, float) else decimal.Decimal(v)
                except (decimal.InvalidOperation, TypeError, ValueError):
                    return None
                u = d.scaleb(s)
                if not u.is_finite() or u != u.to_integral_value():
                    return None
                out[name] = int(u)
        return out

    def _fetch_virtual(self, preds):
        stored, scan = self._virtual_preds(preds)
        if stored is None:
            return np.empty(0, np.int64)
        rows = self.fetch(stored) if stored else np.arange(self.nrows, dtype=np.int64)
        for k, v in scan:
            if not len(rows):
                break
            vals = self.take(k, rows)
            mask = np.ma.getmaskarray(vals)
            data = np.ma.getdata(vals)
            if v is None:
                keep = mask
            elif isinstance(v, core.Range):
                keep = ~mask
                if v.lo is not None:
                    keep &= (data > v.lo) if v.lo_open else (data >= v.lo)
                if v.hi is not None:
                    keep &= (data < v.hi) if v.hi_open else (data <= v.hi)
            else:
                keep = ~mask & (data == v)
            rows = rows[keep]
        return rows

    def fetch(self, preds):
        """Rows (original numbers, ascending) where every column equals its value; None matches nulls."""
        self._wait()
        if any(k in self.virtual for k in preds):
            return self._fetch_virtual(preds)
        preds, empty = self._merge_rewrite(preds)
        if empty:
            return np.empty(0, np.int64)
        if getattr(self.r, "native", False):
            for name in preds:
                if name not in self.merges:
                    self._rec(name)
            return self.r.f.fetch(dict(preds))              # decimal conditions are parsed exactly in C
        ranges = {k: v for k, v in preds.items() if isinstance(v, core.Range)}
        if ranges:                                       # the reference reader: compare the decoded columns
            rest = {k: v for k, v in preds.items() if k not in ranges}
            keep = np.ones(self.nrows, bool)
            if rest:
                keep = np.zeros(self.nrows, bool)
                keep[self.fetch(rest)] = True
            for name, rg in ranges.items():
                keep &= self._in_range(name, rg)
            return np.nonzero(keep)[0].astype(np.int64)
        phys = {}
        preds = self._decimal_preds(preds, False)
        if preds is None:
            return np.empty(0, np.int64)
        for name, v in preds.items():
            t = {name: v} if name in self.merges else self._translate(name, v)
            if t is None:
                return np.empty(0, np.int64)
            for k, x in t.items():
                if k in phys and phys[k] != x:
                    return np.empty(0, np.int64)
                phys[k] = x
        rows = self.r.fetch(phys)
        if self.perm_col is not None and len(rows):
            rows = np.sort(self.r.take(PERM, rows).astype(np.int64))
        return rows

    def count(self, preds):
        """Number of rows where every column matches (values or vcol.Range). With one condition on a dictionary column the answer comes from the value counts
        the writer stored (no block is read); otherwise the matching rows are found and counted. -> int"""
        self._wait()
        if any(k in self.virtual for k in preds):
            return int(len(self._fetch_virtual(preds)))
        preds, empty = self._merge_rewrite(preds)
        if empty:
            return 0
        if getattr(self.r, "native", False):
            for name in preds:
                if name not in self.merges:
                    self._rec(name)
            return int(self.r.f.count(dict(preds))[0])
        return int(len(self.fetch(preds)))

    @property
    def cluster_key(self):
        """Name of the column the rows are clustered by (cluster_by), or None."""
        self._wait()
        if self.perm_col is None:
            return None
        if getattr(self.r, "native", False):
            return self.r.f.cluster_key()
        return self.r.cluster_key()

    def _in_range(self, name, rg):
        col = self.column(name)
        mask = np.ma.getmaskarray(col) if isinstance(col, np.ma.MaskedArray) else np.zeros(len(col), bool)
        a = np.ma.getdata(col) if isinstance(col, np.ma.MaskedArray) else np.asarray(col)
        ok = ~mask
        if a.dtype.kind == "M":
            conv = lambda x: np.datetime64(x, np.datetime_data(a.dtype)[0])
            ok &= a != np.datetime64("NaT")
        elif a.dtype == object:
            conv = lambda x: x
            ok &= np.array([x is not None for x in a], bool)
        else:
            conv = lambda x: x
            if a.dtype.kind == "f":
                ok &= ~np.isnan(a)
        if a.dtype == object:                            # text or decimals: compare only the values that exist
            for i in np.nonzero(ok)[0]:
                x = a[i]
                if rg.lo is not None and not (x > rg.lo if rg.lo_open else x >= rg.lo):
                    ok[i] = False
                elif rg.hi is not None and not (x < rg.hi if rg.hi_open else x <= rg.hi):
                    ok[i] = False
            return ok
        if rg.lo is not None:
            lo = conv(rg.lo)
            ok &= (a > lo) if rg.lo_open else (a >= lo)
        if rg.hi is not None:
            hi = conv(rg.hi)
            ok &= (a < hi) if rg.hi_open else (a <= hi)
        return ok

    def _hist_raw(self, name):
        """(first, last, counts, is_float) of the histogram record of a stored column, or None; first and last are physical values."""
        if not getattr(self.r, "native", False):
            return None
        i, e = self._rec(name)
        h = self.r.f.histogram(name)
        if h is None:
            return None
        k0, k1, counts = h
        fl = self.r.parts[i].dtype.kind == "f" and e["kind"] != K_SCALED
        if fl:
            lo, hi = (struct.unpack("<d", struct.pack("<Q", k)) [0] for k in (k0, k1))
        else:
            lo, hi = (k - (1 << 64) if k >= 1 << 63 else k for k in (k0, k1))
        return lo, hi, counts, fl

    def histogram(self, name):
        """The equi-width histogram of a numeric column (SPEC section 6, record kind 11): {"lo", "hi", "counts"} with the smallest and largest value as the column
        returns them and 64 bucket counts, or None when the file has none for it (small columns, text, bool, nullable columns, columns with NaN or infinity)."""
        h = self._hist_raw(name)
        if h is None:
            return None
        lo, hi, counts, _ = h
        e = self._rec(name)[1]
        conv = lambda v: (np.datetime64(int(v), UNITS[e["param"]]) if e["kind"] == K_DATETIME else decimal.Decimal(int(v)).scaleb(-e["param"]) if e["kind"] == core.K_DECIMAL
                          else v / 10.0 ** e["param"] if e["kind"] == K_SCALED else v)
        return {"lo": conv(lo), "hi": conv(hi), "counts": counts}

    def _hist_range(self, name, v):
        """The physical values of `name` that satisfy a condition (a value or vcol.Range), as two ranges (a, b) of ints or doubles (None: open): the wide one holds
        every such value and the narrow one only such values. None when the condition cannot be turned into a range."""
        i, e = self._rec(name)
        rg = v if isinstance(v, core.Range) else core.Range(lo=v, hi=v)
        k = e["kind"]
        isf = self.r.parts[i].dtype.kind == "f" and k != K_SCALED

        def phys(x, up):                      # -> (physical bound rounded up for a lower bound and down for an upper one, whether it is exactly x)
            if k == K_DATETIME:
                return int(np.datetime64(x, UNITS[e["param"]]).astype("i8")), True
            if k in (core.K_DECIMAL, K_SCALED):
                d = (x if isinstance(x, decimal.Decimal) else decimal.Decimal(repr(float(x)) if isinstance(x, (float, np.floating)) else str(x))).scaleb(e["param"])
                r = d.to_integral_value(decimal.ROUND_CEILING if up else decimal.ROUND_FLOOR)
                return int(r), r == d
            if isf:
                return float(x), True
            if isinstance(x, (float, np.floating)):
                r = math.ceil(x) if up else math.floor(x)
                return r, r == x
            return int(x), True
        try:
            out = []
            for x, up, open_ in ((rg.lo, True, rg.lo_open), (rg.hi, False, rg.hi_open)):
                if x is None:
                    out.append((None, None))
                    continue
                b, exact = phys(x, up)
                out.append((b, b + (0 if not (open_ and exact) or isf else 1 if up else -1)))
        except (TypeError, ValueError, OverflowError, decimal.InvalidOperation):
            return None
        return (out[0][0], out[1][0]), (out[0][1], out[1][1])

    def estimate(self, preds):
        """(low, high): bounds that hold for the number of rows where every condition holds, from the histograms alone (no block is read). Conditions are
        values or vcol.Range on numeric columns; a column without a histogram (or a condition that is not a range) only caps the answer at the row count.
        low == high is the exact count."""
        self._wait()
        n = self.nrows
        lows, high = [], n
        for name, v in preds.items():
            if name in self.virtual or v is None or name not in self.r.idx or self.perm_col == name:
                lows.append(0)
                continue
            h = self._hist_raw(name)
            rg = self._hist_range(name, v) if h is not None else None
            if h is None or rg is None:
                lows.append(0)
                continue
            lo, hi, counts, fl = h
            f = hist.bounds_float if fl else hist.bounds_int
            lows.append(f(counts, lo, hi, *rg[1])[0])
            high = min(high, f(counts, lo, hi, *rg[0])[1])
        low = max(0, sum(lows) - (len(lows) - 1) * n) if lows else n
        return min(low, high), high

    def _verify_hist(self):
        for name in self.names:
            h = self._hist_raw(name) if not name.startswith("\0") else None
            if h is None:
                continue
            lo, hi, counts, fl = h
            c = hist.recount(self.r.column(name), fl, lo, hi)
            if c is None or not np.array_equal(c, counts):
                raise LayoutError("a histogram does not match its column")

    def verify(self):
        """Checks the whole file. Memory is one block per column, the dictionaries and one bit per row for a permutation."""
        self._wait()
        self.r.verify()
        self._verify_merges()
        self._verify_hist()
        if not hasattr(self.r, "iter_column"):
            return True                    # the C reader's verify already checked text ids, bool, validity and the permutation
        valid_cols = {e["valid"] for e in self.r.ext.values() if e["valid"] != core.NO_COL}
        for i, e in self.r.ext.items():
            if e["kind"] == K_TEXT:
                self.strings(i)
                for ids in self.r.iter_column(self.r.names[i]):
                    if len(ids) and int(ids.max()) >= e["count"]:
                        raise LayoutError("text id out of range")
            if e["kind"] == K_BOOL:
                for v in self.r.iter_column(self.r.names[i]):
                    if len(v) and int(v.max()) > 1:
                        raise LayoutError("bool values must be 0 or 1")
            if e["kind"] == K_PERM:
                seen = np.zeros(self.nrows // 8 + 1, np.uint8)
                for v in self.r.iter_column(self.r.names[i]):
                    v = v.astype(np.int64)
                    if len(v) and (int(v.max()) >= self.nrows or len(np.unique(v)) != len(v)):
                        raise LayoutError("row permutation is not a bijection")
                    byte, bit = v >> 3, (1 << (v & 7)).astype(np.uint8)
                    if (seen[byte] & bit).any():
                        raise LayoutError("row permutation is not a bijection")
                    np.bitwise_or.at(seen, byte, bit)
        for i in valid_cols:
            for v in self.r.iter_column(self.r.names[i]):
                if len(v) and int(v.max()) > 1:
                    raise LayoutError("validity values must be 0 or 1")
        return True


def _concat(parts):
    if len(parts) == 1:
        return parts[0]
    if any(isinstance(p, np.ma.MaskedArray) for p in parts):
        return np.ma.concatenate([np.ma.asarray(p) for p in parts])
    return np.concatenate(parts)


class ContainerTable(Table):
    """A container file (SPEC section 15) as one table: the segments of a column group are read in row order, the groups side by side. Same methods as Table."""

    def __init__(self, path, crc=True, backend="auto", warm=False, _range=None):
        from . import container
        with container.read_lock(path):
            self._open_locked(path, crc, backend)

    def _open_locked(self, path, crc, backend):
        from . import container
        self.r = None
        self.path = os.fspath(path)
        self._open_container(path, crc, backend)
        self.perm_col = None
        self._warm_thread = self._warm_error = None

    def _open_container(self, path, crc, backend):
        from . import container
        tr = container.read_trailer(path)
        self.nrows, self.generation = tr["rows"], tr["gen"]
        self._tabs, self.group_names, self.group_transforms = [], [], []
        try:
            for g in range(tr["ngroups"]):
                segs = sorted((s for s in tr["segments"] if s["group"] == g), key=lambda s: s["row_start"])
                tabs = [Table(path, crc=crc, backend=backend, _range=(s["off"], s["len"])) for s in segs]
                want = None
                self._tabs.append(tabs)
                for t, s in zip(tabs, segs):
                    if t.nrows != s["nrows"]:
                        raise LayoutError("a segment holds a different number of rows than the list says")
                    if t.names != tabs[0].names or t.transforms != tabs[0].transforms or t.perm_col is not None and False:
                        raise LayoutError("the segments of a column group differ in their columns")
                    if t is not tabs[0]:                                          # the decoded type of every column must be the same (a chunk may store a column scaled or plain)
                        want, got = want or _first_row_types(tabs[0]), _first_row_types(t)
                        for n in t.names:
                            if want[n][:2] != got[n][:2]:
                                raise LayoutError(f"{n}: the segments of a column group disagree on the type")
                self.group_names.append(list(tabs[0].names))
                self.group_transforms.append(list(tabs[0].transforms))
            self._gof, self.names, self.transforms, self.virtual, self.merges = {}, [], [], {}, {}
            for g, ns in enumerate(self.group_names):
                for n in ns + [x[0] for x in self.group_transforms[g]]:
                    if n in self._gof:
                        raise LayoutError(f"column {n!r} is in two column groups")
                    self._gof[n] = g
                self.names += ns
                self.transforms += self.group_transforms[g]
                self.virtual.update(self._tabs[g][0].virtual)
                self.merges.update(self._tabs[g][0].merges)
        except Exception:
            self.close()
            raise

    def close(self):
        for tabs in getattr(self, "_tabs", ()):
            for t in tabs:
                t.close()
        self._tabs = []

    def warm(self):
        return None

    def _group(self, name):
        if name not in self._gof:
            raise KeyError(name)
        return self._gof[name]

    def _rec(self, name):
        return self._tabs[self._group(name)][0]._rec(name)

    @property
    def cluster_key(self):
        return None

    def _starts(self, g):
        return np.cumsum([0] + [t.nrows for t in self._tabs[g]])

    def column(self, name):
        return _concat([t.column(name) for t in self._tabs[self._group(name)]])

    def take(self, name, rows):
        g = self._group(name)
        rows = np.asarray(rows, dtype=np.int64)
        if len(rows) and (rows.min() < 0 or rows.max() >= self.nrows):
            raise IndexError("row out of range")
        st = self._starts(g)
        seg = np.searchsorted(st, rows, side="right") - 1
        order = np.argsort(seg, kind="stable")
        parts = []
        for s in np.unique(seg):
            sel = rows[order[seg[order] == s]]
            parts.append(self._tabs[g][s].take(name, sel - st[s]))
        if not parts:
            return self._tabs[g][0].take(name, rows)
        cat = _concat(parts)
        inv = np.empty(len(order), dtype=np.int64)
        inv[order] = np.arange(len(order))
        return cat[inv]

    def read_all(self, names=None, threads=0):
        names = list(names or self.names)
        by_group = {}
        for n in names:
            by_group.setdefault(self._group(n), []).append(n)
        got = {}
        for g, ns in by_group.items():
            per = [t.read_all(ns, threads) for t in self._tabs[g]]
            for n in ns:
                got[n] = _concat([p[n] for p in per])
        return {n: got[n] for n in names}

    def fetch(self, preds):
        by_group = {}
        for k, v in preds.items():
            by_group.setdefault(self._group(k), {})[k] = v
        if not by_group:
            return np.arange(self.nrows, dtype=np.int64)
        rows = None
        for g, sub in by_group.items():
            st = self._starts(g)
            parts = [t.fetch(sub) + st[i] for i, t in enumerate(self._tabs[g])]
            r = np.concatenate(parts).astype(np.int64) if parts else np.empty(0, np.int64)
            rows = r if rows is None else np.intersect1d(rows, r, assume_unique=True)
            if not len(rows):
                break
        return rows

    def count(self, preds):
        groups = {self._group(k) for k in preds}
        if len(groups) == 1:
            return int(sum(t.count(preds) for t in self._tabs[next(iter(groups))]))
        return int(len(self.fetch(preds)))

    def to_arrow(self, names=None, text="dictionary", threads=0):
        import pyarrow as pa
        names = list(names or self.names)
        by_group = {}
        for n in names:
            by_group.setdefault(self._group(n), []).append(n)
        cols = {}
        for g, ns in by_group.items():
            tb = pa.concat_tables([t.to_arrow(ns, text, threads) for t in self._tabs[g]])
            for n in ns:
                cols[n] = tb.column(n)
        return pa.table({n: cols[n] for n in names})

    def verify(self):
        from . import container
        return container.verify_chain(self.path)
