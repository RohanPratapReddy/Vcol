import io
import os
import sys
import tempfile
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(HERE)), "vcol"))          # a source checkout of vcol next to this package
import vcolio  # noqa: E402

try:
    import pandas as pd
except ImportError:                                   # pragma: no cover
    pd = None
try:
    import polars as pl
except ImportError:                                   # pragma: no cover
    pl = None
TMP = os.environ.get("TMPDIR", tempfile.gettempdir())


def data(n=20_000, seed=1):
    rng = np.random.default_rng(seed)
    w = np.array(["lima", "oslo", "quito", "δelta"], dtype=object)
    return {"id": np.arange(n), "x": rng.normal(size=n), "city": w[rng.integers(0, 4, n)], "n": np.ma.masked_array(rng.integers(0, 9, n), mask=rng.random(n) < 0.2)}


class JsonShapedTests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(dir=TMP)
        self.path = os.path.join(self.dir.name, "t.vcol")
        self.d = data()

    def tearDown(self):
        self.dir.cleanup()

    def test_dump_load_and_dumps_loads_agree(self):
        vcolio.dump(self.d, self.path)
        blob = vcolio.dumps(self.d)
        with open(self.path, "rb") as f:
            self.assertEqual(f.read(), blob)                                  # same bytes, whichever way they were produced
        a, b = vcolio.load(self.path, engine="numpy"), vcolio.loads(blob, engine="numpy")
        for k in self.d:
            self.assertTrue(np.array_equal(np.ma.getmaskarray(a[k]), np.ma.getmaskarray(b[k])))
            self.assertTrue(np.array_equal(np.ma.getdata(a[k])[~np.ma.getmaskarray(a[k])], np.ma.getdata(b[k])[~np.ma.getmaskarray(b[k])]))
        self.assertEqual(a["city"].tolist(), self.d["city"].tolist())

    def test_file_objects(self):
        buf = io.BytesIO()
        vcolio.dump(self.d, buf)
        buf.seek(0)
        r = vcolio.load(buf, engine="numpy", columns=["id"])
        self.assertTrue(np.array_equal(r["id"], self.d["id"]))
        with open(self.path, "wb") as f:
            vcolio.dump(self.d, f)
        with open(self.path, "rb") as f:
            self.assertEqual(len(vcolio.load(f, engine="numpy")["id"]), len(self.d["id"]))

    def test_where_and_columns(self):
        vcolio.dump(self.d, self.path)
        r = vcolio.load(self.path, engine="numpy", columns=["id", "city"], where={"city": "oslo"})
        want = np.flatnonzero(self.d["city"] == "oslo")
        self.assertTrue(np.array_equal(r["id"], want))
        self.assertEqual(set(r["city"].tolist()), {"oslo"})

    def test_damaged_input_raises_a_value_error_never_wrong_data(self):
        blob = bytearray(vcolio.dumps(self.d))
        for pos in (0, 5, len(blob) // 2, len(blob) - 10, len(blob) - 1):
            bad = bytearray(blob)
            bad[pos] ^= 1
            with self.assertRaises(ValueError):
                vcolio.loads(bytes(bad), engine="numpy", verify=True)
        with self.assertRaises(vcolio.VcolDecodeError):
            vcolio.loads(b"not a vcol file at all, just text" * 10)
        with self.assertRaises(vcolio.VcolDecodeError):
            vcolio.loads(b"")
        with self.assertRaises(FileNotFoundError):
            vcolio.load(self.path + ".missing")
        with self.assertRaises(TypeError):
            vcolio.loads("a str is not bytes")

    def test_failed_dump_leaves_nothing_behind(self):
        with self.assertRaises(vcolio.VcolEncodeError):
            vcolio.dump({"a": np.array([1 + 2j])}, self.path)                  # complex numbers have no column type
        self.assertEqual(os.listdir(self.dir.name), [])
        vcolio.dump(self.d, self.path)
        before = open(self.path, "rb").read()
        with self.assertRaises(Exception):
            vcolio.dump({"a": np.array([1 + 2j])}, self.path)
        self.assertEqual(open(self.path, "rb").read(), before)                 # the old file survives a failed overwrite
        self.assertEqual(os.listdir(self.dir.name), ["t.vcol"])

    def test_open_gives_the_table(self):
        vcolio.dump(self.d, self.path)
        with vcolio.open(self.path) as t:
            self.assertEqual(t.nrows, len(self.d["id"]))
            t.verify()


@unittest.skipIf(pd is None, "pandas not installed")
class PandasTests(unittest.TestCase):
    def test_default_engine_is_pandas_and_round_trips(self):
        df = pd.DataFrame({"a": [1, 2, 3], "b": ["x", None, "z"], "c": [0.5, float("nan"), 2.5]})
        out = vcolio.loads(vcolio.dumps(df))
        self.assertIsInstance(out, pd.DataFrame)
        pd.testing.assert_frame_equal(out, df.astype({"b": object}), check_dtype=False)
        self.assertTrue(out["c"].isna().tolist() == [False, True, False])

    def test_text_modes(self):
        df = pd.DataFrame({"s": ["a", "b", "a"]})
        blob = vcolio.dumps(df)
        self.assertEqual(str(vcolio.loads(blob, text="category")["s"].dtype), "category")


@unittest.skipIf(pl is None, "polars not installed")
class PolarsTests(unittest.TestCase):
    def test_polars_in_and_out(self):
        df = pl.DataFrame({"a": [1, 2], "s": ["p", "q"]})
        back = vcolio.loads(vcolio.dumps(df), engine="polars")
        self.assertEqual(back.to_dict(as_series=False), df.to_dict(as_series=False))


if __name__ == "__main__":
    unittest.main()
