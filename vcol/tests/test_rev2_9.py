"""Format revision 2 (SPEC section 14): footer version 2, binary16 (dtype 11) and decimal64 (dtype 12) columns."""
import decimal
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
D = decimal.Decimal
HAVE = fast.available() and fast.writer_available()


def footer_version(path):
    return struct.unpack("<H", open(path, "rb").read()[-72 + 4:-72 + 6])[0]


def reseal(b):
    """Recomputes the header SHA-256 and the footer CRC of a patched file (so only the intended change is left to detect)."""
    hlen = struct.unpack_from("<Q", b, 16)[0]
    b[24:56] = hashlib.sha256(bytes(b[56:hlen])).digest()
    b[-72 + 60:-72 + 64] = struct.pack("<I", zlib.crc32(bytes(b[-72:-12])))


@unittest.skipUnless(HAVE, "C extension not available")
class Revision2(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP)
        r = np.random.default_rng(3)
        n = 20_000
        cls.h = (r.normal(size=n) * 50).astype(np.float16)
        cls.h[1], cls.h[2], cls.h[3], cls.h[4] = np.float16("inf"), np.float16("-inf"), np.float16("nan"), np.float16(-0.0)
        cls.dec = [None if i % 11 == 0 else D(int(v)).scaleb(-4) for i, v in enumerate(r.integers(-10 ** 9, 10 ** 9, n))]
        cls.cols = {"h": cls.h, "d": np.array(cls.dec, dtype=object), "k": np.arange(n, dtype="i4"), "x": r.random(n)}
        cls.path = cls.dir.name + "/r2.vcol"
        vt.write_table(cls.cols, cls.path)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def test_current_files_are_version_3_and_older_versions_still_open(self):
        self.assertEqual(footer_version(self.path), 3)            # the special-values table (section 16) is in every file the writer produces
        plain = self.dir.name + "/p.vcol"
        vt.write_table({"a": np.arange(100, dtype="i4"), "b": np.linspace(0, 1, 100)}, plain)
        self.assertEqual(footer_version(plain), 3)
        for name in ("numeric", "text_nulls", "logical", "clustered", "raw_blocks", "filters", "sorted"):
            self.assertIn(footer_version(os.path.join(os.path.dirname(__file__), "..", "conformance", name + ".vcol")), (1, 2, 3))

    def test_both_readers_return_the_same_values(self):
        for be in ("c", "python"):
            with vt.Table(self.path, backend=be) as t:
                t.verify()
                h = t.column("h")
                self.assertEqual(h.dtype, np.float16)
                self.assertTrue(np.array_equal(h.view(np.uint16), self.h.view(np.uint16)))
                d = t.column("d")
                self.assertEqual(list(d), self.dec)
                self.assertEqual(t.read_all()["d"].tolist(), self.dec)
                self.assertEqual(t.take("d", np.array([0, 1, 12])).tolist(), [self.dec[0], self.dec[1], self.dec[12]])
                self.assertEqual(t.take("h", np.array([1, 4])).view(np.uint16).tolist(), self.h[[1, 4]].view(np.uint16).tolist())

    def test_predicates(self):
        for be in ("c", "python"):
            with vt.Table(self.path, backend=be) as t:
                v = self.dec[100]
                self.assertEqual(t.fetch({"d": v}).tolist(), [i for i, x in enumerate(self.dec) if x == v])
                self.assertEqual(len(t.fetch({"d": D("0.00001")})), 0)                       # not representable at 4 places
                lo, hi = D("-100.5"), D("100.25")
                want = [i for i, x in enumerate(self.dec) if x is not None and lo < x <= hi]
                self.assertEqual(t.fetch({"d": vcol.Range(lo, hi, True, False)}).tolist(), want)
                self.assertEqual(t.fetch({"d": None}).tolist(), [i for i, x in enumerate(self.dec) if x is None])
                f = float(self.h[100])
                self.assertEqual(t.fetch({"h": f}).tolist(), np.nonzero(self.h == self.h[100])[0].tolist())
                self.assertEqual(t.fetch({"h": vcol.Range(-3.0, 3.0)}).tolist(), np.nonzero((self.h >= -3) & (self.h <= 3))[0].tolist())
                self.assertEqual(len(t.fetch({"h": 0.1})), 0)                                  # 0.1 is not a binary16 value
                self.assertEqual(t.fetch({"h": float("inf")}).tolist(), [1])

    def test_arrow_and_pandas_types(self):
        import pyarrow as pa
        with vt.Table(self.path) as t:
            a = t.to_arrow()
            self.assertEqual(a.schema.field("d").type, pa.decimal128(38, 4))
            self.assertEqual(a.schema.field("h").type, pa.float16())
            self.assertEqual(a["d"].to_pylist(), self.dec)

    def test_append_and_compact(self):
        p = self.dir.name + "/c.vcol"
        vt.write_table(self.cols, p)
        vcol.compact(p, level=19)
        more = {"h": np.array([1.5, 2.5], dtype="f2"), "d": np.array([D("1.2345"), None], dtype=object), "k": np.array([1, 2], dtype="i4"), "x": np.array([0.5, 0.25])}
        vcol.append_table(p, more)
        with vt.Table(p) as t:
            t.verify()
            self.assertEqual(t.column("d").tolist()[-2:], [D("1.2345"), None])
            self.assertEqual(t.column("h")[-2:].tolist(), [1.5, 2.5])
            self.assertEqual(t.nrows, len(self.h) + 2)

    def test_scale_is_the_largest_needed_and_limited(self):
        p = self.dir.name + "/s.vcol"
        vt.write_table({"v": np.array([D("1"), D("2.5"), D("3.125")], dtype=object)}, p)
        with vt.Table(p) as t:
            self.assertEqual(t.column("v").tolist(), [D("1.000"), D("2.500"), D("3.125")])
        with self.assertRaises(vcol.LayoutError):
            vt.write_table({"v": np.array([D("1." + "1" * 19)], dtype=object)}, self.dir.name + "/e.vcol")
        with self.assertRaises(vcol.LayoutError):
            vt.write_table({"v": np.array([D("9" * 19)], dtype=object)}, self.dir.name + "/e.vcol")

    def test_datasets_take_binary16(self):
        from vcol import engine as eng
        ds = eng.Dataset.create(self.dir.name + "/ds16")
        h = np.array([0.5, 1.5, 2.5, 1.5, -0.0, 3.0], dtype="f2")
        ds.append({"h": h, "k": np.arange(6, dtype="i4")})
        with ds.reader(workers=2) as rd:
            self.assertEqual(sorted(rd.select(["k"], {"h": 1.5})["k"].tolist()), [1, 3])
            self.assertEqual(rd.select(["h"], {"k": 4})["h"].view(np.uint16).tolist(), h[4:5].view(np.uint16).tolist())

    def test_datasets_take_decimals(self):
        from vcol import engine as eng
        r = np.random.default_rng(4)
        ds = eng.Dataset.create(self.dir.name + "/dsd")
        allv, allk = [], []
        for b in range(3):
            n = 3000
            places = 1 if b == 1 else 3                            # the second segment's values need fewer places: the dataset's 3 is used
            v = [None if i % 13 == 0 else D(int(x)).scaleb(-places) for i, x in enumerate(r.integers(-10 ** 8, 10 ** 8, n))]
            ds.append({"v": np.array(v, dtype=object), "k": np.arange(b * n, (b + 1) * n, dtype="i4")})
            allv += v
            allk += range(b * n, (b + 1) * n)
        want = lambda f: [allk[i] for i, x in enumerate(allv) if x is not None and f(x)]
        for heap in (0, 32):
            with ds.reader(workers=3, cache_mb=heap) as rd:
                self.assertEqual(rd.read(["v"])["v"].tolist(), [x if x is None else x.quantize(D("0.001")) for x in allv])
                x0 = allv[100]
                self.assertEqual(sorted(rd.select(["k"], {"v": x0})["k"].tolist()), want(lambda x: x == x0))
                self.assertEqual(sorted(rd.select(["k"], {"v": float(x0)})["k"].tolist()), want(lambda x: x == x0))
                self.assertEqual(len(rd.select(["k"], {"v": 5})["k"]), len(want(lambda x: x == 5)))
                self.assertEqual(len(rd.select(["k"], {"v": D("0.0001")})["k"]), 0)
                self.assertEqual(len(rd.select(["k"], {"v": None})["k"]), sum(x is None for x in allv))
                lo, hi = D("-100.5"), D("1000.25")
                for lox, hix in ((False, False), (True, True), (True, False), (False, True)):
                    got = sorted(rd.select(["k"], {"v": vcol.Range(lo, hi, lox, hix)})["k"].tolist())
                    self.assertEqual(got, want(lambda x: (x > lo if lox else x >= lo) and (x < hi if hix else x <= hi)))
                self.assertEqual(len(rd.select(["k"], {"v": vcol.Range(lo=D("1e30"))})["k"]), 0)
                self.assertEqual(len(rd.select(["k"], {"v": vcol.Range(lo=D("-1e30"))})["k"]), len(want(lambda x: True)))
                self.assertEqual(len(rd.select(["k"], {"v": vcol.Range(lo=D("1.0005"), hi=D("1.0009"))})["k"]), 0)

    def test_streams_past_the_memory_limit(self):
        from vcol import stream as vs
        old = vs.C_WRITER_LIMIT
        vs.C_WRITER_LIMIT = 1 << 16                                # force the disk-spill writer
        try:
            r = np.random.default_rng(5)
            chunks = []
            for b in range(6):
                places = 2 if b < 5 else 5                         # only the last chunk needs 5 places: found by a pass over the source
                v = [None if i % 9 == 0 else D(int(x)).scaleb(-places) for i, x in enumerate(r.integers(-10 ** 8, 10 ** 8, 4000))]
                m = np.ma.MaskedArray(np.array([D(int(x)).scaleb(-1) for x in r.integers(0, 99, 4000)], dtype=object), mask=r.random(4000) < 0.1)
                chunks.append({"v": np.array(v, dtype=object), "m": m, "k": np.arange(b * 4000, (b + 1) * 4000, dtype="i4")})
            p = self.dir.name + "/spill.vcol"
            vs.write_stream(lambda: iter(chunks), p)
        finally:
            vs.C_WRITER_LIMIT = old
        with vt.Table(p) as t:
            t.verify()
            self.assertEqual(t.column("v").tolist(), [x for ch in chunks for x in ch["v"].tolist()])
            self.assertEqual(t.column("m").tolist(), [None if mk else x for ch in chunks for x, mk in zip(np.ma.getdata(ch["m"]).tolist(), np.ma.getmaskarray(ch["m"]))])
            self.assertEqual(t._rec("v")[1]["param"], 5)

    def test_a_version_1_file_may_not_use_revision_2_types(self):
        good = open(self.path, "rb").read()
        for be in ("c", "python"):
            b = bytearray(good)
            struct.pack_into("<H", b, len(b) - 72 + 4, 1)           # footer says version 1 ...
            b[4:8] = bytes([0, 0x10, 0, 0])                          # ... and so do the header flags, but the column table still has codes 11 and 12
            reseal(b)
            bad = self.dir.name + "/v1.vcol"
            open(bad, "wb").write(b)
            with self.assertRaises(Exception, msg=be):
                vt.Table(bad, backend=be).verify()
            b = bytearray(good)
            b[4:8] = bytes([0, 0x10, 0, 0])                          # version 2 footer with version 1 header flags
            reseal(b)
            open(bad, "wb").write(b)
            with self.assertRaises(Exception, msg=be):
                vt.Table(bad, backend=be).verify()
        b = bytearray(good)                                         # version 4 does not exist
        struct.pack_into("<H", b, len(b) - 72 + 4, 4)
        reseal(b)
        open(self.dir.name + "/v3.vcol", "wb").write(b)
        with self.assertRaises(Exception):
            vt.Table(self.dir.name + "/v3.vcol").verify()

    def test_decimal_scale_above_18_is_rejected(self):
        b = bytearray(open(self.path, "rb").read())
        hlen = struct.unpack_from("<Q", b, 16)[0]
        i = bytes(b[87:hlen]).index(bytes([12, 4]))                 # the column entry: dtype 12, scale 4
        b[87 + i + 1] = 19
        reseal(b)
        bad = self.dir.name + "/sc.vcol"
        open(bad, "wb").write(b)
        for be in ("c", "python"):
            with self.assertRaises(Exception, msg=be):
                vt.Table(bad, backend=be).verify()


if __name__ == "__main__":
    unittest.main()
