"""Merged multi-column partitions (SPEC section 17): hidden mixed-radix key columns that turn a condition on several columns into one equality."""
import os
import sys
import tempfile
import unittest

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import vcol  # noqa: E402
from vcol import core, fast  # noqa: E402
from vcol import table as vt  # noqa: E402

TMP = os.environ.get("TMPDIR") or None
HAVE = fast.available() and fast.writer_available()


def data(n=60_000, seed=1):
    r = np.random.default_rng(seed)
    return {"country": np.array(["US", "DE", "FR", "JP", "BR", "é"], dtype=object)[r.integers(0, 6, n)],
            "city": np.array(["a", "b", "c", "d", "e", "f", "g"], dtype=object)[r.integers(0, 7, n)],
            "year": r.integers(1990, 2025, n).astype("i4"), "flag": r.random(n) < 0.3, "amt": r.random(n)}


@unittest.skipUnless(HAVE, "C extension not available")
class Merge(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP)
        cls.cols = data()
        cls.path = cls.dir.name + "/m.vcol"
        vt.write_table(cls.cols, cls.path, merge=[["country", "city"], ["city", "year", "flag"]])

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def rows(self, **kw):
        m = np.ones(len(self.cols["amt"]), bool)
        for k, v in kw.items():
            m &= np.asarray(self.cols[k]) == v
        return np.flatnonzero(m).tolist()

    def test_answers_match_a_scan_on_both_readers(self):
        for be in ("c", "python"):
            with vt.Table(self.path, backend=be) as t:
                t.verify()
                self.assertEqual(t.names, ["country", "city", "year", "flag", "amt"])
                self.assertEqual(len(t.merges), 2)
                for kw in (dict(country="US", city="a"), dict(country="é", city="g"), dict(city="b", year=2001, flag=True), dict(city="b", year=2001, flag=False, country="DE"),
                           dict(country="US", city="zz"), dict(city="a", year=1500, flag=True), dict(country="US", city="a", amt=0.5)):
                    self.assertEqual(sorted(int(x) for x in t.fetch(kw)), self.rows(**kw), (be, kw))
                    self.assertEqual(t.count(kw), len(self.rows(**kw)), (be, kw))

    def test_other_conditions_still_work(self):
        with vt.Table(self.path) as t:
            self.assertEqual(sorted(int(x) for x in t.fetch({"country": "US"})), self.rows(country="US"))
            self.assertEqual(sorted(int(x) for x in t.fetch({"country": "US", "city": vcol.Range(lo="b")})), sorted(set(self.rows(country="US")) & set(np.flatnonzero(self.cols["city"] >= "b").tolist())))
            self.assertEqual(t.fetch({"country": None, "city": "a"}).tolist(), [])

    def test_count_of_a_merged_pair_reads_no_block(self):
        with vt.Table(self.path) as t:
            self.assertEqual(t.count({"country": "US", "city": "a"}), len(self.rows(country="US", city="a")))

    def test_a_wrong_key_is_found_by_verify(self):
        cols = data(2000, 4)
        p = self.dir.name + "/w.vcol"
        key = vt._merge_keys(cols, [["country", "city"]])
        (name, k), = key.items()
        k = k.copy()
        k[10] += 1
        cols2 = dict(cols)
        cols2[name] = k
        vt.write_table(cols2, p)
        for be in ("c", "python"):
            with self.assertRaises(core.LayoutError, msg=be):
                with vt.Table(p, backend=be) as t:
                    t.verify()

    def test_bad_groups_are_refused(self):
        cols = data(100)
        for bad in ([["country"]], [["country", "country"]], [["country", "nope"]], [["country", "amt"]]):
            with self.assertRaises(ValueError, msg=bad):
                vt.write_table(cols, self.dir.name + "/b.vcol", merge=bad)
        nul = dict(cols)
        nul["city"] = np.ma.MaskedArray(cols["city"], mask=np.arange(100) == 3)
        with self.assertRaises(ValueError):
            vt.write_table(nul, self.dir.name + "/b.vcol", merge=[["country", "city"]])

    def test_names_that_lie_are_rejected(self):
        import json
        cols = data(500, 5)
        (name, k), = vt._merge_keys(cols, [["country", "city"]]).items()
        spec = json.loads(name[len(vt.MERGE):])
        for i, change in enumerate((lambda s: s[0].__setitem__(1, "i"), lambda s: s[0].__setitem__(3, 0), lambda s: s[1].__setitem__(0, "country"), lambda s: s[1].__setitem__(0, "nope"),
                                    lambda s: s.pop(), lambda s: s[0].__setitem__(3, 1 << 63))):
            sp = json.loads(json.dumps(spec))
            change(sp)
            p = self.dir.name + f"/lie{i}.vcol"
            c2 = dict(cols)
            c2[vt.MERGE + json.dumps(sp, separators=(",", ":"))] = k
            try:
                vt.write_table(c2, p)
            except Exception:
                continue
            for be in ("c", "python"):
                with self.assertRaises(Exception, msg=(i, be)):
                    with vt.Table(p, backend=be) as t:
                        t.verify()

    def test_container_append_keeps_the_groups(self):
        p = self.dir.name + "/c.vcol"
        a, b = data(5000, 7), data(4000, 8)
        vt.write_table(a, p, merge=[["country", "city"]])
        vcol.append_chunk(p, b)
        both = {k: np.concatenate([np.asarray(a[k]), np.asarray(b[k])]) for k in a}
        for be in ("c", "python"):
            with vt.Table(p, backend=be) as t:
                t.verify()
                self.assertEqual(sorted(int(x) for x in t.fetch({"country": "DE", "city": "c"})), np.flatnonzero((both["country"] == "DE") & (both["city"] == "c")).tolist())
                self.assertEqual(t.count({"country": "DE", "city": "c"}), int(((both["country"] == "DE") & (both["city"] == "c")).sum()))

    def test_rewrite_keeps_the_groups(self):
        p = self.dir.name + "/r.vcol"
        a = data(5000, 9)
        vt.write_table(a, p, merge=[["country", "city"]])
        vt.append_table(p, data(1000, 10))
        with vt.Table(p) as t:
            t.verify()
            self.assertEqual(len(t.merges), 1)
            self.assertEqual(t.nrows, 6000)
        vt.compact(p)
        with vt.Table(p) as t:
            t.verify()
            self.assertEqual(len(t.merges), 1)


@unittest.skipUnless(HAVE, "C extension not available")
class MergeStream(unittest.TestCase):
    """Streaming writes build the keys too: one extra pass learns the distinct values and ranges, the chunks then carry their keys."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(dir=TMP)

    def tearDown(self):
        self.dir.cleanup()

    def source(self, parts=4):
        chunks = [data(30_000, seed=10 + k) for k in range(parts)]
        return chunks, lambda: iter(chunks)

    def test_stream_keys_equal_the_in_memory_keys(self):
        from vcol import stream as vs
        chunks, src = self.source()
        groups = [["country", "city"], ["city", "year", "flag"]]
        p, q = self.dir.name + "/s.vcol", self.dir.name + "/t.vcol"
        vs.write_stream(src, p, merge=groups)
        vt.write_table({k: np.concatenate([c[k] for c in chunks]) for k in chunks[0]}, q, merge=groups)
        with vt.Table(p) as a, vt.Table(q) as b:
            a.verify()
            self.assertEqual(a.merges, b.merges)
            for name in a.merges:
                self.assertTrue(np.array_equal(np.asarray(a.r.column(name)), np.asarray(b.r.column(name))))
            allc = {k: np.concatenate([c[k] for c in chunks]) for k in chunks[0]}
            want = np.flatnonzero((allc["country"] == "JP") & (allc["city"] == "c"))
            self.assertEqual(a.fetch({"country": "JP", "city": "c"}).tolist(), want.tolist())

    def test_a_source_that_changes_between_passes_is_refused(self):
        from vcol import stream as vs
        calls = {"n": 0}

        def src():
            calls["n"] += 1
            yield {"a": np.array(["x", "y" if calls["n"] == 1 else "z"], dtype=object), "b": np.array([1, 2])}
        with self.assertRaises(ValueError):
            vs.write_stream(src, self.dir.name + "/c.vcol", merge=[["a", "b"]])

    def test_nulls_and_bad_groups_are_refused(self):
        from vcol import stream as vs
        src = lambda: iter([{"a": np.ma.masked_array(["x", "y"], mask=[False, True]), "b": np.array([1, 2])}])
        with self.assertRaises(ValueError):
            vs.write_stream(src, self.dir.name + "/n.vcol", merge=[["a", "b"]])
        with self.assertRaises(ValueError):
            vs.write_stream(lambda: iter([{"a": np.arange(3), "b": np.arange(3)}]), self.dir.name + "/n.vcol", merge=[["a", "nope"]])

    def test_append_stream_rebuilds_keys_without_holding_the_table(self):
        chunks, src = self.source(2)
        p = self.dir.name + "/a.vcol"
        vt.write_table(chunks[0], p, merge=[["country", "city"]])
        more = data(20_000, seed=77)
        more["city"][:5] = "zz"                                   # a value the file did not have: the radix grows
        vt.append_table(p, more)
        with vt.Table(p) as t:
            t.verify()
            allc = {k: np.concatenate([chunks[0][k], more[k]]) for k in more}
            self.assertEqual(t.fetch({"country": "JP", "city": "zz"}).tolist(), np.flatnonzero((allc["country"] == "JP") & (allc["city"] == "zz")).tolist())
            self.assertEqual(t.count({"country": "US", "city": "a"}), int(((allc["country"] == "US") & (allc["city"] == "a")).sum()))
            self.assertTrue(any("zz" not in n for n in t.merges))


if __name__ == "__main__":
    unittest.main()
