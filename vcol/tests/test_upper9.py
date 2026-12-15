"""Upper-level zone maps (optional record kind 10, SPEC section 6): groups of 64 blocks let a scan skip many blocks with one comparison."""
import hashlib
import os
import struct
import sys
import tempfile
import unittest
import zlib

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import vcol  # noqa: E402
from vcol import core, fast  # noqa: E402
from vcol import table as vt  # noqa: E402

TMP = os.environ.get("TMPDIR") or None
HAVE = fast.available() and fast.writer_available()
R = vcol.Range
N = 2_300_000                                                     # 8 bytes each: 281 blocks of 8192 values


def upper(path):
    return {e["col"]: e for e in core.Reader(path).optional if e["kind"] == 10}


def reseal(b, moff_patch=None):
    """Recomputes every checksum above the blob: master CRC (footer), master SHA-256 (header), header SHA-256, footer CRC."""
    hlen = struct.unpack_from("<Q", b, 16)[0]
    moff, mlen = struct.unpack_from("<QQ", b, len(b) - 72 + 40)
    b[len(b) - 72 + 56:len(b) - 72 + 60] = struct.pack("<I", zlib.crc32(bytes(b[moff:moff + mlen])))
    csz, psz = struct.unpack_from("<II", b, 75)
    qm = 87 + 8 + csz + 8 + psz
    b[qm:qm + 32] = hashlib.sha256(bytes(b[moff:moff + mlen])).digest()
    b[24:56] = hashlib.sha256(bytes(b[56:hlen])).digest()
    b[len(b) - 72 + 60:len(b) - 72 + 64] = struct.pack("<I", zlib.crc32(bytes(b[len(b) - 72:len(b) - 12])))


@unittest.skipUnless(HAVE, "C extension not available")
class UpperZones(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP)
        r = np.random.default_rng(6)
        ramp = np.arange(N, dtype="i8") * 3
        cls.cols = {"s": ramp, "u": np.concatenate([ramp[:-1], ramp[:1] + 7]),           # u: the same ramp with a wrong last value: not "sorted", zones still ascend by group
                    "f": np.arange(N, dtype="f8") / 7.0, "rnd": r.integers(0, 10 ** 9, N).astype("i8"), "k": np.arange(N, dtype="i4")}
        cls.path = cls.dir.name + "/u.vcol"
        vt.write_table(cls.cols, cls.path)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def test_records_are_written_for_columns_with_many_blocks(self):
        u = upper(self.path)
        names = list(self.cols)
        for n in ("s", "u", "f", "rnd"):
            self.assertIn(names.index(n), u, n)
        self.assertNotIn(names.index("k"), u)                     # 4-byte values: 141 blocks, fewer than 256
        with vt.Table(self.path) as t:
            t.verify()

    def test_answers_match_numpy(self):
        r = np.random.default_rng(1)
        for be in ("c", "python"):
            with vt.Table(self.path, backend=be) as t:
                for name in ("s", "u", "f", "rnd"):
                    a = self.cols[name]
                    picks = [a[int(i)] for i in r.integers(0, N, 6)]
                    for v in picks + [a.max() + 1, -5]:
                        v = v.item() if hasattr(v, "item") else v
                        self.assertEqual(t.fetch({name: v}).tolist(), np.nonzero(a == v)[0].tolist(), (be, name, v))
                    lo, hi = sorted(a[r.integers(0, N, 2)].tolist())
                    for lox, hix in ((False, False), (True, True)):
                        want = np.nonzero((a > lo if lox else a >= lo) & (a < hi if hix else a <= hi))[0].tolist()
                        self.assertEqual(t.fetch({name: R(lo, hi, lox, hix)}).tolist(), want, (be, name, lo, hi))
                    self.assertEqual(t.fetch({name: R(lo=a.max() + 1)}).tolist(), [])

    def test_the_record_must_match_the_blocks(self):
        good = open(self.path, "rb").read()
        r = core.Reader(self.path)
        e = upper(self.path)[0]
        hlen = r.base
        moff, mlen = struct.unpack_from("<QQ", good, len(good) - 72 + 40)
        ext_off = struct.unpack_from("<I", good, moff + 8)[0]
        nrec = struct.unpack_from("<I", good, moff + ext_off + 4)[0]
        rec = None
        for k in range(nrec):
            p = moff + ext_off + 8 + 48 * k
            if struct.unpack_from("<IB", good, p) == (0, 10):
                rec = p
        self.assertIsNotNone(rec)
        for what in ("umax of group 0 lowered", "umin of group 1 raised"):
            b = bytearray(good)
            ng = e["len"] // 16
            pos = hlen + e["off"] + (8 * ng if what.startswith("umax") else 8 * 1)
            v = struct.unpack_from("<q", b, pos)[0]
            struct.pack_into("<q", b, pos, v - 3 if what.startswith("umax") else v + 3)
            blob = bytes(b[hlen + e["off"]:hlen + e["off"] + e["len"]])
            struct.pack_into("<I", b, rec + 36, zlib.crc32(blob))                # the blob CRC in the master record, so only the content is wrong
            reseal(b)
            bad = self.dir.name + "/forged.vcol"
            open(bad, "wb").write(b)
            with self.assertRaises(Exception, msg=what):
                vt.Table(bad).verify()
            with self.assertRaises(Exception, msg=what):
                with vt.Table(bad) as t:
                    t.fetch({"s": 3 * 5})

    def test_a_damaged_blob_is_rejected(self):
        e = upper(self.path)[0]
        b = bytearray(open(self.path, "rb").read())
        b[core.Reader(self.path).base + e["off"] + 5] ^= 4
        bad = self.dir.name + "/dmg.vcol"
        open(bad, "wb").write(b)
        with self.assertRaises(Exception):
            vt.Table(bad).verify()


if __name__ == "__main__":
    unittest.main()
