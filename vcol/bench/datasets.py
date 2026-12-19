"""
Dataset helpers for the benchmarks: loading Parquet exports of public datasets, picking fetch predicates, brute-force
reference answers, best-of-N timing. The data files are untrusted: they are only opened with pyarrow, in scripts run
under `python -I`.
"""
from __future__ import annotations

import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))


def best(fn, repeat):
    out, times = None, []
    for _ in range(repeat):
        t = time.perf_counter()
        out = fn()
        times.append(time.perf_counter() - t)
    return out, round(min(times) * 1000.0, 2)


def load(path, nrows):
    import numpy as np
    import pyarrow as pa
    import pyarrow.parquet as pq
    pf = pq.ParquetFile(path)
    batches, got = [], 0
    for b in pf.iter_batches(batch_size=65536):
        batches.append(b)
        got += b.num_rows
        if got >= nrows:
            break
    t = pa.Table.from_batches(batches).slice(0, nrows)
    data, skipped = {}, []
    for name in t.column_names:
        col = t[name].combine_chunks() if t[name].num_chunks != 1 else t[name].chunk(0)
        ty, nulls = col.type, col.null_count
        if pa.types.is_integer(ty) or pa.types.is_floating(ty):
            if nulls:
                mask = np.asarray(col.is_null())
                vals = np.asarray(col.fill_null(0).to_numpy(zero_copy_only=False))
                data[name] = np.ma.masked_array(vals, mask=mask)
            else:
                data[name] = np.asarray(col.to_numpy(zero_copy_only=False))
        elif pa.types.is_boolean(ty):
            data[name] = col.to_pylist() if nulls else np.asarray(col.to_numpy(zero_copy_only=False))
        elif pa.types.is_string(ty) or pa.types.is_large_string(ty):
            data[name] = col.to_pylist()
        elif pa.types.is_timestamp(ty) and not nulls:
            data[name] = col.cast(pa.timestamp("us")).to_numpy(zero_copy_only=False).astype("datetime64[us]")
        else:
            skipped.append(f"{name}:{ty}")
    return data, skipped


def n_rows(data):
    return len(next(iter(data.values())))


def values(v):
    """(non-null values as ndarray, null mask) of a column in any of the input forms."""
    import numpy as np
    if isinstance(v, np.ndarray) and not isinstance(v, np.ma.MaskedArray):
        return v, np.zeros(len(v), bool)
    if isinstance(v, np.ma.MaskedArray):
        return np.ma.getdata(v), np.ma.getmaskarray(v)
    mask = np.array([x is None for x in v])
    return np.array(["" if x is None else x for x in v], dtype=object), mask


def describe(data):
    """Dataset descriptors: cardinalities, null share, correlation measures."""
    import numpy as np
    n = n_rows(data)
    card, nulls, num_cols = {}, 0, []
    for k, v in data.items():
        a, m = values(v)
        nulls += int(m.sum())
        card[k] = len(np.unique(a[~m].astype(str) if a.dtype == object else a[~m])) if (~m).any() else 0
        if a.dtype.kind in "iuf" and not m.any():
            num_cols.append(k)
    rng = np.random.default_rng(0)
    idx = np.sort(rng.choice(n, min(n, 20000), replace=False))
    cols = [c for c in num_cols if np.std(values(data[c])[0][idx].astype(float)) > 0][:40]
    corr = float("nan")
    if len(cols) > 1:
        x = np.vstack([values(data[c])[0][idx].astype(float) for c in cols])
        c = np.abs(np.corrcoef(x))
        corr = round(float((c.sum() - len(cols)) / (len(cols) * (len(cols) - 1))), 3)
    low = [k for k in data if 1 < card[k] <= 256][:30]
    redundancy = float("nan")
    if len(low) > 1:
        codes = []
        for k in low:
            a, m = values(data[k])
            a = a[idx]
            _, inv = np.unique(a.astype(str) if a.dtype == object else a, return_inverse=True)
            codes.append(inv.astype(np.uint64))

        def ent(counts):
            p = counts / counts.sum()
            return float(-(p * np.log2(p)).sum())
        marg = sum(ent(np.bincount(c)) for c in codes)
        h = np.zeros(len(idx), dtype=np.uint64)
        for c in codes:
            h = h * np.uint64(1000003) + c + np.uint64(1)
        _, cnt = np.unique(h, return_counts=True)
        redundancy = round(1 - ent(cnt) / marg, 3) if marg > 0 else 0.0
    return {"distinct": card, "null_share": round(nulls / (n * len(data)), 4), "mean_abs_pearson": corr,
            "low_card_redundancy": redundancy, "low_card_cols": len(low)}


def indep_entropy_bytes(data):
    import numpy as np
    total = 0.0
    for v in data.values():
        a, m = values(v)
        key = a.astype(str) if a.dtype == object else a
        _, cnt = np.unique(key, return_counts=True)
        p = cnt / cnt.sum()
        total += float(-(p * np.log2(p)).sum()) * len(a) / 8
    return int(total)


def verify_roundtrip(data, out):
    import numpy as np
    for k, v in data.items():
        got = out[k]
        a, m = values(v)
        gm = np.ma.getmaskarray(got)
        assert np.array_equal(gm, m), f"{k}: null mask"
        g = np.ma.getdata(got)
        if a.dtype.kind == "f":
            assert np.array_equal(g[~m], a[~m], equal_nan=True), f"{k}: values"
            assert np.array_equal(np.signbit(g[~m]), np.signbit(a[~m])), f"{k}: -0.0"
        else:
            assert np.array_equal(g[~m], a[~m]), f"{k}: values"


def brute(data, preds):
    import numpy as np
    n = n_rows(data)
    ok = np.ones(n, bool)
    for k, val in preds.items():
        a, m = values(data[k])
        if a.dtype.kind == "f" and np.isnan(val):
            ok &= np.isnan(a) & ~m
        else:
            ok &= (a == val) & ~m
    return np.flatnonzero(ok)


def pick_fetches(data):
    """Equality workloads on real values: common, rarest, and a 2-column AND taken from one row."""
    import numpy as np
    n = n_rows(data)
    elig = []
    for k, v in data.items():
        a, m = values(v)
        if m.any() or (a.dtype.kind == "f" and np.isnan(a).any()):
            continue
        u, c = np.unique(a.astype(str) if a.dtype == object else a, return_counts=True)
        if len(u) >= 2:
            elig.append((k, len(u), u, c, a))
    if not elig:
        return {}
    elig.sort(key=lambda e: e[1])
    lo, hi = elig[0], elig[-1]
    out = {}
    k, _, u, c, a = elig[len(elig) // 2]
    v = u[int(np.argmax(c))]
    out["common"] = {k: a[int(np.flatnonzero((a.astype(str) if a.dtype == object else a) == v)[0])]}
    k, _, u, c, a = hi
    v = u[int(np.argmin(c))]
    out["rare"] = {k: a[int(np.flatnonzero((a.astype(str) if a.dtype == object else a) == v)[0])]}
    if len(elig) >= 2:
        r = n // 3
        out["and2"] = {lo[0]: lo[4][r], elig[len(elig) // 2][0]: elig[len(elig) // 2][4][r]} \
            if lo[0] != elig[len(elig) // 2][0] else {lo[0]: lo[4][r], hi[0]: hi[4][r]}
    for key, preds in out.items():
        out[key] = {k: (x.item() if hasattr(x, "item") else x) for k, x in preds.items()}
    return out
