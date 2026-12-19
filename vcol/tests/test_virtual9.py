"""Virtual columns (transform table, format revision 2, SPEC section 14): computed at read time from a stored column, never stored."""
import hashlib
import os
import struct
import sys
import tempfile
import unittest
import zlib

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import vcol  # noqa: E402
from vcol import core, fast  # noqa: E402
from vcol import table as vt  # noqa: E402

TMP = os.environ.get("TMPDIR") or None
HAVE = fast.available() and fast.writer_available()
R = core.Range
UNITS = ["Y", "M", "W", "D", "h", "m", "s", "ms", "us", "ns"]
OPS = {"year": 1, "month": 2, "day": 3, "hour": 4, "wd": 5}


def footer_version(path):
    return struct.unpack("<H", open(path, "rb").read()[-72 + 4:-72 + 6])[0]


def reference(ts):
    """Independent computation with numpy datetime64 (valid ticks only)."""
    d = ts.astype("M8[D]")
    return {"year": ts.astype("M8[Y]").astype(np.int64) + 1970, "month": ts.astype("M8[M]").astype(np.int64) % 12 + 1,
            "day": (d - ts.astype("M8[M]")).astype(np.int64) + 1, "hour": (ts.astype("M8[h]") - d).astype(np.int64), "wd": (d.astype(np.int64) + 3) % 7}


def patch_header(path, out, fn):
    """Applies fn(bytearray) to a copy of the file and recomputes the header SHA-256 and the footer CRC, so only the change is left to detect."""
    b = bytearray(open(path, "rb").read())
    fn(b)
    hlen = struct.unpack_from("<Q", b, 16)[0]
    b[24:56] = hashlib.sha256(bytes(b[56:hlen])).digest()
    b[-72 + 60:-72 + 64] = struct.pack("<I", zlib.crc32(bytes(b[-72:-12])))
    open(out, "wb").write(b)


@unittest.skipUnless(HAVE, "C extension not available")
class Virtual(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP)
        r = np.random.default_rng(5)
        n = 120_000
        ts = np.datetime64("1969-02-03T04:05:06", "s") + np.sort(r.integers(0, 55 * 365 * 86400, n)).astype("timedelta64[s]")
        ts[7] = np.datetime64("NaT")
        cls.ts, cls.ids = ts, np.arange(n, dtype="i8") - 500
        cls.n = n
        cls.path = cls.dir.name + "/v.vcol"
        cls.virtual = {"year": ("year", "ts"), "month": ("month", "ts"), "day": ("day", "ts"), "hour": ("hour", "ts"), "wd": ("weekday", "ts"), "b": ("bucket", "id", 700)}
        vt.write_table({"ts": ts, "id": cls.ids}, cls.path, virtual=cls.virtual)
        v = ~np.isnat(ts)
        cls.valid = v
        cls.ref = reference(ts)
        cls.ref["b"] = np.floor_divide(cls.ids, 700)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def tables(self, path=None):
        return [vt.Table(path or self.path, backend=b) for b in ("c", "python")]

    def test_the_file_is_revision_2_and_the_columns_are_not_stored(self):
        self.assertEqual(footer_version(self.path), 3)
        plain = self.dir.name + "/plain.vcol"
        vt.write_table({"ts": self.ts, "id": self.ids}, plain)
        self.assertEqual(footer_version(plain), 3)
        self.assertLess(os.path.getsize(self.path) - os.path.getsize(plain), 200)
        for t in self.tables():
            with t:
                self.assertEqual(t.names, ["ts", "id"])
                self.assertEqual([x[0] for x in t.transforms], list(self.virtual))
                t.verify()

    def test_values(self):
        for t in self.tables():
            with t:
                a = t.read_all(list(self.virtual))
                for k, want in self.ref.items():
                    m = np.ma.getmaskarray(a[k])
                    self.assertEqual(int(m.sum()), 0 if k == "b" else int((~self.valid).sum()), k)
                    self.assertTrue((np.ma.getdata(a[k])[~m] == want[~m]).all(), k)
                    c = t.column(k)
                    self.assertTrue((np.ma.getmaskarray(c) == m).all() and (np.ma.getdata(c)[~m] == want[~m]).all(), k)
                rows = np.array([3, 7, 5000, 119999])
                self.assertEqual(t.take("year", rows).tolist(), [int(self.ref["year"][3]), None, int(self.ref["year"][5000]), int(self.ref["year"][119999])])
                self.assertEqual(t.read_all(["id", "b"])["b"][:3].tolist(), [-1, -1, -1])

    def test_predicates(self):
        v, ref = self.valid, self.ref
        for t in self.tables():
            with t:
                for y in (1969, 1985, 2023, 1800, 12000):
                    self.assertEqual(t.fetch({"year": y}).tolist(), np.nonzero(v & (ref["year"] == y))[0].tolist(), y)
                want = np.nonzero(v & (ref["year"] >= 1980) & (ref["year"] <= 1989))[0].tolist()
                for rg in (R(1980, 1989), R(1979, 1990, True, True), R(1979.5, 1989.5)):
                    self.assertEqual(t.fetch({"year": rg}).tolist(), want)
                self.assertEqual(t.count({"year": R(1980, 1989)}), len(want))
                self.assertEqual(t.fetch({"year": 1985.5}).tolist(), [])
                self.assertEqual(t.fetch({"year": R(lo=2300)}).tolist(), [])
                for b in (-2, 0, 17, 171, 172, 10 ** 6):
                    self.assertEqual(t.fetch({"b": b}).tolist(), np.nonzero(ref["b"] == b)[0].tolist(), b)
                self.assertEqual(t.fetch({"b": R(hi=3, hi_open=True)}).tolist(), np.nonzero(ref["b"] < 3)[0].tolist())
                self.assertEqual(t.fetch({"wd": 2, "year": 1999}).tolist(), np.nonzero(v & (ref["wd"] == 2) & (ref["year"] == 1999))[0].tolist())
                self.assertEqual(t.fetch({"month": R(lo=11), "b": R(100, 140)}).tolist(), np.nonzero(v & (ref["month"] >= 11) & (ref["b"] >= 100) & (ref["b"] <= 140))[0].tolist())
                cut = np.datetime64("1999-06-01")
                self.assertEqual(t.fetch({"year": 1999, "ts": R(lo=cut)}).tolist(), np.nonzero(v & (ref["year"] == 1999) & (self.ts >= cut))[0].tolist())
                self.assertEqual(t.fetch({"ts": R(lo=cut), "year": 1999}).tolist(), np.nonzero(v & (ref["year"] == 1999) & (self.ts >= cut))[0].tolist())
                self.assertEqual(t.fetch({"year": None}).tolist(), [7])
                self.assertEqual(t.fetch({"hour": 25}).tolist(), [])

    def test_every_unit_and_extreme_ticks_agree_in_both_implementations(self):
        r = np.random.default_rng(9)
        for unit in range(10):
            lim = [1 << 31, 1 << 35, 1 << 37, 1 << 40, (1 << 40) * 24, (1 << 40) * 1440, (1 << 40) * 86400, 1 << 62, 1 << 62, 1 << 62][unit]
            edge = [0, 1, -1, 59, 60, 3599, 3600, 86399, 86400, -86400, -86401, lim, -lim, lim + 1, -lim - 1, 2 ** 63 - 1, -2 ** 63 + 1, -2 ** 63]
            ticks = np.concatenate([np.array(edge, dtype=np.int64), r.integers(-lim, lim, 20000), r.integers(-10 ** 6, 10 ** 6, 5000)])
            for op in (1, 2, 3, 4, 5):
                a, ma = fast.ext().transform(op, 0, ticks, unit)
                b, mb = core.virtual_values(op, 0, ticks, unit)
                ma = np.zeros(len(ticks), bool) if ma is None else ma
                mb = np.zeros(len(ticks), bool) if mb is None else mb
                self.assertTrue((ma == mb).all(), (unit, op))
                self.assertTrue((a[~ma] == b[~mb]).all(), (unit, op))
        for step in (1, 7, 1000, 2 ** 40):
            ticks = np.concatenate([np.array([0, -1, 2 ** 63 - 1, -2 ** 63 + 2], dtype=np.int64), r.integers(-10 ** 12, 10 ** 12, 5000)])
            a, _ = fast.ext().transform(6, step, ticks, 0)
            b, _ = core.virtual_values(6, step, ticks, 0)
            self.assertTrue((a == b).all() and (a == np.floor_divide(ticks, step)).all(), step)

    def test_other_units_through_a_file(self):
        base = np.datetime64("2001-09-09T01:46:40", "ns")
        for unit in ("D", "ms", "ns"):
            ts = (base.astype(f"M8[{unit}]") + np.arange(5000).astype("m8[D]") * 11).astype(f"M8[{unit}]")
            p = self.dir.name + f"/u_{unit}.vcol"
            vt.write_table({"ts": ts}, p, virtual={"y": ("year", "ts"), "d": ("day", "ts")})
            ref = reference(ts)
            for t in self.tables(p):
                with t:
                    a = t.read_all(["y", "d"])
                    self.assertTrue((a["y"] == ref["year"]).all() and (a["d"] == ref["day"]).all())
                    self.assertEqual(t.fetch({"y": 2005}).tolist(), np.nonzero(ref["year"] == 2005)[0].tolist())

    def test_arrow_and_pandas(self):
        import pyarrow as pa
        for t in self.tables():
            with t:
                tb = t.to_arrow(["ts", "year", "b"])
                self.assertEqual(tb.column_names, ["ts", "year", "b"])
                self.assertEqual(tb.column("year").null_count, 1)
                self.assertEqual(tb.column("b").to_numpy().tolist()[:2], [-1, -1])

    def test_append_and_compact_keep_the_virtual_columns(self):
        p = self.dir.name + "/app.vcol"
        vt.write_table({"ts": self.ts[:5000], "id": self.ids[:5000]}, p, virtual=self.virtual)
        vt.append_table(p, {"ts": self.ts[5000:6000], "id": self.ids[5000:6000]})
        vt.compact(p)
        for t in self.tables(p):
            with t:
                self.assertEqual(t.nrows, 6000)
                self.assertEqual([x[0] for x in t.transforms], list(self.virtual))
                self.assertEqual(t.fetch({"year": 1990}).tolist(), np.nonzero(self.valid[:6000] & (self.ref["year"][:6000] == 1990))[0].tolist())

    def test_a_streamed_write_keeps_them(self):
        p = self.dir.name + "/stream.vcol"
        from vcol import stream as vs
        vs.write_stream(lambda: iter([{"ts": self.ts[:3000], "id": self.ids[:3000]}, {"ts": self.ts[3000:6000], "id": self.ids[3000:6000]}]), p, transforms=vt._xforms(self.virtual))
        with vt.Table(p) as t:
            self.assertEqual(len(t.transforms), 6)
            self.assertEqual(t.fetch({"b": 3}).tolist(), np.nonzero(self.ref["b"][:6000] == 3)[0].tolist())

    def test_the_writer_rejects_bad_definitions(self):
        p = self.dir.name + "/bad.vcol"
        cols = {"ts": self.ts[:100], "id": self.ids[:100], "f": np.arange(100.0)}
        for bad in ({"y": ("year", "nope")}, {"y": ("year", "id")}, {"b": ("bucket", "ts", 5)}, {"b": ("bucket", "f", 5)}, {"b": ("bucket", "id", 0)}, {"b": ("bucket", "id", -3)},
                    {"ts": ("year", "ts")}, {"y": ("year", "ts", 3)}, {"y": ("century", "ts")}, {"": ("year", "ts")}):
            with self.assertRaises(Exception, msg=str(bad)):
                vt.write_table(cols, p, virtual=bad)
        with self.assertRaises(Exception):
            vt.write_table(cols, p, virtual=[("y", 1, "ts", 0), ("y", 2, "ts", 0)])          # duplicate name

    def test_a_forged_table_is_rejected(self):
        with open(self.path, "rb") as fh:
            good = fh.read()
        hlen = struct.unpack_from("<Q", good, 16)[0]
        i = good.index(b"XTAB", 56, hlen)
        size = struct.unpack_from("<I", good, 75 + 8)[0]                 # xsz field: after csz, psz
        self.assertEqual(good[i + 4 + size:i + 8 + size], b"xtab")
        nlw = 1
        e0 = i + 4                                                       # first entry: name_len(1) op(1) src_len(1) step(8) name src
        cases = {
            "unknown op": (e0 + nlw, 9),
            "op bucket on a datetime": (e0 + nlw, 6),
            "source length too long": (e0 + nlw + 1, 200),
        }
        for what, (pos, val) in cases.items():
            out = self.dir.name + "/forged.vcol"
            patch_header(self.path, out, lambda b: b.__setitem__(pos, val))
            with self.assertRaises(Exception, msg=what):
                vt.Table(out, backend="c")
            with self.assertRaises(Exception, msg=what):
                vt.Table(out, backend="python")
        out = self.dir.name + "/v1.vcol"                                 # a transform table in a version 1 file
        patch_header(self.path, out, lambda b: b.__setitem__(slice(len(b) - 72 + 4, len(b) - 72 + 6), struct.pack("<H", 1)))
        for be in ("c", "python"):
            with self.assertRaises(Exception):
                vt.Table(out, backend=be)

    def test_a_bad_name_or_source_is_rejected(self):
        with open(self.path, "rb") as fh:
            good = fh.read()
        hlen = struct.unpack_from("<Q", good, 16)[0]
        i = good.index(b"XTAB", 56, hlen) + 4
        # entry 0 is ("year", op 1, "ts"): name at i + 11, source right after
        pos_name, pos_src = i + 11, i + 11 + 4
        w = good.index(b"wd", i)                                           # the virtual column "wd" (two bytes, like the stored "id")
        self.assertEqual(good[pos_name:pos_name + 4], b"year")
        self.assertEqual(good[pos_src:pos_src + 2], b"ts")
        for what, edit in (("a NUL in the name", lambda b: b.__setitem__(pos_name + 1, 0)), ("the name of a stored column", lambda b: b.__setitem__(slice(w, w + 2), b"id")),
                           ("source is not a column", lambda b: b.__setitem__(pos_src, ord("x")))):
            out = self.dir.name + "/forged2.vcol"
            patch_header(self.path, out, edit)
            for be in ("c", "python"):
                with self.assertRaises(Exception, msg=(what, be)):
                    vt.Table(out, backend=be)


@unittest.skipUnless(HAVE, "C extension not available")
class TextTransforms(unittest.TestCase):
    """Ops 7 (characters) and 8 (UTF-8 bytes) of a text column; a null stays null."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(dir=TMP)
        r = np.random.default_rng(5)
        words = np.array(["", "a", "é", "日本語", "hello", "\U0001F600x", None], dtype=object)
        self.w = words[r.integers(0, 7, 20_000)]
        self.cols = {"w": self.w, "id": np.arange(len(self.w))}
        self.path = self.dir.name + "/t.vcol"
        vt.write_table(self.cols, self.path, virtual={"n": ("length", "w"), "b": ("bytes", "w")})

    def tearDown(self):
        self.dir.cleanup()

    def test_values_conditions_take_and_both_readers(self):
        wn = np.array([-1 if x is None else len(x) for x in self.w])
        wb = np.array([-1 if x is None else len(x.encode()) for x in self.w])
        for be in ("c", "python"):
            with vt.Table(self.path, backend=be) as t:
                t.verify()
                got = t.read_all(["n", "b"])
                for k, ref in (("n", wn), ("b", wb)):
                    self.assertEqual(got[k].dtype, np.int32)
                    self.assertTrue(np.array_equal(np.ma.getmaskarray(got[k]), ref < 0), be)
                    self.assertTrue(np.array_equal(np.ma.filled(got[k], -1), ref), (be, k))
                self.assertTrue(np.array_equal(np.sort(t.fetch({"n": 3})), np.flatnonzero(wn == 3)))
                self.assertEqual(t.count({"b": 9}), int((wb == 9).sum()))
                self.assertEqual(t.count({"n": R(lo=2, hi=4), "b": R(lo=5)}), int(((wn >= 2) & (wn <= 4) & (wb >= 5)).sum()))
                self.assertEqual(np.ma.filled(t.take("b", [0, 1, 2, 3]), -1).tolist(), wb[:4].tolist())

    def test_the_source_must_be_text_and_the_table_survives_rewrites(self):
        with self.assertRaises(core.LayoutError):
            vt.write_table({"x": np.arange(5)}, self.dir.name + "/x.vcol", virtual={"n": ("length", "x")})
        with self.assertRaises(ValueError):
            vt.write_table(self.cols, self.dir.name + "/x.vcol", virtual={"n": ("length", "w", 3)})
        vt.append_table(self.path, {"w": self.w[:50], "id": np.arange(50)})
        vt.compact(self.path)
        with vt.Table(self.path) as t:
            t.verify()
            self.assertEqual([x[:2] for x in t.transforms], [("n", 7), ("b", 8)])
            self.assertEqual(t.nrows, len(self.w) + 50)
            self.assertEqual(int(np.ma.filled(t.read_all(["n"])["n"], -1)[-50:].sum()), sum(-1 if x is None else len(x) for x in self.w[:50]))


if __name__ == "__main__":
    unittest.main()
