"""A container (SPEC section 15) added to a dataset: its segments become dataset segments (byte ranges of one file in the manifest)."""
import os
import sys
import tempfile
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import vcol  # noqa: E402
from vcol import engine as eng, fast  # noqa: E402

TMP = os.environ.get("TMPDIR", tempfile.gettempdir())


def batch(k, n=3000):
    rng = np.random.default_rng(k)
    words = np.array(["lima", "oslo", "quito", "δelta"], dtype=object)
    return {"id": np.arange(k * n, (k + 1) * n), "grp": rng.integers(0, 7, n).astype("i2"), "city": words[rng.integers(0, 4, n)], "v": rng.normal(size=n)}


@unittest.skipUnless(fast.available() and fast.writer_available(), "the C engine needs libvcol9.so and libzstd")
class EngineContainer(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(dir=TMP)

    def tearDown(self):
        self.dir.cleanup()

    def test_container_segments_are_dataset_segments(self):
        c = self.dir.name + "/c.vcol"
        parts = [batch(k) for k in range(4)]
        vcol.write_table(parts[0], c)
        for p in parts[1:]:
            vcol.append_chunk(c, p)
        ds = eng.Dataset.create(self.dir.name + "/ds")
        ds.append(batch(4))                                              # an ordinary segment next to the container's
        r = ds.append_container(c)
        self.assertEqual(r["version"], 3)
        vcol.append_chunk(c, batch(5))                                   # the original grows; the dataset's copy is a snapshot
        allp = [batch(4)] + parts
        with ds.reader(workers=3) as rd:
            self.assertEqual((rd.nrows, len(rd.files)), (15000, 5))
            got = rd.select(["id", "city"], {"city": "oslo", "grp": 3})
            want = np.concatenate([p["id"][(p["city"] == "oslo") & (p["grp"] == 3)] for p in allp])
            self.assertTrue(np.array_equal(got["id"], want))
            whole = rd.read(["id", "v"])
            self.assertTrue(np.array_equal(whole["id"], np.concatenate([p["id"] for p in allp])))
            self.assertTrue(np.array_equal(whole["v"], np.concatenate([p["v"] for p in allp])))
            self.assertEqual(rd.count({"grp": 3}), sum(int((p["grp"] == 3).sum()) for p in allp))
        ds.vacuum(keep_versions=1)                                       # the copied file is still listed: it must survive
        with ds.reader(workers=1) as rd:
            self.assertEqual(rd.nrows, 15000)

    def test_refusals(self):
        c = self.dir.name + "/c.vcol"
        vcol.write_table(batch(0), c)
        ds = eng.Dataset.create(self.dir.name + "/ds")
        with self.assertRaises(vcol.LayoutError):
            ds.append_container(c)                                       # a plain file is not a container
        vcol.append_chunk(c, batch(1))
        vcol.add_columns(c, {"extra": np.arange(6000)})
        with self.assertRaises(vcol.LayoutError):
            ds.append_container(c)                                       # two column groups
        d = self.dir.name + "/d.vcol"
        vcol.write_table({"other": np.arange(10)}, d)
        vcol.append_chunk(d, {"other": np.arange(10)})
        ds.append(batch(0))
        with self.assertRaises(eng.SchemaError):
            ds.append_container(d)                                       # other columns
        self.assertEqual([f for f in os.listdir(ds.path) if f.startswith(".seg")], [])


if __name__ == "__main__":
    unittest.main()
