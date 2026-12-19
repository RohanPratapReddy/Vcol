"""The GS-RVQ codecs over memory buffers: round trips, quality, random access, rejection of damaged archives."""
import os
import sys
import unittest

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from vcol import gsrvq  # noqa: E402

from vcol import _native  # noqa: E402

BUILT = _native.find("_gsrvq", "_v4") is not None


def picture(h, w, c, seed):
    r = np.random.default_rng(seed)
    y, x = np.mgrid[0:h, 0:w]
    base = 128 + 80 * np.sin(x / 9.0 + seed) * np.cos(y / 7.0)
    a = np.stack([base + 20 * i + r.normal(0, 4, (h, w)) for i in range(c)], axis=-1)
    a = np.clip(a, 0, 255).astype(np.uint8)
    return a[..., 0] if c == 1 else a


@unittest.skipUnless(BUILT, "GS-RVQ library not built (make gs)")
class Tensor(unittest.TestCase):
    def test_lossless_dtypes_and_ranks(self):
        r = np.random.default_rng(1)
        for dtype in ("float16", "float32", "float64", "int8", "int16", "int32", "int64", "uint8", "uint16"):
            for shape in ((7,), (300, 16), (3, 33, 20)):
                a = (r.normal(0, 30, shape)).astype(dtype)
                with self.subTest(dtype=dtype, shape=shape):
                    b = gsrvq.decode_tensor(gsrvq.encode_tensor(a))
                    self.assertEqual((b.dtype, b.shape), (a.dtype, a.shape))
                    self.assertEqual(b.tobytes(), a.tobytes())

    def test_lossless_special_floats(self):
        a = np.array([0.0, -0.0, np.nan, np.inf, -np.inf, 1e-45, 3.5] * 40, np.float32).reshape(20, 14)
        self.assertEqual(gsrvq.decode_tensor(gsrvq.encode_tensor(a)).tobytes(), a.tobytes())

    def test_sequence(self):
        a = np.cumsum(np.random.default_rng(2).integers(-2, 3, (9, 32, 32)), axis=0).astype(np.int16)
        b = gsrvq.decode_tensor(gsrvq.encode_tensor(a, sequence=True))
        np.testing.assert_array_equal(b, a)

    def test_lossy_is_smaller_and_close(self):
        a = np.random.default_rng(3).normal(0, 1, (2000, 64)).astype(np.float32)
        exact, lossy = gsrvq.encode_tensor(a), gsrvq.encode_tensor(a, lossless=False, tau=0.25)
        self.assertLess(len(lossy), len(exact))
        self.assertLess(float(np.sqrt(np.mean((gsrvq.decode_tensor(lossy) - a) ** 2))), 0.75)  # tau is a stop threshold, not an error bound; std of a is 1

    def test_bad_input(self):
        good = gsrvq.encode_tensor(np.arange(4096, dtype=np.int32).reshape(64, 64))
        for bad in (b"", b"x" * 200, good[:100], good[:len(good) // 2]):
            with self.assertRaises(ValueError):
                gsrvq.decode_tensor(bad)
        with self.assertRaises(ValueError):
            gsrvq.decode_tensor(good, limit=100)
        with self.assertRaises(TypeError):
            gsrvq.encode_tensor(np.array(["a"]))


@unittest.skipUnless(BUILT, "GS-RVQ library not built (make gs)")
class Image(unittest.TestCase):
    def test_lossless_and_random_access(self):
        for c in (1, 3):
            imgs = [picture(40 + i * 3, 56 + i * 5, c, i) for i in range(6)]
            with gsrvq.Images(gsrvq.encode_images(imgs)) as got:
                self.assertEqual(len(got), 6)
                for i in (5, 0, 3, 1, 2, 4):
                    np.testing.assert_array_equal(got[i], imgs[i])
                with self.assertRaises(IndexError):
                    got[6]

    def test_lossy(self):
        imgs = [picture(64, 64, 3, i) for i in range(8)]
        data = gsrvq.encode_images(imgs, lossless=False)
        self.assertLess(len(data), len(gsrvq.encode_images(imgs)))
        got = gsrvq.Images(data)
        mse = np.mean([(got[i].astype(float) - imgs[i]) ** 2 for i in range(8)])
        self.assertGreater(10 * np.log10(255 ** 2 / mse), 25)

    def test_bad_input(self):
        good = gsrvq.encode_images([picture(32, 32, 3, 0)])
        for bad in (b"", b"x" * 500, good[:200], good[:-1]):
            with self.assertRaises(ValueError):
                gsrvq.Images(bad)


if __name__ == "__main__":
    unittest.main()
