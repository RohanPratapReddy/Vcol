"""Document store for unstructured data (native/codecs/vdoc.c): JSON or YAML documents, partitioned, chunked, stored by field,
found by key. Needs the library built by `make gs`. YAML is read with PyYAML's safe loader and stored as the JSON data model."""
from __future__ import annotations

import ctypes as C
import json

from .gsrvq import _load as _load_lib

_u8p, _sz, _u64, _u32 = C.POINTER(C.c_uint8), C.c_size_t, C.c_uint64, C.c_uint32
_ERRORS = {-1: "bad argument", -2: "out of memory", -3: "damaged store", -4: "not valid JSON (or too deep, or too many paths)",
           -5: "duplicate key", -6: "not found"}
_ready = None


def _load():
    global _ready
    if _ready is None:
        lib = _load_lib()
        lib.vdoc_build.argtypes = [C.c_char_p, C.POINTER(_u64), _u64, C.c_char_p, _sz, _u32, _u32, C.c_int, C.c_int,
                                   C.POINTER(_u8p), C.POINTER(_sz), C.POINTER(_u64)]
        lib.vdoc_open.argtypes = [C.c_char_p, _sz, C.POINTER(C.c_void_p)]
        lib.vdoc_close.argtypes, lib.vdoc_close.restype = [C.c_void_p], None
        lib.vdoc_info.argtypes = [C.c_void_p, C.POINTER(_u64), C.POINTER(_u32), C.POINTER(_u32), C.POINTER(_u32),
                                  C.POINTER(_u8p), C.POINTER(_sz)]
        lib.vdoc_chunk.argtypes = [C.c_void_p, _u32, C.POINTER(_u8p), C.POINTER(_sz)]
        lib.vdoc_get.argtypes = [C.c_void_p, C.c_char_p, _sz, _u64, C.c_char_p, _sz, C.POINTER(_u8p), C.POINTER(_sz)]
        lib.vdoc_free.argtypes, lib.vdoc_free.restype = [C.c_void_p], None
        _ready = lib
    return _ready


def _text(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"), allow_nan=False).encode()


def _name(name):
    return _text(str(name))[1:-1]


def _take(lib, out, n):
    try:
        return C.string_at(out, n.value)
    finally:
        lib.vdoc_free(out)


def build(documents, *, key=None, partitions=16, chunk_rows=1000, entropy="zstd", level=19):
    """documents: an iterable of JSON-able values. key: a field present and unique in every document (a string or number);
    with it documents are found by get(value) and come back in hash order, without it in input order by row number."""
    from .entropy import METHODS
    texts = [_text(d) for d in documents]
    ends, at = (_u64 * max(1, len(texts)))(), 0
    for i, t in enumerate(texts):
        at += len(t)
        ends[i] = at
    k = b"" if key is None else _name(key)
    if key is not None and not k:
        raise ValueError("the key field needs a name")
    lib, out, n, bad = _load(), _u8p(), _sz(), _u64()
    rc = lib.vdoc_build(b"".join(texts), ends, len(texts), k, len(k), partitions, chunk_rows, METHODS[entropy], level,
                        C.byref(out), C.byref(n), C.byref(bad))
    if rc:
        raise ValueError("cannot store document %d: %s" % (bad.value, "key %r is missing or not a scalar" % key if rc == -6
                                                          else _ERRORS.get(rc, rc)))
    return _take(lib, out, n)


def from_jsonl(data, **kw):
    """build() from JSON Lines text or bytes."""
    return build((json.loads(line) for line in data.splitlines() if line.strip()), **kw)


def from_yaml(data, **kw):
    """build() from a YAML stream: every document of it; a single document that is a list gives one row per item."""
    try:
        import yaml
    except ImportError:
        raise RuntimeError("YAML needs PyYAML: pip install pyyaml") from None
    docs = list(yaml.load_all(data, Loader=getattr(yaml, "CSafeLoader", yaml.SafeLoader)))
    if len(docs) == 1 and isinstance(docs[0], list):
        docs = docs[0]
    try:
        return build(docs, **kw)
    except TypeError as exc:     # dates, sets, binary: outside the JSON data model
        raise ValueError("YAML value has no JSON form: %s" % exc) from None


class Documents:
    """read side: len(), get(key or row[, field]), iteration over all documents."""

    def __init__(self, data):
        self._lib, self._data, self._h = _load(), bytes(data), C.c_void_p()
        rc = self._lib.vdoc_open(self._data, len(self._data), C.byref(self._h))
        if rc:
            raise ValueError("cannot open: %s" % _ERRORS.get(rc, rc))
        n, parts, chunks, nodes, key, klen = _u64(), _u32(), _u32(), _u32(), _u8p(), _sz()
        self._lib.vdoc_info(self._h, C.byref(n), C.byref(parts), C.byref(chunks), C.byref(nodes), C.byref(key), C.byref(klen))
        self._n, self.partitions, self.chunks, self.paths = n.value, parts.value, chunks.value, nodes.value - 1
        self.key = json.loads(b'"' + C.string_at(key, klen.value) + b'"') if klen.value else None

    def __len__(self):
        return self._n

    def get(self, which, field=None):
        """the document with key `which` (or row number when the store has no key); field: one top level field only."""
        if not self._h:
            raise ValueError("closed")
        if self.key is None:
            if not 0 <= which < self._n:
                raise KeyError(which)
            k, row = b"", which
        else:
            k, row = _text(which), 0
        f = None if field is None else _name(field)
        out, n = _u8p(), _sz()
        rc = self._lib.vdoc_get(self._h, k, len(k), row, f, 0 if f is None else len(f), C.byref(out), C.byref(n))
        if rc == -6:
            raise KeyError(which if field is None else (which, field))
        if rc:
            raise ValueError("cannot read: %s" % _ERRORS.get(rc, rc))
        return json.loads(_take(self._lib, out, n))

    def __iter__(self):
        for i in range(self.chunks):
            out, n = _u8p(), _sz()
            rc = self._lib.vdoc_chunk(self._h, i, C.byref(out), C.byref(n))
            if rc:
                raise ValueError("cannot read: %s" % _ERRORS.get(rc, rc))
            for line in _take(self._lib, out, n).split(b"\n")[:-1]:
                yield json.loads(line)

    def close(self):
        if self._h:
            self._lib.vdoc_close(self._h)
            self._h = C.c_void_p()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def __del__(self):
        if getattr(self, "_h", None):
            self.close()
