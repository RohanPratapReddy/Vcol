"""
VCL9 scoreboard: size, write, read, projection, fetch and corruption detection against Parquet and Arrow IPC.

    python -I bench/scoreboard.py --dir DATA_DIR [--rows 1000000] [--only a,b] [--flips 60] [--json out.json] [--md out.md]

DATA_DIR holds one sub-directory per dataset with a data.parquet inside (untrusted files: only opened with pyarrow,
in a child process, under python -I). Every case runs in its own subprocess with a timeout. Files go in --work
(default: next to the output, never /tmp). All timings are best of N, cold open every time (file open + query).

Per dataset and format:
  MB, write_s            file size and write time
  read_all_ms            whole table to numpy / object arrays
  read_col_ms            one column
  fetch_*_ms             row ids for equality on a common value, the rarest value and a 2-column AND
  select_*_ms            the same rows, 3 other columns
Lossless round trip is checked for vcol (every column, nulls, -0.0, NaN) before anything is timed, and every fetch answer is
compared with a brute-force scan. Corruption: --flips random single-bit flips in a 100k-row copy of each format; a flip is
"detected" when the read raises, "silent" when the read succeeds with different data, "harmless" when the data is identical.
"""
import argparse
import json
import os
import random
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, ".."))
sys.path.insert(0, HERE)

FORMATS = ["vcol9", "vcol9_small", "vcol9_fast", "parquet_zstd", "parquet_zstd_rg64k", "arrow_ipc_zstd", "arrow_ipc_raw"]


def same_column(a, b):
    import numpy as np
    a, b = (np.ma.getdata(a), np.ma.getmask(a)), (np.ma.getdata(b), np.ma.getmask(b))
    def nulls(x):
        m = np.ma.getmaskarray(x[0]) if x[1] is np.ma.nomask else x[1]
        if x[0].dtype.kind == "O":                         # text nulls come back as None in an object array
            m = m | np.array([v is None for v in x[0]], dtype=bool)
        return m
    ma, mb = nulls(a), nulls(b)
    if not np.array_equal(ma, mb):
        return False
    da, db = np.asarray(a[0]), np.asarray(b[0])
    ok = ~ma
    if da.dtype.kind == "f" or db.dtype.kind == "f":
        da, db = da.astype(np.float64), db.astype(np.float64)
        return bool(np.array_equal(da[ok].view(np.uint64), db[ok].view(np.uint64)) or
                    (np.array_equal(da[ok], db[ok], equal_nan=True) and np.array_equal(np.signbit(da[ok]), np.signbit(db[ok]))))
    if da.dtype.kind == "O" or db.dtype.kind == "O":
        return da[ok].tolist() == db[ok].tolist()
    return bool(np.array_equal(da[ok], db[ok]))


def case(a):
    import numpy as np
    import pyarrow as pa
    import pyarrow.compute as pc
    import pyarrow.ipc as ipc
    import pyarrow.parquet as pq
    import datasets as ds
    from vcol import table as vt
    data, skipped = ds.load(f"{a.dir}/{a.name}/data.parquet", a.rows)
    n, names = ds.n_rows(data), list(data)
    T = f"{a.work}/{a.name}"
    os.makedirs(T, exist_ok=True)
    tbl = pa.table({k: (pa.array(v) if not isinstance(v, np.ma.MaskedArray) else pa.array(np.ma.getdata(v), mask=np.ma.getmaskarray(v))) for k, v in data.items()})
    picks = ds.pick_fetches(data)
    used = {c for p in picks.values() for c in p}
    sel = [c for c in names if c not in used][:3] or names[:3]
    c0 = names[0]
    res = {"dataset": a.name, "rows": n, "cols": len(names), "skipped": skipped, "describe": ds.describe(data) if n * len(names) < 3e7 else {},
           "hits": {k: int(len(ds.brute(data, p))) for k, p in picks.items()}, "fmt": {}}
    res["describe"].pop("distinct", None)

    def timed(fn):
        s = time.perf_counter()
        fn()
        return round(time.perf_counter() - s, 3)
    wr = {
        "vcol9": (f"{T}/d.vcol", lambda p: vt.write_table(data, p, allow=("bss", "delta"))),
        "vcol9_small": (f"{T}/s.vcol", lambda p: vt.write_table(data, p, final_level=19)),
        "vcol9_fast": (f"{T}/z.vcol", lambda p: vt.write_table(data, p, profile="zero")),
        "parquet_zstd": (f"{T}/q.parquet", lambda p: pq.write_table(tbl, p, compression="zstd")),
        "parquet_zstd_rg64k": (f"{T}/q64.parquet", lambda p: pq.write_table(tbl, p, compression="zstd", row_group_size=65536)),
        "arrow_ipc_zstd": (f"{T}/a.arrow", lambda p: write_ipc(tbl, p, "zstd")),
        "arrow_ipc_raw": (f"{T}/r.arrow", lambda p: write_ipc(tbl, p, None)),
    }

    def eq(t, preds):
        m = None
        for k, v in preds.items():
            x = pc.fill_null(pc.equal(t[k], v), False)
            m = x if m is None else pc.and_(m, x)
        return m

    def cols(t):
        return {c: t[c].to_numpy(zero_copy_only=False) for c in t.column_names}

    def ops(fmt, path):
        if fmt.startswith("vcol9"):
            def full():
                with vt.Table(path, backend="c") as t:
                    return t.read_all()

            def col():
                with vt.Table(path, backend="c") as t:
                    return t.column(c0)

            def fetch(p):
                with vt.Table(path, backend="c") as t:
                    return t.fetch(p)

            def select(p):
                with vt.Table(path, backend="c") as t:
                    r = t.fetch(p)
                    return {c: t.take(c, r) for c in sel}
            return full, col, fetch, select
        if fmt.startswith("parquet"):
            return (lambda: cols(pq.read_table(path)), lambda: pq.read_table(path, columns=[c0])[c0].to_numpy(zero_copy_only=False),
                    lambda p: np.flatnonzero(eq(pq.read_table(path, columns=list(p)), p).to_numpy(zero_copy_only=False)),
                    lambda p: cols(pq.read_table(path, columns=sel, filters=[(k, "==", v) for k, v in p.items()])))

        def op():
            return ipc.open_file(pa.memory_map(path)).read_all()
        return (lambda: cols(op()), lambda: op()[c0].to_numpy(zero_copy_only=False),
                lambda p: np.flatnonzero(eq(op(), p).to_numpy(zero_copy_only=False)),
                lambda p: cols(op().select(sel).filter(eq(op(), p))))

    for fmt in FORMATS:
        path, fn = wr[fmt]
        row = {"write_s": timed(lambda: fn(path))}
        row["MB"] = round(os.path.getsize(path) / 1e6, 3)
        full, col, fetch, select = ops(fmt, path)
        out, row["read_all_ms"] = ds.best(full, 3)
        if fmt == "vcol9":
            bad = [k for k in names if not same_column(out[k], data[k] if not isinstance(data[k], list) else np.ma.masked_array(
                np.array(["" if x is None else x for x in data[k]], dtype=object), mask=[x is None for x in data[k]]))]
            res["lossless"] = not bad
            if bad:
                res["lossy_columns"] = bad
        del out
        row["read_col_ms"] = ds.best(col, 5)[1]
        for kind, p in picks.items():
            exp = ds.brute(data, p)
            g, row[f"fetch_{kind}_ms"] = ds.best(lambda: fetch(p), 5)
            if not np.array_equal(np.asarray(g), exp):
                row.setdefault("wrong_fetch", []).append(kind)
            _, row[f"select_{kind}_ms"] = ds.best(lambda: select(p), 5)
        res["fmt"][fmt] = row
        if fmt in ("vcol9_small", "vcol9_fast", "parquet_zstd_rg64k"):
            os.remove(path)
    # corruption: 100k-row copy of each of three formats
    if a.flips:
        res["corruption"] = corruption(data, tbl, T, a.flips)
    shutil.rmtree(T, ignore_errors=True)
    print(json.dumps(res, default=str))


def write_ipc(tbl, p, comp):
    import pyarrow.ipc as ipc
    with ipc.new_file(p, tbl.schema, options=ipc.IpcWriteOptions(compression=comp)) as w:
        w.write_table(tbl)


def corruption(data, tbl, T, flips):
    import numpy as np
    import pyarrow.ipc as ipc
    import pyarrow.parquet as pq
    from vcol import table as vt
    k = min(100_000, tbl.num_rows)
    sub = {c: (v[:k] if not isinstance(v, list) else v[:k]) for c, v in data.items()}
    st = tbl.slice(0, k)
    paths = {"vcol9": f"{T}/c.vcol", "parquet_zstd": f"{T}/c.parquet", "arrow_ipc_zstd": f"{T}/c.arrow", "arrow_ipc_raw": f"{T}/c2.arrow"}
    vt.write_table(sub, paths["vcol9"], allow=("bss", "delta"))
    pq.write_table(st, paths["parquet_zstd"], compression="zstd")
    write_ipc(st, paths["arrow_ipc_zstd"], "zstd")
    write_ipc(st, paths["arrow_ipc_raw"], None)

    def read(fmt, p):
        if fmt == "vcol9":
            with vt.Table(p, backend="python") as t:
                t.verify()
                return t.read_all()
        if fmt == "parquet_zstd":
            return pq.read_table(p)
        return ipc.open_file(p).read_all()

    def equal(fmt, got):
        if fmt == "vcol9":
            return all(same_column(got[c], sub[c] if not isinstance(sub[c], list) else np.ma.masked_array(
                np.array(["" if x is None else x for x in sub[c]], dtype=object), mask=[x is None for x in sub[c]])) for c in sub)
        return got.equals(st)
    rnd = random.Random(7)
    out = {}
    for fmt, p in paths.items():
        size = os.path.getsize(p)
        raw = open(p, "rb").read()
        r = {"detected": 0, "silent": 0, "harmless": 0}
        for _ in range(flips):
            pos, bit = rnd.randrange(size), rnd.randrange(8)
            b = bytearray(raw)
            b[pos] ^= 1 << bit
            bad = p + ".bad"
            open(bad, "wb").write(b)
            try:
                got = read(fmt, bad)
                r["harmless" if equal(fmt, got) else "silent"] += 1
            except BaseException:
                r["detected"] += 1
            os.remove(bad)
        out[fmt] = r
    return out


def run_all(a):
    names = [d for d in sorted(os.listdir(a.dir)) if os.path.exists(f"{a.dir}/{d}/data.parquet")]
    if a.only:
        names = [d for d in names if d in a.only.split(",")]
    results = []
    for name in names:
        cmd = [sys.executable, "-I", __file__, "--child", "--dir", a.dir, "--name", name, "--rows", str(a.rows), "--work", a.work, "--flips", str(a.flips)]
        t = time.time()
        try:
            p = subprocess.run(cmd, capture_output=True, text=True, timeout=a.timeout)
            r = json.loads(p.stdout.strip().split("\n")[-1]) if p.returncode == 0 else {"dataset": name, "error": p.stderr.strip().split("\n")[-1][:300]}
        except subprocess.TimeoutExpired:
            r = {"dataset": name, "error": "timeout"}
        except Exception as e:
            r = {"dataset": name, "error": str(e)[:300]}
        r["wall_s"] = round(time.time() - t, 1)
        results.append(r)
        print(name, "ERROR " + r["error"] if "error" in r else f"ok {r['wall_s']}s", flush=True)
        if a.json:
            json.dump(results, open(a.json, "w"), indent=1)
    return results


def scoreboard(results):
    ok = [r for r in results if "error" not in r]
    lines = [f"{len(ok)} of {len(results)} datasets ran" + (f"; failed: {', '.join(r['dataset'] for r in results if 'error' in r)}" if len(ok) < len(results) else ""), ""]
    lines.append("| dataset | rows | cols | vcol9 MB | parquet MB | arrow zstd MB | vcol9 write s | parquet write s | read all ms (v/p/a) | 1 col ms (v/p/a) | fetch common ms (v/p/a) | fetch rare ms (v/p/a) |")
    lines.append("|---|---|---|---|---|---|---|---|---|---|---|---|")
    wins = {"size": 0, "read_all": 0, "read_col": 0, "fetch": 0}
    tot = {"size": 0, "read_all": 0, "read_col": 0, "fetch": 0}

    def trio(r, key):
        f = r["fmt"]
        return "/".join(f"{f[x].get(key, float('nan')):g}" for x in ("vcol9", "parquet_zstd", "arrow_ipc_zstd"))
    for r in ok:
        f = r["fmt"]
        v, p, ar = f["vcol9"], f["parquet_zstd"], f["arrow_ipc_zstd"]
        lines.append(f"| {r['dataset']} | {r['rows']:,} | {r['cols']} | {v['MB']} | {p['MB']} | {ar['MB']} | {v['write_s']} | {p['write_s']} | {trio(r, 'read_all_ms')} | "
                     f"{trio(r, 'read_col_ms')} | {trio(r, 'fetch_common_ms')} | {trio(r, 'fetch_rare_ms')} |")
        best_other = lambda key: min(f[x][key] for x in ("parquet_zstd", "parquet_zstd_rg64k", "arrow_ipc_zstd") if key in f[x])  # noqa: E731
        for name, key in (("size", "MB"), ("read_all", "read_all_ms"), ("read_col", "read_col_ms")):
            tot[name] += 1
            wins[name] += v[key] <= best_other(key)
        for kind in ("fetch_common_ms", "fetch_rare_ms", "fetch_and2_ms"):
            if kind in v:
                tot["fetch"] += 1
                wins["fetch"] += v[kind] <= best_other(kind)
    lines += ["", "vcol9 (default profile) against the best of Parquet zstd / Parquet zstd 64k row groups / Arrow IPC zstd, per measurement:", ""]
    for k in wins:
        lines.append(f"- {k}: vcol9 is best or tied in {wins[k]} of {tot[k]}")
    lossy = [r["dataset"] for r in ok if not r.get("lossless", True)]
    wrong = [r["dataset"] for r in ok for fm, x in r["fmt"].items() if x.get("wrong_fetch")]
    lines.append(f"- lossless round trip: {len(ok) - len(lossy)} of {len(ok)}" + (f" (lossy: {', '.join(lossy)})" if lossy else ""))
    lines.append(f"- fetch answers equal to a brute-force scan: {'all' if not wrong else 'NOT ALL: ' + ', '.join(wrong)}")
    c = {}
    for r in ok:
        for fm, x in r.get("corruption", {}).items():
            t = c.setdefault(fm, {"detected": 0, "silent": 0, "harmless": 0})
            for k in t:
                t[k] += x[k]
    if c:
        lines += ["", "single-bit corruption (all datasets together):", "", "| format | detected | silent wrong data | harmless |", "|---|---|---|---|"]
        for fm, t in c.items():
            lines.append(f"| {fm} | {t['detected']} | {t['silent']} | {t['harmless']} |")
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dir", required=True)
    ap.add_argument("--rows", type=int, default=1_000_000)
    ap.add_argument("--only")
    ap.add_argument("--flips", type=int, default=60)
    ap.add_argument("--timeout", type=int, default=1800)
    ap.add_argument("--work", default=None)
    ap.add_argument("--json")
    ap.add_argument("--md")
    ap.add_argument("--child", action="store_true")
    ap.add_argument("--name")
    a = ap.parse_args()
    a.work = a.work or os.path.join(os.path.dirname(os.path.abspath(a.json or a.md or "scoreboard")), "scoreboard_work")
    os.makedirs(a.work, exist_ok=True)
    if a.child:
        case(a)
        return
    res = run_all(a)
    md = scoreboard(res)
    print("\n" + md)
    if a.md:
        open(a.md, "w").write(md + "\n")
    shutil.rmtree(a.work, ignore_errors=True)


if __name__ == "__main__":
    main()
