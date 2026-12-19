"""vcol.load / loads / dump / dumps: the Python layer over libvcol (native/vcol.h)."""
import decimal
import io
import json
import os
import sys
import tempfile
import unittest

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import vcol  # noqa: E402
from vcol import core, fast  # noqa: E402

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
TMP = os.environ.get("TMPDIR") or None
HAVE = fast.available() and fast.writer_available()


def same(a, b):
    if isinstance(b, np.ma.MaskedArray):
        if not isinstance(a, np.ma.MaskedArray) or not (np.ma.getmaskarray(a) == np.ma.getmaskarray(b)).all():
            return False
        m = ~np.ma.getmaskarray(b)
        return bool((np.ma.getdata(a)[m] == np.ma.getdata(b)[m]).all())
    if b.dtype == object:
        return a.dtype == object and a.tolist() == b.tolist()
    return a.dtype == b.dtype and np.array_equal(a, b, equal_nan=b.dtype.kind in "fM")


def table(n=30000, seed=3):
    r = np.random.default_rng(seed)
    return {
        "i1": r.integers(-100, 100, n).astype("i1"), "i2": r.integers(-3000, 3000, n).astype("i2"), "i4": r.integers(-10**6, 10**6, n).astype("i4"),
        "i8": np.cumsum(r.integers(0, 40, n)).astype("i8"), "u1": r.integers(0, 7, n).astype("u1"), "u2": r.integers(0, 60000, n).astype("u2"),
        "u4": r.integers(0, 2**32, n).astype("u4"), "u8": r.integers(0, 2**62, n).astype("u8"),
        "f2": r.normal(size=n).astype("f2"), "f4": r.normal(size=n).astype("f4"), "f8": r.normal(size=n), "money": np.round(r.normal(size=n) * 100, 2),
        "nan": np.where(r.random(n) < 0.1, np.nan, r.normal(size=n)),
        "flag": r.integers(0, 2, n).astype(bool),
        "s": np.datetime64("2024-01-01T00:00:00", "s") + r.integers(0, 10**7, n).astype("m8[s]"),
        "ns": np.datetime64("2024-01-01", "ns") + r.integers(0, 10**12, n).astype("m8[ns]"),
        "day": np.datetime64("2000-01-01", "D") + r.integers(0, 9000, n).astype("m8[D]"),
        "city": np.array(["lima", "oslo", "東京", "São Paulo", "", "x" * 50], dtype=object)[r.integers(0, 6, n)],
        "mi": np.ma.MaskedArray(r.integers(0, 50, n).astype("i8"), mask=r.random(n) < 0.2),
        "mf": np.ma.MaskedArray(r.normal(size=n), mask=r.random(n) < 0.3),
        "mb": np.ma.MaskedArray(r.integers(0, 2, n).astype(bool), mask=r.random(n) < 0.1),
        "ntext": np.array(["a", "b", None, "ccc"], dtype=object)[r.integers(0, 4, n)],
        "dec": np.array([decimal.Decimal(int(x)).scaleb(-2) for x in r.integers(-10**6, 10**6, n)], dtype=object),
    }


@unittest.skipUnless(HAVE, "C extension not available")
class Lib(unittest.TestCase):
    def test_dumps_loads_round_trip_in_every_profile(self):
        cols = table()
        for kw in ({}, {"profile": "zero"}, {"cluster_by": "i4"}, {"level": 1}, {"level": 15, "allow": ("bss",)}, {"threads": 1}):
            got = vcol.loads(vcol.dumps(cols, **kw))
            self.assertEqual(list(got), list(cols), kw)
            for k in cols:
                self.assertTrue(same(got[k], cols[k]), (k, kw))

    def test_agrees_with_the_table_reader_and_other_writers(self):
        cols = table(5000)
        with tempfile.TemporaryDirectory(dir=TMP) as d:
            p = d + "/a.vcol"
            vcol.dump(cols, p)
            with vcol.Table(p) as t:
                ref = t.read_all()
            got = vcol.load(p)
            for k in ref:
                self.assertTrue(same(got[k], ref[k]) or (ref[k].dtype == object and got[k].tolist() == ref[k].tolist()), k)
            q = d + "/b.vcol"                                    # written by the other writer, read by libvcol
            vcol.write_table(cols, q)
            for k, v in vcol.load(q).items():
                self.assertTrue(same(v, cols[k]), k)

    def test_conformance_vectors_agree_with_the_table_reader(self):
        n = 0
        for name in sorted(os.listdir(ROOT + "/conformance")):
            if not name.endswith(".vcol") or name in ("container.vcol", "clustered.vcol") and False:
                continue
            path = f"{ROOT}/conformance/{name}"
            try:
                with vcol.Table(path) as t:
                    if t.virtual or type(t).__name__ == "ContainerTable":
                        continue
                    ref = t.read_all()
            except Exception:
                continue
            got = vcol.load(path)
            self.assertEqual(list(got), [k for k in ref if k in got], name)
            for k in got:
                a, b = got[k], ref[k]
                if b.dtype == object:
                    self.assertEqual(a.tolist(), b.tolist(), (name, k))
                else:
                    self.assertTrue(same(a, b), (name, k))
            n += 1
        self.assertGreater(n, 6)

    def test_files_and_file_objects_and_column_subsets(self):
        cols = table(2000)
        with tempfile.TemporaryDirectory(dir=TMP) as d:
            size = vcol.dump(cols, d + "/x.vcol")
            self.assertEqual(os.path.getsize(d + "/x.vcol"), size)
            buf = io.BytesIO()
            self.assertEqual(vcol.dump(cols, buf), len(buf.getvalue()))
            buf.seek(0)
            self.assertEqual(list(vcol.load(buf, columns=["city", "i4"])), ["city", "i4"])
            self.assertEqual(vcol.load(d + "/x.vcol", columns=["u1"])["u1"].tolist(), cols["u1"].tolist())
            with self.assertRaises(KeyError):
                vcol.load(d + "/x.vcol", columns=["nope"])
            with open(d + "/x.vcol", "rb") as f:
                self.assertEqual(len(vcol.load(f)), len(cols))
            self.assertEqual(len(vcol.loads(bytearray(buf.getvalue()))), len(cols))

    def test_lists_and_bad_input(self):
        got = vcol.loads(vcol.dumps({"a": [1, 2, 3], "b": ["x", None, "z"], "c": [1.5, 2.5, 3.5], "d": [True, False, True]}))
        self.assertEqual(got["a"].tolist(), [1, 2, 3])
        self.assertEqual(got["b"].tolist(), ["x", None, "z"])
        self.assertEqual(got["c"].tolist(), [1.5, 2.5, 3.5])
        self.assertEqual(got["d"].tolist(), [True, False, True])
        for bad in ({}, {"a": [1, 2], "b": [1]}, {"": [1]}, {"a": np.zeros((2, 2))}, {"a": np.array([b"x"])}, {"a": np.array([1j])}, {"a": [1, "x"]}):
            with self.assertRaises((ValueError, TypeError)):
                vcol.dumps(bad)
        with self.assertRaises(ValueError):
            vcol.dumps({"a": [1]}, level=99)
        with self.assertRaises(ValueError):
            vcol.dumps({"a": [1]}, cluster_by="zzz")
        with self.assertRaises(ValueError):
            vcol.dumps({"a": [1]}, profile="fast")
        with self.assertRaises(TypeError):
            vcol.dumps([1, 2, 3])

    def test_damaged_input_is_rejected_not_crashed(self):
        blob = bytearray(vcol.dumps(table(3000)))
        rejected = 0
        for k in range(0, len(blob), len(blob) // 300 + 1):
            blob[k] ^= 0x55
            try:
                vcol.loads(bytes(blob))
            except core.LayoutError:
                rejected += 1
            blob[k] ^= 0x55
        self.assertGreater(rejected, 200)
        for cut in (0, 7, 100, len(blob) // 2, len(blob) - 1):
            with self.assertRaises(core.LayoutError):
                vcol.loads(bytes(blob[:cut]))
        with self.assertRaises(core.LayoutError):
            vcol.load("/nonexistent/x.vcol")
        self.assertEqual(len(vcol.loads(bytes(blob), crc=False)), 23)

    def test_arrays_are_independent_of_each_other_and_of_the_input(self):
        import gc
        blob = vcol.dumps({"a": np.arange(1000, dtype="i8"), "b": np.arange(1000, dtype="f8")})
        got = vcol.loads(blob)
        del blob
        a = got["a"]
        del got
        gc.collect()
        self.assertEqual(int(a.sum()), 499500)
        a[0] = 7                                              # writable, owned by the array
        self.assertEqual(int(a[0]), 7)


if __name__ == "__main__":
    unittest.main()
