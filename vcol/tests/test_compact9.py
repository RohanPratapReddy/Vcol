import os
import subprocess
import sys
import tempfile
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, ROOT)
import vcol  # noqa: E402
from vcol import table as vt  # noqa: E402

TMP = os.environ.get("TMPDIR", tempfile.gettempdir())


def data(n=200_000, seed=2):
    rng = np.random.default_rng(seed)
    words = np.array(["alpha", "beta", "gamma", "delta", "éclair", ""], dtype=object)
    x = rng.normal(size=n)
    return {"id": np.arange(n), "x": x, "s": words[rng.integers(0, 6, n)], "m": np.ma.masked_array(rng.integers(0, 50, n), mask=rng.random(n) < 0.1)}


class CompactTests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(dir=TMP)
        self.path = os.path.join(self.dir.name, "c.vcol")
        self.d = data()

    def tearDown(self):
        self.dir.cleanup()

    def same(self, t):
        for k, v in self.d.items():
            got = t.column(k)
            if isinstance(v, np.ma.MaskedArray):
                self.assertTrue(np.array_equal(np.ma.getmaskarray(got), np.ma.getmaskarray(v)))
                self.assertTrue(np.array_equal(np.ma.getdata(got)[~v.mask], np.ma.getdata(v)[~v.mask]))
            else:
                self.assertTrue(np.array_equal(got, v), k)

    def test_compact_makes_the_file_smaller_and_keeps_every_value(self):
        vt.write_table(self.d, self.path, level=1)
        r = vcol.compact(self.path, level=19)
        self.assertTrue(r["replaced"])
        self.assertLess(r["bytes_after"], r["bytes_before"])
        self.assertEqual(os.path.getsize(self.path), r["bytes_after"])
        with vt.Table(self.path) as t:
            t.verify()
            self.same(t)
        self.assertEqual([f for f in os.listdir(self.dir.name) if f != "c.vcol"], [])

    def test_a_file_that_cannot_shrink_is_left_alone(self):
        vt.write_table(self.d, self.path, level=19)
        before = open(self.path, "rb").read()
        r = vcol.compact(self.path, level=19)
        self.assertFalse(r["replaced"])
        self.assertEqual(open(self.path, "rb").read(), before)
        self.assertEqual(os.listdir(self.dir.name), ["c.vcol"])

    def test_background_compaction_and_open_readers(self):
        vt.write_table(self.d, self.path, level=1)
        with vt.Table(self.path) as t:                       # opened before the replacement: keeps reading the old file
            fut = vcol.compact_async(self.path, level=19)
            self.assertTrue(fut.result(timeout=300)["replaced"])
            self.same(t)
        with vt.Table(self.path) as t2:
            self.same(t2)

    def test_clustered_files_are_refused_and_untouched(self):
        vt.write_table(self.d, self.path, cluster_by="x")
        before = open(self.path, "rb").read()
        with self.assertRaises(vcol.LayoutError):
            vcol.compact(self.path)
        self.assertEqual(open(self.path, "rb").read(), before)
        self.assertEqual(os.listdir(self.dir.name), ["c.vcol"])

    def test_cli(self):
        vt.write_table(self.d, self.path, level=1)
        out = subprocess.run([sys.executable, "-m", "vcol", "compact", self.path], capture_output=True, text=True, cwd=ROOT)
        self.assertEqual(out.returncode, 0, out.stderr)
        self.assertIn("->", out.stdout)


if __name__ == "__main__":
    unittest.main()
