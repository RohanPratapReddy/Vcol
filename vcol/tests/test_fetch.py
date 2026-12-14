"""The C fetch path (vcolf_query) must return exactly what the pure-Python path and a brute-force scan return."""
import os
import random
import sys
import unittest
from datetime import datetime, timedelta

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, ".."))
sys.path.insert(0, HERE)
import numpy as np
import vcol_py as vp
import test_gaps as tg


def mixed(n=6000, seed=3):
    rng = np.random.default_rng(seed)
    base = datetime(2022, 1, 1)
    cat = rng.integers(0, 300, n)
    txt = rng.choice(["a", "b\x00", "c\x01", "", "é日本", "zz", "a\x00\x00"], n).tolist()
    return {
        "k_small": rng.integers(0, 6, n),                                    # 1-byte, nibble-sized tables
        "k_mid": cat,                                                        # volumetric table
        "k_label": [f"L{c}" for c in cat],                                   # perfectly correlated with k_mid
        "k_big": rng.integers(0, 2000, n) * 21 + rng.integers(-10, 11, n),  # int_delta
        "u64": rng.integers(0, 50, n).astype(np.uint64) + np.uint64(2**62),  # large uint64
        "i8": rng.integers(-128, 127, n).astype(np.int8),
        "f32": rng.choice(np.array([0.1, 0.2, 1.5, np.nan, -0.0], dtype=np.float32), n),
        "f64": np.where(rng.random(n) < 0.05, np.nan, rng.integers(0, 400, n) / 10),
        "cont": rng.random(n),                                               # high-cardinality float (per-row column)
        "txt": txt,
        "flag": rng.integers(0, 2, n).astype(bool),
        "when": [base + timedelta(hours=int(h), minutes=int(h) % 60) for h in rng.integers(0, 4000, n)],
    }


def brute(data, preds):
    ok = np.ones(len(next(iter(data.values()))), bool)
    for col, val in preds.items():
        v = data[col]
        if isinstance(v, list) and v and isinstance(v[0], datetime):
            a = np.array(v, dtype="datetime64[us]")
            ok &= a == np.datetime64(val, "us")
        elif isinstance(val, float) and val != val:
            ok &= np.isnan(np.asarray(v, dtype=float))
        else:
            a = np.asarray(v, dtype=object) if isinstance(v, list) else v
            ok &= np.array([x is not None and x == val for x in a.tolist()]) if a.dtype == object else (a == val)
    return np.flatnonzero(ok)


class Fetch(tg.Base):
    def probes(self, data, rng, n_probe=60):
        cols = list(data)
        n = len(data[cols[0]])
        out = []
        for _ in range(n_probe):
            r = rng.randrange(n)
            k = rng.choice([1, 1, 2, 3])
            chosen = rng.sample(cols, k)
            preds = {}
            for c in chosen:
                v = data[c][r]
                preds[c] = v.item() if hasattr(v, "item") else v
            out.append(preds)
        for _ in range(15):                                                  # values from different rows: mostly empty
            c1, c2 = rng.sample(cols, 2)
            out.append({c1: _py(data[c1][rng.randrange(n)]), c2: _py(data[c2][rng.randrange(n)])})
        return out

    def run_case(self, data, **save_kw):
        self.save(data, **save_kw)
        rng = random.Random(11)
        absent = {"k_small": -3, "k_mid": 10**6, "k_label": "nope", "k_big": 123456789, "f64": 77777.5, "txt": "never",
                  "u64": 1, "i8": 100000, "cont": 0.123456789, "flag": 5}
        nonempty = 0
        with vp.VcolCReader(self.path) as r:
            for preds in self.probes(data, rng) + [{c: v} for c, v in absent.items() if c in data]:
                r.use_c_query = False
                want = r.query_and(preds)
                r.use_c_query = True
                got = r.query_and(preds)
                self.assertTrue(np.array_equal(got, want), (preds, len(got), len(want)))
                nonempty += len(want) > 0
            self.assertTrue(r._cfile, "the C fetch path was not used")
        self.assertGreater(nonempty, 40, "too few probes returned rows to mean anything")

    def test_layouts_and_codecs(self):
        data = mixed()
        for layout in ("volumetric", "flat"):
            for zc in (False, True):
                with self.subTest(layout=layout, zero_copy=zc):
                    self.run_case(data, layout=layout, zero_copy=zc)

    def test_nulls_and_text_edge_cases(self):
        data = tg.nullable_data(4000, seed=9)
        data["nul"] = ["a\x00", "b", "c\x01", "d", "é", "", "q", "z"] * 500
        self.run_case({k: v for k, v in data.items() if k != "ts"} | {"ts": data["ts"]})

    def test_matches_brute_force_on_non_null_data(self):
        data = mixed(3000, seed=5)
        self.save(data)
        rng = random.Random(2)
        with vp.VcolCReader(self.path) as r:
            for preds in self.probes(data, rng, 40):
                preds = {k: v for k, v in preds.items() if k != "when"}
                if not preds:
                    continue
                want = brute(data, preds)
                self.assertTrue(np.array_equal(r.query_and(preds), want), preds)

    def test_no_predicates_and_wrong_types(self):
        data = mixed(500)
        self.save(data)
        with vp.VcolCReader(self.path) as r:
            self.assertEqual(len(r.query_and({})), 500)
            self.assertEqual(len(r.query_and({"k_small": "x"})), 0)           # text against an int column
            self.assertEqual(len(r.query_and({"txt": 3})), 0)
            self.assertEqual(len(r.query_and({"k_mid": 2.5})), 0)
            self.assertEqual(len(r.query_and({"k_mid": 10**30})), 0)
            with self.assertRaises(KeyError):
                r.query_and({"missing": 1})

    def test_plain_fetch_never_parses_the_python_header(self):
        data = tg.nullable_data(2000, seed=4)
        self.save(data)
        with vp.VcolCReader(self.path) as r:
            got = r.query_and({"region": "eu", "dense": 2})
            self.assertTrue(r._lazy_pending, "an equality fetch should not build the Python header view")
            # everything else still works afterwards, and agrees
            nulls = r.query_and({"code": None})                       # needs validity: general path
            self.assertFalse(r._lazy_pending)
            out = r.read_table()
            reg = np.asarray(out["region"].filled("") if hasattr(out["region"], "filled") else out["region"])
            want = np.flatnonzero((reg == "eu") & (np.asarray(out["dense"]) == 2) & ~np.ma.getmaskarray(out["region"]))
            self.assertTrue(np.array_equal(got, want))
            self.assertTrue(np.array_equal(nulls, np.flatnonzero(np.ma.getmaskarray(out["code"]))))
            self.assertEqual(r.column_info()["region"]["dtype"], "str")
        with vp.VcolCReader(self.path):                           # closing an untouched reader must not parse
            pass
        with self.assertRaises(KeyError):
            with vp.VcolCReader(self.path) as r3:
                r3.query_and({"nope": 1})

    def test_row_group_extent_inside_a_container(self):
        rng = np.random.default_rng(1)
        path = os.path.join(self.tmp, "c.vcol")
        data = {"a": rng.integers(0, 200, 6000), "b": rng.choice(["x", "y", "z"], 6000)}
        with vp.VcolStreamWriter(path) as w:
            for s in range(0, 6000, 3000):
                w.write_row_group({k: v[s:s + 3000] for k, v in data.items()})
        sr = vp.VcolStreamReader(path)
        for g in sr.row_groups:
            with vp.VcolCReader(path, g["offset"], g["length"]) as r:
                lo = g["row_offset"]
                want = np.flatnonzero((data["a"][lo:lo + g["n_rows"]] == 17) & (data["b"][lo:lo + g["n_rows"]] == "y"))
                self.assertTrue(np.array_equal(r.query_and({"a": 17, "b": "y"}), want))


def _py(v):
    return v.item() if hasattr(v, "item") else v


if __name__ == "__main__":
    unittest.main()
