"""Merged-key components beyond text, bool and integer: nullable columns, datetimes, decimals and exact-decimal floats (SPEC section 17)."""
import decimal
import json
import os
import sys
import tempfile
import unittest

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import vcol  # noqa: E402
from vcol import fast, stream as vs, table as vt  # noqa: E402

TMP = os.environ.get("TMPDIR") or None
HAVE = fast.available() and fast.writer_available()
D = decimal.Decimal


def data(n=40_000, seed=1):
    r = np.random.default_rng(seed)
    names = np.array(["US", "DE", "FR", "", "é"], dtype=object)
    return {
        "name": np.ma.masked_array(names[r.integers(0, 5, n)], mask=r.random(n) < 0.15),                  # nullable text (and "" is also a real value)
        "n": np.ma.masked_array(r.integers(-5, 20, n).astype("i4"), mask=r.random(n) < 0.2),               # nullable integer
        "flag": np.ma.masked_array(r.random(n) < 0.4, mask=r.random(n) < 0.1),                              # nullable bool
        "when": np.where(r.random(n) < 0.1, np.datetime64("NaT"), np.datetime64("2024-03-01", "s") + r.integers(0, 40, n).astype("m8[s]") * 3600),
        "day": np.datetime64("2020-01-01", "D") + r.integers(0, 30, n).astype("m8[D]"),                    # datetime without NaT
        "price": np.array([D(int(x)).scaleb(-2) for x in r.integers(100, 400, n)], dtype=object),          # decimal(2)
        "mprice": np.array([None if r.random() < 0.1 else D(int(x)).scaleb(-3) for x in r.integers(0, 30, n)], dtype=object),   # nullable decimal(3)
        "cost": np.round(r.integers(0, 50, n) / 4, 2),                                                     # exact decimals: 0.25 steps
        "mcost": np.ma.masked_array(np.round(r.integers(0, 40, n) * 0.1, 1), mask=r.random(n) < 0.2),
        "id": np.arange(n),
    }


def spec_of(t, comps_of):
    for name, comps in t.merges.items():
        if [c[0] for c in comps] == comps_of:
            return name, comps
    raise AssertionError(comps_of)


def brute(cols, preds):
    keep = np.ones(len(cols["id"]), bool)
    for k, v in preds.items():
        a = cols[k]
        if isinstance(a, np.ma.MaskedArray):
            m = np.ma.getmaskarray(a)
            d = np.ma.getdata(a)
            keep &= m if v is None else (~m & (d == v))
        elif a.dtype.kind == "M":
            keep &= np.isnat(a) if v is None else (a == np.datetime64(v, np.datetime_data(a.dtype)[0]))
        elif a.dtype == object:
            keep &= np.array([x is None for x in a]) if v is None else np.array([x is not None and x == v for x in a])
        else:
            keep &= a == v
    return np.flatnonzero(keep)


@unittest.skipUnless(HAVE, "C extension not available")
class Kinds(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP)
        cls.cols = data()
        cls.path = cls.dir.name + "/k.vcol"
        cls.groups = [["name", "n"], ["flag", "n"], ["when", "name"], ["day", "n"], ["price", "mprice"], ["cost", "mcost"], ["mcost", "n"], ["price", "cost", "day", "flag"]]
        vt.write_table(cls.cols, cls.path, merge=cls.groups)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def test_kinds_are_recorded(self):
        with vt.Table(self.path) as t:
            t.verify()
            kinds = {tuple(c[0] for c in comps): [c[1] for c in comps] for comps in t.merges.values()}
            self.assertEqual(kinds[("name", "n")], ["t", "i"])
            self.assertEqual(kinds[("when", "name")], ["d", "t"])
            self.assertEqual(kinds[("price", "mprice")], ["m", "m"])
            self.assertEqual(kinds[("cost", "mcost")], ["f", "f"])
            self.assertEqual(kinds[("price", "cost", "day", "flag")], ["m", "f", "d", "b"])
            nullable = {c[0]: c[4] for comps in t.merges.values() for c in comps}
            self.assertEqual(nullable, {"name": True, "n": True, "flag": True, "when": True, "day": False, "price": False, "mprice": True, "cost": False, "mcost": True})

    def test_equality_matches_a_scan_including_nulls(self):
        c = self.cols
        cases = [{"name": "US", "n": 3}, {"name": None, "n": 3}, {"name": "US", "n": None}, {"name": None, "n": None}, {"name": "", "n": 0}, {"name": "nope", "n": 3},
                 {"name": "é", "n": 19}, {"name": "US", "n": 99}, {"flag": True, "n": 7}, {"flag": None, "n": 7}, {"flag": False, "n": None},
                 {"when": np.datetime64("2024-03-01T05:00:00"), "name": "FR"}, {"when": None, "name": "DE"}, {"when": "NaT", "name": None},
                 {"when": np.datetime64("1999-01-01T00:00:00"), "name": "DE"},
                 {"day": np.datetime64("2020-01-09"), "n": 4}, {"day": "2020-01-30", "n": None},
                 {"price": D("2.50"), "mprice": D("0.007")}, {"price": D("2.5"), "mprice": None}, {"price": 2.5, "mprice": D("0.001")}, {"price": D("2.505"), "mprice": D("0.001")},
                 {"price": D("2.50"), "mprice": D("9")},
                 {"cost": 1.25, "mcost": 0.3}, {"cost": 1.25, "mcost": None}, {"cost": 0.1, "mcost": 0.3}, {"cost": 1.0, "mcost": 3.9}, {"cost": 12.5, "mcost": 4.0},
                 {"mcost": 1.0, "n": None}, {"mcost": None, "n": 5},
                 {"price": D("3.00"), "cost": 2.5, "day": np.datetime64("2020-01-02"), "flag": None}]
        with vt.Table(self.path) as t:
            for pr in cases:
                want = brute(c, {k: (None if v is None or (isinstance(v, str) and v == "NaT") else v) for k, v in pr.items()}) if not any(k in ("price", "mprice") for k in pr) else None
                got = np.sort(t.fetch(pr))
                n = t.count(pr)
                self.assertEqual(n, len(got), pr)
                if want is not None:
                    self.assertTrue(np.array_equal(got, want), pr)
                # the same answer without merged keys: a file written without them
                if not hasattr(self, "plain"):
                    type(self).plain = self.dir.name + "/plain.vcol"
                    vt.write_table(c, self.plain)
                with vt.Table(self.plain) as p:
                    self.assertTrue(np.array_equal(got, np.sort(p.fetch(pr))), pr)

    def test_the_key_is_used(self):
        with vt.Table(self.path) as t:
            preds, empty = t._merge_rewrite({"name": None, "n": 3})
            self.assertFalse(empty)
            self.assertEqual([k for k in preds if k.startswith(vt.MERGE)], [next(k for k, comps in t.merges.items() if [c[0] for c in comps] == ["name", "n"])])
            self.assertNotIn("name", preds)
            for pr in ({"name": "US"}, {"name": {"lo": 1}}):           # a group needs every column
                self.assertEqual(t._merge_rewrite(pr)[0], pr)
            r = vcol.Range(lo=1, hi=5)
            self.assertIn("n", t._merge_rewrite({"name": "US", "n": r})[0])        # a range leaves the group alone
            self.assertTrue(t._merge_rewrite({"cost": 0.125, "mcost": 0.3})[1])     # 0.125 needs three places: no row holds it
            self.assertTrue(t._merge_rewrite({"cost": 99.0, "mcost": 0.3})[1])      # outside the range of the column
            self.assertEqual(len(t.fetch({"cost": 0.1, "mcost": 0.3})), len(brute(self.cols, {"cost": 0.1, "mcost": 0.3})))

    def test_file_with_clustering_and_streaming_agree(self):
        c = self.cols
        a, b, d = self.dir.name + "/cl.vcol", self.dir.name + "/st.vcol", self.dir.name + "/sp.vcol"
        g = [["name", "n"], ["when", "name"], ["price", "mprice"], ["cost", "mcost"]]
        vt.write_table(c, a, merge=g, cluster_by="id")
        n = len(c["id"])
        chunks = lambda: iter([{k: v[i:i + 7000] for k, v in c.items()} for i in range(0, n, 7000)])
        vs.write_stream(chunks, b, merge=g)
        old = vs.C_WRITER_LIMIT
        vs.C_WRITER_LIMIT = 1 << 16
        try:
            vs.write_stream(chunks, d, merge=g)
        finally:
            vs.C_WRITER_LIMIT = old
        vt.write_table(c, self.dir.name + "/mem.vcol", merge=g)
        with open(b, "rb") as f1, open(d, "rb") as f2, open(self.dir.name + "/mem.vcol", "rb") as f3:
            self.assertEqual(f1.read(), f3.read())                       # streamed in chunks = written at once
            self.assertEqual(open(d, "rb").read(), open(b, "rb").read())
        for p in (a, b, d):
            with vt.Table(p) as t:
                t.verify()
                for pr in ({"name": None, "n": 3}, {"when": np.datetime64("2024-03-01T07:00:00"), "name": "DE"}, {"cost": 2.25, "mcost": None}, {"price": D("2.50"), "mprice": D("0.004")}):
                    self.assertTrue(np.array_equal(np.sort(t.fetch(pr)), np.sort(vt.Table(self.path).fetch(pr))), (p, pr))

    def test_append_keeps_and_extends_the_keys(self):
        c = self.cols
        p = self.dir.name + "/ap.vcol"
        vt.write_table({k: v[:30_000] for k, v in c.items()}, p, merge=[["name", "n"], ["price", "mprice"], ["cost", "mcost"], ["when", "name"]])
        extra = {k: v[30_000:] for k, v in c.items()}
        extra["name"] = np.ma.masked_array(np.where(np.arange(len(extra["id"])) % 7 == 0, "ZZ", np.ma.getdata(extra["name"])).astype(object), mask=np.ma.getmaskarray(extra["name"]))
        vt.append_table(p, extra)
        with vt.Table(p) as t:
            t.verify()
            self.assertEqual(t.nrows, len(c["id"]))
            allc = {k: (np.ma.concatenate([c[k][:30_000], extra[k]]) if isinstance(c[k], np.ma.MaskedArray) else np.concatenate([c[k][:30_000], extra[k]])) for k in c}
            for pr in ({"name": "ZZ", "n": 4}, {"name": None, "n": None}, {"name": "US", "n": 0}):
                self.assertTrue(np.array_equal(np.sort(t.fetch(pr)), brute(allc, pr)), pr)

    def test_a_component_with_no_nulls_stays_as_before(self):
        r = np.random.default_rng(3)
        cols = {"a": np.array(["x", "y", "z"], dtype=object)[r.integers(0, 3, 500)], "b": r.integers(0, 4, 500)}
        k, = vt._merge_keys(cols, [["a", "b"]])
        self.assertEqual(json.loads(k[len(vt.MERGE):]), [["a", "t", 0, 3], ["b", "i", 0, 4]])        # the old four-element form

    def test_unmergeable_columns_are_refused(self):
        r = np.random.default_rng(4)
        base = {"a": np.array(["x", "y"], dtype=object)[r.integers(0, 2, 200)]}
        for bad in (r.normal(size=200), np.where(r.random(200) < .5, np.nan, 1.0), r.integers(0, 5, 200).astype("u8"), r.normal(size=200).astype("f4"),
                    np.array(["2020-01-01"] * 200, dtype="M8[us]").astype("M8[Y]").astype("M8[s]") if False else np.full(200, 1j)):
            with self.assertRaises(ValueError):
                vt.write_table({**base, "b": bad}, self.dir.name + "/bad.vcol", merge=[["a", "b"]])


@unittest.skipUnless(HAVE, "C extension not available")
class Lies(unittest.TestCase):
    """A forged key column or name is found by verify or refused when the file is opened."""

    def test_forged_names_are_rejected(self):
        d = tempfile.TemporaryDirectory(dir=TMP)
        self.addCleanup(d.cleanup)
        c = data(2000, 5)
        g = [["name", "n"], ["price", "mprice"]]
        p = d.name + "/t.vcol"
        vt.write_table(c, p, merge=g)
        with vt.Table(p) as t:
            names = list(t.merges)
        for gi, name in enumerate(names):
            spec = json.loads(name[len(vt.MERGE):])
            edits = [lambda s: s[0].__setitem__(1, "d"), lambda s: s[1].__setitem__(3, s[1][3] + 1), lambda s: s[0].__setitem__(2, s[0][2] + 1), lambda s: s[1].__setitem__(4, 1 - (s[1][4] if len(s[1]) > 4 else 0)) if len(s[1]) == 5 else s[1].append(0),
                     lambda s: s[0].__setitem__(1, "f"), lambda s: s[0].append(7)]
            for i, ed in enumerate(edits):
                sp = json.loads(json.dumps(spec))
                ed(sp)
                new = vt.MERGE + json.dumps(sp, separators=(",", ":"))
                cols = {k: v for k, v in vt._merge_keys(c, g).items()}
                cols2 = dict(c)
                for k, v in vt._merge_keys(c, g).items():
                    cols2[new if k == name else k] = v
                q = d.name + f"/l{gi}_{i}.vcol"
                vcol_write = vt.write_table(cols2, q)
                with self.assertRaises(Exception, msg=(gi, i, sp)):
                    with vt.Table(q) as t:
                        t.verify()


if __name__ == "__main__":
    unittest.main()
