"""String tables of 8 MiB or more are stored as several independent zstd frames and decoded in parallel; every reader must give the same strings."""
import os
import sys
import tempfile
import unittest

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from vcol import core, fast  # noqa: E402
from vcol import table as vt  # noqa: E402

TMP = os.environ.get("TMPDIR") or None


@unittest.skipUnless(fast.available() and fast.writer_available(), "C extension not available")
class FrameTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP)
        r = np.random.default_rng(5)
        n = 40_000
        words = r.integers(0, 2**31, (n, 6))
        cls.text = np.array([" ".join(f"w{x:x}" for x in row) + "é" * (i % 3) + "x" * 250 for i, row in enumerate(words)], dtype=object)   # ~300 bytes each, all different: a table of ~12 MiB
        cls.cols = {"t": cls.text, "k": np.arange(n, dtype="i4")}
        cls.path = cls.dir.name + "/f.vcol"
        vt.write_table(cls.cols, cls.path)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def test_table_is_several_frames(self):
        r = core.Reader(self.path)
        e = [x for x in r.ext.values()][0] if isinstance(r.ext, dict) else None
        rec = r.ext[0] if e is None else e
        raw = bytes(r.mv[r.base + rec["off"]:r.base + rec["off"] + rec["len"]])
        self.assertGreater(rec["raw"], 8 << 20)
        frames, rest = 0, raw
        import zstandard
        while rest:
            o = zstandard.ZstdDecompressor().decompressobj()
            o.decompress(rest)
            rest = o.unused_data
            frames += 1
        self.assertGreater(frames, 2)

    def test_readers_agree(self):
        with vt.Table(self.path) as t:
            t.verify()
            self.assertEqual(t.column("t").tolist(), self.text.tolist())
            self.assertEqual(t.read_all()["t"].tolist(), self.text.tolist())
        with vt.Table(self.path, backend="python") as t:
            self.assertEqual(t.column("t").tolist(), self.text.tolist())

    def test_damaged_frame_is_rejected(self):
        r = core.Reader(self.path)
        rec = r.ext[0] if not isinstance(r.ext, dict) else list(r.ext.values())[0]
        raw = bytearray(open(self.path, "rb").read())
        raw[r.base + rec["off"] + rec["len"] // 2] ^= 0x55
        bad = self.dir.name + "/bad.vcol"
        open(bad, "wb").write(raw)
        with self.assertRaises(Exception):
            with vt.Table(bad) as t:
                t.verify()
                t.column("t")


if __name__ == "__main__":
    unittest.main()
