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
    }


if __name__ == "__main__":
    for name, (cols, kw) in vectors().items():
        vt.write_table(cols, f"{HERE}/{name}.vcol", **kw)
        with open(f"{HERE}/{name}.json", "w") as f:
            json.dump({k: jsonable(v) for k, v in cols.items()}, f)
        print(name, os.path.getsize(f"{HERE}/{name}.vcol"), "bytes")
