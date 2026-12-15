"""Thin Python front end for the C engine (native/vcol9_engine.c): datasets of segments, concurrent writers, a worker pool and a shared cache.

All of the work (worker threads, LRU heap, locks and deadlock detection, optimistic / pessimistic commits, parallel fetch / take / column
reads across segments) runs in C. This module converts arguments, translates predicate values to the physical values of each segment,
builds segments with the existing writer, and turns results back into NumPy arrays.

    ds = Dataset.create("sales.vcold")
    ds.append({"id": ids, "city": cities})                       # optimistic commit (default)
    ds.append(more, mode="pessimistic")                          # dataset lock held from reading the manifest to the commit
    with ds.reader(workers=4, cache_mb=256) as rd:
        rd.select(["id", "city"], where={"city": "lima"})
        rd.read(["id"])
        rd.select_many([(["id"], {"city": "oslo"}), ...])      # all segments of all queries on the worker pool

    with locks.transaction() as t:                               # several dataset locks without deadlock: lock in sorted order, or let the
        t.lock(ds_a); t.lock(ds_b)                               # detector abort the youngest of a cycle (DeadlockError) and retry
"""
import ctypes
import os
import uuid

import numpy as np

from . import fast, table as vt
from .core import CODE_DT, LayoutError

ERR, DEADLOCK, TIMEOUT, CONFLICT, SCHEMA = -1, -2, -3, -4, -5
_UNIT_IDX = {u: i for i, u in enumerate(vt.UNITS)}


class ConflictError(RuntimeError):
    """An optimistic commit lost the race more often than max_retries allows."""


class LockTimeout(RuntimeError):
    pass


class DeadlockError(RuntimeError):
    """This transaction was the victim of a deadlock: call retry or release its locks and run it again."""


class SchemaError(ValueError):
    pass


_EXC = {DEADLOCK: DeadlockError, TIMEOUT: LockTimeout, CONFLICT: ConflictError, SCHEMA: SchemaError, ERR: LayoutError}


def _L():
    return fast.lib()


def _check(rc, err):
    if rc:
        raise _EXC.get(rc, LayoutError)(err.value.decode(errors="replace"))


def _errbuf():
    return ctypes.create_string_buffer(400)


def _b(path):
    return os.fsencode(os.path.abspath(path))


class Transaction:
    """A lock group. Pass it to Dataset.append(..., mode="pessimistic", txn=t) to commit while holding its locks."""

    def __init__(self):
        self.L, self.id = _L(), _L().v9e_txn_begin()
        if self.id < 0:
            raise LockTimeout("too many open transactions")

    def lock(self, dataset, timeout=30.0):
        err = _errbuf()
        _check(self.L.v9e_lock(self.id, _b(getattr(dataset, "path", dataset)), int(timeout * 1000), err, len(err)), err)

    def close(self):
        if self.id >= 0:
            self.L.v9e_unlock_all(self.id)
            self.id = -1

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()


def transaction():
    return Transaction()


def lock_stats():
    out = (ctypes.c_uint64 * 2)()
    _L().v9e_lock_stats(out)
    return dict(deadlocks=out[0], waits=out[1])


def retry_on_deadlock(fn, attempts=10):
    import random
    import time
    for k in range(attempts):
        try:
            return fn()
        except DeadlockError:
            if k == attempts - 1:
                raise
            time.sleep(0.005 * random.random() * (k + 1))


class Dataset:
    def __init__(self, path):
        self.path = os.path.abspath(path)
        if not os.path.isdir(self.path):
            raise FileNotFoundError(self.path)

    @classmethod
    def create(cls, path):
        err = _errbuf()
        _check(_L().v9e_dataset_init(_b(path), err, len(err)), err)
        return cls(path)

    def append(self, columns, mode="optimistic", txn=None, timeout=60.0, max_retries=100000, **write_kw):
        """Writes `columns` as one segment (the existing writer; pass threads=N for its compression workers) and commits it in C.
        Returns {version, retries}. Several threads or processes may call this at the same time."""
        if mode not in ("optimistic", "pessimistic"):
            raise ValueError('mode must be "optimistic" or "pessimistic"')
        tmp = os.path.join(self.path, f".seg-{uuid.uuid4().hex}.part")
        try:
            vt.write_table(columns, tmp, **write_kw)
            with vt.Table(tmp) as t:
                if t.perm_col is not None:
                    raise ValueError("clustered files cannot be dataset segments")
            with open(tmp, "rb") as f:
                os.fsync(f.fileno())
        except BaseException:
            if os.path.exists(tmp):
                os.remove(tmp)
            raise
        ver, retries, err = ctypes.c_uint64(), ctypes.c_uint32(), _errbuf()
        rc = _L().v9e_publish(_b(self.path), _b(tmp), int(mode == "pessimistic"), txn.id if txn else -1, int(timeout * 1000), max_retries,
                              ctypes.byref(ver), ctypes.byref(retries), err, len(err))
        _check(rc, err)
        return dict(version=ver.value, retries=retries.value)

    def vacuum(self, keep_versions=3):
        n, err = ctypes.c_uint32(), _errbuf()
        _check(_L().v9e_vacuum(_b(self.path), keep_versions, ctypes.byref(n), err, len(err)), err)
        return n.value

    def reader(self, workers=0, cache_mb=256, version=0):
        return Reader(self, workers, cache_mb, version)


class Reader:
    """A snapshot of a dataset served by `workers` C threads (0 = one per CPU) and a heap of `cache_mb` MB (0 = no cache).
    Everything that touches data (predicate scans, string-table lookups, gathers, column reads, string decoding) runs in C on the workers;
    Python only converts arguments and results. Only the first segment is opened in Python, for column metadata."""

    def __init__(self, dataset, workers=0, cache_mb=256, version=0):
        self.L, self.ds = _L(), dataset
        err = _errbuf()
        self.h = self.L.v9e_open(_b(dataset.path), workers, int(cache_mb * (1 << 20)), version, err, len(err))
        if not self.h:
            raise LayoutError(err.value.decode(errors="replace"))
        self.version, self.nrows, ns = self.L.v9e_version(self.h), self.L.v9e_nrows(self.h), self.L.v9e_nsegments(self.h)
        self.files = [self.L.v9e_segment_file(self.h, i).decode() for i in range(ns)]
        self.bounds = np.cumsum([0] + [self.L.v9e_segment_rows(self.h, i) for i in range(ns)]).astype(np.int64)
        self.names = [self._col_name(i) for i in range(self.L.v9e_ncols(self.h))] if ns else []
        self.names = [n for n in self.names if not n.startswith("\x00")]
        self._info = {}

    def _col_name(self, i):
        n = ctypes.c_uint32()
        p = self.L.v9e_col_name(self.h, i, ctypes.byref(n))
        return ctypes.string_at(p, n.value).decode()

    def _col(self, name):
        """(index, kind, validity column, unit/scale parameter, count, numpy dtype) of a column, from the engine."""
        r = self._info.get(name)
        if r is None:
            b, ci = name.encode(), fast._ColInfo()
            if self.L.v9e_col_find(self.h, b, len(b), ctypes.byref(ci)):
                raise KeyError(name)
            r = self._info[name] = (ci.index, ci.kind, ci.valid, ci.param, ci.count, CODE_DT[ci.dtype])
        return r

    @staticmethod
    def _where(col_name, v, is_time):
        """One condition as a V9Where. Only argument plumbing happens here (Python object -> int / float / bytes); conversion to physical values, datetime
        parsing and unit conversion, scaled decimals and string-table lookups run in C."""
        b = col_name.encode()
        w = fast._Where(b, len(b), 0, 0, 0.0, None, 0, -1)
        w._keep = b
        if v is None:
            return w
        if isinstance(v, np.datetime64):
            w.vt, w.i = fast.W_TIME, int(v.astype("i8"))
            w.unit = _UNIT_IDX.get(np.datetime_data(v.dtype)[0], -1)
            if w.unit < 0:                                                       # generic datetime64 (NaT): no unit
                w.unit = -1
        elif is_time and hasattr(v, "isoformat"):
            v = v.isoformat()
        if w.vt == fast.W_TIME:
            return w
        if isinstance(v, str):
            try:
                s = v.encode()
            except UnicodeEncodeError:
                w.vt = fast.W_NEVER
                return w
            w.vt, w.s, w.slen, w._keep2 = fast.W_STR, s, len(s), s
        elif isinstance(v, (bool, np.bool_)):
            w.vt, w.i = fast.W_BOOL, int(v)
        elif isinstance(v, (int, np.integer)):
            if not -(1 << 63) <= int(v) < 1 << 63:
                w.vt = fast.W_NEVER
            else:
                w.vt, w.i = fast.W_INT, int(v)
        elif isinstance(v, (float, np.floating)):
            w.vt, w.d = fast.W_FLOAT, float(v)
        else:
            w.vt = fast.W_NEVER
        return w

    def rows_many(self, wheres):
        """Global row ids (ascending int64) of each `where` ({column: value}, None matches nulls); all segments and queries run at once on the workers.
        Predicate translation (scaled decimals, datetimes, text lookups in every segment's string table, nulls) happens in C."""
        nq = len(wheres)
        conds, nw = [], []
        for where in wheres:
            where = where or {}
            nw.append(len(where))
            for name, v in where.items():
                _, kind, _, param, _, _ = self._col(name)
                conds.append(self._where(name, v, kind == vt.K_DATETIME))
        W = (fast._Where * max(1, len(conds)))(*conds)
        rows = (ctypes.POINTER(ctypes.c_uint64) * max(1, nq))()
        counts = (ctypes.c_uint64 * max(1, nq))()
        err = _errbuf()
        _check(self.L.v9e_query_many(self.h, nq, (ctypes.c_uint32 * max(1, nq))(*nw), W, rows, counts, err, len(err)), err)
        out = []
        for q in range(nq):
            out.append(np.ctypeslib.as_array(rows[q], (counts[q],)).astype(np.int64) if counts[q] else np.empty(0, np.int64))
            self.L.v9_free(rows[q])
        return out

    def rows(self, where):
        return self.rows_many([where])[0]

    def count(self, where=None):
        return self.nrows if not where else len(self.rows(where))

    # -- values
    def _take_text(self, col, rows, valid=None, arrow=False):
        r = np.ascontiguousarray(rows, dtype=np.uint64)
        off, data, ln, err = ctypes.POINTER(ctypes.c_uint64)(), ctypes.POINTER(ctypes.c_uint8)(), ctypes.c_uint64(), _errbuf()
        _check(self.L.v9e_take_text(self.h, col, r.ctypes.data_as(ctypes.POINTER(ctypes.c_uint64)), len(r), ctypes.byref(off), ctypes.byref(data), ctypes.byref(ln), err, len(err)), err)
        try:
            offsets = np.ctypeslib.as_array(off, (len(r) + 1,)).astype(np.int64)
            body = ctypes.string_at(data, ln.value)
        finally:
            self.L.v9_free(off)
            self.L.v9_free(data)
        try:
            import pyarrow as pa
            bitmap = pa.py_buffer(np.packbits(valid, bitorder="little")) if valid is not None else None
            nulls = int((~valid).sum()) if valid is not None else 0
            arr = pa.Array.from_buffers(pa.large_string(), len(r), [bitmap, pa.py_buffer(offsets), pa.py_buffer(body)], null_count=nulls)
            return arr if arrow else arr.to_numpy(zero_copy_only=False)
        except ImportError:
            if arrow:
                raise
            out = np.empty(len(r), dtype=object)
            out[:] = [body[a:b].decode() for a, b in zip(offsets[:-1].tolist(), offsets[1:].tolist())]
            return out

    def _column_at(self, name, rows, text="object"):
        """Values of `name` at ascending global rows (all rows when `rows` is None). Everything is decoded by the engine in C (gathers, scaled doubles,
        null masks, string tables); this only wraps the buffers: text goes through the C string-table gather, as Arrow arrays or object arrays."""
        i, kind, vc, param, count, pdt = self._col(name)
        n = int(self.nrows) if rows is None else len(rows)
        r = None if rows is None else np.ascontiguousarray(rows, dtype=np.uint64)
        rp = None if r is None else r.ctypes.data_as(ctypes.POINTER(ctypes.c_uint64))
        mask = np.zeros(n, np.uint8) if vc != fast.NO_COL else None
        if kind == vt.K_TEXT:
            rr = np.arange(n, dtype=np.uint64) if r is None else r
            valid = None
            if mask is not None:
                err = _errbuf()
                _check(self.L.v9e_logical(self.h, vc, rr.ctypes.data_as(ctypes.POINTER(ctypes.c_uint64)), n, mask.ctypes.data, n, None, err, len(err)), err)
                valid = mask.astype(bool)
            if text == "arrow":
                return self._take_text(i, rr, valid, arrow=True)         # a pyarrow large_string array: no Python str objects are created
            out = self._take_text(i, rr) if count else np.array([None] * n, dtype=object)
            if valid is not None:
                out = out.copy()
                out[~valid] = None
            return out
        if kind == vt.K_SCALED:
            dt = np.dtype("f8")
        else:
            dt = pdt
        out = np.empty(n, dt)
        err = _errbuf()
        _check(self.L.v9e_logical(self.h, i, rp, n, out.ctypes.data, out.nbytes, mask.ctypes.data if mask is not None else None, err, len(err)), err)
        if kind == vt.K_BOOL:
            out = out.view(bool)
        elif kind == vt.K_DATETIME:
            out = out.view(f"M8[{vt.UNITS[param]}]")
            return out
        return np.ma.MaskedArray(out, mask=mask.view(bool)) if mask is not None else out

    def select(self, columns=None, where=None, text="object"):
        """{column: array} of the rows matching `where` (all rows when None). text="arrow": text columns come back as pyarrow arrays instead of
        NumPy object arrays of Python strings (creating the Python strings is the slow part for long text, and holds the GIL)."""
        return self.select_many([(columns, where)], text)[0]

    def select_many(self, queries, text="object"):
        """[(columns, where), ...] -> [{column: array}, ...]; the matching rows of all queries are found together on the workers."""
        idx = [i for i, (_, w) in enumerate(queries) if w]
        found = dict(zip(idx, self.rows_many([queries[i][1] for i in idx]))) if idx else {}
        res = []
        for i, (cols, where) in enumerate(queries):
            cols = list(cols) if cols else self.names
            res.append({c: self._column_at(c, found[i], text) for c in cols} if where else self.read(cols, text))
        return res

    def read(self, columns=None, text="object"):
        """Whole columns, read by the engine (segments in parallel, through the cache)."""
        cols = list(columns) if columns else self.names
        return {c: self._column_at(c, None, text) for c in cols}

    def stats(self):
        s = (ctypes.c_uint64 * 8)()
        self.L.v9e_stats(self.h, s)
        hits, misses = s[0], s[1]
        return dict(hits=hits, misses=misses, waits=s[2], evictions=s[3], used_mb=round(s[4] / 1e6, 2), entries=s[5], tasks=s[6],
                    budget_mb=round(s[7] / 1e6, 2), hit_rate=round(hits / (hits + misses), 3) if hits + misses else 0.0)

    def clear_cache(self):
        self.L.v9e_cache_clear(self.h)

    def close(self):
        if self.h:
            self.L.v9e_close(self.h)
            self.h = None

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()

