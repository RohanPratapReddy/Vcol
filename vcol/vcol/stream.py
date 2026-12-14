"""
VCL9 stream writer (M5): bounded memory, parallel, sample-based encoding choice.

  source = a callable returning an iterator of chunks {column: values}; it is called three times
           (A: logical decisions, B: physical statistics + samples, C: encode). Chunks may be any size.
  Rows are regrouped into chunks of CHUNK rows (a multiple of 65536, so every block boundary is fixed), blocks are encoded
  by a thread pool and appended to a spill file next to the output; the file is assembled at the end and the header is
  written last. Memory is O(CHUNK * columns + distinct values), not O(rows).

Encoding choice looks at SAMPLE units of 65536 rows: units 0-3, every 8th unit and the last one. Whole-column facts
(min/max span, delta bit width, distinct values) come from pass B, so the sample only decides which candidate is smallest.
write_table() (in table.py) uses this writer too, so the same input always gives the same bytes.
"""
import hashlib
import os
import struct
import zlib
from concurrent.futures import ThreadPoolExecutor

import numpy as np

from . import core
from . import table as vt
from .core import LayoutError

UNIT = 65536                     # rows per sample unit; every block holds a divisor of this many values
CHUNK = UNIT * 4                 # rows per processing chunk
DICT_LIMIT = 1 << 20             # distinct values above which a column is never dictionary-encoded
TEXT_LIMIT = 1 << 23
SAMPLE_HEAD, SAMPLE_STEP, SAMPLE_MAX = 4, 8, 24      # head units, first step, most units kept besides the head and the last


def sampled(u, last, step=SAMPLE_STEP):
    return u < SAMPLE_HEAD or u % step == 0 or u == last


# ----------------------------------------------------------------------------- chunking
def _cat(pieces):
    if len(pieces) == 1:
        return pieces[0]
    if any(isinstance(p, np.ma.MaskedArray) for p in pieces):
        return np.ma.concatenate(pieces)
    return np.concatenate(pieces)


def _as_array(v):
    if isinstance(v, np.ma.MaskedArray):
        return v
    if isinstance(v, (list, tuple)):
        return np.asarray(v, dtype=object)
    return np.asarray(v)


def rechunk(source, rows=CHUNK):
    """Regroups whatever chunks the source yields into dicts of exactly `rows` rows (the last one shorter)."""
    names, buf, have, dts = None, {}, 0, {}
    for ch in source():
        if names is None:
            names = list(ch)
            buf = {k: [] for k in names}
        elif list(ch) != names:
            raise LayoutError("chunks must have the same columns in the same order")
        arrs = {k: _as_array(v) for k, v in ch.items()}
        for k, v in arrs.items():                          # numpy would silently promote mixed types; make that an error
            if v.dtype.kind == "O":
                continue
            if dts.setdefault(k, v.dtype) != v.dtype and dts[k].kind != "O":
                raise LayoutError(f"{k}: chunks have different types ({dts[k]} then {v.dtype})")
        n = len(arrs[names[0]])
        if any(len(a) != n for a in arrs.values()):
            raise LayoutError("columns of one chunk have different lengths")
        for k in names:
            buf[k].append(arrs[k])
        have += n
        while have >= rows:
            out = {}
            for k in names:
                whole = _cat(buf[k])
                out[k], rest = whole[:rows], whole[rows:]
                buf[k] = [rest] if len(rest) else []
            have -= rows
            yield out
    if have:
        yield {k: _cat(buf[k]) for k in names}


# ----------------------------------------------------------------------------- logical columns
def _strings(a):
    """The strings of a text chunk as a Python list."""
    return a.tolist() if a.dtype == object else a.astype(str).tolist()


class LCol:
    """One user column: decides (pass A) and applies (passes B, C) the logical -> physical mapping."""

    def __init__(self, name):
        self.name, self.kind, self.dtype, self.nullable = name, None, None, False
        self.unit, self.kmax, self.k_ok, self.first, self.uniq, self.n, self.param = 0, 0, True, [], None, 0, 0
        self.scale = None
        self.carry = None
        self.amax, self.is_perm, self.first_n = 0.0, False, 0

    # -- pass A
    def _prep(self, vals):
        a, valid = vt._split_nulls(vals)
        a = vt._typed(a)
        return a, valid

    def observe(self, vals):
        a, valid = self._prep(vals)
        if len(a) == 0:
            return
        if vt._is_text(a):
            kind, dt = vt.K_TEXT, None
            if self.uniq is None:
                self.uniq = set()
            self.uniq.update(_strings(a))                    # Python str order = code point order = UTF-8 byte order
            if len(self.uniq) > TEXT_LIMIT:
                raise LayoutError(f"{self.name}: more than {TEXT_LIMIT} distinct strings are not supported")
        elif a.dtype.kind == "M":
            unit = np.datetime_data(a.dtype)[0]
            if unit not in vt.UNITS:
                raise LayoutError(f"{self.name}: unsupported datetime unit {unit}")
            kind, dt, self.unit = vt.K_DATETIME, np.dtype("i8"), vt.UNITS.index(unit)
            valid = None
            if self.kind is None:
                self.unit0 = self.unit
        elif a.dtype == np.bool_:
            kind, dt = vt.K_BOOL, np.dtype("u1")
        elif a.dtype.kind in "iuf":
            kind, dt = vt.K_PLAIN, a.dtype
            if a.dtype == np.float64 and self.k_ok:
                sc = vt._try_scaled(a if valid is None else self._ffill_chunk(a, valid, peek=True))
                if sc is None:
                    self.k_ok = False
                else:
                    self.kmax = max(self.kmax, sc[0])
                fin = a[np.isfinite(a)]
                if len(fin):
                    self.amax = max(self.amax, float(np.abs(fin).max()))
                if self.first_n < 100_000:                           # copy: a view would keep the whole chunk alive
                    head = (a if valid is None else self._ffill_chunk(a, valid, peek=True))[:100_000 - self.first_n].copy()
                    self.first.append(head)
                    self.first_n += len(head)
        else:
            raise LayoutError(f"{self.name}: unsupported dtype {a.dtype}")
        if self.kind is None:
            self.kind, self.dtype = kind, dt
        elif (kind, dt) != (self.kind, self.dtype) or (kind == vt.K_DATETIME and self.unit != self.unit0):
            raise LayoutError(f"{self.name}: chunks have different types ({self.dtype} then {dt})")
        if valid is not None:
            self.nullable = True
        self.n += len(a)

    def finalize(self, level):
        """Decides scaled floats once all chunks were seen."""
        self.scale = None
        if self.k_ok and self.amax * 10.0 ** self.kmax >= 2.0 ** 52:
            self.k_ok = False                                # the common scale would overflow the exact range of a double
        if self.kind == vt.K_PLAIN and self.dtype == np.float64 and self.k_ok and self.first:
            a = np.concatenate(self.first)
            sc = vt._try_scaled(a)
            if sc is not None:
                k = self.kmax
                m = np.rint(a * 10.0 ** k).astype(np.int64)
                if vt._smaller(a, m, level):
                    self.scale = k
        if self.kind == vt.K_TEXT:
            self.table = sorted(self.uniq) if self.uniq else [""]
            self.uniq = None
            self.ids = {x: j for j, x in enumerate(self.table)}
        self.first = []

    # -- passes B and C
    def reset(self):
        self.carry = None

    def _ffill_chunk(self, a, valid, peek=False):
        carry = self.carry
        if not valid.any():
            out = np.full(len(a), carry if carry is not None else a[0], a.dtype)
        else:
            idx = np.where(valid, np.arange(len(a)), -1)
            np.maximum.accumulate(idx, out=idx)
            lead = idx < 0
            idx[lead] = 0
            out = a[idx]
            if lead.any():
                f = np.flatnonzero(valid)[0]
                out[lead] = carry if carry is not None else a[f]
            if not peek:
                self.carry = out[-1]
            return out
        if not peek:
            self.carry = out[-1]
        return out

    def physical(self, vals):
        """-> list of (physical name, array) for this chunk, hidden validity column first as write_table does."""
        a, valid = self._prep(vals)
        out = []
        if self.kind == vt.K_TEXT:
            n = len(self.table)
            data = np.fromiter(map(self.ids.__getitem__, _strings(a)), dtype="u1" if n <= 256 else "u2" if n <= 65536 else "u4", count=len(a))
        elif self.kind == vt.K_DATETIME:
            data, valid = a.astype("i8"), None
        elif self.kind == vt.K_BOOL:
            data = a.astype("u1")
        else:
            data = a
        if valid is None and self.nullable:
            valid = np.ones(len(a), bool)
        if valid is not None:
            data = self._ffill_chunk(data, valid)
        if self.scale is not None:
            m = np.rint(data * 10.0 ** self.scale).astype(np.int64)
            if not np.array_equal((m / 10.0 ** self.scale).view(np.uint64), data.view(np.uint64)):
                raise LayoutError(f"{self.name}: scaled float column is not exact")      # guard: never write wrong numbers
            data = m
        if valid is not None:
            out.append((vt.VALID + self.name, valid.astype("u1")))
        out.append((self.name, data))
        return out

    def ext(self):
        """(kind, param, count) of the extension record."""
        if self.is_perm:
            return vt.K_PERM, 0, 0
        if self.kind == vt.K_TEXT:
            return vt.K_TEXT, 0, len(self.table)
        if self.kind == vt.K_DATETIME:
            return vt.K_DATETIME, self.unit, 0
        if self.scale is not None:
            return vt.K_SCALED, self.scale, 0
        return self.kind, 0, 0


# ----------------------------------------------------------------------------- physical statistics (pass B)
class PCol:
    def __init__(self, name):
        self.name, self.dtype, self.n = name, None, 0
        self.uniq, self.dict_ok = None, True
        self.span, self.zmax, self.last = 0, 0, None
        self.samples, self.last_unit, self.unit_no, self.step = {}, None, 0, SAMPLE_STEP

    def observe(self, a):
        if self.dtype is None:
            self.dtype = a.dtype
        elif a.dtype != self.dtype:
            raise LayoutError(f"{self.name}: chunks have different types")
        if a.dtype.kind == "u" and a.dtype.itemsize == 8 and len(a) and int(a.max()) >= 2 ** 63:
            raise LayoutError(f"{self.name}: unsupported dtype {a.dtype}")
        isz = a.dtype.itemsize
        bv = UNIT // isz
        if a.dtype.kind in "iu":
            for s in range(0, len(a), bv):
                blk = a[s:s + bv]
                self.span = max(self.span, int(blk.max()) - int(blk.min()))
            d = np.diff(a.astype(np.int64), prepend=a[:1].astype(np.int64) if self.last is None else np.int64(self.last))
            self.zmax = max(self.zmax, int(((d << 1) ^ (d >> 63)).astype(np.uint64).max()))
            self.last = a[-1]
        if self.dict_ok:
            u = np.unique(a)
            self.uniq = u if self.uniq is None else np.unique(np.concatenate([self.uniq, u]))
            if len(self.uniq) > DICT_LIMIT:
                self.dict_ok, self.uniq = False, None
        for s in range(0, len(a), UNIT):                      # sample units (the final unit is kept until the end)
            unit = a[s:s + UNIT]
            if self.last_unit is not None:
                self._keep(self.unit_no - 1, self.last_unit)
            self.last_unit, self.unit_no = unit.copy(), self.unit_no + 1
        self.n += len(a)

    def _keep(self, u, unit):
        """Keeps unit u when it is a head unit or a multiple of the current step; the step doubles when too many are held."""
        if u >= SAMPLE_HEAD and u % self.step:
            return
        self.samples[u] = unit
        while sum(1 for k in self.samples if k >= SAMPLE_HEAD) > SAMPLE_MAX:
            self.step *= 2
            for k in [k for k in self.samples if k >= SAMPLE_HEAD and k % self.step]:
                del self.samples[k]

    def finish(self):
        if self.last_unit is not None:
            self.samples[self.unit_no - 1] = self.last_unit      # the last unit is always part of the sample
            self.last_unit = None
        self.sample = np.concatenate([self.samples[k] for k in sorted(self.samples)]) if self.samples else np.empty(0, self.dtype)
        self.samples = {}


# ----------------------------------------------------------------------------- encoding decisions
def _kinds(a, allow, bits, zb, zero, delta_ok=True):
    ab = ("bss" in allow, "delta" in allow, "bits" in allow)
    if zero:
        return [(core.P_PLAIN, False, 0)]
    ks = [(core.P_PLAIN, False, 0)]
    if a.dtype.itemsize >= 2:
        ks.append((core.P_PLAIN, True, 0))
    if ab[1] and delta_ok and a.dtype.kind in "iu":
        ks += [(core.P_DELTA, False, 0), (core.P_DELTA, True, 0)] if a.dtype.itemsize >= 2 else [(core.P_DELTA, False, 0)]
    if ab[2] and a.dtype.kind in "iu" and 0 < bits < 8 * a.dtype.itemsize:
        ks.append((core.P_BITS, False, bits))
    if ab[1] and ab[2] and delta_ok and a.dtype.kind in "iu" and a.dtype.itemsize >= 2 and zb is not None and zb <= 40:
        ks.append((core.P_DBITS, False, zb))
    return [c for c in ks if ab[0] or not c[1]]


def _pick(sample, kinds, level):
    best = None
    for cfg in kinds:
        enc = core.enc_blocks(sample, cfg[0], cfg[1], cfg[2], level)
        sz = core.size_of(enc)
        if best is None or sz < best[0]:
            best = (sz, cfg)
    return best


def decide(p, allow, level, zero):
    """-> dict describing how column `p` (a PCol) is stored."""
    a, n = p.sample, p.n
    scale = n / max(1, len(a))
    u = p.uniq if p.dict_ok else None
    zb = max(1, int(p.zmax).bit_length()) if p.dtype.kind in "iu" else None
    if u is not None and len(u) == 1:
        dcfg = _dict_cfg(u, allow, level, zero)
        return dict(mode="const", dcfg=dcfg, u=u, dn=1)
    bits_raw = max(1, int(p.span).bit_length()) if p.dtype.kind in "iu" else 0
    raw_sz, raw_cfg = _pick(a, _kinds(a, allow, bits_raw, zb, zero), level)
    best = dict(mode="raw", cfg=raw_cfg)
    if u is not None and len(u) <= n // 2:
        idw = 1 if len(u) <= 256 else 2 if len(u) <= 65536 else 4
        ids = np.searchsorted(u, a).astype(f"u{idw}")
        bits_ids = max(1, (len(u) - 1).bit_length())
        id_sz, id_cfg = _pick(ids, _kinds(ids, allow, bits_ids, None, zero, delta_ok=False), level)
        dcfg = _dict_cfg(u, allow, level, zero)
        denc = core.enc_blocks(u, dcfg[0], dcfg[1], dcfg[2], level)
        if id_sz * scale + core.size_of(denc) < raw_sz * scale:
            best = dict(mode="dict", cfg=id_cfg, dcfg=dcfg, u=u, dn=len(u), idw=idw)
    return best


def _dict_cfg(u, allow, level, zero):
    zb = None
    if u.dtype.kind in "iu":
        d = np.diff(u.astype(np.int64), prepend=u[:1].astype(np.int64))
        zb = max(1, int(((d << 1) ^ (d >> 63)).astype(np.uint64).max()).bit_length())
    return _pick(u, _kinds(u, allow, 0, zb, zero), level)[1]


def _encode_task(arr, cfg, level, u=None, idw=0):
    if u is not None:                                         # dictionary ids are computed here, in the worker thread
        arr = np.searchsorted(u, arr).astype(f"u{idw}")
    comps, zmin, zmax, _bv = core.enc_blocks(arr, cfg[0], cfg[1], cfg[2], level)
    return comps, zmin, zmax, [zlib.crc32(c) for c in comps]


# ----------------------------------------------------------------------------- the writer
def write_stream(source, path, level=None, profile="default", allow=("bss", "delta", "bits"), final_level=None, threads=None, spill_dir=None, perm_column=False, raw_text=False):
    """Writes the VCL9 file `path` from `source` (see module doc). Returns a summary dict."""
    zero = profile == "zero"
    lvl = None if zero else (core.LEVEL if level is None else level)
    store = lvl if final_level is None or lvl is None else final_level
    nthreads = threads or min(8, os.cpu_count() or 1)
    pool = ThreadPoolExecutor(nthreads)
    spill_path = f"{path}.spill{os.getpid()}"
    spill = None
    try:
        # -- pass A: logical decisions
        lcols = {}
        nrows = 0
        for ch in rechunk(source):
            for k, v in ch.items():
                if not isinstance(k, str) or not k or (k[0] == "\x00" and not (perm_column and k == vt.PERM)):
                    raise LayoutError(f"bad column name {k!r}")
                if k not in lcols:
                    lcols[k] = LCol(k)
                    lcols[k].is_perm = k == vt.PERM
                lcols[k].observe(v)
            nrows += len(next(iter(ch.values())))
        if not lcols or nrows == 0:
            raise LayoutError("empty table")
        for c in lcols.values():
            c.finalize(lvl if lvl is not None else core.LEVEL)
        # -- pass B: physical statistics and samples
        for c in lcols.values():
            c.reset()
        pcols, order = {}, []
        for ch in rechunk(source):
            work = []
            for k, v in ch.items():
                work.append(lcols[k].physical(v))
            flat = [pa for w in work for pa in w]
            for nm, _ in flat:
                if nm not in pcols:
                    pcols[nm] = PCol(nm)
                    order.append(nm)
            list(pool.map(lambda pa: pcols[pa[0]].observe(pa[1]), flat))
        for p in pcols.values():
            p.finish()
        # -- decisions
        dec = dict(zip(order, pool.map(lambda nm: decide(pcols[nm], allow, lvl, zero), order)))
        # -- pass C: encode chunk by chunk, spilling blocks to disk
        sdir = spill_dir or os.path.dirname(os.path.abspath(path))
        spill_path = os.path.join(sdir, os.path.basename(path) + f".spill{os.getpid()}")
        spill = open(spill_path, "wb")
        info = {nm: dict(extents=[], sizes=[], crcs=[], zmin=[], zmax=[]) for nm in order}
        for c in lcols.values():
            c.reset()
        for ch in rechunk(source):
            flat = [pa for k, v in ch.items() for pa in lcols[k].physical(v)]
            tasks = []
            for nm, arr in flat:
                d = dec[nm]
                if d["mode"] == "const":
                    continue
                if d["mode"] == "dict":
                    tasks.append((nm, pool.submit(_encode_task, arr, d["cfg"], store, d["u"], d["idw"])))
                else:
                    tasks.append((nm, pool.submit(_encode_task, arr, d["cfg"], store)))
            for nm, fut in tasks:
                comps, zmin, zmax, crcs = fut.result()
                st = info[nm]
                start = spill.tell()
                for c in comps:
                    spill.write(c)
                st["extents"].append((start, spill.tell() - start))
                st["sizes"] += [len(c) for c in comps]
                st["crcs"] += crcs
                st["zmin"] += zmin
                st["zmax"] += zmax
        spill.close()
        spill = open(spill_path, "rb")
        return _assemble(path, order, pcols, dec, info, lcols, store, nrows, spill, zero, allow, raw_text or zero)
    finally:
        pool.shutdown(wait=True)
        if spill is not None:
            spill.close()
        if os.path.exists(spill_path):
            os.remove(spill_path)


def _assemble(path, order, pcols, dec, info, lcols, store, nrows, spill, zero, allow, raw_text=False):
    names = order
    ncols = len(names)
    parts = []
    for nm in names:
        p, d, st = pcols[nm], dec[nm], info[nm]
        dt = core.DT_CODES[p.dtype.str.lstrip("<|=")]
        P = dict(dt=dt, dtype=p.dtype, dn=0, d=None, dcfg=(core.P_PLAIN, False, 0), l0=None)
        if d["mode"] == "const":
            dcomps, dzmin, dzmax, _ = core.enc_blocks(d["u"], d["dcfg"][0], d["dcfg"][1], d["dcfg"][2], store)
            P.update(enc=core.DICT | core.P_CONST, itemw=0, dcfg=d["dcfg"], dn=1, d=dict(comps=dcomps, zmin=dzmin, zmax=dzmax))
        elif d["mode"] == "dict":
            dcomps, dzmin, dzmax, _ = core.enc_blocks(d["u"], d["dcfg"][0], d["dcfg"][1], d["dcfg"][2], store)
            cfg = d["cfg"]
            P.update(enc=core.DICT | (core.BSS if cfg[1] else 0) | cfg[0], itemw=cfg[2] if cfg[0] in (core.P_BITS, core.P_DBITS) else d["idw"],
                     dcfg=d["dcfg"], dn=d["dn"], d=dict(comps=dcomps, zmin=dzmin, zmax=dzmax), l0=st)
        else:
            cfg = d["cfg"]
            P.update(enc=(core.BSS if cfg[1] else 0) | cfg[0], itemw=cfg[2] if cfg[0] in (core.P_BITS, core.P_DBITS) else p.dtype.itemsize, l0=st)
        parts.append(P)
    nlw = core.wcode(max(len(x.encode()) for x in names))
    coltab = b"".join((len(x.encode())).to_bytes(1 << nlw, "little") + bytes([parts[i]["dt"], 0]) + x.encode() for i, x in enumerate(names))
    cw = core.wcode(ncols)

    def vpb(P):
        if P["enc"] & core.DICT and P["enc"] & 15 != core.P_CONST:
            return core.BLOCK // core.Reader._idw(P["dn"])
        return core.BLOCK // P["dtype"].itemsize
    parttab = b"".join((1).to_bytes(1 << cw, "little") + i.to_bytes(1 << cw, "little")
                       + bytes([0, parts[i]["enc"], 255, 16 if (parts[i]["l0"] and len(parts[i]["l0"]["sizes"]) > 1) else 0, parts[i]["itemw"], 1, 0])
                       + struct.pack("<I", vpb(parts[i])) for i in range(ncols))
    body_head = (struct.pack("<QQ", ncols, nrows) + bytes([(nlw << 2) | 1, cw, 0]) + struct.pack("<III", len(coltab), len(parttab), 0)
                 + b"CTAB" + coltab + b"ctab" + b"PTAB" + parttab + b"ptab")
    hdr_len = 56 + len(body_head) + 32
    hdr_len += core.pad8(hdr_len)
    with open(path, "wb") as out:
        out.write(b"\0" * hdr_len)
        pos = hdr_len

        def pad():
            nonlocal pos
            k = core.pad8(pos)
            if k:
                out.write(b"\0" * k)
                pos += k

        def copy_extents(ext):
            nonlocal pos
            for off, ln in ext:
                spill.seek(off)
                left = ln
                while left:
                    b = spill.read(min(left, 1 << 22))
                    if not b:
                        raise LayoutError("spill file is short")
                    out.write(b)
                    left -= len(b)
                    pos += len(b)
        for p in parts:
            if p["d"]:
                pad()
                p["d_off"] = pos
                for c in p["d"]["comps"]:
                    out.write(c)
                    pos += len(c)
                p["d_len"] = pos - p["d_off"]
            if p["l0"]:
                pad()
                p["l0_off"] = pos
                copy_extents(p["l0"]["extents"])
                p["l0_len"] = pos - p["l0_off"]
        ext_recs, ext_list = bytearray(), []
        for i, nm in enumerate(names):
            lc = next((c for c in lcols.values() if c.name == nm), None)
            if lc is None:
                continue
            kind, param, count = lc.ext()
            vname = vt.VALID + nm if (vt.VALID + nm) in pcols else None
            blob, raw_len = b"", 0
            if kind == vt.K_TEXT:
                enc = [s.encode() for s in lc.table]
                offs = np.zeros(len(enc) + 1, "<u4")
                offs[1:] = np.cumsum([len(e) for e in enc], dtype=np.uint64)
                raw = offs.tobytes() + b"".join(enc)
                if raw_text:
                    blob, raw_len = raw, len(raw)
                else:
                    import zstandard as zs
                    c_ = zs.ZstdCompressor(level=core.LEVEL if store is None else store).compress(raw)
                    blob, raw_len = (c_ if len(c_) < len(raw) else raw), len(raw)
            if kind != vt.K_PLAIN or vname:
                ext_list.append((i, kind, 0, param, names.index(vname) if vname else core.NO_COL, count, blob, raw_len))
        for (ci, kind, fl_, param, vidx, cnt_, blob, raw_len) in ext_list:
            pad()
            boff = pos - hdr_len
            out.write(blob)
            pos += len(blob)
            ext_recs += core.EXT.pack(ci, kind, fl_, 0, param, vidx, cnt_, boff, len(blob), zlib.crc32(blob), raw_len)
        pad()
        data_end = pos
        master = _master(parts, ncols, hdr_len, ext_list and bytes(ext_recs), len(ext_list), spill)
        out.write(master)
        pos += len(master)
        pad()
        master_off = data_end
        file_size = pos + core.FOOT
        foot = (b"VCLF" + struct.pack("<HHQQQQQQ", 1, 0, file_size, hdr_len, hdr_len, data_end, master_off, len(master)) + struct.pack("<I", zlib.crc32(master)))
        foot += struct.pack("<I", zlib.crc32(foot)) + core.END_MAGIC
        out.write(foot)
        sha_body = body_head + hashlib.sha256(master).digest()
        sha_body += b"\0" * (hdr_len - 56 - len(sha_body))
        out.seek(0)
        out.write(core.MAGIC + bytes([0, 0x10, 0, 0]) + struct.pack("<QQ", file_size, hdr_len) + hashlib.sha256(sha_body).digest() + sha_body)
    return {"file": file_size, "header": hdr_len, "master": len(master), "rows": nrows, "columns": ncols}


def _master(parts, ncols, hdr_len, ext_recs, n_ext, spill):
    recs, arrays, longs = bytearray(), bytearray(), []
    for p in parts:
        st = p["l0"]
        nb = len(st["sizes"]) if st else 0
        nd = len(p["d"]["comps"]) if p["d"] else 0
        long_form = nb > 1 or nd > 1
        d_sizes = [len(c) for c in p["d"]["comps"]] if p["d"] else []
        d_crcs = [zlib.crc32(c) for c in p["d"]["comps"]] if p["d"] else []
        sizes_all = (st["sizes"] if st else []) + d_sizes
        sw = 2 if max(sizes_all + [0]) <= 65535 else 4
        flags = (1 if long_form else 0) | (2 if long_form and st else 0) | (4 if long_form and p["d"] else 0) | 16
        s_crc = st["crcs"][0] if (st and not long_form) else 0
        d_crc = d_crcs[0] if (p["d"] and not long_form) else 0
        denc_byte = (core.BSS if p["dcfg"][1] else 0) | p["dcfg"][0]
        recs += core.SHORT.pack(flags, p["dt"], p["itemw"], sw, ((p["l0_off"] - hdr_len) >> 3) if st else 0, p["l0_len"] if st else 0,
                                ((p["d_off"] - hdr_len) >> 3) if p["d"] else 0, p["d_len"] if p["d"] else 0, p["dn"], s_crc, d_crc, 0, denc_byte, p["dcfg"][2])
        recs += b"\0" * (core.SHORT_SZ - core.SHORT.size)
        if long_form:
            arr_off = len(arrays)
            fl = p["dtype"].kind == "f"
            raw_zone = st is not None and p["enc"] & core.DICT == 0

            def put(raw):
                arrays.extend(raw)
                arrays.extend(b"\0" * core.pad8(len(arrays)))
            if st:
                put(np.array(st["sizes"], dtype=f"<u{sw}").tobytes())
                put(np.array(st["crcs"], dtype="<u4").tobytes())
                zt = "<f8" if (fl and raw_zone) else "<i8"
                put(np.array(st["zmin"], dtype=zt).tobytes())
                put(np.array(st["zmax"], dtype=zt).tobytes())
            if p["d"]:
                put(np.array(d_sizes, dtype=f"<u{sw}").tobytes())
                put(np.array(d_crcs, dtype="<u4").tobytes())
                put(np.array(p["d"]["zmin"], dtype="<f8" if fl else "<i8").tobytes())
            longs.append((len(recs), arr_off))
            recs += core.LONG.pack(nb, arr_off, 0, 0, 0, 0, 0, 0, 0, 0, 0, nd)
    master = bytearray(b"MLKP" + struct.pack("<II", ncols, 0) + b"\0" * 4) + recs
    base = len(master)
    master += arrays
    for pos, arr_off in longs:
        o = 16 + pos
        sh = list(core.LONG.unpack_from(master, o))
        sh[1] = base + sh[1]
        core.LONG.pack_into(master, o, *sh)
    if n_ext:
        master += b"\0" * core.pad8(len(master))
        struct.pack_into("<I", master, 8, len(master))
        master += b"XTBL" + struct.pack("<I", n_ext) + ext_recs
    return bytes(master)
