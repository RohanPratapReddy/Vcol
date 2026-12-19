"""GS-RVQ codecs for coded columns: tensors (vectors, matrices, audio samples, frame sequences) and 8 bit images, to and from bytes.

Needs the optional library built by `make gs`. The codecs are not yet fuzzed to the standard of the VCL9 reader: decode only archives you trust."""
from __future__ import annotations

from . import _native

import ctypes as C

import numpy as np

_DTYPES = {"float16": 0, "float32": 2, "float64": 3, "int8": 4, "int16": 5, "int32": 6, "int64": 7,
           "uint8": 8, "uint16": 9, "uint32": 10, "uint64": 11}
_NAMES = {v: k for k, v in _DTYPES.items()}
_MAX_DECODE = 4 << 30
_lib = None
_u8p, _sz, _u32, _u64 = C.POINTER(C.c_uint8), C.c_size_t, C.c_uint32, C.c_uint64


def _load():
    global _lib
    if _lib is None:
        path = _native.find("_gsrvq", "_v4")                # the version 4 library holds the same codecs
        if path is None:
            raise RuntimeError("the GS-RVQ library is not built: run `make gs`")
        lib = C.CDLL(path)
        for name, args in {
            "vgs_tensor_encode": [C.c_void_p, _sz, C.c_int, C.c_int, C.POINTER(_u64), _u32, C.c_int, C.c_float, C.c_int,
                                  C.POINTER(_u8p), C.POINTER(_sz)],
            "vgs_tensor_info": [C.c_char_p, _sz, C.POINTER(C.c_int), C.POINTER(C.c_int), C.POINTER(_u64), C.POINTER(_u32)],
            "vgs_tensor_decode": [C.c_char_p, _sz, C.c_void_p, _sz],
            "vgs_image_encode": [C.POINTER(C.c_void_p), C.POINTER(_u32), C.POINTER(_u32), _u32, C.c_int, C.c_int, C.c_float,
                                 C.c_int, C.POINTER(_u8p), C.POINTER(_sz)],
            "vgs_image_count": [C.c_char_p, _sz, C.POINTER(_u64)],
            "vgs_image_open": [C.c_char_p, _sz, C.POINTER(C.c_void_p)],
            "vgs_image_info": [C.c_void_p, _u64, C.POINTER(_u32), C.POINTER(_u32), C.POINTER(_u32)],
            "vgs_image_read": [C.c_void_p, _u64, C.c_void_p, _sz],
        }.items():
            f = getattr(lib, name)
            f.argtypes, f.restype = args, C.c_int
        lib.vgs_free.argtypes, lib.vgs_free.restype = [C.c_void_p], None
        lib.vgs_image_close.argtypes, lib.vgs_image_close.restype = [C.c_void_p], None
        _lib = lib
    return _lib


def _check(rc, what):
    if rc:
        raise ValueError("GS-RVQ %s failed (code %d)" % (what, rc))


def _take(lib, out, n):
    try:
        return C.string_at(out, n.value)
    finally:
        lib.vgs_free(out)


def encode_tensor(array, *, lossless=True, tau=0.0, sequence=False, level=19):
    """array -> archive bytes. sequence=True: the first axis is time (video frames, consecutive embeddings)."""
    a = np.ascontiguousarray(array)
    if a.dtype.name not in _DTYPES or a.dtype.byteorder == ">":
        raise TypeError("unsupported dtype %s" % a.dtype)
    shape = a.shape[1:] if sequence else a.shape
    if not 1 <= len(shape) <= 8 or a.size == 0:
        raise ValueError("a tensor needs 1 to 8 dimensions and at least one element")
    lib, out, n = _load(), _u8p(), _sz()
    _check(lib.vgs_tensor_encode(a.ctypes.data, a.nbytes, _DTYPES[a.dtype.name], len(shape), (_u64 * len(shape))(*shape),
                                 a.shape[0] if sequence else 1, lossless, tau, level, C.byref(out), C.byref(n)), "encode")
    return _take(lib, out, n)


def decode_tensor(archive, *, limit=_MAX_DECODE):
    """archive bytes -> array (a sequence keeps its time axis first)."""
    lib, data = _load(), bytes(archive)
    dtype, rank, shape, seq = C.c_int(), C.c_int(), (_u64 * 8)(), _u32()
    _check(lib.vgs_tensor_info(data, len(data), C.byref(dtype), C.byref(rank), shape, C.byref(seq)), "open")
    dims = ([seq.value] if seq.value > 1 else []) + [shape[i] for i in range(rank.value)]
    size = np.dtype(_NAMES[dtype.value]).itemsize
    for d in dims:
        size *= d
    if size > limit:
        raise ValueError("decoded tensor of %d bytes is over the limit of %d" % (size, limit))
    out = np.empty(dims, _NAMES[dtype.value])
    _check(lib.vgs_tensor_decode(data, len(data), out.ctypes.data, out.nbytes), "decode")
    return out


def encode_images(images, *, lossless=True, tau=0.0, level=19):
    """a list of uint8 arrays (h, w) or (h, w, 3), all with the same channel count -> one archive with shared codebooks."""
    arrs = [np.ascontiguousarray(i) for i in images]
    if not arrs or any(a.dtype != np.uint8 or a.ndim not in (2, 3) or a.size == 0 for a in arrs):
        raise ValueError("images must be non-empty uint8 arrays of 2 or 3 dimensions")
    ch = {1 if a.ndim == 2 else a.shape[2] for a in arrs}
    if len(ch) != 1 or not ch <= {1, 3}:
        raise ValueError("every image needs the same number of channels, 1 or 3")
    n = len(arrs)
    lib, out, size = _load(), _u8p(), _sz()
    _check(lib.vgs_image_encode((C.c_void_p * n)(*[a.ctypes.data for a in arrs]), (_u32 * n)(*[a.shape[1] for a in arrs]),
                                (_u32 * n)(*[a.shape[0] for a in arrs]), n, ch.pop(), lossless, tau, level,
                                C.byref(out), C.byref(size)), "encode")
    return _take(lib, out, size)


class Images:
    """random access to the images of one archive: len(), [i]."""

    def __init__(self, archive):
        self._lib, self._data, self._h = _load(), bytes(archive), C.c_void_p()
        n = _u64()
        _check(self._lib.vgs_image_count(self._data, len(self._data), C.byref(n)), "open")
        _check(self._lib.vgs_image_open(self._data, len(self._data), C.byref(self._h)), "open")
        self._n = n.value

    def __len__(self):
        return self._n

    def __getitem__(self, i):
        if not 0 <= i < self._n:
            raise IndexError(i)
        if not self._h:
            raise ValueError("closed")
        w, h, c = _u32(), _u32(), _u32()
        _check(self._lib.vgs_image_info(self._h, i, C.byref(w), C.byref(h), C.byref(c)), "info")
        if w.value * h.value * c.value > _MAX_DECODE:
            raise ValueError("image is over the size limit")
        out = np.empty((h.value, w.value) if c.value == 1 else (h.value, w.value, c.value), np.uint8)
        _check(self._lib.vgs_image_read(self._h, i, out.ctypes.data, out.nbytes), "decode")
        return out

    def close(self):
        if self._h:
            self._lib.vgs_image_close(self._h)
            self._h = C.c_void_p()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def __del__(self):
        if getattr(self, "_h", None):
            self.close()
