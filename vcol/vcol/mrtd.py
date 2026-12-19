"""Multi-rank sparse tensor dictionary learning (native/codecs/mrtd.c): lossy tensor compression with a guaranteed error bound.

Every block of the decoded tensor has RMSE <= the bound given at encode time. Needs the optional library built by `make gs`."""
from __future__ import annotations

import ctypes as C

import numpy as np

from .entropy import METHODS
from .gsrvq import _DTYPES, _NAMES, _MAX_DECODE, _load as _load_lib

_u8p, _sz, _u64 = C.POINTER(C.c_uint8), C.c_size_t, C.c_uint64
_ready = None


def _load():
    global _ready
    if _ready is None:
        lib = _load_lib()
        lib.mrtd_encode.argtypes = [C.c_void_p, _sz, C.c_int, C.c_int, C.POINTER(_u64), C.c_double, C.POINTER(C.c_int),
                                    C.POINTER(C.c_int), C.c_int, C.c_int, C.c_int, C.POINTER(_u8p), C.POINTER(_sz)]
        lib.mrtd_info.argtypes = [C.c_char_p, _sz, C.POINTER(C.c_int), C.POINTER(C.c_int), C.POINTER(_u64), C.POINTER(C.c_double)]
        lib.mrtd_read.argtypes = [C.c_char_p, _sz, C.POINTER(_u64), C.POINTER(_u64), C.c_void_p, _sz]
        lib.mrtd_free.argtypes, lib.mrtd_free.restype = [C.c_void_p], None
        _ready = lib
    return _ready


def _check(rc, what):
    if rc:
        raise ValueError("MRTD %s failed (code %d)" % (what, rc))


def encode(array, *, rmse=None, relative=None, block=None, atoms=None, iterations=6, level=9, entropy="auto"):
    """array -> archive bytes. Give rmse (absolute) or relative (times the standard deviation of the finite values).

    entropy: the coder for the streams, a key of vcol.entropy.METHODS ("zstd" decodes faster than "auto").

    block and atoms: up to three sizes for the last axes (default 64 | 16x16 | 4x8x8, atoms twice the block, at most 64)."""
    a = np.ascontiguousarray(array)
    if a.dtype.name not in _DTYPES or a.dtype.byteorder == ">":
        raise TypeError("unsupported dtype %s" % a.dtype)
    if not 1 <= a.ndim <= 8 or a.size == 0:
        raise ValueError("a tensor needs 1 to 8 dimensions and at least one element")
    if (rmse is None) == (relative is None):
        raise ValueError("give exactly one of rmse and relative")
    if rmse is None:
        finite = a[np.isfinite(a)]
        rmse = float(relative) * (float(finite.std(dtype=np.float64)) if finite.size else 0.0) or 1e-12
    if not rmse > 0:
        raise ValueError("the error bound must be above zero")

    def three(v):
        if v is None:
            return (C.c_int * 3)()
        v = list(v)
        if not 1 <= len(v) <= min(3, a.ndim):
            raise ValueError("block and atoms take one size per trailing axis, at most three")
        return (C.c_int * 3)(*([0] * (3 - len(v)) + v))

    lib, out, n = _load(), _u8p(), _sz()
    _check(lib.mrtd_encode(a.ctypes.data, a.nbytes, _DTYPES[a.dtype.name], a.ndim, (_u64 * a.ndim)(*a.shape), rmse, three(block),
                           three(atoms), iterations, level, METHODS[entropy], C.byref(out), C.byref(n)), "encode")
    try:
        return C.string_at(out, n.value)
    finally:
        lib.mrtd_free(out)


def info(archive):
    """{'dtype', 'shape', 'rmse'} of an archive."""
    lib, data = _load(), bytes(archive)
    dtype, rank, shape, tol = C.c_int(), C.c_int(), (_u64 * 8)(), C.c_double()
    _check(lib.mrtd_info(data, len(data), C.byref(dtype), C.byref(rank), shape, C.byref(tol)), "open")
    return {"dtype": _NAMES[dtype.value], "shape": tuple(shape[i] for i in range(rank.value)), "rmse": tol.value}


def read(archive, start, count, *, limit=_MAX_DECODE):
    """the box start .. start + count, decompressing only the chunks it touches."""
    lib, data = _load(), bytes(archive)
    meta = info(data)
    if len(start) != len(meta["shape"]) or len(count) != len(meta["shape"]):
        raise ValueError("start and count need one entry per axis")
    if any(s < 0 or c < 1 or s + c > n for s, c, n in zip(start, count, meta["shape"])):
        raise IndexError("the box is outside the tensor")
    size = np.dtype(meta["dtype"]).itemsize
    for c in count:
        size *= int(c)
    if size > limit:
        raise ValueError("decoded result of %d bytes is over the limit of %d" % (size, limit))
    out = np.empty(tuple(count), meta["dtype"])
    n = len(start)
    _check(lib.mrtd_read(data, len(data), (_u64 * n)(*start), (_u64 * n)(*count), out.ctypes.data, out.nbytes), "read")
    return out


def decode(archive, *, limit=_MAX_DECODE):
    shape = info(archive)["shape"]
    return read(archive, [0] * len(shape), shape, limit=limit)
