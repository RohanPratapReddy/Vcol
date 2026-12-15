"""Read paths that avoid expanding blocks: point decoding in take, byte-plane equality scans, the heap-cached dense take, CRC checked once per block."""
import os
import sys
import tempfile
import unittest

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from vcol import engine as eng  # noqa: E402
from vcol import fast  # noqa: E402
from vcol import table as vt  # noqa: E402

TMP = os.environ.get("TMPDIR") or None
HAVE = fast.available() and fast.writer_available()


def columns(n=300_000, seed=5):
    r = np.random.default_rng(seed)
    return {
        "seq": np.cumsum(r.integers(0, 40, n)).astype("i8"),          # delta + bit-packing
        "small": r.integers(0, 1000, n).astype("i4"),                  # bit-packing
        "wide": r.integers(-2 ** 62, 2 ** 62, n).astype("i8"),         # plain, byte-split
        "f8": r.normal(size=n),                                        # byte-split doubles
        "f4": r.normal(size=n).astype("f4"),                           # byte-split floats
        "u2": r.integers(0, 60000, n).astype("u2"),
    }


@unittest.skipUnless(HAVE, "C extension not available")
class ReadPathTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP)
        cls.cols = columns()
        cls.cols["f8"][::50_000] = [0.0, -0.0, np.nan, np.inf, -np.inf, 1.5][: len(cls.cols["f8"][::50_000])]
        cls.path = cls.dir.name + "/t.vcol"
        vt.write_table(cls.cols, cls.path)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def test_take_sparse_and_dense_for_every_encoding(self):
        r = np.random.default_rng(1)
        with vt.Table(self.path) as t:
            for n in (1, 7, 300, 40_000, len(self.cols["seq"])):
                rows = np.sort(r.choice(len(self.cols["seq"]), n, replace=False))
                for name, v in self.cols.items():
                    got = t.take(name, rows)
                    self.assertTrue(np.array_equal(got, v[rows], equal_nan=v.dtype.kind == "f"), (name, n))

    def test_take_inside_one_block_of_every_pack(self):
        r = np.random.default_rng(3)
        small = {"id": np.arange(700, dtype="i8"), "inc": np.cumsum(r.integers(0, 9, 700)).astype("i8"), "cat": r.integers(0, 6, 700).astype("i2"),
                 "x": r.normal(size=700), "wide": r.integers(-2 ** 60, 2 ** 60, 700).astype("i8")}
        path = self.dir.name + "/small.vcol"
        vt.write_table(small, path)
        with vt.Table(path) as t:
            for rows in (np.array([5]), np.array([0, 1, 2, 300, 699]), np.arange(0, 700, 3), np.arange(700)):
                for name, v in small.items():
                    self.assertTrue(np.array_equal(t.take(name, rows), v[rows]), (name, len(rows)))

    def test_equality_scan_on_byte_split_columns(self):
        with vt.Table(self.path) as t:
            for name in ("f8", "f4", "wide", "small", "u2", "seq"):
                v = self.cols[name]
                for i in (0, 1, 999, 123_456, len(v) - 1):
                    exp = np.flatnonzero(v == v[i])
                    self.assertTrue(np.array_equal(t.fetch({name: v[i].item()}), exp), (name, i))
            self.assertEqual(len(t.fetch({"f8": 123.456})), 0)
            self.assertEqual(t.fetch({"f8": 0.0}).tolist(), np.flatnonzero(self.cols["f8"] == 0.0).tolist())     # +0.0 and -0.0 are equal values

    def test_engine_select_with_and_without_heap_agree(self):
        ds = eng.Dataset.create(self.dir.name + "/ds")
        ds.append(self.cols)
        r = np.random.default_rng(2)
        qs = [(["seq", "f8", "u2"], {"small": int(self.cols["small"][i])}) for i in r.integers(0, len(self.cols["small"]), 20)]
        out = []
        for cache in (0, 64, 64):
            with ds.reader(workers=2, cache_mb=cache) as rd:
                out.append([{k: v.tolist() for k, v in x.items()} for x in rd.select_many(qs)])
        self.assertEqual(out[0], out[1])
        self.assertEqual(out[1], out[2])
        for (cols, where), res in zip(qs, out[0]):
            idx = np.flatnonzero(self.cols["small"] == where["small"])
            self.assertEqual(res["seq"], self.cols["seq"][idx].tolist())

    def test_table_warm_up(self):
        with vt.Table(self.path, warm=True) as t:
            w = t.warm()
            self.assertGreater(w["blocks_verified"], 0)
            for name, v in self.cols.items():
                self.assertTrue(np.array_equal(t.column(name), v, equal_nan=v.dtype.kind == "f"), name)
        b = bytearray(open(self.path, "rb").read())
        b[len(b) // 2] ^= 0x01
        bad = self.dir.name + "/bad2.vcol"
        open(bad, "wb").write(b)
        with self.assertRaises(Exception):
            vt.Table(bad, warm=True)
        vt.Table(bad).close()                                          # lazy open does not look at the blocks

    def test_corruption_is_found_by_the_first_read(self):
        b = bytearray(open(self.path, "rb").read())
        b[len(b) // 3] ^= 0x10
        bad = self.dir.name + "/bad.vcol"
        open(bad, "wb").write(b)
        with self.assertRaises(Exception):
            with vt.Table(bad) as t:
                for n in t.names:
                    t.column(n)
                t.verify()


if __name__ == "__main__":
    unittest.main()
