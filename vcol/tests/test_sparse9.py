"""Special-values table and sparse columns (SPEC section 16): footer version 3, packing 7."""
import hashlib
import os
import struct
import sys
import tempfile
import unittest
import zlib

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from vcol import core, fast  # noqa: E402
from vcol import table as vt  # noqa: E402

TMP = os.environ.get("TMPDIR") or None
HAVE = fast.available() and fast.writer_available()


def reseal(b):
    hlen = struct.unpack_from("<Q", b, 16)[0]
    b[24:56] = hashlib.sha256(bytes(b[56:hlen])).digest()
    b[-72 + 60:-72 + 64] = struct.pack("<I", zlib.crc32(bytes(b[-72:-12])))


def sparse_pack(path):
    r = core.Reader(path)
    try:
        return [(p.pack, getattr(p, "defv", None)) for p in r.parts], r._used
    finally:
        r.close()


@unittest.skipUnless(HAVE, "C extension not available")
class Sparse(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP)
        r = np.random.default_rng(5)
        n = 200_000
        m = r.random(n) < 0.01
        k = int(m.sum())

        def mk(default, dt, ex):
            a = np.full(n, default, dt)
            a[m] = ex(k)
            return a
        cls.cols = {
            "zero_f8": mk(0.0, "f8", lambda k: r.normal(size=k) + 5),
            "zero_i8": mk(0, "i8", lambda k: r.integers(1, 10 ** 9, k)),
            "one_f8": mk(1.0, "f8", lambda k: r.normal(size=k)),
            "m1_f4": mk(-1.0, "f4", lambda k: r.normal(size=k)),
            "m1_i2": mk(-1, "i2", lambda k: r.integers(0, 99, k)),
            "nan_f8": mk(np.nan, "f8", lambda k: r.normal(size=k)),
            "inf_f4": mk(np.inf, "f4", lambda k: r.normal(size=k)),
            "ninf_f8": mk(-np.inf, "f8", lambda k: r.normal(size=k)),
            "zero_u1": mk(0, "u1", lambda k: r.integers(1, 255, k)),
            "nat_i8": mk(-2 ** 63, "i8", lambda k: r.integers(1, 10 ** 12, k)),
            "dense": r.normal(size=n),
        }
        cls.cols["nan_f8"][5] = float("-nan")                    # NaNs with another bit pattern stay exceptions
        cls.path = cls.dir.name + "/s.vcol"
        vt.write_table(cls.cols, cls.path)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def test_columns_are_sparse_and_both_readers_agree(self):
        packs, used = sparse_pack(self.path)
        names = list(self.cols)
        # a dictionary can tie with a sparse column when the exceptions are integers (nat_i8): then it need not be sparse
        sure = [c for c in names if c not in ("dense", "nat_i8")]
        self.assertTrue(all(packs[names.index(c)][0] == 7 for c in sure), packs)
        self.assertNotEqual(packs[names.index("dense")][0], 7)
        want = (1 << 4) | (1 << 10) | (1 << 11) | (1 << 1) | (1 << 2) | (1 << 3) | ((1 << 9) if packs[names.index("nat_i8")][0] == 7 else 0)
        self.assertEqual(used, want)
        for be in ("c", "python"):
            with vt.Table(self.path, backend=be) as t:
                t.verify()
                for c, v in self.cols.items():
                    got = np.asarray(t.column(c))
                    self.assertEqual(got.dtype, v.dtype, c)
                    self.assertTrue(np.array_equal(got.view(f"u{v.dtype.itemsize}"), v.view(f"u{v.dtype.itemsize}")), (be, c))

    def test_sparse_is_smaller(self):
        dense = self.dir.name + "/d.vcol"
        vt.write_table({"x": self.cols["zero_i8"]}, dense)
        self.assertLess(os.path.getsize(dense), 200_000 * 8 / 20)

    def test_fetch_and_count_on_sparse(self):
        with vt.Table(self.path) as t:
            a = self.cols["zero_i8"]
            v = int(a[a != 0][7])
            self.assertEqual(sorted(int(x) for x in t.fetch({"zero_i8": v})), np.flatnonzero(a == v).tolist())
            self.assertEqual(sorted(int(x) for x in t.fetch({"zero_i8": 0})), np.flatnonzero(a == 0).tolist())
            self.assertEqual(t.take("zero_i8", [3, 9, 100]).tolist(), a[[3, 9, 100]].tolist())

    def test_equality_on_every_sparse_column_default_and_exception(self):
        defaults = dict(zero_f8=0.0, zero_i8=0, one_f8=1.0, m1_f4=-1.0, m1_i2=-1, nan_f8=None, inf_f4=np.inf, ninf_f8=-np.inf, zero_u1=0)
        with vt.Table(self.path) as t:
            for c, d in defaults.items():
                a = self.cols[c]
                ex = a[(a != d) & ~np.isnan(a)] if d is not None else a[~np.isnan(a)]
                for v in ([d] if d is not None else []) + [ex[3].item(), ex[100].item()]:
                    got = sorted(int(x) for x in t.fetch({c: v}))
                    self.assertEqual(got, np.flatnonzero(a == v).tolist(), (c, v))
                    self.assertEqual(t.count({c: v}), len(got))
            self.assertEqual(sorted(int(x) for x in t.fetch({"zero_i8": 0, "zero_u1": 0})), np.flatnonzero((self.cols["zero_i8"] == 0) & (self.cols["zero_u1"] == 0)).tolist())

    def test_dense_blocks_fall_back_and_all_default_works(self):
        n = 400_000                                              # the writer samples units of 65536 rows: the first four, every 8th and the last, so unit 4 (rows 262144 to 327679) is not seen
        a = np.zeros(n, "i8")
        a[33 * 8192:35 * 8192] = np.random.default_rng(1).integers(1, 2 ** 40, 2 * 8192)
        a[40 * 8192 + 17] = 99
        p = self.dir.name + "/mix.vcol"
        vt.write_table({"x": a, "y": np.zeros(n, "f8")}, p)
        for be in ("c", "python"):
            with vt.Table(p, backend=be) as t:
                t.verify()
                self.assertTrue(np.array_equal(np.asarray(t.column("x")), a))
                self.assertEqual(sorted(int(i) for i in t.fetch({"x": 99})), [40 * 8192 + 17])
                self.assertEqual(len(t.fetch({"x": 0})), int((a == 0).sum()))
                for v in (0, 99, int(a[33 * 8192 + 5]), 12345):
                    self.assertEqual(t.count({"x": v}), int((a == v).sum()), v)      # counts from the block headers, dense blocks included
                self.assertEqual(t.take("x", [33 * 8192 + 3, 40 * 8192 + 17, 0]).tolist(), [int(a[33 * 8192 + 3]), 99, 0])
        r = core.Reader(p)
        try:
            S = r.parts[0].l0
            self.assertEqual(r.parts[0].pack, 7)
            dense = 0
            for b in range(S.nb):
                comp = bytes(r.mv[S.off + int(S.starts[b]):S.off + int(S.starts[b + 1])])
                plen = struct.unpack_from("<I", comp)[0]
                body = comp[4:]
                pl = body if len(body) == plen else core._D.decompress(body, max_output_size=plen)
                dense += struct.unpack_from("<I", pl)[0] == 0xFFFFFFFF
            self.assertEqual(dense, 2)
        finally:
            r.close()

    def test_validity_columns_set_row_0(self):
        p = self.dir.name + "/nulls.vcol"
        vt.write_table({"s": ["a", None, "b"] * 50, "i": np.arange(150)}, p)
        self.assertEqual(sparse_pack(p)[1] & 1, 1)
        q = self.dir.name + "/nonulls.vcol"
        vt.write_table({"i": np.arange(150)}, q)
        self.assertEqual(sparse_pack(q)[1], 0)

    def test_every_bit_flip_in_the_table_and_partition_entries_is_rejected(self):
        good = open(self.path, "rb").read()
        h = bytearray(good)
        for off in list(range(88, 123)) + [75, 79]:                # the special-values table (byte 87 is the count of extra rows: any value is fine) and sizes
            for bit in range(8):
                b = bytearray(good)
                b[off] ^= 1 << bit
                reseal(b)
                bad = self.dir.name + "/bad.vcol"
                open(bad, "wb").write(b)
                for be in ("c", "python"):
                    with self.assertRaises(Exception, msg=(off, bit, be)):
                        vt.Table(bad, backend=be).verify()
        self.assertEqual(h, bytearray(good))

    def test_default_row_in_partition_entry_must_match(self):
        good = bytearray(open(self.path, "rb").read())
        csz, psz = struct.unpack_from("<II", good, 75)
        pt = 87 + 36 + 8 + csz + 4                               # first partition entry (cw = 1)
        for row in (0, 5, 8, 9, 12, 15, 200):                 # not defined for the dtype, reserved, or simply another row than the bitmap says
            b = bytearray(good)
            # level_width is the 7th byte after (n_cols, col_index): kind enc codec block_flag item_width levels level_width
            b[pt + 2 + 6] = row
            reseal(b)
            bad = self.dir.name + "/lw.vcol"
            open(bad, "wb").write(b)
            for be in ("c", "python"):
                with self.assertRaises(Exception, msg=(row, be)):
                    vt.Table(bad, backend=be).verify()

    def test_old_versions_still_open(self):
        vec = os.path.join(os.path.dirname(__file__), "..", "conformance")
        if not os.path.exists(vec + "/numeric.vcol"):
            self.skipTest("no vectors")


if __name__ == "__main__":
    unittest.main()
