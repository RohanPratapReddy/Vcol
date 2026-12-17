"""
Prototype 3: proto2 + the encodings measured in the size experiments, per vcol layout complete.txt (v3 changes):
  encoding byte = | bit5 dictionary ids | bit4 byte-split | low nibble packing: 0 plain, 3 constant, 4 delta, 5 bit-packed |
  item-width byte = bytes per value, or the bit width b when packing == 5
  the dictionary stream has its own encoding byte (master record, last byte)
  profiles: LEVEL = zstd level (None = no codec: every block stored raw, readable in place)
  Reader(path, crc=True/False): per-block CRC on every read, or skipped (trusted, e.g. already verified)
Numeric columns, 1 level, one column per partition. Throwaway test code, not for vcol/.
"""
import hashlib
import mmap
import os
import struct
import threading
import warnings
import zlib

import numpy as np
import zstandard as zs

# Limits for files from sources you do not trust (see vcol.configure): the cap on any single decoded column, and reading a file into private memory instead of
# mapping it. The C reader reads the same two environment variables itself.
def _env_limit():
    try:
        mb = int(os.environ.get("VCOL_LIMIT_MB", ""))
    except ValueError:
        return 1 << 32
    return mb << 20 if 0 < mb < (1 << 40) else 1 << 32


LIMIT_BYTES = _env_limit()
NO_MMAP = os.environ.get("VCOL_NO_MMAP", "") not in ("", "0")

MAGIC = bytes.fromhex("56434C39")
END_MAGIC = b"FLCVFCLV"
FOOT = 72
BLOCK = 65536
DT_CODES = {"i1": 1, "i2": 2, "i4": 3, "i8": 4, "u1": 5, "u2": 6, "u4": 7, "u8": 8, "f4": 9, "f8": 10, "f2": 11}   # 11 and the decimal code 12 are format revision 2
K_DECIMAL = 100          # in memory only: a decimal64 column (dtype code 12 in the column table, i8 in the master table); `param` is the scale
MAX_DECIMAL_SCALE = 18
CODE_DT = {v: np.dtype(k) for k, v in DT_CODES.items()}
SHORT = struct.Struct("<BBBBIIIIIIIIBB2x")      # flags dtype itemw sizew s_off s_len d_off d_len d_n s_crc d_crc hist_off dict_enc  (44 B -> pad)
SHORT_SZ = 40
EXT = struct.Struct("<IBBHiIIQQII4x")         # col_idx kind flags res param valid_idx count blob_off blob_len blob_crc raw_len  (48 B)
EXT_SZ = 48
NO_COL = 0xFFFFFFFF
LONG = struct.Struct("<IIIIIBBHIIII")           # n_blocks arrays_off n_chunks upper_off upper_len ftype fparam res fbytes foff res n_dict_blocks (40 B)
DICT, BSS = 0x20, 0x10
P_PLAIN, P_CONST, P_DELTA, P_BITS, P_DBITS, P_SPARSE = 0, 3, 4, 5, 6, 7


def special_bytes(code, dt, is_dec=False):
    """Stored bytes of a row of the special-values table (SPEC section 16) for a column of numpy dtype `dt`, or None when the row has no value there.
    Rows: 1 NaN, 2 +Inf, 3 -Inf, 4 Zero, 9 NaT, 10 One, 11 -One (0 NULL, 5 None, 6 NIL, 7 Undefined, 8 NA and 12 to 15 have no stored value)."""
    fl = dt.kind == "f"
    if code == 4:
        return bytes(dt.itemsize)
    if code == 9:
        return struct.pack("<q", -2 ** 63) if dt == np.dtype("i8") and not is_dec else None
    if is_dec:
        return None
    if code in (10, 11):
        if code == 11 and not fl and dt.kind != "i":
            return None
        return np.array([1 if code == 10 else -1], dt).tobytes()
    if code in (1, 2, 3) and fl:
        return np.array([np.nan if code == 1 else np.inf if code == 2 else -np.inf], dt).tobytes()
    return None
LEVEL = 6
_TLS = threading.local()


def comp(level):
    """One compressor per thread and level: zstd contexts are not thread-safe."""
    cache = getattr(_TLS, "c", None)
    if cache is None:
        cache = _TLS.c = {}
    if level not in cache:
        cache[level] = zs.ZstdCompressor(level=level)
    return cache[level]


_D = zs.ZstdDecompressor()


def virtual_values(op, step, ticks, unit):
    """The reference computation of the virtual columns (SPEC section 14): -> (values, invalid mask or None). ops 1 year, 2 month, 3 day, 4 hour, 5 weekday
    (Monday = 0) of datetime ticks (int64 in `unit`, NaT = INT64_MIN is invalid); 6 floor(value / step) of integers."""
    if op == 6:
        return ticks // np.int64(step), None
    bad = ticks == np.iinfo(np.int64).min
    lim = (1 << 31, 1 << 35, 1 << 37, 1 << 40, (1 << 40) * 24, (1 << 40) * 1440, (1 << 40) * 86400, 0, 0, 0)[unit]
    if lim:
        bad = bad | (np.abs(np.where(bad, 0, ticks)) > lim)
    t = np.where(bad, 0, ticks)
    if unit >= 3:                                         # whole days by integer division: numpy's unit conversion overflows near the ends of the int64 range
        per_day = (1, 24, 1440, 86400, 86400000, 86400000000, 86400000000000)[unit - 3]
        di = t // np.int64(per_day)
        hour = (t - di * np.int64(per_day)) // np.int64(per_day // 24 if per_day > 1 else 1) if per_day > 1 else np.zeros_like(t)
        days = di.astype("M8[D]")
    else:
        days = t.astype(f"M8[{'YMW'[unit]}]").astype("M8[D]")
        hour = np.zeros_like(t)
    if op == 1:
        yr = days.astype("M8[Y]").astype(np.int64) + 1970
        bad = bad | (yr > np.iinfo(np.int32).max) | (yr < np.iinfo(np.int32).min)
        out = np.where(bad, 0, yr).astype(np.int32)
    elif op == 2:
        out = (days.astype("M8[M]").astype(np.int64) % 12 + 1).astype(np.int8)
    elif op == 3:
        out = ((days - days.astype("M8[M]")).astype(np.int64) + 1).astype(np.int8)
    elif op == 4:
        out = hour.astype(np.int8)
    else:
        out = ((days.astype(np.int64) + 3) % 7).astype(np.int8)
    return out, (bad if bad.any() else None)


class Range:
    """A condition `lo <= column <= hi` for `where` / `fetch`: Range(lo=5, hi=9), Range(lo=3) (at least 3), Range(hi=0, hi_open=True) (below 0).
    lo_open / hi_open exclude the bound. Works on numbers, dates (np.datetime64, datetime, ISO strings), scaled decimals, bools and text (bytewise order of the UTF-8
    strings); nulls and NaN are in no range."""
    _vcol_range = True
    __slots__ = ("lo", "hi", "lo_open", "hi_open")

    def __init__(self, lo=None, hi=None, lo_open=False, hi_open=False):
        if lo is None and hi is None:
            raise ValueError("a Range needs at least one bound")
        self.lo, self.hi, self.lo_open, self.hi_open = lo, hi, bool(lo_open), bool(hi_open)

    def __repr__(self):
        return "Range(lo=%r, hi=%r, lo_open=%r, hi_open=%r)" % (self.lo, self.hi, self.lo_open, self.hi_open)


class DecimalColumn(np.ndarray):
    """int64 unscaled values of a decimal column with `_vcol_scale` decimal places (what the writer receives for decimal.Decimal values)."""
    _vcol_scale = 0


def decimal_column(values, scale=None):
    """decimal.Decimal values (None = null) -> DecimalColumn, or a masked array of one when there are nulls. The number of decimal places is the largest
    one any value needs (0 to 18), or `scale` when that is given (it must be at least what the values need); a value that does not fit int64 once scaled
    raises LayoutError. A masked array's masked entries are nulls. Returns None when `values` holds no Decimal."""
    import decimal
    if isinstance(values, np.ma.MaskedArray):
        vals = [None if m else x for x, m in zip(np.ma.getdata(values).tolist(), np.ma.getmaskarray(values))]
    else:
        vals = list(values)
    ds = [v for v in vals if v is not None]
    if not ds or not all(isinstance(v, (decimal.Decimal, int)) and not isinstance(v, bool) for v in ds) or not any(isinstance(v, decimal.Decimal) for v in ds):
        return None
    need = 0
    for v in ds:
        if isinstance(v, decimal.Decimal):
            if not v.is_finite():
                raise LayoutError("decimal columns hold finite values only")
            need = max(need, -v.as_tuple().exponent)
    if scale is not None and need > scale:
        raise LayoutError(f"a value needs {need} decimal places but the column has {scale}")
    scale = need if scale is None else scale
    if scale > MAX_DECIMAL_SCALE:
        raise LayoutError(f"a decimal column holds at most {MAX_DECIMAL_SCALE} decimal places (a value needs {scale})")
    out, mask = np.zeros(len(vals), dtype=np.int64), np.zeros(len(vals), dtype=bool)
    for i, v in enumerate(vals):
        if v is None:
            mask[i] = True
            continue
        n = int(decimal.Decimal(v).scaleb(scale))
        if not -2**63 <= n < 2**63:
            raise LayoutError("a decimal value does not fit eight bytes at its scale")
        out[i] = n
    arr = out.view(DecimalColumn)
    arr._vcol_scale = scale
    if mask.any():
        m = np.ma.MaskedArray(arr, mask=mask)
        m._vcol_scale = scale
        return m
    return arr


def decimal_places(values):
    """Largest number of decimal places any decimal.Decimal in `values` needs (None entries and masked entries are skipped), or None when there is no Decimal."""
    import decimal
    if isinstance(values, np.ma.MaskedArray):
        values = np.ma.getdata(values)[~np.ma.getmaskarray(values)]
    best = None
    for v in values:
        if isinstance(v, decimal.Decimal):
            if not v.is_finite():
                raise LayoutError("decimal columns hold finite values only")
            best = max(best or 0, -v.as_tuple().exponent)
        elif v is not None and (isinstance(v, bool) or not isinstance(v, int)):
            return None if best is None else best
    return best


class LayoutError(Exception):
    pass


def wcode(n):
    return 0 if n <= 255 else 1 if n <= 65535 else 2 if n <= 2**32 - 1 else 3


def pad8(n):
    return (-n) & 7


def bss_enc(a):
    return np.ascontiguousarray(a.view(np.uint8).reshape(-1, a.dtype.itemsize).T).tobytes()


def bss_dec(buf, dtype, n):
    return np.ascontiguousarray(np.frombuffer(buf, np.uint8).reshape(dtype.itemsize, n).T).view(dtype).ravel()


def bitpack(v, b):
    bits = ((v.astype(np.uint64)[:, None] >> np.arange(b, dtype=np.uint64)) & np.uint64(1)).astype(np.uint8)
    return np.packbits(bits.ravel(), bitorder="little").tobytes()


def bitunpack(buf, n, b):
    bits = np.unpackbits(np.frombuffer(buf, np.uint8), bitorder="little", count=n * b).reshape(n, b)
    out = np.zeros((n, 8), np.uint8)
    out[:, :(b + 7) // 8] = np.packbits(bits, axis=1, bitorder="little")
    return out.view(np.uint64).ravel()


def payload_len(pack, cnt, isz, bits):
    return cnt * isz if pack == P_PLAIN else 8 + cnt * isz if pack == P_DELTA else 8 + (cnt * bits + 7) // 8     # P_BITS and P_DBITS


def make_payload(blk, pack, bss, bits):
    if pack == P_PLAIN:
        return bss_enc(blk) if bss else blk.tobytes()
    if pack == P_BITS:
        mn = int(blk.min())
        return struct.pack("<q", mn) + bitpack((blk.astype(np.int64) - mn).astype(np.uint64), bits)
    if pack == P_DBITS:                                      # zigzag(difference) in exactly `bits` bits
        dd = np.diff(blk.astype(np.int64), prepend=blk[0].astype(np.int64))
        z = ((dd << 1) ^ (dd >> 63)).astype(np.uint64)
        return struct.pack("<q", int(blk[0])) + bitpack(z, bits)
    d = np.diff(blk.astype(np.int64), prepend=blk[0].astype(np.int64)).astype(f"u{blk.dtype.itemsize}")
    return struct.pack("<q", int(blk[0])) + (bss_enc(d) if bss else d.tobytes())


def decode_payload(payload, dt, pack, bss, bits, cnt):
    if pack == P_PLAIN:
        return bss_dec(payload, dt, cnt) if bss else np.frombuffer(payload, dt)
    first = struct.unpack_from("<q", payload)[0]
    if pack == P_BITS:
        return (bitunpack(bytes(payload[8:]), cnt, bits).astype(np.int64) + first).astype(dt)
    if pack == P_DBITS:
        z = bitunpack(bytes(payload[8:]), cnt, bits)
        dd = (z >> np.uint64(1)).astype(np.int64) ^ -((z & np.uint64(1)).astype(np.int64))
        return (first + np.cumsum(dd)).astype(dt)
    d = bss_dec(bytes(payload[8:]), np.dtype(f"u{dt.itemsize}"), cnt) if bss else np.frombuffer(payload, f"u{dt.itemsize}", cnt, 8)
    return (first + np.cumsum(d.view(f"i{dt.itemsize}").astype(np.int64))).astype(dt)


def enc_blocks(a, pack, bss, bits=0, level=None):
    """-> (compressed blocks, zone min, zone max, rows per block). level None = store every block raw."""
    isz = a.dtype.itemsize
    bv = BLOCK // isz
    comps, zmin, zmax = [], [], []
    for s in range(0, len(a), bv):
        blk = a[s:s + bv]
        pl = make_payload(blk, pack, bss, bits)
        c = comp(level).compress(pl) if level is not None else pl
        comps.append(c if len(c) < len(pl) else pl)           # stored raw (the payload as is) when not smaller
        if a.dtype.kind == "f":
            with warnings.catch_warnings():
                warnings.simplefilter("ignore")
                lo, hi = np.nanmin(blk), np.nanmax(blk)
            lo, hi = (np.inf, -np.inf) if np.isnan(lo) else (lo, hi)
        else:
            lo, hi = blk.min(), blk.max()
        zmin.append(lo)
        zmax.append(hi)
    return comps, zmin, zmax, bv


def size_of(r):
    return sum(map(len, r[0]))


def _best_stream(a, kinds, level, bits_ok=True):
    """Try each (pack, bss, bits) and keep the smallest. Returns (cfg, encoded)."""
    best = None
    for cfg in kinds:
        enc = enc_blocks(a, cfg[0], cfg[1], cfg[2], level)
        if best is None or size_of(enc) < size_of(best[1]):
            best = (cfg, enc)
    return best


def kinds_for(a, allow_delta, allow_bits, bits, profile_zero):
    ks = [(P_PLAIN, False, 0)]
    if profile_zero:
        return ks
    if a.dtype.itemsize >= 2:
        ks.append((P_PLAIN, True, 0))
    if allow_delta and a.dtype.kind in "iu":
        ks += [(P_DELTA, False, 0), (P_DELTA, True, 0)] if a.dtype.itemsize >= 2 else [(P_DELTA, False, 0)]
    if allow_bits and a.dtype.kind in "iu" and 0 < bits < 8 * a.dtype.itemsize:
        ks.append((P_BITS, False, bits))
    if allow_delta and allow_bits and a.dtype.kind in "iu" and a.dtype.itemsize >= 2:
        d = np.diff(a.astype(np.int64), prepend=a[:1].astype(np.int64))
        zb = max(1, int(((d << 1) ^ (d >> 63)).astype(np.uint64).max()).bit_length())
        if zb <= 40:
            ks.append((P_DBITS, False, zb))
    return ks


def build(data, path, level=None, profile="default", allow=("bss", "delta", "bits"), final_level=None, ext=None):
    """profile: 'default' (zstd LEVEL), 'zero' (no codec, plain values only, readable in place).
    ext: optional list of (col_idx, kind, flags, param, valid_idx, count, blob, raw_len); blobs go in the data region."""
    lvl = None if profile == "zero" else (LEVEL if level is None else level)
    fin = final_level

    def best_stream(a, kinds, level):                       # choose at `level`, store at `final_level`
        cfg, enc = _best_stream(a, kinds, level)
        if fin is not None and level is not None and fin != level:
            enc = enc_blocks(a, cfg[0], cfg[1], cfg[2], fin)
        return cfg, enc
    zero = profile == "zero"
    names = list(data)
    n = len(next(iter(data.values())))
    parts = []
    for name in names:
        a = np.ascontiguousarray(data[name])
        if a.dtype == np.bool_:
            a = a.astype(np.uint8)
        key = a.dtype.str.lstrip("<|=")
        if key not in DT_CODES or (a.dtype.kind == "u" and a.dtype.itemsize == 8 and a.max() >= 2**63):
            raise LayoutError(f"{name}: unsupported dtype {a.dtype}")
        u = np.unique(a)
        P = dict(dt=DT_CODES[key], dtype=a.dtype, dn=0, d=None, dcfg=(P_PLAIN, False, 0), hist=None, ncfg=None)
        ab = ("bss" in allow, "delta" in allow, "bits" in allow)

        def ks(arr, bits, delta_ok=True):
            k = kinds_for(arr, ab[1] and delta_ok, ab[2], bits, zero)
            return [c for c in k if ab[0] or not c[1]]
        if len(u) == 1:
            dcfg, denc = best_stream(u, ks(u, 0), lvl)
            P.update(enc=DICT | P_CONST, itemw=0, l0=None, d=denc, dcfg=dcfg, dn=1)
        else:
            if a.dtype.kind in "iu":
                span = [int(a[s:s + BLOCK // a.dtype.itemsize].max()) - int(a[s:s + BLOCK // a.dtype.itemsize].min()) for s in range(0, n, BLOCK // a.dtype.itemsize)]
                bits_raw = max(1, max(span).bit_length())
            else:
                bits_raw = 0
            cfg, enc = best_stream(a, ks(a, bits_raw), lvl)
            best = (cfg, enc, None, None, 0)
            if len(u) <= n // 2:
                idw = 1 if len(u) <= 256 else 2 if len(u) <= 65536 else 4
                ids = np.searchsorted(u, a).astype(f"u{idw}")
                bits_ids = max(1, (len(u) - 1).bit_length())
                icfg, ienc = best_stream(ids, ks(ids, bits_ids, delta_ok=False), lvl)
                dcfg, denc = best_stream(u, ks(u, 0), lvl)
                if size_of(ienc) + size_of(denc) < size_of(enc):
                    best = (icfg, ienc, dcfg, denc, len(u))
            cfg, enc, dcfg, denc, dn = best
            if dn:
                idw = 1 if dn <= 256 else 2 if dn <= 65536 else 4
                P.update(enc=DICT | (BSS if cfg[1] else 0) | cfg[0], itemw=cfg[2] if cfg[0] in (P_BITS, P_DBITS) else idw, l0=enc, d=denc, dcfg=dcfg, dn=dn)
            else:
                P.update(enc=(BSS if cfg[1] else 0) | cfg[0], itemw=cfg[2] if cfg[0] in (P_BITS, P_DBITS) else a.dtype.itemsize, l0=enc, d=None, dn=0)
        parts.append(P)
    ncols = len(names)
    nlw = wcode(max(len(x.encode()) for x in names))
    coltab = b"".join((len(x.encode())).to_bytes(1 << nlw, "little") + bytes([parts[i]["dt"], 0]) + x.encode() for i, x in enumerate(names))
    cw = wcode(ncols)
    parttab = b"".join((1).to_bytes(1 << cw, "little") + i.to_bytes(1 << cw, "little")
                       + bytes([0, parts[i]["enc"], 255, 16 if (parts[i]["l0"] and len(parts[i]["l0"][0]) > 1) else 0,
                                parts[i]["itemw"], 1, 0]) + struct.pack("<I", BLOCK // (Reader._idw(parts[i]["dn"]) if parts[i]["enc"] & DICT and parts[i]["enc"] & 15 != P_CONST else parts[i]["dtype"].itemsize))
                       for i in range(ncols))
    hflags = 0x10
    body_head = (struct.pack("<QQ", ncols, n) + bytes([(nlw << 2) | 1, cw, 0]) + struct.pack("<III", len(coltab), len(parttab), 0)
                 + b"CTAB" + coltab + b"ctab" + b"PTAB" + parttab + b"ptab")
    hdr_len = 56 + len(body_head) + 32
    hdr_len += pad8(hdr_len)
    out = bytearray(b"\0" * hdr_len)
    for p in parts:
        for key, comps in (("d", p["d"][0] if p["d"] else []), ("l0", p["l0"][0] if p["l0"] else [])):
            out += b"\0" * pad8(len(out))
            if not zero or key == "d":
                pass
            p[key + "_off"] = len(out)
            for c in comps:
                out += c
            p[key + "_len"] = len(out) - p[key + "_off"]
    out += b"\0" * pad8(len(out))
    ext_recs = bytearray()
    for (ci, kind, fl_, param, vidx, cnt_, blob, raw_len) in (ext or []):
        boff = len(out) - hdr_len
        out += blob
        out += b"\0" * pad8(len(out))
        ext_recs += EXT.pack(ci, kind, fl_, 0, param, vidx, cnt_, boff, len(blob), zlib.crc32(blob), raw_len)
    data_end = len(out)
    recs, arrays, longs = bytearray(), bytearray(), []
    for p in parts:
        nb = len(p["l0"][0]) if p["l0"] else 0
        nd = len(p["d"][0]) if p["d"] else 0
        long_form = nb > 1 or nd > 1
        sizes_all = [len(c) for c in (p["l0"][0] if p["l0"] else [])] + [len(c) for c in (p["d"][0] if p["d"] else [])]
        sw = 2 if max(sizes_all + [0]) <= 65535 else 4
        flags = (1 if long_form else 0) | (2 if long_form and p["l0"] else 0) | (4 if long_form and p["d"] else 0) | 16
        s_crc = zlib.crc32(bytes(out[p["l0_off"]:p["l0_off"] + p["l0_len"]])) if (p["l0"] and not long_form) else 0
        d_crc = zlib.crc32(bytes(out[p["d_off"]:p["d_off"] + p["d_len"]])) if (p["d"] and not long_form) else 0
        denc_byte = (BSS if p["dcfg"][1] else 0) | p["dcfg"][0]
        recs += SHORT.pack(flags, p["dt"], p["itemw"], sw, ((p["l0_off"] - hdr_len) >> 3) if p["l0"] else 0, p["l0_len"] if p["l0"] else 0,
                           ((p["d_off"] - hdr_len) >> 3) if p["d"] else 0, p["d_len"] if p["d"] else 0, p["dn"], s_crc, d_crc, 0, denc_byte, p["dcfg"][2])
        recs += b"\0" * (SHORT_SZ - SHORT.size)
        if long_form:
            arr_off = len(arrays)
            fl = p["dtype"].kind == "f"
            raw_zone = p["l0"] is not None and p["enc"] & DICT == 0

            def put(raw):
                arrays.extend(raw)
                arrays.extend(b"\0" * pad8(len(arrays)))

            def crcs(cs):
                return np.array([zlib.crc32(c) for c in cs], dtype="<u4").tobytes()
            if p["l0"]:
                put(np.array([len(c) for c in p["l0"][0]], dtype=f"<u{sw}").tobytes())
                put(crcs(p["l0"][0]))
                zt = "<f8" if (fl and raw_zone) else "<i8"
                put(np.array(p["l0"][1], dtype=zt).tobytes())
                put(np.array(p["l0"][2], dtype=zt).tobytes())
            if p["d"]:
                put(np.array([len(c) for c in p["d"][0]], dtype=f"<u{sw}").tobytes())
                put(crcs(p["d"][0]))
                put(np.array(p["d"][1], dtype="<f8" if fl else "<i8").tobytes())
            longs.append((len(recs), arr_off))
            recs += LONG.pack(nb, arr_off, 0, 0, 0, 0, 0, 0, 0, 0, 0, nd)
    master = bytearray(b"MLKP" + struct.pack("<II", ncols, 0) + b"\0" * 4) + recs
    base = len(master)
    master += arrays
    for pos, arr_off in longs:
        o = 16 + pos
        sh = list(LONG.unpack_from(master, o))
        sh[1] = base + sh[1]
        LONG.pack_into(master, o, *sh)
    if ext:
        master += b"\0" * pad8(len(master))
        struct.pack_into("<I", master, 8, len(master))
        master += b"XTBL" + struct.pack("<I", len(ext)) + bytes(ext_recs)
    out += bytes(master)
    out += b"\0" * pad8(len(out))
    master_off = data_end
    master = bytes(out[master_off:])
    file_size = len(out) + FOOT
    foot = (b"VCLF" + struct.pack("<HHQQQQQQ", 1, 0, file_size, hdr_len, hdr_len, data_end, master_off, len(master)) + struct.pack("<I", zlib.crc32(master)))
    foot += struct.pack("<I", zlib.crc32(foot)) + END_MAGIC
    assert len(foot) == FOOT
    out += foot
    sha_body = body_head + hashlib.sha256(master).digest()
    sha_body += b"\0" * (hdr_len - 56 - len(sha_body))
    out[:hdr_len] = MAGIC + bytes([0, hflags, 0, 0]) + struct.pack("<QQ", file_size, hdr_len) + hashlib.sha256(sha_body).digest() + sha_body
    with open(path, "wb") as f:
        f.write(out)
    cnt = {}
    for p in parts:
        k = ("dict+" if p["enc"] & DICT else "") + {0: "plain", 3: "const", 4: "delta", 5: "bitpack", 6: "delta+bitpack", 7: "sparse"}[p["enc"] & 15] + ("+bss" if p["enc"] & BSS else "")
        cnt[k] = cnt.get(k, 0) + 1
    return {"file": len(out), "header": hdr_len, "master": len(master), "data": data_end - hdr_len, "encodings": cnt}


class Stream:
    pass


class Part:
    pass


class Reader:
    def __init__(self, path, crc=True, offset=0, length=0):
        self.f = open(path, "rb")
        self.crc = crc
        self._range = (offset, length) if length else None        # a VCL9 image inside a larger file (container, SPEC section 15)
        try:
            self._open()
        except Exception:
            self.close()
            raise

    def _open(self):
        size = os.fstat(self.f.fileno()).st_size
        if self._range:
            off, ln = self._range
            if off % 8 or off + ln > size:
                raise LayoutError("bad file range")
            size = ln
        if size < 56 + 32 + FOOT:
            raise LayoutError("truncated file")
        if NO_MMAP:                      # a private copy: a file that another process truncates or rewrites cannot crash or change this reader
            self._map = None
            if self._range:
                data = os.pread(self.f.fileno(), ln, off)
            else:
                data = self.f.read(size)
            if len(data) != size:
                raise LayoutError("file is shorter than it was a moment ago")
            self._base = self.mv = memoryview(data)
        else:
            self._map = mmap.mmap(self.f.fileno(), 0, access=mmap.ACCESS_READ)
            self._base = self.mv = memoryview(self._map)
            if self._range:
                self.mv = self._base[off:off + ln]
        self.mm = self.mv
        mm = self.mm
        foot = bytes(mm[size - FOOT:size])
        if foot[-8:] != END_MAGIC or foot[:4] != b"VCLF":
            raise LayoutError("bad footer")
        if zlib.crc32(foot[:60]) != struct.unpack_from("<I", foot, 60)[0]:
            raise LayoutError("footer CRC mismatch")
        fver, _r, fsize, hlen, dstart, dend, moff, mlen = struct.unpack_from("<HHQQQQQQ", foot, 4)
        mcrc = struct.unpack_from("<I", foot, 56)[0]
        if fsize != size:
            raise LayoutError("file size mismatch (truncated or extended)")
        if not (hlen % 8 == 0 and dstart == hlen and dend == moff and moff % 8 == 0 and moff + mlen + FOOT == size and hlen <= dend):
            raise LayoutError("bad extents")
        master = self.mv[moff:moff + mlen]
        if zlib.crc32(master) != mcrc:
            raise LayoutError("master lookup CRC mismatch")
        if mm[:4] != MAGIC:
            raise LayoutError("bad magic")
        if fver not in (1, 2, 3) or _r:
            raise LayoutError("unsupported footer version")
        if bytes(mm[4:8]) != bytes([0, 0x10 * fver, 0, 0]):
            raise LayoutError("unsupported header flags")
        f2, hl2 = struct.unpack_from("<QQ", mm, 8)
        if f2 != size or hl2 != hlen:
            raise LayoutError("header disagrees with footer")
        if hashlib.sha256(self.mv[56:hlen]).digest() != bytes(mm[24:56]):
            raise LayoutError("header checksum mismatch")
        ncols, nrows = struct.unpack_from("<QQ", mm, 56)
        if ncols == 0 or nrows == 0:
            raise LayoutError("empty table")
        col_flag, part_flag = mm[72], mm[73]
        csz, psz, xsz = struct.unpack_from("<III", mm, 75)
        if (col_flag & 3) != 1 or col_flag >> 4 or part_flag > 3 or mm[74] != 0 or (xsz != 0 and fver < 2):
            raise LayoutError("bad header flags")
        q = 87
        self._used = 0                                   # special-values rows in use: NULL when a validity column exists, the default of every sparse column
        spec = None
        if fver >= 3:                                    # special-values table: magic (extra rows, 0x5C), then a 34-byte bitmap
            if q + 36 > hlen:
                raise LayoutError("header too short")
            spec = bytes(mm[q:q + 36])
            if spec[1] != 0x5C:
                raise LayoutError("bad special-values magic")
            bm = int.from_bytes(spec[2:], "little")
            if bm >> min(12, 16 + spec[0]):
                raise LayoutError("special-values row is not defined")
            q += 36
        if bytes(mm[q:q + 4]) != b"CTAB" or bytes(mm[q + 4 + csz:q + 8 + csz]) != b"ctab":
            raise LayoutError("bad column table markers")
        coltab = bytes(mm[q + 4:q + 4 + csz])
        q2 = q + 8 + csz
        if bytes(mm[q2:q2 + 4]) != b"PTAB" or bytes(mm[q2 + 4 + psz:q2 + 8 + psz]) != b"ptab":
            raise LayoutError("bad partition table markers")
        parttab = bytes(mm[q2 + 4:q2 + 4 + psz])
        qm = q2 + 8 + psz
        xtab = b""
        if xsz:                                          # transform table: virtual columns (revision 2)
            if bytes(mm[qm:qm + 4]) != b"XTAB" or bytes(mm[qm + 4 + xsz:qm + 8 + xsz]) != b"xtab":
                raise LayoutError("bad transform table markers")
            xtab = bytes(mm[qm + 4:qm + 4 + xsz])
            qm += 8 + xsz
        if hashlib.sha256(master).digest() != bytes(mm[qm:qm + 32]):
            raise LayoutError("master lookup checksum mismatch")
        if any(self.mv[qm + 32:hlen]):
            raise LayoutError("non-zero header padding")
        nlw, cw = 1 << ((col_flag >> 2) & 3), 1 << (part_flag & 3)
        self._xtab, self._nlw = xtab, nlw
        self.names, self.idx, off, dts, dec = [], {}, 0, [], {}
        for i in range(ncols):
            ln = int.from_bytes(coltab[off:off + nlw], "little")
            dt_, fl_c = coltab[off + nlw], coltab[off + nlw + 1]
            if dt_ == 12 and fver >= 2 and fl_c <= MAX_DECIMAL_SCALE:
                dec[i] = fl_c
            elif ln == 0 or fl_c != 0 or dt_ == 0 or dt_ > (11 if fver >= 2 else 10):
                raise LayoutError("bad column entry")
            if ln == 0:
                raise LayoutError("bad column entry")
            dts.append(4 if dt_ == 12 else dt_)             # a decimal column is read as i8 (the master table says 4)
            name = coltab[off + nlw + 2:off + nlw + 2 + ln].decode()
            if name in self.idx:
                raise LayoutError("duplicate column name")
            self.names.append(name)
            self.idx[name] = i
            if name.startswith("\0valid:"):
                self._used |= 1
            off += nlw + 2 + ln
        if off != csz:
            raise LayoutError("column table size mismatch")
        if bytes(master[:4]) != b"MLKP" or struct.unpack_from("<I", master, 4)[0] != ncols:
            raise LayoutError("bad master header")
        self.nrows, self.base, self.dend = nrows, hlen, dend
        self.ext = {}
        self.optional = []           # optional extension records (block filters): used by the C reader, skipped here
        ext_off = struct.unpack_from("<I", master, 8)[0]
        if ext_off:
            if ext_off % 8 or ext_off + 8 > len(master) or bytes(master[ext_off:ext_off + 4]) != b"XTBL":
                raise LayoutError("bad extension section")
            nrec = struct.unpack_from("<I", master, ext_off + 4)[0]
            if nrec > 6 * ncols or ext_off + 8 + nrec * EXT_SZ != len(master):
                raise LayoutError("extension size mismatch")
            for k in range(nrec):
                ci, kind, fl_, _r, param, vidx, cnt_, boff, blen, bcrc, raw_len = EXT.unpack_from(master, ext_off + 8 + k * EXT_SZ)
                optional = fl_ == 1
                if ci >= ncols or (ci in self.ext and not optional) or (vidx != NO_COL and (vidx >= ncols or vidx == ci)) or boff % 8 or hlen + boff + blen > dend:
                    raise LayoutError("bad extension record")
                if (fl_ & ~1) or _r or any(master[ext_off + 8 + k * EXT_SZ + 44:ext_off + 8 + (k + 1) * EXT_SZ]):
                    raise LayoutError("reserved extension bytes are not zero")
                if optional:
                    self.optional.append(dict(col=ci, kind=kind, off=boff, len=blen, crc=bcrc, param=param, valid=vidx, count=cnt_, raw=raw_len))
                    continue
                self.ext[ci] = dict(kind=kind, flags=fl_, param=param, valid=vidx, count=cnt_, off=boff, len=blen, crc=bcrc, raw=raw_len)
        self._check_col_ext(dts)
        for ci, sc in dec.items():                     # decimal columns (revision 2): the scale is in the column table
            e = self.ext.get(ci)
            if e is None:
                self.ext[ci] = dict(kind=K_DECIMAL, flags=0, param=sc, valid=NO_COL, count=0, off=0, len=0, crc=0, raw=0)
            elif e["kind"] == 0:
                e["kind"], e["param"] = K_DECIMAL, sc
            else:
                raise LayoutError("bad decimal column")
        self.transforms = self._parse_transforms()
        tab_end = ext_off or len(master)
        self.parts, off, poff = [], 16, 0
        any_long, first_aoff, amax = False, 0, 0
        if bytes(master[12:16]) != b"\0\0\0\0":
            raise LayoutError("bad master header")
        for i in range(ncols):
            P = Part()
            nc = int.from_bytes(parttab[poff:poff + cw], "little")
            ci = int.from_bytes(parttab[poff + cw:poff + 2 * cw], "little")
            kind, P.enc, _codec, _bl, itemw_t, levels, _lw = parttab[poff + 2 * cw:poff + 2 * cw + 7]
            vpb = struct.unpack_from("<I", parttab, poff + 2 * cw + 7)[0]
            poff += 2 * cw + 7 + 4
            if nc != 1 or ci != i or kind != 0 or levels != 1 or P.enc & 0xC0 or (P.enc & 15) not in (0, 3, 4, 5, 6, 7):
                raise LayoutError("unsupported partition entry")
            flags, dt, itemw, sw, s_off, s_len, d_off, d_len, dn, s_crc, d_crc, _h, denc, dbits = SHORT.unpack_from(master, off)
            off += SHORT_SZ
            if dt != dts[i] or dt not in CODE_DT or itemw != itemw_t:
                raise LayoutError("partition and column table disagree")
            P.dtype = CODE_DT[dt]
            isz_ = P.dtype.itemsize
            fl_f = P.dtype.kind == "f"
            pk, bs_, isd_ = P.enc & 15, bool(P.enc & BSS), bool(P.enc & DICT)
            if pk == P_SPARSE:                           # sparse column: level_width = the default's row of the special-values table
                dv = special_bytes(_lw, P.dtype, i in dec) if 1 <= _lw <= 11 else None
                if fver < 3 or isd_ or bs_ or dv is None:
                    raise LayoutError("bad sparse column")
                P.defv = dv
                self._used |= 1 << _lw
            elif _lw != 0:
                raise LayoutError("bad partition or master fields")
            if _codec != 255 or _bl not in (0, 16) or sw not in (2, 4) or _h != 0 or (flags & ~23) or not flags & 16 or any(master[off - 2:off]):
                raise LayoutError("bad partition or master fields")
            if (pk == P_CONST and (not isd_ or bs_)) or (bs_ and pk not in (P_PLAIN, P_DELTA)) or (not isd_ and pk not in (P_PLAIN, P_SPARSE) and fl_f):
                raise LayoutError("invalid encoding combination")
            selem = isz_ if (not isd_ or pk == P_CONST) else self._idw(dn)
            if vpb != BLOCK // selem:
                raise LayoutError("values per block does not match the stream")
            if isd_:
                if dn == 0 or (pk == P_CONST and dn != 1) or (pk != P_CONST and dn > nrows):
                    raise LayoutError("bad dictionary size")
                dp = denc & 15
                if denc & ~(BSS | 15) or dp not in (P_PLAIN, P_DELTA, P_BITS, P_DBITS) or (denc & BSS and dp not in (P_PLAIN, P_DELTA)) or (dp != P_PLAIN and fl_f):
                    raise LayoutError("bad dictionary encoding")
                if (not 1 <= dbits <= 64) if dp in (P_BITS, P_DBITS) else dbits != 0:
                    raise LayoutError("bad dictionary bit width")
            elif dn or d_off or d_len or d_crc or denc or dbits:
                raise LayoutError("dictionary fields set on a column without dictionary")
            if pk == P_CONST:
                if itemw or s_off or s_len or s_crc:
                    raise LayoutError("constant column with stream fields")
            elif (not 1 <= itemw <= 64) if pk in (P_BITS, P_DBITS) else itemw != selem:
                raise LayoutError("bad item width")
            P.dn, P.l0, P.d, P.fk = dn, None, None, None
            P.isdict, P.pack, P.bss = bool(P.enc & DICT), P.enc & 15, bool(P.enc & BSS)
            fl = P.dtype.kind == "f"
            isconst = P.pack == P_CONST
            nb = 0 if isconst else -(-nrows // (BLOCK // (P.dtype.itemsize if not P.isdict else self._idw(dn))))
            nd = 1 if P.isdict else 0
            P.is_long = bool(flags & 1)
            if flags & 1:
                nb_r, aoff, _a, _b, _c, _ft, _fp, _r2, _fb, _fo, _r3, nd_r = LONG.unpack_from(master, off)
                off += 40
                if _a or _b or _c or _ft or _fp or _r2 or _fb or _fo or _r3 or s_crc or d_crc or isconst:
                    raise LayoutError("bad long record")
                if ((flags & 2) != 0) != (not isconst) or ((flags & 4) != 0) != P.isdict or nb_r == 0 or (nd_r == 0) == P.isdict:
                    raise LayoutError("record flags do not match the column")
                if aoff % 8 or aoff > tab_end or aoff < amax:
                    raise LayoutError("bad arrays offset")
                if not any_long:
                    first_aoff = aoff
                any_long = True
                a = [aoff]

                def take(dtype, count):
                    arr = np.frombuffer(master, dtype, count, a[0])
                    a[0] += ((arr.nbytes + 7) & ~7)
                    return arr
                nb, nd = nb_r, nd_r
                if not isconst:
                    sizes, crcs = take(f"<u{sw}", nb), take("<u4", nb)
                    zt = "<f8" if (fl and not P.isdict) else "<i8"
                    zmin, zmax = take(zt, nb), take(zt, nb)
                if nd:
                    dsizes, dcrcs, fk = take(f"<u{sw}", nd), take("<u4", nd), take("<f8" if fl else "<i8", nd)
                    P.fk = fk
                if a[0] > tab_end:
                    raise LayoutError("arrays overrun the master")
                amax = a[0]
            else:
                if flags & 6:
                    raise LayoutError("record flags do not match the column")
                if not isconst and nrows > BLOCK // selem:
                    raise LayoutError("single-block record for a multi-block stream")
                if P.isdict and dn > BLOCK // isz_:
                    raise LayoutError("single-block dictionary is too large")
                if not isconst:
                    sizes, crcs = np.array([s_len]), np.array([s_crc])
                    zmin = np.array([-np.inf]) if fl else np.array([np.iinfo(np.int64).min])
                    zmax = np.array([np.inf]) if fl else np.array([np.iinfo(np.int64).max])
                if nd:
                    dsizes, dcrcs = np.array([d_len]), np.array([d_crc])
            if not isconst:
                S = Stream()
                S.off, S.starts, S.crcs, S.n = hlen + s_off * 8, np.concatenate(([0], np.cumsum(sizes, dtype=np.uint64))), crcs, nrows
                S.dt = np.dtype(f"u{self._idw(dn)}") if P.isdict else P.dtype
                S.defv = getattr(P, "defv", None)
                S.pack, S.bss, S.bits, S.bv, S.nb = P.pack, P.bss, (itemw if P.pack in (P_BITS, P_DBITS) else 0), BLOCK // S.dt.itemsize, nb
                if int(S.starts[-1]) != s_len or nb != -(-nrows // S.bv) or S.off + s_len > dend:
                    raise LayoutError("stream geometry")
                P.l0, P.zmin, P.zmax = S, zmin, zmax
            if nd:
                D = Stream()
                D.off, D.starts, D.crcs, D.n = hlen + d_off * 8, np.concatenate(([0], np.cumsum(dsizes, dtype=np.uint64))), dcrcs, dn
                D.dt, D.pack, D.bss, D.bits, D.bv, D.nb = P.dtype, denc & 15, bool(denc & BSS), dbits, BLOCK // P.dtype.itemsize, nd
                if int(D.starts[-1]) != d_len or nd != -(-dn // D.bv) or D.off + d_len > dend:
                    raise LayoutError("dictionary geometry")
                P.d = D
            self.parts.append(P)
        if poff != psz:
            raise LayoutError("partition table size mismatch")
        if spec is not None and int.from_bytes(spec[2:4], "little") != self._used:
            raise LayoutError("special-values table does not match the columns")
        if (first_aoff != off or amax != tab_end) if any_long else off != tab_end:
            raise LayoutError("master has unexplained bytes")
        self._check_optional(dts)

    def _check_col_ext(self, dts):
        """The rules of the C reader (check_col_ext) for the per-column extension records and the hidden columns, so that both readers accept the same files."""
        self._raw_ext = set(self.ext)                      # columns that have a record in the file (decimal columns get an in-memory one below)
        for ci, e in self.ext.items():
            k, dt = e["kind"], dts[ci]
            if k == 0:
                if e["len"] or e["count"] or e["raw"] or e["param"]:
                    raise LayoutError("bad plain extension record")
            elif k == 1:
                if dt not in (5, 6, 7):
                    raise LayoutError("text column must hold unsigned ids")
                if e["count"] == 0 or e["len"] == 0 or e["raw"] < 4 * (e["count"] + 1) or e["param"]:
                    raise LayoutError("bad text extension record")
            elif k == 2:
                if dt != 4 or not 0 <= e["param"] < 10 or e["len"] or e["count"] or e["valid"] != NO_COL:
                    raise LayoutError("bad datetime column")
            elif k == 3:
                if dt != 4 or not 0 <= e["param"] <= 6 or e["len"] or e["count"]:
                    raise LayoutError("bad scaled column")
            elif k == 4:
                if dt != 5 or e["len"] or e["count"] or e["param"]:
                    raise LayoutError("bad bool column")
            elif k == 5:
                if dt != 7 or self.names[ci] != "\0perm" or e["valid"] != NO_COL or e["len"] or e["count"] or e["param"]:
                    raise LayoutError("bad row permutation column")
            else:
                raise LayoutError("unknown column kind")
            if k != 1 and (e["len"] or e["raw"]):
                raise LayoutError("unexpected blob")
            v = e["valid"]
            if v != NO_COL:
                if dts[v] != 5 or self.names[v] != "\0valid:" + self.names[ci]:
                    raise LayoutError("bad validity column")
                if v in self.ext:
                    raise LayoutError("validity column cannot carry an extension record")
        for i, name in enumerate(self.names):
            if name[:1] != "\0" or (i in self.ext and self.ext[i]["kind"] == 5):
                continue
            if len(name) > 7 and name.startswith("\0merge:"):
                if dts[i] != 8 or i in self.ext:
                    raise LayoutError("bad merged-key column")
                continue
            if sum(1 for j, e in self.ext.items() if e["valid"] == i) != 1:
                raise LayoutError("reserved column %d is not referenced exactly once" % i)
        if sum(1 for e in self.ext.values() if e["kind"] == 5) > 1:
            raise LayoutError("more than one row permutation")

    def _check_optional(self, dts):
        """The rules of the C reader for the optional records (kinds 6 to 11: block filters, sorted marker, value counts, clustering key, upper zone maps, histograms)."""
        seen = set()
        for e in self.optional:
            ci, kind = e["col"], e["kind"]
            if kind < 6 or kind > 11:
                continue                                    # an unknown kind is skipped (its blob is not padding: _check_padding)
            if (ci, kind) in seen:
                raise LayoutError("bad optional record")     # at most one record of each optional kind per column
            seen.add((ci, kind))
            P, own = self.parts[ci], self.ext.get(ci)
            bad = lambda what: LayoutError("bad %s record" % what)
            if e["valid"] != NO_COL:
                raise bad("optional")
            if kind == 7:
                if e["len"] or e["off"] or e["param"] or e["count"] or e["crc"] or e["raw"]:
                    raise bad("sorted-column")
                if P.l0 is None or P.l0.nb < 2 or not P.is_long:
                    raise LayoutError("sorted column with fewer than two blocks")
                continue
            if kind == 10:
                g, cn = e["param"] & 0xFFFFFFFF, e["count"]
                if g < 2 or g > 65536 or cn == 0 or e["len"] != 16 * cn or e["raw"] != e["len"]:
                    raise bad("upper zone")
                if not P.is_long or P.l0 is None or cn != -(-P.l0.nb // g):
                    raise LayoutError("upper zone map does not match the blocks")
                self._optional_crc(e)
                u = np.frombuffer(self.mv, "<f8" if (P.dtype.kind == "f" and not P.isdict) else "<i8", 2 * cn, self.base + e["off"])
                umin, umax = u[:cn], u[cn:]
                for gi in range(cn):
                    lo, hi = gi * g, min((gi + 1) * g, P.l0.nb)
                    for z, got, fn in ((P.zmin[lo:hi], umin[gi], np.min), (P.zmax[lo:hi], umax[gi], np.max)):
                        if z.dtype.kind == "f" and (np.isnan(z).any() or np.isnan(got)):
                            raise LayoutError("NaN in a zone map")
                        if fn(z) != got:
                            raise LayoutError("upper zone map is not the extreme of its blocks")
                continue
            if kind == 11:
                w, cn = e["param"], e["count"]
                if w not in (4, 8) or cn < 2 or cn > 4096 or e["len"] != 16 + cn * w or e["raw"] != e["len"]:
                    raise bad("histogram")
                if P.isdict or P.pack == P_CONST or self.names[ci][:1] == "\0" or (ci in self._raw_ext and (own["valid"] != NO_COL or own["kind"] not in (2, 3))):
                    raise LayoutError("histogram on a column that cannot have one")
                self._optional_crc(e)
                blob = bytes(self.mv[self.base + e["off"]:self.base + e["off"] + e["len"]])
                if P.dtype.kind == "f":
                    a0, a1 = struct.unpack_from("<dd", blob, 0)
                    if not (a0 < a1) or not np.isfinite(a1 - a0):
                        raise LayoutError("histogram bounds are out of order")
                else:
                    k0, k1 = struct.unpack_from("<qq", blob, 0)
                    if k0 > k1:
                        raise LayoutError("histogram bounds are out of order")
                if int(np.frombuffer(blob, "<u4" if w == 4 else "<u8", cn, 16).sum(dtype=np.uint64)) != self.nrows:
                    raise LayoutError("histogram counts do not add up to the row count")
                continue
            if kind == 9:
                if e["len"] == 0 or e["len"] > 65535 or e["raw"] != e["len"] or e["param"] or e["count"]:
                    raise bad("clustering-key")
                if own is None or own["kind"] != 5:
                    raise LayoutError("clustering key on a column that is not the row permutation")
                self._optional_crc(e)
                key = bytes(self.mv[self.base + e["off"]:self.base + e["off"] + e["len"]])
                if not any(nm.encode("utf-8") == key and nm[:1] != "\0" for nm in self.names):
                    raise LayoutError("clustering key is not a column")
                continue
            if kind == 8:
                w, cn = e["param"], e["count"]
                if w not in (4, 8) or e["len"] != cn * w or e["raw"] != e["len"]:
                    raise bad("value-count")
                if not P.isdict or P.pack == P_CONST or cn != P.dn:
                    raise LayoutError("value counts on a column without a matching dictionary")
                self._optional_crc(e)
                blob = bytes(self.mv[self.base + e["off"]:self.base + e["off"] + e["len"]])
                if int(np.frombuffer(blob, "<u4" if w == 4 else "<u8", cn).sum(dtype=np.uint64)) != self.nrows:
                    raise LayoutError("value counts do not add up to the row count")
                continue
            pm, bits = e["param"] & 0xFFFFFFFF, e["count"]                         # kind 6: block filter
            if e["raw"] != e["len"] or (pm >> 16) or (pm & 255) < 1 or (pm & 255) > 2 or ((pm >> 8) != 0 if (pm & 255) == 1 else (pm >> 8) != 3):
                raise bad("block filter")
            if P.l0 is None or P.l0.nb < 2:
                raise LayoutError("block filter on a column with fewer than two blocks")
            if (pm & 255) == 1:
                if not P.isdict or P.dn > 4096 or bits != ((P.dn + 63) & ~63):
                    raise LayoutError("bad block filter size")
            elif bits < 64 or bits > 8192 or (bits & (bits - 1)):
                raise LayoutError("bad block filter size")
            if e["len"] != P.l0.nb * (bits // 8):
                raise LayoutError("block filter length does not match the block count")
            self._optional_crc(e)

    def _optional_crc(self, e):
        if self.crc and zlib.crc32(bytes(self.mv[self.base + e["off"]:self.base + e["off"] + e["len"]])) != e["crc"]:
            raise LayoutError("optional record CRC mismatch")

    def _parse_transforms(self):
        """[(name, op, source column, param)]: virtual columns. op 1 year, 2 month, 3 day, 4 hour, 5 weekday of a datetime column; 6 bucket of an integer column; 7 length (characters) and 8 bytes (UTF-8) of a text column."""
        x, nlw, o, out, names = self._xtab, self._nlw, 0, [], set(self.names)
        while o < len(x):
            if o + 2 * nlw + 9 > len(x):
                raise LayoutError("transform table overruns its size")
            ln = int.from_bytes(x[o:o + nlw], "little")
            op = x[o + nlw]
            sl = int.from_bytes(x[o + nlw + 1:o + 2 * nlw + 1], "little")
            pm = struct.unpack_from("<q", x, o + 2 * nlw + 1)[0]
            o += 2 * nlw + 9
            if ln == 0 or sl == 0 or o + ln + sl > len(x) or not 1 <= op <= 8 or (pm < 1 if op == 6 else pm != 0):
                raise LayoutError("bad virtual column entry")
            name, src = x[o:o + ln].decode(), x[o + ln:o + ln + sl].decode()
            o += ln + sl
            if "\0" in name or name in names:
                raise LayoutError("bad or duplicate virtual column name")
            if src not in self.idx or src[0] == "\0":
                raise LayoutError("a virtual column reads a column that does not exist")
            names.add(name)
            out.append((name, op, src, pm))
        return out

    def blob(self, rec):
        """Extension blob of one record: CRC-checked, decompressed when it was stored compressed."""
        b = bytes(self.mv[self.base + rec["off"]:self.base + rec["off"] + rec["len"]])
        if self.crc and zlib.crc32(b) != rec["crc"]:
            raise LayoutError("extension blob CRC mismatch")
        if rec["len"] == rec["raw"]:
            return b
        if rec["raw"] > LIMIT_BYTES:
            raise LayoutError("extension blob exceeds the size limit")
        parts, rest, left = [], b, rec["raw"]          # a table may be several zstd frames back to back (SPEC section 6)
        while rest:
            try:
                fsz = zs.frame_content_size(rest)      # a frame that announces more than the record holds (or nothing) is refused before it is expanded
            except zs.ZstdError:
                raise LayoutError("extension blob is not a zstd frame")
            if fsz < 0 or fsz > left:
                raise LayoutError("extension blob size mismatch")
            o = _D.decompressobj()
            part = o.decompress(rest)
            parts.append(part)
            left -= len(part)
            rest = o.unused_data
            if left < 0 or (not part and rest):
                raise LayoutError("extension blob size mismatch")
        out = b"".join(parts)
        if len(out) != rec["raw"]:
            raise LayoutError("extension blob size mismatch")
        return out

    @staticmethod
    def _idw(dn):
        return 1 if dn <= 256 else 2 if dn <= 65536 else 4

    def close(self):
        for attr in ("mv", "_base", "_map"):
            o = getattr(self, attr, None)
            if o is not None:
                try:
                    o.close() if attr == "_map" else o.release()
                except BufferError:
                    pass
        self.f.close()

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()

    def _blk(self, S, b):
        comp_ = self.mv[S.off + int(S.starts[b]):S.off + int(S.starts[b + 1])]
        if self.crc and zlib.crc32(comp_) != int(S.crcs[b]):
            raise LayoutError(f"block {b} CRC mismatch")
        cnt = min(S.bv, S.n - b * S.bv)
        if S.pack == P_SPARSE:
            return self._sparse_blk(S, comp_, cnt)
        plen = payload_len(S.pack, cnt, S.dt.itemsize, S.bits)
        if len(comp_) == plen:
            payload = comp_                                         # stored raw: plain blocks are read in place
        else:
            payload = _D.decompress(comp_, max_output_size=plen)
            if len(payload) != plen:
                raise LayoutError("block size mismatch")
        return decode_payload(payload, S.dt, S.pack, S.bss, S.bits, cnt)

    def _sparse_blk(self, S, comp_, cnt):
        """Sparse block: u32 payload length, then the payload (raw or one zstd frame): u32 k | byte-split << 30, k low gap bytes, k high gap bytes, k values (plain or
        byte planes); or 0xFFFFFFFF and all values."""
        isz = S.dt.itemsize
        if len(comp_) < 5:
            raise LayoutError("bad sparse block")
        plen = struct.unpack_from("<I", comp_)[0]
        body = comp_[4:]
        if plen < 4 or plen > 4 + cnt * isz or len(body) > plen:
            raise LayoutError("bad sparse block length")
        if len(body) == plen:
            pl = bytes(body)
        else:
            pl = _D.decompress(body, max_output_size=plen)
            if len(pl) != plen:
                raise LayoutError("block size mismatch")
        w = struct.unpack_from("<I", pl)[0]
        if w == 0xFFFFFFFF:
            if plen != 4 + cnt * isz:
                raise LayoutError("bad sparse block")
            return np.frombuffer(pl, S.dt, cnt, 4)
        k, split = w & 0x3FFFFFFF, (w >> 30) & 1
        if w >> 31 or k > cnt or (split and isz == 1) or plen != 4 + k * (2 + isz):
            raise LayoutError("bad sparse block")
        out = np.empty(cnt, S.dt)
        out[:] = np.frombuffer(S.defv, S.dt)[0]
        if k:
            gaps = np.frombuffer(pl, np.uint8, k, 4).astype(np.int64) | (np.frombuffer(pl, np.uint8, k, 4 + k).astype(np.int64) << 8)
            pos = np.cumsum(gaps + 1) - 1
            raw = np.frombuffer(pl, np.uint8, k * isz, 4 + 2 * k)
            vals = (raw.reshape(isz, k).T.copy() if split else raw).view(S.dt).reshape(k)
            if pos[-1] >= cnt or (vals.view(f"u{isz}") == np.frombuffer(S.defv, f"u{isz}")[0]).any():
                raise LayoutError("bad sparse block")
            out[pos] = vals
        return out

    def _all(self, S):
        return np.concatenate([self._blk(S, b) for b in range(S.nb)])

    def iter_column(self, name):
        """Yields the decoded values of a column one block at a time (memory: one block and the dictionary)."""
        P = self.parts[self.idx[name]]
        if P.pack == P_CONST:
            v = self._all(P.d)[0]
            for lo in range(0, self.nrows, 8192):
                yield np.full(min(8192, self.nrows - lo), v, P.dtype)
            return
        d = self._all(P.d) if P.isdict else None
        for b in range(P.l0.nb):
            a = self._blk(P.l0, b)
            yield d[a] if d is not None else a

    def column(self, name):
        P = self.parts[self.idx[name]]
        if self.nrows * P.dtype.itemsize > LIMIT_BYTES:
            raise LayoutError("column exceeds the size limit")
        if P.pack == P_CONST:
            return np.full(self.nrows, self._all(P.d)[0], P.dtype)
        a = self._all(P.l0)
        return self._all(P.d)[a] if P.isdict else a

    def _take_stream(self, S, rows):
        rows = np.asarray(rows, dtype=np.int64)
        out = np.empty(len(rows), S.dt)
        if len(rows) == 0:
            return out
        o = np.argsort(rows, kind="stable")
        rs = rows[o]
        bi = rs // S.bv
        cuts = np.flatnonzero(np.diff(bi)) + 1
        lo = 0
        for hi in list(cuts) + [len(rs)]:
            b = int(bi[lo])
            out[o[lo:hi]] = self._blk(S, b)[rs[lo:hi] - b * S.bv]
            lo = hi
        return out

    def take(self, name, rows):
        """Values of one column at the given physical rows: decodes only the blocks that hold them."""
        P = self.parts[self.idx[name]]
        if P.pack == P_CONST:
            return np.full(len(rows), self._all(P.d)[0], P.dtype)
        v = self._take_stream(P.l0, rows)
        return self._take_stream(P.d, v.astype(np.int64)) if P.isdict else v

    def cluster_key(self):
        """Name of the clustering column (optional record of kind 9 on the permutation column), or None."""
        for e in self.optional:
            if e["kind"] == 9:
                return bytes(self.mv[self.base + e["off"]:self.base + e["off"] + e["len"]]).decode("utf-8")
        return None

    def _check_padding(self):
        """Every byte of the data region that no stream or blob owns is alignment padding and must be zero."""
        spans = []
        for P in self.parts:
            for S in (P.l0, P.d):
                if S is not None:
                    spans.append((S.off, S.off + int(S.starts[-1])))
        spans += [(self.base + e["off"], self.base + e["off"] + e["len"]) for e in self.ext.values() if e["len"]]
        spans += [(self.base + e["off"], self.base + e["off"] + e["len"]) for e in self.optional if e["len"]]
        pos = self.base
        for lo, hi in sorted(spans):
            if lo < pos:
                raise LayoutError("overlapping blocks")
            if any(self.mv[pos:lo]):
                raise LayoutError("non-zero padding")
            pos = hi
        if any(self.mv[pos:self.dend]):
            raise LayoutError("non-zero padding")

    def verify(self):
        self._check_padding()
        for e in self.optional:
            if zlib.crc32(bytes(self.mv[self.base + e["off"]:self.base + e["off"] + e["len"]])) != e["crc"]:
                raise LayoutError("optional record CRC mismatch")
        for P in self.parts:
            if P.l0:
                for b in range(P.l0.nb):
                    self._blk(P.l0, b)
            if P.d:
                d = self._all(P.d)
                if len(d) > 1 and not (np.diff(d.astype(np.float64)) > 0).all():
                    raise LayoutError("dictionary not strictly sorted")
        return True

    def _cast(self, P, v):
        dt = P.dtype
        if dt.kind == "f":
            t = dt.type(v)
            return None if (np.isnan(t) or float(t) != float(v)) else t
        if isinstance(v, float) and v != int(v):
            return None
        iv = int(v)
        info = np.iinfo(dt)
        return dt.type(iv) if info.min <= iv <= info.max else None

    def _dict_find(self, P, t):
        if P.fk is not None:
            b = int(np.searchsorted(P.fk, float(t), side="right")) - 1
            if b < 0:
                return None
            blk = self._blk(P.d, b)
            pos = int(np.searchsorted(blk, t))
            return b * P.d.bv + pos if pos < len(blk) and blk[pos] == t else None
        blk = self._blk(P.d, 0)
        pos = int(np.searchsorted(blk, t))
        return pos if pos < len(blk) and blk[pos] == t else None

    def _plan(self, name, v):
        P = self.parts[self.idx[name]]
        t = self._cast(P, v)
        if t is None:
            return None
        if P.pack == P_CONST:
            return (self.nrows, P, None, None) if self._all(P.d)[0] == t else None
        if P.isdict:
            i = self._dict_find(P, t)
            if i is None:
                return None
            tt = P.l0.dt.type(i)
            est = max(1, self.nrows // max(1, P.dn))
        else:
            tt, est = t, None
        blocks = np.flatnonzero((P.zmin <= float(tt)) & (P.zmax >= float(tt)))
        return (est if est is not None else len(blocks) * P.l0.bv, P, tt, blocks)

    def fetch(self, preds):
        plans = []
        for name, v in preds.items():
            pl = self._plan(name, v)
            if pl is None:
                return np.empty(0, np.int64)
            if pl[1].pack != P_CONST:
                plans.append(pl)
        if not plans:
            return np.arange(self.nrows, dtype=np.int64) if preds else np.empty(0, np.int64)
        plans.sort(key=lambda x: x[0])
        rows = None
        for _, P, t, blocks in plans:
            S = P.l0
            if rows is None:
                found = []
                for b in blocks:
                    hit = np.flatnonzero(self._blk(S, int(b)) == t)
                    if len(hit):
                        found.append(hit + int(b) * S.bv)
                rows = np.concatenate(found) if found else np.empty(0, np.int64)
            else:
                if not len(rows):
                    break
                bi = rows // S.bv
                keep = np.zeros(len(rows), bool)
                for b in np.intersect1d(np.unique(bi), blocks):
                    lo, hi = np.searchsorted(bi, [b, b + 1])
                    keep[lo:hi] = self._blk(S, int(b))[rows[lo:hi] - int(b) * S.bv] == t
                rows = rows[keep]
        return rows
