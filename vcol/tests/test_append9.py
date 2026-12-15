import os
import subprocess
import sys
import tempfile
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, ROOT)
from vcol import LayoutError, append_table, write_table  # noqa: E402
from vcol import table as vt  # noqa: E402

from vcol import fast as _fast  # noqa: E402

BACKENDS = ("c", "python") if _fast.available() else ("python",)
TMP = os.environ.get("TMPDIR") or None


def make(lo, hi, seed):
    r = np.random.default_rng(seed)
    n = hi - lo
    words = np.array(["red", "green", "é", "日本", "new%d" % seed], dtype=object)
    txt = words[r.integers(0, 5, n)].tolist()
    for i in range(0, n, 17):
        txt[i] = None
    return {"id": np.arange(lo, hi, dtype=np.int64), "cat": r.integers(0, 12, n).astype("i2"), "price": np.round(r.random(n) * 90, 2),
            "ok": r.random(n) < 0.4, "txt": txt, "n": np.ma.MaskedArray(r.integers(0, 9, n), mask=r.random(n) < 0.1),
            "t": np.datetime64("2024-03-01", "ms") + np.arange(lo, hi).astype("timedelta64[ms]")}


def cat(a, b):
    out = {}
    for k in a:
        if isinstance(a[k], list):
            out[k] = a[k] + b[k]
        elif isinstance(a[k], np.ma.MaskedArray):
            out[k] = np.ma.concatenate([a[k], b[k]])
        else:
            out[k] = np.concatenate([a[k], b[k]])
    return out


class AppendTests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(dir=TMP)
        self.path = self.dir.name + "/t.vcol"

    def tearDown(self):
        self.dir.cleanup()

    def same(self, path, src):
        for be in BACKENDS:
            with vt.Table(path, backend=be) as t:
                t.verify()
                got = t.read_all()
                for k, v in src.items():
                    if isinstance(v, list):
                        self.assertEqual(got[k].tolist(), v, (be, k))
                    elif isinstance(v, np.ma.MaskedArray):
                        self.assertTrue(np.array_equal(np.ma.getmaskarray(got[k]), np.ma.getmaskarray(v)), (be, k))
                        ok = ~np.ma.getmaskarray(v)
                        self.assertTrue(np.array_equal(np.ma.getdata(got[k])[ok], np.ma.getdata(v)[ok]), (be, k))
                    else:
                        self.assertTrue(np.array_equal(got[k], v), (be, k))

    def test_append_equals_writing_everything_at_once(self):
        a, b = make(0, 90_000, 1), make(90_000, 150_000, 2)
        write_table(a, self.path)
        r = append_table(self.path, b)
        self.assertEqual(r, {"rows_before": 90_000, "rows_added": 60_000, "rows": 150_000})
        self.same(self.path, cat(a, b))
        write_table(cat(a, b), self.dir.name + "/whole.vcol")
        self.assertEqual(open(self.path, "rb").read(), open(self.dir.name + "/whole.vcol", "rb").read())   # same bytes as one write
        with vt.Table(self.path) as t:                                                                       # new dictionary entries are searchable
            self.assertTrue(np.array_equal(t.fetch({"txt": "new2"}), np.flatnonzero(np.array(cat(a, b)["txt"], dtype=object) == "new2")))

    def test_several_appends_and_nulls_in_a_formerly_complete_column(self):
        a = make(0, 1000, 1)
        a["n"] = np.arange(1000)                           # no nulls at first
        write_table(a, self.path)
        b = make(1000, 1500, 2)
        c = make(1500, 1600, 3)
        for x in (b, c):
            append_table(self.path, x)
        full = cat(cat({**a, "n": np.ma.MaskedArray(a["n"], mask=np.zeros(1000, bool))}, b), c)
        self.same(self.path, full)

    def test_safe_casts_and_column_order(self):
        a = make(0, 500, 1)
        write_table(a, self.path)
        b = make(500, 700, 2)
        b["cat"] = b["cat"].astype("i1")                    # narrower integer: cast losslessly
        b = {k: b[k] for k in reversed(list(b))}            # different column order
        append_table(self.path, b)
        self.same(self.path, cat(a, {k: (b[k].astype("i2") if k == "cat" else b[k]) for k in a}))

    def test_refusals_leave_the_file_untouched(self):
        a = make(0, 500, 1)
        write_table(a, self.path)
        before = open(self.path, "rb").read()
        bad = {
            "wider integer": {**make(0, 5, 2), "cat": np.arange(5, dtype=np.int64)},
            "integer into float": {**make(0, 5, 2), "price": np.arange(5, dtype=np.int64)},
            "other datetime unit": {**make(0, 5, 2), "t": np.datetime64("2024-01-01", "us") + np.arange(5).astype("timedelta64[us]")},
            "number into text": {**make(0, 5, 2), "txt": np.arange(5)},
            "text into number": {**make(0, 5, 2), "cat": np.array(["a"] * 5, dtype=object)},
            "missing column": {k: v for k, v in make(0, 5, 2).items() if k != "t"},
            "unexpected column": {**make(0, 5, 2), "extra": np.arange(5)},
        }
        for why, x in bad.items():
            with self.assertRaises(LayoutError, msg=why):
                append_table(self.path, x)
        self.assertEqual(open(self.path, "rb").read(), before)
        self.assertEqual(os.listdir(self.dir.name), ["t.vcol"])

    def test_clustered_files_keep_their_clustering(self):
        write_table(make(0, 300, 1), self.path, cluster_by="cat")
        res = append_table(self.path, make(300, 310, 2))
        self.assertEqual(res["rows"], 310)
        with vt.Table(self.path) as t:
            self.assertEqual(t.cluster_key, "cat")
            t.verify()

    def test_failure_midway_keeps_the_original(self):
        a = make(0, 500, 1)
        write_table(a, self.path)
        before = open(self.path, "rb").read()

        def source():
            yield make(500, 510, 2)
            raise RuntimeError("source broke")
        with self.assertRaises(RuntimeError):
            vt.append_stream(self.path, source)
        self.assertEqual(open(self.path, "rb").read(), before)
        self.assertEqual(os.listdir(self.dir.name), ["t.vcol"])

    def test_cli_appends_a_parquet_file(self):
        import pyarrow as pa
        import pyarrow.parquet as pq
        a = make(0, 2000, 1)
        write_table(a, self.path)
        b = make(2000, 3000, 2)
        pq.write_table(pa.table({"id": b["id"], "cat": b["cat"], "price": b["price"], "ok": b["ok"], "txt": pa.array(b["txt"]),
                                 "n": pa.array(np.ma.getdata(b["n"]), mask=np.ma.getmaskarray(b["n"])), "t": pa.array(b["t"])}), self.dir.name + "/n.parquet")
        r = subprocess.run([sys.executable, "-m", "vcol", "append", self.path, self.dir.name + "/n.parquet"], capture_output=True, text=True, cwd=ROOT)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("2,000 + 1,000 = 3,000 rows", r.stdout)
        self.same(self.path, cat(a, b))


if __name__ == "__main__":
    unittest.main()
