import os
import sys
import tempfile
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, ROOT)
from vcol import fast, stream as vs, table as vt  # noqa: E402

TMP = os.environ.get("TMPDIR", tempfile.gettempdir())
HAVE = fast.available() and fast.writer_available()


def table(n=150_000, seed=3):
    rng = np.random.default_rng(seed)
    words = np.array(["lima", "oslo", "quito", "δelta", "x" * 40, ""], dtype=object)
    f = rng.normal(size=n)
    f[::50] = np.nan
    return {"id": np.arange(n), "small": rng.integers(0, 30, n).astype("u1"), "wide": rng.integers(0, 2 ** 40, n), "i2": rng.integers(-5, 900, n).astype("i2"),
            "x": rng.normal(size=n), "f4": rng.random(n).astype("f4"), "nanf": f, "flag": rng.random(n) < 0.3, "city": words[rng.integers(0, 6, n)],
            "m": np.ma.masked_array(rng.integers(0, 9, n), mask=rng.random(n) < 0.2), "const": np.full(n, 7, "i4"),
            "t": np.datetime64("2022-01-01", "ms") + rng.integers(0, 10 ** 9, n).astype("m8[ms]"), "price": np.round(rng.random(n) * 100, 2),
            "ramp": np.cumsum(rng.integers(0, 4, n)), "negzero": np.where(rng.random(n) < 0.5, -0.0, 0.0)}


def same(a, b):
    if isinstance(b, np.ma.MaskedArray) and b.dtype == object:                       # text with nulls comes back as None
        return a.tolist() == [None if m else v for v, m in zip(np.ma.getdata(b).tolist(), np.ma.getmaskarray(b).tolist())]
    if isinstance(b, np.ma.MaskedArray):
        return np.array_equal(np.ma.getmaskarray(a), np.ma.getmaskarray(b)) and np.array_equal(np.ma.asarray(a).compressed(), b.compressed())
    if b.dtype == object:
        return a.tolist() == b.tolist()
    if b.dtype.kind == "M":
        return np.array_equal(a.view("i8"), b.view("i8"))
    if b.dtype.kind == "f":
        return np.array_equal(a.view(f"u{b.dtype.itemsize}"), b.view(f"u{b.dtype.itemsize}"))      # bit for bit, NaN and -0.0 included
    return np.array_equal(a, b)


@unittest.skipUnless(HAVE, "needs the C library and libzstd")
class WriterTests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(dir=TMP)

    def tearDown(self):
        self.dir.cleanup()

    def write(self, name, cols, **kw):
        p = os.path.join(self.dir.name, name)
        vs.write_stream(lambda: iter([cols]), p, **kw)
        return p

    def test_small_tables_and_cluster(self):
        for n in (1, 2, 3, 100):
            small = {k: v[:n] for k, v in table(200).items()}
            a = self.write(f"s{n}_c", small)
            with vt.Table(a) as t:
                t.verify()
                out = t.read_all()
                self.assertTrue(all(same(out[k], v) for k, v in small.items()), n)
        p = os.path.join(self.dir.name, "cl.vcol")
        vt.write_table(table(5000), p, cluster_by="small")
        with vt.Table(p) as t:
            t.verify()
            self.assertEqual(t.take("id", np.array([0, 4999])).tolist(), [0, 4999])

    def test_values_survive_bit_for_bit_and_verify(self):
        cols = table()
        p = self.write("rt.vcol", cols, threads=3)
        with vt.Table(p) as t:
            t.verify()
            out = t.read_all()
            for k, v in cols.items():
                self.assertTrue(same(out[k], v), k)
            self.assertEqual(len(t.fetch({"city": "oslo", "small": 3})), int(((cols["city"] == "oslo") & (cols["small"] == 3)).sum()))

    def test_dictionary_never_holds_nan_or_negative_zero(self):
        n = 70_000
        a = np.tile(np.array([1.5, np.nan, 2.5], dtype="f8"), n // 3 + 1)[:n]
        b = np.tile(np.array([0.0, -0.0, 1.0], dtype="f4"), n // 3 + 1)[:n]
        p = self.write("nan.vcol", {"a": a, "b": b})
        with vt.Table(p) as t:
            t.verify()
            out = t.read_all()
            self.assertTrue(same(out["a"], a) and same(out["b"], b))

    def test_unsupported_values_are_refused(self):
        big = np.array([2 ** 63 + 5, 1], dtype="u8")
        with self.assertRaises(Exception):
            self.write("big.vcol", {"a": big})

    def test_logical_layer_round_trips(self):
        """Text tables and ids, nulls, datetimes with NaT, decimal doubles and clustering are all done by the C writer; the values read back must
        equal the input, whatever the profile, and clustering must keep every result in original row numbers."""
        rng = np.random.default_rng(5)
        n = 130_000
        words = np.array([f"w{i}" for i in range(4000)] + ["", "δ", "😀 x"], dtype=object)
        txt = words[rng.integers(0, len(words), n)]
        tn = txt.copy()
        tn[rng.random(n) < 0.15] = None
        mt = np.ma.masked_array(txt.copy(), mask=rng.random(n) < 0.1)
        nat = np.where(rng.random(n) < 0.1, np.datetime64("NaT"), np.datetime64("2021-05-05", "s") + rng.integers(0, 10 ** 7, n).astype("m8[s]"))
        cols = {"txt": txt, "tn": tn, "mt": mt, "nat": nat.astype("M8[s]"), "dec": np.round(rng.random(n) * 500, 2), "decn": np.ma.masked_array(np.round(rng.random(n) * 9, 1), mask=rng.random(n) < 0.3),
                "lst": [None if i % 9 == 0 else i for i in range(n)], "ucs": txt.astype(str), "flag": np.ma.masked_array(rng.random(n) < 0.4, mask=rng.random(n) < 0.2),
                "i": rng.integers(-50, 50, n).astype("i2")}

        def read(path):
            with vt.Table(path) as t:
                t.verify()
                return t.read_all()

        want = dict(cols)
        want["lst"] = np.ma.masked_array([0 if x is None else x for x in cols["lst"]], mask=[x is None for x in cols["lst"]])
        for cluster in (None, "txt", "tn", "dec", "decn", "nat", "i", "flag"):
            for prof in ("default", "zero"):
                a = os.path.join(self.dir.name, f"l_{cluster}_{prof}.vcol")
                vt.write_table(cols, a, profile=prof, cluster_by=cluster)
                ra = read(a)
                self.assertEqual(list(ra), list(cols))
                for k, y in want.items():
                    self.assertTrue(same(ra[k], y), (cluster, prof, k))

    def test_python_numbers_and_strings_are_converted_in_c(self):
        n = 70_000
        cols = {"i": [None if k % 7 == 0 else k - 300 for k in range(n)], "f": [None if k % 5 == 0 else k / 4 for k in range(n)], "mix": [k if k % 2 else k + 0.5 for k in range(n)],
                "b": [None if k % 3 == 0 else k % 2 == 0 for k in range(n)], "plain": list(range(n)), "s": [None if k % 4 == 0 else f"v{k % 99}é" for k in range(n)]}
        p = os.path.join(self.dir.name, "py.vcol")
        vt.write_table(cols, p)
        with vt.Table(p) as t:
            t.verify()
            out = t.read_all()
        self.assertEqual(out["i"].dtype, np.int64)
        for k in ("i", "f", "b"):
            self.assertEqual([None if m else v for v, m in zip(np.ma.getdata(out[k]).tolist(), np.ma.getmaskarray(out[k]).tolist())], cols[k], k)
        self.assertEqual(out["mix"].tolist(), cols["mix"])
        self.assertEqual(out["plain"].tolist(), cols["plain"])
        self.assertEqual(out["s"].tolist(), cols["s"])

    def test_arrow_arrays_and_numpy_scalars_are_read_in_c(self):
        try:
            import pyarrow as pa
        except ImportError:
            self.skipTest("pyarrow is not installed")
        vals = [None if k % 5 == 0 else f"s{k % 41}é" for k in range(30_000)]
        cols = {"small": pa.array(vals), "large": pa.array(vals, type=pa.large_string()), "i": np.arange(30_000), "d": [np.datetime64("2021-01-01", "D") + k for k in range(30_000)]}
        p = os.path.join(self.dir.name, "arrow.vcol")
        vt.write_table(cols, p)
        with vt.Table(p) as t:
            t.verify()
            out = t.read_all()
        self.assertEqual(out["small"].tolist(), vals)
        self.assertEqual(out["large"].tolist(), vals)
        self.assertEqual(out["d"].astype("i8").tolist(), [int((np.datetime64("2021-01-01", "D") + k).astype("i8")) for k in range(30_000)])

    def test_chunked_source_gives_the_same_file_as_one_table(self):
        cols = table(120_000)
        one = os.path.join(self.dir.name, "one.vcol")
        vs.write_stream(lambda: iter([cols]), one, threads=2)
        parts = os.path.join(self.dir.name, "parts.vcol")
        vs.write_stream(lambda: iter({k: v[i:i + 50_000] for k, v in cols.items()} for i in range(0, 120_000, 50_000)), parts, threads=2)
        self.assertEqual(open(one, "rb").read(), open(parts, "rb").read())

    def test_spill_writer_gives_the_same_file_as_memory(self):
        cols = table(130_000)
        cols["u"] = np.array(["ab", "δ", "xyz", ""] * 32_500)                         # fixed-width UCS-4 text
        cols["m"] = np.ma.masked_array(cols["id"] % 7, mask=np.arange(130_000) > 100_000)    # nulls only in the later chunks
        mem = os.path.join(self.dir.name, "mem.vcol")
        vs.write_stream(lambda: iter({k: v[i:i + 50_000] for k, v in cols.items()} for i in range(0, 130_000, 50_000)), mem, threads=2)
        old = vs.C_WRITER_LIMIT
        vs.C_WRITER_LIMIT = 1 << 20                                                  # force the spill path
        os.environ["VCOL_SPILL_MB"] = "1"                                            # and keep the reordered columns in mapped temporary files
        try:
            sp = os.path.join(self.dir.name, "spill.vcol")
            vs.write_stream(lambda: iter({k: v[i:i + 50_000] for k, v in cols.items()} for i in range(0, 130_000, 50_000)), sp, threads=2)
            self.assertEqual([f for f in os.listdir(self.dir.name) if ("spill" in f or "phys" in f) and f != "spill.vcol"], [])
            self.assertEqual(open(mem, "rb").read(), open(sp, "rb").read())
            cm, cs = os.path.join(self.dir.name, "cm.vcol"), os.path.join(self.dir.name, "cs.vcol")
            vs.C_WRITER_LIMIT = old
            vt.write_table(cols, cm, cluster_by="city", threads=2)
            vs.C_WRITER_LIMIT = 1 << 20
            vt.write_table(cols, cs, cluster_by="city", threads=2)
            self.assertEqual(open(cm, "rb").read(), open(cs, "rb").read())
            self.assertEqual([f for f in os.listdir(self.dir.name) if "phys" in f or ".spill" in f], [])
        finally:
            vs.C_WRITER_LIMIT = old
            os.environ.pop("VCOL_SPILL_MB", None)
        with vt.Table(sp) as t:
            t.verify()
            out = t.read_all()
            self.assertTrue(same(out["u"], cols["u"]) and same(out["m"], cols["m"]) and same(out["city"], cols["city"]))

    def test_spill_errors_leave_no_files(self):
        old, d = vs.C_WRITER_LIMIT, self.dir.name
        vs.C_WRITER_LIMIT = 1 << 10
        try:
            bad = lambda: iter([{"a": np.arange(5000)}, {"a": np.arange(5000).astype("f8")}])
            with self.assertRaises(Exception):
                vs.write_stream(bad, os.path.join(d, "bad.vcol"), threads=2)
        finally:
            vs.C_WRITER_LIMIT = old
        self.assertEqual(os.listdir(d), [])

    def test_errors_from_the_c_writer(self):
        d = self.dir.name
        for cols, why in (({}, "empty"), ({"a": np.array([], "i4")}, "no rows"), ({"a": np.arange(3), "b": np.arange(4)}, "lengths"), ({"": np.arange(3)}, "name"),
                          ({"\x00a": np.arange(3)}, "name0"), ({"a": np.arange(3).astype("c8")}, "complex"), ({"a": np.array(["2020"], "M8[D]").astype("M8[D]").astype("m8[D]")}, "timedelta")):
            with self.assertRaises(Exception, msg=why):
                vt.write_table(cols, os.path.join(d, "bad.vcol"))
        with self.assertRaises(Exception):
            vt.write_table({"a": np.arange(3)}, os.path.join(d, "bad.vcol"), cluster_by="zzz")
        self.assertFalse(os.path.exists(os.path.join(d, "bad.vcol")))


if __name__ == "__main__":
    unittest.main()
