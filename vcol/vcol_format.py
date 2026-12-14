"""
vcol_format.py — VCL7 binary header: encode, decode, validate (see SPEC.md).

This module is the single Python implementation of the on-disk header. It has
no dependency on the engine or on numpy: it turns a plain "model" dict into
bytes and back, and every offset, length and count is checked before use.
"""

from __future__ import annotations

import struct
import zlib
from typing import Any

MAGIC = b"VCL7"
PREFIX_FMT = "<4sHBBQQII"
PREFIX_SIZE = 32
MAX_HEADER_BYTES = 64 * 1024 * 1024
MAX_META_JSON_BYTES = 1 << 20
MAX_COLUMNS = 65_535
MAX_CHUNKS = 1 << 28
MAX_SECTIONS = 32

FLAG_PARQUET = 1

# Section kinds
SEC_STRINGS, SEC_TABLES, SEC_COLUMNS, SEC_CHUNKS = 1, 2, 3, 4
SEC_MSB_DIR, SEC_CHUNK_REFS, SEC_TRANSFORMS, SEC_TRANSFORM_COLS, SEC_ROW_PERM = 5, 6, 7, 8, 9
SEC_META_JSON = 0x80000001
_REQUIRED = {SEC_STRINGS, SEC_TABLES, SEC_COLUMNS, SEC_CHUNKS, SEC_MSB_DIR, SEC_CHUNK_REFS}

_SECDIR_HEAD = struct.Struct("<II")
_SECDIR_ENTRY = struct.Struct("<IIQQII")
_TABLE = struct.Struct("<IBBBB8sIIQ")
_COLUMN = struct.Struct("<IIIIBBBBIQQQQII")
_CHUNK = struct.Struct("<IIQQQII")
_MSB = struct.Struct("<II4III")
_TRANSFORM = struct.Struct("<IIBBHI")
_ROW_PERM = struct.Struct("<IB3xQ16x")
_RECORD_SIZE = {
    SEC_STRINGS: 1, SEC_TABLES: 32, SEC_COLUMNS: 64, SEC_CHUNKS: 40, SEC_MSB_DIR: 32,
    SEC_CHUNK_REFS: 4, SEC_TRANSFORMS: 16, SEC_TRANSFORM_COLS: 4, SEC_ROW_PERM: 32,
    SEC_META_JSON: 1,
}
for _s, _n in ((_SECDIR_ENTRY, 32), (_TABLE, 32), (_COLUMN, 64), (_CHUNK, 40), (_MSB, 32),
               (_TRANSFORM, 16), (_ROW_PERM, 32)):
    assert _s.size == _n, (_s.format, _s.size)
assert struct.calcsize(PREFIX_FMT) == PREFIX_SIZE

NO_TABLE = 0xFFFFFFFF   # table_id of auxiliary columns (e.g. the row permutation)
NO_COLUMN = 0xFFFFFFFF

# Codecs (COLUMNS.codec and prefix default_codec)
CODEC_NONE, CODEC_ZSTD, CODEC_ZLIB = 0, 1, 2
CODEC_BSS, CODEC_NIBBLE, CODEC_TEXT_ZSTD_DICT, CODEC_BLOCKED = 16, 17, 18, 19
_KNOWN_CODECS = {0, 1, 2, 16, 17, 18, 19}

# Logical types
LT_INT8, LT_INT16, LT_INT32, LT_INT64 = 1, 2, 3, 4
LT_UINT8, LT_UINT16, LT_UINT32, LT_UINT64 = 5, 6, 7, 8
LT_FLOAT32, LT_FLOAT64, LT_BOOL, LT_UTF8, LT_TIMESTAMP, LT_DECIMAL, LT_VALIDITY = 9, 10, 11, 12, 13, 14, 15
LTYPE_TO_DTYPE = {
    LT_INT8: "int8", LT_INT16: "int16", LT_INT32: "int32", LT_INT64: "int64",
    LT_UINT8: "uint8", LT_UINT16: "uint16", LT_UINT32: "uint32", LT_UINT64: "uint64",
    LT_FLOAT32: "float32", LT_FLOAT64: "float64", LT_BOOL: "bool", LT_TIMESTAMP: "int64",
}
DTYPE_TO_LTYPE = {v: k for k, v in LTYPE_TO_DTYPE.items() if k != LT_TIMESTAMP}
_ITEMSIZE = {"int8": 1, "int16": 2, "int32": 4, "int64": 8, "uint8": 1, "uint16": 2, "uint32": 4,
             "uint64": 8, "float32": 4, "float64": 8, "bool": 1}

# Table lookup modes
LOOKUP_NAMES = ["nibble", "vector", "volumetric", "unique"]
LOOKUP_CODES = {n: i for i, n in enumerate(LOOKUP_NAMES)}

# Transform kinds
TRANSFORM_KINDS = ["datetime", "float_scaled", "int_delta", "raw_numeric", "text_adaptive", "float_bss",
                   "float_scaled_bss"]
TRANSFORM_CODES = {n: i for i, n in enumerate(TRANSFORM_KINDS)}

COL_SORTED = 1
COL_HAS_VALIDITY = 2

# TRANSFORMS.param layout (u16):
#   bits 0-7   step (int_delta: the base multiple, currently 21; otherwise 0)
#   bits 8-11  original logical type (LT_* of the caller's dtype; 0 = default int64 / float64)
#   bit  12    timezone-aware datetime column (values are UTC instants)
PARAM_STEP_MASK = 0xFF
PARAM_ORIG_SHIFT = 8
PARAM_ORIG_MASK = 0xF
PARAM_TZ_AWARE = 1 << 12
_PARAM_KNOWN = PARAM_STEP_MASK | (PARAM_ORIG_MASK << PARAM_ORIG_SHIFT) | PARAM_TZ_AWARE


def make_param(step: int = 0, orig_ltype: int = 0, tz_aware: bool = False) -> int:
    return (step & PARAM_STEP_MASK) | ((orig_ltype & PARAM_ORIG_MASK) << PARAM_ORIG_SHIFT) | (
        PARAM_TZ_AWARE if tz_aware else 0)


def split_param(param: int) -> tuple[int, int, bool]:
    return (param & PARAM_STEP_MASK, (param >> PARAM_ORIG_SHIFT) & PARAM_ORIG_MASK,
            bool(param & PARAM_TZ_AWARE))


class VcolFormatError(ValueError):
    """Raised for any malformed or inconsistent VCL7 file."""


def _align8(n: int) -> int:
    return (n + 7) & ~7


def _fail(msg: str):
    raise VcolFormatError(msg)


# ---------------------------------------------------------------------
# Encoding
# ---------------------------------------------------------------------

class _Strings:
    def __init__(self) -> None:
        self.buf = bytearray()
        self.index: dict[str, tuple[int, int]] = {}

    def add(self, s: str) -> tuple[int, int]:
        hit = self.index.get(s)
        if hit is not None:
            return hit
        raw = s.encode("utf-8")
        ref = (len(self.buf), len(raw))
        self.buf += raw
        self.index[s] = ref
        return ref


def build_header(model: dict[str, Any]) -> bytes:
    """
    model keys:
      tables:     [{table_id, lookup_mode(str), index_bytes, bit_breaks, is_linked,
                    first_col, n_cols, n_unique}]
      columns:    [{name, table_id, local_col, ltype, codec, sorted, has_validity, decimal_exp,
                    crc32, blob_off, blob_len, n_values, raw_len, validity_col}]
      chunks:     [{n_rows, blob_off, blob_len, start_row, crc32}]   (chunk_id = list index)
      msb_dir:    [(table_id, msb_tuple, [chunk_ids])]
      transforms: [(raw_name, kind(str), param, [column_indices])]
      row_perm:   {col_index, mode, n_rows} or None
      meta_json:  bytes or None
    """
    strings = _Strings()

    tables = bytearray()
    for t in model["tables"]:
        breaks = list(t["bit_breaks"])
        if not 1 <= len(breaks) <= 8:
            _fail("bit_breaks must have 1..8 entries")
        tables += _TABLE.pack(
            t["table_id"], LOOKUP_CODES[t["lookup_mode"]], t["index_bytes"], len(breaks),
            1 if t["is_linked"] else 0, bytes(breaks) + b"\x00" * (8 - len(breaks)),
            t["first_col"], t["n_cols"], t["n_unique"],
        )

    columns = bytearray()
    for c in model["columns"]:
        off, ln = strings.add(c["name"])
        flags = (COL_SORTED if c["sorted"] else 0) | (COL_HAS_VALIDITY if c.get("has_validity") else 0)
        columns += _COLUMN.pack(
            off, ln, c["table_id"], c["local_col"], c["ltype"], c["codec"], flags,
            c.get("decimal_exp", 0), c["crc32"], c["blob_off"], c["blob_len"], c["n_values"],
            c["raw_len"], c.get("validity_col", NO_COLUMN), 0,
        )

    chunks = bytearray()
    for cid, ch in enumerate(model["chunks"]):
        chunks += _CHUNK.pack(cid, ch["n_rows"], ch["blob_off"], ch["blob_len"], ch["start_row"],
                              ch["crc32"], 0)

    msb = bytearray()
    refs = bytearray()
    ref_count = 0
    for tid, msb_tuple, cids in sorted(model["msb_dir"], key=lambda e: (e[0], tuple(e[1]))):
        m = list(msb_tuple)
        if len(m) > 4:
            _fail("at most 4 MSB levels")
        msb += _MSB.pack(tid, len(m), *(m + [0] * (4 - len(m))), ref_count, len(cids))
        refs += struct.pack(f"<{len(cids)}I", *sorted(cids))
        ref_count += len(cids)

    transforms = bytearray()
    tcols = bytearray()
    tcol_count = 0
    for raw_name, kind, param, col_idx in model["transforms"]:
        off, ln = strings.add(raw_name)
        transforms += _TRANSFORM.pack(off, ln, TRANSFORM_CODES[kind], len(col_idx), param, tcol_count)
        tcols += struct.pack(f"<{len(col_idx)}I", *col_idx)
        tcol_count += len(col_idx)

    sections: list[tuple[int, bytes, int]] = [
        (SEC_STRINGS, bytes(strings.buf), len(strings.buf)),
        (SEC_TABLES, bytes(tables), len(model["tables"])),
        (SEC_COLUMNS, bytes(columns), len(model["columns"])),
        (SEC_CHUNKS, bytes(chunks), len(model["chunks"])),
        (SEC_MSB_DIR, bytes(msb), len(model["msb_dir"])),
        (SEC_CHUNK_REFS, bytes(refs), ref_count),
    ]
    if model["transforms"]:
        sections.append((SEC_TRANSFORMS, bytes(transforms), len(model["transforms"])))
        sections.append((SEC_TRANSFORM_COLS, bytes(tcols), tcol_count))
    rp = model.get("row_perm")
    if rp is not None:
        sections.append((SEC_ROW_PERM, _ROW_PERM.pack(rp["col_index"], rp["mode"], rp["n_rows"]), 1))
    if model.get("meta_json"):
        mj = model["meta_json"]
        if len(mj) > MAX_META_JSON_BYTES:
            _fail("meta_json too large")
        sections.append((SEC_META_JSON, bytes(mj), len(mj)))

    cursor = _align8(_SECDIR_HEAD.size + _SECDIR_ENTRY.size * len(sections))
    directory = bytearray(_SECDIR_HEAD.pack(len(sections), 0))
    body = bytearray()
    for kind, payload, count in sections:
        directory += _SECDIR_ENTRY.pack(kind, 0, cursor, len(payload), count, _RECORD_SIZE[kind])
        padded = payload + b"\x00" * (_align8(len(payload)) - len(payload))
        body += padded
        cursor += len(padded)
    directory += b"\x00" * (_align8(len(directory)) - len(directory))
    out = bytes(directory) + bytes(body)
    if len(out) > MAX_HEADER_BYTES:
        _fail("header too large")
    return out


def build_prefix(header: bytes, data_len: int, codec: int, flags: int = 0, minor: int = 0) -> bytes:
    if len(header) % 8:
        _fail("header length must be a multiple of 8")
    return struct.pack(PREFIX_FMT, MAGIC, minor, codec, flags, len(header), data_len,
                       zlib.crc32(header) & 0xFFFFFFFF, 0)


# ---------------------------------------------------------------------
# Decoding
# ---------------------------------------------------------------------

def parse_prefix(buf: bytes | memoryview, file_size: int) -> dict[str, int]:
    if file_size < PREFIX_SIZE or len(buf) < PREFIX_SIZE:
        _fail("truncated file")
    magic, minor, codec, flags, header_len, data_len, crc, _ = struct.unpack_from(PREFIX_FMT, buf, 0)
    if magic != MAGIC:
        _fail(f"unknown magic {bytes(magic)!r}")
    if codec not in (CODEC_NONE, CODEC_ZSTD, CODEC_ZLIB):
        _fail(f"unknown default codec {codec}")
    if flags & ~FLAG_PARQUET:
        _fail(f"unknown flag bits {flags:#x}")
    if header_len % 8 or header_len > MAX_HEADER_BYTES:
        _fail("invalid header length")
    if PREFIX_SIZE + header_len + data_len != file_size:
        _fail("header/data lengths do not match file size")
    if flags & FLAG_PARQUET:
        if header_len != 0:
            _fail("parquet-fallback files must have an empty header")
    elif header_len == 0:
        _fail("empty header")
    return {"minor": minor, "codec": codec, "flags": flags, "header_len": header_len,
            "data_len": data_len, "header_crc32": crc}


def _section_dir(h: memoryview) -> dict[int, tuple[int, int, int]]:
    hl = len(h)
    if hl < _SECDIR_HEAD.size:
        _fail("header too small")
    n, _res = _SECDIR_HEAD.unpack_from(h, 0)
    if n > MAX_SECTIONS:
        _fail("too many sections")
    if _SECDIR_HEAD.size + n * _SECDIR_ENTRY.size > hl:
        _fail("section directory out of bounds")
    out: dict[int, tuple[int, int, int]] = {}
    spans: list[tuple[int, int]] = []
    for i in range(n):
        kind, flags, off, length, count, rec = _SECDIR_ENTRY.unpack_from(h, _SECDIR_HEAD.size + i * _SECDIR_ENTRY.size)
        if flags:
            _fail("unknown section flags")
        if kind in out:
            _fail(f"duplicate section kind {kind}")
        if kind not in _RECORD_SIZE:
            if kind & 0x80000000:
                continue                      # unknown optional section: skip
            _fail(f"unknown required section {kind}")
        if rec != _RECORD_SIZE[kind]:
            _fail(f"bad record size for section {kind}")
        if off % 8 or off + length > hl or off < _SECDIR_HEAD.size + n * _SECDIR_ENTRY.size:
            _fail(f"section {kind} out of bounds")
        if length != count * rec:
            _fail(f"section {kind} length/count mismatch")
        spans.append((off, off + length))
        out[kind] = (off, length, count)
    spans.sort()
    for (a0, a1), (b0, b1) in zip(spans, spans[1:]):
        if b0 < a1:
            _fail("overlapping sections")
    missing = _REQUIRED - set(out)
    if missing:
        _fail(f"missing required sections {sorted(missing)}")
    return out


def parse_header(header: bytes | memoryview, data_len: int, header_crc32: int | None = None) -> dict[str, Any]:
    h = memoryview(header)
    if header_crc32 is not None and (zlib.crc32(h) & 0xFFFFFFFF) != header_crc32:
        _fail("header CRC mismatch")
    secs = _section_dir(h)

    def sec(kind: int) -> tuple[int, int, int]:
        return secs.get(kind, (0, 0, 0))

    s_off, s_len, _ = sec(SEC_STRINGS)
    strings = h[s_off:s_off + s_len]

    def text(off: int, ln: int) -> str:
        if off + ln > s_len:
            _fail("string reference out of bounds")
        try:
            return bytes(strings[off:off + ln]).decode("utf-8")
        except UnicodeDecodeError:
            _fail("invalid UTF-8 in string pool")

    t_off, _, t_n = sec(SEC_TABLES)
    c_off, _, c_n = sec(SEC_COLUMNS)
    k_off, _, k_n = sec(SEC_CHUNKS)
    m_off, _, m_n = sec(SEC_MSB_DIR)
    r_off, _, r_n = sec(SEC_CHUNK_REFS)
    if c_n > MAX_COLUMNS:
        _fail("too many columns")
    if k_n > MAX_CHUNKS:
        _fail("too many chunks")

    columns = []
    for i in range(c_n):
        (name_off, name_len, tid, local, ltype, codec, flags, dexp, crc, boff, blen, nvals, raw_len,
         vcol, _res) = _COLUMN.unpack_from(h, c_off + i * 64)
        if codec not in _KNOWN_CODECS:
            _fail(f"column {i}: unsupported codec {codec}")
        if flags & ~(COL_SORTED | COL_HAS_VALIDITY):
            _fail(f"column {i}: unknown flags")
        if boff % 8 or boff + blen > data_len:
            _fail(f"column {i}: blob out of bounds")
        if ltype not in LTYPE_TO_DTYPE and ltype not in (LT_UTF8, LT_DECIMAL, LT_VALIDITY):
            _fail(f"column {i}: unknown logical type {ltype}")
        if dexp > 18 or (dexp and ltype != LT_DECIMAL):
            _fail(f"column {i}: bad decimal_exp")
        if (codec == CODEC_TEXT_ZSTD_DICT) != (ltype == LT_UTF8):
            _fail(f"column {i}: text codec / type mismatch")
        if codec == CODEC_BLOCKED and ltype in (LT_UTF8, LT_VALIDITY):
            _fail(f"column {i}: the blocked codec is for numeric columns")
        if vcol != NO_COLUMN and vcol >= c_n:
            _fail(f"column {i}: bad validity column")
        columns.append({
            "name": text(name_off, name_len), "table_id": tid, "local_col": local, "ltype": ltype,
            "codec": codec, "sorted": bool(flags & COL_SORTED), "has_validity": bool(flags & COL_HAS_VALIDITY),
            "decimal_exp": dexp, "crc32": crc, "blob_off": boff, "blob_len": blen, "n_values": nvals,
            "raw_len": raw_len, "validity_col": vcol,
        })

    tables = []
    seen_tids: set[int] = set()
    for i in range(t_n):
        tid, mode, ibytes, nbrk, linked, brk, first, ncols, nuniq = _TABLE.unpack_from(h, t_off + i * 32)
        if tid in seen_tids or tid == NO_TABLE:
            _fail("duplicate or reserved table id")
        seen_tids.add(tid)
        if mode >= len(LOOKUP_NAMES) or ibytes not in (1, 2, 4) or not 1 <= nbrk <= 8 or linked > 1:
            _fail(f"table {tid}: invalid fields")
        if first + ncols > c_n:
            _fail(f"table {tid}: column range out of bounds")
        for j in range(first, first + ncols):
            if columns[j]["table_id"] != tid:
                _fail(f"table {tid}: column {j} belongs to another table")
        tables.append({
            "table_id": tid, "lookup_mode": LOOKUP_NAMES[mode], "index_bytes": ibytes,
            "bit_breaks": list(brk[:nbrk]), "is_linked": bool(linked), "first_col": first,
            "n_cols": ncols, "n_unique": nuniq,
        })

    chunks = []
    expect_start = 0
    for i in range(k_n):
        cid, nrows, boff, blen, start, crc, _res = _CHUNK.unpack_from(h, k_off + i * 40)
        if cid != i:
            _fail("chunk ids must equal their index")
        if boff % 8 or boff + blen > data_len:
            _fail(f"chunk {i}: blob out of bounds")
        if start != expect_start:
            _fail(f"chunk {i}: start_row not contiguous")
        expect_start += nrows
        chunks.append({"n_rows": nrows, "blob_off": boff, "blob_len": blen, "start_row": start, "crc32": crc})

    total_rows = expect_start
    t0 = next((t for t in tables if t["table_id"] == 0), None)
    if t0 is not None:
        if total_rows and t0["n_unique"] != total_rows:
            _fail("table 0 row count does not match the chunks")
        total_rows = t0["n_unique"]
        for j in range(t0["first_col"], t0["first_col"] + t0["n_cols"]):
            if columns[j]["n_values"] != total_rows:
                _fail(f"column {j}: n_values must equal the row count in table 0")

    for i, c in enumerate(columns):
        if c["ltype"] == LT_VALIDITY:
            if c["table_id"] != NO_TABLE or c["has_validity"] or c["codec"] in (CODEC_TEXT_ZSTD_DICT, CODEC_BSS,
                                                                               CODEC_NIBBLE):
                _fail(f"column {i}: invalid validity column")
            if c["n_values"] != total_rows or c["raw_len"] != (total_rows + 7) // 8:
                _fail(f"column {i}: validity bitmap size does not match the row count")
        if c["has_validity"] != (c["validity_col"] != NO_COLUMN):
            _fail(f"column {i}: validity flag and validity_col disagree")
        if c["has_validity"] and columns[c["validity_col"]]["ltype"] != LT_VALIDITY:
            _fail(f"column {i}: validity_col does not reference a validity column")

    refs = struct.unpack_from(f"<{r_n}I", h, r_off) if r_n else ()
    if any(r >= k_n for r in refs):
        _fail("chunk reference out of range")
    msb_dir = []
    prev_key = None
    for i in range(m_n):
        tid, n_msb, a, b, c, d, first, nref = _MSB.unpack_from(h, m_off + i * 32)
        if n_msb > 4 or first + nref > r_n:
            _fail("bad MSB directory entry")
        key = (tid, (a, b, c, d)[:n_msb])
        if prev_key is not None and key <= prev_key:
            _fail("MSB directory not strictly sorted")
        prev_key = key
        msb_dir.append((tid, key[1], list(refs[first:first + nref])))

    transforms = []
    tr_off, _, tr_n = sec(SEC_TRANSFORMS)
    tc_off, _, tc_n = sec(SEC_TRANSFORM_COLS)
    tcols = struct.unpack_from(f"<{tc_n}I", h, tc_off) if tc_n else ()
    for i in range(tr_n):
        off, ln, kind, nsub, param, first = _TRANSFORM.unpack_from(h, tr_off + i * 16)
        if kind >= len(TRANSFORM_KINDS) or first + nsub > tc_n or nsub == 0:
            _fail("bad transform entry")
        if param & ~_PARAM_KNOWN or (param >> PARAM_ORIG_SHIFT) & PARAM_ORIG_MASK > LT_TIMESTAMP:
            _fail("bad transform param")
        idx = list(tcols[first:first + nsub])
        if any(x >= c_n for x in idx):
            _fail("transform column out of range")
        transforms.append((text(off, ln), TRANSFORM_KINDS[kind], param, idx))

    row_perm = None
    rp_off, _, rp_n = sec(SEC_ROW_PERM)
    if rp_n:
        col, mode, nrows = _ROW_PERM.unpack_from(h, rp_off)
        if mode not in (0, 1, 2) or col >= c_n or nrows != total_rows:
            _fail("bad row permutation record")
        row_perm = {"col_index": col, "mode": mode, "n_rows": nrows}

    meta_json = None
    mj_off, mj_len, _ = sec(SEC_META_JSON)
    if mj_len:
        if mj_len > MAX_META_JSON_BYTES:
            _fail("meta_json too large")
        meta_json = bytes(h[mj_off:mj_off + mj_len])

    return {"tables": tables, "columns": columns, "chunks": chunks, "msb_dir": msb_dir,
            "transforms": transforms, "row_perm": row_perm, "meta_json": meta_json,
            "n_rows": total_rows}


def parse_meta_json(raw: bytes | None, column_names: set[str]) -> dict[str, dict[str, str]]:
    """Strictly validates META_JSON: {"tz": {column: label}} and nothing else is interpreted."""
    if not raw:
        return {"tz": {}}
    import json
    try:
        obj = json.loads(raw.decode("utf-8"))
    except (UnicodeDecodeError, ValueError, RecursionError):
        _fail("META_JSON is not valid JSON")
    if not isinstance(obj, dict):
        _fail("META_JSON must be an object")
    tz = obj.get("tz", {})
    if not isinstance(tz, dict) or len(tz) > MAX_COLUMNS:
        _fail("META_JSON tz must be an object")
    for k, v in tz.items():
        if k not in column_names or not isinstance(v, str) or len(v) > 64:
            _fail("META_JSON tz entry is invalid")
    return {"tz": dict(tz)}


def column_dtype_str(col: dict[str, Any]) -> str:
    """numpy dtype name a column decodes to ('utf8' for text)."""
    lt = col["ltype"]
    if lt == LT_UTF8:
        return "utf8"
    if lt == LT_VALIDITY:
        return "uint8"
    if lt == LT_DECIMAL:
        n = col["n_values"]
        size = col["raw_len"] // n if n else 4
        if size not in (4, 8):
            _fail("decimal column must be int32 or int64")
        return "int32" if size == 4 else "int64"
    return LTYPE_TO_DTYPE[lt]


def to_reader_meta(parsed: dict[str, Any]) -> dict[str, Any]:
    """Adapts a parsed VCL7 header to the dict shape the Python/C readers use."""
    cols = parsed["columns"]
    col_table = {}
    for gid, c in enumerate(cols):
        codec_name = {CODEC_TEXT_ZSTD_DICT: "text_zstd_dict", CODEC_BSS: "bss",
                      CODEC_BLOCKED: "blocked"}.get(c["codec"], "raw_numpy")
        col_table[gid] = [c["name"], c["table_id"], c["blob_off"], c["blob_len"], column_dtype_str(c),
                          c["n_values"], codec_name, c["sorted"]]
    index_meta = {}
    for t in parsed["tables"]:
        bits = t["bit_breaks"][-1]
        index_meta[t["table_id"]] = {
            "lookup_mode": t["lookup_mode"], "index_bits": bits, "index_bytes": t["index_bytes"],
            "chunk_size": (1 << bits) if t["lookup_mode"] == "volumetric" else 0,
            "bit_breaks": list(t["bit_breaks"]), "cardinality": t["n_unique"],
        }
    schema_transforms = {}
    transform_params = {}
    validity_gid = {}
    for raw, kind, param, idx in parsed["transforms"]:
        transform_params[raw] = param
        vc = cols[idx[0]]["validity_col"]            # a raw column's validity hangs off its first sub-column
        if vc != NO_COLUMN:
            validity_gid[raw] = vc
        if kind in ("float_scaled", "float_scaled_bss"):
            if len(idx) != 1:
                _fail("scaled float transform needs one column")
            kind = f"{kind}:{10 ** cols[idx[0]]['decimal_exp']}"
        schema_transforms[raw] = (kind, list(idx))
    return {
        "row_count": parsed["n_rows"],
        "col_table": col_table,
        "table_index_meta": index_meta,
        "schema_transforms": schema_transforms,
        "transform_params": transform_params,
        "validity_gid": validity_gid,
        "linker_table_ids": sorted(t["table_id"] for t in parsed["tables"] if t["is_linked"]),
        "chunk_index": [[i, c["blob_off"], c["blob_len"], c["start_row"], c["n_rows"]]
                        for i, c in enumerate(parsed["chunks"])],
        "msb_hash_dir": {f"{tid}:{','.join(map(str, m))}": cids for tid, m, cids in parsed["msb_dir"]},
    }


# ---------------------------------------------------------------------
# VCL8 row-group container footer (see SPEC.md §9)
# ---------------------------------------------------------------------

CONTAINER_MAGIC = b"VCL8"
CONTAINER_PREFIX_SIZE = 32
TRAILER_SIZE = 32
_FOOTER_HEAD = struct.Struct("<IIII")
_RG_ENTRY = struct.Struct("<QQQQIII20x")
_RG_STAT = struct.Struct("<IIB7x8s8s")
STAT_INT64, STAT_FLOAT64 = 0, 1
assert _RG_ENTRY.size == 64 and _RG_STAT.size == 32


def build_footer(row_groups: list[dict[str, Any]]) -> bytes:
    """row_groups: [{offset, length, row_offset, n_rows, crc32, stats: {col: (lo, hi)}}]"""
    strings = _Strings()
    entries = bytearray()
    stats = bytearray()
    n_stats = 0
    for rg in row_groups:
        first = n_stats
        for col, (lo, hi) in rg.get("stats", {}).items():
            off, ln = strings.add(col)
            if isinstance(lo, int) and isinstance(hi, int):
                if not (-2**63 <= lo <= hi < 2**63):
                    continue
                kind, a, b = STAT_INT64, struct.pack("<q", lo), struct.pack("<q", hi)
            else:
                kind, a, b = STAT_FLOAT64, struct.pack("<d", float(lo)), struct.pack("<d", float(hi))
            stats += _RG_STAT.pack(off, ln, kind, a, b)
            n_stats += 1
        entries += _RG_ENTRY.pack(rg["offset"], rg["length"], rg["row_offset"], rg["n_rows"],
                                  first, n_stats - first, rg["crc32"])
    pool = bytes(strings.buf)
    body = _FOOTER_HEAD.pack(len(row_groups), n_stats, len(pool), 0) + bytes(entries) + bytes(stats) + pool
    return body + b"\x00" * (_align8(len(body)) - len(body))


def parse_footer(buf: bytes | memoryview, rg_region_end: int) -> list[dict[str, Any]]:
    """Validates and decodes a footer. `rg_region_end` is the file offset where the footer begins."""
    b = memoryview(buf)
    if len(b) < _FOOTER_HEAD.size:
        _fail("footer too small")
    n_rg, n_stats, pool_len, _ = _FOOTER_HEAD.unpack_from(b, 0)
    need = _FOOTER_HEAD.size + n_rg * 64 + n_stats * 32 + pool_len
    if n_rg > MAX_CHUNKS or n_stats > MAX_CHUNKS or need > len(b):
        _fail("footer counts out of bounds")
    ent_off = _FOOTER_HEAD.size
    st_off = ent_off + n_rg * 64
    pool = b[st_off + n_stats * 32: st_off + n_stats * 32 + pool_len]
    out = []
    expect_row = 0
    prev_end = CONTAINER_PREFIX_SIZE
    for i in range(n_rg):
        off, ln, row_off, n_rows, first, nst, crc = _RG_ENTRY.unpack_from(b, ent_off + i * 64)
        if off % 8 or off < prev_end or ln < PREFIX_SIZE or off + ln > rg_region_end:
            _fail(f"row group {i}: bad extent")
        if row_off != expect_row:
            _fail(f"row group {i}: rows not contiguous")
        if first + nst > n_stats:
            _fail(f"row group {i}: stats out of range")
        stats: dict[str, tuple] = {}
        for j in range(first, first + nst):
            noff, nln, kind, lo, hi = _RG_STAT.unpack_from(b, st_off + j * 32)
            if noff + nln > pool_len or kind not in (STAT_INT64, STAT_FLOAT64):
                _fail("bad row-group stat")
            try:
                name = bytes(pool[noff:noff + nln]).decode("utf-8")
            except UnicodeDecodeError:
                _fail("invalid UTF-8 in footer strings")
            fmt = "<q" if kind == STAT_INT64 else "<d"
            stats[name] = (struct.unpack(fmt, lo)[0], struct.unpack(fmt, hi)[0])
        out.append({"rg_id": i, "offset": off, "length": ln, "row_offset": row_off, "n_rows": n_rows,
                    "crc32": crc, "stats": stats})
        expect_row += n_rows
        prev_end = off + ln
    return out
