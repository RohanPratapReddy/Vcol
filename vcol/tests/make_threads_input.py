"""Writes a multi-block test file for tests/threads_check (several blocks per column, dictionary, bit-packed, float and text columns).
Usage: python tests/make_threads_input.py OUT.vcol"""
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from vcol import table as vt  # noqa: E402

rng = np.random.default_rng(11)
n = 700_000
words = np.array([f"word{i:05d}" for i in range(5000)], dtype=object)
vt.write_table({
    "id": np.arange(n), "small": rng.integers(0, 30, n).astype("u1"), "month": rng.integers(1, 13, n).astype("i2"), "time": rng.integers(0, 1440, n).astype("i4"),
    "wide": rng.integers(0, 2 ** 40, n), "x": rng.normal(size=n), "f4": rng.random(n).astype("f4"), "flag": rng.random(n) < 0.3,
    "w": words[rng.integers(0, 5000, n)], "w2": words[rng.integers(0, 40, n)],
}, sys.argv[1])
