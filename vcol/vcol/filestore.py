"""Many files in one archive without converting any of them: content defined chunks, each distinct chunk stored once, every file a
list of chunk indices (1, 2 or 4 bytes wide), in partitions that are independent of each other.

"VFS1" | u64 dir_off | u64 dir_len | groups | directory (an entropy blob). A group holds consecutive unique chunks of one
partition, about group_size bytes, compressed by whichever of zstd, Huffman and palette is smallest; reading a file
decompresses only the groups that hold its chunks. Exact bytes come back, checked against a SHA-256."""
from __future__ import annotations

import hashlib
import struct

from . import entropy, media

_HEAD = struct.Struct("<4sQQ")
_WIDTH = {1: "B", 2: "H", 4: "I"}


def _width(n):
    return 1 if n <= 1 << 8 else 2 if n <= 1 << 16 else 4


def _code(data, level):
    return min((entropy.compress(data, m, level=level) for m in ("zstd", "huffman", "palette")), key=len)


def build(files, *, partition=None, chunk=(1024, 4096, 16384), group_size=1 << 18, level=19):
    """files: iterable of (name, bytes). partition(name, format) -> str; by default the format."""
    parts, names = {}, set()
    for name, data in files:
        data = bytes(data)
        if name in names:
            raise ValueError("duplicate file name %r" % name)
        names.add(name)
        fmt = media.detect(data)
        key = partition(name, fmt) if partition else fmt
        p = parts.setdefault(key, {"ids": {}, "chunks": [], "files": []})
        ids, start = [], 0
        for end in entropy.cut(data, *chunk) if data else []:
            piece = data[start:end]
            start = end
            h = hashlib.sha256(piece).digest()
            if h not in p["ids"]:
                p["ids"][h] = len(p["chunks"])
                p["chunks"].append(piece)
            ids.append(p["ids"][h])
        p["files"].append((name, fmt, len(data), hashlib.sha256(data).digest(), ids))
    body, directory = [], [struct.pack("<I", len(parts))]
    at = _HEAD.size
    for key, p in parts.items():
        groups, cur, size = [], [], 0
        for piece in p["chunks"]:
            cur.append(piece)
            size += len(piece)
            if size >= group_size:
                groups.append(cur)
                cur, size = [], 0
        if cur:
            groups.append(cur)
        k = key.encode()
        directory.append(struct.pack("<H", len(k)) + k + struct.pack("<III", len(groups), len(p["chunks"]), len(p["files"])))
        for g in groups:
            blob = _code(b"".join(g), level)
            directory.append(struct.pack("<QII", at, len(blob), len(g)))
            body.append(blob)
            at += len(blob)
        directory.append(struct.pack("<%dI" % len(p["chunks"]), *map(len, p["chunks"])))
        w = _width(len(p["chunks"]))
        for name, fmt, size, digest, ids in p["files"]:
            n = name.encode()
            directory.append(struct.pack("<H", len(n)) + n + struct.pack("<BQ", media.FORMATS[fmt], size) + digest
                             + struct.pack("<I%d%s" % (len(ids), _WIDTH[w]), len(ids), *ids))
    d = _code(b"".join(directory), level)
    return b"".join([_HEAD.pack(b"VFS1", at, len(d))] + body + [d])


class Store:
    """read side: len(), names(), read(name)."""

    def __init__(self, archive, *, limit=media.MAX_BYTES):
        self._a, self._limit = bytes(archive), limit
        self._files, self._parts, self._cache = {}, [], (None, None)
        try:
            self._parse()
        except (struct.error, UnicodeDecodeError, IndexError) as exc:
            raise ValueError("damaged file store: %s" % exc) from None

    def _parse(self):
        magic, off, n = _HEAD.unpack_from(self._a)
        if magic != b"VFS1" or off + n != len(self._a) or off < _HEAD.size:
            raise ValueError("not a file store")
        d = entropy.decompress(self._a[off:], limit=self._limit)
        pos = 0

        def take(fmt):
            nonlocal pos
            out = struct.unpack_from("<" + fmt, d, pos)
            pos += struct.calcsize("<" + fmt)
            return out

        def text():
            nonlocal pos
            (size,) = take("H")
            if pos + size > len(d):
                raise ValueError("damaged file store: name")
            pos += size
            return d[pos - size:pos].decode()

        for _ in range(take("I")[0]):
            key = text()
            ngroups, nchunks, nfiles = take("III")
            if ngroups > nchunks or nchunks > (len(d) - pos) // 4:
                raise ValueError("damaged file store: counts")
            groups, first = [], 0
            for _ in range(ngroups):
                goff, glen, count = take("QII")
                if goff + glen > off or not count:
                    raise ValueError("damaged file store: group")
                groups.append((goff, glen, first, count))
                first += count
            if first != nchunks:
                raise ValueError("damaged file store: chunk count")
            lengths = take("%dI" % nchunks)
            where = []                                        # chunk -> (group, offset in the group, length)
            for g, (_, _, start, count) in enumerate(groups):
                at = 0
                for c in range(start, start + count):
                    where.append((g, at, lengths[c]))
                    at += lengths[c]
            part = len(self._parts)
            self._parts.append({"name": key, "groups": groups, "where": where, "raw": sum(lengths)})
            w = _width(nchunks)
            for _ in range(nfiles):
                name = text()
                fid, size = take("BQ")
                digest = take("32s")[0]
                (count,) = take("I")
                if count > (len(d) - pos) // w:
                    raise ValueError("damaged file store: index")
                ids = take("%d%s" % (count, _WIDTH[w]))
                if name in self._files or any(i >= nchunks for i in ids) or size > self._limit or sum(lengths[i] for i in ids) != size:
                    raise ValueError("damaged file store: file %r" % name)
                self._files[name] = (part, fid, size, digest, ids)
        if pos != len(d):
            raise ValueError("damaged file store: trailing bytes")

    def __len__(self):
        return len(self._files)

    def names(self):
        return list(self._files)

    def _group(self, part, g):
        if self._cache[0] != (part, g):
            off, n, first, count = self._parts[part]["groups"][g]
            raw = sum(w[2] for w in self._parts[part]["where"][first:first + count])
            data = entropy.decompress(self._a[off:off + n], limit=min(raw, self._limit))
            if len(data) != raw:
                raise ValueError("damaged file store: group size")
            self._cache = ((part, g), data)
        return self._cache[1]

    def read(self, name):
        part, _, size, digest, ids = self._files[name]
        out = []
        for i in ids:
            g, at, n = self._parts[part]["where"][i]
            out.append(self._group(part, g)[at:at + n])
        data = b"".join(out)
        if len(data) != size or hashlib.sha256(data).digest() != digest:
            raise ValueError("damaged file store: %r does not match its checksum" % name)
        return data

    def stats(self):
        return {p["name"]: {"unique_chunks": len(p["where"]), "unique_bytes": p["raw"], "index_bytes": _width(len(p["where"]))}
                for p in self._parts}
