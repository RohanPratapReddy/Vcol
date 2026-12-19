"""A second reader of version 4 files, written in pure Python from SPEC.md (no code shared with native/vcol9v4.c).

It reads profile 0 and 1 files: scalar columns, label columns and array columns (fixed or varying shape). File, document, blob and codec
columns need profile 2, which only the C reader has.

    with v4py.File(path) as f:
        f.names, f.nrows, f.read("emb", 10, 5), f.valid("emb"), f.verify()

The scalar streams are those of version 3, so they are handed to the pure Python version 3 reader as a version 3 image in a temporary file.
"""
import builtins
import decimal
import hashlib
import os
import struct
import tempfile
import zlib

import numpy as np
import zstandard

_FOOT, _TABLES, _BLK, _DEC = 72, 211, 65536, 0xC0004000
_MAX_HDR, _MAX_META, _MAX_NAME, _LIMIT = 64 << 20, 256 << 20, 65535, 1 << 32
_DTYPES = {0x40: "i1", 0x41: "<i2", 0x42: "<i4", 0x43: "<i8", 0x50: "u1", 0x51: "<u2", 0x52: "<u4", 0x53: "<u8", 0x61: "<f2", 0x62: "<f4", 0x63: "<f8"}
_NAMES = {0x40: "i1", 0x41: "i2", 0x42: "i4", 0x43: "i8", 0x50: "u1", 0x51: "u2", 0x52: "u4", 0x53: "u8", 0x61: "f2", 0x62: "f4", 0x63: "f8", 0x30: "bool",
          0x70: "char", 0x71: "char", 0x72: "char", 0x90: "string", 0xE1: "image", 0xE2: "video", 0xE3: "audio", 0xE4: "vector", 0xE5: "matrix",
          0xE6: "tensor", 0xE7: "av", 0xE8: "nominal", 0xE9: "ordinal", 0xEA: "json", 0xEB: "yaml", 0xEC: "table"}
_ARRAYS = {0xE1: (2, 3), 0xE2: (4,), 0xE3: (1, 2), 0xE4: (1,), 0xE5: (2,), 0xE6: tuple(range(1, 9))}
_UNITS = ("Y", "M", "W", "D", "h", "m", "s", "ms", "us", "ns")


class FormatError(ValueError):
    pass


def _need(ok, what):
    if not ok:
        raise FormatError(what)


def _u(b, at, n):
    _need(0 <= at and at + n <= len(b), "truncated structure")
    return int.from_bytes(b[at:at + n], "little")


def _up(x, a):
    return (x + a - 1) // a * a


def _zstd(data, size):
    """one zstd frame that decodes to exactly `size` bytes."""
    try:
        _need(zstandard.frame_content_size(data) in (size, -1), "bad compressed block")
        out = zstandard.ZstdDecompressor().decompress(data, max_output_size=size or 1)
    except zstandard.ZstdError:
        raise FormatError("bad compressed block") from None
    _need(len(out) == size, "bad compressed block")
    return out


def _widen(v, w):
    """the stored (widened) dtype code -> code."""
    if w == 1:
        return v
    if w == 2:
        _need(v & 0x0FF0 == 0, "bad dtype code")
        return (v >> 12) << 4 | v & 15
    _need(v >> 32 == 0, "bad dtype code")
    if _DEC <= v <= _DEC + 18:
        return v
    _need(v & 0x0FFFFFF0 == 0, "bad dtype code")
    return (v >> 28) << 4 | v & 15


class _Column:
    valid_col = -1
    is_validity = False
    v3 = -1
    recipe = labels = None
    records = ()


class File:
    def __init__(self, path, profile=1):
        _need(profile in (0, 1), "the Python reader has profiles 0 and 1")
        self.profile = profile
        self._f = builtins.open(path, "rb")
        self._cache, self._valid, self._v3, self._tmp = {}, {}, None, None
        try:
            self._open()
        except BaseException:
            self.close()
            raise

    def close(self):
        if self._v3 is not None:
            self._v3.close()
            self._v3 = None
        if self._tmp is not None:
            self._tmp.cleanup()
            self._tmp = None
        self._f.close()

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()

    def _read(self, off, n):
        self._f.seek(off)
        b = self._f.read(n)
        _need(len(b) == n, "truncated file")
        return b

    def _region(self, off, n):
        """a data region, checked against its SHA-256."""
        if off not in self._cache:
            _need(off in self._regions and self._regions[off][0] == n, "a region is not in the digest table")
            b = self._read(off, n)
            _need(hashlib.sha256(b).digest() == self._regions[off][1], "data digest mismatch")
            self._cache[off] = b
        _need(len(self._cache[off]) == n, "a region is not in the digest table")
        return self._cache[off]

    # ------------------------------------------------------------------------------------------------------------ open

    def _open(self):
        size = os.fstat(self._f.fileno()).st_size
        _need(size >= _TABLES + 8 + 32 + _FOOT, "truncated file")
        ft = self._read(size - _FOOT, _FOOT)
        _need(ft[64:] == b"FLCVFCLV" and ft[:4] == b"VCLF", "bad footer")
        _need(zlib.crc32(ft[:60]) == _u(ft, 60, 4), "footer CRC mismatch")
        _need(_u(ft, 4, 2) == 4 and _u(ft, 6, 2) == 0, "not a version 4 file")
        fsize, hlen, dstart, dend, moff, mlen = (_u(ft, 8 + 8 * k, 8) for k in range(6))
        _need(fsize == size and hlen % 8 == 0 and _TABLES + 40 <= hlen <= _MAX_HDR and dstart % 8 == 0 and hlen <= dstart <= dend and
              dstart - hlen <= _MAX_META and moff == dend and moff % 8 == 0 and 16 <= mlen <= _MAX_META and mlen % 8 == 0 and
              moff <= size - _FOOT and mlen == size - _FOOT - moff, "bad extents")
        head, master = self._read(0, dstart), self._read(moff, mlen)
        self._dstart, self._dend, self._master = dstart, dend, master
        _need(zlib.crc32(master) == _u(ft, 56, 4), "master CRC mismatch")
        _need(head[:8] == b"VCL9\x00\x40\x00\x00", "bad magic or header flags")
        _need(_u(head, 8, 8) == size and _u(head, 16, 8) == hlen, "header disagrees with footer")
        _need(hashlib.sha256(head[56:hlen]).digest() == head[24:56], "header checksum mismatch")
        nc, nrows = _u(head, 56, 8), _u(head, 64, 8)
        _need(1 <= nc <= 1 << 20 and 1 <= nrows < 1 << 32, "empty or too large table")
        self.nrows = nrows
        magic = head[72]
        _need(magic & 3 == 2, "bad column magic")
        iw, nlw, dw = (1 << ((magic >> s) & 3) for s in (2, 4, 6))
        _need(head[73] <= 3 and head[74] <= 3, "bad header")
        cw, self.mode = 1 << head[73], head[74]
        csz, psz = _u(head, 75, 4), _u(head, 79, 4)
        _need(_u(head, 83, 4) == 0 and head[88] == 0x5C, "bad header")
        self._spec = head[87:123]
        coded_off, coded_len, cbdir, cbn, cbcrc, n_e, cflags = struct.unpack_from("<QQQIIII", head, 123)
        _need(not (cbn or cbcrc or cflags) and cbdir == coded_off, "codebooks are not supported")
        meta_off, meta_len = _u(head, 163, 8), _u(head, 171, 8)
        _need(meta_off == hlen and meta_len % 8 == 0 and meta_len == dstart - hlen and meta_len >= 16 + 5 * 32, "bad metadata extents")
        meta = head[hlen:dstart]
        _need(hashlib.sha256(meta).digest() == head[179:211], "metadata checksum mismatch")
        _need(csz == nc * (iw + nlw + dw) and psz == nc * (2 * cw + 11), "bad table sizes")
        q = _TABLES
        _need(q + 8 + csz + 8 + psz + 32 <= hlen, "header too short")
        _need(head[q:q + 4] == b"CTB4" and head[q + 4 + csz:q + 8 + csz] == b"ctb4", "bad column table markers")
        ctab = head[q + 4:q + 4 + csz]
        q += 8 + csz
        _need(head[q:q + 4] == b"PTAB" and head[q + 4 + psz:q + 8 + psz] == b"ptab", "bad partition table markers")
        ptab = head[q + 4:q + 4 + psz]
        q += 8 + psz
        _need(hashlib.sha256(master).digest() == head[q:q + 32], "master checksum mismatch")
        _need(not any(head[q + 32:hlen]), "non-zero header padding")

        # metadata: five parts
        _need(meta[:4] == b"META" and _u(meta, 4, 2) == 1 and _u(meta, 6, 2) == 5 and _u(meta, 12, 4) == 0, "bad metadata header")
        _need(zlib.crc32(meta[:8] + b"\0\0\0\0" + meta[12:]) == _u(meta, 8, 4), "metadata CRC mismatch")
        parts, pos = [], 16 + 5 * 32
        for k in range(5):
            kind, zero, off, n, zero2 = struct.unpack_from("<IIQQQ", meta, 16 + 32 * k)
            _need(kind == k + 1 and not zero and not zero2 and off == pos and off + n <= meta_len, "bad metadata directory")
            parts.append(meta[off:off + n])
            pos = _up(off + n, 8)
            _need(pos <= meta_len and not any(meta[off + n:pos]), "non-zero metadata padding")
        _need(not any(meta[pos:]), "non-zero metadata padding")
        names, cmeta, rmeta, xtbl, digests = parts

        _need(len(cmeta) == 64 * nc, "bad column metadata size")
        cols = self._cols = [_Column() for _ in range(nc)]
        _need(names[:4] == b"CNM4" and names[-4:] == b"cnm4" and len(names) >= 8, "bad names table markers")
        o, seen, e = 4, set(), iw + nlw + dw
        for i, c in enumerate(cols):
            ident, ln = _u(ctab, i * e, iw), _u(ctab, i * e + iw, nlw)
            c.dtype = _widen(_u(ctab, i * e + iw + nlw, dw), dw)
            _need(ident == i and 1 <= ln <= _MAX_NAME and (c.dtype in _NAMES or _DEC <= c.dtype <= _DEC + 18), "bad column entry")
            _need(o + iw + ln <= len(names) - 4 and _u(names, o, iw) == i, "bad names table")
            c.raw_name = names[o + iw:o + iw + ln]
            o += iw + ln
            try:
                c.name = c.raw_name.decode("utf-8")
            except UnicodeDecodeError:
                raise FormatError("column name is not UTF-8") from None
            _need(c.name not in seen, "duplicate column name")
            seen.add(c.name)
        _need(o == len(names) - 4, "names table size mismatch")

        for i, c in enumerate(cols):
            p = i * (2 * cw + 11)
            _need(_u(ptab, p, cw) == 1 and _u(ptab, p + cw, cw) == i, "bad partition entry")
            c.pkind, c.enc, c.codec, c.blkflag, c.itemw, c.levels, c.lw = ptab[p + 2 * cw:p + 2 * cw + 7]
            c.vpb = _u(ptab, p + 2 * cw + 7, 4)
            _need(c.pkind <= 1, "unsupported partition kind")

        for i, c in enumerate(cols):
            ident, c.md_flags, n, c.md_nulls, c.md_blocks, c.md_raw, c.md_first, c.md_ext, vc, unused, phys = struct.unpack_from("<IIQQQQIIIIQ", cmeta, 64 * i)
            _need(ident == i and n == nrows and unused == 0xFFFFFFFF and phys >> 16 == 0, "bad column metadata row")
            if vc != 0xFFFFFFFF:
                _need(vc < nc and vc != i, "bad validity column")
                c.valid_col = vc
            c.phys, c.scale = phys & 255, phys >> 8
            _need(c.md_nulls <= nrows and not (c.md_nulls and c.valid_col < 0 and c.dtype != 0x43), "bad null count")
            _need(c.md_flags == (1 if c.valid_col >= 0 else 0) | (8 if 0xE0 <= c.dtype <= 0xEF else 0) | (16 if c.pkind else 0), "bad column flags")
        _need(all(c.pkind == 0 for c in cols), "this file has file or codec columns: it needs profile 2")

        # row metadata
        groups = (nrows + 65535) // 65536
        _need(len(rmeta) >= 24 and _u(rmeta, 0, 8) == nrows and _u(rmeta, 8, 4) == 65536 and _u(rmeta, 12, 4) == groups, "bad row metadata")
        perm, ncl = _u(rmeta, 16, 4), _u(rmeta, 20, 4)
        _need(ncl <= 1 and len(rmeta) == 24 + 8 * ncl + 16 * groups, "bad row metadata")
        self.cluster_by, self._perm = None, None
        if ncl:
            cc = _u(rmeta, 24, 4)
            _need(cc < nc and perm < nc and _u(rmeta, 28, 4) == 0 and cols[perm].raw_name == b"\0perm" and cols[perm].dtype == 0x52, "bad clustering columns")
            self.cluster_by, self._perm = cols[cc].name, cols[perm]
        else:
            _need(perm == 0xFFFFFFFF, "bad row metadata")
        for g in range(groups):
            start, n, zero = struct.unpack_from("<QII", rmeta, 24 + 8 * ncl + 16 * g)
            _need(start == g * 65536 and n == min(65536, nrows - start) and zero == 0, "bad row group")

        # digest table
        _need(len(digests) % 48 == 0, "bad digest table")
        self._regions, pos = {}, dstart
        for at in range(0, len(digests), 48):
            off, n = _u(digests, at, 8), _u(digests, at + 8, 8)
            _need(off >= pos and n and off + n <= dend, "bad digest region")
            self._regions[off] = (n, digests[at + 16:at + 48])
            pos = off + n

        # extension records
        _need(xtbl[:4] == b"XTBL" and len(xtbl) == 8 + 48 * _u(xtbl, 4, 4), "bad extension section")
        records = [xtbl[at:at + 48] for at in range(8, len(xtbl), 48)]
        _need(len(records) <= 8 * nc, "too many extension records")
        last = 0
        for k, r in enumerate(records):
            ci, vi, off, n = _u(r, 0, 4), _u(r, 12, 4), _u(r, 20, 8), _u(r, 28, 8)
            _need(last <= ci < nc and (vi == 0xFFFFFFFF or vi < nc and vi != ci) and off % 8 == 0 and off + n <= dend - dstart, "bad extension record")
            last = ci
            c = cols[ci]
            if not c.records:
                c.records, c.first = [], k
            c.records.append(r)
            _need(not n or dstart + off in self._regions and self._regions[dstart + off][0] == n, "a region is not in the digest table")
            if r[4] in (12, 19):
                blob = self._region(dstart + off, n)
                _need(zlib.crc32(blob) == _u(r, 36, 4) and _u(r, 40, 4) == n and not any(r[5:8]) and not _u(r, 44, 4), "bad record")
                if r[4] == 12:
                    _need(c.recipe is None and c.dtype in _ARRAYS, "this file has file, document or blob columns: it needs profile 2")
                    _need((-1 if vi == 0xFFFFFFFF else vi) == c.valid_col, "validity columns disagree")
                    c.recipe = blob
                else:
                    _need(c.labels is None and c.dtype in (0xE8, 0xE9) and vi == 0xFFFFFFFF, "unexpected label table")
                    c.labels = self._labels(c, r, blob)
        for c in cols:
            _need(c.md_ext == len(c.records) and c.md_first == (c.first if c.records else 0), "column metadata disagrees with the extension section")
            if c.dtype in (0xE8, 0xE9):
                _need(c.labels is not None, "a label column has no label table")
            elif c.dtype >= 0xE0 and c.dtype <= 0xEF:
                _need(c.dtype in _ARRAYS, "this file has blob columns: it needs profile 2")
                _need(c.recipe is not None, "an array column has no recipe")

        # array recipes and their validity columns
        for c in cols:
            if c.recipe is not None:
                self._parse_recipe(c)
                if c.valid_col >= 0:
                    h = cols[c.valid_col]
                    _need(not h.is_validity and h.dtype == 0x50 and h.recipe is None and h.valid_col < 0 and h.raw_name == b"\0valid:" + c.raw_name, "bad validity column")
                    h.is_validity, h.elem, h.width, h.total = True, 0x50, 1, nrows

        # master records and arrays
        _need(master[:4] == b"MLKP" and _u(master, 4, 4) == nc and not any(master[8:16]), "bad master header")
        at = 16
        for c in cols:
            _need(at + 40 <= mlen, "master records overrun the table")
            n = 80 if master[at] & 1 else 40
            _need(at + n <= mlen, "master records overrun the table")
            c.rec = master[at:at + n]
            _need(c.rec[1] == (c.dtype if c.dtype <= 0xFF else 0xFF), "master record disagrees with the column table")
            at += n
        for c in cols:
            r = c.rec
            if not r[0] & 1:
                continue
            nb, aoff, nd, sw = _u(r, 40, 4), _u(r, 44, 4), _u(r, 76, 4), r[3]
            d = bool(c.enc & 0x20)
            _need(sw in (2, 4) and 1 <= nb <= mlen and nd <= mlen and (d or not nd) and aoff == at, "bad stream arrays")
            at += _up(sw * nb, 8) + _up(4 * nb, 8) + 16 * nb + (_up(sw * nd, 8) + _up(4 * nd, 8) + 8 * nd if d else 0)
            _need(at <= mlen, "bad stream arrays")
            if not c.is_validity and c.recipe is None:
                _need(c.md_blocks == nb, "column metadata disagrees with the master")
        _need(at == mlen, "master has unexplained bytes")
        for c in cols:
            if c.recipe is not None or c.is_validity:
                self._parse_stream(c)

        # which columns are in the version 3 image; content byte
        n3 = 0
        for c in cols:
            if c.recipe is None and not c.is_validity:
                c.v3 = n3
                n3 += 1
        self._by_name = {c.name: c for c in cols if c.raw_name[:1] != b"\0"}
        self.names = list(self._by_name)
        _need(sum(0xE0 <= c.dtype <= 0xEF for c in cols) == n_e, "coded column count does not match")
        _need(self.mode == 0 and not any(c.dtype in (0xEA, 0xEB) for c in cols), "content mode does not match the columns")
        _need(bool(self._spec[2] & 1) == any(c.raw_name.startswith(b"\0valid:") for c in cols), "special-values table does not match the columns")
        if n_e:
            _need(coded_off % 64 == 0 and dstart <= coded_off and coded_off + coded_len <= dend, "bad coded region")
        else:
            _need(coded_off == 0 and coded_len == 0, "bad coded region")
        self._xtbl = records
        if n3 and self.profile == 0:
            self._scalars()

    def _labels(self, c, rec, b):
        _need(len(b) >= 12 and b[:4] == b"CLB4" and b[-4:] == b"clb4" and b[4] in (1, 2) and b[5] in (1, 2, 4) and b[6:8] == b"\0\0", "bad label table")
        lw, nlw, at, out, top = b[4], b[5], 8, {}, -1
        while at < len(b) - 4:
            label, n = _u(b, at, lw), _u(b, at + lw, nlw)
            at += lw + nlw
            _need(label > top and n and at + n <= len(b) - 4, "bad label table")
            top = label
            try:
                out[label] = b[at:at + n].decode("utf-8")
            except UnicodeDecodeError:
                raise FormatError("a label name is not UTF-8") from None
            at += n
        _need(out and len(set(out.values())) == len(out), "bad label table")
        _need(len(out) == _u(rec, 16, 4) and _u(rec, 8, 4) == lw | nlw << 8 | 1 << 16 and c.phys == (5 if lw == 1 else 6), "label record does not match its table")
        return out

    def _parse_recipe(self, c):
        b = c.recipe
        _need(len(b) >= 144 and _u(b, 0, 2) == 1 and b[2] == c.dtype & 15 and not any(b[5:8]), "bad recipe")
        _need(b[129] == 4, "this file has codec or file columns: it needs profile 2")
        c.rank, fixed, c.elem = b[3], b[4], _u(b, 8, 8)
        _need(fixed <= 1 and c.rank in _ARRAYS[c.dtype] and c.elem in _DTYPES and _u(c.records[0], 16, 4) == 0, "bad array recipe")
        c.ragged = not fixed
        shape = [_u(b, 16 + 8 * d, 8) for d in range(8)]
        _need(not any(shape[c.rank if fixed else 0:]), "bad shape")
        c.shape = tuple(shape[:c.rank])
        isz = np.dtype(_DTYPES[c.elem]).itemsize
        if fixed:
            _need(len(b) == 144, "bad recipe length")
            c.width = 1
            for n in c.shape:
                _need(n > 0, "bad shape")
                c.width *= n
            _need(c.width * isz <= 256 << 20, "one row is too large")
            c.total = self.nrows
        else:
            _need(self.nrows <= 1 << 24 and len(b) == 144 + 4 * c.rank * self.nrows, "bad shape table")
            c.shapes = np.frombuffer(b, "<u4", c.rank * self.nrows, 144).reshape(self.nrows, c.rank)
            offs = np.zeros(self.nrows + 1, np.int64)
            total = 0
            for row, dims in enumerate(c.shapes.tolist()):
                n = 1
                for d in dims:
                    n *= d
                total += n
                _need(total <= 1 << 34, "bad shape table")
                offs[row + 1] = total
            _need(total > 0, "empty array column")
            c.offs, c.width, c.total = offs, 1, total

    def _parse_stream(self, c):
        r, isz = c.rec, np.dtype(_DTYPES[c.elem]).itemsize
        row = c.width * isz
        rpb = _BLK // row or 1
        nb = (c.total + rpb - 1) // rpb
        off, n, sw, long = _u(r, 4, 4) * 8, _u(r, 8, 4), r[3], r[0] & 1
        _need(not (c.enc & ~0x10) and c.codec == 255 and c.levels == 1 and not c.lw and c.itemw == isz and r[2] == isz and sw in (2, 4) and
              c.vpb == rpb * c.width and c.blkflag == (16 if nb > 1 else 0), "bad plain stream entry")
        _need(r[0] == (19 if long else 16) and bool(long) == (nb > 1) and not any(r[12:24]) and not any(r[28:40]), "bad plain stream record")
        _need(off + n <= self._dend - self._dstart and nb <= n and self._regions.get(self._dstart + off, (0,))[0] == n, "stream outside the data region")
        if long:
            aoff = _u(r, 44, 4)
            a1, a2 = _up(sw * nb, 8), _up(4 * nb, 8)
            _need(_u(r, 40, 4) == nb and not _u(r, 76, 4) and aoff % 8 == 0 and aoff + a1 + a2 + 16 * nb <= len(self._master), "bad stream arrays")
            sizes = [_u(self._master, aoff + sw * b, sw) for b in range(nb)]
            c.crcs = [_u(self._master, aoff + a1 + 4 * b, 4) for b in range(nb)]
        else:
            sizes, c.crcs = [n], [_u(r, 24, 4)]
        c.starts = [0]
        for b, z in enumerate(sizes):
            full = min(rpb, c.total - b * rpb) * row
            _need(1 <= z <= full, "bad block size")
            _need(self.profile or z == full, "compressed data needs profile 1")
            c.starts.append(c.starts[-1] + z)
        _need(c.starts[-1] == n, "block sizes do not add up")
        _need(c.md_blocks == nb and c.md_raw == c.total * row, "column metadata disagrees with the stream")
        c.soff, c.slen, c.rpb, c.nb = self._dstart + off, n, rpb, nb

    # ------------------------------------------------------------------------------------------------------------ arrays

    def _block(self, c, b):
        isz = np.dtype(_DTYPES[c.elem]).itemsize
        n = min(c.rpb, c.total - b * c.rpb) * c.width * isz
        src = self._region(c.soff, c.slen)[c.starts[b]:c.starts[b + 1]]
        _need(zlib.crc32(src) == c.crcs[b], "block CRC mismatch")
        if len(src) != n:
            src = _zstd(src, n)
        if c.enc & 0x10:
            src = np.frombuffer(src, np.uint8).reshape(isz, -1).T.tobytes()
        return src

    def _stream(self, c, row0, n):
        """`n` stream rows from row0, as bytes."""
        row = c.width * np.dtype(_DTYPES[c.elem]).itemsize
        _need(n * row <= _LIMIT, "result is larger than the size limit")
        out = []
        for b in range(row0 // c.rpb, (row0 + n + c.rpb - 1) // c.rpb) if n else ():
            first = b * c.rpb
            out.append(self._block(c, b)[max(row0 - first, 0) * row:(min(row0 + n - first, c.rpb)) * row])
        return b"".join(out)

    # ------------------------------------------------------------------------------------------------------------ scalars

    def _scalars(self):
        """the version 3 image of the scalar and label columns, opened by the pure Python version 3 reader."""
        if self._v3 is not None:
            return self._v3
        cols = [c for c in self._cols if c.v3 >= 0]
        _need(cols, "there is no scalar column")
        remap = {i: c.v3 for i, c in enumerate(self._cols) if c.v3 >= 0}
        master = self._master
        recs, arrays, v3_end = [], b"", 0
        apos = 16 + sum(len(c.rec) for c in cols)
        for c in cols:
            r = bytearray(c.rec)
            r[1] = 4 if c.phys == 12 else c.phys
            for d in (4, 12):
                off, n = _u(r, d, 4) * 8, _u(r, d + 4, 4)
                if n:
                    _need(self._regions.get(self._dstart + off, (0,))[0] == n, "a region is not in the digest table")
                    v3_end = max(v3_end, off + n)
            if r[0] & 1:
                nb, aoff, nd, sw = _u(r, 40, 4), _u(r, 44, 4), _u(r, 76, 4), r[3]
                n = _up(sw * nb, 8) + _up(4 * nb, 8) + 16 * nb + (_up(sw * nd, 8) + _up(4 * nd, 8) + 8 * nd if c.enc & 0x20 else 0)
                struct.pack_into("<I", r, 44, apos + len(arrays))
                arrays += master[aoff:aoff + n]
            recs.append(bytes(r))
        ext = []
        for r in self._xtbl:
            kind, ci, vi = r[4], _u(r, 0, 4), _u(r, 12, 4)
            if kind in (12, 19):
                continue
            _need(ci in remap and (vi == 0xFFFFFFFF or vi in remap), "extension record on the wrong column")
            _need(r[5] & 1 or vi == 0xFFFFFFFF or self._cols[ci].valid_col == vi, "validity columns disagree")
            v3_end = max(v3_end, _u(r, 20, 8) + _u(r, 28, 8)) if _u(r, 28, 8) else v3_end
            r = bytearray(r)
            struct.pack_into("<I", r, 0, remap[ci])
            if vi != 0xFFFFFFFF:
                struct.pack_into("<I", r, 12, remap[vi])
            ext.append(bytes(r))
        data_len = _up(v3_end, 8)
        _need(data_len <= self._dend - self._dstart, "stream outside the data region")
        m = bytearray(b"MLKP" + struct.pack("<I", len(cols)) + bytes(8) + b"".join(recs) + arrays)
        m += bytes(-len(m) % 8)
        if ext:
            struct.pack_into("<I", m, 8, len(m))
            m += b"XTBL" + struct.pack("<I", len(ext)) + b"".join(ext)
            m += bytes(-len(m) % 8)

        nlwc = 0 if max(len(c.raw_name) for c in cols) <= 255 else 1
        cwc = 0 if len(cols) <= 255 else 1 if len(cols) <= 65535 else 2
        nl, w = 1 << nlwc, 1 << cwc
        ctab = b"".join(len(c.raw_name).to_bytes(nl, "little") + bytes((c.phys, c.scale)) + c.raw_name for c in cols)
        ptab = b""
        for c in cols:
            _need(c.pkind == 0 and c.codec == 255 and c.levels == 1, "bad partition entry")
            ptab += (1).to_bytes(w, "little") + c.v3.to_bytes(w, "little") + bytes((0, c.enc, 255, c.blkflag, c.itemw, 1, c.lw)) + struct.pack("<I", c.vpb)
        spec = bytearray(self._spec)
        spec[2] = spec[2] & ~1 | any(c.raw_name.startswith(b"\0valid:") for c in cols)
        hlen = _up(123 + 8 + len(ctab) + 8 + len(ptab) + 32, 8)
        body = struct.pack("<QQBBBIII", len(cols), self.nrows, nlwc << 2 | 1, cwc, 0, len(ctab), len(ptab), 0) + bytes(spec)
        body += b"CTAB" + ctab + b"ctab" + b"PTAB" + ptab + b"ptab" + hashlib.sha256(m).digest()
        body += bytes(hlen - 56 - len(body))
        data = bytearray(data_len)
        for off, (n, _) in self._regions.items():
            if off < self._dstart + data_len:
                _need(off + n <= self._dstart + data_len, "a region crosses the scalar data")
                data[off - self._dstart:off - self._dstart + n] = self._region(off, n)
        total = hlen + data_len + len(m) + _FOOT
        foot = struct.pack("<4sHHQQQQQQI", b"VCLF", 3, 0, total, hlen, hlen, hlen + data_len, hlen + data_len, len(m), zlib.crc32(m))
        foot += struct.pack("<I", zlib.crc32(foot)) + b"FLCVFCLV"
        image = b"VCL9" + struct.pack("<IQQ", 0x3000, total, hlen) + hashlib.sha256(body).digest() + body + data + m + foot

        from . import table as vt
        self._tmp = tempfile.TemporaryDirectory()
        path = os.path.join(self._tmp.name, "v3")
        with builtins.open(path, "wb") as f:
            f.write(image)
        try:
            self._v3 = vt.Table(path, backend="python")
        except Exception as e:
            raise FormatError(f"scalar columns: {e}") from None
        for c in cols:
            self._check_type(c)
        return self._v3

    def _check_type(self, c):
        t = self._v3
        i = t.r.idx[c.name]
        e = t.r.ext.get(i)
        kind = e["kind"] if e else 0
        dt = t.r.parts[i].dtype.str.lstrip("<|")
        d = c.dtype
        from . import core, table as vt
        if d >= _DEC:
            ok = kind == core.K_DECIMAL and e["param"] == d - _DEC
        elif kind == core.K_DECIMAL:
            ok = False
        elif d == 0x90:
            ok = kind == vt.K_TEXT
        elif d == 0x30:
            ok = kind == vt.K_BOOL
        elif 0x70 <= d <= 0x72:
            ok = kind == vt.K_PLAIN and dt == ("u1", "u2", "u4")[d - 0x70]
        elif d in (0xE8, 0xE9):
            ok = kind == vt.K_PLAIN and dt in ("u1", "u2")
        elif d == 0x43:
            ok = dt == "i8" and kind in (vt.K_PLAIN, vt.K_DATETIME)
        elif d == 0x63:
            ok = dt == "f8" and kind == vt.K_PLAIN or dt == "i8" and kind == vt.K_SCALED
        else:
            ok = kind in (vt.K_PLAIN, vt.K_PERM) and dt == _NAMES[d]
        _need(ok, "a column does not hold the type its column table says")
        valid = e["valid"] if e else core.NO_COL
        _need(c.valid_col < 0 if valid == core.NO_COL else c.valid_col >= 0 and self._cols[c.valid_col].v3 == valid, "validity columns disagree")

    # ------------------------------------------------------------------------------------------------------------ public

    def dtype(self, name):
        d = self._by_name[name].dtype
        return "decimal" if d >= _DEC else np.dtype(_DTYPES[d]).name if d in _DTYPES else _NAMES[d]

    def valid(self, name):
        c = self._by_name[name]
        if c.valid_col < 0:
            return np.ones(self.nrows, bool)
        if name not in self._valid:
            h = self._cols[c.valid_col]
            if h.is_validity:
                v = np.frombuffer(self._stream(h, 0, self.nrows), np.uint8)
            else:
                v = self._scalars().r.column(h.name)
            _need(not (v > 1).any(), "validity value is not 0 or 1")
            self._valid[name] = v.astype(bool)
        return self._valid[name]

    def shape(self, name, row=None):
        c = self._by_name[name]
        if c.recipe is None:
            return ()
        if row is None:
            return None if c.ragged else c.shape
        return tuple(int(x) for x in c.shapes[row]) if c.ragged else c.shape

    def original_rows(self):
        if self._perm is None:
            return None
        return np.array(self._scalars().r.column(self._perm.name))

    def read(self, name, start=0, count=None):
        """the same values as vcol.v4.File.read."""
        c = self._by_name[name]
        count = self.nrows - start if count is None else count
        if start < 0 or count < 0 or start + count > self.nrows:
            raise IndexError("rows out of range")
        stop = start + count
        valid = self.valid(name)[start:stop] if c.valid_col >= 0 else None
        if c.recipe is not None:
            dt = np.dtype(_DTYPES[c.elem])
            if c.ragged:
                a = np.frombuffer(bytearray(self._stream(c, int(c.offs[start]), int(c.offs[stop] - c.offs[start]))), dt)
                out, at = [], 0
                for r in range(start, stop):
                    n = int(c.offs[r + 1] - c.offs[r])
                    out.append(a[at:at + n].reshape(self.shape(name, r)) if valid is None or valid[r - start] else None)
                    at += n
                return out
            out = np.frombuffer(bytearray(self._stream(c, start, count)), dt).reshape((count,) + c.shape)
            if valid is None:
                return out
            return np.ma.array(out, mask=np.broadcast_to(~valid.reshape((-1,) + (1,) * len(c.shape)), out.shape))
        t = self._scalars()
        i = t.r.idx[c.name]
        e = t.r.ext.get(i)
        a = np.array(t.r.column(c.name))[start:stop]
        d = c.dtype
        nulls = lambda seq: seq if valid is None else [x if ok else None for x, ok in zip(seq, valid)]
        if d in (0xE8, 0xE9):
            try:
                return [None if valid is not None and not valid[k] else c.labels[x] for k, x in enumerate(a.tolist())]
            except KeyError:
                raise FormatError("a row holds a label that is not in the table") from None
        if d == 0x90:
            offs, body, k = t.strings(i)
            table = [body[offs[j]:offs[j + 1]].decode("utf-8") for j in range(k)]
            _need(not len(a) or int(a.max()) < k, "text id out of range")
            return nulls([table[k] for k in a.tolist()])
        if 0x70 <= d <= 0x72:
            return nulls([chr(x) for x in a.tolist()])
        if d >= _DEC:
            return nulls([decimal.Decimal(x).scaleb(_DEC - d) for x in a.tolist()])
        if d == 0x30:
            a = a.astype(bool)
        elif d == 0x43 and e and e["kind"] == 2:
            a = a.view("<M8[%s]" % _UNITS[e["param"]])
        elif d == 0x63 and e and e["kind"] == 3:
            a = a / 10.0 ** e["param"]
        return a if valid is None else np.ma.array(a, mask=~valid)

    def verify(self):
        """reads and decodes everything and checks every hash and the padding."""
        for off, (n, _) in self._regions.items():
            self._region(off, n)
        pos = self._dstart
        for off, n in [(off, n) for off, (n, _) in self._regions.items()] + [(self._dend, 0)]:
            while pos < off:
                k = min(off - pos, 1 << 16)
                _need(not any(self._read(pos, k)), "non-zero padding")
                pos += k
            pos = off + n
        if any(c.v3 >= 0 for c in self._cols):
            try:
                self._scalars().verify()
            except FormatError:
                raise
            except Exception as e:
                raise FormatError(f"scalar columns: {e}") from None
        for name, c in self._by_name.items():
            self.read(name)
            nulls = int((~self.valid(name)).sum())
            _need(c.dtype == 0x43 or nulls == c.md_nulls, "wrong null count")
        for c in self._cols:
            if c.recipe is not None:
                for b in range(c.nb):
                    self._block(c, b)
