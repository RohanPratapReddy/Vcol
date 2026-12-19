"""vcol: inspect, verify and dump VCL9 files.

    vcol [--untrusted] [--limit-mb N] COMMAND ...     (for a file from an unknown source: 256 MiB cap per decoded column and no memory mapping; see vcol.safety)

    vcol inspect FILE [--json]
    vcol verify  FILE [--python]
    vcol dump    FILE [--columns a,b] [--where col=value ...] [--format csv|jsonl] [--limit N] [--row-id]
    vcol convert SRC DST [--skip-unsupported] [--level N] [--profile default|zero|small] [--raw-text] [--cluster-by COL] [--columns a,b] [--force]
    vcol append  FILE SRC [--skip-unsupported] [--level N]    (adds the rows of SRC to FILE; FILE is rewritten atomically)
    vcol repair FILE [--fix] [--backup P]   (after an interrupted append: reports, and with --fix cuts the file back to its last good end; readers never repair)
    vcol advise FILE                (segments, column groups, and whether a compact is due; changes nothing)
    vcol keygen PRIVATE PUBLIC [--password-env VAR]     (a new Ed25519 key pair; prints the public key's fingerprint)
    vcol sign FILE --key PRIVATE [-o SIG] [--password-env VAR]     (writes FILE.sig: a signature over the whole file; see vcol.sign)
    vcol check-sig FILE --pubkey PUBLIC [--sig SIG]      (exit status 0 only if the file is exactly what was signed with that key)
    vcol compact FILE [--level N]   (re-encodes FILE at a higher zstd level, default 19; verified, replaces FILE only if smaller)
                 (formats from the extensions: .vcol .parquet .arrow .csv .jsonl .xlsx; one side must be .vcol; needs pyarrow)

`--where col=null` matches nulls. Rows come out in their original order. Exit status: 0 ok, 1 invalid file, 2 usage error.
"""
import argparse
import csv
import json
import os
import sys

import numpy as np

from . import core
from . import table as vt

KIND = {0: "plain", 1: "text", 2: "datetime", 3: "scaled-float", 4: "bool", 5: "row-permutation"}


def encoding_name(P):
    if not P.l0 and P.pack == core.P_CONST:
        return "constant"
    pack = {0: "plain", 4: "delta", 5: "bit-packed", 6: "delta+bit-packed", 7: "sparse"}[P.pack]
    return ("dictionary+" if P.isdict else "") + pack + ("+byte-split" if P.bss else "")


def inspect(path, as_json):
    from . import container
    if container.is_container(path):                                  # a container (SPEC section 15): its groups and segments, then every column
        r = container.advise(path)
        with vt.Table(path) as t:
            info = dict(format="VCL9 container", file_bytes=r["bytes"], rows=r["rows"], columns=len(t.names), segments=r["segments"], groups=r["groups"],
                        generation=t.generation, per_group=[dict(g, columns=list(t.group_names[g["group"]])) for g in r["per_group"]], findings=r["findings"])
        if as_json:
            print(json.dumps(info, indent=1))
            return
        print(f"VCL9 container  {info['file_bytes']:,} bytes  {info['rows']:,} rows  {info['columns']} columns  {info['segments']} segments in {info['groups']} column groups  generation {info['generation']}")
        for g in info["per_group"]:
            print(f"  group {g['group']}: {g['segments']} segments, {g['rows']:,} rows, {g['bytes']:,} bytes: {', '.join(g['columns'])}")
        for f in info["findings"]:
            print("  " + f)
        return
    with core.Reader(path) as r, vt.Table(path, backend="python") as t:
        cols = []
        for i, name in enumerate(r.names):
            P, e = r.parts[i], r.ext.get(i)
            size = (int(P.l0.starts[-1]) if P.l0 else 0) + (int(P.d.starts[-1]) if P.d else 0)
            cols.append(dict(name=name.replace("\x00", "\\0"), dtype=P.dtype.str.lstrip("<|="), kind=KIND[e["kind"]] if e else "plain",
                             encoding=encoding_name(P), blocks=P.l0.nb if P.l0 else 0, dictionary=P.dn, stored_bytes=size,
                             zone_maps=P.l0 is not None and P.l0.nb > 1, nullable=bool(e and e["valid"] != core.NO_COL)))
        used = getattr(r, "_used", None)
        rows = ["NULL", "NaN", "+Inf", "-Inf", "Zero", "None", "NIL", "Undefined", "NA", "NaT", "One", "-One"]
        info = dict(format="VCL9", file_bytes=os.path.getsize(path), rows=r.nrows, columns=len([c for c in cols if not c["name"].startswith("\\0")]),
                    row_permutation=t.perm_col is not None, special_values=[rows[i] for i in range(12) if used and used >> i & 1] if used is not None else None,
                    virtual=[dict(name=n, op=o, source=sc, step=pm) for n, o, sc, pm in t.transforms], data=cols)
    if as_json:
        print(json.dumps(info, indent=1))
        return
    print(f"VCL9  {info['file_bytes']:,} bytes  {info['rows']:,} rows  {info['columns']} columns" + ("  (row-permuted)" if info["row_permutation"] else ""))
    if info["special_values"] is not None:
        print("  special values in use: " + (", ".join(info["special_values"]) or "none"))
    for v in info["virtual"]:
        print(f"  virtual column {v['name']}: op {v['op']} of {v['source']}" + (f" (step {v['step']})" if v["step"] else ""))
    w = max(len(c["name"]) for c in cols)
    for c in cols:
        flags = ("nullable " if c["nullable"] else "") + ("zones" if c["zone_maps"] else "")
        print(f"  {c['name']:<{w}}  {c['dtype']:<4} {c['kind']:<15} {c['encoding']:<28} blocks={c['blocks']:<5} dict={c['dictionary']:<8} {c['stored_bytes']:>12,} B  {flags}")


def typed(t, name, text):
    i, e = t._rec(name)
    if text == "null":
        return None
    kind, dt = e["kind"], t.r.parts[i].dtype
    if kind == vt.K_TEXT:
        return text
    if kind == vt.K_BOOL:
        if text.lower() in ("true", "1"):
            return True
        if text.lower() in ("false", "0"):
            return False
        raise ValueError(f"{name}: expected true/false")
    if kind == vt.K_DATETIME:
        return np.datetime64(text)
    if kind == vt.K_SCALED or dt.kind == "f":
        return float(text)
    return int(text)


def cell(v):
    if v is None or v is np.ma.masked:
        return None
    if isinstance(v, np.datetime64):
        return None if np.isnat(v) else str(v)
    if isinstance(v, (np.bool_, bool)):
        return bool(v)
    if isinstance(v, np.integer):
        return int(v)
    if isinstance(v, np.floating):
        return float(v)
    return v


def dump(path, columns, where, fmt, limit, row_id, out):
    with vt.Table(path) as t:
        names = columns or t.names
        for n in names:
            if n not in t.names:
                raise ValueError(f"no such column: {n}")
        preds = {}
        for w in where:
            if "=" not in w:
                raise ValueError(f"--where expects col=value, got {w!r}")
            k, v = w.split("=", 1)
            if k not in t.names:
                raise ValueError(f"no such column: {k}")
            preds[k] = typed(t, k, v)
        rows = t.fetch(preds) if preds else None
        total = len(rows) if rows is not None else t.nrows
        if limit is not None:
            total = min(total, limit)
        wr = csv.writer(out, lineterminator="\n") if fmt == "csv" else None
        head = (["_row"] if row_id else []) + names
        if wr:
            wr.writerow(head)
        for s in range(0, total, 65536):
            ids = rows[s:min(s + 65536, total)] if rows is not None else np.arange(s, min(s + 65536, total), dtype=np.int64)
            cols = {n: t.take(n, ids) for n in names}
            for j, rid in enumerate(ids):
                vals = [cell(cols[n][j]) for n in names]
                if wr:
                    wr.writerow([("" if v is None else v) for v in ([int(rid)] if row_id else []) + vals])
                else:
                    rec = ({"_row": int(rid)} if row_id else {})
                    rec.update(dict(zip(names, vals)))
                    out.write(json.dumps(rec, ensure_ascii=False) + "\n")
    return total


def main(argv=None):
    ap = argparse.ArgumentParser(prog="vcol", description="Inspect, verify and dump VCL9 files.")
    ap.add_argument("--untrusted", action="store_true", help="the file comes from an unknown source: 256 MiB cap per decoded column and no memory mapping")
    ap.add_argument("--limit-mb", type=int, metavar="N", help="cap on any single decoded column, in MiB (default 4096)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    a = sub.add_parser("inspect")
    a.add_argument("file")
    a.add_argument("--json", action="store_true")
    v = sub.add_parser("verify")
    v.add_argument("file")
    v.add_argument("--python", action="store_true", help="use the reference Python reader instead of the C reader")
    d = sub.add_parser("dump")
    d.add_argument("file")
    d.add_argument("--columns")
    d.add_argument("--where", action="append", default=[])
    d.add_argument("--format", choices=["csv", "jsonl"], default="csv")
    d.add_argument("--limit", type=int)
    d.add_argument("--row-id", action="store_true")
    ap_ = sub.add_parser("append")
    ap_.add_argument("file")
    ap_.add_argument("src")
    ap_.add_argument("--skip-unsupported", action="store_true")
    ap_.add_argument("--level", type=int)
    rp = sub.add_parser("repair")
    rp.add_argument("file")
    rp.add_argument("--fix", action="store_true", help="apply the repair (without it nothing is changed)")
    rp.add_argument("--backup", help="copy the original here before changing it")
    ad = sub.add_parser("advise")
    ad.add_argument("file")
    k = sub.add_parser("compact")
    k.add_argument("file")
    k.add_argument("--level", type=int, default=19)
    kg = sub.add_parser("keygen")
    kg.add_argument("private")
    kg.add_argument("public")
    kg.add_argument("--password-env", metavar="VAR", help="encrypt the private key with the password in this environment variable")
    sg = sub.add_parser("sign")
    sg.add_argument("file")
    sg.add_argument("--key", required=True)
    sg.add_argument("-o", "--output")
    sg.add_argument("--password-env", metavar="VAR")
    cs = sub.add_parser("check-sig")
    cs.add_argument("file")
    cs.add_argument("--pubkey", required=True)
    cs.add_argument("--sig")
    c = sub.add_parser("convert")
    c.add_argument("src")
    c.add_argument("dst")
    c.add_argument("--from", dest="from_format", choices=["parquet", "arrow", "csv", "jsonl", "vcol"])
    c.add_argument("--to", dest="to_format", choices=["parquet", "arrow", "csv", "jsonl", "vcol"])
    c.add_argument("--skip-unsupported", action="store_true", help="drop columns of unsupported types instead of failing")
    c.add_argument("--level", type=int, help="zstd level for the stored blocks (default 3; 19 = smallest)")
    c.add_argument("--profile", choices=["default", "zero", "small"], default="default", help="zero = stored raw blocks (fastest reads, larger file); small = write at the default level, then re-encode at --level (default 19) and keep that if smaller")
    c.add_argument("--cluster-by", help="sort the rows by this column and store the permutation (lookups on it skip blocks; reading restores the row order)")
    c.add_argument("--raw-text", action="store_true", help="store string tables uncompressed (bigger file, faster text reads)")
    c.add_argument("--columns", help="export only these columns (from .vcol)")
    c.add_argument("--force", action="store_true", help="overwrite the destination")
    c.add_argument("--escape-formulas", action="store_true", help="CSV / Excel output: neutralise text that a spreadsheet would evaluate as a formula (starts with = + - @); changes the data")
    args = ap.parse_args(argv)
    if args.untrusted or args.limit_mb:
        from . import safety
        if args.untrusted:
            safety.untrusted()
        if args.limit_mb:
            safety.configure(limit=args.limit_mb << 20)
    try:
        if args.cmd == "inspect":
            inspect(args.file, args.json)
        elif args.cmd == "verify":
            with vt.Table(args.file, backend="python" if args.python else "auto") as t:
                t.verify()
            print("ok")
        elif args.cmd == "append":
            from . import convert as vcol_convert
            r = vcol_convert.append_file(args.file, args.src, skip_unsupported=args.skip_unsupported, level=args.level)
            print(f"{args.file}: {r['rows_before']:,} + {r['rows_added']:,} = {r['rows']:,} rows")
        elif args.cmd == "repair":
            from . import container
            r = container.repair(args.file, fix=args.fix, backup=args.backup)
            print(f"{args.file}: {r['status']}" + (f", {r['dropped_bytes']:,} bytes after byte {r['truncate_to']:,} are an incomplete append" if r["truncate_to"] is not None else "")
                  + (", stale checksums rebuilt" if r["rebuilt_checksums"] else "") + (" (repaired)" if r["fixed"] else ""))
            if r["status"] not in ("ok",) and not r["fixed"]:
                return 2
        elif args.cmd == "advise":
            from . import container
            r = container.advise(args.file)
            print(f"{args.file}: {r['rows']:,} rows, {r['bytes']:,} bytes, {r['segments']} segments in {r['groups']} column groups")
            for line in r["findings"] or ["nothing to do"]:
                print("  " + line)
            if r["compact"]:
                print("  advice: vcol compact FILE")
        elif args.cmd == "compact":
            r = vt.compact(args.file, level=args.level)
            print(f"{args.file}: {r['bytes_before']:,} -> {r['bytes_after']:,} bytes" + ("" if r["replaced"] else " (not smaller, kept as is)"))
        elif args.cmd in ("keygen", "sign", "check-sig"):
            from . import sign as vsign
            pw = (os.environ.get(args.password_env, "").encode() or None) if getattr(args, "password_env", None) else None
            if args.cmd == "keygen":
                print("fingerprint " + vsign.generate_keypair(args.private, args.public, pw))
            elif args.cmd == "sign":
                print(vsign.sign_file(args.file, args.key, args.output, pw))
            else:
                print("good signature, key " + vsign.verify_file(args.file, args.pubkey, args.sig))
        elif args.cmd == "convert":
            from . import convert as vcol_convert
            kw = dict(from_format=args.from_format, to_format=args.to_format, skip_unsupported=args.skip_unsupported, level=args.level,
                      profile=args.profile, force=args.force, raw_text=args.raw_text, cluster_by=args.cluster_by, columns=args.columns.split(",") if args.columns else None, escape_formulas=args.escape_formulas)
            r = vcol_convert.convert(args.src, args.dst, **kw)
            print(f"{args.src} -> {args.dst}: {r['rows']:,} rows, {r['columns']} columns" + (f", skipped {', '.join(r['skipped'])}" if r.get("skipped") else ""))
            if r.get("compaction"):
                c = r["compaction"]
                print(f"  compacted: {c['bytes_before']:,} -> {c['bytes_after']:,} bytes" + ("" if c["replaced"] else " (not smaller, kept as written)"))
        else:
            dump(args.file, args.columns.split(",") if args.columns else None, args.where, args.format, args.limit, args.row_id, sys.stdout)
    except (core.LayoutError, OSError, ValueError, KeyError, ImportError, NotImplementedError) as e:
        print(f"vcol: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
