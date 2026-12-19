"""Thin Python front end for the C engine (native/vcol9_engine.c): datasets of segments, concurrent writers, a worker pool and a shared cache.

All of the work (worker threads, LRU heap, locks and deadlock detection, optimistic / pessimistic commits, parallel fetch / take / column
reads across segments) runs in C. The reader is a C type (vcol._vcolc.Reader) that also parses the Python arguments and builds the results; this module
only holds the exception classes, the dataset / lock calls (ctypes into the same extension) and builds segments with the writer.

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

from . import core, fast, table as vt
from .core import LayoutError

ERR, DEADLOCK, TIMEOUT, CONFLICT, SCHEMA = -1, -2, -3, -4, -5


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
        columns = self._decimal_scales(columns)
        try:
            vt.write_table(columns, tmp, **write_kw)
            with vt.Table(tmp) as t:
                if t.perm_col is not None:
                    raise ValueError("clustered files cannot be dataset segments")
            with open(tmp, "r+b") as f:                  # Windows commits only a file that is open for writing
                os.fsync(f.fileno())
        except BaseException:
            if os.path.exists(tmp):
                os.remove(tmp)
            raise
        return self._publish_file(tmp, mode, txn, timeout, max_retries)

    def _publish_file(self, tmp, mode, txn, timeout, max_retries):
        ver, retries, err = ctypes.c_uint64(), ctypes.c_uint32(), _errbuf()
        rc = _L().v9e_publish(_b(self.path), _b(tmp), int(mode == "pessimistic"), txn.id if txn else -1, int(timeout * 1000), max_retries,
                              ctypes.byref(ver), ctypes.byref(retries), err, len(err))
        _check(rc, err)
        return dict(version=ver.value, retries=retries.value)

    def append_container(self, path, mode="optimistic", txn=None, timeout=60.0, max_retries=100000):
        """Adds the segments of a container file (SPEC section 15) to the dataset in one commit: the file is copied into the dataset and each of its segments
        becomes a dataset segment (a byte range of the copy), so a table grown by append_chunk can be queried by the worker pool and the cache. The container
        must have the dataset's columns. A container with one column group is copied as it is. One with several (columns added later with add_columns: their
        segments cover other row ranges) is rewritten as one plain segment, streaming, because a dataset segment is one file holding every column. The original
        file is not touched. Returns {version, retries}."""
        import shutil
        from . import container
        if mode not in ("optimistic", "pessimistic"):
            raise ValueError('mode must be "optimistic" or "pessimistic"')
        with container.read_lock(path):
            if not container.is_container(path):
                raise LayoutError("not a container: use append for column data")
            tr = container.read_trailer(path)
            if tr["ngroups"] != 1:
                tmp = os.path.join(self.path, f".seg-{uuid.uuid4().hex}.part")
                try:
                    vt._rewrite(path, lambda: iter(()), tmp, None, "default", ("bss", "delta", "bits"), None, None)
                    with open(tmp, "r+b") as f:
                        os.fsync(f.fileno())
                except BaseException:
                    if os.path.exists(tmp):
                        os.remove(tmp)
                    raise
                return self._publish_file(tmp, mode, txn, timeout, max_retries)
            segs = sorted(tr["segments"], key=lambda s: s["row_start"])
            tmp = os.path.join(self.path, f".seg-{uuid.uuid4().hex}.part")
            try:
                with open(path, "rb") as src, open(tmp, "wb") as dst:
                    shutil.copyfileobj(src, dst, 1 << 20)
                    dst.flush()
                    os.fsync(dst.fileno())
            except BaseException:
                if os.path.exists(tmp):
                    os.remove(tmp)
                raise
        n = len(segs)
        offs, lens = (ctypes.c_uint64 * n)(*[s["off"] for s in segs]), (ctypes.c_uint64 * n)(*[s["len"] for s in segs])
        ver, retries, err = ctypes.c_uint64(), ctypes.c_uint32(), _errbuf()
        rc = _L().v9e_publish_ranges(_b(self.path), _b(tmp), n, offs, lens, int(mode == "pessimistic"), txn.id if txn else -1, int(timeout * 1000), max_retries,
                                     ctypes.byref(ver), ctypes.byref(retries), err, len(err))
        _check(rc, err)
        return dict(version=ver.value, retries=retries.value)

    def _decimal_scales(self, columns):
        """Decimal columns (decimal.Decimal values) of a new segment get the number of decimal places the dataset already has for that column (segments must
        agree); a column the dataset does not have yet gets the places its values need."""
        found = {}
        for k, v in columns.items():
            if isinstance(v, (list, tuple)) or (isinstance(v, np.ndarray) and v.dtype == object):
                d = core.decimal_column(v)
                if d is not None:
                    found[k] = v
        if not found:
            return columns
        have = {}
        try:
            with self.reader(workers=1, cache_mb=0, warm=False) as rd:
                first = rd.files[0] if len(rd.files) else None
            if first:
                with vt.Table(first if os.path.isabs(first) else os.path.join(self.path, first)) as t:
                    for n in t.names:
                        e = t._rec(n)[1]
                        if e["kind"] == core.K_DECIMAL:
                            have[n] = e["param"]
        except (OSError, ValueError, RuntimeError):
            pass
        out = dict(columns)
        for k, v in found.items():
            out[k] = core.decimal_column(v, scale=have.get(k))
        return out

    def vacuum(self, keep_versions=3):
        n, err = ctypes.c_uint32(), _errbuf()
        _check(_L().v9e_vacuum(_b(self.path), keep_versions, ctypes.byref(n), err, len(err)), err)
        return n.value

    def reader(self, workers=0, cache_mb=256, version=0, warm=True, warm_fraction=0.5, warm_columns=None):
        """A snapshot reader (the C type vcol._vcolc.Reader): `workers` C threads (0 = one per CPU), a heap of `cache_mb` MB (0 = no cache).
        rows / rows_many / count / select / select_many / read / stats / clear_cache / close; arguments are parsed and results (NumPy arrays, masked arrays,
        Arrow large_string arrays or str objects) are built in C.
        warm=True (default): opening is the slow, one-time stage. Every segment's file handles, column types, block tables and zone maps are loaded, every block
        is checked once (CRC), dictionaries and string tables are decoded, and decoded columns are loaded into the heap; queries after that read cached or
        memory-mapped data only. reader.warmed says what was loaded; reader.warm() repeats it; warm=False opens lazily.
        warm_fraction: share of the heap the preloaded columns may use. warm_columns: names preloaded first; the rest follow from the smallest up.
        warm="lazy-verify": opens fast (no block check, no column preloaded: reader.warm() loads them later); a background thread checks every block, reader.verification() says 'running' / 'ok' / 'corrupt',
        and once corruption is found every call of the reader raises LayoutError."""
        return fast.ext().Reader(self.path, workers, cache_mb, version, warm, warm_fraction, warm_columns)
