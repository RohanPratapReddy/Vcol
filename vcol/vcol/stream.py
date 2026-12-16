"""VCL9 stream writer front end. All of the writing happens in C (native/vcol9_write.c): this module only hands chunks over as buffers.

  source = a callable returning an iterator of chunks {column: values}; chunks may be any size and are regrouped into CHUNK rows.
  Tables up to C_WRITER_LIMIT bytes are gathered and written with one call (v9t_write); larger ones are appended chunk by chunk to spill files by the
  C writer (v9s_*) and written from the mapped files, so their size is not bounded by memory.
"""
import os

import numpy as np

from . import core, fast
from .core import LayoutError

UNIT = 65536                     # rows per block-aligned unit
CHUNK = UNIT * 4                 # rows per chunk handed to C
C_WRITER_LIMIT = 1 << 31         # physical bytes (8 per value, an upper bound) above which the C writer spills to disk instead of holding the table


def _cat(pieces):
    if len(pieces) == 1:
        return pieces[0]
    if any(isinstance(p, np.ma.MaskedArray) for p in pieces):
        return np.ma.concatenate(pieces)
    return np.concatenate(pieces)


def _as_array(v):
    if isinstance(v, np.ma.MaskedArray):
        return v
    if isinstance(v, (list, tuple)):
        return np.asarray(v, dtype=object)
    return np.asarray(v)


def rechunk(source, rows=CHUNK):
    """Regroups whatever chunks the source yields into dicts of exactly `rows` rows (the last one shorter)."""
    names, buf, have, dts = None, {}, 0, {}
    for ch in source():
        if names is None:
            names = list(ch)
            buf = {k: [] for k in names}
        elif list(ch) != names:
            raise LayoutError("chunks must have the same columns in the same order")
        arrs = {k: _as_array(v) for k, v in ch.items()}
        for k, v in arrs.items():                          # numpy would silently promote mixed types; make that an error
            if v.dtype.kind == "O":
                continue
            if dts.setdefault(k, v.dtype) != v.dtype and dts[k].kind != "O":
                raise LayoutError(f"{k}: chunks have different types ({dts[k]} then {v.dtype})")
        n = len(arrs[names[0]])
        if any(len(a) != n for a in arrs.values()):
            raise LayoutError("columns of one chunk have different lengths")
        for k in names:
            buf[k].append(arrs[k])
        have += n
        while have >= rows:
            out = {}
            for k in names:
                whole = _cat(buf[k])
                out[k], rest = whole[:rows], whole[rows:]
                buf[k] = [rest] if len(rest) else []
            have -= rows
            yield out
    if have:
        yield {k: _cat(buf[k]) for k in names}


# ----------------------------------------------------------------------------- logical columns
def _merge_plan(source, groups):
    """One pass over the source for merged keys (SPEC section 17): the distinct strings (text), the smallest and largest value (integer) of every component
    column. -> {column: (kind, minimum, radix, sorted strings or None)}. A text id is the rank of the string among the distinct ones, as the writer assigns it."""
    from .table import _merge_classify
    names = []
    for g in groups:
        g = list(g)
        if len(g) < 2 or len(set(g)) != len(g):
            raise ValueError(f"a merge group needs two or more different columns of the table: {g!r}")
        names += [n for n in g if n not in names]
    seen = {}
    for ch in source():
        for n in names:
            if n not in ch:
                raise ValueError(f"a merge group names the column {n!r}, which the table does not have")
            kind, a = _merge_classify(n, _as_array(ch[n]))
            if not len(a):
                continue
            if kind == "t":
                try:
                    import pyarrow as pa
                    vals = pa.array(a.tolist(), type=pa.large_string()).dictionary_encode().dictionary.to_pylist()
                except ImportError:
                    vals = np.unique(a).tolist()
                st = seen.setdefault(n, ["t", set()])
                st[1].update(vals)
            elif kind == "b":
                seen.setdefault(n, ["b"])
            else:
                lo, hi = int(a.min()), int(a.max())
                st = seen.setdefault(n, ["i", lo, hi])
                st[1], st[2] = min(st[1], lo), max(st[2], hi)
            if seen[n][0] != kind:
                raise ValueError(f"column {n!r} changes type between chunks")
    plan = {}
    for n in names:
        if n not in seen:
            raise ValueError(f"column {n!r} has no rows to merge")
        st = seen[n]
        if st[0] == "t":
            u = sorted(st[1])
            plan[n] = ("t", 0, len(u), np.array(u, dtype=object))
        elif st[0] == "b":
            plan[n] = ("b", 0, 2, None)
        else:
            if st[2] - st[1] + 1 >= 1 << 62:
                raise ValueError(f"column {n!r}: the range of the values is too wide to merge")
            plan[n] = ("i", st[1], st[2] - st[1] + 1, None)
    return plan


def _merged(source, groups):
    """`source` with the hidden key columns added to every chunk (the plan comes from one extra pass, so the source must be callable again)."""
    import json
    from .table import MERGE, _merge_classify
    plan = _merge_plan(source, groups)
    specs = []
    for g in groups:
        spec, total = [], 1
        for n in g:
            kind, mn, radix, _ = plan[n]
            total *= radix
            if total >= 1 << 63:
                raise ValueError(f"the columns {list(g)!r} have too many value combinations to merge")
            spec.append([n, kind, mn, radix])
        specs.append((MERGE + json.dumps(spec, separators=(",", ":")), spec))

    def gen():
        for ch in source():
            ch = dict(ch)
            codes = {}
            for n, (kind, mn, radix, u) in plan.items():
                kk, a = _merge_classify(n, _as_array(ch[n]))
                if kk != kind:
                    raise ValueError(f"column {n!r} changes type between chunks")
                if kind == "t":
                    try:
                        import pyarrow as pa
                        import pyarrow.compute as pc
                        r = pc.index_in(pa.array(a.tolist(), type=pa.large_string()), value_set=pa.array(u.tolist(), type=pa.large_string()))
                        if r.null_count:
                            raise ValueError(f"column {n!r}: the source returned different data the second time it was read")
                        codes[n] = r.to_numpy(zero_copy_only=False).astype(np.int64)
                    except ImportError:
                        r = np.searchsorted(u, a.astype(object)).astype(np.int64)
                        if len(r) and (r.max() >= len(u) or (u[np.minimum(r, len(u) - 1)] != a.astype(object)).any()):
                            raise ValueError(f"column {n!r}: the source returned different data the second time it was read")
                        codes[n] = r
                elif kind == "b":
                    codes[n] = a.astype(np.int64)
                else:
                    codes[n] = a.astype(np.int64) - mn if a.dtype != np.dtype("u8") else (a - np.uint64(mn)).astype(np.int64)
                    if len(a) and (codes[n].min() < 0 or codes[n].max() >= radix):
                        raise ValueError(f"column {n!r}: the source returned different data the second time it was read")
            for name, spec in specs:
                key = None
                for n, kind, mn, radix in spec:
                    key = codes[n] if key is None else key * radix + codes[n]
                ch[name] = key.astype(np.uint64)
            yield ch
    return gen


def write_stream(source, path, level=None, profile="default", allow=("bss", "delta", "bits"), final_level=None, threads=None, raw_text=False, transforms=None, merge=None, cluster_by=None):
    """Writes the VCL9 file `path` from `source` (see module doc) with the C writer. Returns a summary dict.
    profile: "default"; "zero" (nothing compressed); "small": the plan's two-pass write: the file is written at the default level and returned at once, and a
    background compaction at zstd level `level` (default 19) replaces it when done, if smaller; the summary has that Future under "compaction".
    merge=[[column, column, ...], ...]: hidden merged-key columns (SPEC section 17), as in write_table; the source is read once more first (to learn the
    distinct values and the ranges), so it must be callable again.
    cluster_by: a column name: the rows are sorted by it and the permutation is stored (as in write_table); streams of any size work, because the C writer spills
    chunks to disk and sorts from the spill files. The sort itself still holds its order and keys for the whole table in memory (measured: about 27 bytes per row
    on top of the writer's own working set), so memory is bounded by the number of rows, not by the table's width."""
    if not fast.writer_available():
        raise LayoutError("writing needs the C extension (vcol._vcolc) and libzstd")
    if profile not in PROFILES:
        raise ValueError(f"profile must be one of {', '.join(PROFILES)}")
    if merge:
        source = _merged(source, [list(g) for g in merge])
    small = profile == "small"
    if small:                                  # write fast now; the level-19 pass runs afterwards in the background (see below)
        profile, small_level, level = "default", (19 if level is None else level), None
    zero = profile == "zero"
    lvl = None if zero else (core.LEVEL if level is None else level)
    store = lvl if final_level is None or lvl is None else final_level
    out = _write_c(source, path, lvl, store, allow, zero, threads, raw_text or zero, cluster_by=cluster_by, transforms=transforms)
    if small:
        out["compaction"] = _compact_later(path, small_level, allow, threads)
    return out


PROFILES = ("default", "zero", "small")


def _compact_later(path, level, allow, threads):
    """The second half of the "small" profile: a Future of table.compact(path, level) that runs on a background thread. The file is complete and readable as soon as
    the write returns; the compaction replaces it (atomically, only if smaller) when it finishes. Do not append to or replace the file until the Future is done."""
    from . import table as vt
    return vt.compact_async(path, level=level, allow=allow, threads=threads)


def _decimal_scales(kept, source):
    """Columns of the first chunks that hold decimal.Decimal values need one number of decimal places for the whole table, which is only known after every
    chunk has been seen: one extra pass over the source finds the largest (so a source that is written with decimals must be callable again)."""
    names = set()
    for ch in kept:
        for k, v in ch.items():
            if isinstance(v, np.ndarray) and v.dtype == object and core.decimal_places(v[:256]) is not None:
                names.add(k)
    if not names:
        return None
    scales = {k: 0 for k in names}
    for ch in rechunk(source):
        for k in names:
            p = core.decimal_places(ch[k]) if k in ch else None
            if p is not None and p > scales[k]:
                scales[k] = p
    return scales


def _write_c(source, path, lvl, store, allow, zero, threads, raw_text, columns=None, cluster_by=None, transforms=None):
    """The C path: everything from the user's arrays to the finished file (text tables, ids, nulls, scaling, clustering, encodings, blocks) happens in C.
    Python only hands the chunks of the source over as buffers. Tables above C_WRITER_LIMIT bytes are spilled to disk by the C writer (v9s_*) and written
    from the mapped spill files, so their size is not limited by memory."""
    allow_bits = (1 if "bss" in allow else 0) | (2 if "delta" in allow else 0) | (4 if "bits" in allow else 0)
    lv, st, sc, dl = -1 if zero else lvl, -1 if zero else (core.LEVEL if store is None else store), core.LEVEL if lvl is None else lvl, int(os.environ.get("VCOL_DECIDE_LEVEL", "-1"))
    if columns is not None:
        if sum(getattr(v, "nbytes", 8 * len(v)) for v in columns.values()) <= C_WRITER_LIMIT:
            return fast.write_columns(path, columns, lv, st, allow_bits, threads or 0, sc, raw_text, cluster_by, dl, transforms)
        source = lambda: iter([columns])
    kept, total, sw = [], 0, None
    try:
        for ch in rechunk(source):
            if sw is None:
                kept.append(ch)
                total += sum(getattr(v, "nbytes", 8 * len(v)) for v in ch.values())
                if total <= C_WRITER_LIMIT:
                    continue
                dscales = _decimal_scales(kept, source)
                sw = fast.SpillWriter(path, lv, st, allow_bits, threads or 0, sc, raw_text, dl, cluster_by, dscales, transforms)
                for k in kept:
                    sw.push(k)
                kept = []
            else:
                sw.push(ch)
        if sw is not None:
            done, sw = sw.finish(), None
            return done
        pieces = {}
        for ch in kept:
            for k, v in ch.items():
                pieces.setdefault(k, []).append(v)
        return fast.write_columns(path, {k: _cat(v) for k, v in pieces.items()}, lv, st, allow_bits, threads or 0, sc, raw_text, cluster_by, dl, transforms)
    finally:
        if sw is not None:
            sw.abort()
