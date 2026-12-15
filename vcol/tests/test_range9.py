"""Range predicates (vcol.Range): between / at least / below on numbers, dates, scaled decimals, bools and text, on single files and datasets."""
import os
import sys
import tempfile
import unittest

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import vcol  # noqa: E402
from vcol import engine as eng  # noqa: E402
from vcol import fast  # noqa: E402
from vcol import table as vt  # noqa: E402

TMP = os.environ.get("TMPDIR") or None
HAVE = fast.available() and fast.writer_available()
R = vcol.Range


def make(n=120_000, seed=3):
    r = np.random.default_rng(seed)
    words = np.array(["", "a", "ab", "b", "bb", "é", "日本", "zz", "m" * 40], dtype=object)
    f = r.normal(size=n)
    f[::777] = np.nan
    f[5::901] = -0.0
    f[6::901] = 0.0
    day = np.datetime64("2024-01-01", "D") + r.integers(0, 400, n).astype("timedelta64[D]")
    ts = np.datetime64("2024-01-01T00:00:00", "s") + r.integers(0, 86400 * 30, n).astype("timedelta64[s]")
    ts[::1000] = np.datetime64("NaT")
    masked = np.ma.MaskedArray(r.integers(0, 100, n), mask=r.random(n) < 0.15)
    return {"i": r.integers(-1000, 1000, n).astype("i8"), "f": f, "f4": r.normal(size=n).astype("f4"), "u1": r.integers(0, 200, n).astype("u1"),
            "i2": r.integers(-300, 300, n).astype("i2"), "t": words[r.integers(0, len(words), n)], "d": day, "ts": ts,
            "price": np.round(r.random(n) * 100, 2), "flag": r.random(n) < 0.3, "m": masked, "sorted": np.sort(r.integers(0, 9000, n)).astype("i4"),
            "few": r.choice([1.5, 2.5, 7.0], n)}


def want(cols, k, rg):
    a = cols[k]
    ok = np.ones(len(a), bool)
    if isinstance(a, np.ma.MaskedArray):
        ok &= ~np.ma.getmaskarray(a)
        a = np.ma.getdata(a)
    if a.dtype.kind == "f":
        ok &= ~np.isnan(a)
    if a.dtype.kind == "M":
        ok &= a != np.datetime64("NaT")
        conv = lambda x: np.datetime64(x, np.datetime_data(a.dtype)[0])
    else:
        conv = lambda x: x
    if rg.lo is not None:
        ok &= (a > conv(rg.lo)) if rg.lo_open else (a >= conv(rg.lo))
    if rg.hi is not None:
        ok &= (a < conv(rg.hi)) if rg.hi_open else (a <= conv(rg.hi))
    return np.nonzero(ok)[0].tolist()


CHECKS = [
    ("i", R(lo=-5, hi=5)), ("i", R(lo=-5, hi=5, lo_open=True, hi_open=True)), ("i", R(lo=999)), ("i", R(hi=-1000)), ("i", R(lo=2.5, hi=7.5)),
    ("i", R(lo=-2.5, hi=-0.5, lo_open=True)), ("i", R(lo=10 ** 30)), ("i", R(hi=-10 ** 30)), ("i", R(lo=-10 ** 30, hi=0)), ("i", R(lo=5, hi=4)),
    ("f", R(lo=-0.5, hi=0.5)), ("f", R(lo=0.0, hi=0.0)), ("f", R(lo=-0.0, hi=0.0, lo_open=True)), ("f", R(hi=-3)), ("f", R(lo=float("-inf"), hi=float("inf"))),
    ("f4", R(lo=-0.25, hi=0.75)), ("u1", R(lo=250)), ("u1", R(lo=10, hi=20, hi_open=True)), ("u1", R(lo=-5, hi=3)), ("u1", R(lo=199, lo_open=True)),
    ("i2", R(lo=-300, hi=299)), ("i2", R(lo=100000)), ("few", R(lo=2, hi=5)), ("few", R(lo=1.5, lo_open=True, hi=7.0)),
    ("t", R(lo="a", hi="b")), ("t", R(lo="ab", lo_open=True)), ("t", R(hi="b", hi_open=True)), ("t", R(lo="zzz")), ("t", R(lo="")), ("t", R(hi="")),
    ("t", R(lo="é", hi="日本")), ("t", R(lo="m" * 40, hi="m" * 41)),
    ("d", R(lo=np.datetime64("2024-03-01"), hi=np.datetime64("2024-03-31"))), ("d", R(lo="2024-06-01", hi_open=True, hi="2024-06-15")),
    ("ts", R(lo=np.datetime64("2024-01-10T00:00:00"), hi=np.datetime64("2024-01-11T00:00:00"))), ("ts", R(hi=np.datetime64("2024-01-02T00:00:00"))),
    ("price", R(lo=10.5, hi=10.99)), ("price", R(lo=99.995)), ("price", R(hi=0.004)), ("price", R(lo=10.005, hi=10.015)),
    ("flag", R(lo=1)), ("flag", R(hi=0)), ("m", R(lo=10, hi=20)), ("m", R(hi=0)), ("sorted", R(lo=100, hi=200)), ("sorted", R(lo=8999, lo_open=True)), ("sorted", R(hi=0)),
    ("sorted", R(lo=4500, hi=4500)), ("sorted", R(lo=-1, hi=100000)),
]


@unittest.skipUnless(HAVE, "C extension not available")
class RangeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP)
        cls.cols = make()
        cls.path = cls.dir.name + "/t.vcol"
        vt.write_table(cls.cols, cls.path)
        vt.write_table(cls.cols, cls.dir.name + "/c.vcol", cluster_by="i")

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def check_table(self, path, backend):
        with vt.Table(path, backend=backend) as t:
            for k, rg in CHECKS:
                got = sorted(int(x) for x in t.fetch({k: rg}))
                self.assertEqual(got, want(self.cols, k, rg), (k, rg, backend))

    def test_single_file_c_reader(self):
        self.check_table(self.path, "c")

    def test_clustered_file(self):
        self.check_table(self.dir.name + "/c.vcol", "c")

    def test_reference_reader(self):
        self.check_table(self.path, "python")

    def test_dataset_reader_with_and_without_heap(self):
        ds = eng.Dataset.create(self.dir.name + "/ds")
        half = len(self.cols["i"]) // 2
        first = {k: v[:half] for k, v in self.cols.items()}
        second = {k: v[half:] for k, v in self.cols.items()}
        ds.append(first)
        ds.append(second)                                   # two segments with their own string tables and dictionaries
        for cache in (0, 64):
            with ds.reader(workers=3, cache_mb=cache) as rd:
                for k, rg in CHECKS:
                    self.assertEqual(rd.rows({k: rg}).tolist(), want(self.cols, k, rg), (k, rg, cache))

    def test_several_conditions_and_equality_next_to_a_range(self):
        c = self.cols
        with vt.Table(self.path) as t:
            got = sorted(int(x) for x in t.fetch({"i": R(lo=0, hi=300), "t": "b", "flag": True}))
            m = (c["i"] >= 0) & (c["i"] <= 300) & (c["t"] == "b") & c["flag"]
            self.assertEqual(got, np.nonzero(m)[0].tolist())
            got = sorted(int(x) for x in t.fetch({"t": R(lo="a", hi="bb"), "u1": R(lo=50, hi=60), "f": R(hi=0.0)}))
            m = (c["t"] >= "a") & (c["t"] <= "bb") & (c["u1"] >= 50) & (c["u1"] <= 60) & (c["f"] <= 0.0)
            self.assertEqual(got, np.nonzero(m)[0].tolist())

    def test_where_in_read(self):
        df = vcol.read(self.path, engine="numpy", columns=["i", "u1"], where={"i": R(lo=900), "u1": R(hi=9)})
        c = self.cols
        m = (c["i"] >= 900) & (c["u1"] <= 9)
        self.assertEqual(df["i"].tolist(), c["i"][m].tolist())

    def test_bad_ranges_are_errors_not_empty_answers(self):
        with vt.Table(self.path) as t:
            with self.assertRaises(ValueError):
                R()
            with self.assertRaises(Exception):
                t.fetch({"i": R(lo="a")})                   # a text bound on a number
            with self.assertRaises(Exception):
                t.fetch({"t": R(lo=5)})                     # a number on text
            with self.assertRaises(Exception):
                t.fetch({"d": R(lo=5.5)})


if __name__ == "__main__":
    unittest.main()
