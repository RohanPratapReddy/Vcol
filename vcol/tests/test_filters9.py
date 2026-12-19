"""Block filters (SPEC section 6, kind 6): optional records that let an equality scan skip blocks the zone map cannot."""
import os
import sys
import tempfile
import unittest

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from vcol import core  # noqa: E402
from vcol import engine as eng  # noqa: E402
from vcol import fast  # noqa: E402
from vcol import table as vt  # noqa: E402

TMP = os.environ.get("TMPDIR") or None
HAVE = fast.available() and fast.writer_available()


def local_columns(n=400_000, ch=8192, seed=11):
    """Every block holds a small random subset of the values: the zone map is useless, a filter is not."""
    r = np.random.default_rng(seed)
    uid = np.empty(n, "i8")
    cat = np.empty(n, "i8")
    fl = np.empty(n, "f8")
    for s in range(0, n, ch):
        m = min(ch, n - s)
        uid[s:s + m] = r.choice(100000, 50, replace=False)[r.integers(0, 50, m)]
        cat[s:s + m] = r.choice(3000, 30, replace=False)[r.integers(0, 30, m)]
        fl[s:s + m] = r.choice(2000, 40, replace=False)[r.integers(0, 40, m)] / 4.0
    fl[::97] = -0.0
    fl[1::101] = 0.0
    return {"uid": uid, "cat": np.array([f"c{v:04d}" for v in cat]), "fl": fl,
            "rnd": r.integers(0, 10 ** 9, n).astype("i8"), "small": r.integers(0, 40, n).astype("i4")}


def filter_cols(path):
    return sorted(e["col"] for e in core.Reader(path).optional if e["kind"] == 6)


@unittest.skipUnless(HAVE, "C extension not available")
class FilterTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP)
        cls.cols = local_columns()
        cls.path = cls.dir.name + "/t.vcol"
        vt.write_table(cls.cols, cls.path)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def test_filters_are_written_where_they_exclude_blocks(self):
        got = filter_cols(self.path)
        names = list(self.cols)
        self.assertIn(names.index("uid"), got)          # raw integers with few values per block: Bloom filter
        self.assertIn(names.index("cat"), got)          # text ids
        self.assertIn(names.index("fl"), got)           # doubles, including both zeros
        self.assertNotIn(names.index("rnd"), got)       # every block holds distinct values: no filter
        self.assertNotIn(names.index("small"), got)     # every block holds every value: it would exclude nothing

    def test_equality_answers_do_not_change(self):
        t = vt.Table(self.path)
        c = self.cols
        for q, mask in (
            ({"uid": int(c["uid"][12345])}, c["uid"] == c["uid"][12345]),
            ({"uid": -3}, c["uid"] == -3),
            ({"cat": str(c["cat"][222222])}, c["cat"] == c["cat"][222222]),
            ({"cat": "nope"}, np.zeros(len(c["uid"]), bool)),
            ({"fl": 0.0}, c["fl"] == 0.0),
            ({"fl": -0.0}, c["fl"] == 0.0),
            ({"fl": float(c["fl"][5000])}, c["fl"] == c["fl"][5000]),
            ({"uid": int(c["uid"][7]), "cat": str(c["cat"][7])}, (c["uid"] == c["uid"][7]) & (c["cat"] == c["cat"][7])),
            ({"small": 5}, c["small"] == 5),
        ):
            got = t.fetch(q)
            want = np.nonzero(mask)[0]
            self.assertEqual(sorted(int(i) for i in (got["rows"] if isinstance(got, dict) else got)), want.tolist(), q)
        self.assertTrue(t.verify())

    def test_dataset_reader_uses_the_filters(self):
        ds = eng.Dataset.create(self.dir.name + "/ds")
        ds.append(self.cols)
        u = int(self.cols["uid"][99999])
        probes = [{"uid": u}, {"uid": -1}, {"cat": str(self.cols["cat"][4])}, {"fl": -0.0}, {"fl": 0.0}, {"uid": u, "cat": str(self.cols["cat"][99999])}]
        want = [np.nonzero(self.cols["uid"] == u)[0].tolist(), [], np.nonzero(self.cols["cat"] == self.cols["cat"][4])[0].tolist(),
                np.nonzero(self.cols["fl"] == 0.0)[0].tolist(), np.nonzero(self.cols["fl"] == 0.0)[0].tolist(),
                np.nonzero((self.cols["uid"] == u) & (self.cols["cat"] == self.cols["cat"][99999]))[0].tolist()]
        for cache in (0, 64):
            with ds.reader(workers=2, cache_mb=cache) as rd:
                self.assertEqual([rd.rows(q).tolist() for q in probes], want)

    def test_a_flipped_filter_byte_is_found_at_open(self):
        e = core.Reader(self.path).optional[0]
        base = core.Reader(self.path).base
        raw = bytearray(open(self.path, "rb").read())
        raw[base + e["off"] + e["len"] // 2] ^= 0x10
        bad = self.dir.name + "/bad.vcol"
        open(bad, "wb").write(raw)
        with self.assertRaises(Exception) as cm:
            vt.Table(bad).verify()
        self.assertIn("CRC", str(cm.exception))

    def test_verify_finds_a_filter_that_hides_rows(self):
        r = core.Reader(self.path)
        e = r.optional[0]
        raw = bytearray(open(self.path, "rb").read())
        raw[r.base + e["off"]:r.base + e["off"] + e["len"]] = bytes(e["len"])        # a filter that excludes everything
        bad = self.dir.name + "/hides.vcol"
        open(bad, "wb").write(raw)
        t = vt.Table(bad, crc=False)                       # the open-time CRC check is off; verify checks the filter against the data
        with self.assertRaises(Exception) as cm:
            t.verify()
        self.assertIn("filter excludes", str(cm.exception))

    def test_clustered_files_and_single_block_columns(self):
        p = self.dir.name + "/c.vcol"
        vt.write_table(self.cols, p, cluster_by="uid")
        t = vt.Table(p)
        u = int(self.cols["uid"][4321])
        got = t.fetch({"uid": u})
        self.assertEqual(sorted(int(i) for i in (got["rows"] if isinstance(got, dict) else got)), np.nonzero(self.cols["uid"] == u)[0].tolist())
        small = self.dir.name + "/s.vcol"
        vt.write_table({"a": np.arange(100, dtype="i8")}, small)
        self.assertEqual(filter_cols(small), [])         # one block: nothing to exclude


def sorted_columns(n=300_000, seed=21):
    r = np.random.default_rng(seed)
    f = np.sort(r.integers(0, 4000, n)).astype("f8") / 8.0
    f[f == 0.0] = -0.0                                  # -0.0 and +0.0 are equal; both are fine in a sorted run
    return {"i": np.sort(r.integers(-5000, 5000, n)).astype("i8"), "f": f, "u": np.sort(r.integers(0, 60000, n)).astype("u2"),
            "t": np.sort(np.array([f"s{v:05d}" for v in r.integers(0, 3000, n)])), "r": r.integers(0, 10 ** 9, n).astype("i8")}


@unittest.skipUnless(HAVE, "C extension not available")
class SortedColumnTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP)
        cls.cols = sorted_columns()
        cls.path = cls.dir.name + "/s.vcol"
        vt.write_table(cls.cols, cls.path)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def test_sorted_columns_are_marked_and_others_are_not(self):
        got = sorted(e["col"] for e in core.Reader(self.path).optional if e["kind"] == 7)
        names = list(self.cols)
        self.assertEqual(got, [names.index(k) for k in ("i", "f", "u", "t")])

    def test_binary_search_over_blocks_gives_the_scan_answer(self):
        t = vt.Table(self.path)
        c = self.cols
        probes = []
        for k in ("i", "f", "u", "t"):
            v = c[k]
            for j in (0, len(v) - 1, len(v) // 2, 12345):
                probes.append((k, v[j]))
        probes += [("i", 99999), ("i", -99999), ("f", 12345.5), ("u", 65535), ("t", "zzz"), ("t", "a"), ("f", 0.0), ("f", -0.0)]
        for k, val in probes:
            q = {k: (val.item() if hasattr(val, "item") else val)}
            got = t.fetch(q)
            want = np.nonzero(c[k] == val)[0].tolist()
            self.assertEqual(sorted(int(i) for i in (got["rows"] if isinstance(got, dict) else got)), want, (k, val))
        self.assertTrue(t.verify())

    def test_dataset_reader_agrees(self):
        ds = eng.Dataset.create(self.dir.name + "/ds")
        ds.append(self.cols)
        c = self.cols
        probes = [{"i": int(c["i"][777])}, {"i": 7777}, {"t": str(c["t"][4321])}, {"u": int(c["u"][-1])}, {"i": int(c["i"][0]), "u": int(c["u"][0])}]
        want = [np.nonzero(c["i"] == c["i"][777])[0].tolist(), [], np.nonzero(c["t"] == c["t"][4321])[0].tolist(),
                np.nonzero(c["u"] == c["u"][-1])[0].tolist(), np.nonzero((c["i"] == c["i"][0]) & (c["u"] == c["u"][0]))[0].tolist()]
        for cache in (0, 64):
            with ds.reader(workers=2, cache_mb=cache) as rd:
                self.assertEqual([rd.rows(q).tolist() for q in probes], want)

    def test_warm_up_can_repeat_while_queries_run(self):
        import threading
        ds = eng.Dataset.create(self.dir.name + "/ds2")
        ds.append(self.cols)
        want = np.nonzero(self.cols["i"] == self.cols["i"][777])[0].tolist()
        with ds.reader(workers=3, cache_mb=64) as rd:
            stop, bad = [False], []

            def client():
                while not stop[0]:
                    if rd.rows({"i": int(self.cols["i"][777])}).tolist() != want:
                        bad.append(1)
            th = [threading.Thread(target=client) for _ in range(4)]
            for x in th:
                x.start()
            for k in range(6):
                rd.warm(verify=bool(k & 1))
            stop[0] = True
            for x in th:
                x.join()
        self.assertEqual(bad, [])


if __name__ == "__main__":
    unittest.main()
