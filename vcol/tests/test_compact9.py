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

    @unittest.skipIf(sys.platform == "win32", "Windows cannot replace a file that readers have mapped")
    def test_background_compaction_and_open_readers(self):
        vt.write_table(self.d, self.path, level=1)
        with vt.Table(self.path) as t:                       # opened before the replacement: keeps reading the old file
            fut = vcol.compact_async(self.path, level=19)
            self.assertTrue(fut.result(timeout=300)["replaced"])
            self.same(t)
        with vt.Table(self.path) as t2:
            self.same(t2)

    def test_clustered_files_keep_their_key(self):
        vt.write_table(self.d, self.path, cluster_by="x")
        vcol.compact(self.path)
        with vt.Table(self.path) as t:
            self.assertEqual(t.cluster_key, "x")
            t.verify()
        self.assertEqual(os.listdir(self.dir.name), ["c.vcol"])

    def test_cli(self):
        vt.write_table(self.d, self.path, level=1)
        out = subprocess.run([sys.executable, "-m", "vcol", "compact", self.path], capture_output=True, text=True, cwd=ROOT)
        self.assertEqual(out.returncode, 0, out.stderr)
        self.assertIn("->", out.stdout)


class SmallProfileTests(unittest.TestCase):
    """profile="small": written fast, usable at once, re-encoded at level 19 in the background, byte-identical to writing at level 19."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(dir=TMP)
        self.d = data(120_000)

    def tearDown(self):
        self.dir.cleanup()

    def same(self, path, ref):
        with vcol.Table(path) as t:
            t.verify()
            got = t.read_all()
        for k, v in ref.items():
            if isinstance(v, np.ma.MaskedArray):
                self.assertTrue((np.ma.getmaskarray(got[k]) == np.ma.getmaskarray(v)).all())
                m = ~np.ma.getmaskarray(v)
                self.assertTrue((np.ma.getdata(got[k])[m] == np.ma.getdata(v)[m]).all(), k)
            else:
                self.assertTrue(np.array_equal(got[k], v), k)

    def test_write_table_small_equals_level_19(self):
        p, q = self.dir.name + "/small.vcol", self.dir.name + "/l19.vcol"
        r = vcol.write_table(self.d, p, profile="small")
        self.same(p, self.d)                                           # readable straight away (before or after the compaction replaced it)
        c = r["compaction"].result(timeout=300)
        vcol.write_table(self.d, q, level=19)
        self.assertTrue(c["replaced"] and c["bytes_after"] < c["bytes_before"])
        with open(p, "rb") as a, open(q, "rb") as b:
            self.assertEqual(a.read(), b.read())
        self.same(p, self.d)

    def test_level_and_clustering_are_kept(self):
        p = self.dir.name + "/c.vcol"
        r = vcol.write_table(self.d, p, profile="small", level=9, cluster_by="s")
        r["compaction"].result(timeout=300)
        with vcol.Table(p) as t:
            self.assertEqual(t.cluster_key, "s")
            t.verify()
        self.same(p, self.d)

    def test_stream_and_convert(self):
        from vcol import stream as vs
        p = self.dir.name + "/s.vcol"
        r = vs.write_stream(lambda: iter([{k: v[:50_000] for k, v in self.d.items()}, {k: v[50_000:] for k, v in self.d.items()}]), p, profile="small")
        self.assertTrue(r["compaction"].result(timeout=300)["replaced"])
        self.same(p, self.d)
        import pyarrow as pa
        import pyarrow.parquet as pq
        src = self.dir.name + "/a.parquet"
        pq.write_table(pa.table({"id": self.d["id"], "x": self.d["x"]}), src)
        dst = self.dir.name + "/a.vcol"
        out = vcol.convert.to_vcol(src, dst, profile="small") if hasattr(vcol, "convert") else None
        if out is None:
            from vcol import convert
            out = convert.to_vcol(src, dst, profile="small")
        self.assertIn("replaced", out["compaction"])
        with vcol.Table(dst) as t:
            t.verify()
            self.assertEqual(t.nrows, 120_000)

    def test_bad_uses_are_refused(self):
        p = self.dir.name + "/a.vcol"
        vcol.write_table(self.d, p)
        with self.assertRaises(ValueError):
            vcol.write_table(self.d, self.dir.name + "/b.vcol", profile="fast")
        with self.assertRaises(ValueError):
            vcol.append_table(p, self.d, profile="small")
        with self.assertRaises(ValueError):
            vt.compact(p, profile="small")

    def test_cli_convert(self):
        import pyarrow as pa
        import pyarrow.parquet as pq
        src = self.dir.name + "/a.parquet"
        pq.write_table(pa.table({"id": self.d["id"], "x": self.d["x"]}), src)
        dst = self.dir.name + "/a.vcol"
        r = subprocess.run([sys.executable, "-m", "vcol", "convert", src, dst, "--profile", "small"], capture_output=True, text=True, cwd=ROOT,
                           env=dict(os.environ, PYTHONPATH=ROOT))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("compacted:", r.stdout)


if __name__ == "__main__":
    unittest.main()
