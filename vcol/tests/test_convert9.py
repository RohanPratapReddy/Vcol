import os
import subprocess
import sys
import tempfile
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, ROOT)
import pyarrow as pa  # noqa: E402
import pyarrow.csv as pcsv  # noqa: E402
import pyarrow.ipc as ipc  # noqa: E402
import pyarrow.parquet as pq  # noqa: E402

import vcol_convert as vc  # noqa: E402
import vcol9_table as vt  # noqa: E402

TMP = os.environ.get("TMPDIR") or None


def sample(n=50000, seed=2):
    r = np.random.default_rng(seed)
    words = np.array(["red", "green", "é", "日本", ""], dtype=object)
    s = words[r.integers(0, 5, n)].tolist()
    for i in range(0, n, 11):
        s[i] = None
    f = r.random(n) * 100
    f[::13] = np.nan
    return pa.table({
        "i8": pa.array(r.integers(-100, 100, n), pa.int8()),
        "i64": pa.array(np.arange(n, dtype=np.int64) * 7 - 5),
        "u32": pa.array(r.integers(0, 2**32, n, dtype=np.uint64).astype(np.uint32)),
        "f32": pa.array(r.random(n).astype(np.float32)),
        "f64": pa.array(f),
        "price": pa.array(np.round(r.random(n) * 500, 2)),
        "ok": pa.array(r.random(n) < 0.3),
        "txt": pa.array(s, pa.string()),
        "big": pa.array(s, pa.large_string()),
        "ni": pa.array([None if i % 5 == 0 else int(i) for i in range(n)], pa.int32()),
        "nf": pa.array([None if i % 9 == 0 else float(i) / 3 for i in range(n)], pa.float64()),
        "nb": pa.array([None if i % 4 == 0 else bool(i % 3) for i in range(n)], pa.bool_()),
        "ts": pa.array(np.datetime64("2024-01-01", "us") + np.arange(n).astype("timedelta64[us]") * 1000, pa.timestamp("us")),
        "tn": pa.array([None if i % 6 == 0 else 1700000000 + i for i in range(n)], pa.timestamp("s")),
        "day": pa.array(np.datetime64("2020-01-01", "D") + np.arange(n) % 900, pa.date32()),
        "dic": pa.array(s, pa.string()).dictionary_encode(),
    })


def _norm(t):
    """Types the format does not distinguish: dictionary -> values, large_string -> string, timestamp[s] -> [ms] (Parquet has no seconds)."""
    def ty(x):
        if pa.types.is_dictionary(x):
            x = x.value_type
        if pa.types.is_large_string(x):
            return pa.string()
        if pa.types.is_timestamp(x) and x.unit == "s":
            return pa.timestamp("ms")
        return x
    return t.cast(pa.schema([pa.field(f.name, ty(f.type)) for f in t.schema]))


def same(a, b):
    """Equal values and types after normalising; floats bit-for-bit (NaN == NaN, -0.0 != 0.0) with the same nulls."""
    a, b = _norm(a), _norm(b)
    if a.schema.names != b.schema.names or a.num_rows != b.num_rows:
        return False
    for name in a.schema.names:
        x, y = a[name].combine_chunks(), b[name].combine_chunks()
        if x.type != y.type or x.null_count != y.null_count:
            return False
        if pa.types.is_floating(x.type):
            if not np.array_equal(np.asarray(x.is_null()), np.asarray(y.is_null())):
                return False
            xv, yv = x.fill_null(0).to_numpy(zero_copy_only=False), y.fill_null(0).to_numpy(zero_copy_only=False)
            if not np.array_equal(xv.view(f"u{xv.itemsize}"), yv.view(f"u{yv.itemsize}")):
                return False
        elif not x.equals(y):
            return False
    return True


class ConvertTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP)
        cls.t = sample()
        cls.pq = cls.dir.name + "/a.parquet"
        pq.write_table(cls.t, cls.pq, row_group_size=7000)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def p(self, name):
        return f"{self.dir.name}/{name}"

    def test_parquet_roundtrip_is_lossless_with_types_and_nulls(self):
        r = vc.convert(self.pq, self.p("a.vcol"))
        self.assertEqual((r["rows"], r["columns"]), (50000, 16))
        vc.convert(self.p("a.vcol"), self.p("b.parquet"))
        got = pq.read_table(self.p("b.parquet"))
        self.assertTrue(same(got, self.t))
        self.assertEqual(got.schema.field("i8").type, pa.int8())
        self.assertEqual(got.schema.field("day").type, pa.date32())
        self.assertEqual(got.schema.field("tn").type, pa.timestamp("ms"))      # what Parquet stored
        self.assertEqual(got["f64"].null_count, 0)                 # NaN stays NaN, not null
        self.assertEqual(got["ni"].null_count, self.t["ni"].null_count)

    def test_arrow_ipc_and_csv(self):
        with ipc.new_file(self.p("a.arrow"), self.t.schema) as w:
            for b in self.t.to_batches(max_chunksize=9999):
                w.write_batch(b)
        vc.convert(self.p("a.arrow"), self.p("c.vcol"))
        vc.convert(self.p("c.vcol"), self.p("c.arrow"))
        self.assertTrue(same(ipc.open_file(self.p("c.arrow")).read_all(), self.t))
        small = self.t.select(["i64", "f64", "txt", "ok", "ni"])
        pcsv.write_csv(small, self.p("s.csv"))
        vc.convert(self.p("s.csv"), self.p("s.vcol"))
        vc.convert(self.p("s.vcol"), self.p("s2.csv"))
        with vt.Table(self.p("s.vcol")) as v:
            self.assertEqual(v.nrows, 50000)
            self.assertEqual(v.column("i64").tolist(), small["i64"].to_pylist())
        self.assertEqual(pcsv.read_csv(self.p("s2.csv"))["i64"].to_pylist(), small["i64"].to_pylist())

    def test_jsonl_out(self):
        vc.convert(self.p("a.vcol") if os.path.exists(self.p("a.vcol")) else self._make("a2"), self.p("o.jsonl"), columns=["i64", "txt", "f64", "ts"])
        import json
        rows = [json.loads(line) for line in open(self.p("o.jsonl"), encoding="utf-8")]
        self.assertEqual(len(rows), 50000)
        self.assertEqual(rows[1]["i64"], 2)
        self.assertIsNone(rows[0]["txt"])
        self.assertIsNone(rows[0]["f64"])                           # NaN -> null in JSON
        self.assertEqual(rows[3]["txt"], self.t["txt"][3].as_py())

    def _make(self, name):
        vc.convert(self.pq, self.p(name + ".vcol"))
        return self.p(name + ".vcol")

    def test_unsupported_types_are_refused_or_skipped(self):
        t = pa.table({"a": [1, 2, 3], "d": pa.array([1, 2, 3], pa.decimal128(10, 2)), "l": pa.array([[1], [2], [3]]),
                      "z": pa.array([1, 2, 3], pa.timestamp("us", tz="UTC"))})
        pq.write_table(t, self.p("u.parquet"))
        with self.assertRaises(vc.ConvertError) as cm:
            vc.convert(self.p("u.parquet"), self.p("u.vcol"))
        for name in ("d", "l", "z"):
            self.assertIn(name, str(cm.exception))
        self.assertFalse(os.path.exists(self.p("u.vcol")))
        r = vc.convert(self.p("u.parquet"), self.p("u.vcol"), skip_unsupported=True)
        self.assertEqual(r["columns"], 1)
        self.assertEqual(sorted(r["skipped"]), ["d", "l", "z"])

    def test_no_overwrite_and_no_leftovers(self):
        self._make("w")
        with self.assertRaises(vc.ConvertError):
            vc.convert(self.pq, self.p("w.vcol"))
        vc.convert(self.pq, self.p("w.vcol"), force=True)
        with self.assertRaises(Exception):
            vc.convert(self.p("missing.parquet"), self.p("m.vcol"))
        with self.assertRaises(vc.ConvertError):
            vc.convert(self.p("w.vcol"), self.p("x.vcol"))
        with self.assertRaises(vc.ConvertError):
            vc.convert(self.pq, self.p("x.unknown"))
        self.assertEqual([f for f in os.listdir(self.dir.name) if ".tmp" in f or ".spill" in f], [])

    def test_row_order_and_row_group_boundaries(self):
        vc.convert(self.pq, self.p("r.vcol"))
        with vt.Table(self.p("r.vcol")) as v:
            self.assertTrue(np.array_equal(v.column("i64"), np.arange(50000, dtype=np.int64) * 7 - 5))
            self.assertEqual(v.take("txt", np.array([0, 1, 49999])).tolist(), [self.t["txt"][i].as_py() for i in (0, 1, 49999)])

    def test_cli(self):
        r = subprocess.run([sys.executable, os.path.join(ROOT, "vcol_cli.py"), "convert", self.pq, self.p("cli.vcol")], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("50,000 rows, 16 columns", r.stdout)
        r = subprocess.run([sys.executable, os.path.join(ROOT, "vcol_cli.py"), "convert", self.pq, self.p("cli.vcol")], capture_output=True, text=True)
        self.assertEqual(r.returncode, 1)
        self.assertIn("exists", r.stderr)


if __name__ == "__main__":
    unittest.main()
