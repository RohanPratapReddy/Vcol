"""ctypes front end for the C reader (native/vcol9_read.c). Same interface as core.Reader for what table.Table needs."""
import ctypes
import os
import shutil
import subprocess
import sys

import numpy as np

from .core import LayoutError  # noqa: F401  (one exception class for both readers)

HERE = os.path.dirname(os.path.abspath(__file__))           # the package directory
ROOT = os.path.dirname(HERE)                                  # the project directory (only in a source checkout)
SKIP_CRC = 1
NO_COL = 0xFFFFFFFF
DT = {1: "i1", 2: "i2", 3: "i4", 4: "i8", 5: "u1", 6: "u2", 7: "u4", 8: "u8", 9: "f4", 10: "f8"}


class Unavailable(Exception):
    pass


def available():
    """True when the C reader can be used (the library exists or can be built, and libzstd can be loaded)."""
    try:
        lib()
        return True
    except Unavailable:
        return False


class _Pred(ctypes.Structure):
    _fields_ = [("col", ctypes.c_uint32), ("is_float", ctypes.c_int), ("i", ctypes.c_int64), ("d", ctypes.c_double)]


class _WCol(ctypes.Structure):
    _fields_ = [("name", ctypes.c_char_p), ("name_len", ctypes.c_uint32), ("dtype", ctypes.c_int), ("data", ctypes.c_void_p)]


class _WExt(ctypes.Structure):
    _fields_ = [("col", ctypes.c_uint32), ("kind", ctypes.c_uint32), ("param", ctypes.c_int32), ("valid_col", ctypes.c_uint32), ("count", ctypes.c_uint32),
                ("blob", ctypes.c_void_p), ("blob_len", ctypes.c_uint64), ("compress", ctypes.c_int)]


class _WOpts(ctypes.Structure):
    _fields_ = [("level", ctypes.c_int), ("store_level", ctypes.c_int), ("decide_level", ctypes.c_int), ("allow", ctypes.c_int), ("threads", ctypes.c_uint32)]


_lib = None
_ext = None
SOURCES = ("vcol9_read.c", "vcol9_engine.c", "vcol9_write.c", "vcol9_py.c", "vcol9_read.h", "vcol9_engine.h", "vcol9_write.h")


def _ext_file():
    from importlib.machinery import EXTENSION_SUFFIXES
    for s in EXTENSION_SUFFIXES:
        p = os.path.join(HERE, "_vcolc" + s)
        if os.path.exists(p):
            return p
    return None


def ext():
    """The C extension module (vcol._vcolc): the writer, the engine reader and the whole Python-object boundary. In a source checkout it is (re)built with make."""
    global _ext
    if _ext is not None:
        return _ext
    srcs = [os.path.join(ROOT, "native", n) for n in SOURCES]
    path = _ext_file()
    if all(os.path.exists(x) for x in srcs) and (path is None or os.path.getmtime(path) < max(os.path.getmtime(x) for x in srcs)):       # source checkout: (re)build
        if shutil.which("make") is None or shutil.which("gcc") is None:
            raise Unavailable("the C extension is missing and no C compiler is available")
        r = subprocess.run(["make", "-C", ROOT, "ext", "PY=" + sys.executable], capture_output=True)
        if r.returncode != 0:
            raise Unavailable("could not build the C extension: " + r.stderr.decode()[-300:])
        path = _ext_file()
    if path is None:
        raise Unavailable("the C extension (vcol._vcolc) is not installed (the Python reader is used instead)")
    try:
        import importlib
        _ext = importlib.import_module("vcol._vcolc")
    except ImportError as e:
        raise Unavailable(str(e))
    return _ext


def lib():
    """The same shared object through ctypes (plain C entry points: the reader of one file, locks, publish); the loader returns the instance the extension
    uses, so there is one set of locks and caches per process."""
    global _lib
    if _lib is not None:
        return _lib
    try:
        L = ctypes.CDLL(ext().__file__)
    except OSError as e:
        raise Unavailable(str(e))
    vp, u32, u64, cp, sz = ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint64, ctypes.c_char_p, ctypes.c_size_t
    sig = {
        "v9_open_path": (vp, [cp, ctypes.c_int, cp, sz]), "v9_close": (None, [vp]), "v9_nrows": (u64, [vp]), "v9_ncols": (u32, [vp]),
        "v9_col_name": (vp, [vp, u32, ctypes.POINTER(u32)]), "v9_col_dtype": (ctypes.c_int, [vp, u32]), "v9_col_itemsize": (ctypes.c_int, [vp, u32]),
        "v9_col_kind": (ctypes.c_int, [vp, u32]), "v9_col_param": (ctypes.c_int32, [vp, u32]), "v9_col_valid": (u32, [vp, u32]),
        "v9_col_count": (u32, [vp, u32]), "v9_read_column": (ctypes.c_int, [vp, u32, vp, u64, cp, sz]),
        "v9_read_columns": (ctypes.c_int, [vp, ctypes.POINTER(u32), u32, ctypes.POINTER(vp), u32, cp, sz]),
        "v9_take": (ctypes.c_int, [vp, u32, ctypes.POINTER(u64), u64, vp, u64, cp, sz]),
        "v9_fetch": (ctypes.c_int, [vp, ctypes.POINTER(_Pred), u32, ctypes.POINTER(ctypes.POINTER(u64)), ctypes.POINTER(u64), cp, sz]),
        "v9_ext_blob": (ctypes.c_int, [vp, u32, ctypes.POINTER(ctypes.POINTER(ctypes.c_uint8)), ctypes.POINTER(u64), cp, sz]),
        "v9_text_table": (ctypes.c_int, [vp, u32, ctypes.POINTER(ctypes.POINTER(ctypes.c_uint8)), ctypes.POINTER(u64), cp, sz]),
        "v9_text_tables": (ctypes.c_int, [vp, ctypes.POINTER(u32), u32, u32, cp, sz]),
        "v9_text_find": (ctypes.c_int, [vp, u32, cp, u64, ctypes.POINTER(ctypes.c_int64), cp, sz]),
        "v9_set_thread_limit": (None, [u32]),
        "v9w_available": (ctypes.c_int, []),
        "v9w_write": (ctypes.c_int, [cp, ctypes.POINTER(_WCol), u32, u64, ctypes.POINTER(_WExt), u32, ctypes.POINTER(_WOpts), ctypes.POINTER(u64), cp, sz]),
        "v9e_dataset_init": (ctypes.c_int, [cp, cp, sz]),
        "v9e_publish": (ctypes.c_int, [cp, cp, ctypes.c_int, ctypes.c_int, ctypes.c_int, u32, ctypes.POINTER(u64), ctypes.POINTER(u32), cp, sz]),
        "v9e_vacuum": (ctypes.c_int, [cp, u32, ctypes.POINTER(u32), cp, sz]),
        "v9e_txn_begin": (ctypes.c_int, []), "v9e_lock": (ctypes.c_int, [ctypes.c_int, cp, ctypes.c_int, cp, sz]),
        "v9e_unlock_all": (None, [ctypes.c_int]), "v9e_lock_stats": (None, [ctypes.POINTER(u64)]),
        "v9_verify": (ctypes.c_int, [vp, cp, sz]), "v9_free": (None, [vp]), "v9_have_zstd": (ctypes.c_int, []),
    }
    for name, (res, args) in sig.items():
        f = getattr(L, name)
        f.restype, f.argtypes = res, args
    if not L.v9_have_zstd():
        raise Unavailable("libzstd.so.1 was not found (the Python reader is used instead)")
    _lib = L
    return L


class _Part:
    def __init__(self, dtype):
        self.dtype, self.pack = np.dtype(dtype), 0


class CoreC:
    """Physical-column access through the C reader."""

    def __init__(self, path, crc=True):
        self.L = lib()
        os.stat(path)                                   # a missing or unreadable path is an OSError (FileNotFoundError, PermissionError), as with the Python reader
        self.err = ctypes.create_string_buffer(300)
        self.h = self.L.v9_open_path(os.fsencode(path), 0 if crc else SKIP_CRC, self.err, len(self.err))
        if not self.h:
            raise LayoutError(self.err.value.decode())
        L, h = self.L, self.h
        self.nrows, n = int(L.v9_nrows(h)), L.v9_ncols(h)
        self.names, self.idx, self.parts, self.ext = [], {}, [], {}
        for i in range(n):
            ln = ctypes.c_uint32()
            p = L.v9_col_name(h, i, ctypes.byref(ln))
            name = ctypes.string_at(p, ln.value).decode()
            self.names.append(name)
            self.idx[name] = i
            self.parts.append(_Part(DT[L.v9_col_dtype(h, i)]))
            kind, valid = L.v9_col_kind(h, i), L.v9_col_valid(h, i)
            if kind or valid != NO_COL:
                self.ext[i] = dict(kind=kind, param=L.v9_col_param(h, i), valid=valid, count=L.v9_col_count(h, i))

    def _check(self, rc):
        if rc != 0:
            raise LayoutError(self.err.value.decode())

    def close(self):
        if self.h:
            self.L.v9_close(self.h)
            self.h = None

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()

    def blob(self, rec):
        raise NotImplementedError

    def text_blob(self, i):
        out, ln = ctypes.POINTER(ctypes.c_uint8)(), ctypes.c_uint64()
        self._check(self.L.v9_ext_blob(self.h, i, ctypes.byref(out), ctypes.byref(ln), self.err, len(self.err)))
        try:
            return ctypes.string_at(out, ln.value)
        finally:
            self.L.v9_free(out)

    def text_table(self, i):
        """Verified string table as a read-only buffer owned by the open file (valid until close)."""
        out, ln = ctypes.POINTER(ctypes.c_uint8)(), ctypes.c_uint64()
        self._check(self.L.v9_text_table(self.h, i, ctypes.byref(out), ctypes.byref(ln), self.err, len(self.err)))
        return memoryview((ctypes.c_uint8 * ln.value).from_address(ctypes.addressof(out.contents))).toreadonly() if ln.value else memoryview(b"")

    def text_tables(self, ids, threads=0):
        """Prepares (decodes, verifies, caches) the string tables of several text columns on several threads. The GIL is released meanwhile."""
        arr = (ctypes.c_uint32 * len(ids))(*ids)
        err = ctypes.create_string_buffer(300)
        if self.L.v9_text_tables(self.h, arr, len(ids), threads, err, len(err)) != 0:
            raise LayoutError(err.value.decode())

    def text_find(self, i, key):
        """Index of the string `key` (bytes) in the sorted table, or -1."""
        idx = ctypes.c_int64()
        rc = self.L.v9_text_find(self.h, i, key, len(key), ctypes.byref(idx), self.err, len(self.err))
        if rc < 0:
            raise LayoutError(self.err.value.decode())
        return idx.value if rc else -1

    def verify(self):
        self._check(self.L.v9_verify(self.h, self.err, len(self.err)))
        return True

    def column(self, name):
        return self.columns([name])[name]            # block-parallel even for one column

    def columns(self, names, threads=0):
        """Several physical columns decoded in parallel."""
        ids = [self.idx[n] for n in names]
        outs = [np.empty(self.nrows, self.parts[i].dtype) for i in ids]
        arr = (ctypes.c_uint32 * len(ids))(*ids)
        ptrs = (ctypes.c_void_p * len(ids))(*[o.ctypes.data for o in outs])
        self._check(self.L.v9_read_columns(self.h, arr, len(ids), ptrs, threads, self.err, len(self.err)))
        return dict(zip(names, outs))

    def take(self, name, rows):
        i = self.idx[name]
        rows = np.ascontiguousarray(rows, dtype=np.uint64)
        out = np.empty(len(rows), self.parts[i].dtype)
        self._check(self.L.v9_take(self.h, i, rows.ctypes.data_as(ctypes.POINTER(ctypes.c_uint64)), len(rows), out.ctypes.data, out.nbytes, self.err, len(self.err)))
        return out

    def fetch(self, preds):
        ps = []
        for name, v in preds.items():
            i = self.idx[name]
            isf = self.parts[i].dtype.kind == "f"
            try:
                if isinstance(v, float) or isf:
                    ps.append(_Pred(i, 1, 0, float(v)))
                else:
                    ps.append(_Pred(i, 0, int(v), 0.0))
            except (OverflowError, ValueError):
                return np.empty(0, np.int64)
        arr = (_Pred * max(1, len(ps)))(*ps)
        rows, cnt = ctypes.POINTER(ctypes.c_uint64)(), ctypes.c_uint64()
        self._check(self.L.v9_fetch(self.h, arr, len(ps), ctypes.byref(rows), ctypes.byref(cnt), self.err, len(self.err)))
        try:
            return np.ctypeslib.as_array(rows, (cnt.value,)).astype(np.int64) if cnt.value else np.empty(0, np.int64)
        finally:
            self.L.v9_free(rows)


def writer_available():
    """True when the C segment writer can be used."""
    try:
        return bool(lib().v9w_available())
    except Unavailable:
        return False


def write_physical(path, columns, ext, level, store_level, allow, threads=0, decide_level=-1):
    """Writes a VCL9 file from physical columns with the C writer.
    columns: [(name, ndarray)] (all one length, dtype in DT); ext: [(col_idx, kind, param, valid_idx, count, blob bytes, compress)].
    level < 0: profile "zero" (every block stored raw). Returns the file size."""
    L = lib()
    codes = {v: k for k, v in DT.items()}
    n = len(columns[0][1])
    keep, arr = [], (_WCol * len(columns))()
    for i, (name, a) in enumerate(columns):
        a = np.ascontiguousarray(a)
        if a.dtype.byteorder == ">":
            a = a.astype(a.dtype.newbyteorder("<"))
        nb = name.encode()
        keep += [a, nb]
        arr[i] = _WCol(nb, len(nb), codes[a.dtype.str.lstrip("<|=")], a.ctypes.data)
    earr = (_WExt * max(1, len(ext)))()
    for i, (ci, kind, param, vidx, count, blob, compress) in enumerate(ext):
        keep.append(blob)
        earr[i] = _WExt(ci, kind, param, vidx, count, ctypes.cast(ctypes.c_char_p(blob), ctypes.c_void_p) if blob else None, len(blob), int(compress))
    opt = _WOpts(level, store_level, decide_level, allow, threads or 0)
    size, err = ctypes.c_uint64(), ctypes.create_string_buffer(300)
    if L.v9w_write(os.fsencode(path), arr, len(columns), n, earr, len(ext), ctypes.byref(opt), ctypes.byref(size), err, len(err)):
        raise LayoutError(err.value.decode(errors="replace"))
    return size.value


# ----------------------------------------------------------------------------- logical write and engine reader: implemented in the C extension (native/vcol9_py.c)
def write_columns(path, columns, level, store_level, allow, threads=0, scale_level=14, raw_text=False, cluster_by=None, decide_level=-1):
    """Writes a VCL9 file from user columns (dict name -> array / list / masked array / Arrow array) with the C writer. level < 0: profile "zero".
    Returns {"file", "rows", "columns"}. Parsing the Python objects and the whole write happen in the extension."""
    return ext().write_columns(os.fspath(path), columns, level, store_level, allow, threads or 0, scale_level, bool(raw_text), cluster_by, decide_level)


def SpillWriter(path, level, store_level, allow, threads=0, scale_level=14, raw_text=False, decide_level=-1, cluster_by=None):
    """push(chunk dict) ... finish(): tables of any size, spilled to disk by C (see native/vcol9_write.c)."""
    return ext().SpillWriter(os.fspath(path), level, store_level, allow, threads or 0, scale_level, bool(raw_text), decide_level, cluster_by)
