"""
Volumetric Columnar Storage Engine (.vcol VCL7 — binary header, Zero-RCE)
============================================================================
Upgrades in v5.1 (targeting 5/5 wins vs Zstd Parquet):
  1. Smart Float Encoding (fixes California Housing 808 KB -> < 300 KB):
       - Dictionary-eligible floats (unique < 0.50 * n_rows) stay in the
         dictionary/volumetric pipeline (just like Parquet), with exact
         scaled-int32 storage for the dictionary values when applicable.
       - High-cardinality floats (unique >= 0.50 * n_rows) check for exact
         fixed-point decimal scaling (10^0..10^4 -> int32 = 4B instead of
         float64 = 8B) before Byte-Stream Splitting (BSS) + Zstd.
  2. Text columns use zstd with an embedded dictionary (codec 18).
  3. Zstd Level 6 for column & chunk blobs.
  4. VCL7 binary-header format (see SPEC.md) + C11 compatibility.
"""

from __future__ import annotations

import hashlib
import io
import json
import math
import mmap
import operator
import struct
import zlib
from datetime import datetime, timezone
from typing import Any

import numpy as np

try:
    import zstandard as zstd
    _ZSTD_C = zstd.ZstdCompressor(level=6)
    _ZSTD_D = zstd.ZstdDecompressor()
    HAS_ZSTD = True
except ImportError:
    _ZSTD_C = _ZSTD_D = None
    HAS_ZSTD = False

try:
    import pyarrow as pa
    import pyarrow.compute as pc
    import pyarrow.parquet as pq
    HAS_PYARROW = True
except ImportError:
    pa = pc = pq = None
    HAS_PYARROW = False


# =====================================================================
# .vcol v5 SafeTensors-Style Binary Format Constants
# =====================================================================

from vcol_format import (  # noqa: E402
    CODEC_BLOCKED, CODEC_BSS, CODEC_NONE, CODEC_TEXT_ZSTD_DICT, CODEC_ZLIB, CODEC_ZSTD, DTYPE_TO_LTYPE, FLAG_PARQUET,
    LT_BOOL, LT_DECIMAL, LT_FLOAT32, LT_TIMESTAMP, LT_UINT32, LT_UTF8, LT_VALIDITY,
    LTYPE_TO_DTYPE, column_dtype_str, make_param, NO_TABLE, PREFIX_SIZE, VcolFormatError,
    build_header, build_prefix, parse_header, parse_meta_json, parse_prefix, split_param, to_reader_meta,
)

ROW_PERM_NAME = "__row_perm__"
VALID_PREFIX = "__valid__"
INT_DELTA_STEP = 21


class NoMatch(Exception):
    """A predicate value that cannot occur in the column (so the result is empty)."""

MAX_RAW_BYTES = 1 << 34   # reader-side cap on any decoded blob (decompression-bomb guard)

DTYPE_MAP = {1: np.uint8, 2: np.uint16, 4: np.uint32}
ALLOWED_DTYPES = frozenset({
    "bool", "int8", "uint8", "int16", "uint16",
    "int32", "uint32", "int64", "uint64",
    "float32", "float64",
})


def _align8(n: int) -> int:
    return (n + 7) & ~7


def compress_bytes(data: bytes, codec_flag: int) -> bytes:
    if codec_flag == CODEC_NONE:
        return data
    if codec_flag == CODEC_ZSTD and HAS_ZSTD:
        return _ZSTD_C.compress(data)
    return zlib.compress(data, level=6)


def decompress_bytes(data: bytes | memoryview, codec_flag: int, max_len: int | None = None) -> bytes:
    """Decompresses `data`; when `max_len` is given the output may not exceed it."""
    if codec_flag == CODEC_NONE:
        out = bytes(data) if not isinstance(data, bytes) else data
    elif codec_flag == CODEC_ZSTD:
        if not HAS_ZSTD:
            raise ImportError("zstandard is required to read Zstd-compressed .vcol files.")
        out = _ZSTD_D.decompress(data, max_output_size=max_len) if max_len is not None else _ZSTD_D.decompress(data)
    elif codec_flag == CODEC_ZLIB:
        if max_len is None:
            out = zlib.decompress(data)
        else:
            d = zlib.decompressobj()
            out = d.decompress(data, max_len + 1)
            if d.unconsumed_tail or not d.eof:
                raise VcolFormatError("decompressed size exceeds the declared size")
    else:
        raise ValueError(f"Unsupported codec_flag: {codec_flag}")
    if max_len is not None and len(out) > max_len:
        raise VcolFormatError("decompressed size exceeds the declared size")
    return out


# =====================================================================
# 1. Byte-Stream Splitting (BSS) & 4-Bit Nibble Packing
# =====================================================================

def bss_encode(arr: np.ndarray) -> bytes:
    raw_u8 = np.ascontiguousarray(arr).view(np.uint8).reshape(-1, arr.dtype.itemsize)
    return np.ascontiguousarray(raw_u8.T).tobytes()


def bss_decode(buf: bytes | memoryview, dtype: np.dtype, count: int) -> np.ndarray:
    itemsize = dtype.itemsize
    mat = np.frombuffer(buf, dtype=np.uint8).reshape(itemsize, count)
    return np.ascontiguousarray(mat.T).view(dtype).ravel()


# ---------------------------------------------------------------------
# Blocked numeric columns (codec 19, see SPEC.md "Blocked columns")
# ---------------------------------------------------------------------
BLOCK_BYTES = 64 * 1024                 # raw bytes per block
BLOCKED_MIN_RAW = 256 * 1024            # smaller columns are stored as one blob
BLOCKED_MAX_GROWTH = 1.06               # a blocked column may be at most 6% larger than the one-blob encoding
BLK_VERSION = 1
BLK_F_BSS, BLK_F_FIRST, BLK_F_PREFIX = 1, 2, 4
_BLK_HEAD = struct.Struct("<5I")


def block_values(itemsize: int) -> int:
    return max(1, BLOCK_BYTES // itemsize)


def encode_blocked(raw: np.ndarray, codec_flag: int, bss: bool = False, keys: str = "none") -> bytes:
    """
    Independently compressed blocks of `block_values` values behind a small checked index.
    keys: "first" stores each block's first value (sorted dictionaries: binary search over blocks),
          "prefix" stores the running sum of the values before each block (delta-coded row permutation).
    """
    raw = np.ascontiguousarray(raw)
    n, isz = len(raw), raw.dtype.itemsize
    bv = block_values(isz)
    nb = (n + bv - 1) // bv
    blocks = []
    for s in range(0, n, bv):
        part = raw[s:s + bv]
        blocks.append(compress_bytes(bss_encode(part) if bss else part.tobytes(), codec_flag))
    offs = np.zeros(nb + 1, dtype="<u4")
    offs[1:] = np.cumsum([len(b) for b in blocks], dtype=np.uint64)
    crcs = np.array([zlib.crc32(b) & 0xFFFFFFFF for b in blocks], dtype="<u4")
    flags = (BLK_F_BSS if bss else 0)
    key_bytes = b""
    if keys == "first":
        flags |= BLK_F_FIRST
        key_bytes = np.ascontiguousarray(raw[::bv]).view(f"<u{isz}").astype("<u8").tobytes()
    elif keys == "prefix":
        flags |= BLK_F_PREFIX
        cs = np.cumsum(raw.astype(np.uint64), dtype=np.uint64) & np.uint64(0xFFFFFFFF)
        k = np.zeros(nb, dtype="<u8")
        k[1:] = cs[bv - 1::bv][:nb - 1]
        key_bytes = k.tobytes()
    index = offs.tobytes() + crcs.tobytes() + key_bytes
    head = _BLK_HEAD.pack(BLK_VERSION, bv, nb, flags, zlib.crc32(index) & 0xFFFFFFFF)
    return head + index + b"".join(blocks)


def decode_blocked(view: memoryview | bytes, dtype: np.dtype, n: int, codec_flag: int) -> np.ndarray:
    """All values of a blocked column (a prefix-keyed permutation column yields its stored deltas)."""
    isz = dtype.itemsize
    if len(view) < _BLK_HEAD.size:
        raise VcolFormatError("blocked column: truncated")
    version, bv, nb, flags, index_crc = _BLK_HEAD.unpack_from(view, 0)
    if version != BLK_VERSION or flags & ~7 or bv != block_values(isz) or nb != (n + bv - 1) // bv:
        raise VcolFormatError("blocked column: bad block geometry")
    key_len = 8 * nb if flags & (BLK_F_FIRST | BLK_F_PREFIX) else 0
    if flags & BLK_F_FIRST and flags & BLK_F_PREFIX:
        raise VcolFormatError("blocked column: conflicting key flags")
    pay = _BLK_HEAD.size + 4 * (nb + 1) + 4 * nb + key_len
    if pay > len(view):
        raise VcolFormatError("blocked column: truncated index")
    if (zlib.crc32(view[_BLK_HEAD.size:pay]) & 0xFFFFFFFF) != index_crc:
        raise VcolFormatError("blocked column: index CRC mismatch")
    offs = np.frombuffer(view, dtype="<u4", count=nb + 1, offset=_BLK_HEAD.size)
    crcs = np.frombuffer(view, dtype="<u4", count=nb, offset=_BLK_HEAD.size + 4 * (nb + 1))
    if offs[0] != 0 or (np.diff(offs.astype(np.int64)) < 0).any() or int(offs[-1]) != len(view) - pay:
        raise VcolFormatError("blocked column: bad block offsets")
    out = np.empty(n, dtype=dtype)
    for b in range(nb):
        s, e = b * bv, min(n, (b + 1) * bv)
        comp = view[pay + int(offs[b]):pay + int(offs[b + 1])]
        if (zlib.crc32(comp) & 0xFFFFFFFF) != int(crcs[b]):
            raise VcolFormatError(f"blocked column: block {b} CRC mismatch")
        buf = decompress_bytes(comp, codec_flag, (e - s) * isz)
        if len(buf) != (e - s) * isz:
            raise VcolFormatError(f"blocked column: block {b} has the wrong size")
        out[s:e] = bss_decode(buf, dtype, e - s) if flags & BLK_F_BSS else np.frombuffer(buf, dtype=dtype)
    return out


def pack_nibbles(arr: np.ndarray) -> bytes:
    a = np.asarray(arr, dtype=np.uint8)
    if len(a) % 2 == 1:
        a = np.append(a, np.uint8(0))
    return ((a[0::2] << 4) | (a[1::2] & 0x0F)).tobytes()


def unpack_nibbles(buf: bytes | memoryview, count: int) -> np.ndarray:
    packed = np.frombuffer(buf, dtype=np.uint8)
    out = np.empty(len(packed) * 2, dtype=np.uint8)
    out[0::2] = packed >> 4
    out[1::2] = packed & 0x0F
    return out[:count]


# =====================================================================
# 2. 2-Choice Bucketed 5-Bit Tiny-Pointer Hash Table
# =====================================================================

class TinyPointerTable:
    BUCKET_SIZE = 16

    def __init__(self, expected_items: int, load_factor: float = 0.80):
        total_slots = max(self.BUCKET_SIZE * 2, int(max(1, expected_items) / load_factor))
        self.num_buckets = (total_slots + self.BUCKET_SIZE - 1) // self.BUCKET_SIZE
        capacity = self.num_buckets * self.BUCKET_SIZE

        self.occupied = np.zeros(capacity, dtype=np.bool_)
        self.fingerprints = np.zeros(capacity, dtype=np.uint16)
        self.surrogate_ids = np.zeros(capacity, dtype=np.uint32)
        self.bucket_counts = np.zeros(self.num_buckets, dtype=np.uint8)
        self.overflow: dict[Any, int] = {}

    def _hashes(self, key: Any) -> tuple[int, int, int]:
        digest = hashlib.blake2b(str(key).encode("utf-8"), digest_size=10).digest()
        h0 = int.from_bytes(digest[0:4], "little") % self.num_buckets
        h1 = int.from_bytes(digest[4:8], "little") % self.num_buckets
        fp = int.from_bytes(digest[8:10], "little")
        return h0, h1, fp

    def allocate(self, key: Any, surrogate_id: int) -> int:
        b0, b1, fp = self._hashes(key)
        choice, bucket = (0, b0) if self.bucket_counts[b0] <= self.bucket_counts[b1] else (1, b1)
        base = bucket * self.BUCKET_SIZE
        for slot in range(self.BUCKET_SIZE):
            idx = base + slot
            if not self.occupied[idx]:
                self.occupied[idx] = True
                self.fingerprints[idx] = fp
                self.surrogate_ids[idx] = surrogate_id
                self.bucket_counts[bucket] += 1
                return (choice << 4) | slot
        self.overflow[key] = surrogate_id
        return 0xFF

    def lookup_by_key(self, key: Any) -> int | None:
        b0, b1, fp = self._hashes(key)
        for bucket in (b0, b1):
            base = bucket * self.BUCKET_SIZE
            for slot in range(self.BUCKET_SIZE):
                idx = base + slot
                if self.occupied[idx] and self.fingerprints[idx] == fp:
                    return int(self.surrogate_ids[idx])
        return self.overflow.get(key)


# =====================================================================
# 3. Conditional Value Splitters & Zero-RCE Adaptive Text Codec
# =====================================================================

_US_PER_DAY = 86_400_000_000


def _datetime_parts(col_name: str, us: np.ndarray) -> dict[str, np.ndarray]:
    us = np.asarray(us, dtype=np.int64)
    days = us // _US_PER_DAY
    rem = us - days * _US_PER_DAY
    d = days.astype("datetime64[D]")
    mo = d.astype("datetime64[M]")
    year = d.astype("datetime64[Y]").astype(np.int64) + 1970
    if len(year) and (int(year.min()) < -32768 or int(year.max()) > 32767):
        raise ValueError(f"column {col_name!r}: year outside the supported range -32768..32767")
    parts = {
        f"{col_name}__year":   year.astype(np.int16),
        f"{col_name}__month":  (mo.astype(np.int64) % 12 + 1).astype(np.uint8),
        f"{col_name}__day":    ((d - mo.astype("datetime64[D]")).astype(np.int64) + 1).astype(np.uint8),
        f"{col_name}__hour":   (rem // 3_600_000_000).astype(np.uint8),
        f"{col_name}__minute": (rem // 60_000_000 % 60).astype(np.uint8),
        f"{col_name}__second": (rem // 1_000_000 % 60).astype(np.uint8),
        f"{col_name}__ms":     (rem // 1000 % 1000).astype(np.uint16),
        f"{col_name}__us":     (rem % 1000).astype(np.uint16),
    }
    return parts


def decompose_datetime(col_name: str, us: np.ndarray) -> dict[str, np.ndarray]:
    """Splits int64 microseconds-since-epoch (UTC) into calendar parts; all-zero optional parts are dropped."""
    parts = _datetime_parts(col_name, us)
    return {k: v for k, v in parts.items() if np.any(v != 0) or k.endswith(("__year", "__month", "__day"))}


def civil_to_us(year, month, day, hour, minute, second, ms, us) -> np.ndarray:
    """Calendar fields (proleptic Gregorian, UTC) -> datetime64[us]; integer arithmetic only (Hinnant's days_from_civil)."""
    y = year - (month <= 2)
    era = y // 400
    yoe = y - era * 400
    doy = (153 * ((month + 9) % 12) + 2) // 5 + day - 1
    doe = yoe * 365 + yoe // 4 - yoe // 100 + doy
    days = era * 146_097 + doe - 719_468
    total = days * _US_PER_DAY + ((hour * 60 + minute) * 60 + second) * 1_000_000 + ms * 1000 + us
    return total.astype("datetime64[us]")


def _datetime_to_us(val: Any) -> int:
    """One datetime / datetime64 value -> int64 microseconds since the epoch (UTC)."""
    if isinstance(val, np.datetime64):
        return int(val.astype("datetime64[us]").astype(np.int64))
    if isinstance(val, datetime):
        if val.tzinfo is not None:
            val = val.astimezone(timezone.utc).replace(tzinfo=None)
        return int(np.array([val], dtype="datetime64[us]").astype(np.int64)[0])
    raise NoMatch


def _try_scale_float_to_int(arr: np.ndarray) -> tuple[int | None, np.ndarray | None]:
    """
    Checks if a float64 array is an exact fixed-point decimal (scale 10^0..10^4)
    fitting in int32 (4 bytes instead of 8 bytes). Accepted only when lossless (bit-exact).
    """
    if not np.all(np.isfinite(arr)) or np.any(np.signbit(arr) & (arr == 0)):
        return None, None          # NaN / inf / -0.0 cannot survive fixed-point scaling
    for scale in (1, 10, 100, 1000, 10000):
        scaled = arr * scale
        rounded = np.rint(scaled)
        if np.max(np.abs(scaled - rounded)) < 1e-7:
            rmin, rmax = float(rounded.min()), float(rounded.max())
            if -2_147_483_648 <= rmin and rmax <= 2_147_483_647:
                # Only accept the scale if it round-trips bit-exactly (lossless).
                if np.array_equal(rounded / scale, arr):
                    return scale, rounded.astype(np.int32)
    return None, None


def conditional_numeric_transform(
    col_name: str, values: list[int | float], is_float: bool
) -> tuple[str, dict[str, np.ndarray]]:
    """
    Smart conditional numeric handler (v5.1):
      - Ints <= 1 byte: raw uint8/int8 (never split).
      - Ints > 1 byte: split base+delta ONLY if unique(base)+unique(delta) < 0.70 * unique(raw).
      - Floats:
          * Try lossless fixed-point scaling (10^0..10^4 -> int32 = 4B vs 8B float64).
          * If unique_count < 0.50 * n_rows: dictionary-encode (in volumetric/vector linker)!
          * If unique_count >= 0.50 * n_rows: raw Byte-Stream Split (BSS) on int32 or float64.
    """
    if not is_float:
        arr = np.asarray(values, dtype=np.int64)
        vmin, vmax = int(arr.min()), int(arr.max())
        if 0 <= vmin and vmax <= 255:
            return "raw_numeric", {col_name: arr.astype(np.uint8)}
        if -128 <= vmin and vmax <= 127:
            return "raw_numeric", {col_name: arr.astype(np.int8)}

        u_raw = len(np.unique(arr))
        if u_raw > 256 and -(1 << 62) < vmin and vmax < (1 << 62):
            # exact integer arithmetic: base is the multiple of 21 nearest to the value (|delta| <= 10)
            base = ((arr + INT_DELTA_STEP // 2) // INT_DELTA_STEP) * INT_DELTA_STEP
            delta = (arr - base).astype(np.int8)
            u_split = len(np.unique(base)) + len(np.unique(delta))
        else:
            u_split = u_raw
        if u_raw > 256 and u_split < int(0.70 * u_raw):
            return "int_delta", {f"{col_name}__base": base, f"{col_name}__delta": delta}
        if 0 <= vmin and vmax <= 65535:
            return "raw_numeric", {col_name: arr.astype(np.uint16)}
        return "raw_numeric", {col_name: arr.astype(np.int32) if -2**31 <= vmin and vmax < 2**31 else arr}

    # Float64 path
    arr = np.asarray(values, dtype=np.float64)
    n = len(arr)
    if np.isnan(arr).any() or np.any(np.signbit(arr) & (arr == 0)):
        # NaN and -0.0 are not preserved by dictionary encoding (they compare equal / unordered);
        # store the raw bits instead so the round trip is exact.
        return "float_bss", {col_name: arr}
    scale, scaled_i32 = _try_scale_float_to_int(arr)

    if scale is not None and scaled_i32 is not None:
        u_raw = len(np.unique(scaled_i32))
        if u_raw < int(0.50 * n):
            # Dictionary-eligible scaled float! Stored as compact int32 dictionary + 1B/2B indices
            return f"float_scaled:{scale}", {col_name: scaled_i32}
        # High-cardinality scaled float -> BSS on 4-byte int32 (2x smaller than float64!)
        return f"float_scaled_bss:{scale}", {col_name: scaled_i32}

    u_raw = len(np.unique(arr))
    if u_raw < int(0.50 * n):
        return "raw_numeric", {col_name: arr}
    return "float_bss", {col_name: arr}


# numpy str arrays silently drop trailing NUL characters, so inside the engine every string that ends
# in "\x00" or "\x01" carries one extra "\x01" (injective: a string ends in "\x01" iff it was escaped).
# The file always stores the real strings (see TextDictCodec); readers return object arrays when needed.
_ESC_TAIL = ("\x00", "\x01")


def esc_text(s: str) -> str:
    return s + "\x01" if s.endswith(_ESC_TAIL) else s


def unesc_text(s: str) -> str:
    return s[:-1] if s.endswith("\x01") else s


def unesc_array(arr: np.ndarray) -> np.ndarray:
    """Undoes esc_text; returns an object array only when some string really ends in NUL / SOH."""
    if arr.dtype.kind != "U" or not len(arr) or not np.char.endswith(arr, "\x01").any():
        return arr
    return np.array([unesc_text(x) for x in arr.tolist()], dtype=object)


class NormalizedColumn:
    __slots__ = ("kind", "values", "valid", "orig", "tz")

    def __init__(self, kind: str, values: np.ndarray, valid: np.ndarray | None, orig: int = 0,
                 tz: str | None = None):
        self.kind, self.values, self.orig, self.tz = kind, values, orig, tz
        self.valid = None if valid is None or valid.all() else valid


def _tz_label(dt: datetime) -> str:
    tz = dt.tzinfo
    if tz is timezone.utc:
        return "UTC"
    key = getattr(tz, "key", None)
    if isinstance(key, str) and key:
        return key[:64]
    off = dt.utcoffset()
    secs = int(off.total_seconds()) if off is not None else 0
    sign = "+" if secs >= 0 else "-"
    secs = abs(secs)
    return f"{sign}{secs // 3600:02d}:{secs % 3600 // 60:02d}"


def _is_bool_t(t: type) -> bool:
    return issubclass(t, (bool, np.bool_))


def _is_int_t(t: type) -> bool:
    return issubclass(t, (int, np.integer)) and not _is_bool_t(t)


_EPOCH_ORDINAL = 719_163          # datetime(1970, 1, 1).toordinal()


def _naive_datetimes_to_us(values: list) -> np.ndarray:
    """int64 microseconds since the epoch for naive datetimes (about 7x faster than np.array(..., 'datetime64[us]'))."""
    n = len(values)
    get = operator.attrgetter
    days = np.fromiter(map(datetime.toordinal, values), np.int64, n) - _EPOCH_ORDINAL
    hour, minute, second, micro = (np.fromiter(map(get(a), values), np.int64, n)
                                   for a in ("hour", "minute", "second", "microsecond"))
    return days * _US_PER_DAY + ((hour * 60 + minute) * 60 + second) * 1_000_000 + micro


def normalize_column(name: str, vals: Any) -> NormalizedColumn:
    """
    Turns caller data (list / ndarray / masked array, with None = null) into
    (kind, values with nulls filled, validity mask, original dtype code, tz label).
    Mixed Python types are rejected rather than silently coerced.
    """
    valid: np.ndarray | None = None
    if isinstance(vals, np.ma.MaskedArray):
        valid = ~np.ma.getmaskarray(vals)
        vals = np.asarray(vals.data)
    if isinstance(vals, np.ndarray) and vals.dtype.kind != "O":
        arr = vals
        kind_ch = arr.dtype.kind
        if arr.ndim != 1:
            raise ValueError(f"column {name!r} must be one-dimensional")
        if len(arr) == 0:
            raise ValueError(f"column {name!r} is empty")
        if kind_ch == "M":
            nat = np.isnat(arr)
            us = arr.astype("datetime64[us]")
            if not np.array_equal(us.astype(arr.dtype)[~nat], arr[~nat]):
                raise ValueError(f"column {name!r}: sub-microsecond timestamps are not supported")
            ints = us.astype(np.int64)
            ok = ~nat if valid is None else (valid & ~nat)
            return NormalizedColumn("datetime", _fill(ints, ok), ok, 0, None)
        if kind_ch == "b":
            return NormalizedColumn("bool", _fill(arr, valid), valid, LT_BOOL)
        if kind_ch in "iu":
            if kind_ch == "u" and arr.dtype.itemsize == 8 and arr.size and int(arr.max()) >= 1 << 63:
                raise ValueError(f"column {name!r}: uint64 values above 2**63-1 are not supported")
            return NormalizedColumn("int", _fill(arr, valid), valid, DTYPE_TO_LTYPE.get(arr.dtype.name, 0))
        if kind_ch == "f":
            orig = LT_FLOAT32 if arr.dtype == np.float32 else 0
            return NormalizedColumn("float", _fill(arr.astype(np.float64), valid), valid, orig)
        if kind_ch == "U":
            return NormalizedColumn("text", _fill(arr, valid), valid)
        raise ValueError(f"column {name!r}: unsupported dtype {arr.dtype}")

    lst = vals.tolist() if isinstance(vals, np.ndarray) else list(vals)
    n = len(lst)
    if n == 0:
        raise ValueError(f"column {name!r} is empty")
    has_null = None in lst                               # C-speed scan; the per-value work below is skipped otherwise
    if has_null:
        present = np.fromiter((v is not None for v in lst), dtype=np.bool_, count=n)
        non_null = [v for v in lst if v is not None]
    else:
        present = np.ones(n, dtype=np.bool_)
        non_null = lst
    if valid is not None:
        present &= valid
    if not non_null:                                  # all null: type is unknowable, store empty text
        return NormalizedColumn("text", np.array([""] * n), present)
    types = set(map(type, non_null))
    fill = non_null[0]
    filled = [v if v is not None else fill for v in lst] if has_null else lst
    if all(issubclass(t, datetime) for t in types):
        aware = {v.tzinfo is not None for v in non_null}
        if len(aware) != 1:
            raise ValueError(f"column {name!r} mixes naive and timezone-aware datetimes")
        if aware == {True}:
            tz = _tz_label(non_null[0])
            filled = [v.astimezone(timezone.utc).replace(tzinfo=None) for v in filled]
        else:
            tz = None
        return NormalizedColumn("datetime", _naive_datetimes_to_us(filled), present, 0, tz)
    if all(_is_bool_t(t) for t in types):
        return NormalizedColumn("bool", np.array(filled, dtype=np.bool_), present, LT_BOOL)
    if all(_is_int_t(t) for t in types):
        try:
            return NormalizedColumn("int", np.array(filled, dtype=np.int64), present)
        except OverflowError as e:
            raise ValueError(f"column {name!r}: integer outside the int64 range") from e
    if all(_is_int_t(t) or issubclass(t, (float, np.floating)) for t in types):
        return NormalizedColumn("float", np.array(filled, dtype=np.float64), present)
    if all(issubclass(t, str) for t in types):
        if "\x00" in "".join(filled) or "\x01" in "".join(filled):      # rare: escape only when it can matter
            filled = [esc_text(x) for x in filled]
        return NormalizedColumn("text", np.array(filled), present)
    raise ValueError(f"column {name!r} has unsupported or mixed value types: "
                     f"{sorted(t.__name__ for t in types)}")


def _fill(arr: np.ndarray, valid: np.ndarray | None) -> np.ndarray:
    """Replaces masked-out slots with the first valid value (keeps dictionaries small)."""
    if valid is None or valid.all():
        return arr
    out = arr.copy()
    first = int(np.argmax(valid)) if valid.any() else 0
    out[~valid] = arr[first] if valid.any() else (0 if arr.dtype.kind != "U" else "")
    return out


class TextDictCodec:
    """
    Text column codec (VCL7 codec 18, `text_zstd_dict`). Decoded form:
        u32 offsets[n + 1] | UTF-8 bytes
    Stored form: u32 dict_len | dict | one zstd frame (content size recorded).
    """
    MAX_DICT = 128 * 1024

    @staticmethod
    def encode(values: list[str]) -> tuple[bytes, int]:
        if not HAS_ZSTD:
            raise ImportError("zstandard is required to write text columns.")
        enc = [unesc_text(v).encode("utf-8") for v in values]
        lens = np.fromiter((len(e) for e in enc), dtype=np.uint64, count=len(enc))
        total = int(lens.sum())
        if total >= 2**32:
            raise ValueError("text column larger than 4 GiB")
        offsets = np.zeros(len(enc) + 1, dtype="<u4")
        offsets[1:] = np.cumsum(lens, dtype=np.uint64).astype("<u4")
        raw = offsets.tobytes() + b"".join(enc)
        best = struct.pack("<I", 0) + zstd.ZstdCompressor(level=6, write_content_size=True).compress(raw)
        if len(enc) >= 256 and len(raw) >= 16384:
            try:
                d = zstd.train_dictionary(min(32768, max(1024, len(raw) // 32)), enc[:20000])
                dbytes = d.as_bytes()
                cand = (struct.pack("<I", len(dbytes)) + dbytes
                        + zstd.ZstdCompressor(level=6, dict_data=d, write_content_size=True).compress(raw))
                if len(cand) < len(best):
                    best = cand
            except zstd.ZstdError:
                pass
        return best, len(raw)

    @staticmethod
    def decode(blob: bytes | memoryview, n_values: int, raw_len: int) -> np.ndarray:
        if not HAS_ZSTD:
            raise ImportError("zstandard is required to read text columns.")
        mv = memoryview(blob)
        if len(mv) < 4 or raw_len > MAX_RAW_BYTES:
            raise VcolFormatError("bad text blob")
        dl = struct.unpack_from("<I", mv, 0)[0]
        if dl > TextDictCodec.MAX_DICT or 4 + dl > len(mv):
            raise VcolFormatError("bad text dictionary length")
        frame = mv[4 + dl:]
        if zstd.frame_content_size(frame) != raw_len:
            raise VcolFormatError("text frame size does not match raw_len")
        dctx = (zstd.ZstdDecompressor(dict_data=zstd.ZstdCompressionDict(bytes(mv[4:4 + dl])))
                if dl else _ZSTD_D)
        raw = dctx.decompress(frame, max_output_size=raw_len)
        need = 4 * (n_values + 1)
        if len(raw) != raw_len or raw_len < need:
            raise VcolFormatError("bad decoded text size")
        offs = np.frombuffer(raw, dtype="<u4", count=n_values + 1)
        if offs[0] != 0 or int(offs[-1]) != raw_len - need or np.any(offs[1:] < offs[:-1]):
            raise VcolFormatError("bad text offsets")
        body = raw[need:]
        ol = offs.tolist()
        try:
            out = [esc_text(body[ol[i]:ol[i + 1]].decode("utf-8")) for i in range(n_values)]
        except UnicodeDecodeError as e:
            raise VcolFormatError("invalid UTF-8 in text column") from e
        return np.array(out) if out else np.array([], dtype="<U1")


# =====================================================================
# 4. Per-Table Indexing Planner & Zero-Row-ID Heterogeneous Linker
# =====================================================================

def plan_table_index_meta(
    ids: np.ndarray | None,
    cardinality: int,
    is_unique_table: bool = False,
    allow_volumetric: bool = True,
    force_flat_4byte: bool = False,
) -> dict[str, Any]:
    if is_unique_table:
        return {"lookup_mode": "unique", "index_bits": 32, "index_bytes": 4, "chunk_size": 0, "bit_breaks": [32], "cardinality": int(cardinality)}
    if cardinality <= 16:
        return {"lookup_mode": "nibble", "index_bits": 4, "index_bytes": 1, "chunk_size": 0, "bit_breaks": [4], "cardinality": int(cardinality)}
    if cardinality <= 256:
        return {"lookup_mode": "vector", "index_bits": 8, "index_bytes": 1, "chunk_size": 0, "bit_breaks": [8], "cardinality": int(cardinality)}
    if force_flat_4byte:
        return {"lookup_mode": "vector", "index_bits": 32, "index_bytes": 4, "chunk_size": 0, "bit_breaks": [32], "cardinality": int(cardinality)}

    n = len(ids) if ids is not None else cardinality

    if cardinality <= 65_536:
        if allow_volumetric:
            num_1b_chunks = len(np.unique(ids >> 8)) if ids is not None else ((cardinality + 255) // 256)
            if (n * 1 + num_1b_chunks * 16) < (n * 2):
                return {"lookup_mode": "volumetric", "index_bits": 8, "index_bytes": 1, "chunk_size": 256, "bit_breaks": [8, 8], "cardinality": int(cardinality)}
        return {"lookup_mode": "vector", "index_bits": 16, "index_bytes": 2, "chunk_size": 0, "bit_breaks": [16], "cardinality": int(cardinality)}

    if allow_volumetric:
        num_1b_chunks = len(np.unique(ids >> 8)) if ids is not None else ((cardinality + 255) // 256)
        num_2b_chunks = len(np.unique(ids >> 16)) if ids is not None else ((cardinality + 65535) // 65536)
        if (n * 1 + num_1b_chunks * 20) < (n * 2 + num_2b_chunks * 20):
            return {"lookup_mode": "volumetric", "index_bits": 8, "index_bytes": 1, "chunk_size": 256, "bit_breaks": [8, 8, 8, 8], "cardinality": int(cardinality)}
        return {"lookup_mode": "volumetric", "index_bits": 16, "index_bytes": 2, "chunk_size": 65536, "bit_breaks": [16, 16], "cardinality": int(cardinality)}

    return {"lookup_mode": "vector", "index_bits": 32, "index_bytes": 4, "chunk_size": 0, "bit_breaks": [32], "cardinality": int(cardinality)}


def split_id_by_breaks(val: int, bit_breaks: list[int]) -> tuple[tuple[int, ...], int]:
    lsb_bits = bit_breaks[-1]
    lsb = val & ((1 << lsb_bits) - 1)
    if len(bit_breaks) == 1:
        return (), lsb
    msbs = []
    shift = lsb_bits
    for bits in reversed(bit_breaks[:-1]):
        msbs.append((val >> shift) & ((1 << bits) - 1))
        shift += bits
    return tuple(reversed(msbs)), lsb


def pack_chunk_zero_rowids(
    table_ids: list[int],
    table_index_meta: dict[int, dict[str, Any]],
    per_table_lsbs: dict[int, np.ndarray],
    n_rows: int,
    codec_flag: int,
) -> bytes:
    if codec_flag == CODEC_NONE:
        parts = [struct.pack("<Q", n_rows)]
        for tid in table_ids:
            meta = table_index_meta[tid]
            raw = pack_nibbles(per_table_lsbs[tid]) if meta["index_bits"] == 4 else per_table_lsbs[tid].astype(DTYPE_MAP[meta["index_bytes"]], copy=False).tobytes()
            pad = _align8(len(raw)) - len(raw)
            parts.append(raw)
            if pad:
                parts.append(b"\x00" * pad)
        return b"".join(parts)

    parts = [struct.pack("<I", n_rows)]
    for tid in table_ids:
        meta = table_index_meta[tid]
        if meta["index_bits"] == 4:
            parts.append(pack_nibbles(per_table_lsbs[tid]))
        else:
            parts.append(per_table_lsbs[tid].astype(DTYPE_MAP[meta["index_bytes"]], copy=False).tobytes())
    return compress_bytes(b"".join(parts), codec_flag)


def unpack_chunk_zero_rowids(
    buf: bytes | memoryview,
    table_ids: list[int],
    table_index_meta: dict[int, dict[str, Any]],
    codec_flag: int,
    needed_tids: set[int] | None = None,
) -> tuple[dict[int, np.ndarray], int]:
    if codec_flag == CODEC_NONE:
        n_rows = struct.unpack_from("<Q", buf, 0)[0]
        cursor = 8
        per_table_lsbs: dict[int, np.ndarray] = {}
        for tid in table_ids:
            meta = table_index_meta[tid]
            if meta["index_bits"] == 4:
                byte_len = (n_rows + 1) // 2
                if needed_tids is None or tid in needed_tids:
                    per_table_lsbs[tid] = unpack_nibbles(buf[cursor : cursor + byte_len], n_rows)
            else:
                bwidth = meta["index_bytes"]
                byte_len = n_rows * bwidth
                if needed_tids is None or tid in needed_tids:
                    per_table_lsbs[tid] = np.frombuffer(buf, dtype=DTYPE_MAP[bwidth], count=n_rows, offset=cursor)
            cursor += _align8(byte_len)
        return per_table_lsbs, n_rows

    raw = decompress_bytes(buf, codec_flag)
    n_rows = struct.unpack_from("<I", raw, 0)[0]
    cursor = 4
    per_table_lsbs = {}
    for tid in table_ids:
        meta = table_index_meta[tid]
        if meta["index_bits"] == 4:
            byte_len = (n_rows + 1) // 2
            if needed_tids is None or tid in needed_tids:
                per_table_lsbs[tid] = unpack_nibbles(raw[cursor : cursor + byte_len], n_rows)
        else:
            bwidth = meta["index_bytes"]
            byte_len = n_rows * bwidth
            if needed_tids is None or tid in needed_tids:
                per_table_lsbs[tid] = np.frombuffer(raw, dtype=DTYPE_MAP[bwidth], count=n_rows, offset=cursor)
        cursor += byte_len
    return per_table_lsbs, n_rows


def _unique_rows(m: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """
    np.unique(m, axis=0, return_inverse=True) (rows in lexicographic order). Packs each row into one
    mixed-radix uint64 key when it fits, which turns a structured row sort into a plain integer sort.
    """
    radix = [int(m[:, k].max()) + 1 for k in range(m.shape[1])]
    span = 1
    for r in radix:
        span *= r
    if span >= 1 << 63:
        u, inv = np.unique(m, axis=0, return_inverse=True)
        return u, inv.reshape(-1)
    key = np.zeros(len(m), dtype=np.uint64)
    for k, r in enumerate(radix):                       # column 0 is the most significant digit
        key = key * np.uint64(r) + m[:, k].astype(np.uint64)
    _, first, inv = np.unique(key, return_index=True, return_inverse=True)
    return m[first], inv.reshape(-1)


class VolumetricLinkerTable:
    def __init__(self, max_vol_dims: int = 2, force_flat_4byte: bool = False):
        self.max_vol_dims = max_vol_dims
        self.force_flat_4byte = force_flat_4byte
        self.table_ids: list[int] = []
        self.table_index_meta: dict[int, dict[str, Any]] = {}
        self.chunks: dict[tuple, tuple[dict[int, np.ndarray], int, int]] = {}
        self.msb_hash_dir: dict[tuple[int, tuple[int, ...]], set[tuple]] = {}
        self.physical_row_order: np.ndarray | None = None

    def build(self, table_id_streams: dict[int, np.ndarray], cardinalities: dict[int, int]) -> np.ndarray | None:
        self.table_ids = sorted(table_id_streams.keys())
        self.table_index_meta.clear()
        self.chunks.clear()
        self.msb_hash_dir.clear()
        self.physical_row_order = None
        if not self.table_ids:
            return None

        vol_candidates = sorted(
            [tid for tid in self.table_ids if cardinalities[tid] > 256],
            key=lambda t: cardinalities[t],
        )
        vol_allowed = set(vol_candidates[: self.max_vol_dims])

        msb_cols = []
        lsb_cols: dict[int, np.ndarray] = {}

        for tid in self.table_ids:
            ids = table_id_streams[tid]
            meta = plan_table_index_meta(
                ids=ids,
                cardinality=cardinalities[tid],
                is_unique_table=False,
                allow_volumetric=(tid in vol_allowed),
                force_flat_4byte=self.force_flat_4byte,
            )
            self.table_index_meta[tid] = meta
            lsb_bits = meta["bit_breaks"][-1]
            dtype = DTYPE_MAP[meta["index_bytes"]]
            lsb_cols[tid] = (ids & ((1 << lsb_bits) - 1)).astype(dtype)

            if len(meta["bit_breaks"]) == 1:
                msb_cols.append(np.zeros(len(ids), dtype=np.uint32))
            else:
                msb_cols.append((ids >> lsb_bits).astype(np.uint32))

        msb_matrix = np.column_stack(msb_cols)
        unique_msbs, inverse = _unique_rows(msb_matrix)
        order = np.argsort(inverse, kind="stable").astype(np.uint32)
        self.physical_row_order = order

        counts = np.bincount(inverse)
        splits = np.cumsum(counts)[:-1]
        grouped_rows = np.split(order, splits)

        cursor_row = 0
        for idx, msb_row in enumerate(unique_msbs):
            orig_rows = grouped_rows[idx]
            n_chunk = len(orig_rows)
            chunk_path_parts = []
            per_table_lsbs: dict[int, np.ndarray] = {}

            for dim_idx, tid in enumerate(self.table_ids):
                meta = self.table_index_meta[tid]
                lsb_bits = meta["bit_breaks"][-1]
                msb_tuple, _ = split_id_by_breaks(int(msb_row[dim_idx]) << lsb_bits, meta["bit_breaks"])
                chunk_path_parts.append(msb_tuple)
                per_table_lsbs[tid] = lsb_cols[tid][orig_rows]

            chunk_path = tuple(chunk_path_parts)
            self.chunks[chunk_path] = (per_table_lsbs, cursor_row, n_chunk)
            for dim_idx, tid in enumerate(self.table_ids):
                self.msb_hash_dir.setdefault((tid, chunk_path[dim_idx]), set()).add(chunk_path)
            cursor_row += n_chunk

        return order

    def hash_join_filter(self, table_predicates: dict[int, int]) -> np.ndarray:
        candidate_chunks = None
        lsb_checks: list[tuple[int, int]] = []

        for tid, target_sid in table_predicates.items():
            meta = self.table_index_meta[tid]
            msb_tuple, target_lsb = split_id_by_breaks(target_sid, meta["bit_breaks"])
            matching_paths = self.msb_hash_dir.get((tid, msb_tuple), set())
            if not matching_paths:
                return np.array([], dtype=np.uint32)
            candidate_chunks = matching_paths if candidate_chunks is None else (candidate_chunks & matching_paths)
            if not candidate_chunks:
                return np.array([], dtype=np.uint32)
            lsb_checks.append((tid, target_lsb))

        matched_rows = []
        for path in candidate_chunks:
            per_table_lsbs, start_row, n_chunk = self.chunks[path]
            mask = np.ones(n_chunk, dtype=np.bool_)
            for tid, target_lsb in lsb_checks:
                mask &= (per_table_lsbs[tid] == target_lsb)
            if np.any(mask):
                matched_rows.append((start_row + np.flatnonzero(mask)).astype(np.uint32))
        return np.concatenate(matched_rows) if matched_rows else np.array([], dtype=np.uint32)


# =====================================================================
# 5. Vectorized Multi-Table Store & Decomposing Engine (.vcol v5.1)
# =====================================================================

def unique_inverse(arr: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """np.unique(arr, return_inverse=True), but strings are hashed instead of sorted element by element."""
    if arr.dtype.kind != "U" or len(arr) < 2048:
        u, inv = np.unique(arr, return_inverse=True)
        return u, inv.reshape(-1)
    lst = arr.tolist()
    firsts = list(dict.fromkeys(lst))                    # C-speed distinct values, first-seen order
    index = {v: i for i, v in enumerate(firsts)}
    codes = np.fromiter(map(index.__getitem__, lst), dtype=np.int64, count=len(lst))
    farr = np.array(firsts)
    order = np.argsort(farr, kind="stable")              # only the distinct values are sorted
    rank = np.empty(len(order), dtype=np.int64)
    rank[order] = np.arange(len(order))
    return farr[order], rank[codes]


class MultiTableVolumetricStore:
    def __init__(self, use_tiny_pointers: bool = False):
        self.use_tiny_pointers = use_tiny_pointers
        self.table_catalog: dict[int, list[str]] = {}
        self.col_registry: dict[str, tuple[int, int]] = {}
        self.tables: dict[int, dict[int, np.ndarray]] = {}
        self.col_is_sorted: dict[tuple[int, int], bool] = {}
        self.col_is_bss: dict[tuple[int, int], bool] = {}
        self.value_indexes: dict[str, dict | TinyPointerTable] = {}
        self.linker = VolumetricLinkerTable()
        self.n_rows: int = 0

    def fit(self, data: dict[str, np.ndarray], bss_cols: set[str]) -> None:
        self.n_rows = len(next(iter(data.values())))
        pattern_buckets: dict[bytes, int] = {}
        table_id_streams: dict[int, np.ndarray] = {}
        cardinalities: dict[int, int] = {}
        next_tid = 1

        self.table_catalog = {0: []}
        self.tables = {0: {}}
        self.col_registry.clear()
        self.col_is_sorted.clear()
        self.col_is_bss.clear()
        self.value_indexes.clear()

        for col_name, arr in data.items():
            if col_name in bss_cols:
                col_id = len(self.table_catalog[0])
                self.table_catalog[0].append(col_name)
                self.col_registry[col_name] = (0, col_id)
                self.tables[0][col_id] = arr
                self.col_is_sorted[(0, col_id)] = False
                self.col_is_bss[(0, col_id)] = True
                continue

            uniques, inverse = unique_inverse(arr)
            ids = inverse.astype(np.uint32)

            if len(uniques) == self.n_rows:
                col_id = len(self.table_catalog[0])
                self.table_catalog[0].append(col_name)
                self.col_registry[col_name] = (0, col_id)
                self.tables[0][col_id] = arr
                self.col_is_sorted[(0, col_id)] = False
                self.col_is_bss[(0, col_id)] = False
                continue

            _, first_idx = np.unique(ids, return_index=True)
            canon_order = np.argsort(first_idx)
            remap = np.empty(len(uniques), dtype=np.uint32)
            remap[canon_order] = np.arange(len(uniques), dtype=np.uint32)
            canon_ids = remap[ids]
            digest = hashlib.blake2b(canon_ids.tobytes(), digest_size=16).digest()

            if digest in pattern_buckets:
                tid = pattern_buckets[digest]
                primary_ids = table_id_streams[tid]
                _, p_first = np.unique(primary_ids, return_index=True)
                final_uniques = arr[p_first]
                is_sorted = False
            else:
                tid = next_tid
                next_tid += 1
                pattern_buckets[digest] = tid
                self.table_catalog[tid] = []
                self.tables[tid] = {}
                table_id_streams[tid] = ids
                cardinalities[tid] = len(uniques)
                final_uniques = uniques
                is_sorted = True

            col_id = len(self.table_catalog[tid])
            self.table_catalog[tid].append(col_name)
            self.col_registry[col_name] = (tid, col_id)
            self.tables[tid][col_id] = final_uniques
            self.col_is_sorted[(tid, col_id)] = is_sorted
            self.col_is_bss[(tid, col_id)] = False

            if self.use_tiny_pointers:
                tp = TinyPointerTable(len(final_uniques))
                for sid, v in enumerate(final_uniques.tolist()):
                    tp.allocate(v, sid)
                self.value_indexes[col_name] = tp
            else:
                self.value_indexes[col_name] = {v: sid for sid, v in enumerate(final_uniques.tolist())}

        row_order = self.linker.build(table_id_streams, cardinalities)
        if row_order is not None and self.tables[0]:
            for cid in self.tables[0]:
                self.tables[0][cid] = self.tables[0][cid][row_order]

    def _lookup_sid(self, col_name: str, target_val: Any) -> int | None:
        tid, cid = self.col_registry[col_name]
        if tid == 0:
            hits = np.flatnonzero(_eq(self.tables[0][cid], target_val))
            return int(hits[0]) if len(hits) else None
        idx = self.value_indexes[col_name]
        if isinstance(idx, TinyPointerTable):
            return idx.lookup_by_key(target_val)
        return idx.get(target_val)

    def query_and(self, predicates: dict[str, Any]) -> np.ndarray:
        table_preds: dict[int, int] = {}
        t0_filters: list[tuple[int, Any]] = []

        for col_name, target_val in predicates.items():
            tid, cid = self.col_registry[col_name]
            if tid == 0:
                t0_filters.append((cid, target_val))
                continue
            sid = self._lookup_sid(col_name, target_val)
            if sid is None:
                return np.array([], dtype=np.uint32)
            if tid in table_preds and table_preds[tid] != sid:
                return np.array([], dtype=np.uint32)
            table_preds[tid] = sid

        if table_preds:
            rows = self.linker.hash_join_filter(table_preds)
        else:
            rows = np.arange(self.n_rows, dtype=np.uint32)

        for cid, target_val in t0_filters:
            if len(rows) == 0:
                return rows
            arr = self.tables[0][cid]
            rows = rows[_eq(arr[rows], target_val)]
        return rows


def split_null_predicates(predicates: dict[str, Any]) -> tuple[dict[str, Any], list[str]]:
    """`col: None` asks for NULL rows; every other predicate is an equality on a non-null value."""
    value = {c: v for c, v in predicates.items() if v is not None}
    return value, [c for c, v in predicates.items() if v is None]


def apply_validity(rows: np.ndarray, value_cols, null_cols, valid_of) -> np.ndarray:
    """
    Applies SQL-style null semantics to `rows` (original row numbers): an equality never matches a
    NULL, and `col: None` matches only NULLs. `valid_of(col)` -> bool mask in original order or None.
    """
    for c in value_cols:
        v = valid_of(c)
        if v is not None and len(rows):
            rows = rows[v[rows]]
    for c in null_cols:
        v = valid_of(c)
        rows = rows[~v[rows]] if v is not None else rows[:0]
    return rows


class DecomposingVolumetricEngine:
    def __init__(
        self,
        use_tiny_pointers: bool = False,
        zero_copy: bool = False,
        parquet_compression: str = "zstd",
        layout: str = "auto",
        blocks: str = "auto",
    ):
        """
        layout: "volumetric" groups rows into chunks by their dictionary-id prefixes (fast selective queries,
        but needs a stored row permutation); "flat" keeps rows in input order (no permutation, one chunk);
        "auto" starts volumetric and also tries flat when the permutation is a large share of the file,
        keeping the smaller result.
        blocks: "auto" stores large sorted dictionaries, per-row columns and the row permutation as independently
        compressed blocks when that costs at most 6% in size (a lookup then decodes one block instead of the whole
        column); "never" always stores one blob per column (smallest files, slower selective fetches).
        """
        if layout not in ("auto", "volumetric", "flat"):
            raise ValueError("layout must be 'auto', 'volumetric' or 'flat'")
        if blocks not in ("auto", "never"):
            raise ValueError("blocks must be 'auto' or 'never'")
        self.blocks = blocks
        self.layout = layout
        self.use_tiny_pointers = use_tiny_pointers
        self.store = MultiTableVolumetricStore(use_tiny_pointers=use_tiny_pointers)
        self.zero_copy = zero_copy
        self.parquet_compression = parquet_compression
        self.schema_transforms: dict[str, tuple[str, list[str]]] = {}
        self.transform_params: dict[str, int] = {}
        self.col_valid: dict[str, np.ndarray] = {}      # raw column -> bool "present" mask (input order)
        self.col_tz: dict[str, str] = {}                # raw column -> timezone label (UTC instants)
        self.compressed_text_blobs: dict[tuple[int, int], tuple[bytes, int]] = {}
        self.active_backend: str = "volumetric"
        self.parquet_bytes: bytes | None = None
        self.arrow_table: Any = None
        self.vcol_bytes: int = 0
        self.parquet_size: int = 0

    def _preprocess_columns(self, raw_data: dict[str, Any]) -> tuple[dict[str, np.ndarray], set[str]]:
        expanded: dict[str, np.ndarray] = {}
        bss_cols: set[str] = set()
        self.schema_transforms.clear()
        self.transform_params.clear()
        self.col_valid.clear()
        self.col_tz.clear()
        n_rows = None

        for col, vals in raw_data.items():
            if not isinstance(col, str) or not col:
                raise TypeError("column names must be non-empty strings")
            if col == ROW_PERM_NAME or col.startswith(VALID_PREFIX):
                raise ValueError(f"column name {col!r} is reserved")
            nc = normalize_column(col, vals)
            if n_rows is None:
                n_rows = len(nc.values)
            elif len(nc.values) != n_rows:
                raise ValueError(f"column {col!r} has {len(nc.values)} rows, expected {n_rows}")

            if nc.kind == "datetime":
                sub_cols = decompose_datetime(col, nc.values)
                kind = "datetime"
            elif nc.kind in ("int", "bool"):
                kind, sub_cols = conditional_numeric_transform(col, nc.values.astype(np.int64), is_float=False)
            elif nc.kind == "float":
                kind, sub_cols = conditional_numeric_transform(col, nc.values, is_float=True)
                if kind == "float_bss" or kind.startswith("float_scaled_bss:"):
                    bss_cols.add(col)
            else:
                kind, sub_cols = "text_adaptive", {col: nc.values}

            for k in sub_cols:
                if k in expanded or k in raw_data and k != col:
                    raise ValueError(f"column name {k!r} collides with a derived column of {col!r}")
            self.schema_transforms[col] = (kind, list(sub_cols.keys()))
            self.transform_params[col] = make_param(INT_DELTA_STEP if kind == "int_delta" else 0,
                                                    nc.orig, nc.tz is not None)
            if nc.valid is not None:
                self.col_valid[col] = nc.valid
            if nc.tz is not None:
                self.col_tz[col] = nc.tz
            expanded.update(sub_cols)
        return expanded, bss_cols

    def fit(self, raw_data: dict[str, list], compare_parquet: bool = True) -> dict[str, Any]:
        expanded, bss_cols = self._preprocess_columns(raw_data)
        self.active_backend = "volumetric"
        sizes: dict[str, int] = {}
        if self.layout in ("auto", "volumetric"):
            parts = self._fit_layout(expanded, bss_cols, max_vol_dims=2)
            sizes["volumetric"] = PREFIX_SIZE + len(parts.header) + parts.data_len
            try_flat = self.layout == "auto" and parts.perm_bytes > 0.05 * sizes["volumetric"]
        else:
            try_flat = True
        if try_flat:
            keep = self.store, self.compressed_text_blobs
            parts = self._fit_layout(expanded, bss_cols, max_vol_dims=0)
            sizes["flat"] = PREFIX_SIZE + len(parts.header) + parts.data_len
            if "volumetric" in sizes and sizes["volumetric"] <= sizes["flat"]:
                self.store, self.compressed_text_blobs = keep       # the reordered layout was smaller
                sizes.pop("flat")
        self.chosen_layout = min(sizes, key=sizes.get)
        self.vcol_bytes = sizes[self.chosen_layout]
        del parts

        text_bytes = sum(len(b[0]) for b in self.compressed_text_blobs.values())

        arrow_tbl = None
        if compare_parquet and HAS_PYARROW:
            try:
                arrow_tbl = pa.table(raw_data)
            except (pa.ArrowException, TypeError, ValueError):
                arrow_tbl = None            # pyarrow cannot represent this input; stay with vcol
        if arrow_tbl is not None:
            pq_buf = io.BytesIO()
            pq.write_table(arrow_tbl, pq_buf, compression=self.parquet_compression, use_dictionary=True)
            pq_bytes = pq_buf.getvalue()
            self.parquet_size = len(pq_bytes)

            if self.vcol_bytes < self.parquet_size:
                self.active_backend = "volumetric"
            else:
                self.active_backend = "parquet"
                self.parquet_bytes = pq_bytes
                self.arrow_table = arrow_tbl
        else:
            self.parquet_size = 0

        tier_summary = {
            tid: f"{m['lookup_mode']}:{m['index_bits']}b{m['bit_breaks']}"
            for tid, m in self.store.linker.table_index_meta.items()
        }

        return {
            "winner": self.active_backend,
            "vcol_bytes": self.vcol_bytes,
            "text_bytes": text_bytes,
            "parquet_bytes": self.parquet_size,
            "ratio_vs_parquet": round(self.parquet_size / max(1, self.vcol_bytes), 2) if self.parquet_size else None,
            "table_schemes": tier_summary,
            "expanded_cols": len(expanded),
            "merged_tables": max(0, len(self.store.table_catalog) - 1),
        }

    def _fit_layout(self, expanded: dict[str, np.ndarray], bss_cols: set[str], max_vol_dims: int) -> "VcolParts":
        """Builds the store for one layout and returns its serialised parts (size only; nothing hits disk)."""
        self.store = MultiTableVolumetricStore(use_tiny_pointers=self.use_tiny_pointers)
        self.store.linker = VolumetricLinkerTable(max_vol_dims=max_vol_dims)
        self.store.fit(expanded, bss_cols)
        self.compressed_text_blobs = {}
        for tid, cols in self.store.tables.items():
            for cid, arr in cols.items():
                if arr.dtype.kind in ("U", "S", "O"):
                    self.compressed_text_blobs[(tid, cid)] = TextDictCodec.encode(arr.tolist())
        return build_vcol_parts(self, self.zero_copy)

    def query_and(self, predicates: dict[str, Any]) -> np.ndarray:
        for c in predicates:
            if c not in self.schema_transforms:
                raise KeyError(c)
        if self.active_backend == "parquet" and self.arrow_table is not None:
            mask = None
            for col, val in predicates.items():
                cond = pc.is_null(self.arrow_table[col]) if val is None else pc.fill_null(
                    pc.equal(self.arrow_table[col], val), False)
                mask = cond if mask is None else pc.and_(mask, cond)
            return np.flatnonzero(mask.to_numpy(zero_copy_only=False)).astype(np.uint32)

        value, nulls = split_null_predicates(predicates)
        try:
            mapped = translate_predicates(value, self.schema_transforms, self.transform_params)
        except NoMatch:
            return np.array([], dtype=np.uint32)
        rows = self.store.query_and(mapped)
        perm = self.store.linker.physical_row_order
        if perm is not None and len(rows):
            rows = np.sort(perm[rows])
        rows = rows.astype(np.uint32)
        return apply_validity(rows, value, nulls, self.col_valid.get)


def _eq(arr: np.ndarray, target: Any) -> np.ndarray:
    """Elementwise equality; a NaN target matches NaN values (NaN != NaN would make them unqueryable)."""
    if isinstance(target, (float, np.floating)) and target != target:
        return np.isnan(arr) if arr.dtype.kind == "f" else np.zeros(len(arr), dtype=np.bool_)
    return arr == target


def translate_predicates(
    predicates: dict[str, Any],
    schema_transforms: dict[str, tuple[str, list[str]]],
    params: dict[str, int] | None = None,
) -> dict[str, Any]:
    """
    Maps equality predicates on raw columns onto the stored sub-columns.
    Raises NoMatch when the value cannot be represented (so no row can equal it).
    """
    mapped: dict[str, Any] = {}
    for col, val in predicates.items():
        kind, sub_cols = schema_transforms[col]
        step, _orig, _tz = split_param((params or {}).get(col, 0))
        if kind == "int_delta":
            if isinstance(val, (float, np.floating)):
                if val != val or not float(val).is_integer():
                    raise NoMatch
            step = step or INT_DELTA_STEP
            val = int(val)
            base = ((val + step // 2) // step) * step
            mapped[f"{col}__base"] = base
            mapped[f"{col}__delta"] = val - base
        elif kind.startswith("float_scaled:") or kind.startswith("float_scaled_bss:"):
            scale = int(kind.split(":")[1])
            f = float(val)
            if f != f or f in (float("inf"), float("-inf")):
                raise NoMatch
            r = round(f * scale)
            if r / scale != f:                      # not representable at this scale -> no stored value equals it
                raise NoMatch
            mapped[col] = int(r)
        elif kind == "datetime":
            want = {k: int(v[0]) for k, v in
                    _datetime_parts(col, np.array([_datetime_to_us(val)], dtype=np.int64)).items()}
            stored = set(sub_cols)
            if any(v != 0 for k, v in want.items() if k not in stored):
                raise NoMatch          # the file stores that part as all-zero
            mapped.update({k: want[k] for k in sub_cols})
        else:
            mapped[col] = esc_text(val) if kind == "text_adaptive" and isinstance(val, str) else val
    return mapped


# =====================================================================
# 6. VCL7 Serializer & Zero-RCE Reader (binary header, see SPEC.md)
# =====================================================================

class VcolParts:
    """Everything needed to write a VCL7 file: header bytes plus unpadded data blobs."""
    perm_bytes = 0          # stored size of the row permutation (0 when rows keep input order)

    def __init__(self, header: bytes, blobs: list[bytes], codec: int, data_len: int):
        self.header = header
        self.blobs = blobs
        self.codec = codec
        self.data_len = data_len


def build_vcol_parts(engine: DecomposingVolumetricEngine, zero_copy: bool = False) -> VcolParts:
    codec_flag = CODEC_NONE if zero_copy else (CODEC_ZSTD if HAS_ZSTD else CODEC_ZLIB)
    store = engine.store
    n_rows = store.n_rows
    if n_rows <= 0:
        raise ValueError("cannot serialize an empty table")

    scaled_exp: dict[str, int] = {}
    for _raw, (kind, subs) in engine.schema_transforms.items():
        if kind.startswith("float_scaled"):
            scaled_exp[subs[0]] = int(round(math.log10(int(kind.split(":")[1]))))

    blobs: list[bytes] = []
    cursor = 0

    def add_blob(b: bytes) -> int:
        nonlocal cursor
        off = cursor
        blobs.append(b)
        cursor += _align8(len(b))
        return off

    columns: list[dict[str, Any]] = []
    tables: list[dict[str, Any]] = []
    name_to_idx: dict[str, int] = {}

    for tid, names in store.table_catalog.items():
        if not names:
            continue
        first = len(columns)
        for local, name in enumerate(names):
            arr = store.tables[tid][local]
            if (tid, local) in engine.compressed_text_blobs:
                blob, raw_len = engine.compressed_text_blobs[(tid, local)]
                ltype, codec = LT_UTF8, CODEC_TEXT_ZSTD_DICT
            else:
                dt = arr.dtype.name
                if dt not in DTYPE_TO_LTYPE:
                    raise ValueError(f"column {name!r}: unsupported dtype {dt}")
                ltype = LT_DECIMAL if name in scaled_exp else DTYPE_TO_LTYPE[dt]
                raw = np.ascontiguousarray(arr)
                raw_len = raw.nbytes
                use_bss = store.col_is_bss.get((tid, local), False) and codec_flag != CODEC_NONE
                if use_bss:
                    blob, codec = compress_bytes(bss_encode(raw), codec_flag), CODEC_BSS
                else:
                    blob, codec = compress_bytes(raw.tobytes(), codec_flag), codec_flag
                is_sorted_dict = tid != 0 and bool(store.col_is_sorted.get((tid, local), False))
                if (engine.blocks == "auto" and codec_flag != CODEC_NONE and raw_len >= BLOCKED_MIN_RAW
                        and (tid == 0 or is_sorted_dict)):
                    # random access inside the column: a lookup decodes one block, not the column
                    blocked = encode_blocked(raw, codec_flag, bss=use_bss, keys="first" if is_sorted_dict else "none")
                    if len(blocked) <= BLOCKED_MAX_GROWTH * len(blob):
                        blob, codec = blocked, CODEC_BLOCKED
            columns.append({
                "name": name, "table_id": tid, "local_col": local, "ltype": ltype, "codec": codec,
                "sorted": bool(store.col_is_sorted.get((tid, local), False)),
                "decimal_exp": scaled_exp.get(name, 0) if ltype == LT_DECIMAL else 0,
                "crc32": zlib.crc32(blob) & 0xFFFFFFFF, "blob_off": add_blob(blob), "blob_len": len(blob),
                "n_values": len(arr), "raw_len": raw_len,
            })
            name_to_idx[name] = len(columns) - 1
        if tid == 0:
            meta = plan_table_index_meta(None, n_rows, is_unique_table=True)
        else:
            meta = store.linker.table_index_meta[tid]
        tables.append({
            "table_id": tid, "lookup_mode": meta["lookup_mode"], "index_bytes": meta["index_bytes"],
            "bit_breaks": meta["bit_breaks"], "is_linked": tid != 0, "first_col": first,
            "n_cols": len(names), "n_unique": meta["cardinality"],
        })

    chunks: list[dict[str, Any]] = []
    path_to_chunk: dict[tuple, int] = {}
    for cid, (path, (per_table_lsbs, start_row, n_chunk)) in enumerate(store.linker.chunks.items()):
        path_to_chunk[path] = cid
        blob = pack_chunk_zero_rowids(store.linker.table_ids, store.linker.table_index_meta,
                                      per_table_lsbs, n_chunk, codec_flag)
        chunks.append({"n_rows": n_chunk, "blob_off": add_blob(blob), "blob_len": len(blob),
                       "start_row": start_row, "crc32": zlib.crc32(blob) & 0xFFFFFFFF})

    row_perm = None
    perm = store.linker.physical_row_order
    if perm is not None and not np.array_equal(perm, np.arange(n_rows, dtype=perm.dtype)):
        # Rows are grouped by chunk path with a stable sort, so `perm` is a series of ascending runs and its
        # first differences are small. Candidates: plain (mode 1) or delta-coded (mode 2, optionally
        # byte-split); the smallest wins. Zero-copy files keep the plain, directly mappable form.
        plain = np.ascontiguousarray(perm, dtype="<u4")
        cands = [(1, CODEC_NONE if codec_flag == CODEC_NONE else codec_flag, compress_bytes(plain.tobytes(), codec_flag))]
        if codec_flag != CODEC_NONE:
            delta = np.diff(plain.astype(np.uint64), prepend=np.uint64(0)).astype(np.uint32).astype("<u4")
            cands.append((2, codec_flag, compress_bytes(delta.tobytes(), codec_flag)))
            cands.append((2, CODEC_BSS, compress_bytes(bss_encode(delta), codec_flag)))
        mode, pcodec, pblob = min(cands, key=lambda c: len(c[2]))
        if engine.blocks == "auto" and codec_flag != CODEC_NONE and 4 * n_rows >= BLOCKED_MIN_RAW:
            blocked = (encode_blocked(delta, codec_flag, bss=pcodec == CODEC_BSS, keys="prefix") if mode == 2
                       else encode_blocked(plain, codec_flag))
            if len(blocked) <= BLOCKED_MAX_GROWTH * len(pblob):
                pcodec, pblob = CODEC_BLOCKED, blocked
        columns.append({
            "name": ROW_PERM_NAME, "table_id": NO_TABLE, "local_col": 0, "ltype": LT_UINT32,
            "codec": pcodec, "sorted": False, "decimal_exp": 0,
            "crc32": zlib.crc32(pblob) & 0xFFFFFFFF, "blob_off": add_blob(pblob), "blob_len": len(pblob),
            "n_values": n_rows, "raw_len": 4 * n_rows,
        })
        row_perm = {"col_index": len(columns) - 1, "mode": mode, "n_rows": n_rows}

    transforms = []
    for raw_col, (kind, subs) in engine.schema_transforms.items():
        idxs = [name_to_idx[sc] for sc in subs]
        transforms.append((raw_col, kind.split(":")[0], engine.transform_params.get(raw_col, 0), idxs))
        valid = engine.col_valid.get(raw_col)
        if valid is not None:
            # stored in physical row order, like every other column of the file
            phys = valid[perm] if perm is not None else valid
            packed = np.packbits(phys.astype(np.uint8), bitorder="little").tobytes()
            vblob = compress_bytes(packed, codec_flag)
            columns.append({
                "name": VALID_PREFIX + raw_col, "table_id": NO_TABLE, "local_col": 0, "ltype": LT_VALIDITY,
                "codec": codec_flag, "sorted": False, "decimal_exp": 0,
                "crc32": zlib.crc32(vblob) & 0xFFFFFFFF, "blob_off": add_blob(vblob), "blob_len": len(vblob),
                "n_values": n_rows, "raw_len": len(packed),
            })
            columns[idxs[0]]["has_validity"] = True
            columns[idxs[0]]["validity_col"] = len(columns) - 1

    meta_json = None
    if engine.col_tz:
        meta_json = json.dumps({"tz": engine.col_tz}, sort_keys=True, separators=(",", ":")).encode("utf-8")

    msb_dir = [(tid, msb_tuple, [path_to_chunk[p] for p in paths])
               for (tid, msb_tuple), paths in store.linker.msb_hash_dir.items()]

    perm_bytes = columns[row_perm["col_index"]]["blob_len"] if row_perm else 0
    header = build_header({"tables": tables, "columns": columns, "chunks": chunks, "msb_dir": msb_dir,
                           "transforms": transforms, "row_perm": row_perm, "meta_json": meta_json})
    parts = VcolParts(header, blobs, codec_flag, cursor)
    parts.perm_bytes = perm_bytes
    return parts


def save_vcol(engine: DecomposingVolumetricEngine, filepath: str, zero_copy: bool = False) -> int:
    if engine.active_backend == "parquet" and engine.parquet_bytes is not None:
        with open(filepath, "wb") as f:
            f.write(build_prefix(b"", len(engine.parquet_bytes), CODEC_ZSTD, FLAG_PARQUET))
            f.write(engine.parquet_bytes)
            return f.tell()

    parts = build_vcol_parts(engine, zero_copy)
    with open(filepath, "wb") as f:
        f.write(build_prefix(parts.header, parts.data_len, parts.codec))
        f.write(parts.header)
        for blob in parts.blobs:
            f.write(blob)
            f.write(b"\x00" * (_align8(len(blob)) - len(blob)))
        return f.tell()


def assemble_vcol_bytes(parts: VcolParts) -> bytes:
    """The complete VCL7 file for `parts`, in memory."""
    out = [build_prefix(parts.header, parts.data_len, parts.codec), parts.header]
    for blob in parts.blobs:
        out.append(blob)
        out.append(b"\x00" * (_align8(len(blob)) - len(blob)))
    return b"".join(out)


def _combine_id(msb_tuple: tuple[int, ...], bit_breaks: list[int]) -> int:
    """Inverse of split_id_by_breaks for the MSB part (LSBs are ORed in by the caller)."""
    lsb_bits = bit_breaks[-1]
    val = 0
    shift = lsb_bits
    for bits, m in zip(reversed(bit_breaks[:-1]), reversed(msb_tuple)):
        val |= m << shift
        shift += bits
    return val


class VcolReaderBase:
    """
    Shared VCL7 reader logic. A subclass provides `self._data` (a memoryview of the data
    region) and calls `_parse_head()` first. Every blob is bounds- and CRC-checked before use.
    """
    _ZERO_COPY = True     # False: columns are copied out so closing the file can never dangle

    # -- header ---------------------------------------------------------
    def _parse_head(self, head: memoryview, file_size: int) -> None:
        self._prefix = parse_prefix(head, file_size)
        self._codec_flag = self._prefix["codec"]
        self._data_base = PREFIX_SIZE + self._prefix["header_len"]
        self._col_cache: dict[int, np.ndarray] = {}
        self._verified: set[tuple[str, int]] = set()
        self._perm: np.ndarray | None = None
        self._perm_loaded = False
        self.is_parquet = bool(self._prefix["flags"] & FLAG_PARQUET)
        if self.is_parquet:
            return
        end = self._data_base
        self._parsed = parse_header(head[PREFIX_SIZE:end], self._prefix["data_len"], self._prefix["header_crc32"])
        self.meta = to_reader_meta(self._parsed)
        self._col_table = self.meta["col_table"]
        self._table_index_meta = self.meta["table_index_meta"]
        self._name_to_gid = {e[0]: g for g, e in self._col_table.items()}
        self._transforms = {raw: (kind, [self._col_table[g][0] for g in gids])
                            for raw, (kind, gids) in self.meta["schema_transforms"].items()}
        self._tparams: dict[str, int] = self.meta["transform_params"]
        self._valid_gid: dict[str, int] = self.meta["validity_gid"]
        self._valid_cache: dict[str, np.ndarray | None] = {}
        self._tz = parse_meta_json(self._parsed["meta_json"], set(self._transforms))["tz"]
        self._chunk_lookup = {cid: (off, ln, start, n) for cid, off, ln, start, n in self.meta["chunk_index"]}
        self._linker_tids: list[int] = self.meta["linker_table_ids"]
        self._tid_to_dim = {tid: i for i, tid in enumerate(self._linker_tids)}
        names = {CODEC_NONE: "zero_copy_mmap", CODEC_ZSTD: "zstd", CODEC_ZLIB: "zlib"}
        self.header = {"version": 7, "backend": "volumetric", "codec": names[self._codec_flag],
                       "row_count": self.meta["row_count"], "zero_rce": True}

    # -- blobs ----------------------------------------------------------
    def _blob(self, off: int, length: int) -> memoryview:
        return self._data[off:off + length]

    def _check_crc(self, kind: str, idx: int, view: memoryview, expected: int) -> None:
        if (kind, idx) in self._verified:
            return
        if (zlib.crc32(view) & 0xFFFFFFFF) != expected:
            raise VcolFormatError(f"CRC mismatch in {kind} {idx}")
        self._verified.add((kind, idx))

    def verify(self) -> None:
        """Strict mode: checks the CRC of every column and chunk blob."""
        for gid, c in enumerate(self._parsed["columns"]):
            self._check_crc("column", gid, self._blob(c["blob_off"], c["blob_len"]), c["crc32"])
        for cid, c in enumerate(self._parsed["chunks"]):
            self._check_crc("chunk", cid, self._blob(c["blob_off"], c["blob_len"]), c["crc32"])

    def _bss_decode(self, buf: bytes, dtype: np.dtype, count: int) -> np.ndarray:
        return bss_decode(buf, dtype, count)

    # -- columns --------------------------------------------------------
    def load_column(self, col_id: int) -> np.ndarray:
        if col_id in self._col_cache:
            return self._col_cache[col_id]
        c = self._parsed["columns"][col_id]
        view = self._blob(c["blob_off"], c["blob_len"])
        self._check_crc("column", col_id, view, c["crc32"])
        n, raw_len, codec = c["n_values"], c["raw_len"], c["codec"]
        if raw_len > MAX_RAW_BYTES:
            raise VcolFormatError("declared column size exceeds the reader cap")

        if c["ltype"] == LT_VALIDITY:
            if raw_len != (n + 7) // 8:
                raise VcolFormatError(f"column {col_id}: validity size mismatch")
            packed = np.frombuffer(decompress_bytes(view, codec, raw_len), dtype=np.uint8, count=raw_len)
            bits = np.unpackbits(packed, bitorder="little")
            if bits[n:].any():
                raise VcolFormatError(f"column {col_id}: non-zero padding bits in validity bitmap")
            arr = bits[:n].astype(np.bool_)
        elif codec == CODEC_TEXT_ZSTD_DICT:
            arr = TextDictCodec.decode(view, n, raw_len)
        else:
            dt = np.dtype(column_dtype_str(c))
            if raw_len != n * dt.itemsize:
                raise VcolFormatError(f"column {col_id}: raw_len does not match n_values")
            if codec == CODEC_BLOCKED:
                arr = decode_blocked(view, dt, n, self._codec_flag)
            elif codec == CODEC_BSS:
                dec = decompress_bytes(view, self._codec_flag, raw_len)
                arr = self._bss_decode(dec, dt, n)
            elif codec == CODEC_NONE:
                arr = np.frombuffer(view, dtype=dt, count=n)
                if not self._ZERO_COPY:
                    arr = arr.copy()
            else:
                arr = np.frombuffer(decompress_bytes(view, codec, raw_len), dtype=dt, count=n)
            if len(arr) != n:
                raise VcolFormatError(f"column {col_id}: decoded length mismatch")
        self._col_cache[col_id] = arr
        return arr

    # -- row identity ---------------------------------------------------
    def _load_perm(self) -> np.ndarray | None:
        if self._perm_loaded:
            return self._perm
        self._perm_loaded = True
        rp = self._parsed["row_perm"]
        if rp is None or rp["mode"] == 0:
            return None
        perm = self.load_column(rp["col_index"])
        if rp["mode"] == 2:                        # delta-coded: perm[i] = sum(delta[:i + 1]) mod 2**32
            perm = (np.cumsum(perm, dtype=np.uint64) & np.uint64(0xFFFFFFFF)).astype(np.uint32)
        n = rp["n_rows"]
        if len(perm) != n or (n and int(perm.max()) >= n):
            raise VcolFormatError("row permutation out of range")
        seen = np.zeros(n, dtype=np.bool_)
        seen[perm] = True
        if not seen.all():
            raise VcolFormatError("row permutation is not a bijection")
        self._perm = perm
        return perm

    def _to_original(self, rows: np.ndarray) -> np.ndarray:
        perm = self._load_perm()
        if perm is None or len(rows) == 0:
            return rows
        return np.sort(perm[rows]).astype(np.uint32)

    # -- queries --------------------------------------------------------
    def _resolve_predicates(self, predicates: dict[str, Any]):
        for c in predicates:
            if c not in self._transforms:
                raise KeyError(c)
        try:
            mapped = translate_predicates(predicates, self._transforms, self._tparams)
        except NoMatch:
            return None, None
        table_preds: dict[int, int] = {}
        t0_filters: list[tuple[int, Any]] = []
        for sub_col, target in mapped.items():
            gid = self._name_to_gid.get(sub_col)
            if gid is None:
                return None, None
            tid, is_sorted = self._col_table[gid][1], self._col_table[gid][7]
            if tid == 0:
                t0_filters.append((gid, target))
                continue
            arr = self.load_column(gid)
            if is_sorted:
                pos = int(np.searchsorted(arr, target))
                if pos >= len(arr) or arr[pos] != target:
                    return None, None
                sid = pos
            else:
                hits = np.flatnonzero(arr == target)
                if len(hits) == 0:
                    return None, None
                sid = int(hits[0])
            if table_preds.get(tid, sid) != sid:
                return None, None
            table_preds[tid] = sid
        return table_preds, t0_filters

    def _candidates(self, table_preds: dict[int, int]):
        msb_dir = self.meta["msb_hash_dir"]
        cands: set[int] | None = None
        checks: list[tuple[int, int]] = []
        for tid, sid in table_preds.items():
            msb_tuple, lsb = split_id_by_breaks(sid, self._table_index_meta[tid]["bit_breaks"])
            cids = set(msb_dir.get(f"{tid}:{','.join(map(str, msb_tuple))}", []))
            cands = cids if cands is None else (cands & cids)
            if not cands:
                return None, None
            checks.append((tid, lsb))
        return sorted(cands), checks

    def _chunk_view(self, cid: int) -> tuple[memoryview, int, int]:
        off, ln, start, n = self._chunk_lookup[cid]
        view = self._blob(off, ln)
        self._check_crc("chunk", cid, view, self._parsed["chunks"][cid]["crc32"])
        return view, start, n

    def _scan_chunk(self, cid: int, checks: list[tuple[int, int]]) -> np.ndarray:
        view, start, n = self._chunk_view(cid)
        lsbs, n_rows = unpack_chunk_zero_rowids(
            view, self._linker_tids, self._table_index_meta, self._codec_flag,
            needed_tids={t for t, _ in checks})
        if n_rows != n:
            raise VcolFormatError(f"chunk {cid}: row count mismatch")
        mask = np.ones(n, dtype=np.bool_)
        for tid, target in checks:
            mask &= (lsbs[tid] == target)
        return (start + np.flatnonzero(mask)).astype(np.uint32)

    def _physical_query(self, predicates: dict[str, Any]) -> np.ndarray:
        table_preds, t0_filters = self._resolve_predicates(predicates)
        if table_preds is None:
            return np.array([], dtype=np.uint32)
        if table_preds:
            cids, checks = self._candidates(table_preds)
            if cids is None:
                return np.array([], dtype=np.uint32)
            hits = [h for h in (self._scan_chunk(cid, checks) for cid in cids) if len(h)]
            rows = np.concatenate(hits) if hits else np.array([], dtype=np.uint32)
        else:
            rows = np.arange(self.header["row_count"], dtype=np.uint32)
        for gid, target in t0_filters:
            if len(rows) == 0:
                break
            rows = rows[_eq(self.load_column(gid)[rows], target)]
        return rows

    def _validity_original(self, raw: str) -> np.ndarray | None:
        """Present-mask of a raw column in original row order (None if the column has no nulls)."""
        if raw not in self._transforms:
            raise KeyError(raw)
        if raw in self._valid_cache:
            return self._valid_cache[raw]
        gid = self._valid_gid.get(raw)
        out = None
        if gid is not None:
            phys = self.load_column(gid)
            perm = self._load_perm()
            if perm is None:
                out = phys
            else:
                out = np.empty_like(phys)
                out[perm] = phys
        self._valid_cache[raw] = out
        return out

    def _finish_rows(self, physical_rows: np.ndarray, predicates: dict[str, Any]) -> np.ndarray:
        """physical rows -> original row numbers, with NULL semantics applied."""
        value, nulls = split_null_predicates(predicates)
        return apply_validity(self._to_original(physical_rows), value, nulls, self._validity_original)

    def query_and(self, predicates: dict[str, Any]) -> np.ndarray:
        """
        Row numbers (original input order, ascending) matching all equality predicates.
        A value never matches NULL; `{col: None}` matches only NULL rows.
        """
        if self.is_parquet:
            return self._parquet_query(predicates)
        value, _ = split_null_predicates(predicates)
        return self._finish_rows(self._physical_query(value), predicates)

    def _parquet_query(self, predicates: dict[str, Any]) -> np.ndarray:
        mask = None
        for col, val in predicates.items():
            cond = pc.is_null(self._pq_table[col]) if val is None else pc.fill_null(
                pc.equal(self._pq_table[col], val), False)
            mask = cond if mask is None else pc.and_(mask, cond)
        return np.flatnonzero(mask.to_numpy(zero_copy_only=False)).astype(np.uint32)

    # -- full / projected reads ----------------------------------------
    def column_names(self) -> list[str]:
        return list(self._transforms.keys())

    def _linked_ids(self) -> dict[int, np.ndarray]:
        """Full dictionary id of every row (physical order) for each linked table."""
        n = self.header["row_count"]
        ids = {tid: np.empty(n, dtype=np.uint32) for tid in self._linker_tids}
        chunk_msb: dict[tuple[int, int], tuple[int, ...]] = {}
        for key, cids in self.meta["msb_hash_dir"].items():
            tid_s, _, rest = key.partition(":")
            msb = tuple(int(x) for x in rest.split(",")) if rest else ()
            for cid in cids:
                chunk_msb[(int(tid_s), cid)] = msb
        for cid in range(len(self._chunk_lookup)):
            view, start, nrows = self._chunk_view(cid)
            lsbs, n_rows = unpack_chunk_zero_rowids(view, self._linker_tids, self._table_index_meta,
                                                    self._codec_flag)
            if n_rows != nrows:
                raise VcolFormatError(f"chunk {cid}: row count mismatch")
            for tid in self._linker_tids:
                msb = chunk_msb.get((tid, cid))
                if msb is None:
                    raise VcolFormatError(f"chunk {cid}: missing MSB entry for table {tid}")
                base = _combine_id(msb, self._table_index_meta[tid]["bit_breaks"])
                ids[tid][start:start + nrows] = np.uint32(base) | lsbs[tid].astype(np.uint32)
        return ids

    def _physical_column(self, name: str, ids: dict[int, np.ndarray], perm: np.ndarray | None = None) -> np.ndarray:
        """
        One stored column expanded to one value per row. `ids` (per linked table) must already be in the
        order wanted; for a table-0 column `perm` (if given) moves its physical order to the original one.
        """
        gid = self._name_to_gid[name]
        tid = self._col_table[gid][1]
        arr = self.load_column(gid)
        if tid == 0:
            if perm is None:
                return arr
            out = np.empty_like(arr)
            out[perm] = arr
            return out
        idx = ids[tid]
        if len(idx) and int(idx.max()) >= len(arr):
            raise VcolFormatError(f"column {name!r}: dictionary id out of range")
        return arr[idx]

    def column_info(self) -> dict[str, dict[str, Any]]:
        """Per raw column: numpy dtype it reads back as, nullability and (for datetimes) the tz label."""
        info: dict[str, dict[str, Any]] = {}
        for raw, (kind, subs) in self._transforms.items():
            _step, orig, tz_aware = split_param(self._tparams.get(raw, 0))
            if kind == "datetime":
                dtype = "datetime64[us]"
            elif kind == "text_adaptive":
                dtype = "str"
            elif orig == LT_BOOL:
                dtype = "bool"
            elif orig:
                dtype = LTYPE_TO_DTYPE[orig]
            else:
                dtype = "float64" if kind.startswith("float") or self._leaf_is_float(subs) else "int64"
            info[raw] = {"dtype": dtype, "nullable": raw in self._valid_gid,
                         "tz": self._tz.get(raw) if tz_aware else None}
        return info

    def _leaf_is_float(self, subs: list[str]) -> bool:
        return self._col_table[self._name_to_gid[subs[0]]][4].startswith("float")

    # -- full / projected reads ----------------------------------------
    def read_columns(self, columns: list[str] | None = None) -> dict[str, np.ndarray]:
        """
        Reconstructs the original columns (input row order, input column order) with their original
        dtypes: ints / floats / bool as written (Python lists read back as int64 / float64), text as
        str, datetimes as datetime64[us] (timezone-aware inputs come back as UTC instants; see
        column_info()). A column that had nulls comes back as a numpy masked array.
        """
        if self.is_parquet:
            tbl = self._pq_table
            names = columns or tbl.column_names
            out_pq: dict[str, np.ndarray] = {}
            for c in names:
                col = tbl[c]
                vals = col.to_numpy(zero_copy_only=False)
                out_pq[c] = np.ma.masked_array(vals, mask=np.asarray(col.is_null())) if col.null_count else vals
            return out_pq
        wanted = columns or self.column_names()
        for c in wanted:
            if c not in self._transforms:
                raise KeyError(c)
        perm, ids = self._ids_in_input_order()
        out: dict[str, np.ndarray] = {}
        for raw in wanted:
            kind, subs = self._transforms[raw]
            phys = self._decode_logical(raw, kind, subs, ids, perm)
            _step, orig_lt, _tz = split_param(self._tparams.get(raw, 0))
            if orig_lt == LT_BOOL:
                phys = phys.astype(np.bool_)
            elif orig_lt and orig_lt not in (LT_TIMESTAMP,):
                phys = phys.astype(LTYPE_TO_DTYPE[orig_lt])
            valid = self._validity_original(raw)
            out[raw] = np.ma.masked_array(phys, mask=~valid) if valid is not None else phys
        return out

    def _ids_in_input_order(self) -> tuple[np.ndarray | None, dict[int, np.ndarray]]:
        """(row permutation, dictionary id of every row per linked table), ids already in input order."""
        perm = self._load_perm()
        ids = self._linked_ids() if self._linker_tids else {}
        if perm is not None:
            # permute the narrow dictionary ids once per table, then gather values straight into input order
            moved = {}
            for tid, idx in ids.items():
                o = np.empty_like(idx)
                o[perm] = idx
                moved[tid] = o
            ids = moved
        return perm, ids

    def read_table(self) -> dict[str, np.ndarray]:
        return self.read_columns(None)

    def read_arrow(self, columns: list[str] | None = None):
        """
        The same data as read_columns() as a pyarrow.Table. Dictionary-encoded text columns are returned as
        Arrow DictionaryArrays built straight from the stored dictionary and row ids (no per-row string
        gather), nulls become Arrow nulls, and timezone-aware columns get a timestamp[us, tz] type.
        """
        if not HAS_PYARROW:
            raise ImportError("pyarrow is required for read_arrow()")
        if self.is_parquet:
            t = self._pq_table
            return t.select(columns) if columns else t
        wanted = columns or self.column_names()
        for c in wanted:
            if c not in self._transforms:
                raise KeyError(c)
        info = self.column_info()
        perm, ids = self._ids_in_input_order()
        arrays = []
        for raw in wanted:
            kind, subs = self._transforms[raw]
            gid = self._name_to_gid[subs[0]]
            tid = self._col_table[gid][1]
            valid = self._validity_original(raw)
            mask = None if valid is None else ~valid
            if kind == "text_adaptive" and tid != 0:
                dictionary = unesc_array(self.load_column(gid))
                idx = ids[tid]
                if len(idx) and int(idx.max()) >= len(dictionary):
                    raise VcolFormatError(f"column {raw!r}: dictionary id out of range")
                arrays.append(pa.DictionaryArray.from_arrays(
                    idx.astype(np.int32), pa.array(dictionary.tolist(), type=pa.string()), mask=mask))
                continue
            vals = self._decode_logical(raw, kind, subs, ids, perm)
            _s, orig_lt, _t = split_param(self._tparams.get(raw, 0))
            if orig_lt == LT_BOOL:
                vals = vals.astype(np.bool_)
            elif orig_lt and orig_lt != LT_TIMESTAMP:
                vals = vals.astype(LTYPE_TO_DTYPE[orig_lt])
            typ = pa.timestamp("us", tz=info[raw]["tz"]) if info[raw]["tz"] else None
            if vals.dtype.kind == "O":
                vals = vals.tolist()
            arrays.append(pa.array(vals, type=typ, mask=mask))
        return pa.table(arrays, names=wanted)

    def _decode_logical(self, raw: str, kind: str, subs: list[str], ids: dict[int, np.ndarray],
                        perm: np.ndarray | None = None) -> np.ndarray:
        col = lambda nm: self._physical_column(nm, ids, perm)  # noqa: E731
        if kind == "int_delta":
            return col(f"{raw}__base").astype(np.int64) + col(f"{raw}__delta").astype(np.int64)
        if kind.startswith("float_scaled"):
            return col(subs[0]).astype(np.float64) / float(int(kind.split(":")[1]))
        if kind == "datetime":
            p = {sc[len(raw) + 2:]: col(sc) for sc in subs}
            n = len(p["year"])
            z = np.zeros(n, dtype=np.int64)
            g = lambda k: p[k].astype(np.int64) if k in p else z  # noqa: E731
            return civil_to_us(g("year"), g("month"), g("day"), g("hour"), g("minute"), g("second"), g("ms"), g("us"))
        arr = col(subs[0])
        if arr.dtype.kind in "iu":
            return arr.astype(np.int64)
        if arr.dtype.kind == "f":
            return arr.astype(np.float64)
        if kind == "text_adaptive":
            # NUL/SOH-terminated strings carry an escape (see esc_text); look for it in the dictionary, not the rows
            dictionary = self.load_column(self._name_to_gid[subs[0]])
            if np.char.endswith(dictionary, "\x01").any():
                return unesc_array(arr)
        return arr


class VcolReader(VcolReaderBase):
    def __init__(self, filepath: str):
        self.filepath = filepath
        self._file = open(filepath, "rb")
        self._mm = None
        self._mv = None
        self._data = None
        try:
            self._mm = mmap.mmap(self._file.fileno(), 0, access=mmap.ACCESS_READ)
            size = len(self._mm)
            head = bytes(self._mm[:PREFIX_SIZE])
            hl = parse_prefix(head, size)["header_len"]       # validates the prefix itself
            self._parse_head(bytes(self._mm[:PREFIX_SIZE + hl]), size)   # header is copied: no exports
            self._mv = memoryview(self._mm)
            self._data = self._mv[self._data_base:]
            self._pq_table: Any = None
            if self.is_parquet:
                self.header = {"version": 7, "backend": "parquet", "codec": "zstd", "zero_rce": True}
                if HAS_PYARROW:
                    self._pq_table = pq.read_table(io.BytesIO(bytes(self._data)))
        except BaseException:
            self.close()
            raise

    def close(self) -> None:
        if getattr(self, "_col_cache", None) is not None:
            self._col_cache.clear()
        self._perm = None
        for attr in ("_data", "_mv"):
            v = getattr(self, attr, None)
            if v is not None:
                v.release()
                setattr(self, attr, None)
        if getattr(self, "_mm", None) is not None:
            try:
                self._mm.close()
            except BufferError:
                pass   # a live exception traceback still references a view; freed together with it
            self._mm = None
        if getattr(self, "_file", None) is not None:
            self._file.close()
            self._file = None

    def __enter__(self) -> VcolReader:
        return self

    def __exit__(self, *args) -> None:
        self.close()
