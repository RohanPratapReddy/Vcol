"""Container files (format revision 3, SPEC section 15): one file holding a sequence of complete VCL9 images ("segments") and a trailer that lists them.

Appending rows or adding columns writes a new segment, the list of all segments and a new trailer after the last byte of the file; no existing byte is touched.
Every segment is a normal VCL9 file with its own dictionaries, zone maps, filters and checksums (so a chunk is self-contained); a segment belongs to a column
group, and the segments of one group tile the rows 0..total in order. Several groups hold different columns of the same rows (adding columns appends a group).

A reader never repairs: a file that does not end in a valid trailer or footer is refused, and `repair` (below) is the function that fixes it when asked."""
import os
import struct
import sys
import threading
import zlib

import numpy as np

from . import core
from .core import LayoutError
from ._files import temp_path

TRAILER = 72
T_MAGIC, T_END = b"VCLT", b"TRLCVCLV"
ENTRY = struct.Struct("<QQQQIIII")        # off len row_start nrows group flags footer_crc reserved
VERSION = 3


def _trailer_at(buf, end, size_limit=None):
    """Parses and checks the trailer that ends at `end` (exclusive) of `buf` (a buffer of the whole file). -> dict, or raises LayoutError."""
    if end < TRAILER + ENTRY.size or end > len(buf):
        raise LayoutError("no trailer here")
    t = bytes(buf[end - TRAILER:end])
    if t[:4] != T_MAGIC or t[-8:] != T_END:
        raise LayoutError("no trailer here")
    if zlib.crc32(t[:60]) != struct.unpack_from("<I", t, 60)[0]:
        raise LayoutError("trailer CRC mismatch")
    ver, res, size, gen, prev, eoff, n, ngroups, rows, ecrc = struct.unpack_from("<HHQQQQIIQI", t, 4)
    if ver != VERSION or res:
        raise LayoutError("unsupported trailer version")
    if size != end or gen < 1 or eoff % 8 or n < 1 or ngroups < 1 or ngroups > n or rows < 1 or eoff + n * ENTRY.size + TRAILER != end or prev > eoff or prev < 1:
        raise LayoutError("bad trailer fields")
    ent = bytes(buf[eoff:eoff + n * ENTRY.size])
    if zlib.crc32(ent) != ecrc:
        raise LayoutError("segment list CRC mismatch")
    segs = []
    for i in range(n):
        off, ln, rs, nr, g, fl, fcrc, rv = ENTRY.unpack_from(ent, i * ENTRY.size)
        if fl or rv or off % 8 or ln < 56 + 32 + core.FOOT or off + ln > eoff or nr < 1 or g >= ngroups or rs + nr > rows:
            raise LayoutError("bad segment entry")
        if zlib.crc32(bytes(buf[off + ln - core.FOOT:off + ln])) != fcrc:
            raise LayoutError("segment footer does not match the list")
        segs.append(dict(off=off, len=ln, row_start=rs, nrows=nr, group=g, footer_crc=fcrc))
    # segments must not overlap, each group must tile the rows in order, every group must exist
    by_off = sorted(segs, key=lambda s: s["off"])
    for a, b in zip(by_off, by_off[1:]):
        if a["off"] + a["len"] > b["off"]:
            raise LayoutError("segments overlap")
    for g in range(ngroups):
        gs = sorted((s for s in segs if s["group"] == g), key=lambda s: s["row_start"])
        pos = 0
        for s in gs:
            if s["row_start"] != pos:
                raise LayoutError("a group's segments do not tile the rows")
            pos += s["nrows"]
        if pos != rows:
            raise LayoutError("a group does not cover every row")
    return dict(gen=gen, prev=prev, entries_off=eoff, rows=rows, ngroups=ngroups, segments=segs, end=end)


def is_container(path):
    with open(path, "rb") as f:
        f.seek(0, 2)
        size = f.tell()
        if size < TRAILER:
            return False
        f.seek(size - 8)
        return f.read(8) == T_END


def read_trailer(path):
    """-> dict (see _trailer_at) for the container at `path`."""
    import mmap
    with open(path, "rb") as f:
        size = os.fstat(f.fileno()).st_size
        if size < TRAILER:
            raise LayoutError("truncated file")
        with mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as mm:
            if bytes(mm[size - 8:size]) != T_END:
                raise LayoutError("not a container (no trailer): if an append was interrupted, run vcol.repair(path)")
            with memoryview(mm) as mv:
                try:
                    return _trailer_at(mv, size)
                finally:
                    pass


def _plain_info(path):
    """A plain VCL9 file seen as a one-segment container: (segment dict, nrows)."""
    with open(path, "rb") as f:
        f.seek(-core.FOOT + 4, 2)
        version = f.read(2)
    size = os.path.getsize(path)
    if version == b"\x04\x00":                                    # compound layout (vcol/v4.py)
        from . import v4
        with v4.File(path) as t:
            nrows = t.nrows
    else:
        from . import table as vt
        with vt.Table(path, backend="python") as t:
            nrows = t.nrows
    with open(path, "rb") as f:
        f.seek(size - core.FOOT)
        foot = f.read(core.FOOT)
    return dict(off=0, len=size, row_start=0, nrows=nrows, group=0, footer_crc=zlib.crc32(foot)), nrows


def _state(path):
    """The current generation of a plain file or a container: dict(gen, size, rows, ngroups, segments)."""
    if is_container(path):
        t = read_trailer(path)
        return dict(gen=t["gen"], size=t["end"], rows=t["rows"], ngroups=t["ngroups"], segments=t["segments"])
    seg, rows = _plain_info(path)
    return dict(gen=0, size=seg["len"], rows=rows, ngroups=1, segments=[seg])


def _append_segments(path, new, rows, ngroups, expect_size):
    """Appends the files in `new` [(tmp path, row_start, nrows, group)] as segments, then the segment list and the trailer. Nothing before the old end is touched.
    The caller holds the file lock and checked that the file still ends at `expect_size`. A crash before the last write leaves a file that does not end in a trailer
    (refused by readers, fixed by repair)."""
    with open(path, "r+b") as f:
        f.seek(0, 2)
        size = f.tell()
        if size != expect_size:
            raise LayoutError("the file changed while it was being appended to")
        st = _state(path)
        segs = list(st["segments"])
        pos = size
        for tmp, rs, nr, g in new:
            pad = (-pos) % 8
            f.seek(pos)
            f.write(b"\0" * pad)
            pos += pad
            off = pos
            with open(tmp, "rb") as src:
                while True:
                    b = src.read(1 << 22)
                    if not b:
                        break
                    f.write(b)
                    pos += len(b)
                src.seek(-core.FOOT, 2)
                fcrc = zlib.crc32(src.read(core.FOOT))
            segs.append(dict(off=off, len=pos - off, row_start=rs, nrows=nr, group=g, footer_crc=fcrc))
        pad = (-pos) % 8
        f.write(b"\0" * pad)
        pos += pad
        eoff = pos
        ent = b"".join(ENTRY.pack(s["off"], s["len"], s["row_start"], s["nrows"], s["group"], 0, s["footer_crc"], 0) for s in segs)
        f.write(ent)
        pos += len(ent)
        end = pos + TRAILER
        head = T_MAGIC + struct.pack("<HHQQQQIIQI", VERSION, 0, end, st["gen"] + 1, size, eoff, len(segs), ngroups, rows, zlib.crc32(ent))
        f.flush()
        os.fsync(f.fileno())                                   # the data and the list are on disk before the trailer that makes them visible
        f.write(head + struct.pack("<I", zlib.crc32(head)) + T_END)
        f.flush()
        os.fsync(f.fileno())
    return st["gen"] + 1


_held = threading.local()      # paths this thread is appending to: its own reads do not wait for its own lock


if sys.platform == "win32":
    import ctypes
    import msvcrt
    from ctypes import wintypes

    class _Overlapped(ctypes.Structure):
        _fields_ = [("Internal", ctypes.c_void_p), ("InternalHigh", ctypes.c_void_p), ("Offset", wintypes.DWORD), ("OffsetHigh", wintypes.DWORD),
                    ("hEvent", wintypes.HANDLE)]

    _k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    _k32.LockFileEx.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, ctypes.POINTER(_Overlapped)]
    _k32.LockFileEx.restype = wintypes.BOOL

    def _flock(f, exclusive, wait=True):
        """The advisory file lock of POSIX (flock) on Windows: one byte far beyond the end of the file is locked through the handle, so data reads are never
        blocked; closing the file releases the lock. Raises OSError when `wait` is false and the lock is taken."""
        ov = _Overlapped()
        ov.OffsetHigh = 0x7FFF0000
        flags = (2 if exclusive else 0) | (0 if wait else 1)       # LOCKFILE_EXCLUSIVE_LOCK, LOCKFILE_FAIL_IMMEDIATELY
        if not _k32.LockFileEx(msvcrt.get_osfhandle(f.fileno()), flags, 0, 1, 0, ctypes.byref(ov)):
            raise OSError(ctypes.get_last_error(), "the file is locked")
else:
    import fcntl

    def _flock(f, exclusive, wait=True):
        """flock(2): shared or exclusive, blocking or (wait false) failing at once with OSError; closing the file releases the lock."""
        fcntl.flock(f, (fcntl.LOCK_EX if exclusive else fcntl.LOCK_SH) | (0 if wait else fcntl.LOCK_NB))


class read_lock:
    """A shared lock held while a file is opened: an appender holds the exclusive lock from its first byte until its trailer is written, so a reader that opens
    the file never sees an append half done. Readers that already have the file open are not affected (the file only grows). No-op for path None."""
    def __init__(self, path):
        self.path = path
        self.f = None

    def __enter__(self):
        if self.path is not None and os.path.realpath(self.path) not in getattr(_held, "paths", ()):
            try:
                self.f = open(self.path, "rb")
                _flock(self.f, False)
            except OSError:
                if self.f is not None:
                    self.f.close()
                self.f = None                                  # a missing file is reported by the open itself
        return self

    def __exit__(self, *a):
        if self.f is not None:
            self.f.close()                                     # closing releases the lock


class _Lock:
    """One appender at a time. `path.lock` is the writers' mutex (a second writer is refused at once); the file's own lock is then taken exclusively, which waits
    for the readers that are opening the file right now (they hold it for a moment) and keeps new ones out until the trailer is written."""
    def __init__(self, path):
        self.path = path

    def __enter__(self):
        self.mutex = open(self.path + ".lock", "ab")
        try:
            _flock(self.mutex, True, wait=False)
        except OSError:
            self.mutex.close()
            raise LayoutError("another writer is appending to this file")
        self.f = open(self.path, "r+b")
        _flock(self.f, True)
        self.real = os.path.realpath(self.path)
        _held.__dict__.setdefault("paths", set()).add(self.real)
        return self

    def __exit__(self, *a):
        _held.paths.discard(self.real)
        self.f.close()
        self.mutex.close()


def _group_tables(t):
    """[(group, [names], transforms, merge groups)] of an open container Table."""
    if not hasattr(t, "group_names"):                         # a plain file is one group
        return [(0, list(t.names), list(t.transforms), _merge_groups(t))]
    return [(g, list(t.group_names[g]), list(t.group_transforms[g]), _merge_groups(t._tabs[g][0])) for g in range(len(t.group_names))]


def _merge_groups(t):
    """The merged-key groups (SPEC section 17) of a plain Table as lists of column names: a chunk is written with the same groups."""
    return [[c[0] for c in comps] for comps in t.merges.values()]


def append_chunk(path, columns, **write_kw):
    """Appends rows to `path` as new segments after the last byte of the file (no rewrite). `columns` holds every column of the table; a table with several column
    groups gets one segment per group. The first call turns a plain file into a container. Returns {rows_before, rows_added, rows, generation}."""
    from . import table as vt
    cols = {k: (np.asarray(v, dtype=object) if isinstance(v, (list, tuple)) else v) for k, v in columns.items()}
    with _Lock(path):
        st = _state(path)
        with vt.Table(path) as t:
            groups = _group_tables(t)
            types = vt._first_row_types(t)
            all_names = [n for _, ns, _, _ in groups for n in ns]
            chunk = vt._conform(cols, types, all_names)
            for n in all_names:                                   # a text chunk without a single string would be written as an empty numeric column
                if types[n][0] == "text" and all(x is None for x in chunk[n]):
                    chunk[n] = np.ma.MaskedArray(np.full(len(chunk[n]), "", dtype="U1"), mask=True)
        n = {len(v) for v in chunk.values()}
        if len(n) != 1 or not next(iter(n)):
            raise LayoutError("appended columns must be non-empty and have the same length")
        nrows = n.pop()
        tmps, new = [], []
        try:
            for g, ns, tr, mg in groups:
                tmp = temp_path(path, f"chunk{g}-")
                tmps.append(tmp)
                vt.write_table({k: chunk[k] for k in ns}, tmp, virtual=tr or None, merge=mg or None, **write_kw)
                new.append((tmp, st["rows"], nrows, g))
            gen = _append_segments(path, new, st["rows"] + nrows, st["ngroups"], st["size"])
        finally:
            for tmp in tmps:
                if os.path.exists(tmp):
                    os.remove(tmp)
    return {"rows_before": st["rows"], "rows_added": nrows, "rows": st["rows"] + nrows, "generation": gen}


def add_columns(path, columns, virtual=None, **write_kw):
    """Adds columns to every row of `path` as a new column group: one new segment holding only the new columns, appended after the last byte. The existing
    columns are not touched or re-encoded. `columns` must have as many rows as the table and new names. Returns {rows, generation, group}."""
    from . import table as vt
    cols = {k: (np.asarray(v, dtype=object) if isinstance(v, (list, tuple)) else v) for k, v in columns.items()}
    with _Lock(path):
        st = _state(path)
        with vt.Table(path) as t:
            have = set(t.names) | set(t.virtual)
        lens = {len(v) for v in cols.values()}
        if not cols or lens != {st["rows"]}:
            raise LayoutError(f"the new columns must have {st['rows']} rows")
        clash = sorted(set(cols) & have) or sorted(set(virtual or ()) & have)
        if clash:
            raise LayoutError(f"column names already in the file: {clash}")
        tmp = temp_path(path, "group")
        try:
            vt.write_table(cols, tmp, virtual=virtual, **write_kw)
            g = st["ngroups"]
            gen = _append_segments(path, [(tmp, 0, st["rows"], g)], st["rows"], g + 1, st["size"])
        finally:
            if os.path.exists(tmp):
                os.remove(tmp)
    return {"rows": st["rows"], "generation": gen, "group": g}


def _verify_ranges(path, ranges):
    """Fully verifies (every block) the VCL9 images at the byte ranges [(off, len)] of `path`; raises LayoutError."""
    from . import fast
    for off, ln in ranges:
        if fast.available():
            try:
                r = fast.CoreC(path, True, off, ln)
            except Exception as e:                                 # the extension reports a bad image as an error of its own type
                raise LayoutError(str(e))
            try:
                r.verify()
            except Exception as e:
                raise LayoutError(str(e))
            finally:
                r.close()
        else:
            r = core.Reader(path, True, off, ln)
            try:
                r.verify()
            finally:
                r.close()


def verify_chain(path, end=None):
    """Checks the container (up to byte `end`, default the whole file): every generation's trailer and segment list (each older list is a prefix of the next), that
    the bytes between segments are zero padding or an older generation's list and trailer, and every segment (all blocks). Raises LayoutError."""
    import mmap
    with open(path, "rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as mm, memoryview(mm) as mv:
        size = end or len(mv)
        cur = _trailer_at(mv, size)
        history, newer = [], cur
        while True:
            history.append(newer)
            prev = newer["prev"]
            try:
                older = _trailer_at(mv, prev)
            except LayoutError:
                older = None
            if older is None:                                      # the first generation follows the original plain file
                seg0 = [s for s in newer["segments"] if s["off"] == 0]
                if not seg0 or seg0[0]["len"] != prev:
                    raise LayoutError("the chain of generations ends in something that is not the original file")
                break
            if [tuple(s.values()) for s in older["segments"]] != [tuple(s.values()) for s in newer["segments"][:len(older["segments"])]]:
                raise LayoutError("a generation does not extend the previous one")
            newer = older
        cover = [(s["off"], s["off"] + s["len"]) for s in cur["segments"]] + [(h["entries_off"], h["end"]) for h in history]
        cover.sort()
        pos = 0
        for a, b in cover:
            if a < pos:
                raise LayoutError("overlapping regions")
            if any(mv[pos:a]):
                raise LayoutError("non-zero bytes between segments")
            pos = b
        if pos != size:
            raise LayoutError("bytes after the last trailer")
        ranges = [(s["off"], s["len"]) for s in cur["segments"]]
    _verify_ranges(path, ranges)
    return {"generations": cur["gen"], "segments": len(cur["segments"]), "rows": cur["rows"]}


class _Patched:
    """Read-only view of `mv` whose last TRAILER bytes (ending at `end`) are replaced: lets the trailer check run on corrected bytes without copying the file."""
    def __init__(self, mv, end, fixed):
        self.mv, self.end, self.fixed = mv, end, fixed

    def __len__(self):
        return len(self.mv)

    def __getitem__(self, k):
        a, b = k.start or 0, len(self.mv) if k.stop is None else k.stop
        out = bytearray(self.mv[a:b])
        lo, hi = max(a, self.end - TRAILER), min(b, self.end)
        if lo < hi:
            out[lo - a:hi - a] = self.fixed[lo - (self.end - TRAILER):hi - (self.end - TRAILER)]
        return bytes(out)


def _stale_checksums(mv, end):
    """The corrected 72 trailer bytes when the checksums are the only wrong thing (the fields make sense and the segment list still parses with them recomputed)
    -> bytes, or None."""
    t = bytes(mv[end - TRAILER:end])
    if t[:4] != T_MAGIC or t[-8:] != T_END:
        return None
    ver, res, size, gen, prev, eoff, n = struct.unpack_from("<HHQQQQI", t, 4)
    if ver != VERSION or res or size != end or eoff % 8 or n < 1 or eoff + n * ENTRY.size + TRAILER != end or not 0 < prev <= eoff:
        return None
    ent = bytes(mv[eoff:eoff + n * ENTRY.size])
    head = t[:56] + struct.pack("<I", zlib.crc32(ent))
    fixed = head + struct.pack("<I", zlib.crc32(head)) + T_END
    try:
        _trailer_at(_Patched(mv, end, fixed), end)
    except LayoutError:
        return None
    return fixed


def _plain_ok(path, end=None):
    _verify_ranges(path, [(0, end or os.path.getsize(path))])


def repair(path, fix=False, backup=None):
    """Looks for what an interrupted append left behind and, with fix=True, repairs it. Readers and appenders never call it. Returns a report dict.

    - A file that ends in a valid trailer (or is a plain VCL9 file) and verifies: nothing to do ("ok").
    - Otherwise the newest earlier end whose segments all verify (a trailer, or the footer of the original file) is found; the bytes after it are an incomplete
      append. With fix=True the file is cut back there (backup: a path the original is copied to first).
    - A trailer whose only fault is a stale checksum (its fields and segment list make sense, and the segments verify) gets its checksums recomputed.
    A checksum is never recomputed over data that fails its own checks: a damaged block makes repair fall back to the previous generation, or refuse."""
    import mmap
    import shutil
    size = os.path.getsize(path)
    rep = {"size": size, "status": None, "truncate_to": None, "dropped_bytes": 0, "rebuilt_checksums": False, "fixed": False}
    try:
        verify_chain(path) if is_container(path) else _plain_ok(path)
        rep["status"] = "ok"
        return rep
    except LayoutError:
        pass
    found = None
    with open(path, "rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as mm, memoryview(mm) as mv:
        cands = set()
        for magic, kind in ((T_END, "trailer"), (core.END_MAGIC, "plain")):
            p = len(mm)
            while True:
                p = mm.rfind(magic, 0, p)
                if p < 0:
                    break
                cands.add((p + 8, kind))
        for end, kind in sorted(cands, reverse=True):
            try:
                if kind == "trailer":
                    fixed = None
                    try:
                        tr = _trailer_at(mv, end)
                    except LayoutError:
                        fixed = _stale_checksums(mv, end)
                        if fixed is None:
                            continue
                        tr = _trailer_at(_Patched(mv, end, fixed), end)
                    _verify_ranges(path, [(s["off"], s["len"]) for s in tr["segments"]])
                    found = (end, fixed)
                else:
                    _plain_ok(path, end)
                    found = (end, None)
                break
            except LayoutError:
                continue
    if found is None:
        rep["status"] = "unrecoverable: no earlier end of the file verifies"
        return rep
    end, fixed = found
    rep.update(truncate_to=end, dropped_bytes=size - end, rebuilt_checksums=fixed is not None, status="repairable")
    if not fix:
        return rep
    if backup:
        shutil.copyfile(path, backup)
    with open(path, "r+b") as f:
        if fixed is not None:
            f.seek(end - TRAILER)
            f.write(fixed)
        f.truncate(end)
        f.flush()
        os.fsync(f.fileno())
    try:
        verify_chain(path) if is_container(path) else _plain_ok(path)
    except LayoutError as e:
        rep["status"] = f"cut back, but the file does not verify: {e}"
        return rep
    rep["status"], rep["fixed"] = "repaired", True
    return rep


def advise(path, add=None, max_segments=16, max_groups=8, small=0.02):
    """Rule-based advice on how to keep `path` fast; nothing is changed. Returns a dict:
    rows, bytes, segments, groups, per_group [{group, segments, rows, bytes, smallest_rows, small_segments}], probes (segments a condition touches), compact (bool),
    findings (text), and, when `add` (a dict of new columns) is given, `add` = {new_bytes, as_group: {bytes_written, groups_after}, rewrite: {bytes_written}, choice}.
    Rules: compaction is advised when a column group has more than `max_segments` segments (every condition visits each segment: zone maps and dictionaries are
    per segment), when at least 4 segments of a group hold less than `small` of that group's rows each and they are more than half of its segments, or when
    there are more than `max_groups` column groups. New columns are advised as a column group (nothing old is rewritten) unless that would pass `max_groups`;
    then the whole table is rewritten with them (`compact` after `add_columns`, or `write_table`)."""
    from . import table as vt
    st = _state(path)
    segs = st["segments"]
    per, findings = [], []
    for g in range(st["ngroups"]):
        gs = [s for s in segs if s["group"] == g]
        rows = sum(s["nrows"] for s in gs)
        small_n = sum(1 for s in gs if rows and s["nrows"] < small * rows)
        per.append(dict(group=g, segments=len(gs), rows=rows, bytes=sum(s["len"] for s in gs), smallest_rows=min((s["nrows"] for s in gs), default=0), small_segments=small_n))
        if len(gs) > max_segments:
            findings.append(f"group {g} has {len(gs)} segments (more than {max_segments}): every condition visits each one")
        if len(gs) >= 4 and small_n * 2 > len(gs):
            findings.append(f"group {g}: {small_n} of {len(gs)} segments hold under {small:.0%} of its rows")
    if st["ngroups"] > max_groups:
        findings.append(f"{st['ngroups']} column groups (more than {max_groups}): a condition on columns of different groups is answered per group and intersected")
    out = dict(rows=st["rows"], bytes=st["size"], segments=len(segs), groups=st["ngroups"], per_group=per, probes=len(segs), compact=bool(findings), findings=findings)
    if add:
        cols = {k: (np.asarray(v, dtype=object) if isinstance(v, (list, tuple)) else v) for k, v in add.items()}
        if {len(v) for v in cols.values()} != {st["rows"]}:
            raise LayoutError(f"the new columns must have {st['rows']} rows")
        tmp = temp_path(path, "advise")
        try:
            vt.write_table(cols, tmp)
            new_bytes = os.path.getsize(tmp)
        finally:
            if os.path.exists(tmp):
                os.remove(tmp)
        group_ok = st["ngroups"] + 1 <= max_groups
        out["add"] = dict(new_bytes=new_bytes, as_group=dict(bytes_written=new_bytes, groups_after=st["ngroups"] + 1),
                          rewrite=dict(bytes_written=st["size"] + new_bytes), choice="add_columns" if group_ok else "rewrite")
    return out
