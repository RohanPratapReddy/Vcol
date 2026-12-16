import os
import sys
import tempfile
import unittest

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from vcol import fast as _fast  # noqa: E402
from vcol import table as vt  # noqa: E402

BACKENDS = ("python", "c") if _fast.available() else ("python",)


def make(n=40_000, seed=5):
    rng = np.random.default_rng(seed)
    words = np.array(["alpha", "beta", "gamma", "delta", "éclair", "日本語", "", "x" * 40], dtype=object)
    text = words[rng.integers(0, len(words), n)]
    valid_t = rng.random(n) > 0.1
    price = np.round(rng.random(n) * 1000, 2)
    age = rng.integers(18, 90, n).astype(np.int64)
    age_valid = rng.random(n) > 0.2
    return dict(
        text=[t if v else None for t, v in zip(text, valid_t)],
        price=price,
        age=np.ma.MaskedArray(age, mask=~age_valid),
        flag=rng.random(n) < 0.3,
        ts=np.datetime64("2024-01-01", "us") + np.cumsum(rng.integers(1, 5_000_000, n)).astype("timedelta64[us]"),
        day=(np.datetime64("2020-01-01") + rng.integers(0, 2000, n)).astype("datetime64[D]"),
        noise=rng.random(n),
        small=rng.integers(0, 7, n).astype(np.int8),
    )


def same(a, b):
    if isinstance(a, np.ma.MaskedArray) or isinstance(b, np.ma.MaskedArray):
        ma, mb = np.ma.getmaskarray(a), np.ma.getmaskarray(b)
        return np.array_equal(ma, mb) and np.array_equal(np.ma.getdata(a)[~ma], np.ma.getdata(b)[~mb])
    a, b = np.asarray(a), np.asarray(b)
    if a.dtype == object or b.dtype == object:
        return a.tolist() == b.tolist()
    if a.dtype.kind == "f":
        return np.array_equal(a.view(np.uint64), b.view(np.uint64))
    return np.array_equal(a, b)


def brute(cols, preds):
    n = len(next(iter(cols.values())))
    m = np.ones(n, bool)
    for k, v in preds.items():
        c = cols[k]
        if isinstance(c, np.ma.MaskedArray):
            ok = ~np.ma.getmaskarray(c) & (np.ma.getdata(c) == v) if v is not None else np.ma.getmaskarray(c)
        elif isinstance(c, list):
            ok = np.array([x == v for x in c])
        else:
            ok = np.asarray(c) == v
        m &= ok
    return np.flatnonzero(m)


class TableTests(unittest.TestCase):
    def roundtrip(self, backend="python", **kw):
        cols = make()
        with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as d:       # Windows: arrays that still view the mapped file keep it locked
            p = d + "/t.vcol"
            vt.write_table(cols, p, **kw)
            with vt.Table(p, backend=backend) as t:
                t.verify()
                self.assertEqual(set(t.names), set(cols))
                self.assertEqual(type(t.r).__name__, "CoreC" if backend == "c" else "Reader")
                allc = t.read_all()
                for k, v in cols.items():
                    self.assertTrue(same(allc[k], v if not isinstance(v, list) else np.array(v, dtype=object)), ("read_all", k))
                for k, v in cols.items():
                    got = t.column(k)
                    self.assertTrue(same(got, v if not isinstance(v, list) else np.array(v, dtype=object)), k)
                for preds in ({"text": "gamma"}, {"text": "日本語", "flag": True}, {"text": None}, {"age": None}, {"age": 40, "text": "beta"},
                              {"price": float(cols["price"][3])}, {"ts": cols["ts"][100]}, {"day": cols["day"][7], "small": int(cols["small"][7])},
                              {"text": "missing"}, {"price": 0.123456789}, {"flag": False, "age": 30}):
                    exp = brute(cols, {k: (v.item() if isinstance(v, np.generic) and v.dtype.kind in "iuf" else v) if not isinstance(v, np.datetime64) else None for k, v in preds.items()}) \
                        if not any(isinstance(v, np.datetime64) for v in preds.values()) else None
                    got = t.fetch(preds)
                    if exp is None:
                        m = np.ones(len(cols["ts"]), bool)
                        for k, v in preds.items():
                            m &= np.asarray(cols[k]) == v
                        exp = np.flatnonzero(m)
                    self.assertTrue(np.array_equal(got, exp), preds)
                rows = np.array([5, 99, 1234, 39_999, 0])
                for k, v in cols.items():
                    ref = v if not isinstance(v, list) else np.array(v, dtype=object)
                    self.assertTrue(same(t.take(k, rows), ref[rows]), k)
        return cols

    def test_plain(self):
        for be in BACKENDS:
            self.roundtrip(backend=be)

    def test_clustered(self):
        for be in BACKENDS:
            self.roundtrip(backend=be, cluster_by="small")

    def test_zero_profile_and_levels(self):
        for be in BACKENDS:
            self.roundtrip(backend=be, profile="zero")
            self.roundtrip(backend=be, level=19)

    def test_scaled_float_exact(self):
        cols = {"p": np.round(np.random.default_rng(1).random(30_000) * 500, 2)}
        with tempfile.TemporaryDirectory() as d:
            vt.write_table(cols, d + "/a.vcol")
            with vt.Table(d + "/a.vcol") as t:
                self.assertTrue(same(t.column("p"), cols["p"]))
                self.assertIn(vt.K_SCALED, [e["kind"] for e in t.r.ext.values()])
            bad = {"p": np.array([0.1 + 0.2, 1 / 3, -0.0, 5e-324] * 5000)}
            vt.write_table(bad, d + "/b.vcol")
            with vt.Table(d + "/b.vcol") as t:
                self.assertTrue(same(t.column("p"), bad["p"]))

    def test_errors(self):
        with tempfile.TemporaryDirectory() as d:
            with self.assertRaises(vt.LayoutError):
                vt.write_table({"a": [1, 2], "b": [1]}, d + "/x.vcol")
            with self.assertRaises(vt.LayoutError):
                vt.write_table({"\x00a": [1]}, d + "/x.vcol")

    def test_corruption_is_detected(self):
        import random
        cols = make(5000)
        with tempfile.TemporaryDirectory() as d:
            p = d + "/t.vcol"
            vt.write_table(cols, p, cluster_by="small")
            good = open(p, "rb").read()
            rnd = random.Random(3)
            for _ in range(150):
                b = bytearray(good)
                b[rnd.randrange(len(b))] ^= 1 << rnd.randrange(8)
                open(d + "/m.vcol", "wb").write(b)
                with self.assertRaises(Exception):
                    with vt.Table(d + "/m.vcol") as t:
                        t.verify()
                        for k in t.names:
                            t.column(k)
            for bad in (good[:-1], good + b"\0"):
                open(d + "/m.vcol", "wb").write(bad)
                with self.assertRaises(Exception):
                    vt.Table(d + "/m.vcol")


if __name__ == "__main__":
    unittest.main()
