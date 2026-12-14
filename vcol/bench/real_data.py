"""
Benchmark VCL7 against zstd Parquet on real datasets (Hugging Face parquet exports of public datasets).

    python -I bench/real_data.py --dir DATA_DIR [--sizes 1000,10000,100000,1000000] [--only name,...] [--json out.json]

DATA_DIR holds one sub-directory per dataset with a `data.parquet` inside (the downloader is not part of this
script: the files are untrusted data and are only ever opened with pyarrow, in a separate process, under `python -I`).

Per (dataset, row-count) case, in its own subprocess with a timeout so one slow case cannot hide the others:
  size    vcol file, vcol zero_copy file, Parquet zstd (default level 3) and Parquet zstd level 19 ("best effort"),
          plus the independent-column entropy of the id streams as a reference ("indep B")
  write   best of N
  read    whole table to numpy and to Arrow; ONE column (projection) to numpy
  fetch   row ids for equality predicates on real values: a common value, the rarest value, and a 2-column AND
          (Parquet baseline = read only the queried columns, compare with pyarrow.compute)
  data    rows, columns, column types, null share, mean |Pearson| over numeric pairs and the share of redundancy
          between low-cardinality columns (1 - H(row)/sum H(col)) as correlation descriptors
Every vcol result is verified (lossless round trip, fetch equals a brute-force scan) before it is timed.
Times are the best of --repeat runs on warm files (CPU/format cost, not disk).
"""
from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import tempfile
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


def one_case(path, nrows, repeat, tmp):
    import numpy as np
    import pyarrow as pa
    import pyarrow.compute as pc
    import pyarrow.parquet as pq
    import volumetric_engine as ve
    import vcol_py as vp

    data, skipped = load(path, nrows)
    n = n_rows(data)
    row = {"rows": n, "cols": len(data), "skipped": skipped}
    row.update({k: v for k, v in describe(data).items() if k != "distinct"})
    dist = describe(data)["distinct"]
    row["avg_distinct_ratio"] = round(float(np.mean([dist[k] / n for k in data])), 4)
    row["indep_entropy_B"] = indep_entropy_bytes(data)
    dtypes = {}
    for k, v in data.items():
        a, _ = values(v)
        kind = "str" if a.dtype == object else ("bool" if a.dtype.kind == "b" else {"i": "int", "u": "int", "f": "float", "M": "datetime"}[a.dtype.kind])
        dtypes[kind] = dtypes.get(kind, 0) + 1
    row["types"] = dtypes

    pth = {"vcol": os.path.join(tmp, "a.vcol"), "vcol_zc": os.path.join(tmp, "a.zc.vcol"),
           "pq": os.path.join(tmp, "a.parquet"), "pq19": os.path.join(tmp, "a19.parquet")}
    wrep = 1 if n > 200_000 else max(1, repeat - 1)
    for key, zc in (("vcol", False), ("vcol_zc", True)):
        def build(zc=zc, key=key):
            e = ve.DecomposingVolumetricEngine(zero_copy=zc)
            e.fit(data, compare_parquet=False)
            vp.save_vcol_c(e, pth[key], zero_copy=zc)
            return e.chosen_layout
        layout, row[f"{key}_write_ms"] = best(build, wrep)
        row[f"{key}_bytes"] = os.path.getsize(pth[key])
        if key == "vcol":
            row["layout"] = layout
        with vp.VcolCReader(pth[key]) as r:
            r.verify()
            verify_roundtrip(data, r.read_table())

    def arrow_of(d):
        cols = {}
        for k, v in d.items():
            a, m = values(v)
            if a.dtype == object:
                cols[k] = pa.array([None if mm else x for x, mm in zip(a, m)])
            else:
                cols[k] = pa.array(a, mask=m if m.any() else None)
        return pa.table(cols)
    tbl = arrow_of(data)
    _, row["pq_write_ms"] = best(lambda: pq.write_table(tbl, pth["pq"], compression="zstd", use_dictionary=True), wrep)
    pq.write_table(tbl, pth["pq19"], compression="zstd", compression_level=19, use_dictionary=True)
    row["pq_bytes"], row["pq19_bytes"] = os.path.getsize(pth["pq"]), os.path.getsize(pth["pq19"])
    row["pq_over_vcol"] = round(row["pq_bytes"] / row["vcol_bytes"], 2)
    row["pq19_over_vcol"] = round(row["pq19_bytes"] / row["vcol_bytes"], 2)
    row["raw_bytes"] = int(sum(values(v)[0].nbytes if values(v)[0].dtype != object else sum(len(x) for x in values(v)[0]) for v in data.values()))

    text_cols = [c for c in tbl.column_names if pa.types.is_string(tbl[c].type)]
    def to_np(t):
        return {c: t[c].to_numpy(zero_copy_only=False) for c in t.column_names}
    def v_np():
        with vp.VcolCReader(pth["vcol"]) as r:
            return r.read_table()
    def v_arrow():
        with vp.VcolCReader(pth["vcol"]) as r:
            return r.read_arrow()
    _, row["read_np_vcol_ms"] = best(v_np, repeat)
    _, row["read_np_pq_ms"] = best(lambda: to_np(pq.read_table(pth["pq"])), repeat)
    _, row["read_arrow_vcol_ms"] = best(v_arrow, repeat)
    _, row["read_arrow_pq_ms"] = best(lambda: pq.read_table(pth["pq"]), repeat)
    if text_cols:
        _, row["read_arrow_pq_dict_ms"] = best(lambda: pq.read_table(pth["pq"], read_dictionary=text_cols), repeat)

    proj = {}
    nums = [k for k in data if values(data[k])[0].dtype.kind in "iuf"]
    strs = [k for k in data if values(data[k])[0].dtype == object]
    if nums:
        proj["num"] = nums[len(nums) // 2]
    if strs:
        proj["str"] = strs[0]
    for kind, c in proj.items():
        def vproj(c=c):
            with vp.VcolCReader(pth["vcol"]) as r:
                return r.read_columns([c])
        _, row[f"proj_{kind}_vcol_ms"] = best(vproj, repeat)
        _, row[f"proj_{kind}_pq_ms"] = best(lambda c=c: to_np(pq.read_table(pth["pq"], columns=[c])), repeat)

    for name, preds in pick_fetches(data).items():
        exp = brute(data, preds)
        def vq(preds=preds):
            with vp.VcolCReader(pth["vcol"]) as r:
                return r.query_and(preds)
        def pqq(preds=preds):
            t = pq.read_table(pth["pq"], columns=list(preds))
            m = None
            for k, val in preds.items():
                e = pc.fill_null(pc.equal(t[k], val), False)
                m = e if m is None else pc.and_(m, e)
            return np.flatnonzero(m.to_numpy(zero_copy_only=False))
        got, ms = best(vq, repeat)
        assert np.array_equal(got, exp), f"fetch {name}: vcol result differs from brute force"
        got2, ms2 = best(pqq, repeat)
        assert np.array_equal(got2, exp), f"fetch {name}: parquet baseline differs"
        row[f"fetch_{name}"] = {"cols": list(preds), "hits": int(len(exp)), "vcol_ms": ms, "pq_ms": ms2}
    return row


def child(a):
    with tempfile.TemporaryDirectory() as tmp:
        print("@@" + json.dumps(one_case(a.path, a.nrows, a.repeat, tmp), default=str))


def total_rows(path):
    import pyarrow.parquet as pq
    return pq.ParquetFile(path).metadata.num_rows


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dir")
    ap.add_argument("--sizes", default="1000,10000,100000,1000000")
    ap.add_argument("--only", default="")
    ap.add_argument("--repeat", type=int, default=3)
    ap.add_argument("--timeout", type=int, default=900)
    ap.add_argument("--json")
    ap.add_argument("--path")
    ap.add_argument("--nrows", type=int)
    a = ap.parse_args()
    if a.path:
        return child(a)
    sizes = [int(s) for s in a.sizes.split(",")]
    only = set(filter(None, a.only.split(",")))
    results = []
    print(f"{'dataset':28s}{'rows':>8s}{'cols':>5s} {'vcol B':>10s} {'pq B':>10s} {'pq19 B':>10s} {'pq/vcol':>7s} {'pq19/v':>6s} | "
          f"{'corr':>5s} {'redun':>5s} | read np ms v/pq | proj num v/pq | fetch common v/pq | rare v/pq | and2 v/pq | write ms v/pq")
    for name in sorted(os.listdir(a.dir)):
        if only and name not in only:
            continue
        path = os.path.join(a.dir, name, "data.parquet")
        total = total_rows(path)
        todo = sorted({min(s, total) for s in sizes if s <= total} | ({min(total, max(sizes))} if total > max(sizes) else {total}))
        for nrows in todo:
            t0 = time.time()
            try:
                p = subprocess.run([sys.executable, "-I", os.path.abspath(__file__), "--path", path, "--nrows", str(nrows),
                                    "--repeat", str(a.repeat)], capture_output=True, text=True, timeout=a.timeout)
                line = next((l for l in p.stdout.splitlines() if l.startswith("@@")), None)
                if p.returncode != 0 or line is None:
                    raise RuntimeError((p.stderr.strip().splitlines() or ["no output"])[-1])
                r = json.loads(line[2:])
            except Exception as e:                       # report failures; never drop them silently
                print(f"{name:28s}{nrows:>8,}  FAILED: {str(e)[:120]}")
                results.append({"dataset": name, "rows": nrows, "error": str(e)})
                continue
            r.update(dataset=name, total_rows=total, wall_s=round(time.time() - t0, 1))
            results.append(r)
            f = lambda k: (f"{r[k]['vcol_ms']}/{r[k]['pq_ms']}" if k in r else "-")
            print(f"{name:28s}{r['rows']:>8,}{r['cols']:>5} {r['vcol_bytes']:>10,} {r['pq_bytes']:>10,} {r['pq19_bytes']:>10,} "
                  f"{r['pq_over_vcol']:>6}x {r['pq19_over_vcol']:>5}x | {r['mean_abs_pearson']:>5} {r['low_card_redundancy']:>5} | "
                  f"{r['read_np_vcol_ms']}/{r['read_np_pq_ms']} | "
                  f"{r.get('proj_num_vcol_ms', '-')}/{r.get('proj_num_pq_ms', '-')} | {f('fetch_common')} | {f('fetch_rare')} | "
                  f"{f('fetch_and2')} | {r['vcol_write_ms']}/{r['pq_write_ms']} [{r['layout']}]", flush=True)
    if a.json:
        with open(a.json, "w") as fh:
            json.dump(results, fh, indent=1, default=str)


if __name__ == "__main__":
    main()
