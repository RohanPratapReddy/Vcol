"""
VCL9 table layer: logical columns on top of the numeric core in vcol9.py.

  text        sorted string table (extension blob) + integer ids          -> object array of str
  nulls       hidden u1 validity column  "\\x00valid:<name>"               -> numpy masked array / None in text
  datetime64  int64 in the column's unit (NaT is the int64 minimum)        -> datetime64[unit]
  scaled f8   int64 m with value == m / 10**k, only when bit-exact         -> float64
  bool        u1                                                           -> bool
  row order   optional clustering by one column; hidden u4 "\\x00perm"      -> every result is in original row numbers
"""

import numpy as np
import zstandard as zs

import vcol9 as core
from vcol9 import LayoutError

K_PLAIN, K_TEXT, K_DATETIME, K_SCALED, K_BOOL, K_PERM = 0, 1, 2, 3, 4, 5
UNITS = ["Y", "M", "W", "D", "h", "m", "s", "ms", "us", "ns"]
VALID, PERM = "\x00valid:", "\x00perm"
MAX_SCALE = 6


def _is_text(a):
    return a.dtype.kind in "US" or (a.dtype == object and any(isinstance(x, str) for x in a[:1000]))


def _split_nulls(vals):
    """-> (ndarray without Nones, valid mask or None)."""
    if isinstance(vals, np.ma.MaskedArray):
        valid = ~np.ma.getmaskarray(vals)
        return np.ma.getdata(vals), (valid if not valid.all() else None)
    a = np.asarray(vals, dtype=object) if isinstance(vals, (list, tuple)) else np.asarray(vals)
    if a.dtype == object:
        valid = np.array([x is not None for x in a], bool)
        if not valid.all():
            first = next((x for x in a if x is not None), None)
            fill = "" if isinstance(first, str) else (False if isinstance(first, (bool, np.bool_)) else 0)
            a = np.array([fill if x is None else x for x in a], dtype=object)
            return a, valid
    return a, None


def _typed(a):
    if a.dtype == object:
        if len(a) and all(isinstance(x, str) for x in a):
            return a
        try:
            return np.array(a.tolist())
        except Exception as e:
            raise LayoutError(f"unsupported object column: {e}")
    return a


def _ffill(a, valid):
    """Replace invalid slots with the previous valid value so deltas and zone maps stay small."""
    idx = np.where(valid, np.arange(len(a)), 0)
    np.maximum.accumulate(idx, out=idx)
    out = a[idx]
    if not valid[0]:
        first = np.flatnonzero(valid)
        out[:first[0] if len(first) else len(a)] = a[first[0]] if len(first) else a[0]
    return out


def _try_scaled(a):
    """Largest-benefit exact decimal scale for a float64 column, or None."""
    if a.dtype != np.float64 or not np.isfinite(a).all() or len(a) == 0:
        return None
    for k in range(MAX_SCALE + 1):
        m = np.rint(a * 10.0 ** k)
        if np.abs(m).max() >= 2.0 ** 52:
            return None
        mi = m.astype(np.int64)
        if np.array_equal((mi / 10.0 ** k).view(np.uint64), a.view(np.uint64)):
            return k, mi
    return None


def _smaller(a, b, level):
    n = min(len(a), 100_000)
    sa = core.size_of(core._best_stream(a[:n], core.kinds_for(a[:n], True, True, 0, False), level)[1])
    b = b[:n]
    bits = max(1, int(b.max() - b.min()).bit_length()) if b.dtype.kind in "iu" else 0
    sb = core.size_of(core._best_stream(b, core.kinds_for(b, True, True, bits, False), level)[1])
    return sb < sa


def write_table(columns, path, level=None, profile="default", allow=("bss", "delta", "bits"), final_level=None, cluster_by=None):
    """columns: dict name -> list / ndarray / masked array. Returns the core build summary."""
    lvl = core.LEVEL if level is None else level
    phys, ext, n = {}, [], None
    pending = []                                                       # (name, kind, param, text_blob, count, valid_name)
    for name, vals in columns.items():
        if not isinstance(name, str) or not name or name[0] == "\x00":
            raise LayoutError(f"bad column name {name!r}")
        a, valid = _split_nulls(vals)
        a = _typed(a)
        if n is None:
            n = len(a)
        elif len(a) != n:
            raise LayoutError(f"column {name!r} has {len(a)} rows, expected {n}")
        kind, param, blob, count = K_PLAIN, 0, None, 0
        if _is_text(a):
            strs = a.astype(str) if a.dtype.kind in "US" else np.array([str(x) for x in a], dtype=object)
            uniq = np.array(sorted(set(strs.tolist() if hasattr(strs, "tolist") else strs), key=lambda x: x.encode()), dtype=object)
            pos = {u: i for i, u in enumerate(uniq)}
            ids = np.fromiter((pos[x] for x in strs), dtype=np.int64, count=n)
            enc = [u.encode() for u in uniq]
            offs = np.zeros(len(enc) + 1, "<u4")
            offs[1:] = np.cumsum([len(e) for e in enc], dtype=np.uint64)
            raw = offs.tobytes() + b"".join(enc)
            c = zs.ZstdCompressor(level=lvl).compress(raw)
            blob = c if len(c) < len(raw) else raw
            kind, count, param = K_TEXT, len(uniq), len(raw)
            data = ids.astype("u1" if len(uniq) <= 256 else "u2" if len(uniq) <= 65536 else "u4")
        elif a.dtype.kind == "M":
            unit = np.datetime_data(a.dtype)[0]
            if unit not in UNITS:
                raise LayoutError(f"{name}: unsupported datetime unit {unit}")
            kind, param, data = K_DATETIME, UNITS.index(unit), a.astype("i8")
            valid = None
        elif a.dtype == np.bool_:
            kind, data = K_BOOL, a.astype("u1")
        else:
            data = a
            if a.dtype == np.float64:
                sc = _try_scaled(a if valid is None else _ffill(a, valid))
                if sc and _smaller(a, sc[1], lvl):
                    kind, param, data = K_SCALED, sc[0], sc[1]
            if kind == K_PLAIN and data.dtype.kind not in "iuf":
                raise LayoutError(f"{name}: unsupported dtype {a.dtype}")
        if valid is not None:
            data = _ffill(data, valid)
            phys[VALID + name] = valid.astype("u1")
        phys[name] = data
        pending.append((name, kind, param, blob, count, VALID + name if valid is not None else None, len(raw) if kind == K_TEXT else 0))
    n = n or 0
    if cluster_by is not None:
        if cluster_by not in phys:
            raise LayoutError(f"cluster_by column {cluster_by!r} not found")
        if n >= 2 ** 32:
            raise LayoutError("too many rows to cluster")
        order = np.argsort(phys[cluster_by], kind="stable")
        phys = {k: v[order] for k, v in phys.items()}
        phys[PERM] = order.astype("u4")
    names = list(phys)
    idx = {k: i for i, k in enumerate(names)}
    for name, kind, param, blob, count, vname, raw_len in pending:
        if kind != K_PLAIN or vname:
            ext.append((idx[name], kind, 0, param if kind != K_TEXT else 0, idx[vname] if vname else core.NO_COL, count,
                        blob if blob is not None else b"", raw_len))
    if PERM in phys:
        ext.append((idx[PERM], K_PERM, 0, 0, core.NO_COL, 0, b"", 0))
    # a blob-less record needs len == raw so Reader.blob() treats it as stored raw
    ext = [(c, k, f, p, v, cnt, b, (r if k == K_TEXT else 0)) for (c, k, f, p, v, cnt, b, r) in ext]
    return core.build(phys, path, level=level, profile=profile, allow=allow, final_level=final_level, ext=ext)


class Table:
    def __init__(self, path, crc=True, backend="auto"):
        """backend: "c" (C reader, parallel decode), "python" (reference reader), "auto" (C when it can be loaded)."""
        self.r = None
        if backend in ("auto", "c"):
            try:
                import vcol9_fast
                self.r = vcol9_fast.CoreC(path, crc=crc)
            except vcol9_fast.Unavailable:
                if backend == "c":
                    raise
            except vcol9_fast.LayoutError as e:
                raise LayoutError(str(e))
        if self.r is None:
            self.r = core.Reader(path, crc=crc)
        try:
            self._init()
        except Exception:
            self.r.close()
            raise

    def _init(self):
        r = self.r
        self.nrows = r.nrows
        self.names = [x for x in r.names if x[0] != "\x00"]
        self.perm_col = None
        self._strs, self._perm, self._inv = {}, None, None
        for ci, e in r.ext.items():
            k = e["kind"]
            if k not in (K_TEXT, K_DATETIME, K_SCALED, K_BOOL, K_PERM, K_PLAIN):
                raise LayoutError("unknown column kind")
            if k == K_PERM:
                if r.names[ci] != PERM or r.parts[ci].dtype != np.dtype("u4") or r.parts[ci].pack == core.P_CONST and self.nrows > 1:
                    raise LayoutError("bad row permutation column")
                self.perm_col = ci
            if k == K_DATETIME and (not 0 <= e["param"] < len(UNITS) or r.parts[ci].dtype != np.dtype("i8")):
                raise LayoutError("bad datetime column")
            if k == K_SCALED and (not 0 <= e["param"] <= MAX_SCALE or r.parts[ci].dtype != np.dtype("i8")):
                raise LayoutError("bad scaled column")
            if k == K_TEXT and r.parts[ci].dtype.kind != "u":
                raise LayoutError("bad text column")
            v = e["valid"]
            if v != core.NO_COL and (r.names[v] != VALID + r.names[ci] or r.parts[v].dtype != np.dtype("u1")):
                raise LayoutError("bad validity column")

    def close(self):
        self.r.close()

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()

    def _rec(self, name):
        if name not in self.r.idx or name[0] == "\x00":
            raise KeyError(name)
        i = self.r.idx[name]
        return i, self.r.ext.get(i, dict(kind=K_PLAIN, param=0, valid=core.NO_COL))

    def strings(self, i):
        if i not in self._strs:
            e = self.r.ext[i]
            raw = self.r.text_blob(i) if hasattr(self.r, "text_blob") else self.r.blob(e)
            cnt = e["count"]
            if len(raw) < 4 * (cnt + 1):
                raise LayoutError("string table too short")
            offs = np.frombuffer(raw, "<u4", cnt + 1)
            body = raw[4 * (cnt + 1):]
            if offs[0] != 0 or int(offs[-1]) != len(body) or (np.diff(offs.astype(np.int64)) < 0).any():
                raise LayoutError("bad string offsets")
            try:
                items = [body[offs[j]:offs[j + 1]].decode() for j in range(cnt)]
            except UnicodeDecodeError:
                raise LayoutError("string table is not UTF-8")
            self._strs[i] = (np.array(items + [None], dtype=object)[:cnt], [x.encode() for x in items])
        return self._strs[i]

    def _decode(self, i, e, data, valid):
        k = e["kind"]
        if k == K_TEXT:
            strs, _ = self.strings(i)
            if len(data) and int(data.max()) >= len(strs):
                raise LayoutError("text id out of range")
            out = strs[data.astype(np.int64)] if len(strs) else np.array([None] * len(data), dtype=object)
            if valid is not None:
                out = out.copy()
                out[~valid] = None
            return out
        if k == K_DATETIME:
            return data.view(f"M8[{UNITS[e['param']]}]")
        if k == K_SCALED:
            out = data / 10.0 ** e["param"]
        elif k == K_BOOL:
            out = data.astype(bool)
        else:
            out = data
        return np.ma.MaskedArray(out, mask=~valid) if valid is not None else out

    def _valid(self, e, rows=None):
        v = e["valid"]
        if v == core.NO_COL:
            return None
        arr = self.r.column(self.r.names[v]) if rows is None else self.r.take(self.r.names[v], rows)
        return arr.astype(bool)

    def perm(self):
        if self._perm is None and self.perm_col is not None:
            p = self.r.column(PERM).astype(np.int64)
            if len(p) and (p.min() < 0 or p.max() >= self.nrows or len(np.unique(p)) != len(p)):
                raise LayoutError("row permutation is not a bijection")
            self._perm = p
        return self._perm

    def _inverse(self):
        if self._inv is None:
            p = self.perm()
            self._inv = np.empty_like(p)
            self._inv[p] = np.arange(len(p))
        return self._inv

    def column(self, name):
        i, e = self._rec(name)
        data, valid = self.r.column(name), self._valid(e)
        p = self.perm()
        if p is not None:
            o = np.empty_like(data)
            o[p] = data
            data = o
            if valid is not None:
                o2 = np.empty_like(valid)
                o2[p] = valid
                valid = o2
        return self._decode(i, e, data, valid)

    def read_all(self, names=None, threads=0):
        """Logical columns as {name: array}; the C backend decodes all physical columns in parallel."""
        names = list(names or self.names)
        need = []
        for n in names:
            i, e = self._rec(n)
            need.append(n)
            if e["valid"] != core.NO_COL:
                need.append(self.r.names[e["valid"]])
        if self.perm_col is not None:
            need.append(PERM)
        need = list(dict.fromkeys(need))
        phys = self.r.columns(need, threads) if hasattr(self.r, "columns") else {k: self.r.column(k) for k in need}
        p = None
        if self.perm_col is not None:
            p = phys[PERM].astype(np.int64)
            if len(np.unique(p)) != len(p) or p.max() >= self.nrows:
                raise LayoutError("row permutation is not a bijection")
            self._perm = p
        out = {}
        for n in names:
            i, e = self._rec(n)
            data = phys[n]
            valid = phys[self.r.names[e["valid"]]].astype(bool) if e["valid"] != core.NO_COL else None
            if p is not None:
                o = np.empty_like(data)
                o[p] = data
                data = o
                if valid is not None:
                    o2 = np.empty_like(valid)
                    o2[p] = valid
                    valid = o2
            out[n] = self._decode(i, e, data, valid)
        return out

    def take(self, name, rows):
        """Values at ORIGINAL row numbers."""
        i, e = self._rec(name)
        rows = np.asarray(rows, dtype=np.int64)
        if len(rows) and (rows.min() < 0 or rows.max() >= self.nrows):
            raise IndexError("row out of range")
        ph = self._inverse()[rows] if self.perm_col is not None else rows
        return self._decode(i, e, self.r.take(name, ph), self._valid(e, ph))

    def _translate(self, name, v):
        """-> dict of physical predicates, or None when nothing can match."""
        i, e = self._rec(name)
        k, vi = e["kind"], e["valid"]
        out = {}
        if v is None:
            if k == K_DATETIME:
                return {name: int(np.iinfo(np.int64).min)}
            return {self.r.names[vi]: 0} if vi != core.NO_COL else None
        if vi != core.NO_COL:
            out[self.r.names[vi]] = 1
        if k == K_TEXT:
            if not isinstance(v, str):
                return None
            _, enc = self.strings(i)
            b = v.encode()
            lo, hi = 0, len(enc)
            while lo < hi:
                mid = (lo + hi) // 2
                if enc[mid] < b:
                    lo = mid + 1
                else:
                    hi = mid
            if lo >= len(enc) or enc[lo] != b:
                return None
            out[name] = lo
        elif k == K_DATETIME:
            t = np.datetime64(v, UNITS[e["param"]])
            if np.isnat(t):
                return {name: int(np.iinfo(np.int64).min)}
            out[name] = int(t.astype("i8"))
        elif k == K_SCALED:
            m = float(np.rint(float(v) * 10.0 ** e["param"]))
            if not np.isfinite(m) or abs(m) >= 2.0 ** 62 or np.float64(m / 10.0 ** e["param"]) != np.float64(v):
                return None
            out[name] = int(m)
        elif k == K_BOOL:
            if not isinstance(v, (bool, np.bool_, int)) or v not in (0, 1):
                return None
            out[name] = int(v)
        else:
            out[name] = v
        return out

    def fetch(self, preds):
        """Rows (original numbers, ascending) where every column equals its value; None matches nulls."""
        phys = {}
        for name, v in preds.items():
            t = self._translate(name, v)
            if t is None:
                return np.empty(0, np.int64)
            for k, x in t.items():
                if k in phys and phys[k] != x:
                    return np.empty(0, np.int64)
                phys[k] = x
        rows = self.r.fetch(phys)
        if self.perm_col is not None and len(rows):
            rows = np.sort(self.r.take(PERM, rows).astype(np.int64))
        return rows

    def verify(self):
        self.r.verify()
        self.perm()
        for i, e in self.r.ext.items():
            if e["kind"] == K_TEXT:
                self.strings(i)
                ids = self.r.column(self.r.names[i])
                if len(ids) and int(ids.max()) >= e["count"]:
                    raise LayoutError("text id out of range")
            if e["valid"] != core.NO_COL and self.r.column(self.r.names[e["valid"]]).max(initial=0) > 1:
                raise LayoutError("validity values must be 0 or 1")
        return True
