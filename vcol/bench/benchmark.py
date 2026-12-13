"""
Benchmark VCL7 / VCL8 against zstd Parquet. Offline and self-contained (synthetic datasets).

    python bench/benchmark.py [--scale 1.0] [--stream-rows 1000000] [--json out.json]

Every case is verified first (lossless round trip, query result equal to a brute-force scan);
timings are only reported for verified cases. Times are the best of --repeat runs.
"""
from __future__ import annotations

import argparse
import json
import os
import sys
import tempfile
import time
from datetime import datetime, timedelta

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import numpy as np
import pyarrow as pa
import pyarrow.compute as pc
import pyarrow.parquet as pq

import volumetric_engine as ve
import vcol_py as vp


def best(fn, repeat):
    out, times = None, []
    for _ in range(repeat):
        t = time.perf_counter()
        out = fn()
        times.append(time.perf_counter() - t)
    return out, min(times) * 1000.0


def datasets(scale):
    rng = np.random.default_rng(42)
    n = int(50_000 * scale)
    geo, prod = rng.integers(0, 120, n), rng.integers(0, 1500, n)
    base = datetime(2026, 1, 1)
    events = {
        "event_time": [base + timedelta(hours=int(i % 720)) for i in range(n)],
        "city": [f"City_{i}" for i in geo], "zip_code": [f"02{100 + i}" for i in geo],
        "state": [f"State_{i}" for i in geo], "sku": [f"SKU_{i}" for i in prod],
        "category": [f"Cat_{i}" for i in prod], "price": (100 + (prod % 50) * 5).tolist(),
        "qty": rng.integers(1, 20, n).tolist(),
    }
    m = int(20_000 * scale)
    housing = {"MedInc": np.round(rng.gamma(2.5, 1.6, m), 4), "HouseAge": rng.integers(1, 53, m).astype(np.float64),
               "AveRooms": np.round(rng.gamma(6, 0.9, m), 3), "Latitude": np.round(rng.uniform(32.5, 42, m), 2),
               "Longitude": np.round(rng.uniform(-124, -114, m), 2), "Value": np.round(rng.gamma(4, 0.5, m), 3)}
    k = int(7_600 * scale)
    words = ["market", "oil", "stocks", "team", "win", "tech", "launch", "court", "vote", "storm", "chip", "deal"]
    news = {"label": rng.integers(0, 4, k).tolist(),
            "text": [" ".join(rng.choice(words, rng.integers(12, 40))) + f" ({i % 97})" for i in range(k)]}
    p = int(25_000 * scale)
    meta = {"class_id": rng.integers(0, 10, p).astype(np.int8), "mean_r": rng.integers(0, 256, p).astype(np.int32),
            "mean_g": rng.integers(0, 256, p).astype(np.int32), "mean_b": rng.integers(0, 256, p).astype(np.int32)}
    nn = int(30_000 * scale)
    nulls = {"user": [None if rng.random() < 0.15 else f"u{int(x)}" for x in rng.integers(0, 2000, nn)],
             "score": [None if rng.random() < 0.3 else float(x) for x in np.round(rng.random(nn) * 100, 1)],
             "bucket": rng.integers(0, 12, nn).tolist()}
    return [("event_log", events, "sku"), ("housing_float32-ish", housing, "HouseAge"), ("news_text", news, "label"),
            ("tensor_metadata", meta, "class_id"), ("nullable_mixed", nulls, "bucket")]


def to_arrow(data):
    return pa.table({k: (pa.array(v) if not isinstance(v, np.ndarray) else pa.array(v)) for k, v in data.items()})


def brute(data, col, val):
    v = data[col]
    arr = v if isinstance(v, np.ndarray) else np.array([x is not None and x == val for x in v]) if None in v else np.asarray(v)
    return np.flatnonzero(arr == val) if arr.dtype != np.bool_ else np.flatnonzero(arr)


def verify_roundtrip(data, out):
    for k, v in data.items():
        got = out[k]
        if isinstance(v, np.ndarray):
            assert np.array_equal(got, v), f"{k}: mismatch"
            assert got.dtype == v.dtype, f"{k}: dtype {got.dtype} != {v.dtype}"
        else:
            nulls = np.array([x is None for x in v])
            assert np.array_equal(np.ma.getmaskarray(got), nulls) if nulls.any() else True, f"{k}: null mask"
            good = [x for x in v if x is not None]
            vals = np.ma.compressed(got) if nulls.any() else np.asarray(got)
            exp = np.array(good, dtype="datetime64[us]") if isinstance(good[0], datetime) else np.asarray(good)
            assert np.array_equal(vals, exp), f"{k}: mismatch"


def run_case(name, data, qcol, tmp, repeat):
    n = len(next(iter(data.values())))
    probe = data[qcol][n // 3]
    exp = brute(data, qcol, probe)
    row = {"dataset": name, "rows": n, "cols": len(data)}

    paths = {"vcol_zstd": os.path.join(tmp, f"{name}.zstd.vcol"), "vcol_zc": os.path.join(tmp, f"{name}.zc.vcol"),
             "parquet": os.path.join(tmp, f"{name}.parquet")}
    for key, zc in (("vcol_zstd", False), ("vcol_zc", True)):
        def build(zc=zc, key=key):
            e = ve.DecomposingVolumetricEngine(zero_copy=zc)
            e.fit(data, compare_parquet=False)
            vp.save_vcol_c(e, paths[key], zero_copy=zc)
        _, ms = best(build, 1)
        row[f"{key}_write_ms"] = round(ms, 1)
        row[f"{key}_bytes"] = os.path.getsize(paths[key])
        with vp.VcolCReader(paths[key]) as r:
            r.verify()
            verify_roundtrip(data, r.read_table())
            assert np.array_equal(r.query_and({qcol: probe}), exp), f"{key}: query mismatch"
    tbl = to_arrow(data)
    _, ms = best(lambda: pq.write_table(tbl, paths["parquet"], compression="zstd", use_dictionary=True), 1)
    row["parquet_write_ms"], row["parquet_bytes"] = round(ms, 1), os.path.getsize(paths["parquet"])

    for key in ("vcol_zstd", "vcol_zc"):
        def read(key=key):
            with vp.VcolCReader(paths[key]) as r:
                return r.read_table()
        _, row[f"{key}_read_ms"] = map(lambda x: round(x, 1) if isinstance(x, float) else x, best(read, repeat))
        def query(key=key):
            with vp.VcolCReader(paths[key]) as r:
                return r.query_and({qcol: probe})
        _, ms = best(query, repeat)
        row[f"{key}_query_ms"] = round(ms, 2)
    _, ms = best(lambda: pq.read_table(paths["parquet"]), repeat)
    row["parquet_read_ms"] = round(ms, 1)
    def pq_query():
        t = pq.read_table(paths["parquet"])
        return np.flatnonzero(pc.fill_null(pc.equal(t[qcol], probe), False).to_numpy(zero_copy_only=False))
    got, ms = best(pq_query, repeat)
    assert np.array_equal(got, exp)
    row["parquet_query_ms"] = round(ms, 2)
    row["size_vs_parquet"] = round(row["parquet_bytes"] / row["vcol_zstd_bytes"], 2)
    return row


def run_stream(total, tmp, repeat):
    rng = np.random.default_rng(7)
    vpath = os.path.join(tmp, "stream.vcol")
    batch = 250_000
    t = time.perf_counter()
    with vp.VcolStreamWriter(vpath, zero_copy=False) as w:
        for s in range(0, total, batch):
            m = min(batch, total - s)
            w.write_row_group({"id": np.arange(s, s + m, dtype=np.int64), "k": rng.integers(0, 1000, m).astype(np.int32),
                               "tag": rng.choice(["a", "b", "c", "d"], m)})
    write_ms = (time.perf_counter() - t) * 1000
    rdr = vp.VcolStreamReader(vpath)
    rdr.verify()
    hits, q_ms = best(lambda: np.sort(np.concatenate(
        [b for b, _ in rdr.query_stream({"id": total // 2})] or [np.array([], np.uint64)])), repeat)
    assert list(hits) == [total // 2], hits
    return {"stream_rows": total, "row_groups": len(rdr.row_groups), "vcol_bytes": os.path.getsize(vpath),
            "write_ms": round(write_ms, 1), "point_query_ms": round(q_ms, 2),
            "pruned_row_groups": len(rdr.row_groups) - sum(rdr._rg_can_match(g, {"id": total // 2}) for g in rdr.row_groups)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--scale", type=float, default=1.0)
    ap.add_argument("--stream-rows", type=int, default=1_000_000)
    ap.add_argument("--repeat", type=int, default=3)
    ap.add_argument("--json")
    a = ap.parse_args()
    results = {"cases": [], "stream": None}
    with tempfile.TemporaryDirectory() as tmp:
        for name, data, qcol in datasets(a.scale):
            row = run_case(name, data, qcol, tmp, a.repeat)
            results["cases"].append(row)
            print(f"{name:22s} {row['rows']:>7,} rows  vcol {row['vcol_zstd_bytes']:>9,} B  parquet {row['parquet_bytes']:>9,} B  "
                  f"({row['size_vs_parquet']}x)  read {row['vcol_zstd_read_ms']}/{row['parquet_read_ms']} ms  "
                  f"query {row['vcol_zc_query_ms']}/{row['parquet_query_ms']} ms")
        if a.stream_rows:
            results["stream"] = run_stream(a.stream_rows, tmp, a.repeat)
            print("stream:", results["stream"])
    if a.json:
        with open(a.json, "w") as f:
            json.dump(results, f, indent=2)


if __name__ == "__main__":
    main()
