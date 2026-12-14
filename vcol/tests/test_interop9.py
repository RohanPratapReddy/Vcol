import os
import sys
import tempfile
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import vcol  # noqa: E402

try:
    import pyarrow as pa
except ImportError:                                  # pragma: no cover
    pa = None
try:
    import pandas as pd
except ImportError:                                  # pragma: no cover
    pd = None
try:
    import polars as pl
except ImportError:                                  # pragma: no cover
    pl = None
try:
    import duckdb
except ImportError:                                  # pragma: no cover
    duckdb = None
TMP = os.environ.get("TMPDIR", tempfile.gettempdir())


def frame(n=30_000, seed=6):
    rng = np.random.default_rng(seed)
    words = np.array(["lima", "oslo", "quito", "δelta", "日本語"], dtype=object)
    s = words[rng.integers(0, 5, n)].copy()
    s[rng.random(n) < 0.1] = None
    return {"id": np.arange(n), "x": rng.normal(size=n), "city": s, "ok": rng.random(n) < 0.5,
            "n": np.ma.masked_array(rng.integers(0, 9, n), mask=rng.random(n) < 0.2),
            "when": np.datetime64("2021-03-04", "us") + rng.integers(0, 10 ** 10, n).astype("m8[us]")}


@unittest.skipIf(pa is None or pd is None, "needs pyarrow and pandas")
class PandasTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP)
        cls.path = os.path.join(cls.dir.name, "t.vcol")
        cls.d = frame()
        vcol.write_table(cls.d, cls.path)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def test_read_pandas_values_dtypes_and_nulls(self):
        df = vcol.read(self.path)
        self.assertEqual(list(df.columns), list(self.d))
        self.assertTrue(np.array_equal(df["id"].to_numpy(), self.d["id"]))
        self.assertTrue(np.array_equal(df["x"].to_numpy(), self.d["x"]))
        self.assertEqual(df["city"].isna().tolist(), [v is None for v in self.d["city"].tolist()])               # pandas shows a null as NaN
        self.assertEqual(df["city"].dropna().tolist(), [v for v in self.d["city"].tolist() if v is not None])
        self.assertEqual(str(df["n"].dtype), "Int64")                         # nulls -> nullable integer, not float
        self.assertEqual(df["n"].isna().tolist(), self.d["n"].mask.tolist())
        self.assertEqual(df["ok"].dtype, bool)
        self.assertEqual(df["when"].to_numpy().astype("M8[us]").tolist(), self.d["when"].tolist())

    def test_text_modes(self):
        for mode in ("object", "category", "string"):
            df = vcol.read(self.path, columns=["city"], text=mode)
            self.assertEqual(df["city"].isna().tolist(), [v is None for v in self.d["city"].tolist()], mode)
            self.assertEqual(df["city"].dropna().astype(object).tolist(), [v for v in self.d["city"].tolist() if v is not None], mode)
        self.assertEqual(str(vcol.read(self.path, columns=["city"], text="category")["city"].dtype), "category")

    def test_where_filter_equals_a_pandas_filter(self):
        full = vcol.read(self.path)
        got = vcol.read(self.path, columns=["id", "city", "n"], where={"city": "oslo", "ok": True})
        want = full[(full["city"] == "oslo") & full["ok"]][["id", "city", "n"]]
        self.assertEqual(got["id"].tolist(), want["id"].tolist())
        self.assertEqual(got["n"].isna().tolist(), want["n"].isna().tolist())
        nulls = vcol.read(self.path, columns=["id"], where={"city": None})
        self.assertEqual(nulls["id"].tolist(), full[full["city"].isna()]["id"].tolist())

    def test_dataframe_round_trip(self):
        df = vcol.read(self.path)
        out = os.path.join(self.dir.name, "rt.vcol")
        vcol.write(df, out)
        back = vcol.read(out)
        pd.testing.assert_frame_equal(df, back)

    def test_nan_and_index_handling(self):
        df = pd.DataFrame({"a": [1.0, float("nan"), 3.0], "b": ["x", None, "z"]}, index=[10, 20, 30])
        p = os.path.join(self.dir.name, "n.vcol")
        vcol.write(df, p)
        self.assertEqual(vcol.read(p)["a"].isna().tolist(), [False, True, False])
        vcol.write(df, p, nan_as_null=False)
        self.assertTrue(np.isnan(vcol.read(p, engine="numpy")["a"][1]))        # a value, not a null
        self.assertFalse(np.ma.is_masked(vcol.read(p, engine="numpy")["a"]))
        vcol.write(df, p, index=True)
        self.assertEqual(vcol.read(p)["index"].tolist(), [10, 20, 30])

    def test_categorical_and_unsupported(self):
        p = os.path.join(self.dir.name, "c.vcol")
        df = pd.DataFrame({"k": pd.Categorical(["a", "b", "a", None]), "t": pd.to_datetime(["2020-01-01"] * 4).tz_localize("UTC")})
        with self.assertRaises(Exception) as cm:
            vcol.write(df, p)
        self.assertIn("unsupported", str(cm.exception))
        vcol.write(df, p, skip_unsupported=True)
        k = vcol.read(p)["k"]
        self.assertEqual(k.dropna().tolist(), ["a", "b", "a"])
        self.assertEqual(k.isna().tolist(), [False, False, False, True])

    def test_table_methods_and_arrow_stream(self):
        with vcol.Table(self.path) as t:
            self.assertEqual(len(t.to_pandas(["id"])), len(self.d["id"]))
            tbl = pa.table(t)                                                 # Arrow PyCapsule interface
            self.assertEqual(tbl.num_rows, len(self.d["id"]))
            self.assertEqual(tbl["city"].to_pylist(), self.d["city"].tolist())

    def test_engines(self):
        arr = vcol.read(self.path, engine="arrow", columns=["id", "city"])
        self.assertTrue(pa.types.is_dictionary(arr["city"].type))
        npd = vcol.read(self.path, engine="numpy", columns=["id", "n"], where={"ok": True})
        self.assertTrue(np.array_equal(npd["id"], self.d["id"][self.d["ok"]]))
        with self.assertRaises(ValueError):
            vcol.read(self.path, engine="excel")


@unittest.skipIf(pa is None or pl is None, "needs pyarrow and polars")
class PolarsTests(unittest.TestCase):
    def test_polars_round_trip_and_stream(self):
        with tempfile.TemporaryDirectory(dir=TMP) as d:
            p = os.path.join(d, "p.vcol")
            df = pl.DataFrame({"id": [1, 2, 3], "s": ["a", None, "c"], "v": [1.5, None, 2.5]})
            vcol.write(df, p)
            back = vcol.read(p, engine="polars")
            self.assertEqual(back.to_dict(as_series=False), df.to_dict(as_series=False))
            with vcol.Table(p) as t:
                self.assertEqual(pl.DataFrame(t).to_dict(as_series=False), df.to_dict(as_series=False))      # PyCapsule interface
                self.assertEqual(t.to_polars(where={"id": 3}).to_dict(as_series=False), {"id": [3], "s": ["c"], "v": [2.5]})


@unittest.skipIf(pa is None or duckdb is None, "needs pyarrow and duckdb")
class DuckDBTests(unittest.TestCase):
    def test_sql_over_a_vcol_file(self):
        with tempfile.TemporaryDirectory(dir=TMP) as d:
            p = os.path.join(d, "q.vcol")
            vcol.write_table({"g": np.array(["a", "b", "a", "c"], dtype=object), "v": np.array([1, 2, 3, 4])}, p)
            tbl = vcol.read(p, engine="arrow", text="string")
            assert tbl.num_rows == 4
            r = duckdb.sql("select g, sum(v) as s from tbl group by g order by g").fetchall()
            self.assertEqual(r, [("a", 4), ("b", 2), ("c", 4)])


if __name__ == "__main__":
    unittest.main()
