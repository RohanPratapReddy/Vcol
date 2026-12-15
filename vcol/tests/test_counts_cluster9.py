"""Value counts (optional kind 8), the recorded clustering key (kind 9), append and compact of clustered files."""
import os
import sys
import tempfile
import unittest

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import vcol  # noqa: E402
from vcol import core, fast  # noqa: E402
from vcol import table as vt  # noqa: E402

TMP = os.environ.get("TMPDIR") or None
HAVE = fast.available() and fast.writer_available()
R = vcol.Range


def make(n=90_000, seed=8):
    r = np.random.default_rng(seed)
    words = np.array(["red", "green", "blue", "cyan", "", "é"], dtype=object)
    return {"k": r.integers(0, 300, n).astype("i4"), "w": words[r.integers(0, len(words), n)], "f": np.round(r.normal(size=n), 1),
            "m": np.ma.MaskedArray(r.integers(0, 9, n), mask=r.random(n) < 0.1), "id": np.arange(n, dtype="i8")}


@unittest.skipUnless(HAVE, "C extension not available")
class CountTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP)
        cls.cols = make()
        cls.path = cls.dir.name + "/t.vcol"
        vt.write_table(cls.cols, cls.path)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def test_counts_are_recorded_and_used(self):
        c = self.cols
        with vt.Table(self.path) as t:
            t.verify()
            self.assertEqual(t.count({"k": 7}), int((c["k"] == 7).sum()))
            self.assertEqual(t.count({"k": 7000}), 0)
            self.assertEqual(t.count({"w": "red"}), int((c["w"] == "red").sum()))
            self.assertEqual(t.count({"w": "zzz"}), 0)
            self.assertEqual(t.count({"f": 0.3}), int((c["f"] == 0.3).sum()))
            self.assertEqual(t.count({"k": R(lo=10, hi=19)}), int(((c["k"] >= 10) & (c["k"] <= 19)).sum()))
            self.assertEqual(t.count({"w": R(lo="b", hi="d")}), int(((c["w"] >= "b") & (c["w"] <= "d")).sum()))
            self.assertEqual(t.count({"k": 7, "w": "red"}), int(((c["k"] == 7) & (c["w"] == "red")).sum()))
            m = np.ma.getdata(c["m"])[~np.ma.getmaskarray(c["m"])]
            self.assertEqual(t.count({"m": 3}), int((m == 3).sum()))              # nullable: nulls are not counted
            self.assertEqual(t.count({"m": None}), int(np.ma.getmaskarray(c["m"]).sum()))
            fast_flag = t.r.f.count({"k": 7})[1]
            self.assertTrue(fast_flag)                                           # answered from the counts, not by scanning
            self.assertFalse(t.r.f.count({"id": 5})[1])                          # a column with no dictionary is scanned

    def test_reference_reader_counts(self):
        with vt.Table(self.path, backend="python") as t:
            self.assertEqual(t.count({"k": 7}), int((self.cols["k"] == 7).sum()))

    def test_tampered_counts_are_rejected(self):
        r = core.Reader(self.path)
        e = [x for x in r.optional if x["kind"] == 8][0]
        raw = bytearray(open(self.path, "rb").read())
        raw[r.base + e["off"]] ^= 1
        bad = self.dir.name + "/bad.vcol"
        open(bad, "wb").write(raw)
        with self.assertRaises(Exception):
            vt.Table(bad).verify()


@unittest.skipUnless(HAVE, "C extension not available")
class ClusteredTests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(dir=TMP)
        self.cols = make()
        self.path = self.dir.name + "/c.vcol"
        vt.write_table(self.cols, self.path, cluster_by="k")

    def tearDown(self):
        self.dir.cleanup()

    def test_key_is_recorded(self):
        with vt.Table(self.path) as t:
            self.assertEqual(t.cluster_key, "k")
            t.verify()
        with vt.Table(self.path, backend="python") as t:
            self.assertEqual(t.cluster_key, "k")
        plain = self.dir.name + "/p.vcol"
        vt.write_table(self.cols, plain)
        with vt.Table(plain) as t:
            self.assertIsNone(t.cluster_key)

    def test_append_keeps_the_clustering_and_the_row_order(self):
        more = make(n=5000, seed=99)
        res = vt.append_table(self.path, more)
        self.assertEqual(res["rows"], 95_000)
        full = {k: (np.ma.concatenate([self.cols[k], more[k]]) if isinstance(self.cols[k], np.ma.MaskedArray) else np.concatenate([self.cols[k], more[k]])) for k in self.cols}
        with vt.Table(self.path) as t:
            t.verify()
            self.assertEqual(t.cluster_key, "k")
            self.assertEqual(t.nrows, 95_000)
            self.assertEqual(t.column("id").tolist(), full["id"].tolist())
            self.assertEqual(t.column("w").tolist(), full["w"].tolist())
            self.assertEqual(sorted(t.fetch({"k": 7})), np.nonzero(full["k"] == 7)[0].tolist())

    def test_compact_keeps_the_clustering(self):
        before = os.path.getsize(self.path)
        out = vt.compact(self.path, level=19)
        with vt.Table(self.path) as t:
            t.verify()
            self.assertEqual(t.cluster_key, "k")
            self.assertEqual(t.column("id").tolist(), self.cols["id"].tolist())
        self.assertLessEqual(os.path.getsize(self.path), before)
        self.assertIn("replaced", out)


if __name__ == "__main__":
    unittest.main()
