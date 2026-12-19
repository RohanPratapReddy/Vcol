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


@unittest.skipUnless(fast.available() and fast.writer_available(), "the C engine needs libvcol9.so and libzstd")
class EngineMergeKinds(unittest.TestCase):
    """Nullable, datetime and decimal components in datasets (float components are answered by the Python layer of a single file only)."""

    def test_segments_with_nullable_datetime_and_decimal_components(self):
        import decimal
        D = decimal.Decimal
        with tempfile.TemporaryDirectory(dir=TMP) as d:
            ds = eng.Dataset.create(d + "/ds")
            parts = []
            for k in range(3):
                r = np.random.default_rng(40 + k)
                n = 5000
                part = {"s": np.ma.masked_array(NAMES[r.integers(0, 4 + k, n)], mask=r.random(n) < 0.2),
                        "n": np.ma.masked_array(r.integers(-3 + k, 9 + 2 * k, n).astype("i4"), mask=r.random(n) < 0.2),
                        "t": np.where(r.random(n) < 0.1, np.datetime64("NaT"), np.datetime64("2024-01-01", "s") + r.integers(0, 6 + 3 * k, n).astype("m8[s]")),
                        "p": np.array([D(int(x)).scaleb(-2) for x in r.integers(0, 6 + k, n)], dtype=object), "v": np.arange(k * n, (k + 1) * n)}
                ds.append(part, merge=[["s", "n"], ["t", "s"], ["p", "n"]])
                parts.append(part)
            allc = {c: (np.ma.concatenate([p[c] for p in parts]) if isinstance(parts[0][c], np.ma.MaskedArray) else np.concatenate([p[c] for p in parts])) for c in parts[0]}
            with ds.reader(workers=3) as rd:
                cases = [{"s": "c1", "n": 2}, {"s": None, "n": 2}, {"s": "c2", "n": None}, {"s": None, "n": None}, {"s": "c1", "n": 99},
                         {"t": np.datetime64("2024-01-01T00:00:03"), "s": "c0"}, {"t": None, "s": "c1"}, {"t": np.datetime64("2030-01-01T00:00:00"), "s": "c1"},
                         {"p": D("0.03"), "n": 1}, {"p": D("0.03"), "n": None}, {"p": D("0.037"), "n": 1}]
                for cond in cases:
                    m = np.ones(len(allc["v"]), bool)
                    for c, v in cond.items():
                        a = allc[c]
                        if isinstance(a, np.ma.MaskedArray):
                            mk = np.ma.getmaskarray(a)
                            m &= mk if v is None else (~mk & (np.ma.getdata(a) == v))
                        elif a.dtype.kind == "M":
                            m &= np.isnat(a) if v is None else (a == v)
                        else:
                            m &= np.array([x == v for x in a])
                    want = allc["v"][m]
                    got = rd.select(["v"], dict(cond))["v"]
                    self.assertTrue(np.array_equal(np.sort(got), want), cond)
                    self.assertEqual(rd.count(dict(cond)), len(want), cond)


if __name__ == "__main__":
    unittest.main()
