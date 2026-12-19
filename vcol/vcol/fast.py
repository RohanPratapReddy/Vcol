"""ctypes front end for the C reader (native/vcol9_read.c). Same interface as core.Reader for what table.Table needs."""
import ctypes
import os
import shutil
import subprocess
import sys

import numpy as np

from .core import K_DECIMAL, LayoutError  # noqa: F401  (one exception class for both readers)

HERE = os.path.dirname(os.path.abspath(__file__))           # the package directory
ROOT = os.path.dirname(HERE)                                  # the project directory (only in a source checkout)
SKIP_CRC = 1
NO_COL = 0xFFFFFFFF
DT = {1: "i1", 2: "i2", 3: "i4", 4: "i8", 5: "u1", 6: "u2", 7: "u4", 8: "u8", 9: "f4", 10: "f8", 11: "f2"}


class Unavailable(Exception):
    pass


def available():
    """True when the C reader can be used (the library exists or can be built, and libzstd can be loaded)."""
    try:
        lib()
        return True
    except Unavailable:
        return False


class _WCol(ctypes.Structure):
    _fields_ = [("name", ctypes.c_char_p), ("name_len", ctypes.c_uint32), ("dtype", ctypes.c_int), ("data", ctypes.c_void_p), ("scale1", ctypes.c_int)]


class _WExt(ctypes.Structure):
    _fields_ = [("col", ctypes.c_uint32), ("kind", ctypes.c_uint32), ("param", ctypes.c_int32), ("valid_col", ctypes.c_uint32), ("count", ctypes.c_uint32),
                ("blob", ctypes.c_void_p), ("blob_len", ctypes.c_uint64), ("compress", ctypes.c_int), ("optional", ctypes.c_int)]


class _WOpts(ctypes.Structure):
    _fields_ = [("level", ctypes.c_int), ("store_level", ctypes.c_int), ("decide_level", ctypes.c_int), ("allow", ctypes.c_int), ("threads", ctypes.c_uint32)]


_lib = None
_ext = None
SOURCES = ("vcol9_read.c", "vcol9_engine.c", "vcol9_write.c", "vcol.c", "vcol9_py.c", "vcol9_read.h", "vcol9_engine.h", "vcol9_write.h", "vcol.h", "v9os.h")


def _ext_file():
    from importlib.machinery import EXTENSION_SUFFIXES
    for s in EXTENSION_SUFFIXES:
        p = os.path.join(HERE, "_vcolc" + s)
        if os.path.exists(p):
            return p
    return None


def _safe_to_build():
    """The automatic rebuild runs `make` and the C compiler on the sources next to the package. Whoever can write those files or that directory decides what is
    compiled and run, so it only happens when the source tree belongs to the current user (or to root) and neither group nor others can write to it.
    VCOL_NO_AUTOBUILD=1 turns it off. Returns None when it is safe, else the reason."""
    if os.environ.get("VCOL_NO_AUTOBUILD", "") not in ("", "0"):
        return "VCOL_NO_AUTOBUILD is set"
    if os.name != "posix":
        return None
    me = os.getuid()
    for d in (ROOT, os.path.join(ROOT, "native"), HERE):
        try:
            st = os.stat(d)
        except OSError as e:
            return "cannot inspect %s: %s" % (d, e)
        if st.st_uid not in (me, 0) or st.st_mode & 0o022:
            return "%s is not owned by you or root, or is writable by group or others" % d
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
        why = _safe_to_build()
        if why:
            raise Unavailable("not building the C extension automatically: " + why + " (build it yourself with `make ext`)")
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
        "v9_set_thread_limit": (None, [u32]),
        "v9w_available": (ctypes.c_int, []),
        "v9w_write": (ctypes.c_int, [cp, ctypes.POINTER(_WCol), u32, u64, ctypes.POINTER(_WExt), u32, ctypes.POINTER(_WOpts), ctypes.POINTER(u64), cp, sz]),
        "v9e_dataset_init": (ctypes.c_int, [cp, cp, sz]),
        "v9e_publish": (ctypes.c_int, [cp, cp, ctypes.c_int, ctypes.c_int, ctypes.c_int, u32, ctypes.POINTER(u64), ctypes.POINTER(u32), cp, sz]),
        "v9e_publish_ranges": (ctypes.c_int, [cp, cp, u32, ctypes.POINTER(u64), ctypes.POINTER(u64), ctypes.c_int, ctypes.c_int, ctypes.c_int, u32, ctypes.POINTER(u64), ctypes.POINTER(u32), cp, sz]),
        "v9e_vacuum": (ctypes.c_int, [cp, u32, ctypes.POINTER(u32), cp, sz]),
        "v9e_txn_begin": (ctypes.c_int, []), "v9e_lock": (ctypes.c_int, [ctypes.c_int, cp, ctypes.c_int, cp, sz]),
        "v9e_unlock_all": (None, [ctypes.c_int]), "v9e_lock_stats": (None, [ctypes.POINTER(u64)]),
        "v9_have_zstd": (ctypes.c_int, []),
    }
    for name, (res, args) in sig.items():
        f = getattr(L, name)
        f.restype, f.argtypes = res, args
    if not L.v9_have_zstd():
        raise Unavailable("libzstd was not found (the Python reader is used instead)")
    _lib = L
    return L


class _Part:
    def __init__(self, dtype):
        self.dtype, self.pack = np.dtype(dtype), 0


class CoreC:
    """Physical-column access and metadata of one file; the work is done by vcol._vcolc.File (C)."""

    native = True

    def __init__(self, path, crc=True, offset=0, length=0):
        self.f = ext().File(os.fspath(path), bool(crc), int(offset), int(length)) if length else ext().File(os.fspath(path), bool(crc))
        self.nrows = int(self.f.nrows)
        self.transforms = self.f.transforms()                 # virtual columns (format revision 2): [(name, op, source column, param)]
        self.names, self.idx, self.parts, self.ext = [], {}, [], {}
        for i, (name, dt, kind, param, valid, count, scale) in enumerate(self.f.meta()):
            self.names.append(name)
            self.idx[name] = i
            self.parts.append(_Part(DT[dt]))
            if scale >= 0:
                self.ext[i] = dict(kind=K_DECIMAL, param=scale, valid=valid, count=0)        # decimal64 (format revision 2): int64 with `scale` decimal places
            elif kind or valid != NO_COL:
                self.ext[i] = dict(kind=kind, param=param, valid=valid, count=count)

    def close(self):
        self.f.close()

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()

    def text_find(self, i, key):
        """Index of the string `key` (bytes) in the sorted table, or -1."""
        return self.f.text_find(i, key)

    def verify(self):
        return self.f.verify()

    def column(self, name):
        return self.columns([name])[name]

    def columns(self, names, threads=0):
        """Several physical columns decoded in parallel."""
        return dict(zip(names, self.f.columns([self.idx[n] for n in names], threads)))

    def take(self, name, rows):
        return self.f.take_physical(self.idx[name], rows)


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
        arr[i] = _WCol(nb, len(nb), codes[a.dtype.str.lstrip("<|=")], a.ctypes.data, 0)
    earr = (_WExt * max(1, len(ext)))()
    for i, (ci, kind, param, vidx, count, blob, compress) in enumerate(ext):
        keep.append(blob)
        earr[i] = _WExt(ci, kind, param, vidx, count, ctypes.cast(ctypes.c_char_p(blob), ctypes.c_void_p) if blob else None, len(blob), int(compress), 0)
    opt = _WOpts(level, store_level, decide_level, allow, threads or 0)
    size, err = ctypes.c_uint64(), ctypes.create_string_buffer(300)
    if L.v9w_write(os.fsencode(path), arr, len(columns), n, earr, len(ext), ctypes.byref(opt), ctypes.byref(size), err, len(err)):
        raise LayoutError(err.value.decode(errors="replace"))
    return size.value


# ----------------------------------------------------------------------------- logical write and engine reader: implemented in the C extension (native/vcol9_py.c)
def write_columns(path, columns, level, store_level, allow, threads=0, scale_level=14, raw_text=False, cluster_by=None, decide_level=-1, transforms=None):
    """Writes a VCL9 file from user columns (dict name -> array / list / masked array / Arrow array) with the C writer. level < 0: profile "zero".
    Returns {"file", "rows", "columns"}. Parsing the Python objects and the whole write happen in the extension."""
    columns = _decimals(columns)
    return ext().write_columns(os.fspath(path), columns, level, store_level, allow, threads or 0, scale_level, bool(raw_text), cluster_by, decide_level, transforms)


def _decimals(columns):
    """Object arrays that hold decimal.Decimal values become decimal64 columns (format revision 2). A column that is already a DecimalColumn stays."""
    from .core import decimal_column
    out = None
    for k, v in columns.items():
        if isinstance(v, np.ndarray) and v.dtype == object and len(v):
            d = decimal_column(v)
            if d is not None:
                out = dict(columns) if out is None else out
                out[k] = d
    return columns if out is None else out


def SpillWriter(path, level, store_level, allow, threads=0, scale_level=14, raw_text=False, decide_level=-1, cluster_by=None, decimal_scales=None, transforms=None):
    """push(chunk dict) ... finish(): tables of any size, spilled to disk by C (see native/vcol9_write.c).
    decimal_scales: {column: decimal places} for columns whose chunks hold decimal.Decimal values (every chunk must use the same number of places)."""
    sw = ext().SpillWriter(os.fspath(path), level, store_level, allow, threads or 0, scale_level, bool(raw_text), decide_level, cluster_by, transforms)
    scales = dict(decimal_scales or {})

    class _Decimals:
        def push(self, chunk):
            if scales:
                from .core import decimal_column
                chunk = dict(chunk)
                for k, s in scales.items():
                    v = chunk.get(k)
                    if isinstance(v, np.ndarray) and v.dtype == object:
                        d = decimal_column(v, scale=s)
                        if d is not None:
                            chunk[k] = d
            return sw.push(chunk)

        def __getattr__(self, name):
            return getattr(sw, name)
    return _Decimals()
