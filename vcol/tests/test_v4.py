"""Compound layout (footer version 4). Needs `make v4`."""
import decimal
import os
import struct
import sys
import tempfile
import unittest

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import vcol  # noqa: E402
from vcol import v4  # noqa: E402
from vcol import _native

if _native.find("_v4") is None:
    raise unittest.SkipTest("the version 4 library is not built (make v4)")

PNG = b"\x89PNG\r\n\x1a\n" + bytes(range(256)) * 4
SVG = b"<svg xmlns='http://www.w3.org/2000/svg'>" + b"<rect/>" * 200 + b"</svg>"


def table(n):
    r = np.random.default_rng(n)
    nulls = [i % 7 == 3 for i in range(n)]
    pick = lambda f: [None if nulls[i] else f(i) for i in range(n)]
    return {
        "id": np.arange(n, dtype="i8"),
        "small": r.integers(-100, 100, n).astype("i2"),
        "score": np.ma.array(np.round(r.random(n) * 100, 2), mask=nulls),
        "raw": r.random(n).astype("f4"),
        "flag": r.integers(0, 2, n).astype(bool),
        "when": np.arange(n).astype("datetime64[s]"),
        "text": pick(lambda i: ["red", "grün", "", "blue"][i % 4]),
        "letter": v4.Char(pick(lambda i: "aé€"[i % 3])),
        "price": v4.Decimal(np.arange(n) * 101, 2),
        "size": v4.Ordinal(pick(lambda i: "SML"[i % 3]), ["S", "M", "L"]),
        "colour": v4.Nominal(pick(lambda i: ["c%d" % (i % 300)][0])),
        "emb": v4.Vector(r.random((n, 16)).astype("f4")),
        "mat": v4.Matrix(r.integers(0, 5, (n, 3, 4)).astype("i4"), valid=[not x for x in nulls]),
        "ten": v4.Tensor(r.integers(0, 3, (n, 2, 3, 4)).astype("u1")),
        "pcm": v4.Audio(r.integers(-9, 9, (n, 100, 2)).astype("i2")),
        "pic": v4.Image(pick(lambda i: [PNG, SVG, b""][i % 3])),
        "doc": v4.Json(pick(lambda i: {"k": i, "tags": ["a"] * (i % 3), "s": "é"})),
        "cfg": v4.Yaml(pick(lambda i: "a: %d\n" % i)),
    }


def get(path):
    with open(path, "rb") as f:
        return f.read()


def put(path, data):
    with open(path, "wb") as f:
        f.write(data)


class V4(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.path = os.path.join(self.dir.name, "t.vcol")

    def tearDown(self):
        self.dir.cleanup()

    def check(self, t, f, n):
        nulls = np.array([i % 7 == 3 for i in range(n)])
        self.assertEqual(f.names, list(t))
        for name in ("id", "small", "raw", "flag"):
            np.testing.assert_array_equal(f.read(name), t[name])
            self.assertEqual(f.read(name).dtype, t[name].dtype)
        np.testing.assert_array_equal(np.ma.getmaskarray(f.read("score")), nulls)
        np.testing.assert_array_equal(np.ma.compressed(f.read("score")), t["score"].compressed())
        np.testing.assert_array_equal(f.read("when"), t["when"])
        self.assertEqual(f.read("text"), t["text"])
        self.assertEqual(f.read("letter"), t["letter"].values)
        self.assertEqual(f.read("price"), [decimal.Decimal(i * 101).scaleb(-2) for i in range(n)])
        self.assertEqual(f.read("size"), t["size"].values)
        self.assertEqual(f.read("colour"), t["colour"].values)
        for name in ("emb", "ten", "pcm"):
            np.testing.assert_array_equal(f.read(name), t[name].values)
            self.assertEqual(f.shape(name), t[name].values.shape[1:])
        m = f.read("mat")
        np.testing.assert_array_equal(np.asarray(m), np.where(nulls[:, None, None], 0, t["mat"].values))
        np.testing.assert_array_equal(np.ma.getmaskarray(m)[:, 0, 0], nulls)
        self.assertEqual(f.read("pic"), t["pic"].values)
        self.assertEqual([None if d is None else __import__("json").loads(d) for d in f.read("doc")], t["doc"].values)
        self.assertEqual(f.read("cfg"), t["cfg"].values)
        a, b = n // 3, min(n - n // 3, 50)
        np.testing.assert_array_equal(f.read("emb", a, b), t["emb"].values[a:a + b])
        self.assertEqual(f.item("pic", n - 1), t["pic"].values[n - 1])
        f.verify()

    def test_round_trip(self):
        for n, kw in [(1, {}), (50, {}), (3000, {"chunk_rows": 512}), (200, {"level": -1})]:
            with self.subTest(n=n, **kw):
                t = table(n)
                v4.write(self.path, t, **kw)
                with v4.open(self.path) as f:
                    self.check(t, f, n)
                self.assertEqual(sorted(os.listdir(self.dir.name)), ["t.vcol"])

    def test_many_blocks_and_rows(self):
        n = 70000
        emb = np.arange(n * 4, dtype="f4").reshape(n, 4)
        wide = np.random.default_rng(1).integers(0, 9, (n // 1000, 20000)).astype("f8")
        v4.write(self.path, {"id": np.arange(n), "emb": v4.Vector(emb)})
        with v4.open(self.path) as f:
            np.testing.assert_array_equal(f.read("emb"), emb)
            np.testing.assert_array_equal(f.read("emb", 65000, 4500), emb[65000:69500])
            np.testing.assert_array_equal(f.read("id"), np.arange(n))
            f.verify()
        v4.write(self.path, {"id": np.arange(len(wide)), "wide": v4.Vector(wide)})          # a row larger than one block
        with v4.open(self.path) as f:
            np.testing.assert_array_equal(f.read("wide", 3, 2), wide[3:5])
            f.verify()

    def test_header_and_modes(self):
        v4.write(self.path, {"id": np.arange(4), "v": v4.Vector(np.ones((4, 2), "f4"))})
        b = get(self.path)
        self.assertEqual(b[:8], b"VCL9\x00\x40\x00\x00")
        self.assertEqual(struct.unpack_from("<H", b, len(b) - 68), (4,))
        self.assertEqual((b[72] & 3, b[74]), (2, 0))
        self.assertEqual(b[211:215], b"CTB4")
        with v4.open(self.path, profile=1) as f:
            self.assertEqual(f.mode, 0)
        with self.assertRaises(Exception):
            vcol.read(self.path)                                                            # version 3 readers refuse it
        v4.write(self.path, {"id": np.arange(2), "d": v4.Json([{}, {"a": 1}])})
        with v4.open(self.path) as f:
            self.assertEqual(f.mode, 1)
        with self.assertRaisesRegex(ValueError, "profile 2"):
            v4.open(self.path, profile=1)

    def test_duplicates_are_stored_once(self):
        blob = np.random.default_rng(0).bytes(50000)
        v4.write(self.path, {"id": np.arange(20), "pic": v4.Image([blob] * 20)})
        self.assertLess(os.path.getsize(self.path), 60000)
        with v4.open(self.path) as f:
            self.assertEqual(f.read("pic"), [blob] * 20)
            f.verify()

    def test_every_changed_byte_is_rejected(self):
        t = {"id": np.arange(5), "s": ["a", "b", None, "a", "c"], "o": v4.Ordinal(["x", "y", "x", None, "y"], ["x", "y"]),
             "v": v4.Vector(np.ones((5, 3), "f4"), valid=[1, 1, 0, 1, 1]), "p": v4.Image([PNG[:40], None, b"abc", b"abc", b""])}
        v4.write(self.path, t)
        good = bytearray(get(self.path))
        for i in range(len(good)):
            bad = bytearray(good)
            bad[i] ^= 1
            put(self.path, bad)
            with self.assertRaises(ValueError, msg=f"byte {i} of {len(good)}"):
                with v4.open(self.path) as f:
                    f.verify()
        for cut in (0, 100, len(good) // 2, len(good) - 1):
            put(self.path, good[:cut])
            with self.assertRaises(ValueError):
                v4.open(self.path)

    def test_refused_input(self):
        for bad in [{"id": np.arange(2), "x": np.arange(3)},
                    {"id": np.arange(2), "s": v4.Ordinal(["a", "z"], ["a"])}, {"id": np.arange(2), "c": v4.Char(["ab", "c"])},
                    {"id": np.arange(2), "v": v4.Matrix(np.ones((2, 3), "f4"))}, {"id": np.arange(2), "d": v4.Json([float("nan"), 1])}]:
            with self.assertRaises(ValueError):
                v4.write(self.path, bad)
            self.assertEqual(os.listdir(self.dir.name), [])



def smooth(rows, shape, dtype="f4"):
    rng = np.random.default_rng(5)
    base = [rng.normal(size=shape) for _ in range(3)]
    return np.stack([sum(np.sin(r / 7 + k) * b for k, b in enumerate(base)) for r in range(rows)]).astype(dtype)


class V4More(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.path = os.path.join(self.dir.name, "t.vcol")

    def tearDown(self):
        self.dir.cleanup()

    def test_codec_columns(self):
        x = smooth(40, (16, 16))
        pix = (np.clip(smooth(40, (24, 32, 3)) * 30 + 128, 0, 255)).astype("u1")
        for level in (3, -1):
            v4.write(self.path, {"t": v4.Matrix(x, codec="gsrvt"), "p": v4.Image(pix, codec="gsrvq"),
                                 "l": v4.Matrix(x, max_rmse=0.05), "q": v4.Image(pix, max_rmse=4)}, chunk_rows=7, level=level)
            with v4.open(self.path) as f:
                np.testing.assert_array_equal(f.read("t"), x)
                np.testing.assert_array_equal(f.read("p"), pix)
                np.testing.assert_array_equal(f.read("t", 13, 9), x[13:22])
                np.testing.assert_array_equal(f.read("p", 39, 1), pix[39:])
                self.assertLessEqual(float(np.sqrt(np.mean((f.read("l") - x) ** 2))), 0.0501)
                self.assertLessEqual(float(np.sqrt(np.mean((f.read("q").astype("f8") - pix) ** 2))), 4.001)
                f.verify()

    def test_codec_nulls_and_varying_shapes(self):
        pics = [np.arange(i * 6 + 6, dtype="u1").reshape(i + 1, 6) if i % 4 != 1 else None for i in range(10)]
        vecs = [np.arange(i, dtype="f4") if i % 3 else None for i in range(10)]
        for codec in (None, "gsrvq"):
            v4.write(self.path, {"p": v4.Image(pics, codec=codec), "v": v4.Vector(vecs)}, chunk_rows=3)
            with v4.open(self.path) as f:
                self.assertIsNone(f.shape("v"))
                self.assertEqual(f.shape("v", 7), (7,))
                for name, want in (("p", pics), ("v", vecs)):
                    got = f.read(name, 2)
                    for g, w in zip(got, want[2:]):
                        if w is None:
                            self.assertIsNone(g)
                        else:
                            np.testing.assert_array_equal(g, w)
                f.verify()

    def test_nested_tables(self):
        orders = [[{"sku": "a", "qty": 2, "tags": ["x"]}, {"sku": "b", "qty": None, "tags": []}], None, [],
                  [{"sku": "c", "qty": 7, "tags": None}]]
        v4.write(self.path, {"id": np.arange(4), "orders": v4.Table(orders, {"qty": {"t": "i4"}}), "empty": v4.Table([None, [], None, []])})
        with v4.open(self.path) as f:
            self.assertEqual(f.dtype("orders"), "table")
            self.assertEqual(f.read("orders"), orders)
            self.assertEqual(f.read("orders", 3), orders[3:])
            self.assertEqual(f.read("empty"), [None, [], None, []])
            f.verify()

    def test_documents_by_field(self):
        docs = [{"name": "n%d" % i, "n": i, "m": {"w": smooth(1, (4,))[0] + i, "note": "z"}, "items": [{"k": i}]} for i in range(50)]
        types = {"m.w": {"t": "vector", "elem": "f4"}, "items": {"t": "table"}}
        ids = np.arange(100, 150)
        for mode in ("shredded", "hashed"):
            v4.write(self.path, {"id": ids, "d": v4.Json(docs, mode, "id" if mode == "hashed" else None, types)})
            with v4.open(self.path) as f:
                got = f.read("d")
                for g, w in zip(got, docs):
                    np.testing.assert_array_equal(g["m"].pop("w"), w["m"]["w"])
                    self.assertEqual(g, {**w, "m": {"note": "z"}})
                which = 107 if mode == "hashed" else 7
                self.assertEqual(f.field("d", which, "name"), "n7")
                self.assertEqual(f.field("d", which, "m.note"), "z")
                np.testing.assert_array_equal(f.field("d", which, "m.w"), docs[7]["m"]["w"])
                self.assertEqual(f.field("d", which, "items"), [{"k": 7}])
                if mode == "hashed":
                    self.assertEqual(f.get("d", 149)["n"], 49)
                    self.assertRaises(KeyError, f.get, "d", 5)
                f.verify()

    def test_collection_and_av(self):
        v4.write_collection(self.path, [{"_id": "a", "v": 1}, {"_id": "b", "v": [True, None]}])
        with v4.open(self.path) as f:
            self.assertEqual(f.mode, 2)
            self.assertEqual(f.get("doc", "b"), {"v": [True, None]})
            self.assertEqual(f.read("_id"), ["a", "b"])
        clips = [np.full((3, 8, 8, 3), i, "u1") for i in range(4)]
        sound = [np.arange(100 + i, dtype="i2") for i in range(4)]
        clips[2] = sound[2] = None
        v4.write(self.path, {"av": v4.AV(clips, sound, fps=30, sample_rate=8000)})
        with v4.open(self.path) as f:
            got = f.read("av", 1, 3)
            self.assertIsNone(got[1])
            np.testing.assert_array_equal(got[2][0], clips[3])
            np.testing.assert_array_equal(got[2][1], sound[3])
            f.verify()

    def test_cluster_append_compact(self):
        def cols(start, n):
            ids = np.arange(start, start + n)
            return {"k": (ids * 37) % 101, "s": ["s%d" % i for i in ids], "m": v4.Matrix(smooth(n, (3, 4)) + start, codec="gsrvt"),
                    "c": v4.Nominal(["ab"[i % 2] for i in ids]), "t": v4.Table([[{"a": int(i)}] for i in ids]),
                    "d": v4.Json([{"i": int(i)} for i in ids], "shredded")}
        v4.write(self.path, cols(0, 20), cluster_by="k")
        with v4.open(self.path) as f:
            self.assertEqual(f.cluster_by, "k")
            k = f.read("k")
            self.assertTrue(np.all(np.diff(k) >= 0))
            order = f.original_rows()
            np.testing.assert_array_equal(k, cols(0, 20)["k"][order])
            self.assertEqual(f.read("s"), ["s%d" % i for i in order])
        v4.write(self.path, cols(0, 20))
        v4.append(self.path, cols(20, 5))
        v4.append(self.path, cols(25, 1))
        self.assertRaises(ValueError, v4.append, self.path, {"k": np.arange(2)})
        want = None
        with v4.open(self.path) as f:
            self.assertEqual(f.nrows, 26)
            self.assertEqual(len(f.files), 3)
            f.verify()
            want = {n: f.read(n) for n in f.names}
        v4.compact(self.path)
        with v4.open(self.path) as f:
            self.assertEqual(f.nrows, 26)
            self.assertNotIsInstance(f, v4.Dataset)
            for n in f.names:
                got = f.read(n)
                if isinstance(got, np.ndarray):
                    np.testing.assert_array_equal(got, want[n])
                else:
                    self.assertEqual(got, want[n])
        self.assertEqual(sorted(os.listdir(self.dir.name)), ["t.vcol", "t.vcol.lock"])

    def test_profiles(self):
        a = {"x": np.zeros(1000), "v": v4.Vector(np.zeros((1000, 4), "f4")), "s": ["aaaaaaaaaaaaaaaaaaa%d" % (i % 3) for i in range(1000)]}
        v4.write(self.path, a)
        self.assertRaises(ValueError, v4.open, self.path, 0)
        v4.open(self.path, 1).close()
        v4.write(self.path, a, level=-1)
        with v4.open(self.path, 0) as f:
            np.testing.assert_array_equal(f.read("x"), a["x"])
        v4.write(self.path, {"i": v4.Image([np.zeros((2, 2), "u1")], codec="gsrvq")}, level=-1)
        for p in (0, 1):
            self.assertRaises(ValueError, v4.open, self.path, p)

    def test_changed_bytes_of_new_kinds(self):
        v4.write(self.path, {"v": v4.Vector([np.arange(3, dtype="f4"), np.arange(5, dtype="f4")]), "m": v4.Matrix(smooth(2, (4, 4)), codec="gsrvt"),
                             "p": v4.Image([np.zeros((4, 4), "u1"), None], codec="gsrvq"), "t": v4.Table([[{"a": 1}], None])})
        good = open(self.path, "rb").read()
        with v4.open(self.path) as f:
            f.verify()
        for i in range(len(good)):
            bad = bytearray(good)
            bad[i] ^= 0x10
            try:
                with v4.File(bytes(bad)) as f:
                    f.verify()
            except ValueError:
                continue
            self.fail(f"byte {i} of {len(good)} changed without notice")


def same(t, got, want):
    if isinstance(want, np.ndarray):
        t.assertEqual(got.dtype.str, want.dtype.str)
        np.testing.assert_array_equal(np.ma.getmaskarray(got), np.ma.getmaskarray(want))
        np.testing.assert_array_equal(np.ma.filled(got, 0), np.ma.filled(want, 0))
    elif want and any(isinstance(x, np.ndarray) for x in want):
        t.assertEqual(len(got), len(want))
        for g, w in zip(got, want):
            t.assertEqual(g is None, w is None)
            if w is not None:
                np.testing.assert_array_equal(g, w)
    else:
        t.assertEqual(got, want)


class PythonReader(unittest.TestCase):
    """the second reader must agree with the C reader, and refuse the same damage."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.path = os.path.join(self.dir.name, "t.vcol")

    def tearDown(self):
        self.dir.cleanup()

    def columns(self, n):
        rng = np.random.default_rng(2)
        ints = np.arange(n) * 3 - 7
        return {"id": ints, "f": np.ma.array(rng.normal(size=n), mask=np.arange(n) % 5 == 2), "s": [None if i % 7 == 3 else "w%d" % (i % 11) for i in range(n)],
                "b": rng.integers(0, 2, n).astype(bool), "t": np.arange(n).astype("datetime64[s]"), "d": v4.Decimal(ints, 2),
                "c": v4.Char(["x"] * n), "o": v4.Ordinal([["lo", "hi"][i % 2] for i in range(n)], ["lo", "hi"]), "two": np.round(ints / 100, 2),
                "v": v4.Vector(rng.normal(size=(n, 6)).astype("f4"), np.arange(n) % 9 != 4), "r": v4.Matrix([None if i % 4 == 1 else np.full((i % 3 + 1, 2), i, "f4") for i in range(n)])}

    def test_agrees_with_the_c_reader(self):
        from vcol import v4py
        for n, kw in [(1, {}), (300, {}), (20000, {}), (100, {"level": -1}), (500, {"cluster_by": "s"})]:
            with self.subTest(n=n, **kw):
                v4.write(self.path, self.columns(n), **kw)
                with v4.open(self.path, 1) as a, v4py.File(self.path, 0 if kw.get("level") == -1 else 1) as b:
                    self.assertEqual(b.names, a.names)
                    self.assertEqual(b.cluster_by, a.cluster_by)
                    for name in a.names:
                        self.assertEqual(b.dtype(name), a.dtype(name))
                        same(self, b.read(name), a.read(name))
                        lo, k = n // 3, n - n // 3
                        same(self, b.read(name, lo, k), a.read(name, lo, k))
                    b.verify()

    def test_profile_and_damage(self):
        from vcol import v4py
        v4.write(self.path, {"i": v4.Image([np.zeros((2, 2), "u1")], codec="gsrvq")})
        self.assertRaises(ValueError, v4py.File, self.path)
        v4.write(self.path, self.columns(12))
        good = open(self.path, "rb").read()
        for i in range(len(good)):
            bad = bytearray(good)
            bad[i] ^= 0x04
            with open(self.path, "wb") as f:
                f.write(bad)
            try:
                with v4py.File(self.path) as f:
                    f.verify()
            except ValueError:
                continue
            self.fail(f"byte {i} of {len(good)} changed without notice")


class FreshProcess(unittest.TestCase):
    """the libraries load things on first use: a file with no scalar column must work as the first thing a process does."""

    def test_first_call(self):
        import subprocess
        root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        code = ("import sys, numpy as np; sys.path.insert(0, sys.argv[1]); from vcol import v4\n"
                "v4.write(sys.argv[2], {'p': v4.Image([np.zeros((4, 4), 'u1'), None], codec='gsrvq')}) if sys.argv[3] == 'w' else v4.open(sys.argv[2]).verify()")
        with tempfile.TemporaryDirectory() as d:
            for step in "wr":
                subprocess.run([sys.executable, "-c", code, root, os.path.join(d, "t"), step], check=True, timeout=120)

if __name__ == "__main__":
    unittest.main()
