"""Multi-rank sparse tensor dictionary codec: the error bound, dtypes, special values, slices, damaged archives."""
import os
import sys
import unittest

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from vcol import gsrvq, mrtd  # noqa: E402

from vcol import _native  # noqa: E402

BUILT = _native.find("_gsrvq", "_v4") is not None


def rmse(a, b):
    return float(np.sqrt(np.mean((a.astype(np.float64) - b.astype(np.float64)) ** 2)))


def smooth(shape, seed):
    r = np.random.default_rng(seed)
    grid = np.meshgrid(*[np.linspace(0, 6, n) for n in shape], indexing="ij")
    return sum(np.sin(g * (i + 1) + seed) for i, g in enumerate(grid)) * 50 + r.normal(0, 1, shape)


@unittest.skipUnless(BUILT, "codec library not built (make gs)")
class Bound(unittest.TestCase):
    def test_shapes_and_dtypes(self):
        for shape in ((5,), (1000,), (40, 70), (9, 33, 17), (3, 4, 20, 21)):
            for dtype in ("float16", "float32", "float64", "int16", "int32", "int64", "uint16"):
                a = (smooth(shape, 1) + 200).astype(dtype)
                with self.subTest(shape=shape, dtype=dtype):
                    data = mrtd.encode(a, rmse=2.0)
                    b = mrtd.decode(data)
                    self.assertEqual((b.dtype, b.shape), (a.dtype, a.shape))
                    self.assertLessEqual(rmse(a, b), 2.0)

    def test_every_block_is_inside_the_bound(self):
        a = np.random.default_rng(2).normal(0, 1, (128, 160)).astype(np.float32)  # noise: the hard case
        for tol in (0.5, 0.1, 0.001):
            b = mrtd.decode(mrtd.encode(a, rmse=tol))
            for y in range(0, 128, 16):
                for x in range(0, 160, 16):
                    self.assertLessEqual(rmse(a[y:y + 16, x:x + 16], b[y:y + 16, x:x + 16]), tol)

    def test_extreme_block_shapes(self):
        a = smooth((300, 6, 6), 7).astype(np.float32)
        for block in ((256, 2, 2), (2, 2, 256), (1, 1, 1), (64, 4, 4)):
            with self.subTest(block=block):
                self.assertLessEqual(rmse(a, mrtd.decode(mrtd.encode(a, rmse=1.0, block=block, atoms=(64, 64, 64), iterations=2))), 1.0)

    def test_non_finite_values_survive(self):
        a = smooth((64, 64), 3).astype(np.float32)
        a[3, 4], a[20, 20], a[40, 1] = np.nan, np.inf, -np.inf
        b = mrtd.decode(mrtd.encode(a, rmse=1.0))
        self.assertTrue(np.isnan(b[3, 4]))
        self.assertEqual((b[20, 20], b[40, 1]), (np.inf, -np.inf))
        ok = np.isfinite(a)
        self.assertLessEqual(rmse(a[ok], b[ok]), 1.0)

    def test_compresses_separable_structure(self):
        r = np.random.default_rng(4)
        a = (np.outer(np.sin(np.linspace(0, 20, 512)), np.cos(np.linspace(0, 33, 512))) * 100).astype(np.float32)
        a += r.normal(0, 0.05, a.shape).astype(np.float32)
        self.assertLess(len(mrtd.encode(a, rmse=0.5)), a.nbytes // 40)

    def test_slices(self):
        a = smooth((70, 45, 53), 5).astype(np.float32)
        data = mrtd.encode(a, rmse=1.0)
        full = mrtd.decode(data)
        for start, count in (((0, 0, 0), (1, 1, 1)), ((13, 7, 9), (20, 30, 11)), ((69, 44, 52), (1, 1, 1)), ((0, 10, 0), (70, 1, 53))):
            np.testing.assert_array_equal(mrtd.read(data, start, count), full[tuple(slice(s, s + c) for s, c in zip(start, count))])
        with self.assertRaises(IndexError):
            mrtd.read(data, (70, 0, 0), (1, 1, 1))

    def test_bad_input(self):
        good = mrtd.encode(smooth((64, 64), 6), rmse=1.0)
        for bad in (b"", b"MRT1", good[:50], good[:-1], good + b"x"):
            with self.assertRaises(ValueError):
                mrtd.decode(bad)
        with self.assertRaises(ValueError):
            mrtd.decode(good, limit=64)
        for kw in ({"rmse": 0}, {}, {"rmse": 1, "relative": 1}):
            with self.assertRaises(ValueError):
                mrtd.encode(np.ones(8), **kw)


if __name__ == "__main__":
    unittest.main()
