"""
Benchmark VCL7 / VCL8 against zstd Parquet. Offline and self-contained (synthetic datasets).

    python bench/benchmark.py [--scale 1.0] [--stream-rows 1000000] [--repeat 3] [--json out.json]

Methodology
- Every case is verified first (lossless round trip, query result equal to a brute-force scan);
  timings are reported only for verified cases. Times are the best of --repeat runs, files are warm in
  the page cache (this measures CPU/format cost, not disk).
- Reads are compared like for like: (a) numpy out: vcol read_table() vs Parquet -> numpy per column;
  (b) Arrow out: vcol read_arrow() vs pq.read_table(), plus Parquet with read_dictionary for text.
- A query returns row numbers. vcol: open + query_and(). Parquet: open + read only the queried column,
  then compare (column projection, the strongest simple baseline that yields row ids).
- Datasets marked "noise" are uniformly random columns: nothing can be compressed below their entropy, so
  they are controls, not wins or losses. `id_entropy_B` is the Shannon entropy of the dictionary-id
  streams (columns treated independently); it ignores dictionaries, so it is a lower bound on the id part only.
- The streaming run writes/reads in separate subprocesses so peak RSS is attributable to one system.
"""
from __future__ import annotations

import argparse
import json
import os
import resource
import subprocess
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
    return out, round(min(times) * 1000.0, 2)


# ---------------------------------------------------------------- datasets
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
    s = int(40_000 * scale)
    sensors = {"ts": np.datetime64("2026-03-01T00:00:00", "us") + np.arange(s) * np.timedelta64(1, "s"),
               "sensor": rng.integers(0, 40, s).astype(np.int16),
               "temp": np.round(20 + np.cumsum(rng.normal(0, 0.05, s)), 2),
               "status": rng.choice(["ok", "ok", "ok", "warn", "fail"], s)}
    p = int(25_000 * scale)
    meta = {"class_id": rng.integers(0, 10, p).astype(np.int8), "mean_r": rng.integers(0, 256, p).astype(np.int32),
            "mean_g": rng.integers(0, 256, p).astype(np.int32), "mean_b": rng.integers(0, 256, p).astype(np.int32)}
    nn = int(30_000 * scale)
    nulls = {"user": [None if rng.random() < 0.15 else f"u{int(x)}" for x in rng.integers(0, 2000, nn)],
             "score": [None if rng.random() < 0.3 else float(x) for x in np.round(rng.random(nn) * 100, 1)],
             "bucket": rng.integers(0, 12, nn).tolist()}
    # (name, data, query column, kind)
    return [("event_log", events, "sku", "correlated"), ("housing", housing, "HouseAge", "numeric"),
            ("news_text", news, "label", "text"), ("sensor_series", sensors, "sensor", "time series"),
            ("tensor_metadata", meta, "class_id", "noise"), ("nullable_mixed", nulls, "bucket", "noise")]


def id_entropy_bytes(data):
    total = 0.0
    for v in data.values():
        arr = v if isinstance(v, np.ndarray) else np.array(["\x00null" if x is None else x for x in v], dtype=object)
        if arr.dtype.kind == "M":
            arr = arr.astype(np.int64)
        _, cnt = np.unique(arr.astype(str) if arr.dtype.kind == "O" else arr, return_counts=True)
        p = cnt / cnt.sum()
        total += float(-(p * np.log2(p)).sum()) * len(arr) / 8
        if not isinstance(v, np.ndarray) and any(x is None for x in v):
            q = sum(x is None for x in v) / len(v)
            total += float(-(q * np.log2(q) + (1 - q) * np.log2(1 - q))) * len(v) / 8
    return int(total)


def to_arrow(data):
    return pa.table({k: pa.array(v) for k, v in data.items()})


def brute(data, col, val):
    v = data[col]
    if isinstance(v, np.ndarray):
        return np.flatnonzero(v == val)
    return np.flatnonzero(np.array([x is not None and x == val for x in v]))


def verify_roundtrip(data, out):
    for k, v in data.items():
        got = out[k]
        if isinstance(v, np.ndarray):
            assert np.array_equal(got, v), f"{k}: mismatch"
            assert got.dtype == v.dtype, f"{k}: dtype {got.dtype} != {v.dtype}"
        else:
            nulls = np.array([x is None for x in v])
            if nulls.any():
                assert np.array_equal(np.ma.getmaskarray(got), nulls), f"{k}: null mask"
            good = [x for x in v if x is not None]
            vals = np.ma.compressed(got) if nulls.any() else np.asarray(got)
            exp = np.array(good, dtype="datetime64[us]") if isinstance(good[0], datetime) else np.asarray(good)
            assert np.array_equal(vals, exp), f"{k}: mismatch"


def arrow_to_numpy(t):
    return {c: t[c].to_numpy(zero_copy_only=False) for c in t.column_names}


# ---------------------------------------------------------------- one dataset
def run_case(name, data, qcol, kind, tmp, repeat):
    n = len(next(iter(data.values())))
    probe = data[qcol][n // 3]
    exp = brute(data, qcol, probe)
    row = {"dataset": name, "kind": kind, "rows": n, "cols": len(data), "id_entropy_B": id_entropy_bytes(data)}
    pth = {"vcol": os.path.join(tmp, f"{name}.vcol"), "vcol_zc": os.path.join(tmp, f"{name}.zc.vcol"),
           "parquet": os.path.join(tmp, f"{name}.parquet")}

    for key, zc in (("vcol", False), ("vcol_zc", True)):
        def build(zc=zc, key=key):
            e = ve.DecomposingVolumetricEngine(zero_copy=zc)
            e.fit(data, compare_parquet=False)
            vp.save_vcol_c(e, pth[key], zero_copy=zc)
            return e.chosen_layout
        layout, row[f"{key}_write_ms"] = best(build, max(1, repeat - 1))
        row[f"{key}_bytes"] = os.path.getsize(pth[key])
        if key == "vcol":
            row["layout"] = layout
        with vp.VcolCReader(pth[key]) as r:
            r.verify()
            verify_roundtrip(data, r.read_table())
            assert np.array_equal(r.query_and({qcol: probe}), exp), f"{key}: query mismatch"
    tbl = to_arrow(data)
    _, row["parquet_write_ms"] = best(lambda: pq.write_table(tbl, pth["parquet"], compression="zstd", use_dictionary=True),
                                      max(1, repeat - 1))
    row["parquet_bytes"] = os.path.getsize(pth["parquet"])
    text_cols = [c for c in tbl.column_names if pa.types.is_string(tbl[c].type)]

    def vcol_numpy():
        with vp.VcolCReader(pth["vcol"]) as r:
            return r.read_table()
    def vcol_arrow():
        with vp.VcolCReader(pth["vcol"]) as r:
            return r.read_arrow()
    _, row["read_numpy_vcol_ms"] = best(vcol_numpy, repeat)
    _, row["read_numpy_parquet_ms"] = best(lambda: arrow_to_numpy(pq.read_table(pth["parquet"])), repeat)
    _, row["read_arrow_vcol_ms"] = best(vcol_arrow, repeat)
    _, row["read_arrow_parquet_ms"] = best(lambda: pq.read_table(pth["parquet"]), repeat)
    _, row["read_arrow_parquet_dict_ms"] = best(
        lambda: pq.read_table(pth["parquet"], read_dictionary=text_cols), repeat)

    def vcol_query(key):
        def q():
            with vp.VcolCReader(pth[key]) as r:
                return r.query_and({qcol: probe})
        return q
    def pq_query():
        t = pq.read_table(pth["parquet"], columns=[qcol])
        return np.flatnonzero(pc.fill_null(pc.equal(t[qcol], probe), False).to_numpy(zero_copy_only=False))
    got, row["query_vcol_ms"] = best(vcol_query("vcol"), repeat)
    assert np.array_equal(got, exp)
    got, row["query_vcol_zc_ms"] = best(vcol_query("vcol_zc"), repeat)
    assert np.array_equal(got, exp)
    got, row["query_parquet_ms"] = best(pq_query, repeat)
    assert np.array_equal(got, exp)
    row["size_vs_parquet"] = round(row["parquet_bytes"] / row["vcol_bytes"], 2)
    return row


# ---------------------------------------------------------------- streaming (one system per subprocess)
BATCH = 250_000


def batches(total):
    rng = np.random.default_rng(7)
    for s in range(0, total, BATCH):
        m = min(BATCH, total - s)
        yield {"id": np.arange(s, s + m, dtype=np.int64), "k": rng.integers(0, 1000, m).astype(np.int32),
               "tag": rng.choice(["a", "b", "c", "d"], m)}


def peak_rss_mb():
    """Peak resident set of this process. VmHWM, not ru_maxrss: ru_maxrss survives exec and would report the parent's peak."""
    with open("/proc/self/status") as f:
        for line in f:
            if line.startswith("VmHWM:"):
                return round(int(line.split()[1]) / 1024, 1)
    return round(resource.getrusage(resource.RUSAGE_SELF).ru_maxrss / 1024, 1)


def phase(name, total, tmp):
    vpath, ppath = os.path.join(tmp, "stream.vcol"), os.path.join(tmp, "stream.parquet")
    point = total // 2
    t0 = time.perf_counter()
    res = {}
    if name == "vcol-write":
        with vp.VcolStreamWriter(vpath, zero_copy=False) as w:
            for b in batches(total):
                w.write_row_group(b)
    elif name == "parquet-write":
        writer = None
        for b in batches(total):
            t = pa.table(b)
            writer = writer or pq.ParquetWriter(ppath, t.schema, compression="zstd")
            writer.write_table(t, row_group_size=BATCH)
        writer.close()
    elif name == "vcol-query":
        rdr = vp.VcolStreamReader(vpath)
        res["point"] = sorted(int(x) for b, _ in rdr.query_stream({"id": point}) for x in b)
        t0 = time.perf_counter()
        res["scan_hits"] = sum(len(b) for b, _ in rdr.query_stream({"k": 7, "tag": "b"}))
        res["scan_ms"] = round((time.perf_counter() - t0) * 1000, 1)
        t1 = time.perf_counter()
        list(rdr.query_stream({"id": point}))
        res["point_ms"] = round((time.perf_counter() - t1) * 1000, 2)
    elif name == "parquet-query":
        t1 = time.perf_counter()
        tbl = pq.read_table(ppath, columns=["id"], filters=[("id", "=", point)])
        res["point"] = tbl["id"].to_pylist()
        res["point_ms"] = round((time.perf_counter() - t1) * 1000, 2)
        t0 = time.perf_counter()
        pf, hits = pq.ParquetFile(ppath), 0
        for b in pf.iter_batches(batch_size=65_536, columns=["k", "tag"]):
            m = pc.and_(pc.equal(b["k"], 7), pc.equal(b["tag"], "b"))
            hits += int(pc.sum(m.cast(pa.int64())).as_py() or 0)
        res["scan_hits"] = hits
        res["scan_ms"] = round((time.perf_counter() - t0) * 1000, 1)
    res["ms"] = round((time.perf_counter() - t0) * 1000, 1)
    res["peak_rss_mb"] = peak_rss_mb()
    return res


def run_stream(total, tmp):
    def sub(name):
        out = subprocess.run([sys.executable, os.path.abspath(__file__), "--phase", name, "--stream-rows", str(total),
                              "--dir", tmp], capture_output=True, text=True, check=True)
        return json.loads(out.stdout.strip().splitlines()[-1])
    r = {"rows": total, "row_group_rows": BATCH}
    for key in ("vcol-write", "parquet-write", "vcol-query", "parquet-query"):
        r[key] = sub(key)
    r["vcol_bytes"] = os.path.getsize(os.path.join(tmp, "stream.vcol"))
    r["parquet_bytes"] = os.path.getsize(os.path.join(tmp, "stream.parquet"))
    assert r["vcol-query"]["point"] == r["parquet-query"]["point"] == [total // 2]
    assert r["vcol-query"]["scan_hits"] == r["parquet-query"]["scan_hits"]
    return r


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--scale", type=float, default=1.0)
    ap.add_argument("--stream-rows", type=int, default=1_000_000)
    ap.add_argument("--repeat", type=int, default=3)
    ap.add_argument("--json")
    ap.add_argument("--phase")
    ap.add_argument("--dir")
    a = ap.parse_args()
    if a.phase:
        print(json.dumps(phase(a.phase, a.stream_rows, a.dir)))
        return
    results = {"cases": [], "stream": None}
    hdr = f"{'dataset':16s}{'kind':12s}{'rows':>8s} {'vcol B':>9s} {'pq B':>9s} {'indep B':>8s} {'pq/vcol':>7s} | read numpy ms (vcol/pq) | read arrow ms (vcol/pq/pq-dict) | query ms (vcol/pq) | write ms (vcol/pq)"
    print(hdr)
    with tempfile.TemporaryDirectory() as tmp:
        for name, data, qcol, kind in datasets(a.scale):
            r = run_case(name, data, qcol, kind, tmp, a.repeat)
            results["cases"].append(r)
            print(f"{name:16s}{kind:12s}{r['rows']:>8,} {r['vcol_bytes']:>9,} {r['parquet_bytes']:>9,} {r['id_entropy_B']:>8,} "
                  f"{r['size_vs_parquet']:>6}x | {r['read_numpy_vcol_ms']:>7}/{r['read_numpy_parquet_ms']:<7} | "
                  f"{r['read_arrow_vcol_ms']:>6}/{r['read_arrow_parquet_ms']}/{r['read_arrow_parquet_dict_ms']} | "
                  f"{r['query_vcol_ms']}/{r['query_parquet_ms']} | {r['vcol_write_ms']}/{r['parquet_write_ms']}  [{r['layout']}]")
        if a.stream_rows:
            results["stream"] = run_stream(a.stream_rows, tmp)
            print("\nstream:", json.dumps({k: v for k, v in results["stream"].items()}, indent=1))
    if a.json:
        with open(a.json, "w") as f:
            json.dump(results, f, indent=2)


if __name__ == "__main__":
    main()
