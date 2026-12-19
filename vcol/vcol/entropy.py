"""Entropy coding of bytes (native/codecs/entropy.c): zstd, a Huffman tree, Markov chains, a palette of distinct units. Needs the library built by `make gs`."""
from __future__ import annotations

import ctypes as C

from .gsrvq import _MAX_DECODE, _load as _load_lib

METHODS = {"auto": 0, "stored": 1, "zstd": 2, "huffman": 3, "markov1": 4, "markov2": 5, "palette": 6}
_NAMES = {v: k for k, v in METHODS.items()}
_u8p, _sz = C.POINTER(C.c_uint8), C.c_size_t
_ready = None


def _load():
    global _ready
    if _ready is None:
        lib = _load_lib()
        lib.vent_compress.argtypes = [C.c_char_p, _sz, C.c_int, C.c_int, C.POINTER(_u8p), C.POINTER(_sz)]
        lib.vent_size.argtypes = [C.c_char_p, _sz, C.POINTER(C.c_uint64)]
        lib.vent_decompress.argtypes = [C.c_char_p, _sz, C.c_void_p, _sz]
        lib.vent_cut.argtypes = [C.c_char_p, _sz, _sz, _sz, _sz, C.POINTER(C.c_uint64)]
        lib.vent_cut.restype = _sz
        lib.vent_free.argtypes, lib.vent_free.restype = [C.c_void_p], None
        _ready = lib
    return _ready


def compress(data, method="auto", *, level=9):
    """bytes -> blob. auto keeps the smallest result; a method that does not shrink the data is stored."""
    data = bytes(data)
    lib, out, n = _load(), _u8p(), _sz()
    if lib.vent_compress(data, len(data), METHODS[method], level, C.byref(out), C.byref(n)):
        raise ValueError("compression failed")
    try:
        return C.string_at(out, n.value)
    finally:
        lib.vent_free(out)


def cut(data, min_size, avg_size, max_size):
    """content defined chunk ends: an insertion only changes the chunks around it."""
    data = bytes(data)
    ends = (C.c_uint64 * (len(data) // max(min_size, 64) + 1))()
    return list(ends[:_load().vent_cut(data, len(data), min_size, avg_size, max_size, ends)])


def method_of(blob):
    return _NAMES[blob[0]]


def decompress(blob, *, limit=_MAX_DECODE):
    blob = bytes(blob)
    lib, size = _load(), C.c_uint64()
    if lib.vent_size(blob, len(blob), C.byref(size)):
        raise ValueError("not an entropy blob")
    if size.value > limit:
        raise ValueError("decoded result of %d bytes is over the limit of %d" % (size.value, limit))
    out = C.create_string_buffer(size.value) if size.value else C.create_string_buffer(1)
    if lib.vent_decompress(blob, len(blob), out, size.value):
        raise ValueError("damaged entropy blob")
    return out.raw[:size.value]
