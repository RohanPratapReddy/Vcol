"""Merged-key columns (SPEC section 17) in datasets: segments of one dataset carry keys built from their own dictionaries (other radices, other column
names); the engine turns a condition on all columns of a group into one equality on each segment's own key. Answers are compared with NumPy."""
import os
import sys
import tempfile
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import vcol  # noqa: E402
from vcol import engine as eng, fast  # noqa: E402

TMP = os.environ.get("TMPDIR", tempfile.gettempdir())
NAMES = np.array(["c%d" % i for i in range(40)], dtype=object)
CITIES = np.array(["t%d" % i for i in range(40)], dtype=object)


def batch(k, n=6000):
    rng = np.random.default_rng(100 + k)
    return {"país": NAMES[rng.integers(0, 5 + 2 * k, n)], "city": CITIES[rng.integers(0, 7 + 3 * k, n)], "year": rng.integers(1990 + k, 2000 + 3 * k, n).astype("i4"),
            "flag": rng.random(n) < 0.5, "v": np.arange(k * n, (k + 1) * n)}


@unittest.skipUnless(fast.available() and fast.writer_available(), "the C engine needs libvcol9.so and libzstd")
class EngineMerge(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(dir=TMP)
        self.path = self.dir.name + "/ds"

    def tearDown(self):
        self.dir.cleanup()

    def build(self, merge, n=4):
        ds = eng.Dataset.create(self.path)
        self.parts = [batch(k) for k in range(n)]
        for p in self.parts:
            ds.append(p, merge=merge)
        self.all = {c: np.concatenate([p[c] for p in self.parts]) for c in self.parts[0]}
        return ds

    def want(self, **cond):
        m = np.ones(len(self.all["v"]), bool)
        for c, v in cond.items():
            m &= self.all[c] == v
        return self.all["v"][m]

    def check(self, rd, **cond):
        got = rd.select(["v"], dict(cond))["v"]
        self.assertTrue(np.array_equal(np.sort(got), self.want(**cond)), cond)
        self.assertEqual(rd.count(dict(cond)), len(self.want(**cond)), cond)

    def test_segments_with_different_radices_and_every_component_kind(self):
        ds = self.build([["país", "city"], ["city", "year", "flag"]])
        with ds.reader(workers=3) as rd:
            for c, t, y, f in [("c1", "t2", 1995, True), ("c4", "t6", 1999, False), ("c0", "t0", 1990, True), ("c9", "t12", 2005, False)]:
                self.check(rd, **{"país": c, "city": t})
                self.check(rd, city=t, year=y, flag=f)
                self.check(rd, **{"país": c, "city": t, "year": y})                     # a group is covered only in part: the plain conditions
                self.check(rd, **{"país": c, "city": t, "year": y, "flag": f})          # both groups, one shared column: the first group is used
            self.check(rd, **{"país": "nowhere", "city": "t1"})                          # a value no segment has
            self.check(rd, city="t1", year=1800, flag=True)                             # outside the minimum and radix of every segment
            self.check(rd, **{"país": "c1"})

    def test_mixed_with_a_range_and_a_container_segment(self):
        ds = self.build([["país", "city"]], n=2)
        c = self.dir.name + "/c.vcol"
        extra = batch(7)
        vcol.write_table(extra, c, merge=[["país", "city"]])
        vcol.append_chunk(c, batch(8))
        ds.append_container(c)
        self.parts += [extra, batch(8)]
        self.all = {k: np.concatenate([p[k] for p in self.parts]) for k in self.parts[0]}
        with ds.reader(workers=2) as rd:
            for cc, t in [("c1", "t2"), ("c10", "t3"), ("c3", "t18")]:
                self.check(rd, **{"país": cc, "city": t})
            got = rd.select(["v"], {"país": "c1", "city": "t2", "year": vcol.Range(lo=1995, hi=2003)})["v"]
            m = (self.all["país"] == "c1") & (self.all["city"] == "t2") & (self.all["year"] >= 1995) & (self.all["year"] <= 2003)
            self.assertTrue(np.array_equal(np.sort(got), self.all["v"][m]))

    def test_segments_must_merge_the_same_columns(self):
        ds = self.build([["país", "city"]], n=1)
        with self.assertRaises(eng.SchemaError):
            ds.append(batch(1), merge=[["país", "year"]])
        with self.assertRaises(eng.SchemaError):
            ds.append(batch(1))


if __name__ == "__main__":
    unittest.main()
