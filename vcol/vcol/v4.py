"""Compound layout (footer version 4): a thin wrapper over native/vcol9v4.c. Build with `make v4`.

    from vcol import v4
    v4.write("t.vcol", {"id": np.arange(3), "name": ["a", None, "b"], "emb": v4.Vector(np.zeros((3, 8), "f4")),
                        "size": v4.Ordinal(["S", "L", "S"], ["S", "M", "L"]), "photo": v4.Image([png, None, jpg]),
                        "meta": v4.Json([{"a": 1}, {}, None])})
    with v4.open("t.vcol") as f:
        f.read("emb", 1, 2); f.read("photo"); f.verify()

Also: lossy codec columns (v4.Vector(x, codec="gsrvt", max_rmse=0.01), v4.Image(x, max_rmse=4)), arrays whose shape varies (a list of arrays),
v4.Table (a table per row), v4.AV, Json / Yaml with mode="shredded" or "hashed" and typed paths, v4.write_collection, cluster_by=, append and compact.
"""
import builtins
import ctypes as C
import decimal
import json
import os
import struct
import tempfile

import numpy as np

from . import _native, container, media

_UNITS = ["Y", "M", "W", "D", "h", "m", "s", "ms", "us", "ns"]
_V3 = {"i1": 1, "i2": 2, "i4": 3, "i8": 4, "u1": 5, "u2": 6, "u4": 7, "u8": 8, "f4": 9, "f8": 10, "f2": 11}
_NP = {v: "<" + k for k, v in _V3.items()}
_LOGICAL = {"i1": 0x40, "i2": 0x41, "i4": 0x42, "i8": 0x43, "u1": 0x50, "u2": 0x51, "u4": 0x52, "u8": 0x53, "f2": 0x61, "f4": 0x62, "f8": 0x63}
_ELEM = {v: "<" + k for k, v in _LOGICAL.items()}
_TYPES = {0x30: "bool", 0x70: "char", 0x71: "char", 0x72: "char", 0x90: "string", 0xE1: "image", 0xE2: "video", 0xE3: "audio", 0xE4: "vector",
          0xE5: "matrix", 0xE6: "tensor", 0xE8: "nominal", 0xE9: "ordinal", 0xEA: "json", 0xEB: "yaml", 0xE7: "av", 0xEC: "table"}
_TYPES.update({c: np.dtype(t).name for c, t in _ELEM.items()})
_SCALAR, _ARRAY, _FILES, _LABELS, _BLOB = range(5)
_CODECS = {None: 0, "gsrvq": 1, "gsrvt": 2}
_NUM, _BOOL, _DATETIME, _TEXT = 1, 2, 3, 4
_DECIMAL = 0xC0004000


class _TCol(C.Structure):
    _fields_ = [("name", C.c_char_p), ("name_len", C.c_uint32), ("kind", C.c_int), ("dtype", C.c_int), ("unit", C.c_int), ("data", C.c_void_p),
                ("valid", C.c_void_p), ("valid_bits", C.c_void_p), ("offsets", C.c_void_p), ("text", C.c_void_p), ("width", C.c_uint32), ("scale1", C.c_int)]


class _WCol(C.Structure):
    _fields_ = [("kind", C.c_int), ("dtype", C.c_uint32), ("t", _TCol), ("data", C.c_void_p), ("elem", C.c_uint32), ("rank", C.c_uint32),
                ("shape", C.c_uint64 * 8), ("items", C.POINTER(C.c_char_p)), ("lens", C.POINTER(C.c_uint64)), ("fmts", C.POINTER(C.c_uint16)),
                ("valid", C.c_void_p), ("labels", C.c_char_p), ("labels_len", C.c_uint64),
                ("shapes", C.c_void_p), ("codec", C.c_int), ("lossy", C.c_int), ("max_rmse", C.c_double), ("blob", C.c_char_p), ("blob_len", C.c_uint64),
                ("mode", C.c_int)]


class _WOpts(C.Structure):
    _fields_ = [("level", C.c_int), ("threads", C.c_uint32), ("chunk_bytes", C.c_uint64), ("chunk_rows", C.c_uint32), ("collection", C.c_int),
                ("cluster_col", C.c_int32)]


class _Col(C.Structure):
    _fields_ = [("name", C.c_void_p), ("name_len", C.c_uint32), ("kind", C.c_int), ("dtype", C.c_uint32), ("elem", C.c_uint32), ("rank", C.c_uint32),
                ("shape", C.c_uint64 * 8), ("v3_index", C.c_int32), ("has_valid", C.c_int32), ("codec", C.c_int32), ("ragged", C.c_int32),
                ("doc_mode", C.c_int32)]


_lib = None


def _load():
    global _lib
    if _lib is None:
        path = _native.find("_v4")
        if path is None:
            raise ImportError("vcol/_v4.so is not built: run `make v4`")
        L = C.CDLL(path)
        err = [C.c_char_p, C.c_size_t]
        u32, u64, p, i = C.c_uint32, C.c_uint64, C.c_void_p, C.c_int
        for name, res, args in [
                ("v4_write", i, [C.c_char_p, C.POINTER(_WCol), u32, u64, C.POINTER(_WOpts)] + err), ("v4_open", p, [C.c_char_p, i] + err),
                ("v4_close", None, [p]), ("v4_open_buf", p, [C.c_char_p, u64, i] + err), ("v4_open_range", p, [C.c_char_p, u64, u64, i] + err), ("v4_cluster", C.c_int32, [p]), ("v4_nrows", u64, [p]), ("v4_ncols", u32, [p]), ("v4_mode", i, [p]), ("v4_col", i, [p, u32, C.POINTER(_Col)]),
                ("v4_scalars", p, [p] + err), ("v4_shape", i, [p, u32, u64, C.c_void_p] + err), ("v4_valid", i, [p, u32, p] + err), ("v4_read_rows", i, [p, u32, u64, u64, p, u64, C.POINTER(u64)] + err), ("v4_blob", i, [p, u32, C.POINTER(p), C.POINTER(u64)] + err),
                ("v4_item", i, [p, u32, u64, C.POINTER(p), C.POINTER(u64), C.POINTER(u32)] + err), ("v4_labels", i, [p, u32, C.POINTER(p), C.POINTER(u64)]),
                ("v4_verify", i, [p] + err), ("v9_free", None, [p]), ("v9_read_column", i, [p, u32, p, u64] + err), ("v9_col_dtype", i, [p, u32]),
                ("v9_col_kind", i, [p, u32]), ("v9_col_param", C.c_int32, [p, u32]), ("v9_col_count", u32, [p, u32]),
                ("v9_text_table", i, [p, u32, C.POINTER(p), C.POINTER(u64)] + err)]:
            f = getattr(L, name)
            f.restype, f.argtypes = res, args
        _lib = L
    return _lib


# ---------------------------------------------------------------------------------------------------------------- column wrappers

class _Wrap:
    def __init__(self, values, valid=None, *, codec=None, max_rmse=None):
        self.values, self.valid = values, valid
        self.codec, self.max_rmse = codec, max_rmse


class Vector(_Wrap):
    """a numpy array [rows, n], or a list of 1-D arrays of any lengths (None = null). codec="gsrvt" uses the tensor codec, max_rmse makes it lossy."""
    code, ndim = 0xE4, (1,)


class Matrix(_Wrap): code, ndim = 0xE5, (2,)
class Tensor(_Wrap): code, ndim = 0xE6, range(1, 9)


class Image(_Wrap):
    """pixels [rows, h, w(, c)] or a list of arrays of any sizes, or a list of encoded files (bytes); None = null.
    codec="gsrvq" uses the image codec; max_rmse (in pixel levels) makes it lossy."""
    code, ndim = 0xE1, (2, 3)


class Video(_Wrap):
    """[rows, frames, h, w, c], a list of such clips without the rows axis, or a list of encoded files."""
    code, ndim = 0xE2, (4,)


class Audio(_Wrap):
    """[rows, samples(, channels)], a list of such clips, or a list of encoded files."""
    code, ndim = 0xE3, (1, 2)


class Char(_Wrap):
    """a list of one-character strings (None = null)."""


class Decimal(_Wrap):
    """scaled integers: value = integer / 10**places."""
    def __init__(self, values, places, valid=None):
        super().__init__(values, valid)
        self.places = places


class Nominal(_Wrap):
    """a list of names (None = null); `levels` fixes the label order (the labels are 0 .. k-1)."""
    code = 0xE8

    def __init__(self, values, levels=None):
        super().__init__(list(values))
        self.levels = list(levels) if levels is not None else list(dict.fromkeys(v for v in self.values if v is not None))


class Ordinal(Nominal):
    code = 0xE9

    def __init__(self, values, levels):
        super().__init__(values, levels)


class Json(_Wrap):
    """a list of JSON-serializable objects (None = null row).
    mode "text" keeps each document as written, "shredded" stores fields by path, "hashed" also finds documents by the column named `key`.
    `types` maps a dotted object path to a column type ({"t": "vector", "elem": "f4"}, {"t": "table", "columns": {...}}, ...):
    those values are stored as typed columns (not in text mode)."""
    code = 0xEA

    def __init__(self, values, mode="text", key=None, types=None):
        super().__init__(list(values))
        self.mode, self.key, self.types = mode, key, dict(types or {})


class Yaml(Json):
    """like Json; in text mode a str is YAML source and is kept byte for byte."""
    code = 0xEB


class Table(_Wrap):
    """one nested table per row: a list of lists of dicts (None = null). `columns` maps a column name to its type, as in Json types;
    columns not named are inferred from the values."""
    def __init__(self, values, columns=None):
        super().__init__([None if v is None else list(v) for v in values])
        self.columns = dict(columns or {})


class AV(_Wrap):
    """one clip per row: video [frames, h, w, c] uint8 and audio [samples(, channels)], fetched separately and returned together.
    Lists of arrays (None = null in both) or lists of encoded files."""
    def __init__(self, video, audio, fps=None, sample_rate=None):
        super().__init__(list(video))
        self.audio, self.fps, self.sample_rate = list(audio), fps, sample_rate


# ---------------------------------------------------------------------------------------------------------------- types by declaration

def _plain(v):
    """a value as JSON keeps it (numpy scalars -> python)."""
    return v.item() if isinstance(v, np.generic) else v


def _infer(values):
    for v in values:
        if v is None:
            continue
        v = _plain(v)
        if isinstance(v, bool): return {"t": "bool"}
        if isinstance(v, int): continue
        if isinstance(v, float): return {"t": "f8"}
        if isinstance(v, str): return {"t": "string"}
        if isinstance(v, decimal.Decimal): return {"t": "decimal", "places": max(0, -v.as_tuple().exponent)}
        if isinstance(v, (bytes, bytearray)): return {"t": "image", "form": "file"}
        if isinstance(v, np.ndarray):
            return {"t": {1: "vector", 2: "matrix"}.get(v.ndim, "tensor"), "elem": v.dtype.str[1:]}
        return {"t": "json"}
    ints = [v for v in values if v is not None]
    return {"t": "i8" if ints else "string"}


def _typed(decl, values):
    """(declaration, values with None for null) -> the column that write() takes."""
    t = decl.get("t")
    present = [v is not None for v in values]
    if t in _V3 or t == "bool":
        a = np.zeros(len(values), "?" if t == "bool" else "<" + t)
        for i, v in enumerate(values):
            if v is not None:
                a[i] = v
                if t[0] in "iu" and int(a[i]) != v:
                    raise ValueError(f"{v!r} does not fit {t}")
        return a if all(present) else np.ma.array(a, mask=[not p for p in present])
    if t == "char":
        return Char(values)
    if t == "string":
        if not any(present):
            raise ValueError("a string column that is all null is not supported")
        return list(values)
    if t == "datetime":
        unit = decl.get("unit", "ms")
        return np.array([np.datetime64("NaT") if v is None else np.datetime64(v, unit) for v in values], "datetime64[%s]" % unit)
    if t == "decimal":
        places = decl.get("places", 0)
        ints = []
        for v in values:
            x = decimal.Decimal(0 if v is None else str(v)).scaleb(places)
            if x != int(x):
                raise ValueError(f"{v!r} has more than {places} decimal places")
            ints.append(int(x))
        return Decimal(np.array(ints, "<i8"), places, None if all(present) else present)
    if t in ("nominal", "ordinal"):
        levels = decl.get("levels")
        if t == "ordinal" and levels is None:
            raise ValueError("an ordinal type needs levels")
        return (Ordinal if t == "ordinal" else Nominal)(values, levels)
    if t in ("json", "yaml"):
        return (Json if t == "json" else Yaml)(values, decl.get("mode", "text"), None, decl.get("types"))
    if t == "table":
        return Table(values, decl.get("columns"))
    wrapper = {"vector": Vector, "matrix": Matrix, "tensor": Tensor, "image": Image, "video": Video, "audio": Audio}.get(t)
    if wrapper is None:
        raise ValueError(f"unknown type {t!r}")
    kw = {"codec": decl.get("codec"), "max_rmse": decl.get("max_rmse")}
    if any(isinstance(v, (bytes, bytearray)) for v in values):
        return wrapper(list(values), **kw)
    elem = decl.get("elem", "u1" if t in ("image", "video") else "i2" if t == "audio" else "f4")
    return wrapper([None if v is None else np.asarray(v, "<" + elem) for v in values], **kw)


# ---------------------------------------------------------------------------------------------------------------- writing

def _label_table(levels):
    if not levels or len(levels) > 65536:
        raise ValueError("a label column needs 1 to 65536 levels")
    names = [n.encode("utf-8") for n in levels]
    lw = 1 if len(names) <= 256 else 2
    longest = max(map(len, names))
    nlw = 1 if longest < 256 else 2 if longest < 65536 else 4
    rows = b"".join(i.to_bytes(lw, "little") + len(n).to_bytes(nlw, "little") + n for i, n in enumerate(names))
    return b"CLB4" + bytes([lw, nlw, 0, 0]) + rows + b"clb4", lw


def _numbers(v):
    """1-D values -> (array, mask of present values or None)."""
    if isinstance(v, np.ma.MaskedArray):
        return np.ascontiguousarray(v.filled(0)), ~np.ma.getmaskarray(v)
    if isinstance(v, list) and any(x is None for x in v):
        present = np.array([x is not None for x in v])
        a = np.array([x for x in v if x is not None])
        out = np.zeros(len(v), a.dtype)
        out[present] = a
        return out, present
    return np.ascontiguousarray(v), None


def _doc_bytes(v, yaml_syntax):
    if v is None:
        return None
    if not yaml_syntax:
        return json.dumps(v, ensure_ascii=False, allow_nan=False, separators=(",", ":")).encode("utf-8")
    import yaml
    if isinstance(v, str):
        yaml.safe_load(v)                                            # must parse; the text is stored as given
        return v.encode("utf-8")
    return yaml.safe_dump(v, allow_unicode=True, sort_keys=False).encode("utf-8")


class _Builder:
    def __init__(self):
        self.keep = []
        self.nrows = None

    def rows(self, n, name):
        if self.nrows is None:
            self.nrows = n
        elif self.nrows != n:
            raise ValueError(f"column {name!r} has {n} rows, expected {self.nrows}")

    def ptr(self, a):
        a = np.ascontiguousarray(a)
        self.keep.append(a)
        return a.ctypes.data

    def scalar(self, w, kind, data, v3, logical, valid=None):
        w.kind, w.dtype = _SCALAR, logical
        w.t.kind, w.t.dtype, w.t.data = kind, v3, None if data is None else self.ptr(data)
        if valid is not None:
            w.t.valid = self.ptr(np.asarray(valid, np.uint8))

    def text(self, w, values):
        enc = [b"" if v is None else v.encode("utf-8") for v in values]
        off = np.zeros(len(enc) + 1, np.int64)
        np.cumsum([len(e) for e in enc], out=off[1:])
        self.scalar(w, _TEXT, None, 0, 0x90, None if None not in values else [v is not None for v in values])
        w.t.offsets, w.t.text = self.ptr(off), self.ptr(np.frombuffer(b"".join(enc) + b"\0", np.uint8))

    def files(self, w, code, values, formats):
        n = len(values)
        items = (C.c_char_p * n)(*values)                            # pointers to the bytes objects themselves
        lens = (C.c_uint64 * n)(*[0 if v is None else len(v) for v in values])
        fmts = (C.c_uint16 * n)(*formats)
        self.keep += [values, items, lens, fmts]
        w.kind, w.dtype = _FILES, code
        w.elem = 0x41 if code == 0xE3 else 0x50 if code in (0xE1, 0xE2) else 0
        w.items, w.lens, w.fmts = items, lens, fmts
        if any(v is None for v in values):
            w.valid = self.ptr(np.array([v is not None for v in values], np.uint8))

    def array(self, w, name, v):
        codec = v.codec or (("gsrvq" if isinstance(v, Image) else "gsrvt") if v.max_rmse is not None else None)
        if codec not in _CODECS:
            raise ValueError(f"column {name!r}: unknown codec {codec!r}")
        if isinstance(v.values, (list, tuple)):
            present = [x is not None for x in v.values]
            arrays = [None if x is None else np.asarray(x) for x in v.values]
            shown = [a for a in arrays if a is not None]
            if not shown or len({(a.dtype.str[1:], a.ndim) for a in shown}) != 1:
                raise ValueError(f"column {name!r}: the arrays need one element type and one number of dimensions")
            key, ndim = shown[0].dtype.str[1:], shown[0].ndim
            fixed = len({a.shape for a in shown}) == 1
            self.rows(len(arrays), name)
            if fixed:
                a = np.zeros((len(arrays),) + shown[0].shape, shown[0].dtype)
                for i, x in enumerate(arrays):
                    if x is not None:
                        a[i] = x
            else:
                if codec == "gsrvt":
                    raise ValueError(f"column {name!r}: the tensor codec needs one shape for all rows")
                shapes = np.zeros((len(arrays), ndim), "<u4")
                for i, x in enumerate(arrays):
                    if x is not None:
                        shapes[i] = x.shape
                a = np.concatenate([x.reshape(-1) for x in shown])
                w.shapes = self.ptr(shapes)
            valid = None if all(present) else present
        else:
            a = np.ascontiguousarray(v.values)
            key, ndim, fixed, valid = a.dtype.str[1:], a.ndim - 1, True, v.valid
            self.rows(len(a), name)
        if key not in _LOGICAL or ndim not in v.ndim:
            raise ValueError(f"column {name!r}: element type {key!r} with {ndim} dimensions does not fit this column type")
        w.kind, w.dtype, w.elem, w.rank = _ARRAY, v.code, _LOGICAL[key], ndim
        if fixed:
            for i, n in enumerate(a.shape[1:]):
                w.shape[i] = n
        w.codec, w.lossy, w.max_rmse = _CODECS[codec], v.max_rmse is not None, float(v.max_rmse or 0)
        if w.lossy and not codec:
            raise ValueError(f"column {name!r}: a lossy column needs a codec")
        w.data = self.ptr(a.astype(a.dtype.newbyteorder("<"), copy=False))
        if valid is not None:
            w.valid = self.ptr(np.asarray(valid, np.uint8))

    def blob(self, w, code, payload, present, mode=1):
        self.keep.append(payload)
        w.kind, w.dtype, w.blob, w.blob_len, w.mode = _BLOB, code, payload, len(payload), mode
        if not all(present):
            w.valid = self.ptr(np.array(present, np.uint8))

    def add(self, w, name, v, columns):
        if name == _PERM:
            self.rows(len(v), name)
            self.scalar(w, _NUM, np.asarray(v, "<u4"), _V3["u4"], 0x52)
        elif isinstance(v, Json) and v.mode != "text":
            self.rows(len(v.values), name)
            self.blob(w, v.code, _pack_docs(v, columns, self.opts), [x is not None for x in v.values], 2 if v.mode == "hashed" else 1)
        elif isinstance(v, Table):
            self.rows(len(v.values), name)
            self.blob(w, 0xEC, _pack_table(v, self.opts), [x is not None for x in v.values])
        elif isinstance(v, AV):
            self.rows(len(v.values), name)
            if len(v.audio) != len(v.values) or any((a is None) != (b is None) for a, b in zip(v.values, v.audio)):
                raise ValueError(f"column {name!r}: every clip needs both video and audio")
            self.blob(w, 0xE7, _pack(b"VAV1", {"fps": v.fps, "sample_rate": v.sample_rate},
                                     _image({"video": Video(v.values), "audio": Audio(v.audio)}, self.opts)), [x is not None for x in v.values])
        elif isinstance(v, (Json, Yaml)):
            if v.types or v.key:
                raise ValueError(f"column {name!r}: typed paths and keys need mode 'shredded' or 'hashed'")
            docs = [_doc_bytes(x, isinstance(v, Yaml)) for x in v.values]
            self.rows(len(docs), name)
            self.files(w, v.code, docs, [0 if d is None else (49 if isinstance(v, Yaml) else 48) for d in docs])
        elif isinstance(v, (Image, Video, Audio)) and isinstance(v.values, (list, tuple)) and any(isinstance(x, (bytes, bytearray)) for x in v.values):
            data = [None if x is None else bytes(x) for x in v.values]
            if v.codec or v.max_rmse is not None:
                raise ValueError(f"column {name!r}: files are kept as they are; pass pixels or samples to use a codec")
            self.rows(len(data), name)
            self.files(w, v.code, data, [0 if d is None else media.FORMATS[media.detect(d)] for d in data])
        elif isinstance(v, (Vector, Matrix, Tensor, Image, Video, Audio)):
            self.array(w, name, v)
        elif isinstance(v, Nominal):
            table, lw = _label_table(v.levels)
            index = {n: i for i, n in enumerate(v.levels)}
            if len(index) != len(v.levels):
                raise ValueError(f"column {name!r}: duplicate level")
            unknown = [x for x in v.values if x is not None and x not in index]
            if unknown:
                raise ValueError(f"column {name!r}: {unknown[0]!r} is not one of the levels")
            self.rows(len(v.values), name)
            codes = np.array([0 if x is None else index[x] for x in v.values], "<u%d" % lw)
            self.scalar(w, _NUM, codes, _V3["u%d" % lw], v.code, None if None not in v.values else [x is not None for x in v.values])
            w.kind, w.labels, w.labels_len = _LABELS, table, len(table)
            self.keep.append(table)
        elif isinstance(v, Char):
            values = list(v.values)
            if any(x is not None and len(x) != 1 for x in values):
                raise ValueError(f"column {name!r}: a char is one character")
            cps = [0 if x is None else ord(x) for x in values]
            if any(0xD800 <= c <= 0xDFFF for c in cps):
                raise ValueError(f"column {name!r}: a surrogate is not a character")
            top = max(cps, default=0)
            k = 0 if top <= 0x7F else 1 if top <= 0xFFFF else 2
            self.rows(len(values), name)
            self.scalar(w, _NUM, np.array(cps, ["<u1", "<u2", "<u4"][k]), 5 + k, 0x70 + k, None if None not in values else [x is not None for x in values])
        elif isinstance(v, Decimal):
            a, valid = _numbers(v.values)
            if not 0 <= v.places <= 18:
                raise ValueError("decimal places must be 0 to 18")
            self.rows(len(a), name)
            self.scalar(w, _NUM, a.astype("<i8", casting="same_kind"), 4, _DECIMAL | v.places, valid if v.valid is None else v.valid)
            w.t.scale1 = v.places + 1
        elif isinstance(v, list) and any(isinstance(x, str) for x in v):
            if not all(x is None or isinstance(x, str) for x in v):
                raise ValueError(f"column {name!r} mixes text and other values")
            self.rows(len(v), name)
            self.text(w, v)
        else:
            a, valid = _numbers(v)
            if a.ndim != 1:
                raise ValueError(f"column {name!r}: wrap arrays in v4.Vector, v4.Matrix or v4.Tensor")
            self.rows(len(a), name)
            if a.dtype.kind == "M":
                unit = np.datetime_data(a.dtype)[0]
                if unit not in _UNITS or np.datetime_data(a.dtype)[1] != 1:
                    raise ValueError(f"column {name!r}: unsupported datetime unit")
                self.scalar(w, _DATETIME, a.view("<i8"), 4, 0x43)
                w.t.unit = _UNITS.index(unit)
                if valid is not None:
                    raise ValueError(f"column {name!r}: use NaT for missing datetimes")
            elif a.dtype.kind == "b":
                self.scalar(w, _BOOL, a.astype("u1"), 5, 0x30, valid)
            else:
                key = a.dtype.str[1:]
                if key not in _V3:
                    raise ValueError(f"column {name!r}: unsupported dtype {a.dtype}")
                self.scalar(w, _NUM, a.astype("<" + key, copy=False), _V3[key], _LOGICAL[key], valid)


_PERM = "\0perm"


def write(path, columns, *, level=3, threads=0, chunk_bytes=8 << 20, chunk_rows=65536, cluster_by=None, _collection=False):
    """writes a version 4 file. `columns`: name -> values (numpy array, masked array, list of str, or one of the wrappers).
    level < 0 stores everything uncompressed. cluster_by sorts the rows by that column (the original order is kept, File.original_rows())."""
    L = _load()
    columns = dict(columns)
    cluster = -1
    if cluster_by is not None:
        order = _sort_order(columns[cluster_by])
        columns = {n: _permute(v, order) for n, v in columns.items()}
        cluster = list(columns).index(cluster_by)
        columns[_PERM] = order.astype("<u4")
    b = _Builder()
    b.opts = {"level": level, "threads": threads, "chunk_bytes": chunk_bytes, "chunk_rows": chunk_rows}
    cols = (_WCol * len(columns))()
    for w, (name, v) in zip(cols, columns.items()):
        raw = name.encode("utf-8")
        if not raw or (name != _PERM and (raw[0] == 0 or b"\0" in raw)):
            raise ValueError("bad column name")
        b.keep.append(raw)
        w.t.name, w.t.name_len = raw, len(raw)
        b.add(w, name, v, columns)
    err = C.create_string_buffer(300)
    collection = 0 if not _collection else 1 if len(columns) == 2 and not any(d.get("t") == "table" for d in columns["doc"].types.values()) else 2
    opt = _WOpts(level, threads, chunk_bytes, chunk_rows, collection, cluster)
    if L.v4_write(os.fsencode(path), cols, len(columns), b.nrows or 0, C.byref(opt), err, len(err)):
        raise ValueError(err.value.decode("utf-8", "replace"))


def write_collection(path, documents, *, key="_id", types=None, columns=None, **kw):
    """an unstructured file: documents (dicts) with the unique field `key`, stored hashed by it. `columns`: more ordinary columns."""
    docs = [dict(d) for d in documents]
    ids = [d.pop(key) for d in docs]
    cols = {"_id": ids if isinstance(ids[0], str) else np.asarray(ids), "doc": Json(docs, "hashed", "_id", types)}
    cols.update(columns or {})
    write(path, cols, _collection=True, **kw)


def _sort_order(v):
    if isinstance(v, Nominal):
        index = {n: i for i, n in enumerate(v.levels)}
        keys = [(x is None, index.get(x, 0)) for x in v.values]
    elif isinstance(v, (Decimal, Char)):
        a = v.values
        keys = [(x is None, 0 if x is None else x) for x in a]
    elif isinstance(v, list):
        keys = [(x is None, "" if x is None else x) for x in v]
    else:
        a = np.ma.asarray(v)
        if a.ndim != 1:
            raise ValueError("cluster_by needs a column of single values")
        return np.argsort(a, kind="stable")
    return np.array(sorted(range(len(keys)), key=keys.__getitem__), np.int64)


def _permute(v, order):
    if isinstance(v, np.ndarray):
        return v[order]
    if isinstance(v, list):
        return [v[i] for i in order]
    new = object.__new__(type(v))
    new.__dict__.update(v.__dict__)
    new.values = _permute(v.values, order)
    if getattr(v, "valid", None) is not None:
        new.valid = np.asarray(v.valid)[order]
    if isinstance(v, AV):
        new.audio = _permute(v.audio, order)
    return new


# ---------------------------------------------------------------------------------------------------------------- blob payloads

def _pack(magic, meta, *parts):
    """magic | u32 meta length | meta JSON | pad to 8 | (u64 length | bytes | pad to 8)*"""
    m = json.dumps(meta, separators=(",", ":")).encode()
    out = [magic, struct.pack("<I", len(m)), m, b"\0" * (-(8 + len(m)) % 8)]
    for p in parts:
        out += [struct.pack("<Q", len(p)), p, b"\0" * (-len(p) % 8)]
    return b"".join(out)


def _unpack(magic, data, nparts):
    if data[:4] != magic:
        raise ValueError("bad blob column")
    n = struct.unpack_from("<I", data, 4)[0]
    meta = json.loads(data[8:8 + n])
    at, parts = 8 + n + (-(8 + n) % 8), []
    for _ in range(nparts):
        if at + 8 > len(data):
            raise ValueError("bad blob column")
        k = struct.unpack_from("<Q", data, at)[0]
        at += 8
        if k > len(data) - at:
            raise ValueError("bad blob column")
        parts.append(data[at:at + k])
        at += k + (-k % 8)
    return meta, parts


def _image(columns, opts):
    """a version 4 file as bytes."""
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "v4")
        write(p, columns, **opts)
        with builtins.open(p, "rb") as f:
            return f.read()


def _pack_table(v, opts):
    offsets = np.zeros(len(v.values) + 1, "<u8")
    np.cumsum([0 if r is None else len(r) for r in v.values], out=offsets[1:])
    rows = [r for t in v.values if t is not None for r in t]
    names = list(dict.fromkeys(list(v.columns) + [k for r in rows for k in r]))
    decls = {n: v.columns.get(n) or _infer([r.get(n) for r in rows]) for n in names}
    cols = {n: _typed(decls[n], [r.get(n) for r in rows]) for n in names} if rows else {}
    return _pack(b"VTB1", {"columns": decls}, offsets.tobytes(), _image(cols, opts) if cols else b"")


def _take_path(doc, parts):
    """removes a dotted object path from a copy of doc -> (found, value)."""
    for k in parts[:-1]:
        if not isinstance(doc.get(k), dict):
            return False, None
        doc[k] = dict(doc[k])
        doc = doc[k]
    if parts[-1] not in doc:
        return False, None
    return True, doc.pop(parts[-1])


_ROW, _KEY = "\x01r", "\x01k"


def _pack_docs(v, columns, opts):
    from . import docs as vdoc
    yaml_syntax = v.code == 0xEB
    values = []
    for x in v.values:
        if yaml_syntax and isinstance(x, str):
            import yaml
            x = yaml.safe_load(x)
        values.append(x)
    keys = None
    if v.mode == "hashed":
        if v.key not in columns:
            raise ValueError("hashed documents need key= naming a column of the table")
        keys = [_plain(k) for k in columns[v.key]]
        if len(set(keys)) != len(keys) or any(k is None for k in keys):
            raise ValueError("the key column must be unique and never null")
    elif v.mode != "shredded":
        raise ValueError("mode is 'text', 'shredded' or 'hashed'")
    paths = {p: [] for p in v.types}
    missing = {p: [] for p in v.types}
    stored = []
    for row, doc in enumerate(values):
        if (v.types or keys is not None) and doc is not None and not isinstance(doc, dict):
            raise ValueError("typed paths and hashed lookup need documents that are objects")
        d = dict(doc) if isinstance(doc, dict) else doc
        for p in v.types:
            found, x = _take_path(d, p.split(".")) if d is not None else (False, None)
            paths[p].append(x)
            if not found:
                missing[p].append(row)
        if v.types or keys is not None:
            d = dict(d or {})
            d[_ROW] = row
            if keys is not None:
                d[_KEY] = keys[row]
        stored.append(d)
    typed = _image({p: _typed(v.types[p], paths[p]) for p in v.types}, opts) if v.types else b""
    store = vdoc.build(stored, key=_KEY if keys is not None else None, level=max(1, opts["level"]))
    meta = {"key": v.key, "types": v.types, "missing": missing}
    return _pack(b"VDX1", meta, typed, store)


# ---------------------------------------------------------------------------------------------------------------- reading

class File:
    """one version 4 image: a file, a segment of a container, or bytes."""

    def __init__(self, source, profile=2, _range=None):
        L = self._L = _load()
        self._err = C.create_string_buffer(300)
        self.profile = profile
        if isinstance(source, (bytes, bytearray)):
            self._f = L.v4_open_buf(bytes(source), len(source), profile, self._err, 300)
        elif _range:
            self._f = L.v4_open_range(os.fsencode(source), _range[0], _range[1], profile, self._err, 300)
        else:
            self._f = L.v4_open(os.fsencode(source), profile, self._err, 300)
        if not self._f:
            raise ValueError(self._err.value.decode("utf-8", "replace"))
        self.nrows = L.v4_nrows(self._f)
        self.mode = L.v4_mode(self._f)
        self._cols, self._cache, self._perm = {}, {}, None
        cluster = L.v4_cluster(self._f)
        self.cluster_by = None
        for i in range(L.v4_ncols(self._f)):
            c = _Col()
            L.v4_col(self._f, i, C.byref(c))
            name = C.string_at(c.name, c.name_len)
            if i == cluster:
                self.cluster_by = name.decode("utf-8")
            if name[:1] != b"\0":
                self._cols[name.decode("utf-8")] = (i, c)
            elif name == b"\0perm":
                self._perm = c

    def close(self):
        for x in self._cache.values():
            _close_cached(x)
        self._cache = {}
        if self._f:
            self._L.v4_close(self._f)
            self._f = None

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()

    @property
    def names(self):
        return list(self._cols)

    def _col(self, name):
        if not self._f:
            raise ValueError("file is closed")
        return self._cols[name]

    def _check(self, rc):
        if rc:
            raise ValueError(self._err.value.decode("utf-8", "replace"))

    def dtype(self, name):
        c = self._col(name)[1]
        return "decimal" if c.dtype >= _DECIMAL else _TYPES[c.dtype]

    def shape(self, name, row=None):
        """row shape of an array column (of one row when the shapes vary)."""
        i, c = self._col(name)
        if c.kind != _ARRAY:
            return ()
        if row is None:
            return None if c.ragged else tuple(c.shape[:c.rank])
        s = (C.c_uint64 * 8)()
        self._check(self._L.v4_shape(self._f, i, row, C.cast(s, C.c_void_p), self._err, 300))
        return tuple(s[:c.rank])

    def valid(self, name):
        out = np.empty(self.nrows, np.uint8)
        self._check(self._L.v4_valid(self._f, self._col(name)[0], out.ctypes.data, self._err, 300))
        return out.astype(bool)

    def _range(self, start, count):
        count = self.nrows - start if count is None else count
        if start < 0 or count < 0 or start + count > self.nrows:
            raise IndexError("rows out of range")
        return start, count

    def item(self, name, row):
        """the bytes of one file or text document value (None for a null row)."""
        out, n, fmt = C.c_void_p(), C.c_uint64(), C.c_uint32()
        self._check(self._L.v4_item(self._f, self._col(name)[0], row, C.byref(out), C.byref(n), C.byref(fmt), self._err, 300))
        if not out.value:
            return None
        try:
            return C.string_at(out, n.value)
        finally:
            self._L.v9_free(out)

    def levels(self, name):
        """{label: name} of a nominal or ordinal column."""
        p, n = C.c_void_p(), C.c_uint64()
        if self._L.v4_labels(self._f, self._col(name)[0], C.byref(p), C.byref(n)):
            raise ValueError(f"{name!r} is not a nominal or ordinal column")
        b = C.string_at(p, n.value)
        lw, nlw, o, out = b[4], b[5], 8, {}
        while o < len(b) - 4:
            label = int.from_bytes(b[o:o + lw], "little")
            ln = int.from_bytes(b[o + lw:o + lw + nlw], "little")
            o += lw + nlw
            out[label] = b[o:o + ln].decode("utf-8")
            o += ln
        return out

    def _scalars(self):
        v3 = self._L.v4_scalars(self._f, self._err, 300)
        if not v3:
            raise ValueError(self._err.value.decode("utf-8", "replace"))
        return v3

    def original_rows(self):
        """for a clustered file: element i is the row number row i had before sorting."""
        if self._perm is None:
            return None
        v3 = self._scalars()
        a = np.empty(self.nrows, "<u4")
        self._check(self._L.v9_read_column(v3, self._perm.v3_index, a.ctypes.data, a.nbytes, self._err, 300))
        return a

    def _rows(self, i, start, count):
        size = C.c_uint64()
        self._check(self._L.v4_read_rows(self._f, i, start, count, None, 0, C.byref(size), self._err, 300))
        out = np.empty(size.value, np.uint8)
        self._check(self._L.v4_read_rows(self._f, i, start, count, out.ctypes.data, out.nbytes, C.byref(size), self._err, 300))
        return out

    # ---- blob columns

    def _blob(self, name):
        if name in self._cache:
            return self._cache[name]
        i, c = self._col(name)
        p, n = C.c_void_p(), C.c_uint64()
        self._check(self._L.v4_blob(self._f, i, C.byref(p), C.byref(n), self._err, 300))
        data = C.string_at(p, n.value)
        if c.dtype == 0xE7:
            meta, (img,) = _unpack(b"VAV1", data, 1)
            out = (meta, File(img, self.profile))
        elif c.dtype == 0xEC:
            meta, (off, img) = _unpack(b"VTB1", data, 2)
            off = np.frombuffer(off, "<u8")
            child = File(img, self.profile) if img else None
            if len(off) != self.nrows + 1 or off[0] or np.any(np.diff(off.astype("<i8")) < 0) or int(off[-1]) != (child.nrows if child else 0):
                raise ValueError("bad nested table offsets")
            out = (meta, off, child)
        else:
            from . import docs as vdoc
            meta, (img, store) = _unpack(b"VDX1", data, 2)
            typed = File(img, self.profile) if img else None
            if typed and typed.nrows != self.nrows:
                raise ValueError("typed columns do not match the documents")
            d = vdoc.Documents(store)
            if len(d) != self.nrows:
                raise ValueError("document store does not match the table")
            out = (meta, typed, d)
        self._cache[name] = out
        return out

    def _restore(self, meta, typed, doc, values=None):
        """a stored document with its row marks and typed values put back."""
        if not isinstance(doc, dict) or _ROW not in doc:
            return doc
        row = doc.pop(_ROW)
        doc.pop(_KEY, None)
        if not 0 <= row < self.nrows:
            raise ValueError("bad row mark in a document")
        for p in meta["types"]:
            if row in meta["missing"][p]:
                continue
            value = values[p][row] if values else typed.read(p, row, 1)[0]
            if values is None:
                value = _decode(typed.dtype(p), value) if typed.valid(p)[row] else None
            d = doc
            *head, last = p.split(".")
            for k in head:
                d = d.setdefault(k, {})
            d[last] = value
        return doc

    def _documents(self, name, start, count, valid):
        meta, typed, store = self._blob(name)
        values = None
        if typed:
            values = {}
            for p in meta["types"]:
                v = typed.read(p)
                ok = typed.valid(p)
                values[p] = [_decode(typed.dtype(p), v[r]) if ok[r] else None for r in range(self.nrows)]
        if meta["key"] is None:                                  # input order
            docs = {r: store.get(r) for r in range(start, start + count)}
        else:
            docs = {}
            for d in store:
                docs[d[_ROW]] = d
        out = []
        for r in range(start, start + count):
            d = docs.get(r)
            d = self._restore(meta, typed, d, values)
            out.append(None if valid is not None and not valid[r - start] else d)
        return out

    def get(self, name, key):
        """the document with this key of a hashed document column (one chunk and one hash probe are decoded)."""
        meta, typed, store = self._blob(name)
        if meta["key"] is None:
            raise ValueError("not a hashed document column")
        return self._restore(meta, typed, store.get(_plain(key)))

    def field(self, name, which, path):
        """one field of one document: `which` is a row (shredded) or a key (hashed), `path` a dotted object path."""
        meta, typed, store = self._blob(name)
        head, *rest = path.split(".")
        typed_here = [p for p in meta["types"] if p == path]
        if typed_here:
            doc = store.get(_plain(which), _ROW)
            if doc in meta["missing"][path]:
                raise KeyError((which, path))
            return _decode(typed.dtype(path), typed.read(path, doc, 1)[0]) if typed.valid(path)[doc] else None
        value = store.get(_plain(which), head)                   # only the chunk and streams of this top level field are decoded
        for k in rest:
            value = value[k]
        return value

    def read(self, name, start=0, count=None):
        """values of rows [start, start + count): arrays for array and number columns (masked when there are nulls), lists for text,
        names, decimals, documents, files (bytes), arrays of varying shape, nested tables (lists of dicts) and AV ((video, audio))."""
        i, c = self._col(name)
        start, count = self._range(start, count)
        stop = start + count
        if c.kind == _FILES:
            out = [self.item(name, r) for r in range(start, stop)]
            return [None if x is None else x.decode("utf-8") for x in out] if c.dtype in (0xEA, 0xEB) else out
        valid = self.valid(name)[start:stop] if c.has_valid else None
        if c.kind == _BLOB:
            present = lambda r: valid is None or valid[r - start]
            if c.dtype in (0xEA, 0xEB):
                return self._documents(name, start, count, valid)
            if c.dtype == 0xE7:
                meta, child = self._blob(name)
                return [(child.read("video", r, 1)[0], child.read("audio", r, 1)[0]) if present(r) else None for r in range(start, stop)]
            meta, off, child = self._blob(name)
            out = []
            for r in range(start, stop):
                if not present(r):
                    out.append(None)
                    continue
                a, n = int(off[r]), int(off[r + 1] - off[r])
                cols = {}
                for col in meta["columns"]:
                    v = child.read(col, a, n) if n else []
                    ok = child.valid(col)[a:a + n] if n else []
                    cols[col] = [_decode(child.dtype(col), _plain(v[k])) if ok[k] and not _is_nat(v[k]) else None for k in range(n)]
                out.append([{col: cols[col][k] for col in cols} for k in range(n)])
            return out
        if c.kind == _ARRAY:
            raw = self._rows(i, start, count)
            if c.ragged:
                a, out, at = raw.view(_ELEM[c.elem]), [], 0
                for r in range(start, stop):
                    s = self.shape(name, r)
                    n = int(np.prod(s))
                    out.append(a[at:at + n].reshape(s) if valid is None or valid[r - start] else None)
                    at += n
                return out
            out = raw.view(_ELEM[c.elem]).reshape((count,) + self.shape(name))
            if valid is None:
                return out
            return np.ma.array(out, mask=np.broadcast_to(~valid.reshape((-1,) + (1,) * c.rank), out.shape))
        v3 = self._scalars()
        a = np.empty(self.nrows, _NP[self._L.v9_col_dtype(v3, c.v3_index)])
        self._check(self._L.v9_read_column(v3, c.v3_index, a.ctypes.data, a.nbytes, self._err, 300))
        a = a[start:stop]
        kind = self._L.v9_col_kind(v3, c.v3_index)
        nulls = lambda seq: seq if valid is None else [x if ok else None for x, ok in zip(seq, valid)]
        if c.dtype in (0xE8, 0xE9):
            names = self.levels(name)
            try:
                return [None if valid is not None and not valid[k] else names[x] for k, x in enumerate(a.tolist())]
            except KeyError:
                raise ValueError("a row holds a label that is not in the table") from None
        if c.dtype == 0x90:
            p, n = C.c_void_p(), C.c_uint64()
            self._check(self._L.v9_text_table(v3, c.v3_index, C.byref(p), C.byref(n), self._err, 300))
            blob = C.string_at(p, n.value)
            k = self._L.v9_col_count(v3, c.v3_index)
            off = np.frombuffer(blob, "<u4", k + 1)
            base = 4 * (k + 1)
            table = [blob[base + off[t]:base + off[t + 1]].decode("utf-8") for t in range(k)]
            if len(a) and int(a.max()) >= k:
                raise ValueError("text id out of range")
            return nulls([table[t] for t in a])
        if 0x70 <= c.dtype <= 0x72:
            return nulls([chr(x) for x in a.tolist()])
        if c.dtype >= _DECIMAL:
            places = c.dtype - _DECIMAL
            return nulls([decimal.Decimal(x).scaleb(-places) for x in a.tolist()])
        if c.dtype == 0x30:
            a = a.astype(bool)
        elif c.dtype == 0x43 and kind == 2:
            a = a.view("<M8[%s]" % _UNITS[self._L.v9_col_param(v3, c.v3_index)])
        elif c.dtype == 0x63 and kind == 3:
            a = a / 10.0 ** self._L.v9_col_param(v3, c.v3_index)
        return a if valid is None else np.ma.array(a, mask=~valid)

    def verify(self):
        """reads and decodes every block and value and checks the hashes and the padding, blob columns included."""
        self._check(self._L.v4_verify(self._f, self._err, 300))
        for name, (i, c) in self._cols.items():
            if c.kind == _BLOB:
                got = self._blob(name)
                for x in got:
                    if isinstance(x, File):
                        x.verify()
                self.read(name)


def _close_cached(x):
    for y in x:
        if isinstance(y, File) or type(y).__name__ == "Documents":
            y.close()


def _decode(dtype, v):
    """a JSON or YAML value kept as text inside a typed column -> the object."""
    if dtype == "json" and isinstance(v, str):
        return json.loads(v)
    if dtype == "yaml" and isinstance(v, str):
        import yaml
        return yaml.safe_load(v)
    return v


def _is_nat(v):
    return isinstance(v, np.datetime64) and np.isnat(v)


def _join(parts):
    if isinstance(parts[0], np.ndarray):
        if any(isinstance(p, np.ma.MaskedArray) for p in parts):
            return np.ma.concatenate(parts)
        return np.concatenate(parts)
    return [x for p in parts for x in p]


class Dataset:
    """a container of version 4 segments (made by append), read as one table."""

    def __init__(self, path, profile=2):
        with container.read_lock(path):
            trailer = container.read_trailer(path)
            segs = sorted(trailer["segments"], key=lambda s: s["row_start"])
            if trailer["ngroups"] != 1:
                raise ValueError("column groups are not supported for version 4")
            self.files = []
            try:
                for s in segs:
                    f = File(path, profile, _range=(s["off"], s["len"]))
                    self.files.append(f)
                    if f.nrows != s["nrows"] or [(n, f.dtype(n)) for n in f.names] != [(n, self.files[0].dtype(n)) for n in self.files[0].names]:
                        raise ValueError("the segments do not agree")
            except Exception:
                self.close()
                raise
        first = self.files[0]
        self.nrows = sum(f.nrows for f in self.files)
        self.mode = max(f.mode for f in self.files)
        self.names, self.cluster_by = first.names, None

    def close(self):
        for f in self.files:
            f.close()

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()

    def dtype(self, name):
        return self.files[0].dtype(name)

    def _find(self, row):
        for f in self.files:
            if row < f.nrows:
                return f, row
            row -= f.nrows
        raise IndexError("row out of range")

    def read(self, name, start=0, count=None):
        count = self.nrows - start if count is None else count
        if start < 0 or count < 0 or start + count > self.nrows:
            raise IndexError("rows out of range")
        parts, at = [], 0
        for f in self.files:
            a, b = max(start - at, 0), min(start + count - at, f.nrows)
            if a < b:
                parts.append(f.read(name, a, b - a))
            at += f.nrows
        return _join(parts) if parts else self.files[0].read(name, 0, 0)

    def valid(self, name):
        return np.concatenate([f.valid(name) for f in self.files])

    def item(self, name, row):
        f, r = self._find(row)
        return f.item(name, r)

    def shape(self, name, row=None):
        if row is None:
            shapes = {f.shape(name) for f in self.files}
            return shapes.pop() if len(shapes) == 1 else None
        f, r = self._find(row)
        return f.shape(name, r)

    def get(self, name, key):
        for f in reversed(self.files):                           # the newest segment wins
            try:
                return f.get(name, key)
            except KeyError:
                pass
        raise KeyError(key)

    def verify(self):
        for f in self.files:
            f.verify()


def open(path, profile=2):
    """profile 0: no decoder runs; 1: zstd only; 2 (the default): codecs, files and documents too."""
    return Dataset(path, profile) if container.is_container(path) else File(path, profile)


# ---------------------------------------------------------------------------------------------------------------- append and compact

def append(path, columns, **kw):
    """adds rows as a new segment; nothing already in the file is rewritten."""
    with container._Lock(path):
        state = container._state(path)
        rows = state["rows"]
        with tempfile.TemporaryDirectory(dir=os.path.dirname(os.path.abspath(path))) as d:
            seg = os.path.join(d, "segment")
            write(seg, columns, **kw)
            with Dataset(path) if state["gen"] else File(path) as old, File(seg) as new:
                if sorted((n, old.dtype(n)) for n in old.names) != sorted((n, new.dtype(n)) for n in new.names):
                    raise ValueError("appended columns must have the same names and types")
                n = new.nrows
            container._append_segments(path, [(seg, rows, n, 0)], rows + n, 1, state["size"])


def _spec(ds, name):
    """the column of an open file or container as write() takes it."""
    files = getattr(ds, "files", [ds])
    f = files[0]
    i, c = f._cols[name]
    values = ds.read(name)
    ok = ds.valid(name) if any(x._cols[name][1].has_valid for x in files) else None
    if c.kind == _FILES:
        if c.dtype in (0xEA, 0xEB):
            if c.dtype == 0xEB:
                return Yaml(values)
            return Json([None if v is None else json.loads(v) for v in values])
        return {0xE1: Image, 0xE2: Video, 0xE3: Audio}[c.dtype](values)
    if c.kind == _BLOB:
        if c.dtype == 0xE7:
            meta = f._blob(name)[0]
            return AV([None if v is None else v[0] for v in values], [None if v is None else v[1] for v in values], meta["fps"], meta["sample_rate"])
        if c.dtype == 0xEC:
            decls = {}
            for x in files:
                decls.update(x._blob(name)[0]["columns"])
            return Table(values, decls)
        meta = f._blob(name)[0]
        return (Json if c.dtype == 0xEA else Yaml)(values, "hashed" if meta["key"] else "shredded", meta["key"], meta["types"])
    if c.kind == _ARRAY:
        wrapper = {0xE1: Image, 0xE2: Video, 0xE3: Audio, 0xE4: Vector, 0xE5: Matrix, 0xE6: Tensor}[c.dtype]
        codec = {1: "gsrvq", 2: "gsrvt"}.get(c.codec)            # stored again bit exact: lossy values are not degraded twice
        if isinstance(values, list):
            return wrapper(values, codec=codec)
        if ok is None:
            return wrapper(np.ma.getdata(values), codec=codec)
        return wrapper(np.ma.getdata(values), ok, codec=codec)
    if c.dtype in (0xE8, 0xE9):
        levels = []
        for x in files:
            levels += [v for v in x.levels(name).values() if v not in levels]
        return (Ordinal if c.dtype == 0xE9 else Nominal)(values, levels)
    if 0x70 <= c.dtype <= 0x72:
        return Char(values)
    if c.dtype >= _DECIMAL:
        places = c.dtype - _DECIMAL
        ints = np.array([0 if v is None else int(v.scaleb(places)) for v in values], "<i8")
        return Decimal(ints, places, None if ok is None else ok)
    return values


def compact(path, **kw):
    """rewrites a container (or file) as one segment, replacing it atomically."""
    with container._Lock(path):
        with (Dataset(path) if container.is_container(path) else File(path)) as ds:
            columns = {n: _spec(ds, n) for n in ds.names}
            files = getattr(ds, "files", [ds])
            if files[0].cluster_by:
                kw.setdefault("cluster_by", files[0].cluster_by)
            collection = ds.mode >= 2
        tmp = path + ".compact-" + os.urandom(8).hex()
        try:
            write(tmp, columns, _collection=collection, **kw)
            os.replace(tmp, path)
        finally:
            if os.path.exists(tmp):
                os.remove(tmp)
