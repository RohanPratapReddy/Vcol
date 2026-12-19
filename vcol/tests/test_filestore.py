"""File store: exact files back, chunks shared, index widths, partitions, damaged archives."""
import os
import random
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from vcol import filestore, gsrvq  # noqa: E402

from vcol import _native  # noqa: E402

BUILT = _native.find("_gsrvq", "_v4") is not None


def files():
    r = random.Random(4)
    base = r.randbytes(60000)
    return [("a.bin", base), ("copy.bin", base), ("edited.bin", base[:30000] + b"edit" + base[30000:]), ("empty", b""),
            ("flat.bmp", b"BM" + bytes([1, 2, 3]) * 20000), ("one.png", b"\x89PNG\r\n\x1a\n" + r.randbytes(3000))]


@unittest.skipUnless(BUILT, "codec library not built (make gs)")
class FileStore(unittest.TestCase):
    def test_exact_and_shared(self):
        data = filestore.build(files())
        store = filestore.Store(data)
        self.assertEqual(len(store), 6)
        for name, content in reversed(files()):
            self.assertEqual(store.read(name), content)
        self.assertLess(len(data), 75000)  # 183 KB in: the three versions of base cost one, the bitmap almost nothing
        self.assertEqual(store.stats()["raw"]["index_bytes"], 1)
        self.assertEqual(set(store.stats()), {"raw", "bmp", "png"})

    def test_wide_index_and_custom_partition(self):
        big = random.Random(5).randbytes(600000)
        store = filestore.Store(filestore.build([("x", big), ("y", big)], partition=lambda n, f: "all", chunk=(64, 256, 1024)))
        self.assertEqual(store.stats()["all"]["index_bytes"], 2)
        self.assertEqual(store.read("y"), big)

    def test_damage(self):
        good = filestore.build(files())
        with self.assertRaises(ValueError):
            filestore.build([("a", b"1"), ("a", b"2")])
        r = random.Random(6)
        for bad in [b"", good[:10], good[:-1], good + b"x"] + [None] * 300:
            if bad is None:
                i = r.randrange(len(good))
                bad = good[:i] + bytes([good[i] ^ (1 << r.randrange(8))]) + good[i + 1:]
            try:
                store = filestore.Store(bad)
                for name, content in files():
                    if name in store.names():
                        self.assertEqual(store.read(name), content)   # never wrong bytes
            except (ValueError, KeyError):
                pass


if __name__ == "__main__":
    unittest.main()
