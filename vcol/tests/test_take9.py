import os
import sys
import tempfile
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from vcol import table as vt  # noqa: E402

from vcol import fast as _fast  # noqa: E402

HAVE_C = _fast.available()
BACKENDS = ("c", "python") if HAVE_C else ("python",)
TMP = os.environ.get("TMPDIR") or None


class TakeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP)
        r = np.random.default_rng(4)
        n = 400_000
        cls.src = {"cat": r.integers(0, 30, n).astype("i2"), "price": np.round(r.random(n) * 90, 2), "raw": r.random(n),
                   "id": np.arange(n, dtype=np.int64) * 3, "city": np.array(["a", "bb", "é"], dtype=object)[r.integers(0, 3, n)].tolist(),
                   "n": np.ma.MaskedArray(r.integers(0, 5, n), mask=r.random(n) < 0.2)}
        cls.path = cls.dir.name + "/t.vcol"
        cls.pathc = cls.dir.name + "/c.vcol"
        vt.write_table(cls.src, cls.path)
        vt.write_table(cls.src, cls.pathc, cluster_by="cat")

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def selections(self):
        r = np.random.default_rng(9)
        n = 400_000
        yield "one block", np.arange(100, 900)
        yield "few rows", np.array([5, 70000, 300000])
        yield "wide sparse", np.sort(r.choice(n, 500, replace=False))
        yield "wide unsorted with duplicates", r.integers(0, n, 20000)
        yield "dense", np.arange(0, n, 7)
        yield "reversed", np.arange(n - 1, n - 5000, -1)
        yield "empty", np.array([], dtype=np.int64)

    def check(self, path):
        for be in BACKENDS:
            with vt.Table(path, backend=be) as t:
                for label, rows in self.selections():
                    for name, col in self.src.items():
                        got = t.take(name, rows)
                        if isinstance(col, list):
                            self.assertEqual(got.tolist(), [col[i] for i in rows], (be, label, name))
                        elif isinstance(col, np.ma.MaskedArray):
                            self.assertTrue(np.array_equal(np.ma.getmaskarray(got), np.ma.getmaskarray(col)[rows]), (be, label, name))
                            ok = ~np.ma.getmaskarray(got)
                            self.assertTrue(np.array_equal(np.ma.getdata(got)[ok], np.ma.getdata(col)[rows][ok]), (be, label, name))
                        else:
                            self.assertTrue(np.array_equal(got, col[rows]), (be, label, name))

    def test_take_matches_the_source(self):
        self.check(self.path)

    def test_take_on_a_clustered_file(self):
        self.check(self.pathc)

    @unittest.skipUnless(HAVE_C, "C reader not available")
    def test_repeated_calls_on_one_open_table_agree(self):
        rows = np.random.default_rng(1).integers(0, 400_000, 3000)
        with vt.Table(self.path, backend="c") as t:
            first = [t.take(c, rows) for c in ("cat", "price", "city")]
            for _ in range(3):
                for c, f in zip(("cat", "price", "city"), first):
                    self.assertTrue(np.array_equal(t.take(c, rows), f))

    @unittest.skipUnless(HAVE_C, "C reader not available")
    def test_fetch_after_take_uses_consistent_dictionaries(self):
        with vt.Table(self.path, backend="c") as t:
            t.take("cat", np.arange(10))
            exp = np.flatnonzero(self.src["cat"] == 7)
            self.assertTrue(np.array_equal(t.fetch({"cat": 7}), exp))
            self.assertTrue(np.array_equal(t.fetch({"price": float(self.src["price"][3])}), np.flatnonzero(self.src["price"] == self.src["price"][3])))


if __name__ == "__main__":
    unittest.main()
