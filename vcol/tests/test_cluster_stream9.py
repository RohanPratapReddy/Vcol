"""Clustered files written from streams, and appended to / compacted without holding the table in memory."""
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


def make(n, seed):
    r = np.random.default_rng(seed)
    words = np.array(["alpha", "beta", "gamma", "delta", "éclair", ""], dtype=object)
    return {"k": r.integers(0, 500, n), "x": r.normal(size=n), "s": words[r.integers(0, 6, n)],
            "m": np.ma.masked_array(r.integers(0, 50, n), mask=r.random(n) < 0.1)}


def cat(a, b):
    out = {}
    for k in a:
        if isinstance(a[k], np.ma.MaskedArray):
            out[k] = np.ma.concatenate([a[k], b[k]])
        else:
            out[k] = np.concatenate([a[k], b[k]])
    return out


def chunks(d, size):
    n = len(d["k"])
    return lambda: iter([{k: v[i:i + size] for k, v in d.items()} for i in range(0, n, size)])


@unittest.skipUnless(HAVE, "C extension not available")
class ClusterStream(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(dir=TMP)

    def tearDown(self):
        self.dir.cleanup()

    def check(self, path, ref, key="k"):
        with vcol.Table(path) as t:
            t.verify()
            self.assertEqual(t.cluster_key, key)
            got = t.read_all()
            for k, v in ref.items():
                if isinstance(v, np.ma.MaskedArray):
                    self.assertTrue((np.ma.getmaskarray(got[k]) == np.ma.getmaskarray(v)).all(), k)
                    m = ~np.ma.getmaskarray(v)
                    self.assertTrue((np.ma.getdata(got[k])[m] == np.ma.getdata(v)[m]).all(), k)
                else:
                    self.assertTrue(np.array_equal(got[k], v), k)                   # original row order
            hit = t.fetch({key: int(ref[key][7])})
            self.assertTrue((np.sort(hit) == np.flatnonzero(ref[key] == ref[key][7])).all())

    def test_write_stream_clusters_like_write_table(self):
        d = make(90_000, 1)
        a, b = self.dir.name + "/a.vcol", self.dir.name + "/b.vcol"
        vs.write_stream(chunks(d, 20_000), a, cluster_by="k")
        vt.write_table(d, b, cluster_by="k")
        self.check(a, d)
        with open(a, "rb") as f, open(b, "rb") as g:
            self.assertEqual(f.read(), g.read())                                    # same bytes whatever the chunking

    def test_write_stream_spilled(self):
        d = make(60_000, 2)
        p = self.dir.name + "/s.vcol"
        old = vs.C_WRITER_LIMIT
        vs.C_WRITER_LIMIT = 1 << 16                                                 # force the disk spill path of the C writer
        try:
            vs.write_stream(chunks(d, 7_000), p, cluster_by="k")
        finally:
            vs.C_WRITER_LIMIT = old
        self.check(p, d)
        q = self.dir.name + "/q.vcol"
        vt.write_table(d, q, cluster_by="k")
        with open(p, "rb") as f, open(q, "rb") as g:
            self.assertEqual(f.read(), g.read())

    def test_bad_cluster_column(self):
        with self.assertRaises(Exception):
            vs.write_stream(chunks(make(1000, 3), 500), self.dir.name + "/x.vcol", cluster_by="nope")

    def test_append_and_compact_streamed_equal_in_memory(self):
        d1, d2 = make(80_000, 4), make(30_000, 5)
        want = cat(d1, d2)
        for mode in ("memory", "stream"):
            p = f"{self.dir.name}/{mode}.vcol"
            vt.write_table(d1, p, cluster_by="k")
            old = (vt.CLUSTER_MEMORY, vt.CLUSTER_BATCH_BYTES)
            if mode == "stream":
                vt.CLUSTER_MEMORY, vt.CLUSTER_BATCH_BYTES = 1000, 1 << 20            # force the streamed path and small batches
            try:
                vt.append_table(p, d2)
                self.check(p, want)
                vt.compact(p, level=12)
                self.check(p, want)
            finally:
                vt.CLUSTER_MEMORY, vt.CLUSTER_BATCH_BYTES = old
        with open(self.dir.name + "/memory.vcol", "rb") as f, open(self.dir.name + "/stream.vcol", "rb") as g:
            self.assertEqual(f.read(), g.read())

    def test_streamed_append_keeps_merged_keys_and_virtual_columns(self):
        r = np.random.default_rng(6)
        n = 40_000
        d = {"c": np.array(["a", "b", "c"], dtype=object)[r.integers(0, 3, n)], "i": r.integers(0, 5, n), "id": r.integers(0, 10_000, n),
             "ts": np.datetime64("2024-01-01", "s") + r.integers(0, 10**7, n).astype("m8[s]")}
        p = self.dir.name + "/m.vcol"
        vt.write_table(d, p, cluster_by="id", merge=[["c", "i"]], virtual={"yr": ("year", "ts")})
        old = (vt.CLUSTER_MEMORY, vt.CLUSTER_BATCH_BYTES)
        vt.CLUSTER_MEMORY, vt.CLUSTER_BATCH_BYTES = 1000, 1 << 20
        try:
            vt.append_table(p, {k: v[:5000] for k, v in d.items()})
        finally:
            vt.CLUSTER_MEMORY, vt.CLUSTER_BATCH_BYTES = old
        with vcol.Table(p) as t:
            t.verify()
            self.assertEqual(t.nrows, n + 5000)
            self.assertEqual(t.cluster_key, "id")
            self.assertIn("yr", t.virtual)
            self.assertTrue(t.merges)
            both = np.concatenate([d["id"], d["id"][:5000]])
            self.assertTrue(np.array_equal(t.column("id"), both))

    def test_convert_cluster_by(self):
        import pyarrow as pa
        import pyarrow.parquet as pq
        from vcol import convert
        d = make(30_000, 7)
        src = self.dir.name + "/a.parquet"
        pq.write_table(pa.table({"k": d["k"], "x": d["x"]}), src)
        dst = self.dir.name + "/a.vcol"
        convert.to_vcol(src, dst, cluster_by="k")
        with vcol.Table(dst) as t:
            t.verify()
            self.assertEqual(t.cluster_key, "k")
            self.assertTrue(np.array_equal(t.column("k"), d["k"]))


if __name__ == "__main__":
    unittest.main()
