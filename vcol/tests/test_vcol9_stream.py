import os
import sys
import tempfile
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from vcol import stream as vs  # noqa: E402
from vcol import table as vt  # noqa: E402

from vcol import fast as _fast  # noqa: E402

BACKENDS = ("python", "c") if _fast.available() else ("python",)
TMP = os.environ.get("TMPDIR") or None
UNITS = 400


def data(n=700_000, seed=11):
    r = np.random.default_rng(seed)
    words = np.array(["red", "green", "blue", "é", "日本", ""], dtype=object)
    text = words[r.integers(0, len(words), n)].tolist()
    for i in range(0, n, 997):
        text[i] = None
    return {
        "ts": np.datetime64("2024-01-01", "us") + np.cumsum(r.integers(1, 3000, n)).astype("timedelta64[us]"),
        "id": np.arange(n, dtype=np.int64) * 3 + 7,
        "cat": r.integers(0, 12, n).astype("i2"),
        "price": np.round(r.random(n) * 500, 2),
        "noise": r.random(n),
        "flag": r.random(n) < 0.2,
        "text": text,
        "age": np.ma.MaskedArray(r.integers(1, 90, n), mask=r.random(n) < 0.1),
        "const": np.full(n, 5, "u1"),
    }


def chunked(cols, sizes):
    def source():
        pos, k = 0, 0
        n = len(next(iter(cols.values())))
        while pos < n:
            step = sizes[k % len(sizes)]
            k += 1
            yield {name: v[pos:pos + step] for name, v in cols.items()}
            pos += step
    return source


class StreamTests(unittest.TestCase):
    def test_output_does_not_depend_on_chunking(self):
        cols = data()
        with tempfile.TemporaryDirectory(dir=TMP) as d:
            vt.write_table(cols, f"{d}/one.vcol")
            ref = open(f"{d}/one.vcol", "rb").read()
            for i, sizes in enumerate(([1000], [65536, 7], [262144, 262144, 1], [123457, 5, 99999])):
                vs.write_stream(chunked(cols, sizes), f"{d}/c{i}.vcol")
                self.assertEqual(open(f"{d}/c{i}.vcol", "rb").read(), ref, sizes)

    def test_stream_file_reads_back_and_verifies(self):
        cols = data(300_000)
        with tempfile.TemporaryDirectory(dir=TMP) as d:
            vs.write_stream(chunked(cols, [50_000]), f"{d}/s.vcol", threads=3)
            for be in BACKENDS:
                with vt.Table(f"{d}/s.vcol", backend=be) as t:
                    t.verify()
                    allc = t.read_all()
                    self.assertTrue(np.array_equal(allc["id"], cols["id"]))
                    self.assertTrue(np.array_equal(allc["ts"], cols["ts"]))
                    self.assertTrue(np.array_equal(allc["price"].view(np.uint64), cols["price"].view(np.uint64)))
                    self.assertTrue(np.array_equal(allc["cat"], cols["cat"]))
                    self.assertEqual(allc["text"].tolist(), cols["text"])
                    self.assertTrue(np.array_equal(np.ma.getmaskarray(allc["age"]), np.ma.getmaskarray(cols["age"])))
                    self.assertTrue(np.array_equal(allc["flag"], cols["flag"]))
                    rows = t.fetch({"cat": 3, "flag": True})
                    exp = np.flatnonzero((cols["cat"] == 3) & cols["flag"])
                    self.assertTrue(np.array_equal(rows, exp))
                    self.assertTrue(np.array_equal(t.fetch({"text": None}), np.arange(0, 300_000, 997)))

    def test_no_spill_file_is_left_behind(self):
        with tempfile.TemporaryDirectory(dir=TMP) as d:
            vs.write_stream(chunked(data(100_000), [30_000]), f"{d}/s.vcol")
            self.assertEqual(os.listdir(d), ["s.vcol"])
            with self.assertRaises(Exception):
                vs.write_stream(lambda: iter([{"a": np.arange(10), "b": np.arange(9)}]), f"{d}/bad.vcol")
            self.assertEqual(sorted(os.listdir(d)), ["s.vcol"])

    def test_type_changes_between_chunks_are_rejected(self):
        def src():
            yield {"a": np.arange(5, dtype=np.int64)}
            yield {"a": np.arange(5, dtype=np.float64)}
        with tempfile.TemporaryDirectory(dir=TMP) as d:
            with self.assertRaises(vs.LayoutError):
                vs.write_stream(src, f"{d}/x.vcol")
            self.assertEqual(os.listdir(d), [])

    def test_scaled_float_that_would_overflow_is_not_scaled(self):
        a = np.concatenate([np.round(np.random.default_rng(1).random(70_000) * 100, 2), np.array([4.0e13 + 0.25] * 70_000)])
        with tempfile.TemporaryDirectory(dir=TMP) as d:
            vt.write_table({"p": a}, f"{d}/x.vcol")
            with vt.Table(f"{d}/x.vcol") as t:
                self.assertTrue(np.array_equal(t.column("p").view(np.uint64), a.view(np.uint64)))

    def test_sample_rule(self):
        got = [u for u in range(40) if vs.sampled(u, 39)]
        self.assertEqual(got, [0, 1, 2, 3, 8, 16, 24, 32, 39])

    def test_sample_stays_bounded_and_ignores_chunking(self):
        a = np.arange(UNITS * vs.UNIT, dtype=np.int64)
        outs = []
        for step in (vs.UNIT, 3 * vs.UNIT, 7 * vs.UNIT):
            p = vs.PCol("x")
            for s in range(0, len(a), step):                       # chunks are always whole multiples of a unit
                p.observe(a[s:s + step])
            p.finish()
            outs.append(p.sample)
        self.assertTrue(all(np.array_equal(outs[0], o) for o in outs))
        self.assertLessEqual(len(outs[0]) // vs.UNIT, vs.SAMPLE_HEAD + vs.SAMPLE_MAX + 1)


if __name__ == "__main__":
    unittest.main()
