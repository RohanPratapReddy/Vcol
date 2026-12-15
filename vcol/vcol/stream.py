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
def write_stream(source, path, level=None, profile="default", allow=("bss", "delta", "bits"), final_level=None, threads=None, raw_text=False, transforms=None):
    """Writes the VCL9 file `path` from `source` (see module doc) with the C writer. Returns a summary dict."""
    if not fast.writer_available():
        raise LayoutError("writing needs the C extension (vcol._vcolc) and libzstd")
    zero = profile == "zero"
    lvl = None if zero else (core.LEVEL if level is None else level)
    store = lvl if final_level is None or lvl is None else final_level
    return _write_c(source, path, lvl, store, allow, zero, threads, raw_text or zero, transforms=transforms)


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
