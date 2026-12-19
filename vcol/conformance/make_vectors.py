"""Regenerates the VCL9 conformance vectors: deterministic inputs, files, and expected values (JSON)."""
import decimal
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
    if a.dtype == object and any(isinstance(x, decimal.Decimal) for x in a[:50]):
        return [None if x is None else str(x) for x in a]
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


def _revision2(r, n=4000):
    """Footer version 2 (SPEC section 14): a binary16 column (infinities and both zeros, no NaN so the JSON compares) and decimal64 columns with nulls."""
    h = (r.normal(size=n) * 30).astype(np.float16)
    h[3], h[4], h[5] = np.float16("inf"), np.float16("-inf"), np.float16(-0.0)
    D = decimal.Decimal
    money = [None if i % 17 == 3 else D(int(v)).scaleb(-2) for i, v in enumerate(r.integers(-10 ** 7, 10 ** 7, n))]
    fine = [D(int(v)).scaleb(-18) for v in r.integers(-4 * 10 ** 18, 4 * 10 ** 18, n)]
    return {"half": h, "money": np.array(money, dtype=object), "fine": np.array(fine, dtype=object), "n": np.arange(n, dtype="i4")}


def _sparse(r, n=30_000):
    """Footer version 3 (SPEC section 16): sparse columns with default rows Zero, One, -One, +Inf, -Inf (the dense 0xFFFFFFFF form is covered by tests/test_sparse9.py). NaN and NaT defaults are left out so the JSON compares; tests/test_sparse9.py covers them."""
    m = r.random(n) < 0.01

    def mk(d, dt, ex):
        a = np.full(n, d, dt)
        a[m] = ex(int(m.sum()))
        return a
    mix = np.zeros(n, "i8")
    mix[m] = r.integers(1, 2 ** 40, int(m.sum()))                 # large exceptions: byte-split values win
    return {"mix": mix, "zero": mk(0.0, "f8", lambda k: r.normal(size=k) + 5), "one": mk(1.0, "f8", lambda k: np.round(r.normal(size=k), 3)),
            "minus_one": mk(-1, "i2", lambda k: r.integers(0, 50, k)), "pinf": mk(np.inf, "f4", lambda k: np.round(r.normal(size=k), 2).astype("f4")),
            "ninf": mk(-np.inf, "f8", lambda k: r.normal(size=k)), "zero_u1": mk(0, "u1", lambda k: r.integers(1, 255, k))}


def _merge(r, n=4000):
    """Hidden merged-key columns (SPEC section 17): (country, city) and (city, year, flag). The expected values are the visible columns only."""
    country = np.array(["US", "DE", "FR", "é", "日本"], dtype=object)[r.integers(0, 5, n)]
    city = np.array(["a", "b", "c", "d", "e", "f", "g"], dtype=object)[r.integers(0, 7, n)]
    return {"country": country, "city": city, "year": r.integers(1990, 2025, n).astype("i4"), "flag": r.random(n) < 0.3, "amt": np.round(r.random(n) * 100, 2)}


def _merge_kinds(r, n=3000):
    """Merged-key components of every kind (SPEC section 17): nullable text, integer and bool, a datetime with NaT, decimals and floats that are exact decimals."""
    import decimal
    names = np.array(["US", "DE", "", "é", "日本"], dtype=object)
    return {"name": np.ma.MaskedArray(names[r.integers(0, 5, n)], mask=r.random(n) < 0.15), "n": np.ma.MaskedArray(r.integers(-5, 20, n).astype("i4"), mask=r.random(n) < 0.2),
            "flag": np.ma.MaskedArray(r.random(n) < 0.4, mask=r.random(n) < 0.1),
            "when": np.where(r.random(n) < 0.1, np.datetime64("NaT"), np.datetime64("2024-03-01", "s") + r.integers(0, 30, n).astype("m8[s]") * 60),
            "price": np.array([decimal.Decimal(int(x)).scaleb(-2) for x in r.integers(100, 300, n)], dtype=object),
            "tax": np.array([None if r.random() < 0.1 else decimal.Decimal(int(x)).scaleb(-3) for x in r.integers(0, 20, n)], dtype=object),
            "cost": np.round(r.integers(0, 50, n) / 4, 2), "mcost": np.ma.MaskedArray(np.round(r.integers(0, 40, n) * 0.1, 1), mask=r.random(n) < 0.2)}


def _virtual(r, n=3000):
    """A transform table (SPEC section 14): date parts of a datetime column (with a NaT) and a bucket of an integer column. The expected values of the virtual columns are
    computed here with numpy, independently of the library, and written under \"$virtual\" in the JSON."""
    ts = np.datetime64("1969-12-30T23:59:58", "s") + np.sort(r.integers(0, 3 * 366 * 86400, n)).astype("timedelta64[s]")
    ts[11] = np.datetime64("NaT")
    ids = np.arange(n, dtype="i8") * 37 - 9000
    return {"ts": ts, "id": ids}


VIRTUAL = {"year": ("year", "ts"), "month": ("month", "ts"), "day": ("day", "ts"), "hour": ("hour", "ts"), "weekday": ("weekday", "ts"), "bucket": ("bucket", "id", 1000)}


def virtual_expected(cols):
    ts, ids = cols["ts"], cols["id"]
    bad = np.isnat(ts)
    d = ts.astype("M8[D]")
    out = {"year": ts.astype("M8[Y]").astype(np.int64) + 1970, "month": ts.astype("M8[M]").astype(np.int64) % 12 + 1,
           "day": (d - ts.astype("M8[M]")).astype(np.int64) + 1, "hour": (ts.astype("M8[h]") - d).astype(np.int64), "weekday": (d.astype(np.int64) + 3) % 7}
    res = {k: [None if bad[i] else int(v[i]) for i in range(len(v))] for k, v in out.items()}
    res["bucket"] = (ids // 1000).tolist()
    return res


def _container(r):
    """A container (SPEC section 15): a plain file, an appended chunk, an added column group, a chunk with every column. The expected values are the whole table."""
    words = np.array(["alpha", "beta", "gamma", "é", None], dtype=object)

    def part(n, off):
        return {"id": np.arange(off, off + n, dtype="i8") * 3, "w": words[r.integers(0, 5, n)], "ts": np.datetime64("2024-03-01", "s") + np.arange(off, off + n).astype("m8[m]")}
    a, b, d = part(1200, 0), part(300, 1200), part(100, 1500)
    z = r.integers(-500, 500, 1600).astype("i2")
    steps = [("rows", b), ("group", {"z": z[:1500]}), ("rows", {**d, "z": z[1500:]})]
    full = {k: np.concatenate([a[k], b[k], d[k]]) for k in a}
    full["z"] = z
    return full, {"container": (a, steps)}


def _virtual_text(r, n=2000):
    """Text transforms (SPEC section 14, ops 7 and 8): characters and UTF-8 bytes of a text column with nulls and non-ASCII values."""
    words = np.array(["", "a", "é", "日本語", "hello", "😀x", None], dtype=object)
    return {"w": words[r.integers(0, 7, n)], "id": np.arange(n, dtype="i8")}


VIRTUAL_TEXT = {"chars": ("length", "w"), "nbytes": ("bytes", "w")}


def virtual_text_expected(cols):
    w = cols["w"]
    return {"chars": [None if x is None else len(x) for x in w], "nbytes": [None if x is None else len(x.encode()) for x in w]}


def write_vector(cols, kw, path):
    kw = dict(kw)
    if "container" in kw:
        from vcol import add_columns, append_chunk
        first, steps = kw.pop("container")
        vt.write_table(first, path, **kw)
        for what, data in steps:
            (append_chunk if what == "rows" else add_columns)(path, data)
        return
    vt.write_table(cols, path, **kw)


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
        "revision2": (_revision2(r), {}),
        "virtual": (_virtual(r), {"virtual": VIRTUAL}),
        "container": _container(r),
        "sparse": (_sparse(r), {}),
        "merge": (_merge(r), {"merge": [["country", "city"], ["city", "year", "flag"]]}),
        "merge_kinds": (_merge_kinds(r), {"merge": [["name", "n"], ["flag", "n"], ["when", "name"], ["price", "tax"], ["cost", "mcost"]]}),
        "virtual_text": (_virtual_text(r), {"virtual": VIRTUAL_TEXT}),
    }


if __name__ == "__main__":
    for name, (cols, kw) in vectors().items():
        write_vector(cols, kw, f"{HERE}/{name}.vcol")
        exp = {k: jsonable(v) for k, v in cols.items()}
        if "virtual" in kw:
            exp["$virtual"] = virtual_expected(cols) if "ts" in cols else virtual_text_expected(cols)
        with open(f"{HERE}/{name}.json", "w") as f:
            json.dump(exp, f)
        print(name, os.path.getsize(f"{HERE}/{name}.vcol"), "bytes")
