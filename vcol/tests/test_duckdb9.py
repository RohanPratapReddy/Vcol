"""The DuckDB extension (duckdb/vcol_duckdb.c): read_vcol scans every column kind with projection pushdown, and lookup := {...} uses the file's own lookups.
Answers are compared with NumPy. Skipped when duckdb, a C compiler or make is missing."""
import decimal
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, ROOT)
import vcol  # noqa: E402

TMP = os.environ.get("TMPDIR") or None
try:
    import duckdb
except ImportError:
    duckdb = None


def build(out):
    if shutil.which("make") is None or shutil.which(os.environ.get("CC", "gcc")) is None:
        return None
    r = subprocess.run(["make", "-C", os.path.join(ROOT, "duckdb"), f"OUT={out}"], capture_output=True, text=True)
    p = os.path.join(out, "vcol.duckdb_extension")
    return p if r.returncode == 0 and os.path.exists(p) else None


@unittest.skipUnless(duckdb is not None and vcol.c_reader_available(), "duckdb or the C reader is not available")
class DuckExt(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP)
        ext = build(cls.dir.name + "/build")
        if ext is None:
            cls.dir.cleanup()
            raise unittest.SkipTest("the extension could not be built (no make or compiler)")
        n = 150_000
        r = np.random.default_rng(3)
        mask = r.random(n) < 0.1
        cls.n = n
        cls.cols = c = {
            "id": np.arange(n), "i2": r.integers(-3000, 3000, n).astype("i2"), "u1": r.integers(0, 255, n).astype("u1"), "u4": r.integers(0, 4 * 10 ** 9, n).astype("u4"),
            "f4": r.normal(size=n).astype("f4"), "f8": np.round(r.normal(size=n), 3), "flag": r.random(n) < 0.3,
            "city": np.array(["lima", "oslo", "quito", "δelta", "東京", "zz"], dtype=object)[r.integers(0, 6, n)],
            "ts": np.datetime64("2020-01-01T00:00:00", "s") + r.integers(0, 10 ** 8, n).astype("m8[s]"),
            "ns": np.datetime64("2020-01-01T00:00:00", "ns") + r.integers(0, 10 ** 15, n).astype("m8[ns]"),
            "money": np.round(r.random(n) * 1000, 2),
            "nul_i": np.ma.masked_array(r.integers(0, 50, n), mask=mask), "nul_s": np.ma.masked_array(np.array(["a", "b", "c"], dtype=object)[r.integers(0, 3, n)], mask=mask),
        }
        c["dec"] = np.array([decimal.Decimal(int(x)) / 100 for x in r.integers(0, 5000, n)], dtype=object)
        cls.path = cls.dir.name + "/t.vcol"
        vcol.write_table(c, cls.path, merge=[["city", "flag"]])
        cls.con = duckdb.connect(config={"allow_unsigned_extensions": "true"})
        cls.con.execute(f"LOAD '{ext}'")

    @classmethod
    def tearDownClass(cls):
        cls.con.close()
        cls.dir.cleanup()

    def ids(self, where, extra=""):
        w = f", lookup := {where}" if where else ""
        return sorted(x[0] for x in self.con.execute(f"SELECT id FROM read_vcol('{self.path}'{w}) {extra}").fetchall())

    def test_every_column_kind(self):
        got = self.con.execute(f"SELECT * FROM read_vcol('{self.path}') ORDER BY id").fetchnumpy()
        c = self.cols
        self.assertEqual(list(got), [k for k in c])                        # hidden merged-key and validity columns are not shown
        for k in ("id", "i2", "u1", "u4", "f4", "f8", "flag", "money"):
            self.assertTrue(np.array_equal(got[k], c[k]), k)
        self.assertEqual(got["city"].tolist(), c["city"].tolist())
        self.assertTrue(np.array_equal(got["ts"].astype("datetime64[s]"), c["ts"]))
        self.assertTrue(np.array_equal(got["ns"].astype("datetime64[ns]"), c["ns"]))
        for k in ("nul_i", "nul_s"):
            m = np.ma.getmaskarray(c[k])
            self.assertTrue(np.array_equal(np.ma.getmaskarray(got[k]), m), k)
            self.assertEqual(np.ma.getdata(got[k])[~m].tolist(), np.ma.getdata(c[k])[~m].tolist(), k)
        self.assertEqual([str(x) for x in got["dec"][:50]], [str(x) for x in c["dec"][:50]])

    def test_projection_and_aggregates(self):
        c = self.cols
        row = self.con.execute(f"SELECT count(*), sum(u4), count(nul_i) FROM read_vcol('{self.path}')").fetchone()
        self.assertEqual(row, (self.n, int(c["u4"].astype("i8").sum()), int((~np.ma.getmaskarray(c["nul_i"])).sum())))
        g = dict(self.con.execute(f"SELECT city, count(*) FROM read_vcol('{self.path}') GROUP BY city").fetchall())
        want = {k: int((c["city"] == k).sum()) for k in set(c["city"])}
        self.assertEqual(g, want)

    def test_lookup_equality(self):
        c = self.cols
        for cond, m in [("{'city': 'lima'}", c["city"] == "lima"), ("{'city': '東京', 'flag': true}", (c["city"] == "東京") & c["flag"]),
                        ("{'u1': 7}", c["u1"] == 7), ("{'i2': -5}", c["i2"] == -5), ("{'f8': 0.123}", c["f8"] == 0.123), ("{'money': 12.34}", c["money"] == 12.34),
                        ("{'ts': TIMESTAMP '2020-02-01 00:00:00'}", c["ts"] == np.datetime64("2020-02-01T00:00:00")),
                        ("{'city': 'nowhere'}", np.zeros(self.n, bool)), ("{'u1': 300}", np.zeros(self.n, bool)), ("{'u1': -1}", np.zeros(self.n, bool)),
                        ("{'money': 12.345}", np.zeros(self.n, bool)),
                        ("{'nul_i': NULL}", np.ma.getmaskarray(c["nul_i"])), ("{'nul_i': 7}", (np.ma.getdata(c["nul_i"]) == 7) & ~np.ma.getmaskarray(c["nul_i"])),
                        ("{'nul_s': 'a', 'city': 'oslo'}", (np.ma.getdata(c["nul_s"]) == "a") & ~np.ma.getmaskarray(c["nul_s"]) & (c["city"] == "oslo"))]:
            self.assertEqual(self.ids(cond), np.flatnonzero(m).tolist(), cond)

    def test_lookup_ranges(self):
        c = self.cols
        for cond, m in [("{'u4': [1000000000, 2000000000]}", (c["u4"] >= 1000000000) & (c["u4"] <= 2000000000)), ("{'i2': [NULL, -2990]}", c["i2"] <= -2990),
                        ("{'i2': [2990, NULL]}", c["i2"] >= 2990), ("{'f8': [0.5, 0.75]}", (c["f8"] >= 0.5) & (c["f8"] <= 0.75)),
                        ("{'money': [10.5, 11.5]}", (c["money"] >= 10.5) & (c["money"] <= 11.5)),
                        ("{'city': ['m', 'p']}", (c["city"] >= "m") & (c["city"] <= "p")), ("{'city': ['lima', 'lima']}", c["city"] == "lima"),
                        ("{'ts': [TIMESTAMP '2020-02-01', TIMESTAMP '2020-02-03']}", (c["ts"] >= np.datetime64("2020-02-01T00:00:00")) & (c["ts"] <= np.datetime64("2020-02-03T00:00:00"))),
                        ("{'u1': [10, 20], 'city': 'lima'}", (c["u1"] >= 10) & (c["u1"] <= 20) & (c["city"] == "lima")),
                        ("{'nul_i': [10, 20]}", (np.ma.getdata(c["nul_i"]) >= 10) & (np.ma.getdata(c["nul_i"]) <= 20) & ~np.ma.getmaskarray(c["nul_i"]))]:
            self.assertEqual(self.ids(cond), np.flatnonzero(m).tolist(), cond)

    def test_lookup_with_a_sql_filter_and_projection(self):
        c = self.cols
        got = self.con.execute(f"SELECT id, f8 FROM read_vcol('{self.path}', lookup := {{'city': 'lima'}}) WHERE f8 > 1 ORDER BY id").fetchall()
        m = (c["city"] == "lima") & (c["f8"] > 1)
        self.assertEqual([g[0] for g in got], np.flatnonzero(m).tolist())
        self.assertEqual(self.con.execute(f"SELECT count(*) FROM read_vcol('{self.path}', lookup := {{'city': 'lima'}})").fetchone()[0], int((c["city"] == "lima").sum()))

    def test_errors(self):
        for q in (f"SELECT * FROM read_vcol('{self.path}', lookup := {{'nope': 1}})", f"SELECT * FROM read_vcol('{self.path}', lookup := {{'city': 5}})",
                  f"SELECT * FROM read_vcol('{self.path}', lookup := 5)", "SELECT * FROM read_vcol('/does/not/exist.vcol')"):
            with self.assertRaises(duckdb.Error):
                self.con.execute(q).fetchall()
        bad = self.dir.name + "/bad.vcol"
        data = bytearray(open(self.path, "rb").read())
        data[len(data) // 2] ^= 0xFF
        open(bad, "wb").write(bytes(data))
        with self.assertRaises(duckdb.Error):
            self.con.execute(f"SELECT * FROM read_vcol('{bad}')").fetchall()


if __name__ == "__main__":
    unittest.main()
