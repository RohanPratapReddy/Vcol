import os
import subprocess
import sys
import tempfile
import threading
import time
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, ROOT)
from vcol import engine as eng, fast  # noqa: E402

TMP = os.environ.get("TMPDIR", tempfile.gettempdir())
HAVE = fast.available()


def batch(k, n=2000, seed=0):
    rng = np.random.default_rng(seed + k)
    words = np.array(["lima", "oslo", "quito", "δelta", "x" * 50], dtype=object)
    return {"id": np.arange(k * n, (k + 1) * n), "grp": rng.integers(0, 7, n).astype("i2"), "city": words[rng.integers(0, 5, n)],
            "v": rng.normal(size=n), "m": np.ma.masked_array(rng.integers(0, 9, n), mask=rng.random(n) < 0.2)}


@unittest.skipUnless(HAVE, "the C engine needs libvcol9.so and libzstd")
class Base(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(dir=TMP)
        self.path = os.path.join(self.dir.name, "ds")

    def tearDown(self):
        self.dir.cleanup()


class DatasetTests(Base):
    def test_append_select_read(self):
        ds = eng.Dataset.create(self.path)
        parts = [batch(k) for k in range(4)]
        for p in parts:
            ds.append(p)
        with ds.reader(workers=3) as rd:
            self.assertEqual((rd.version, rd.nrows, len(rd.files)), (5, 8000, 4))
            got = rd.select(["id", "city"], {"city": "oslo", "grp": 3})
            want = np.concatenate([p["id"][(p["city"] == "oslo") & (p["grp"] == 3)] for p in parts])
            self.assertTrue(np.array_equal(got["id"], want))
            self.assertEqual(set(got["city"].tolist()), {"oslo"})
            self.assertEqual(len(rd.select(["id"], {"m": None})["id"]), sum(int(p["m"].mask.sum()) for p in parts))
            self.assertEqual(len(rd.select(["id"], {"city": "nowhere"})["id"]), 0)
            whole = rd.read(["id", "v", "m", "city"])
            self.assertTrue(np.array_equal(whole["id"], np.concatenate([p["id"] for p in parts])))
            self.assertTrue(np.array_equal(whole["v"], np.concatenate([p["v"] for p in parts])))
            self.assertEqual(np.ma.getmaskarray(whole["m"]).sum(), sum(int(p["m"].mask.sum()) for p in parts))
            self.assertEqual(rd.count({"grp": 3}), sum(int((p["grp"] == 3).sum()) for p in parts))

    def test_manifest_row_count_must_match_the_segment(self):
        ds = eng.Dataset.create(self.path)
        ds.append(batch(0))
        ds.append(batch(1))
        man = os.path.join(self.path, sorted(f for f in os.listdir(self.path) if f.startswith("MANIFEST"))[-1])
        lines = open(man).read().split("\n")
        for i, ln in enumerate(lines):
            if ln.startswith("seg "):
                w = ln.split()
                w[2] = str(int(w[2]) + 14449130196700)           # a damaged row count must not size any buffer
                lines[i] = " ".join(w)
                break
        open(man, "w").write("\n".join(lines))
        with self.assertRaises(Exception) as cm:
            with ds.reader(workers=2) as rd:
                rd.read(["id"])
        self.assertNotIsInstance(cm.exception, MemoryError)
        self.assertIn("row count", str(cm.exception))

    def test_schema_mismatch_and_failed_write_leave_nothing(self):
        ds = eng.Dataset.create(self.path)
        ds.append(batch(0))
        with self.assertRaises(eng.SchemaError):
            ds.append({"id": np.arange(3)})
        with self.assertRaises(Exception):
            ds.append({"a": np.array([1 + 2j])})
        with ds.reader() as rd:
            self.assertEqual(sorted(f for f in os.listdir(self.path) if not f.startswith("MANIFEST")), sorted(rd.files))

    def test_snapshot_isolation(self):
        ds = eng.Dataset.create(self.path)
        ds.append(batch(0))
        rd = ds.reader(workers=2)
        ds.append(batch(1))
        self.assertEqual(len(rd.read(["id"])["id"]), 2000)
        rd.close()
        with ds.reader(version=2) as old, ds.reader() as new:
            self.assertEqual((old.nrows, new.nrows), (2000, 4000))

    def test_vacuum(self):
        ds = eng.Dataset.create(self.path)
        for k in range(5):
            ds.append(batch(k, n=100))
        self.assertEqual(ds.vacuum(keep_versions=6), 0)
        with ds.reader() as rd:
            self.assertEqual(rd.nrows, 500)

    def test_text_nulls_and_datetimes(self):
        ds = eng.Dataset.create(self.path)
        t = np.datetime64("2022-05-06", "ms") + np.arange(1000).astype("m8[ms]")
        s = np.array(["a", None, "b", "a"] * 250, dtype=object)
        ds.append({"t": t, "s": s})
        ds.append({"t": t + 1000, "s": s})
        with ds.reader(workers=2) as rd:
            out = rd.read()
            self.assertEqual(out["s"].tolist(), s.tolist() * 2)
            self.assertTrue(np.array_equal(out["t"], np.concatenate([t, t + 1000])))
            self.assertEqual(len(rd.select(["t"], {"s": None})["t"]), 500)
            self.assertEqual(len(rd.select(["s"], {"t": t[7]})["s"]), 1)


class DatetimeQueryTests(Base):
    def test_datetime_values_are_converted_in_c(self):
        import datetime
        n = 400
        base = {"D": np.datetime64("2020-02-27", "D") + np.arange(n).astype("m8[D]"), "ms": np.datetime64("2021-03-04T05:06:07.000", "ms") + np.arange(n).astype("m8[ms]") * 250,
                "ns": np.datetime64("2022-01-01", "ns") + np.arange(n).astype("m8[ns]") * 1500, "M": np.datetime64("1999-11", "M") + np.arange(n).astype("m8[M]"),
                "Y": np.datetime64("1900", "Y") + np.arange(n).astype("m8[Y]"), "s": np.datetime64("2030-12-31T23:59:50", "s") + np.arange(n).astype("m8[s]")}
        cols = dict(base, k=np.arange(n))
        ds = eng.Dataset.create(self.path)
        ds.append(cols)
        ds.append(cols)
        with ds.reader(workers=3) as rd:
            for name, arr in base.items():
                for i in (0, 5, 311):
                    v = arr[i]
                    want = np.flatnonzero(np.concatenate([arr, arr]) == v)
                    forms = [v, str(v), np.datetime64(v, "ns") if name not in "MY" else v]
                    if name == "D":
                        forms.append(datetime.date.fromisoformat(str(v)))
                    for f in forms:
                        got = rd.rows({name: f})
                        self.assertEqual(got.tolist(), want.tolist(), (name, i, f))
            self.assertEqual(rd.rows({"D": "2020-02-27T01:00"}).tolist(), [])          # finer than the unit: nothing can match
            self.assertEqual(rd.rows({"D": "not a date"}).tolist(), [])
            self.assertEqual(rd.rows({"Y": np.datetime64("NaT")}).tolist(), [])
            self.assertEqual(rd.rows({"D": np.datetime64("2020-02-28T00:00:00", "s")}).tolist(), [1, 401])   # rescaled from seconds
            self.assertEqual(rd.rows({"M": np.datetime64("1999-11-20", "D")}).tolist(), [0, 400])             # truncated to the month, like NumPy


class LogicalDecodeTests(Base):
    def test_scaled_bool_datetime_and_null_columns_decode_in_c(self):
        rng = np.random.default_rng(2)
        n = 3000
        cols = {"k": np.arange(n), "dec": np.round(rng.random(n) * 100, 2), "decm": np.ma.masked_array(np.round(rng.random(n) * 9, 1), mask=rng.random(n) < 0.3),
                "b": rng.random(n) < 0.5, "bm": np.ma.masked_array(rng.random(n) < 0.5, mask=rng.random(n) < 0.2),
                "t": np.datetime64("2020-01-01", "s") + rng.integers(0, 10 ** 6, n).astype("m8[s]"), "im": np.ma.masked_array(rng.integers(0, 50, n), mask=rng.random(n) < 0.1)}
        ds = eng.Dataset.create(self.path)
        ds.append(cols)
        ds.append(cols)
        want = {k: np.ma.concatenate([v, v]) if isinstance(v, np.ma.MaskedArray) else np.concatenate([v, v]) for k, v in cols.items()}
        with ds.reader(workers=3) as rd:
            got = rd.read()
            sel = rd.select(None, {"k": 7})
            for k, v in want.items():
                a = got[k]
                self.assertEqual(a.dtype, v.dtype, k)
                self.assertTrue(np.array_equal(np.ma.getmaskarray(a), np.ma.getmaskarray(v)), k)
                m = ~np.ma.getmaskarray(v)
                self.assertTrue(np.array_equal(np.ma.getdata(a)[m].view("u1" if a.dtype.itemsize == 1 else "u8" if a.dtype.itemsize == 8 else "u4"),
                                               np.ma.getdata(v)[m].view("u1" if v.dtype.itemsize == 1 else "u8" if v.dtype.itemsize == 8 else "u4")), k)
            self.assertEqual(len(sel["k"]), 2)
            self.assertEqual(sel["dec"].tolist(), [float(cols["dec"][7])] * 2)
            self.assertEqual(np.ma.getmaskarray(sel["decm"]).tolist(), [bool(np.ma.getmaskarray(cols["decm"])[7])] * 2)


class ArrowTextTests(Base):
    def test_text_as_arrow_matches_python_strings_including_nulls(self):
        ds = eng.Dataset.create(self.path)
        s = np.array(["a", None, "bb", "δ", ""] * 400, dtype=object)
        ds.append({"s": s, "k": np.arange(2000)})
        ds.append({"s": s[::-1].copy(), "k": np.arange(2000, 4000)})
        try:
            import pyarrow  # noqa: F401
        except ImportError:
            self.skipTest("pyarrow is not installed")
        with ds.reader(workers=3) as rd:
            for where in ({"k": 1}, {"k": 2}, {"s": "bb"}, {"s": None}):
                a, b = rd.select(["s", "k"], where, text="arrow"), rd.select(["s", "k"], where)
                self.assertEqual(a["s"].to_pylist(), b["s"].tolist(), where)
            self.assertEqual(rd.read(["s"], text="arrow")["s"].to_pylist(), rd.read(["s"])["s"].tolist())


class ReaderTests(Base):
    def fill(self, n=6):
        ds = eng.Dataset.create(self.path)
        for k in range(n):
            ds.append(batch(k))
        return ds

    def test_same_answers_for_any_worker_count_and_cache(self):
        ds = self.fill()
        qs = [(["id", "v"], {"city": c, "grp": g}) for c in ("lima", "oslo", "δelta") for g in range(7)] + [(["id"], {"m": None})]
        ref = None
        for w, cache in ((1, 0), (3, 0), (6, 64), (1, 64)):
            with ds.reader(workers=w, cache_mb=cache) as rd:
                res = [(r["id"].tolist(), r["v"].tolist() if "v" in r else []) for r in rd.select_many(qs)]
            ref = ref or res
            self.assertEqual(res, ref, (w, cache))

    def test_cache_hits_and_eviction(self):
        ds = self.fill(3)
        q = [(["id"], {"grp": g % 3}) for g in range(30)]
        with ds.reader(workers=4, cache_mb=64, warm=False) as rd:
            rd.select_many(q)
            rd.select_many(q)
            st = rd.stats()
        self.assertEqual(st["misses"], 12)                   # 3 distinct predicates x 3 segments, plus the dense id column of each segment, loaded once
        self.assertGreaterEqual(st["hits"] + st["waits"], 81)
        with ds.reader(workers=2, cache_mb=0.05, warm=False) as rd:          # a 52 KB heap evicts but stays correct and bounded
            for g in range(7):
                rd.read(["v", "id"])
                rd.select(["id"], {"grp": g})
            st = rd.stats()
        self.assertLessEqual(st["used_mb"], 0.06)
        self.assertGreater(st["evictions"], 0)

    def test_warm_up_loads_everything_once_and_changes_no_answer(self):
        ds = self.fill(3)
        qs = [(["id", "v", "city"], {"grp": g}) for g in range(7)] + [(["id"], {"city": "lima"}), (["id"], {"m": None})]
        with ds.reader(workers=3, cache_mb=64, warm=False) as cold:
            self.assertIsNone(cold.warmed)
            ref = [{k: v.tolist() for k, v in r.items()} for r in cold.select_many(qs)]
        with ds.reader(workers=3, cache_mb=64) as rd:                  # warm by default
            w = rd.warmed
            self.assertEqual(w["handles"], 3 * 3)                      # every segment, every worker
            self.assertGreater(w["blocks_verified"], 0)
            self.assertGreater(w["columns_cached"], 0)
            self.assertGreater(w["bytes_cached"], 0)
            before = rd.stats()
            got = [{k: v.tolist() for k, v in r.items()} for r in rd.select_many(qs)]
            after = rd.stats()
            self.assertEqual(got, ref)
            self.assertEqual(rd.read(["id", "v"])["id"].tolist(), np.concatenate([batch(k)["id"] for k in range(3)]).tolist())
            self.assertGreater(rd.stats()["hits"], after["hits"])      # columns come from the heap
            again = rd.warm()                                          # a second warm-up finds everything loaded
            self.assertEqual(again["handles"], 9)
            self.assertEqual(rd.stats()["misses"], after["misses"])

    def test_warm_up_finds_corruption_at_open_and_lazy_open_does_not(self):
        ds = self.fill(2)
        seg = os.path.join(ds.path, [f for f in sorted(os.listdir(ds.path)) if f.endswith(".vcol")][0])
        b = bytearray(open(seg, "rb").read())
        b[len(b) // 2] ^= 0x40
        open(seg, "wb").write(b)
        with self.assertRaises(Exception):
            ds.reader(workers=2, cache_mb=8)
        ds.reader(workers=2, cache_mb=8, warm=False).close()

    def test_warm_policy_prefers_named_columns_then_the_smallest(self):
        ds = self.fill(3)
        with ds.reader(workers=2, cache_mb=64, warm=False) as rd:
            total = rd.warm(fraction=1.0)["bytes_cached"]
        with ds.reader(workers=2, cache_mb=64, warm=True, warm_fraction=0.0) as rd:
            self.assertEqual(rd.warmed["bytes_cached"], 0)               # metadata, checks, dictionaries only
        with ds.reader(workers=2, cache_mb=64, warm_fraction=1.0) as rd:
            self.assertEqual(rd.warmed["bytes_cached"], total)
        with ds.reader(workers=2, cache_mb=64, warm_fraction=1.0, warm_columns=["v"]) as rd:
            self.assertEqual(rd.warmed["bytes_cached"], total)
        small = None
        for frac in (0.0005, 0.001, 0.002):                             # a heap too small for everything: something is cached, never more than the share
            with ds.reader(workers=2, cache_mb=1, warm_fraction=frac, warm_columns=["v"]) as rd:
                self.assertLessEqual(rd.warmed["bytes_cached"], 1024 * 1024 * frac)
                small = rd.warmed["bytes_cached"]
        with self.assertRaises(KeyError):
            ds.reader(workers=2, cache_mb=8, warm_columns=["nope"])

    def test_lazy_verify_checks_in_the_background(self):
        ds = eng.Dataset.create(os.path.join(self.dir.name, "big"))
        ds.append({"x": np.random.default_rng(1).normal(size=400_000), "y": np.random.default_rng(2).normal(size=400_000)})   # many blocks, no dictionaries
        with ds.reader(workers=2, cache_mb=16, warm="lazy-verify") as rd:
            self.assertEqual(rd.warmed["blocks_verified"], 0)           # nothing was checked at open
            for _ in range(600):
                if rd.verification()[0] != "running":
                    break
                time.sleep(0.01)
            self.assertEqual(rd.verification()[0], "ok")
            self.assertEqual(len(rd.read(["x"])["x"]), 400_000)
        seg = os.path.join(ds.path, [f for f in sorted(os.listdir(ds.path)) if f.endswith(".vcol")][0])
        good = open(seg, "rb").read()
        found_later = 0
        for frac in (0.15, 0.3, 0.45, 0.6, 0.75, 0.9):                  # damage in different places: a dictionary is read at open, data blocks later
            b = bytearray(good)
            b[int(len(b) * frac)] ^= 0x40
            open(seg, "wb").write(b)
            try:
                rd = ds.reader(workers=2, cache_mb=16, warm="lazy-verify")
            except Exception:
                continue                                                 # damage in something that is decoded at open
            with rd:
                for _ in range(600):
                    if rd.verification()[0] != "running":
                        break
                    time.sleep(0.01)
                if rd.verification()[0] == "corrupt":
                    found_later += 1
                    with self.assertRaises(Exception):
                        rd.read(["x"])
        open(seg, "wb").write(good)
        self.assertGreater(found_later, 0)
        with self.assertRaises(ValueError):
            ds.reader(warm="sometimes")

    def test_many_client_threads_share_one_reader(self):
        ds = self.fill()
        want = {g: np.concatenate([batch(k)["id"][batch(k)["grp"] == g] for k in range(6)]) for g in range(7)}
        errs = []
        with ds.reader(workers=4, cache_mb=64) as rd:
            def client(c):
                try:
                    for j in range(20):
                        g = (c + j) % 7
                        if not np.array_equal(rd.select(["id"], {"grp": g})["id"], want[g]):
                            errs.append((c, j))
                except BaseException as e:               # pragma: no cover
                    errs.append(e)
            ts = [threading.Thread(target=client, args=(c,)) for c in range(8)]
            [t.start() for t in ts]
            [t.join() for t in ts]
        self.assertEqual(errs, [])


class WriterTests(Base):
    def run_writers(self, mode, nthreads=6, per=5):
        ds = eng.Dataset.create(self.path)
        errs, retries = [], []

        def work(w):
            try:
                for j in range(per):
                    retries.append(ds.append(batch(w * per + j, n=500), mode=mode)["retries"])
            except BaseException as e:               # pragma: no cover
                errs.append(e)
        ts = [threading.Thread(target=work, args=(w,)) for w in range(nthreads)]
        [t.start() for t in ts]
        [t.join() for t in ts]
        self.assertEqual(errs, [])
        with ds.reader(workers=2) as rd:
            self.assertEqual((rd.version, rd.nrows), (1 + nthreads * per, nthreads * per * 500))      # no commit lost or repeated
            ids = rd.read(["id"])["id"]
        self.assertTrue(np.array_equal(np.sort(ids), np.arange(len(ids))))
        return sum(retries)

    def test_optimistic_writers_lose_nothing(self):
        self.run_writers("optimistic")

    def test_pessimistic_writers_lose_nothing_and_never_retry(self):
        self.assertEqual(self.run_writers("pessimistic"), 0)
        self.assertFalse(os.path.exists(os.path.join(self.path, ".lock")))

    def test_writers_in_other_processes(self):
        ds = eng.Dataset.create(self.path)
        code = ("import sys, numpy as np; sys.path.insert(0, sys.argv[1]); from vcol import engine as e\n"
                "ds = e.Dataset(sys.argv[2]); w = int(sys.argv[3]); mode = sys.argv[4]\n"
                "for j in range(4):\n"
                "    a = np.arange((w * 4 + j) * 300, (w * 4 + j + 1) * 300)\n"
                "    ds.append({'id': a, 'x': a * 2.0}, mode=mode)\n")
        procs = [subprocess.Popen([sys.executable, "-c", code, ROOT, self.path, str(w), "optimistic" if w % 2 else "pessimistic"]) for w in range(4)]
        self.assertEqual([p.wait(timeout=120) for p in procs], [0, 0, 0, 0])
        with ds.reader() as rd:
            self.assertEqual((rd.version, rd.nrows), (17, 16 * 300))
            self.assertTrue(np.array_equal(np.sort(rd.read(["id"])["id"]), np.arange(16 * 300)))

    def test_readers_see_only_committed_versions(self):
        ds = eng.Dataset.create(self.path)
        ds.append(batch(0, n=300))
        stop, bad = threading.Event(), []

        def reader():
            while not stop.is_set():
                with ds.reader(workers=1, cache_mb=0) as rd:
                    n = len(rd.read(["id"])["id"])
                    if n != rd.nrows or n % 300:
                        bad.append((n, rd.nrows))
        rt = [threading.Thread(target=reader) for _ in range(2)]
        [t.start() for t in rt]
        for k in range(1, 10):
            ds.append(batch(k, n=300), mode="optimistic" if k % 2 else "pessimistic")
        stop.set()
        [t.join() for t in rt]
        self.assertEqual(bad, [])


class LockTests(Base):
    def setUp(self):
        super().setUp()
        self.a = eng.Dataset.create(os.path.join(self.dir.name, "A"))
        self.b = eng.Dataset.create(os.path.join(self.dir.name, "B"))

    def test_opposite_order_deadlock_has_one_victim(self):
        before = eng.lock_stats()["deadlocks"]
        both, outcome = threading.Barrier(2), {}

        def run(name, first, second):
            t = eng.transaction()
            try:
                t.lock(first, 10)
                both.wait(5)
                t.lock(second, 10)
                outcome[name] = "done"
            except eng.DeadlockError:
                outcome[name] = "victim"
            finally:
                t.close()
        ts = [threading.Thread(target=run, args=("t1", self.a, self.b)), threading.Thread(target=run, args=("t2", self.b, self.a))]
        [t.start() for t in ts]
        [t.join(20) for t in ts]
        self.assertEqual(sorted(outcome.values()), ["done", "victim"])
        self.assertEqual(eng.lock_stats()["deadlocks"] - before, 1)
        self.assertFalse(os.path.exists(os.path.join(self.a.path, ".lock")) or os.path.exists(os.path.join(self.b.path, ".lock")))

    def test_retry_on_deadlock_lets_both_finish(self):
        done, both = [], threading.Barrier(2)

        def run(name, first, second):
            def attempt():
                with eng.transaction() as t:
                    t.lock(first, 10)
                    try:
                        both.wait(0.3)
                    except threading.BrokenBarrierError:
                        pass
                    t.lock(second, 10)
                    done.append(name)
            eng.retry_on_deadlock(attempt)
        ts = [threading.Thread(target=run, args=("t1", self.a, self.b)), threading.Thread(target=run, args=("t2", self.b, self.a))]
        [t.start() for t in ts]
        [t.join(30) for t in ts]
        self.assertEqual(sorted(done), ["t1", "t2"])

    def test_sorted_lock_order_never_deadlocks(self):
        before = eng.lock_stats()["deadlocks"]
        errs = []

        def run(first, second):
            try:
                for j in range(15):
                    with eng.transaction() as t:
                        for d in sorted((first, second), key=lambda d: d.path):
                            t.lock(d)
                        first.append(batch(j, n=50), mode="pessimistic", txn=t)
                        second.append(batch(j, n=50), mode="pessimistic", txn=t)
            except BaseException as e:               # pragma: no cover
                errs.append(e)
        ts = [threading.Thread(target=run, args=(self.a, self.b)), threading.Thread(target=run, args=(self.b, self.a))]
        [t.start() for t in ts]
        [t.join(60) for t in ts]
        self.assertEqual(errs, [])
        self.assertEqual(eng.lock_stats()["deadlocks"], before)
        with self.a.reader() as ra, self.b.reader() as rb:
            self.assertEqual((ra.nrows, rb.nrows), (30 * 50, 30 * 50))

    def test_timeout_and_stale_lock_file(self):
        t1, t2 = eng.transaction(), eng.transaction()
        t1.lock(self.a)
        t0 = time.monotonic()
        with self.assertRaises(eng.LockTimeout):
            t2.lock(self.a, timeout=0.3)
        self.assertGreaterEqual(time.monotonic() - t0, 0.25)
        t1.close()
        t2.lock(self.a, timeout=1)
        t2.close()
        dead = subprocess.Popen([sys.executable, "-c", "pass"])
        dead.wait()
        with open(os.path.join(self.a.path, ".lock"), "w") as f:
            f.write(f"{dead.pid}:1:token")
        with eng.transaction() as t3:
            t3.lock(self.a, timeout=1)
        self.assertFalse(os.path.exists(os.path.join(self.a.path, ".lock")))

    def test_reentrant(self):
        with eng.transaction() as t:
            t.lock(self.a)
            t.lock(self.a)
        self.assertFalse(os.path.exists(os.path.join(self.a.path, ".lock")))


if __name__ == "__main__":
    unittest.main()
