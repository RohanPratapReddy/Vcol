"""Regenerates the VCL9 conformance vectors: deterministic inputs, files, and expected values (JSON)."""
import json
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from vcol import table as vt  # noqa: E402


def jsonable(a):
    if isinstance(a, np.ma.MaskedArray):
        return [None if m else x for x, m in zip(np.ma.getdata(a).tolist(), np.ma.getmaskarray(a))]
    a = np.asarray(a)
    if a.dtype.kind == "M":
        return [str(x) for x in a]
    return a.tolist()


def _local(r, n=100_000):
    """Every block holds a few values of a wide range, so block filters (SPEC section 6, kind 6) are written: an id bitmap for the integer and
    text columns, a Bloom filter for the floats (they hold a -0.0, so they stay raw and are not turned into a dictionary)."""
    a = np.empty(n, "i4")
    x = np.empty(n, "f4")
    word = np.empty(n, dtype=object)
    names = np.array([f"w{v:04d}" for v in range(5000)], dtype=object)
    for s in range(0, n, 2048):
        m = min(2048, n - s)
        a[s:s + m] = r.choice(5000, 30, replace=False)[r.integers(0, 30, m)]
        word[s:s + m] = names[r.choice(5000, 30, replace=False)[r.integers(0, 30, m)]]
    for s in range(0, n, 4096):
        m = min(4096, n - s)
        x[s:s + m] = r.choice(10 ** 6, 40, replace=False)[r.integers(0, 40, m)] / 4.0
    x[5::997] = -0.0                                      # a -0.0 keeps the column out of a dictionary
    x[6::997] = 0.0
    return {"a": a, "x": x, "word": word.tolist(), "noise": r.integers(0, 40, n).astype("i4")}


def _sorted(r, n=20_000):
    """Columns whose values never decrease: sorted-column records (kind 7)."""
    f = np.sort(r.integers(0, 3000, n)).astype("f8") / 8.0
    return {"i": np.sort(r.integers(-4000, 4000, n)).astype("i8"), "f": f, "word": np.sort(np.array([f"s{v:04d}" for v in r.integers(0, 900, n)], dtype=object)).tolist(),
            "noise": r.integers(0, 10 ** 9, n).astype("i8")}


def vectors():
    r = np.random.default_rng(2024)
    n = 3000
    words = np.array(["alpha", "beta", "gamma", "é", "日本"], dtype=object)
    t = words[r.integers(0, 5, n)].tolist()
    t[7] = None
    return {
        "numeric": ({"i8_sorted": np.arange(n, dtype=np.int64) * 3 + 11, "u1_cat": r.integers(0, 4, n).astype("u1"),
                     "f8_noise": r.random(n), "i2_const": np.full(n, -3, "i2"), "f4": np.round(r.random(n) * 10, 1).astype("f4")}, {}),
        "text_nulls": ({"word": t, "age": np.ma.MaskedArray(r.integers(1, 90, n), mask=r.random(n) < 0.2)}, {}),
        "logical": ({"ts": np.datetime64("2024-01-01", "us") + np.cumsum(r.integers(1, 1000, n)).astype("timedelta64[us]"),
                     "price": np.round(r.random(n) * 100, 2), "flag": r.random(n) < 0.5}, {}),
        "clustered": ({"k": r.integers(0, 6, n).astype("i4"), "v": r.random(n)}, {"cluster_by": "k"}),
        "raw_blocks": ({"x": r.integers(0, 1000, 20_000).astype("i4")}, {"profile": "zero"}),
        "filters": (_local(r), {}),
        "sorted": (_sorted(r), {}),
    }


if __name__ == "__main__":
    for name, (cols, kw) in vectors().items():
        vt.write_table(cols, f"{HERE}/{name}.vcol", **kw)
        with open(f"{HERE}/{name}.json", "w") as f:
            json.dump({k: jsonable(v) for k, v in cols.items()}, f)
        print(name, os.path.getsize(f"{HERE}/{name}.vcol"), "bytes")
