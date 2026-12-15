"""ctypes front end for the C reader (native/vcol9_read.c). Same interface as core.Reader for what table.Table needs."""
import ctypes
import os
import shutil
import subprocess

import numpy as np

from .core import LayoutError  # noqa: F401  (one exception class for both readers)

HERE = os.path.dirname(os.path.abspath(__file__))           # the package directory
ROOT = os.path.dirname(HERE)                                  # the project directory (only in a source checkout)
LIB = os.path.join(HERE, "libvcol9.so")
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


W_NULL, W_INT, W_FLOAT, W_STR, W_BOOL, W_TIME, W_NEVER = range(7)             # V9W_* of vcol9_engine.h


class _ColInfo(ctypes.Structure):
    _fields_ = [("index", ctypes.c_uint32), ("valid", ctypes.c_uint32), ("count", ctypes.c_uint32), ("kind", ctypes.c_int), ("dtype", ctypes.c_int),
                ("itemsize", ctypes.c_int), ("param", ctypes.c_int)]


class _Where(ctypes.Structure):
    _fields_ = [("col", ctypes.c_char_p), ("col_len", ctypes.c_uint32), ("vt", ctypes.c_int), ("i", ctypes.c_int64), ("d", ctypes.c_double),
                ("s", ctypes.c_char_p), ("slen", ctypes.c_uint64), ("unit", ctypes.c_int)]


class _WCol(ctypes.Structure):
    _fields_ = [("name", ctypes.c_char_p), ("name_len", ctypes.c_uint32), ("dtype", ctypes.c_int), ("data", ctypes.c_void_p)]


class _WExt(ctypes.Structure):
    _fields_ = [("col", ctypes.c_uint32), ("kind", ctypes.c_uint32), ("param", ctypes.c_int32), ("valid_col", ctypes.c_uint32), ("count", ctypes.c_uint32),
                ("blob", ctypes.c_void_p), ("blob_len", ctypes.c_uint64), ("compress", ctypes.c_int)]


class _WOpts(ctypes.Structure):
    _fields_ = [("level", ctypes.c_int), ("store_level", ctypes.c_int), ("decide_level", ctypes.c_int), ("allow", ctypes.c_int), ("threads", ctypes.c_uint32)]


class _TCol(ctypes.Structure):
    _fields_ = [("name", ctypes.c_char_p), ("name_len", ctypes.c_uint32), ("kind", ctypes.c_int), ("dtype", ctypes.c_int), ("unit", ctypes.c_int),
                ("data", ctypes.c_void_p), ("valid", ctypes.c_void_p), ("valid_bits", ctypes.c_void_p), ("offsets", ctypes.c_void_p),
                ("text", ctypes.c_void_p), ("width", ctypes.c_uint32)]


class _TOpts(ctypes.Structure):
    _fields_ = [("w", _WOpts), ("raw_text", ctypes.c_int), ("cluster_col", ctypes.c_int), ("scale_level", ctypes.c_int), ("spill_above", ctypes.c_uint64)]


_lib = None


def lib():
    global _lib
    if _lib is not None:
        return _lib
    srcs = [os.path.join(ROOT, "native", n) for n in ("vcol9_read.c", "vcol9_engine.c", "vcol9_write.c", "vcol9_read.h", "vcol9_engine.h", "vcol9_write.h")]
    if all(os.path.exists(x) for x in srcs) and (not os.path.exists(LIB) or os.path.getmtime(LIB) < max(os.path.getmtime(x) for x in srcs)):    # source checkout: (re)build
        if shutil.which("make") is None or shutil.which("gcc") is None:
            raise Unavailable("libvcol9.so is missing and no C compiler is available")
        r = subprocess.run(["make", "-C", ROOT, "vcol/libvcol9.so"], capture_output=True)
        if r.returncode != 0:
            raise Unavailable("could not build libvcol9.so: " + r.stderr.decode()[-300:])
    if not os.path.exists(LIB):
        raise Unavailable("libvcol9.so is not installed (the Python reader is used instead)")
    try:
        L = ctypes.CDLL(LIB)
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
        "v9s_open": (vp, [cp, ctypes.POINTER(_TOpts)]), "v9s_push": (ctypes.c_int, [vp, ctypes.POINTER(_TCol), u32, u64, cp, sz]),
        "v9s_finish": (ctypes.c_int, [vp, ctypes.POINTER(u64), cp, sz]), "v9s_abort": (None, [vp]),
        "v9t_write": (ctypes.c_int, [cp, ctypes.POINTER(_TCol), u32, u64, ctypes.POINTER(_TOpts), ctypes.POINTER(u64), cp, sz]),
        "v9w_write": (ctypes.c_int, [cp, ctypes.POINTER(_WCol), u32, u64, ctypes.POINTER(_WExt), u32, ctypes.POINTER(_WOpts), ctypes.POINTER(u64), cp, sz]),
        "v9e_dataset_init": (ctypes.c_int, [cp, cp, sz]),
        "v9e_publish": (ctypes.c_int, [cp, cp, ctypes.c_int, ctypes.c_int, ctypes.c_int, u32, ctypes.POINTER(u64), ctypes.POINTER(u32), cp, sz]),
        "v9e_vacuum": (ctypes.c_int, [cp, u32, ctypes.POINTER(u32), cp, sz]),
        "v9e_txn_begin": (ctypes.c_int, []), "v9e_lock": (ctypes.c_int, [ctypes.c_int, cp, ctypes.c_int, cp, sz]),
        "v9e_unlock_all": (None, [ctypes.c_int]), "v9e_lock_stats": (None, [ctypes.POINTER(u64)]),
        "v9e_open": (vp, [cp, u32, u64, u64, cp, sz]), "v9e_close": (None, [vp]), "v9e_version": (u64, [vp]), "v9e_nrows": (u64, [vp]),
        "v9e_nsegments": (u32, [vp]), "v9e_segment_rows": (u64, [vp, u32]), "v9e_segment_file": (cp, [vp, u32]),
        "v9e_fetch": (ctypes.c_int, [vp, ctypes.POINTER(_Pred), u32, ctypes.POINTER(ctypes.POINTER(u64)), ctypes.POINTER(u64), cp, sz]),
        "v9e_fetch_jobs": (ctypes.c_int, [vp, u32, ctypes.POINTER(u32), ctypes.POINTER(_Pred), ctypes.POINTER(u32), ctypes.POINTER(ctypes.POINTER(u64)),
                                          ctypes.POINTER(u64), cp, sz]),
        "v9e_take": (ctypes.c_int, [vp, u32, ctypes.POINTER(u64), u64, vp, u64, cp, sz]),
        "v9e_take_text": (ctypes.c_int, [vp, u32, ctypes.POINTER(u64), u64, ctypes.POINTER(ctypes.POINTER(u64)), ctypes.POINTER(ctypes.POINTER(ctypes.c_uint8)),
                                         ctypes.POINTER(u64), cp, sz]),
        "v9e_logical": (ctypes.c_int, [vp, u32, ctypes.POINTER(u64), u64, vp, u64, vp, cp, sz]),
        "v9e_text_find": (ctypes.c_int, [vp, u32, cp, u64, ctypes.POINTER(ctypes.c_int64), cp, sz]),
        "v9e_ncols": (u32, [vp]), "v9e_col_name": (vp, [vp, u32, ctypes.POINTER(u32)]),
        "v9e_col_find": (ctypes.c_int, [vp, cp, u32, ctypes.POINTER(_ColInfo)]),
        "v9e_query_many": (ctypes.c_int, [vp, u32, ctypes.POINTER(u32), ctypes.POINTER(_Where), ctypes.POINTER(ctypes.POINTER(u64)), ctypes.POINTER(u64), cp, sz]),
        "v9e_read_column": (ctypes.c_int, [vp, u32, vp, u64, cp, sz]),
        "v9e_stats": (None, [vp, ctypes.POINTER(u64)]), "v9e_cache_clear": (None, [vp]),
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


# ----------------------------------------------------------------------------- logical write: arrays in, file out (everything else is in C)
_N_TEXT, _N_NUM, _N_BOOL, _N_DT, _N_ARROW, _N_UCS4 = 0, 1, 2, 3, 4, 5
_UNITS = ["Y", "M", "W", "D", "h", "m", "s", "ms", "us", "ns"]


def _addr(a):
    return a.ctypes.data if len(a) else None


_pyl = None


def _py():
    """The library loaded as PyDLL (the GIL stays held during calls) for v9p_strings, which reads Python objects through CPython's stable-ABI function pointers."""
    global _pyl
    if _pyl is None:
        L = ctypes.PyDLL(LIB)
        L.v9p_strings.restype = ctypes.c_int
        L.v9p_strings.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p,
                                  ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(ctypes.c_uint64)]
        api = ctypes.pythonapi
        L._utf8 = ctypes.cast(api.PyUnicode_AsUTF8AndSize, ctypes.c_void_p).value
        L._clear = ctypes.cast(api.PyErr_Clear, ctypes.c_void_p).value
        _pyl = L
    return _pyl


class _Owned:
    """A malloc'ed block of the C library, freed with the object."""
    def __init__(self, ptr):
        self.ptr = ptr

    def __del__(self):
        if self.ptr:
            lib().v9_free(ctypes.c_void_p(self.ptr))


def _strings_in_c(a, valid, keep):
    """(offsets address, text address, validity or None) of an object array holding only str / None, converted by C from the PyObject pointers; None when
    some item is of another type or every item is null (the generic path decides then)."""
    n = len(a)
    if not n:
        return None
    a = np.ascontiguousarray(a)
    L = _py()
    ok = np.empty(n, np.uint8)
    sel = None if valid is None else np.ascontiguousarray(valid, dtype=np.uint8)
    off, txt, nv = ctypes.c_void_p(), ctypes.c_void_p(), ctypes.c_uint64()
    rc = L.v9p_strings(a.ctypes.data, n, id(None), L._utf8, L._clear, None if sel is None else sel.ctypes.data, ok.ctypes.data, ctypes.byref(off), ctypes.byref(txt), ctypes.byref(nv))
    if rc:
        if rc < 0:
            raise MemoryError("out of memory")
        return None
    keep += [_Owned(off.value), _Owned(txt.value), a, ok, sel]
    if nv.value == 0:
        return None
    return off.value, txt.value, (None if nv.value == n else ok)


def _numbers_in_c(name, a, valid, keep):
    """A _TCol for an object array / list of int, float, bool and None, converted by C from the PyObject pointers (None: another type is present, an int is
    too large, every item is null, or this is a free-threaded build: NumPy decides then)."""
    import sysconfig
    n = len(a)
    if not n or sysconfig.get_config_var("Py_GIL_DISABLED"):
        return None
    L = _py()
    if not hasattr(L, "_nsig"):
        L.v9p_numbers.restype = ctypes.c_int
        L.v9p_numbers.argtypes = [ctypes.c_void_p, ctypes.c_uint64] + [ctypes.c_void_p] * 9 + [ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(ctypes.c_uint64)]
        api = ctypes.pythonapi
        L._long = ctypes.cast(api.PyLong_AsLongLongAndOverflow, ctypes.c_void_p).value
        L._float = ctypes.cast(api.PyFloat_AsDouble, ctypes.c_void_p).value
        L._nsig = True
    a = np.ascontiguousarray(a)
    ok = np.empty(n, np.uint8)
    sel = None if valid is None else np.ascontiguousarray(valid, dtype=np.uint8)
    kind, data, nv = ctypes.c_int(), ctypes.c_void_p(), ctypes.c_uint64()
    rc = L.v9p_numbers(a.ctypes.data, n, id(None), id(bool), id(int), id(float), L._long, L._float, L._clear, None if sel is None else sel.ctypes.data, ok.ctypes.data,
                       ctypes.byref(kind), ctypes.byref(data), ctypes.byref(nv))
    if rc < 0:
        raise MemoryError("out of memory")
    if rc:
        return None
    keep.append(_Owned(data.value))
    keep += [a, ok, sel]
    if nv.value == 0:
        return None
    nb = name.encode()
    vp = _vp(None if nv.value == n else ok, keep)
    kd = kind.value
    return _TCol(nb, len(nb), _N_BOOL if kd == 1 else _N_NUM, 0 if kd == 1 else (4 if kd == 2 else 10), 0, data.value, vp, None, None, None, 0)


def _column(name, v, keep):
    """One user column -> _TCol. Only buffer plumbing: NumPy dtypes, masks, and pyarrow (when present) to hand Python strings over as UTF-8."""
    from .core import DT_CODES
    valid = None
    if isinstance(v, np.ma.MaskedArray):
        m = np.ma.getmaskarray(v)
        valid = ~m if m.any() else None
        a = np.ma.getdata(v)
    elif isinstance(v, np.ndarray):
        a = v
    else:
        a = np.asarray(v, dtype=object) if isinstance(v, (list, tuple)) else np.asarray(v)
    if a.ndim != 1:
        raise LayoutError(f"{name}: columns must be one-dimensional")
    if a.dtype == object:
        got = _strings_in_c(a, valid, keep)
        if got is not None:
            nb = name.encode()
            return _TCol(nb, len(nb), _N_ARROW, 0, 0, None, _vp(got[2], keep), None, got[0], got[1], 0)
        got = _numbers_in_c(name, a, valid, keep)
        if got is not None:
            return got
        nn = np.not_equal(a, None)
        if not nn.all():
            valid = nn if valid is None else (valid & nn)
        if len(a) and not nn.any():
            a = np.zeros(len(a), np.int64)                       # every value is null
        else:
            try:
                import pyarrow as pa
                arr = pa.array(a, type=pa.large_string(), mask=None if valid is None else ~valid)
                bufs = arr.buffers()
                offs = np.frombuffer(bufs[1], dtype=np.int64)[arr.offset:arr.offset + len(a) + 1]
                body = np.frombuffer(bufs[2], dtype=np.uint8) if bufs[2] is not None else np.zeros(1, np.uint8)
                keep += [arr, offs, body]
                return _TCol(name.encode(), len(name.encode()), _N_ARROW, 0, 0, None, _vp(valid, keep), None, _addr(offs), _addr(body), 0)
            except ImportError:
                if len(a) and not all(isinstance(x, str) for x in a[nn] if x is not None):
                    a = np.array(a.tolist())
                else:
                    a = np.where(nn, a, "").astype(str) if valid is not None else a.astype(str)
            except Exception:                                    # not all strings: let NumPy decide the type, like a list of numbers
                try:
                    a = np.array(np.where(nn, a, 0).tolist()) if valid is not None else np.array(a.tolist())
                except Exception as e:
                    raise LayoutError(f"{name}: unsupported object column: {e}")
    nb = name.encode()
    k = a.dtype.kind
    if k in "US":
        if k == "S":
            a = a.astype(str)
        a = np.ascontiguousarray(a.astype(a.dtype.newbyteorder("<")))
        keep.append(a)
        return _TCol(nb, len(nb), _N_UCS4, 0, 0, _addr(a), _vp(valid, keep), None, None, None, max(1, a.dtype.itemsize // 4))
    if k == "b":
        a = np.ascontiguousarray(a).view(np.uint8)
        keep.append(a)
        return _TCol(nb, len(nb), _N_BOOL, 0, 0, _addr(a), _vp(valid, keep), None, None, None, 0)
    if k == "M":
        unit = np.datetime_data(a.dtype)[0]
        if unit not in _UNITS:
            raise LayoutError(f"{name}: unsupported datetime unit {unit}")
        a = np.ascontiguousarray(a).view(np.int64)
        keep.append(a)
        return _TCol(nb, len(nb), _N_DT, 0, _UNITS.index(unit), _addr(a), None, None, None, None, 0)
    if k in "iuf":
        if a.dtype.byteorder == ">":
            a = a.astype(a.dtype.newbyteorder("<"))
        key = a.dtype.str.lstrip("<|=")
        if key not in DT_CODES:
            raise LayoutError(f"{name}: unsupported dtype {a.dtype}")
        a = np.ascontiguousarray(a)
        keep.append(a)
        return _TCol(nb, len(nb), _N_NUM, DT_CODES[key], 0, _addr(a), _vp(valid, keep), None, None, None, 0)
    raise LayoutError(f"{name}: unsupported dtype {a.dtype}")


def _vp(valid, keep):
    if valid is None:
        return None
    v = np.ascontiguousarray(valid, dtype=np.uint8)
    keep.append(v)
    return _addr(v)


def write_columns(path, columns, level, store_level, allow, threads=0, scale_level=14, raw_text=False, cluster_by=None, decide_level=-1):
    """Writes a VCL9 file from user columns (dict name -> array / list / masked array) with the C writer: string tables, ids, validity, datetime ticks,
    exact decimal scaling, clustering and the file itself all happen in C. level < 0: profile "zero". Returns {"file", "rows", "columns"}."""
    L = lib()
    names = list(columns)
    if not names:
        raise LayoutError("empty table")
    keep, cols, nrows = [], (_TCol * len(names))(), None
    for i, nm in enumerate(names):
        if not isinstance(nm, str) or not nm or nm[0] == "\x00":
            raise LayoutError(f"bad column name {nm!r}")
        cols[i] = _column(nm, columns[nm], keep)
        n = len(columns[nm])
        if nrows is None:
            nrows = n
        elif n != nrows:
            raise LayoutError("columns of one chunk have different lengths")
    if not nrows:
        raise LayoutError("empty table")
    cc = -1
    if cluster_by is not None:
        if cluster_by not in columns:
            raise LayoutError(f"cluster_by column {cluster_by!r} not found")
        cc = names.index(cluster_by)
    opt = _TOpts(_WOpts(level, store_level, decide_level, allow, threads or 0), int(raw_text), cc, scale_level, 0)
    size, err = ctypes.c_uint64(), ctypes.create_string_buffer(300)
    if L.v9t_write(os.fsencode(path), cols, len(names), nrows, ctypes.byref(opt), ctypes.byref(size), err, len(err)):
        raise LayoutError(err.value.decode(errors="replace"))
    return {"file": size.value, "rows": nrows, "columns": len(names)}


class SpillWriter:
    """Writes a table of any size in C: push() appends chunks (dict name -> array) to spill files next to the output, finish() writes the file from the
    mapped spill files. Memory use does not grow with the table (the operating system pages the spill files)."""

    def __init__(self, path, level, store_level, allow, threads=0, scale_level=14, raw_text=False, decide_level=-1, cluster_by=None):
        self.L, self.path, self.rows, self.names, self.h = lib(), path, 0, None, None
        self.args, self.cluster_by = (level, store_level, decide_level, allow, threads or 0, scale_level, int(raw_text)), cluster_by

    def _open(self, names):
        level, store_level, decide_level, allow, threads, scale_level, raw = self.args
        cc = -1
        if self.cluster_by is not None:
            if self.cluster_by not in names:
                raise LayoutError(f"cluster_by column {self.cluster_by!r} not found")
            cc = names.index(self.cluster_by)
        opt = _TOpts(_WOpts(level, store_level, decide_level, allow, threads), raw, cc, scale_level, 0)
        self.h = self.L.v9s_open(os.fsencode(self.path), ctypes.byref(opt))
        if not self.h:
            raise LayoutError("out of memory")

    def push(self, columns):
        names = list(columns)
        if not names:
            raise LayoutError("empty table")
        if self.h is None:
            self._open(names)
        keep, cols, n = [], (_TCol * len(names))(), None
        for i, nm in enumerate(names):
            if not isinstance(nm, str) or not nm or nm[0] == "\x00":
                self.abort()
                raise LayoutError(f"bad column name {nm!r}")
            cols[i] = _column(nm, columns[nm], keep)
            if n is None:
                n = len(columns[nm])
            elif len(columns[nm]) != n:
                self.abort()
                raise LayoutError("columns of one chunk have different lengths")
        err = ctypes.create_string_buffer(300)
        if self.L.v9s_push(self.h, cols, len(names), n, err, len(err)):
            self.abort()
            raise LayoutError(err.value.decode(errors="replace"))
        self.rows += n
        self.names = self.names or names

    def finish(self):
        h, self.h = self.h, None
        if h is None:
            raise LayoutError("empty table")
        size, err = ctypes.c_uint64(), ctypes.create_string_buffer(300)
        if self.L.v9s_finish(h, ctypes.byref(size), err, len(err)):
            raise LayoutError(err.value.decode(errors="replace"))
        return {"file": size.value, "rows": self.rows, "columns": len(self.names)}

    def abort(self):
        if self.h:
            self.L.v9s_abort(self.h)
            self.h = None
