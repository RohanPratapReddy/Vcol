"""Entropy coders: round trips on every method, the automatic choice, damaged input."""
import os
import random
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from vcol import entropy, gsrvq  # noqa: E402

from vcol import _native  # noqa: E402

BUILT = _native.find("_gsrvq", "_v4") is not None
METHODS = ("auto", "stored", "zstd", "huffman", "markov1", "markov2", "palette")


def samples():
    r = random.Random(1)
    yield b""
    yield b"a"
    yield b"a" * 100000
    yield bytes(range(256)) * 50
    yield r.randbytes(70000)
    yield bytes(min(255, int(r.expovariate(0.3))) for _ in range(100000))
    # very skewed counts: forces the Huffman length limit
    fib, a, b = bytearray(), 1, 1
    for s in range(24):
        fib += bytes([s]) * a
        a, b = b, a + b
    yield bytes(fib)
    state, chain = 0, bytearray()
    for _ in range(100000):
        state = (state + r.choice((1, 1, 1, 2))) % 50
        chain.append(state)
    yield bytes(chain)


@unittest.skipUnless(BUILT, "codec library not built (make gs)")
class Entropy(unittest.TestCase):
    def test_round_trips(self):
        for data in samples():
            for method in METHODS:
                with self.subTest(n=len(data), method=method):
                    blob = entropy.compress(data, method)
                    self.assertEqual(entropy.decompress(blob), data)
                    self.assertLessEqual(len(blob), len(data) + 9)

    def test_each_model_does_its_job(self):
        *_, chain = samples()
        sizes = {m: len(entropy.compress(chain, m)) for m in METHODS}
        self.assertLess(sizes["markov1"], sizes["huffman"] // 3)  # the next byte follows from the last one
        self.assertEqual(sizes["auto"], min(sizes.values()))

    def test_palette(self):
        r = random.Random(2)
        colours = [r.randbytes(3) for _ in range(200)]
        pixels = b"".join(r.choice(colours) for _ in range(30000)) + b"xy"   # 1 byte per 3 byte unit
        blob = entropy.compress(pixels, "palette")
        self.assertLess(len(blob), 30000 + 700)
        self.assertEqual(entropy.decompress(blob), pixels)
        for bad in (blob[:-1], blob[:9] + b"\x07" + blob[10:]):
            with self.assertRaises(ValueError):
                entropy.decompress(bad)

    def test_cuts_survive_an_insertion(self):
        data = random.Random(3).randbytes(200000)
        def chunks(d):
            ends = entropy.cut(d, 1024, 4096, 16384)
            self.assertEqual(ends[-1], len(d))
            return {d[a:b] for a, b in zip([0] + ends, ends)}
        self.assertGreater(len(chunks(data) & chunks(data[:1000] + b"new" + data[1000:])), 0.8 * len(chunks(data)))

    def test_damage(self):
        data = list(samples())[5]
        for method in ("zstd", "huffman", "markov1", "markov2"):
            blob = entropy.compress(data, method)
            self.assertEqual(entropy.method_of(blob), method)
            for bad in (blob[:8], blob[:-3], blob + b"\0", b"\x09" + blob[1:]):
                with self.assertRaises(ValueError):
                    entropy.decompress(bad)
        with self.assertRaises(ValueError):
            entropy.decompress(entropy.compress(data), limit=10)


if __name__ == "__main__":
    unittest.main()
