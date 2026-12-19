"""Equi-width histograms (SPEC section 6, optional record kind 11): the writer's record, the bounds the reader gives from it, and what verify catches."""
import decimal
import itertools
import os
import sys
import tempfile
import unittest

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import vcol  # noqa: E402
from vcol import core, fast, hist, table as vt  # noqa: E402

TMP = os.environ.get("TMPDIR") or None
HAVE = fast.available() and fast.writer_available()
D = decimal.Decimal


def data(n=40_000, seed=3):
    r = np.random.default_rng(seed)
    return {"i": r.integers(-10 ** 6, 10 ** 6, n), "wide": r.integers(-2 ** 62, 2 ** 62, n), "u1": r.integers(0, 200, n).astype("u1"), "f": r.normal(size=n) * 50,
            "f4": (r.random(n) * 100).astype("f4"), "d": np.datetime64("2024-01-01", "s") + r.integers(0, 10 ** 6, n).astype("m8[s]"),
            "p": np.array([D(int(x)).scaleb(-2) for x in r.integers(0, 10 ** 6, n)], dtype=object), "sc": np.round(r.random(n) * 1000, 2),
            "cat": r.integers(0, 5, n).astype("i4"), "nul": np.ma.masked_array(r.integers(0, 999, n), mask=r.random(n) < 0.1), "flag": r.random(n) < 0.5,
            "nan": np.where(r.random(n) < 0.01, np.nan, r.random(n)), "const": np.full(n, 7), "word": np.array(["a", "b", "c"], dtype=object)[r.integers(0, 3, n)]}


@unittest.skipUnless(HAVE, "C extension not available")
class Histograms(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP)
        cls.cols = data()
        cls.path = cls.dir.name + "/h.vcol"
        vt.write_table(cls.cols, cls.path)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def test_which_columns_have_one(self):
        with vt.Table(self.path) as t:
            t.verify()
            have = {k for k in self.cols if t.histogram(k) is not None}
            self.assertEqual(have, {"i", "wide", "u1", "f", "f4", "d", "p", "sc"})           # not a dictionary, nullable, bool, constant, NaN or text column
            h = t.histogram("i")
            self.assertEqual(len(h["counts"]), 64)
            self.assertEqual(int(h["counts"].sum()), len(self.cols["i"]))
            self.assertEqual((h["lo"], h["hi"]), (self.cols["i"].min(), self.cols["i"].max()))
            self.assertEqual(t.histogram("d")["lo"], self.cols["d"].min())
            self.assertEqual(t.histogram("p")["hi"], max(self.cols["p"]))
            self.assertAlmostEqual(t.histogram("sc")["lo"], self.cols["sc"].min())

    def test_small_tables_have_none(self):
        p = self.dir.name + "/s.vcol"
        vt.write_table({"x": np.arange(1000)}, p)
        with vt.Table(p) as t:
            self.assertIsNone(t.histogram("x"))
            self.assertEqual(t.estimate({"x": core.Range(lo=10)}), (0, 1000))

    def test_estimates_hold_and_are_exact_when_they_can_be(self):
        r = np.random.default_rng(9)
        with vt.Table(self.path) as t:
            for k in ("i", "wide", "u1", "f", "f4", "d", "p", "sc"):
                a = self.cols[k]
                vals = np.sort(a)
                for _ in range(25):
                    x, y = sorted(vals[r.integers(0, len(a), 2)])
                    for lo_open, hi_open in itertools.product((False, True), repeat=2):
                        m = ((a > x) if lo_open else (a >= x)) & ((a < y) if hi_open else (a <= y))
                        lw, hg = t.estimate({k: core.Range(lo=x, hi=y, lo_open=lo_open, hi_open=hi_open)})
                        self.assertTrue(lw <= int(m.sum()) <= hg, (k, x, y, lo_open, hi_open, lw, int(m.sum()), hg))
                v = vals[100]
                lw, hg = t.estimate({k: v})
                self.assertTrue(lw <= int((a == v).sum()) <= hg, k)
            n = len(self.cols["i"])
            self.assertEqual(t.estimate({"i": core.Range(lo=-10 ** 9, hi=10 ** 9)}), (n, n))        # a range that covers the column
            self.assertEqual(t.estimate({"i": core.Range(lo=10 ** 9)}), (0, 0))                      # one that misses it
            lw, hg = t.estimate({"i": core.Range(lo=0), "f": core.Range(lo=0)})
            m = (self.cols["i"] >= 0) & (self.cols["f"] >= 0)
            self.assertTrue(lw <= int(m.sum()) <= hg)
            self.assertEqual(t.estimate({"word": "a"}), (0, n))                                      # no histogram: only the row count caps it

    def test_python_reader_ignores_the_record(self):
        with vt.Table(self.path, backend="python") as t:
            t.verify()
            self.assertIsNone(t.histogram("i"))
            self.assertEqual(t.read_all(["i"])["i"].tolist(), self.cols["i"].tolist())

    def test_a_histogram_that_lies_is_found(self):
        """verify recounts every histogram from its column (the reader's own checks are the CRC and the sum)."""
        with vt.Table(self.path) as t:
            real = t._hist_raw
            for change in (lambda lo, hi, c, fl: (lo, hi, c + np.eye(64, dtype=np.uint64)[0] - np.eye(64, dtype=np.uint64)[1], fl), lambda lo, hi, c, fl: (lo + 1, hi, c, fl),
                           lambda lo, hi, c, fl: (lo, hi - 1, c, fl)):
                t._hist_raw = lambda name, change=change: (change(*real(name)) if name == "i" else real(name))
                with self.assertRaises(core.LayoutError):
                    t.verify()
            t._hist_raw = real
            t.verify()

    def test_rules_of_the_bucket_function(self):
        for lo, hi in ((0, 0), (0, 1), (-5, 70), (-2 ** 63, 2 ** 63 - 1), (5, 5 + 2 ** 58)):
            a = np.array([lo, hi, lo + (hi - lo) // 2], np.int64)
            got = hist.buckets_int(a, lo, hi)
            want = [((int(v) - lo) * 64) // (hi - lo + 1) for v in a]
            self.assertEqual(got.tolist(), want, (lo, hi))
        self.assertEqual(hist.buckets_float(np.array([0.0, 1.0, 0.5]), 0.0, 1.0).tolist(), [0, 63, 32])


if __name__ == "__main__":
    unittest.main()
