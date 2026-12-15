"""Concurrency benchmark: the C engine (vcol datasets) against Parquet and Arrow IPC on real data, for 1, mid and all workers.

    python bench/concurrency.py run --datasets adult,tb_clf_num_Higgs,... --workers 1,3,6 --out bench/CONCURRENCY.md
    (internal) child-read / child-write: one measured run per process, so peak memory belongs to that run only

Per format x workers, one fresh process:
  storage  bytes on disk of the same table in each format (vcol: one segment; and after 24 concurrent segment writes)
  reads    closed loop, W concurrent clients: 400 selective queries (equality filters on real values, 3 projected columns, drawn Zipf-like
           from 60 distinct ones so repeats exist) + 24 full-column sums. Wall time, tasks/s, latency p50/p95, peak memory above the idle process.
           Every 5th distinct query is checked against a brute-force scan before timing.
  writes   24 batches written by W concurrent writers: vcol segments (optimistic and pessimistic commit), Parquet part files, Arrow IPC part
           files. Wall time, rows/s, bytes, lost-commit retries, peak memory. Rows and a column sum are read back and checked.
W also caps the threads each library uses (vcol: C worker pool of W; pyarrow cpu / io pools; Parquet and Arrow writers single-threaded per writer).
"""
import argparse
import json
import os
import random
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, ".."))
sys.path.insert(0, HERE)
S = os.environ.get("VCOL_BENCH_SCRATCH", "/root/.tmp/claude-0/s/285071286656/scratchpad")
BATCHES = 24
N_SELECTIVE, N_DISTINCT, N_SCANS = 400, 60, 24


def _status(key):
    with open("/proc/self/status") as f:
        for line in f:
            if line.startswith(key):
                return int(line.split()[1]) / 1024


def rss_mb():
    return _status("VmRSS")


def hwm_mb():
    return _status("VmHWM")


def reset_peak():
    try:
        with open("/proc/self/clear_refs", "w") as f:
            f.write("5")
    except OSError:
        pass


def dir_bytes(path):
    if os.path.isfile(path):
        return os.path.getsize(path)
    return sum(os.path.getsize(os.path.join(r, f)) for r, _, fs in os.walk(path) for f in fs)


def pct(xs, p):
    xs = sorted(xs)
    return xs[min(len(xs) - 1, int(p / 100 * len(xs)))]


def make_queries(data, seed=7):
    import numpy as np
    import datasets as ds
    rng = random.Random(seed)
    n = ds.n_rows(data)
    elig, numeric = [], []
    for k, v in data.items():
        a, m = ds.values(v)
        if m.any() or a.dtype.kind in "mM" or (a.dtype.kind == "f" and np.isnan(a).any()):
            continue
        if a.dtype.kind in "iuf":
            numeric.append(k)
        u = len(np.unique(a.astype(str) if a.dtype == object else a))
        if 2 <= u <= 20000:
            elig.append(k)
    names = list(data)
    queries, tries, cap = [], 0, max(1, n // 20)
    while len(queries) < N_DISTINCT and tries < 4000 and elig:
        tries += 1
        if tries == 2000 and not queries:
            cap = n // 2                                     # nothing selective exists (e.g. only a 2-class label): allow wide filters
        r = rng.randrange(n)
        where = {}
        for c in rng.sample(elig, min(len(elig), rng.choice([1, 1, 2]))):
            x = ds.values(data[c])[0][r]
            where[c] = x.item() if hasattr(x, "item") else x
        hits = len(ds.brute(data, where))
        if not 1 <= hits <= cap or any(q["where"] == where for q in queries):
            continue
        others = [c for c in names if c not in where]
        queries.append(dict(where=where, cols=rng.sample(others, min(3, len(others))) or names[:1], hits=hits))
    rng2 = random.Random(seed + 1)
    seq = [("q", i) for i in rng2.choices(range(len(queries)), weights=[1.0 / (i + 1) for i in range(len(queries))], k=N_SELECTIVE)]
    seq += [("s", rng2.choice(numeric)) for _ in range(N_SCANS)] if numeric else []
    rng2.shuffle(seq)
    return dict(queries=queries, sequence=seq, rows=n)


def prepare(name):
    import pyarrow as pa
    import pyarrow.ipc as ipc
    import pyarrow.parquet as pq
    import datasets as ds
    from vcol import engine as eng
    base = f"{S}/cb/{name}"
    if os.path.exists(f"{base}/queries.json"):
        return base
    os.makedirs(base, exist_ok=True)
    src = f"{S}/real/{name}/data.parquet"
    data, _ = ds.load(src, 10 ** 9)
    tbl = pq.read_table(src).select(list(data))
    print(f"  preparing {name}: {ds.n_rows(data):,} rows, {len(data)} columns", flush=True)
    pq.write_table(tbl, f"{base}/data.parquet", compression="zstd", compression_level=3)
    for tag, comp in (("zstd", "zstd"), ("raw", None)):
        with pa.OSFile(f"{base}/data.{tag}.arrow", "wb") as sink, ipc.new_file(sink, tbl.schema, options=ipc.IpcWriteOptions(compression=comp)) as w:
            w.write_table(tbl)
    vd = f"{base}/vcol"
    if os.path.exists(vd):
        import shutil
        shutil.rmtree(vd)
    eng.Dataset.create(vd).append(data, threads=0)
    q = make_queries(data)
    q["name"], q["source_mb"] = name, round(os.path.getsize(src) / 1e6, 2)
    with open(f"{base}/queries.json", "w") as f:
        json.dump(q, f)
    return base


def _closed_loop(tasks, W, run_one):
    lock, it, lat = threading.Lock(), iter(tasks), []

    def client():
        mine = []
        while True:
            with lock:
                t = next(it, None)
            if t is None:
                break
            t0 = time.perf_counter()
            run_one(t)
            mine.append(time.perf_counter() - t0)
        with lock:
            lat.extend(mine)
    t0 = time.perf_counter()
    ts = [threading.Thread(target=client) for _ in range(W)]
    [t.start() for t in ts]
    [t.join() for t in ts]
    return time.perf_counter() - t0, lat


def child_read(a):
    import numpy as np
    import pyarrow as pa
    W, fmt = a.workers, a.fmt
    with open(f"{a.dir}/queries.json") as f:
        Q = json.load(f)
    queries, seq = Q["queries"], Q["sequence"]
    pa.set_cpu_count(W)
    pa.set_io_thread_count(max(2, W))
    t0 = time.perf_counter()
    extra = lambda: {}                                                       # noqa: E731
    if fmt == "vcol":
        from vcol import engine as eng
        rd = eng.Dataset(f"{a.dir}/vcol").reader(workers=W, cache_mb=a.cache_mb)

        def query(q):                                  # text comes back as Arrow arrays, like the Parquet and Arrow results (no Python str objects)
            return len(next(iter(rd.select(q["cols"], q["where"], text="arrow").values())))

        def scan(c):
            return float(np.sum(rd.read([c])[c]))
        closer, extra = rd.close, rd.stats
    elif fmt == "parquet":
        import pyarrow.compute as pc
        import pyarrow.dataset as pds
        dset = pds.dataset(f"{a.dir}/data.parquet", format="parquet")

        def query(q):
            expr = None
            for c, v in q["where"].items():
                e = (pds.field(c) == v) if v is not None else pds.field(c).is_null()
                expr = e if expr is None else expr & e
            return dset.to_table(columns=q["cols"], filter=expr).num_rows

        def scan(c):
            return pc.sum(dset.to_table(columns=[c])[c]).as_py()
        closer = lambda: None                                                # noqa: E731
    else:
        import pyarrow.compute as pc
        import pyarrow.ipc as ipc
        path = f"{a.dir}/data.{'raw' if fmt == 'arrow-raw' else 'zstd'}.arrow"
        tbl = ipc.open_file(pa.memory_map(path) if fmt == "arrow-raw" else path).read_all()

        def query(q):
            mask = None
            for c, v in q["where"].items():
                m = pc.equal(tbl[c], v) if v is not None else pc.is_null(tbl[c])
                mask = m if mask is None else pc.and_(mask, m)
            return tbl.select(q["cols"]).filter(mask).num_rows

        def scan(c):
            return pc.sum(tbl[c]).as_py()
        closer = lambda: None                                                # noqa: E731
    setup = time.perf_counter() - t0
    ok = all(query(queries[i]) == queries[i]["hits"] for i in range(0, len(queries), 5))      # untimed correctness pass
    if fmt == "vcol":
        rd.clear_cache()
    import gc
    gc.collect()
    base = rss_mb()
    reset_peak()
    wall, lat = _closed_loop(seq, W, lambda t: query(queries[t[1]]) if t[0] == "q" else scan(t[1]))
    peak = hwm_mb()
    print(json.dumps(dict(fmt=fmt, workers=W, ok=ok, tasks=len(seq), wall_s=round(wall, 4), qps=round(len(seq) / wall, 1), p50_ms=round(pct(lat, 50) * 1000, 2),
                          p95_ms=round(pct(lat, 95) * 1000, 2), peak_mem_mb=round(max(0.0, peak - base), 1), idle_rss_mb=round(base, 1), setup_s=round(setup, 3),
                          cache=extra() if fmt == "vcol" else {})))
    closer()


def child_write(a):
    import numpy as np
    import pyarrow as pa
    import pyarrow.ipc as ipc
    import pyarrow.parquet as pq
    import shutil
    import datasets as ds
    W, fmt = a.workers, a.fmt
    pa.set_cpu_count(1)
    src = f"{S}/real/{a.name}/data.parquet"
    out = f"{S}/cb/{a.name}/w-{fmt}-{W}"
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    data, _ = ds.load(src, 10 ** 9)
    n = ds.n_rows(data)
    cuts = [n * i // BATCHES for i in range(BATCHES + 1)]
    first = next(k for k, v in data.items() if ds.values(v)[0].dtype.kind in "iuf")
    if fmt.startswith("vcol"):
        from vcol import engine as eng
        batches = [{k: v[cuts[i]:cuts[i + 1]] for k, v in data.items()} for i in range(BATCHES)]
        d = eng.Dataset.create(out)
        mode = "pessimistic" if fmt == "vcol-pessimistic" else "optimistic"
        work = lambda b: d.append(b, mode=mode, threads=1)                    # noqa: E731
    else:
        tbl = pq.read_table(src).select(list(data))
        batches = [(i, tbl.slice(cuts[i], cuts[i + 1] - cuts[i])) for i in range(BATCHES)]

        def work(b):
            i, t = b
            if fmt == "parquet":
                pq.write_table(t, f"{out}/part-{i:03d}.parquet", compression="zstd", compression_level=3)
            else:
                with pa.OSFile(f"{out}/part-{i:03d}.arrow", "wb") as sink, ipc.new_file(sink, t.schema, options=ipc.IpcWriteOptions(compression="zstd" if fmt == "arrow-zstd" else None)) as w:
                    w.write_table(t)
            return {"retries": 0}
    import gc
    gc.collect()
    base = rss_mb()
    reset_peak()
    t0 = time.perf_counter()
    with ThreadPoolExecutor(W) as pool:
        res = list(pool.map(work, batches))
    wall = time.perf_counter() - t0
    peak = hwm_mb()
    r = dict(name=a.name, fmt=fmt, workers=W, rows=n, wall_s=round(wall, 3), rows_per_s=int(n / wall), mb=round(dir_bytes(out) / 1e6, 2),
             retries=sum(x.get("retries", 0) for x in res), peak_mem_mb=round(max(0.0, peak - base), 1))
    import glob
    if fmt.startswith("vcol"):
        with d.reader(workers=1, cache_mb=0) as rd:
            got = rd.read([first])[first]
            want = np.asarray(ds.values(data[first])[0], dtype="f8")
            ok = rd.nrows == n and len(rd.files) == BATCHES and abs(float(np.sum(got.astype("f8"))) - float(np.sum(want))) <= 1e-6 * max(1.0, abs(float(np.sum(want))))
    elif fmt == "parquet":
        ok = sum(pq.read_metadata(p).num_rows for p in glob.glob(f"{out}/*.parquet")) == n
    else:
        ok = sum(ipc.open_file(p).read_all().num_rows for p in glob.glob(f"{out}/*.arrow")) == n
    r["ok"] = bool(ok)
    print(json.dumps(r))
    shutil.rmtree(out, ignore_errors=True)


def run_child(args, timeout=1800):
    p = subprocess.run([sys.executable, "-W", "ignore", os.path.abspath(__file__)] + args, capture_output=True, text=True, timeout=timeout)
    if p.returncode != 0:
        return dict(error=(p.stderr or p.stdout)[-400:])
    return json.loads(p.stdout.strip().splitlines()[-1])


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run")
    r.add_argument("--datasets", required=True)
    r.add_argument("--write-datasets")
    r.add_argument("--workers", default="1,3,6")
    r.add_argument("--skip-write", action="store_true")
    r.add_argument("--skip-read", action="store_true", help="keep the read results of --json and only redo the writes")
    r.add_argument("--write-repeat", type=int, default=1, help="run every write configuration this many times and keep the fastest (the machine is shared)")
    r.add_argument("--out", default=os.path.join(HERE, "CONCURRENCY.md"))
    r.add_argument("--json", default=os.path.join(HERE, "concurrency_results.json"))
    for c in ("child-read", "child-write"):
        p = sub.add_parser(c)
        p.add_argument("--fmt", required=True)
        p.add_argument("--workers", type=int, required=True)
        p.add_argument("--dir")
        p.add_argument("--name")
        p.add_argument("--cache-mb", type=float, default=0)
    a = ap.parse_args()
    if a.cmd == "child-read":
        return child_read(a)
    if a.cmd == "child-write":
        return child_write(a)
    names, wset = a.datasets.split(","), [int(x) for x in a.workers.split(",")]
    R = dict(machine=dict(cpus=os.cpu_count(), workers=wset), storage={}, read={}, write={})
    if a.skip_read:
        R = json.load(open(a.json))
        R["write"] = {}
        names = []
        R["write_repeat"] = a.write_repeat
    read_fmts = [("vcol", "vcol C engine, no cache", 0), ("vcol", "vcol C engine, 512 MB heap", 512), ("parquet", "parquet zstd", 0),
                 ("arrow-zstd", "arrow IPC zstd (loaded)", 0), ("arrow-raw", "arrow IPC raw (mmap)", 0)]
    for name in names:
        base = prepare(name)
        with open(f"{base}/queries.json") as f:
            Q = json.load(f)
        R["storage"][name] = dict(rows=Q["rows"], source_parquet_mb=Q["source_mb"], parquet_zstd_mb=round(dir_bytes(f"{base}/data.parquet") / 1e6, 2),
                                  arrow_zstd_mb=round(dir_bytes(f"{base}/data.zstd.arrow") / 1e6, 2), arrow_raw_mb=round(dir_bytes(f"{base}/data.raw.arrow") / 1e6, 2),
                                  vcol_mb=round(dir_bytes(f"{base}/vcol") / 1e6, 2))
        R["read"][name] = []
        for fmt, label, cache in read_fmts:
            for W in wset:
                res = run_child(["child-read", "--fmt", fmt, "--workers", str(W), "--dir", base, "--cache-mb", str(cache)])
                res["label"] = label
                R["read"][name].append(res)
                print(f"  read  {name:30s} {label:26s} W={W}: " + (f"{res['qps']:8.1f} t/s  p50 {res['p50_ms']:8.2f} ms  p95 {res['p95_ms']:8.2f}  mem {res['peak_mem_mb']:7.1f} MB  ok={res['ok']}" if "qps" in res else res["error"]), flush=True)
    if not a.skip_write:
        wfmts = [("vcol-optimistic", "vcol optimistic commit"), ("vcol-pessimistic", "vcol pessimistic commit"), ("parquet", "parquet part files"),
                 ("arrow-zstd", "arrow IPC zstd parts"), ("arrow-raw", "arrow IPC raw parts")]
        for name in (a.write_datasets.split(",") if a.write_datasets else names):
            R["write"][name] = []
            for fmt, label in wfmts:
                for W in wset:
                    runs = [run_child(["child-write", "--fmt", fmt, "--workers", str(W), "--name", name]) for _ in range(max(1, a.write_repeat))]
                    good = [x for x in runs if "wall_s" in x]
                    res = min(good, key=lambda x: x["wall_s"]) if good else runs[-1]
                    res["label"] = label
                    R["write"][name].append(res)
                    print(f"  write {name:30s} {label:24s} W={W}: " + (f"{res['wall_s']:8.2f} s {res['rows_per_s']:>10,} rows/s {res['mb']:8.2f} MB retries {res['retries']} mem {res['peak_mem_mb']:7.1f} MB ok={res['ok']}" if "wall_s" in res else res["error"]), flush=True)
    with open(a.json, "w") as f:
        json.dump(R, f, indent=1)
    with open(a.out, "w") as f:
        f.write(render(R))
    print("wrote", a.out)


def render(R):
    L = ["# Concurrency benchmark", "", f"Machine: {R['machine']['cpus']} CPUs; workers {R['machine']['workers']} (one, mid, all). Generated by `bench/concurrency.py`.", "",
         "## Storage (MB on disk, same table)", "", "| dataset | rows | source parquet | parquet zstd | arrow zstd | arrow raw | vcol (1 segment) |", "|---|---:|---:|---:|---:|---:|---:|"]
    for n, s in R["storage"].items():
        L.append(f"| {n} | {s['rows']:,} | {s['source_parquet_mb']} | {s['parquet_zstd_mb']} | {s['arrow_zstd_mb']} | {s['arrow_raw_mb']} | **{s['vcol_mb']}** |")
    L += ["", "## Reads: 400 selective queries + 24 column sums, W concurrent clients", "",
          "t/s = tasks per second (higher is better); p50 / p95 = per-task latency in ms; mem = peak memory above the idle process in MB (mapped pages count).", ""]
    for n, rows in R["read"].items():
        L += [f"### {n}", "", "| format | W | t/s | p50 ms | p95 ms | peak mem MB | setup s | heap hit rate | checked |", "|---|--:|--:|--:|--:|--:|--:|--:|:-:|"]
        for r in rows:
            if "qps" not in r:
                L.append(f"| {r['label']} | - | error | | | | | | |")
                continue
            L.append(f"| {r['label']} | {r['workers']} | {r['qps']} | {r['p50_ms']} | {r['p95_ms']} | {r['peak_mem_mb']} | {r['setup_s']} | {r.get('cache', {}).get('hit_rate', '')} | {'yes' if r['ok'] else 'NO'} |")
        L.append("")
    if R["write"]:
        L += ["## Writes: 24 batches by W concurrent writers", "", "vcol writes one segment per batch; retries = lost optimistic commits. Parquet / Arrow write one part file per batch." + (f" Fastest of {R['write_repeat']} runs per row (the machine is shared with other jobs)." if R.get("write_repeat", 1) > 1 else ""), ""]
        for n, rows in R["write"].items():
            L += [f"### {n}", "", "| format | W | seconds | rows/s | MB | retries | peak mem MB | checked |", "|---|--:|--:|--:|--:|--:|--:|:-:|"]
            for r in rows:
                if "wall_s" not in r:
                    L.append(f"| {r['label']} | - | error | | | | | |")
                    continue
                L.append(f"| {r['label']} | {r['workers']} | {r['wall_s']} | {r['rows_per_s']:,} | {r['mb']} | {r['retries']} | {r['peak_mem_mb']} | {'yes' if r['ok'] else 'NO'} |")
            L.append("")
    return "\n".join(L) + "\n"


if __name__ == "__main__":
    main()
