"""load / loads / dump / dumps for .vcol files, in the manner of the json module. A thin ctypes layer over libvcol (native/vcol.h): the C library does the
parsing, checking, decoding, encoding and compression; this module only converts between its column structs and NumPy arrays.

    import vcol
    cols = vcol.load("t.vcol")                       # {"id": array, "city": array of str, "score": masked array, ...}
    blob = vcol.dumps(cols)                          # bytes of a .vcol file
    cols = vcol.loads(blob)
    vcol.dump(cols, "t.vcol", level=9)

A column is a NumPy array (integers, floats, bool, datetime64, str / object with None), a masked array (masked = null), or a list of the same. Reading gives
integers, floats and datetimes as arrays, nullable columns as masked arrays, text as object arrays of str (None for null), decimal64 columns as object arrays of
decimal.Decimal. Files that hold several column groups (containers) and virtual columns are read with vcol.Table instead.
"""
import ctypes
import os

import numpy as np

from .core import LayoutError

UNITS = ["Y", "M", "W", "D", "h", "m", "s", "ms", "us", "ns"]
INT, UINT, FLOAT, BOOL, DATETIME, DECIMAL, TEXT = 1, 2, 3, 4, 5, 6, 7
SKIP_CRC = 1
DICTIONARY = 1


class _Column(ctypes.Structure):
    _fields_ = [("name", ctypes.c_char_p), ("name_len", ctypes.c_uint32), ("type", ctypes.c_int), ("bits", ctypes.c_int), ("unit", ctypes.c_int),
                ("scale", ctypes.c_int), ("n", ctypes.c_uint64), ("data", ctypes.c_void_p), ("valid", ctypes.c_void_p), ("offsets", ctypes.c_void_p),
                ("text", ctypes.c_void_p), ("text_len", ctypes.c_uint64), ("ids", ctypes.c_void_p), ("dict_n", ctypes.c_uint64)]


class _Info(ctypes.Structure):
    _fields_ = [("name", ctypes.c_char_p), ("name_len", ctypes.c_uint32), ("type", ctypes.c_int), ("bits", ctypes.c_int), ("unit", ctypes.c_int),
                ("scale", ctypes.c_int), ("nullable", ctypes.c_int)]


class _Options(ctypes.Structure):
    _fields_ = [("level", ctypes.c_int), ("zero", ctypes.c_int), ("bss", ctypes.c_int), ("delta", ctypes.c_int), ("bits", ctypes.c_int),
                ("threads", ctypes.c_uint32), ("cluster_by", ctypes.c_char_p)]


_L = None


def _lib():
    global _L
    if _L is not None:
        return _L
    from . import fast
    try:
        L = fast.lib()
    except fast.Unavailable as e:
        raise RuntimeError(f"libvcol is not available: {e}")
    vp, u32, u64, cp, sz, i32 = ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint64, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_int
    P = ctypes.POINTER
    sig = {
        "vcol_open_path": (vp, [cp, i32, cp, sz]), "vcol_open_mem": (vp, [vp, u64, i32, cp, sz]), "vcol_close": (None, [vp]),
        "vcol_nrows": (u64, [vp]), "vcol_ncols": (u32, [vp]), "vcol_info_get": (i32, [vp, u32, P(_Info)]),
        "vcol_find": (ctypes.c_int64, [vp, cp]), "vcol_read_columns": (i32, [vp, P(u32), u32, P(_Column), u32, i32, cp, sz]),
        "vcol_verify": (i32, [vp, cp, sz]), "vcol_free": (None, [vp]),
        "vcol_options_default": (None, [P(_Options)]), "vcol_table_new": (vp, [u64]), "vcol_table_free": (None, [vp]),
        "vcol_table_add": (i32, [vp, P(_Column), cp, sz]),
        "vcol_write_path": (i32, [vp, cp, P(_Options), P(u64), cp, sz]),
        "vcol_write_mem": (i32, [vp, P(_Options), P(vp), P(u64), cp, sz]),
    }
    for name, (res, args) in sig.items():
        f = getattr(L, name)
        f.restype, f.argtypes = res, args
    _L = L
    return L


class _Owned:
    """A malloc'ed block of libvcol, freed when the last array that views it goes away."""

    def __init__(self, lib, ptr):
        self.lib, self.ptr = lib, ptr

    def __del__(self):
        if self.ptr:
            self.lib.vcol_free(self.ptr)


def _view(lib, ptr, nbytes, dtype, count):
    """NumPy array over a block of libvcol (no copy); the block is freed with the array."""
    if not ptr:
        return np.empty(0, dtype)
    buf = (ctypes.c_ubyte * max(nbytes, 1)).from_address(ptr)
    buf._owner = _Owned(lib, ptr)
    return np.frombuffer(buf, dtype=dtype, count=count)


def _decode(lib, c, vals_as_text=True):
    n = c.n
    valid = None
    if c.valid:
        valid = _view(lib, c.valid, n, np.uint8, n).view(bool)
    t = c.type
    if t == TEXT:
        m = c.dict_n                                          # dictionary form: every distinct string is decoded once, rows share the objects
        offs = _view(lib, c.offsets, 8 * (m + 1), "<u8", m + 1)
        ids = _view(lib, c.ids, 4 * n, "<u4", n)
        body = ctypes.string_at(c.text, c.text_len) if c.text_len else b""
        lib.vcol_free(c.text)
        o = offs.tolist()
        words = np.empty(m + 1, dtype=object)
        words[:m] = [body[o[i]:o[i + 1]].decode() for i in range(m)]
        words[m] = None
        out = words[np.where(valid, ids, m)] if valid is not None else words[ids]
        return out
    if t == INT or t == UINT:
        dt = np.dtype(("i" if t == INT else "u") + str(c.bits // 8))
        arr = _view(lib, c.data, n * dt.itemsize, dt, n)
    elif t == FLOAT:
        arr = _view(lib, c.data, n * (c.bits // 8), np.dtype("f%d" % (c.bits // 8)), n)
    elif t == BOOL:
        arr = _view(lib, c.data, n, np.uint8, n).view(bool)
    elif t == DATETIME:
        arr = _view(lib, c.data, 8 * n, "<i8", n).view("M8[%s]" % UNITS[c.unit])
    elif t == DECIMAL:
        from .table import _decimals
        raw = _view(lib, c.data, 8 * n, "<i8", n)
        return _decimals(raw, c.scale, valid)
    else:
        raise LayoutError("unknown column type %d" % t)
    return np.ma.MaskedArray(arr, mask=~valid) if valid is not None else arr


def _open(lib, source, crc, mem):
    err = ctypes.create_string_buffer(400)
    flags = 0 if crc else SKIP_CRC
    keep = None
    if not mem:
        h = lib.vcol_open_path(os.fsencode(source), flags, err, len(err))
    else:
        keep = bytes(source) if not isinstance(source, bytes) else source
        h = lib.vcol_open_mem(keep, len(keep), flags, err, len(err))
    if not h:
        raise LayoutError(err.value.decode(errors="replace"))
    return h, keep


def _read(source, columns, crc, mem):
    lib = _lib()
    h, keep = _open(lib, source, crc, mem)
    try:
        n = lib.vcol_ncols(h)
        info = _Info()
        names = []
        for i in range(n):
            lib.vcol_info_get(h, i, ctypes.byref(info))
            names.append(info.name.decode())
        want = list(range(n)) if columns is None else []
        if columns is not None:
            for c in columns:
                k = lib.vcol_find(h, c.encode())
                if k < 0:
                    raise KeyError(c)
                want.append(k)
        arr = (ctypes.c_uint32 * max(len(want), 1))(*want)
        cols = (_Column * max(len(want), 1))()
        err = ctypes.create_string_buffer(400)
        if lib.vcol_read_columns(h, arr, len(want), cols, 0, DICTIONARY, err, len(err)):
            raise LayoutError(err.value.decode(errors="replace"))
        return {names[w]: _decode(lib, cols[j]) for j, w in enumerate(want)}
    finally:
        lib.vcol_close(h)
        del keep


def loads(data, columns=None, crc=True):
    """The columns of a .vcol image held in bytes (or any bytes-like object): {name: array}. columns: only these. crc=False skips the per-block checksums."""
    return _read(data, columns, crc, True)


def load(fp, columns=None, crc=True):
    """The columns of a .vcol file: a path, or a binary file object (read to the end). -> {name: array}."""
    if hasattr(fp, "read"):
        return _read(fp.read(), columns, crc, True)
    return _read(fp, columns, crc, False)


# ------------------------------------------------------------------------------------------------------------------------------------------- writing
_NUM = {"i1": (INT, 8), "i2": (INT, 16), "i4": (INT, 32), "i8": (INT, 64), "u1": (UINT, 8), "u2": (UINT, 16), "u4": (UINT, 32), "u8": (UINT, 64),
        "f2": (FLOAT, 16), "f4": (FLOAT, 32), "f8": (FLOAT, 64)}


def _text_parts(a):
    """Object / str array -> (dictionary offsets uint64, dictionary utf-8 bytes, ids uint32, valid bytes or None): each distinct string is encoded once."""
    seen = {}
    ids = np.fromiter((seen.setdefault(x, len(seen)) for x in a.tolist()), np.uint32, len(a))
    words = list(seen)
    valid = None
    if None in seen:
        k = seen[None]
        valid = (ids != k).astype(np.uint8)
        words[k] = ""
    if not all(type(x) is str for x in words):
        raise TypeError("a text column holds only str and None")
    enc = [x.encode() for x in words]
    offs = np.zeros(len(enc) + 1, "<u8")
    np.cumsum([len(x) for x in enc], out=offs[1:])
    return offs, b"".join(enc), ids, valid


def _fill(name, v, keep):
    """-> a filled _Column for one user column; arrays it points to are appended to keep."""
    valid = None
    if isinstance(v, np.ma.MaskedArray):
        m = np.ma.getmaskarray(v)
        if m.any():
            valid = (~m).astype(np.uint8)
        v = np.ma.getdata(v)
    elif isinstance(v, (list, tuple)):
        v = np.asarray(v, dtype=object) if any(x is None or isinstance(x, str) for x in v[:1000]) else np.asarray(v)
    if isinstance(v, np.ndarray) and v.dtype == object and len(v):
        from .core import decimal_column
        d = decimal_column(v)
        if d is not None:                                   # decimal.Decimal values: int64 unscaled + places
            scale = getattr(d, "_vcol_scale", 0)
            if isinstance(d, np.ma.MaskedArray):
                valid = (~np.ma.getmaskarray(d)).astype(np.uint8)
                d = np.ma.getdata(d)
            v = np.ascontiguousarray(np.asarray(d), dtype="<i8")
            c = _Column()
            nm = name.encode()
            keep += [nm, v]
            c.name, c.name_len, c.n, c.type, c.scale, c.data = nm, len(nm), len(v), DECIMAL, scale, v.ctypes.data
            if valid is not None:
                valid = np.ascontiguousarray(valid, np.uint8)
                keep.append(valid)
                c.valid = valid.ctypes.data
            return c
    v = np.ascontiguousarray(v)
    if v.ndim != 1:
        raise ValueError(f"column {name!r} is not one-dimensional")
    c = _Column()
    b = name.encode()
    keep.append(b)
    c.name, c.name_len, c.n = b, len(b), len(v)
    k = v.dtype.kind
    if k in "US" or (k == "O"):
        if k == "S":
            raise TypeError(f"column {name!r}: bytes are not text")
        offs, body, ids, tv = _text_parts(v.astype(object))
        if tv is not None:
            valid = tv if valid is None else (valid & tv)
        keep += [offs, body, ids]
        c.type, c.offsets, c.text, c.text_len = TEXT, offs.ctypes.data, ctypes.cast(ctypes.c_char_p(body), ctypes.c_void_p).value, len(body)
        c.ids, c.dict_n = ids.ctypes.data, len(offs) - 1
    elif k == "b":
        keep.append(v)
        c.type, c.data = BOOL, v.ctypes.data
    elif k == "M":
        unit = np.datetime_data(v.dtype)[0]
        if unit not in UNITS:
            raise TypeError(f"column {name!r}: datetime unit {unit!r} is not supported")
        i8 = v.view("<i8")
        keep.append(i8)
        c.type, c.unit, c.data = DATETIME, UNITS.index(unit), i8.ctypes.data
    elif v.dtype.str[1:] in _NUM and v.dtype.byteorder in "=|<":
        c.type, c.bits = _NUM[v.dtype.str[1:]]
        keep.append(v)
        c.data = v.ctypes.data
    else:
        raise TypeError(f"column {name!r}: dtype {v.dtype} is not supported")
    if valid is not None:
        valid = np.ascontiguousarray(valid, np.uint8)
        keep.append(valid)
        c.valid = valid.ctypes.data
    return c


def _table(obj, lib, keep):
    if not hasattr(obj, "items"):
        raise TypeError("dump / dumps take a dict of columns {name: array}")
    cols = [(str(k), v) for k, v in obj.items()]
    if not cols:
        raise ValueError("empty table")
    first = _fill(*cols[0], keep)
    t = lib.vcol_table_new(first.n)
    err = ctypes.create_string_buffer(400)
    try:
        for i, (k, v) in enumerate(cols):
            c = first if i == 0 else _fill(k, v, keep)
            if lib.vcol_table_add(t, ctypes.byref(c), err, len(err)):
                raise ValueError(err.value.decode(errors="replace"))
    except BaseException:
        lib.vcol_table_free(t)
        raise
    return t


def _options(lib, level, profile, cluster_by, threads, allow):
    o = _Options()
    lib.vcol_options_default(ctypes.byref(o))
    if level is not None:
        o.level = int(level)
    if profile not in ("default", "zero"):
        raise ValueError("profile must be 'default' or 'zero'")
    o.zero = profile == "zero"
    o.bss, o.delta, o.bits = [int(x in allow) for x in ("bss", "delta", "bits")]
    o.threads = threads or 0
    o.cluster_by = cluster_by.encode() if cluster_by else None
    return o


def dumps(obj, level=None, profile="default", cluster_by=None, threads=None, allow=("bss", "delta", "bits")):
    """A .vcol image (bytes) of a dict of columns. level: zstd level 1..22 (default 6). profile "zero": nothing compressed. cluster_by: a column to sort the rows
    by (lookups on it skip blocks; reading restores the original row order)."""
    lib = _lib()
    keep = []
    t = _table(obj, lib, keep)
    try:
        o = _options(lib, level, profile, cluster_by, threads, allow)
        buf, n, err = ctypes.c_void_p(), ctypes.c_uint64(), ctypes.create_string_buffer(400)
        if lib.vcol_write_mem(t, ctypes.byref(o), ctypes.byref(buf), ctypes.byref(n), err, len(err)):
            raise ValueError(err.value.decode(errors="replace"))
        try:
            return ctypes.string_at(buf.value, n.value)
        finally:
            lib.vcol_free(buf)
    finally:
        lib.vcol_table_free(t)
        del keep


def dump(obj, fp, level=None, profile="default", cluster_by=None, threads=None, allow=("bss", "delta", "bits")):
    """Writes a dict of columns as a .vcol file: a path (written directly by the C library), or a binary file object. Returns the size in bytes."""
    if hasattr(fp, "write"):
        data = dumps(obj, level, profile, cluster_by, threads, allow)
        fp.write(data)
        return len(data)
    lib = _lib()
    keep = []
    t = _table(obj, lib, keep)
    try:
        o = _options(lib, level, profile, cluster_by, threads, allow)
        size, err = ctypes.c_uint64(), ctypes.create_string_buffer(400)
        if lib.vcol_write_path(t, os.fsencode(fp), ctypes.byref(o), ctypes.byref(size), err, len(err)):
            raise ValueError(err.value.decode(errors="replace"))
        return size.value
    finally:
        lib.vcol_table_free(t)
        del keep
