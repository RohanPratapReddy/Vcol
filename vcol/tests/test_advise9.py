"""vcol.advise: rule-based advice, changes nothing."""
import os
import sys
import tempfile
import unittest

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import vcol  # noqa: E402
from vcol import fast  # noqa: E402
from vcol import table as vt  # noqa: E402

TMP = os.environ.get("TMPDIR") or None


@unittest.skipUnless(fast.available() and fast.writer_available(), "C extension not available")
class Advise(unittest.TestCase):
    def test_fragmentation_and_groups(self):
        with tempfile.TemporaryDirectory(dir=TMP) as d:
            p = d + "/a.vcol"
            vt.write_table({"x": np.arange(100_000, dtype="i8")}, p)
            r = vcol.advise(p)
            self.assertEqual((r["segments"], r["groups"], r["compact"]), (1, 1, False))
            before = open(p, "rb").read()
            for i in range(5):                                   # five tiny chunks: small segments next to one large one
                vcol.append_chunk(p, {"x": np.arange(10, dtype="i8")})
            r = vcol.advise(p)
            self.assertEqual(r["segments"], 6)
            self.assertTrue(r["compact"], r)
            self.assertTrue(any("under" in f for f in r["findings"]))
            for i in range(12):
                vcol.append_chunk(p, {"x": np.arange(100_000, dtype="i8")})
            r = vcol.advise(p)
            self.assertTrue(any("more than 16" in f for f in r["findings"]), r["findings"])
            snap = open(p, "rb").read()
            vcol.advise(p)
            self.assertEqual(snap, open(p, "rb").read())             # nothing changed
            self.assertTrue(snap.startswith(before[:8]))

    def test_new_columns(self):
        with tempfile.TemporaryDirectory(dir=TMP) as d:
            p = d + "/b.vcol"
            vt.write_table({"x": np.arange(5000, dtype="i8")}, p)
            r = vcol.advise(p, add={"y": np.random.default_rng(1).random(5000)})
            self.assertEqual(r["add"]["choice"], "add_columns")
            self.assertGreater(r["add"]["rewrite"]["bytes_written"], r["add"]["as_group"]["bytes_written"])
            for i in range(8):
                vcol.add_columns(p, {f"c{i}": np.arange(5000)})
            r = vcol.advise(p, add={"z": np.arange(5000)})
            self.assertEqual(r["add"]["choice"], "rewrite")
            self.assertTrue(r["compact"])
            self.assertFalse(any(f.startswith(".") for f in os.listdir(d)))
            self.assertEqual([f for f in os.listdir(d) if "advise" in f], [])


if __name__ == "__main__":
    unittest.main()
