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

    def test_table_background_warm(self):
        with vt.Table(self.path, warm="background") as t:
            self.assertEqual(t.nrows, len(self.cols["seq"]))             # metadata does not wait
            self.assertEqual(sorted(t.names), sorted(self.cols))
            self.assertTrue(np.array_equal(t.column("seq"), self.cols["seq"]))     # data waits for the warm-up
            self.assertGreater(t.warm()["blocks_verified"], 0)
        b = bytearray(open(self.path, "rb").read())
        b[len(b) // 2] ^= 0x01
        bad = self.dir.name + "/bad3.vcol"
        open(bad, "wb").write(b)
        t = vt.Table(bad, warm="background")                             # the open itself succeeds; the first data call reports the damage
        with self.assertRaises(Exception):
            t.column("seq")
        t.close()

    def test_scans_over_cached_columns_agree_with_scans_of_the_blocks(self):
        r = np.random.default_rng(9)
        n = 150_000
        cols = {"f": r.normal(size=n), "g": r.normal(size=n).astype("f4"), "k": r.integers(0, 40, n).astype("i2"), "u": r.integers(0, 250, n).astype("u1"),
                "w": r.integers(-2 ** 40, 2 ** 40, n).astype("i8"), "t": np.array(["a", "bb", "ccc", "dd"], dtype=object)[r.integers(0, 4, n)]}
        cols["f"][::997] = 0.0
        cols["f"][5::997] = -0.0
        cols["f"][7::1999] = np.nan
        masked = np.ma.MaskedArray(r.integers(0, 5, n), mask=r.random(n) < 0.1)
        cols["m"] = masked
        ds = eng.Dataset.create(self.dir.name + "/scan")
        ds.append(cols)
        probes = [{"f": 0.0}, {"f": -0.0}, {"f": float(cols["f"][11])}, {"f": float("nan")}, {"g": float(cols["g"][3])}, {"g": 0.1}, {"k": 7}, {"k": 70000}, {"k": 7.5},
                  {"u": 255}, {"u": -1}, {"w": int(cols["w"][5])}, {"w": float(cols["w"][5])}, {"k": 7, "u": int(cols["u"][np.flatnonzero(cols["k"] == 7)[0]])},
                  {"k": 7, "f": 0.0}, {"m": None}, {"m": 3}, {"m": 3, "k": 2}, {"t": "ccc"}, {"t": "ccc", "k": 5}, {"t": "zz"}, {"k": None}]
        res = {}
        for tag, kw in (("blocks", dict(cache_mb=0)), ("cached", dict(cache_mb=128))):
            with ds.reader(workers=3, **kw) as rd:
                if tag == "cached":
                    self.assertGreater(rd.warmed["columns_cached"], 0)
                res[tag] = [rd.rows(q).tolist() for q in probes]
        for q, a, b in zip(probes, res["blocks"], res["cached"]):
            self.assertEqual(a, b, q)
        self.assertGreater(len(res["cached"][0]), 0)
        self.assertGreater(len(res["cached"][6]), 0)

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


@unittest.skipUnless(HAVE, "C extension not available")
class ParallelDictionaries(unittest.TestCase):
    """read_all decodes the dictionary blocks of every column on the worker threads, then the id blocks; a damaged dictionary block must end the read with an
    error (no waiting for a dictionary that will never be finished)."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(dir=TMP)
        r = np.random.default_rng(9)
        n = 400_000
        self.cols = {f"d{i}": r.normal(size=K)[r.integers(0, K, n)] for i, K in enumerate((300, 900, 3000, 9000, 20000, 30000, 600, 5000))}      # dictionary columns of several sizes
        self.cols.update({"w": r.normal(size=n), "k": r.integers(0, 40, n).astype("i2"), "t": np.array(["a", "b", "c"], dtype=object)[r.integers(0, 3, n)]})
        self.path = self.dir.name + "/p.vcol"
        vt.write_table(self.cols, self.path)

    def tearDown(self):
        self.dir.cleanup()

    def test_read_all_equals_the_single_column_reads(self):
        with vt.Table(self.path) as t:
            whole = t.read_all()
            for n in self.cols:
                self.assertTrue(np.array_equal(np.asarray(whole[n]), np.asarray(t.column(n))), n)
            for n in ("d0", "d5", "w", "k"):
                self.assertTrue(np.array_equal(np.asarray(whole[n]), self.cols[n]), n)

    def test_a_damaged_dictionary_block_ends_the_read(self):
        from vcol import core
        r = core.Reader(self.path)
        try:
            P = r.parts[r.names.index("d3")]
            self.assertTrue(P.d is not None)
            off = P.d.off + int(P.d.starts[0]) + 20
        finally:
            r.close()
        b = bytearray(open(self.path, "rb").read())
        b[off] ^= 0x55
        bad = self.dir.name + "/bad.vcol"
        open(bad, "wb").write(b)
        for _ in range(5):
            with self.assertRaises(Exception):
                with vt.Table(bad) as t:
                    t.read_all()


if __name__ == "__main__":
    unittest.main()
