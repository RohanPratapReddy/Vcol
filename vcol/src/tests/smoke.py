"""Minimal Python smoke test for the installed ``vcol`` package.

Used by CI, the sdist job, and cibuildwheel. Optional numpy/pandas adapters run
only when those packages import.
"""
from __future__ import annotations

import os
import sys
import tempfile

import vcol
from vcol import VColio


def _fail(msg):
    raise SystemExit("smoke: " + msg)


def _eq(got, exp, what):
    if got != exp:
        _fail("%s: got %r, expected %r" % (what, got, exp))


def main():
    if not getattr(vcol, "__version__", None):
        _fail("vcol.__version__ is missing")
    import vcol._vcol as _vcol  # noqa: F401  the extension must be present

    tmp = tempfile.mkdtemp(prefix="vcol-smoke-")
    path = os.path.join(tmp, "t.vcol")
    cols = {
        "id": [1, 2, 3, None, 5],
        "name": ["a", "b", None, "d", "e"],
        "score": [0.5, 1.5, 2.5, 3.5, 4.5],
    }
    vc = VColio.create(path, cols)
    with VColio(path) as t:
        _eq(t.rows, 5, "rows")
        _eq(t.columns(), ["id", "name", "score"], "columns")
        d = t.read_dict()
        _eq(d["id"], [1, 2, 3, None, 5], "read_dict id")
        _eq(d["name"], ["a", "b", None, "d", "e"], "read_dict name")
        got_cols = t.read_columns(["id", "name"])
        _eq(got_cols[0], [1, 2, 3, None, 5], "read_columns id")
        found = t.find("id", "2")
        _eq(found, [1], "find id=2")
        if t.verify() is not True:
            _fail("verify did not return True")

    vc.append({"id": [6], "name": ["f"], "score": [5.5]})
    with VColio(path) as t:
        _eq(t.rows, 6, "rows after append")
        _eq(t.read_column("id"), [1, 2, 3, None, 5, 6], "id after append")

    vc.append_columns({"flag": [True, False, True, False, True, False]})
    with VColio(path) as t:
        _eq(t.columns(), ["id", "name", "score", "flag"], "columns after append_columns")
        _eq(t.read_column("flag"), [True, False, True, False, True, False], "flag")
        t.verify()

    vc.fec_add(10)
    if vc.fec_verify() != 0:
        _fail("fec_verify reported corrupt shards on a healthy file")

    dt = VColio.epoch_to_dt(0, 8)
    if dt["year"] != 1970 or dt["month"] != 1 or dt["day"] != 1:
        _fail("epoch_to_dt(0) = %r" % (dt,))
    back = VColio.dt_to_epoch(dt, 8)
    _eq(back, 0, "dt_to_epoch round trip")

    url_path = os.path.join(tmp, "urls.vcol")
    VColio.create(
        url_path,
        {
            "url": {
                "kind": "url",
                "values": [
                    "https://www.example.com/a",
                    "https://api.example.com/b",
                    "https://bbc.co.uk/news",
                    None,
                ],
            }
        },
    )
    with VColio(url_path) as t:
        hits = t.url_find_domain("url", "example", "com")
        _eq(sorted(hits), [0, 1], "url_find_domain example.com")

    priv = os.path.join(tmp, "sign.sec")
    pub = os.path.join(tmp, "sign.pub")
    fp = VColio.keygen(priv, pub)
    if not fp or len(fp) < 16:
        _fail("keygen fingerprint %r" % (fp,))
    sig = vc.sign(priv)
    checked = vc.check_sig(pub, sig)
    if not checked:
        _fail("check_sig failed")

    csv_path = os.path.join(tmp, "in.csv")
    vcol_from_csv = os.path.join(tmp, "from_csv.vcol")
    jsonl_path = os.path.join(tmp, "out.jsonl")
    with open(csv_path, "w", encoding="utf-8") as f:
        f.write("id,name\n1,a\n2,b\n")
    VColio.convert(csv_path, vcol_from_csv)
    VColio.convert(vcol_from_csv, jsonl_path)
    with VColio(vcol_from_csv) as t:
        names = t.read_column("name")
        if names != ["a", "b"] and names != [b"a", b"b"]:
            # CSV inference may keep values as strings
            if [str(x) for x in names] != ["a", "b"]:
                _fail("csv round trip names %r" % (names,))
    if not os.path.isfile(jsonl_path) or os.path.getsize(jsonl_path) == 0:
        _fail("jsonl convert produced no output")

    try:
        import numpy as np
    except ImportError:
        np = None
    if np is not None:
        with VColio(path) as t:
            arr = t.to_numpy(col="score")
            if list(arr) != [0.5, 1.5, 2.5, 3.5, 4.5, 5.5]:
                _fail("to_numpy score %r" % (arr,))

    try:
        import pandas as pd
    except ImportError:
        pd = None
    if pd is not None:
        with VColio(path) as t:
            df = t.to_dataframe(cols=["id", "name"])
            names = [None if pd.isna(x) else x for x in df["name"]]
            _eq(names, ["a", "b", None, "d", "e", "f"], "to_dataframe name")

    info = vc.inspect()
    _eq(info["rows"], 6, "inspect rows")
    if "id" not in [c["name"] for c in info["columns"]]:
        _fail("inspect columns %r" % (info["columns"],))
    dump_path = os.path.join(tmp, "dump.csv")
    vc.dump(dump_path, columns=["id", "name"], where=["id=2:5"], format="csv")
    with open(dump_path, encoding="utf-8") as f:
        dumped = f.read().strip().splitlines()
    if dumped[0] != "id,name" or "2,b" not in dumped:
        _fail("dump where %r" % (dumped,))
    advice = vc.advise()
    if "segments" not in advice or "advice" not in advice:
        _fail("advise %r" % (advice,))

    more_csv = os.path.join(tmp, "more.csv")
    with open(more_csv, "w", encoding="utf-8") as f:
        f.write("name,score,id,flag\nf2,6.5,7,true\n")
    vc.append_file(more_csv)
    with VColio(path) as t:
        _eq(t.rows, 7, "rows after append_file")
        _eq(t.read_column("id")[-1], 7, "id after append_file")
    chain = vc.verify_file()
    if not chain.get("ok"):
        _fail("verify_file %r" % (chain,))
    if not chain.get("container"):
        _fail("append_file should produce a container")

    vcol.configure(untrusted=True)
    with VColio(path) as t:
        if t.verify() is not True:
            _fail("verify after configure(untrusted=True)")
    vcol.configure(untrusted=False, no_mmap=False, limit_mb=4096)

    docs_path = os.path.join(tmp, "docs.vcol")
    VColio.create(
        docs_path,
        {
            "id": ["u0", "u1", "u2"],
            "d": {
                "kind": "json",
                "mode": 2,
                "key": "id",
                "values": [
                    '{"id":"u0","val":0}',
                    '{"id":"u1","val":1}',
                    '{"id":"u2","val":2}',
                ],
            },
        },
    )
    with VColio(docs_path) as t:
        _eq(t.row_of("d", "u1"), 1, "row_of u1")
        _eq(t.row_of("d", "nope"), None, "row_of miss")

    int_docs = os.path.join(tmp, "int_docs.vcol")
    VColio.create(
        int_docs,
        {
            "id": [10, 20],
            "d": {
                "kind": "json",
                "mode": 2,
                "key": "id",
                "values": [
                    '{"id":10,"val":0}',
                    '{"id":20,"val":1}',
                ],
            },
        },
    )
    with VColio(int_docs) as t:
        _eq(t.row_of("d", "20", as_int=True), 1, "row_of as_int")

    loaded = vcol.read_vcol(path, lookup={"id": 2})
    _eq(loaded["id"], [2], "read_vcol lookup id=2")

    try:
        import duckdb
    except ImportError:
        duckdb = None
    if duckdb is not None:
        rel = VColio(path).to_duckdb()
        rows = rel.fetchall()
        if not rows:
            _fail("to_duckdb returned no rows")
        counted = VColio(path).query("SELECT count(*) FROM vcol").fetchall()[0][0]
        if counted < 1:
            _fail("query count %r" % (counted,))
        vcol.patch_duckdb()
        n = duckdb.sql("SELECT count(*) FROM '%s'" % path.replace("'", "''")).fetchall()[0][0]
        if n < 1:
            _fail("duckdb.sql vcol path count %r" % (n,))
        got = duckdb.read_vcol(path, lookup={"id": 2}).fetchall()
        if len(got) != 1:
            _fail("duckdb.read_vcol lookup %r" % (got,))

    print("smoke ok", vcol.__version__, sys.version.split()[0])
    return 0


if __name__ == "__main__":
    sys.exit(main())
