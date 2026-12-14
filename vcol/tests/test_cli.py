"""The standalone C tool (`vcol inspect|verify|dump`) must agree with the Python reader and survive bad files."""
import csv, io, json, os, shutil, struct, subprocess, sys, tempfile, unittest, zlib
from datetime import datetime, timedelta, timezone

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..")
sys.path.insert(0, ROOT)
sys.path.insert(0, HERE)
import numpy as np
import volumetric_engine as ve
import vcol_py as vp
import test_gaps as tg

SRC = ["vcol_cli.c", "vcol_read.c", "vcol_core.c"]
_BIN = None


def build_cli():
    """Compiles the tool once per test run (honours VCOL_CLI_BIN to test a prebuilt/sanitized binary)."""
    global _BIN
    if _BIN:
        return _BIN
    if os.environ.get("VCOL_CLI_BIN"):
        _BIN = os.environ["VCOL_CLI_BIN"]
        return _BIN
    out = os.path.join(tempfile.mkdtemp(prefix="vcolcli"), "vcol")
    cmd = ["gcc", "-O2", "-Wall", "-Wextra", "-Werror", "-std=gnu11", "-I", ROOT] + [os.path.join(ROOT, s) for s in SRC] + \
          ["-o", out, "-ldl", "-lz", "-lm"]
    subprocess.run(cmd, check=True, capture_output=True)
    _BIN = out
    return out


def run(args, timeout=60):
    return subprocess.run([build_cli()] + args, capture_output=True, timeout=timeout)


def jsonl(path, *extra):
    p = run(["dump", "--format", "jsonl", *extra, path])
    assert p.returncode == 0, p.stderr.decode()
    return [json.loads(line) for line in p.stdout.decode("utf-8").splitlines()]


def ts_to_dt64(s):
    return np.datetime64(s.rstrip("Z"), "us")


def assert_matches(tc, rows, out, info, n):
    """rows: parsed jsonl; out: dict from the Python reader."""
    tc.assertEqual(len(rows), n)
    for name, arr in out.items():
        mask = np.ma.getmaskarray(arr)
        vals = np.ma.getdata(arr)
        kind = info[name]["dtype"]
        for i, r in enumerate(rows):
            got = r[name]
            if mask[i]:
                tc.assertIsNone(got, (name, i))
                continue
            exp = vals[i]
            if kind.startswith("datetime64"):
                tc.assertEqual(ts_to_dt64(got), exp, (name, i))
            elif kind == "bool":
                tc.assertIs(got, bool(exp), (name, i))
            elif kind.startswith("float"):
                e = np.dtype(kind).type(exp)
                g = np.dtype(kind).type(got)
                tc.assertTrue(g == e or (np.isnan(g) and np.isnan(e)), (name, i, got, exp))
                tc.assertEqual(np.signbit(g), np.signbit(e))
            elif kind == "str":
                tc.assertEqual(got, str(exp), (name, i))
            else:
                tc.assertEqual(got, int(exp), (name, i))


class Base(tg.Base):
    @classmethod
    def setUpClass(cls):
        try:
            build_cli()
        except (subprocess.CalledProcessError, FileNotFoundError) as e:
            raise unittest.SkipTest(f"cannot build the C tool: {getattr(e, 'stderr', e)}")


class Dump(Base):
    def check(self, data, **save_kw):
        self.save(data, **save_kw)
        with ve.VcolReader(self.path) as r:
            out, info, n = r.read_table(), r.column_info(), r.header["row_count"]
        assert_matches(self, jsonl(self.path), out, info, n)

    def test_every_type_nulls_and_layouts(self):
        data = tg.nullable_data(3000)
        data["tz"] = [datetime(2024, 3, 9, 12, tzinfo=timezone(timedelta(hours=5, minutes=30))) + timedelta(minutes=i, microseconds=i)
                      for i in range(3000)]
        data["f32"] = np.random.default_rng(1).random(3000).astype(np.float32)
        data["i16"] = np.random.default_rng(2).integers(-3000, 3000, 3000).astype(np.int16)
        data["u8"] = np.random.default_rng(3).integers(0, 255, 3000).astype(np.uint8)
        for layout in ("volumetric", "flat"):
            for zc in (False, True):
                with self.subTest(layout=layout, zero_copy=zc):
                    self.check(data, zero_copy=zc, layout=layout)

    def test_special_floats_dates_and_text(self):
        v = np.array([0.5, np.nan, -0.0, 0.0, np.inf, -np.inf, 1.1, 2.25] * 50)
        dts = [datetime(1969, 7, 20, 20, 17, 40, 5), datetime(2000, 2, 29, 23, 59, 59, 999999), datetime(1, 1, 1),
               datetime(9999, 12, 31, 23, 59, 59, 999999)] * 100
        txt = ["a\x00", "b\x01", "", 'q"x,y\n', "é日本", "plain", "tab\t", "\x00"] * 50
        self.check({"v": v, "d": dts, "s": txt, "k": np.arange(400) % 7})

    def test_big_ints_and_int_delta(self):
        rng = np.random.default_rng(5)
        v = (rng.integers(0, 2000, 4000) * 21 + rng.integers(-10, 11, 4000) + 2**61).astype(np.int64)
        v[:3] = [-(2**62), 2**62, 0]
        self.check({"v": v, "k": np.arange(4000) % 3})

    def test_zlib_file_codec(self):
        data = tg.nullable_data(500)
        eng = ve.DecomposingVolumetricEngine()
        eng.fit(data, compare_parquet=False)
        old = ve.HAS_ZSTD
        try:
            ve.HAS_ZSTD = False                       # forces zlib for blobs; text still needs zstd, so skip text
            data = {k: v for k, v in data.items() if k not in ("region", "user")}
            eng = ve.DecomposingVolumetricEngine()
            eng.fit(data, compare_parquet=False)
            ve.save_vcol(eng, self.path)
        finally:
            ve.HAS_ZSTD = old
        with ve.VcolReader(self.path) as r:
            out, info, n = r.read_table(), r.column_info(), r.header["row_count"]
            self.assertEqual(r.header["codec"], "zlib")
        assert_matches(self, jsonl(self.path), out, info, n)

    def test_projection_limit_row_id_and_csv(self):
        data = tg.nullable_data(300)
        self.save(data)
        rows = jsonl(self.path, "--columns", "code,region", "--limit", "5", "--row-id")
        self.assertEqual([list(r) for r in rows][0], ["_row", "region", "code"])     # input column order is kept
        self.assertEqual([r["_row"] for r in rows], [0, 1, 2, 3, 4])
        p = run(["dump", "--columns", "region,code", self.path])
        recs = list(csv.reader(io.StringIO(p.stdout.decode())))
        self.assertEqual(recs[0], ["region", "code"])
        self.assertEqual(len(recs), 301)
        for rec, reg, code in zip(recs[1:], data["region"], data["code"]):
            self.assertEqual(rec, [reg or "", "" if code is None else str(code)])
        self.assertNotEqual(run(["dump", "--columns", "nope", self.path]).returncode, 0)

    def test_where_matches_python_query(self):
        data = tg.nullable_data(4000)
        self.save(data)
        probes = [("region", "eu", {"region": "eu"}), ("code", "7", {"code": 7}), ("code", "null", {"code": None}),
                  ("ok", "true", {"ok": True}), ("price", repr(data["price"][3]) if data["price"][3] is not None else "1.0",
                   {"price": data["price"][3] if data["price"][3] is not None else 1.0}),
                  ("dense", "2", {"dense": 2})]
        with ve.VcolReader(self.path) as r:
            for col, text, pred in probes:
                got = [x["_row"] for x in jsonl(self.path, "--where", f"{col}={text}", "--columns", col, "--row-id")]
                self.assertEqual(got, r.query_and(pred).tolist(), (col, text))
            both = [x["_row"] for x in jsonl(self.path, "--where", "region=us", "--where", "dense=1", "--columns", "dense", "--row-id")]
            self.assertEqual(both, r.query_and({"region": "us", "dense": 1}).tolist())


class Inspect(Base):
    def test_inspect_json_and_verify(self):
        data = tg.nullable_data(500)
        data["tz"] = [datetime(2024, 1, 1, tzinfo=timezone.utc)] * 500
        self.save(data)
        p = run(["inspect", "--json", "--verify", self.path])
        self.assertEqual(p.returncode, 0, p.stderr)
        j = json.loads(p.stdout)
        self.assertEqual((j["format"], j["rows"]), ("VCL7", 500))
        with ve.VcolReader(self.path) as r:
            info = r.column_info()
        self.assertEqual([c["name"] for c in j["columns"]], list(info))
        for c in j["columns"]:
            self.assertEqual(c["dtype"], info[c["name"]]["dtype"], c["name"])
            self.assertEqual(c["nullable"], info[c["name"]]["nullable"], c["name"])
            self.assertEqual(c["tz"], info[c["name"]]["tz"], c["name"])
        self.assertIn("rows        500", run(["inspect", self.path]).stdout.decode())
        self.assertEqual(run(["verify", self.path]).returncode, 0)

    def test_verify_catches_a_flipped_data_byte(self):
        self.save(tg.nullable_data(800))
        with ve.VcolReader(self.path) as r:
            base = r._data_base
            col = next(c for c in r._parsed["columns"] if c["blob_len"] > 8)
        b = tg.raw(self.path)
        b[base + col["blob_off"] + 2] ^= 0x40
        tg.put(self.path, b)
        p = run(["verify", self.path])
        self.assertEqual(p.returncode, 1)
        self.assertIn(b"CRC mismatch", p.stderr)
        self.assertEqual(run(["inspect", self.path]).returncode, 0)                  # inspect alone reads only the header
        self.assertEqual(run(["dump", self.path]).returncode, 1)                     # dump checks what it reads

    def test_usage_errors_and_non_vcol_input(self):
        self.assertEqual(run([]).returncode, 2)
        self.assertEqual(run(["dump"]).returncode, 2)
        self.assertEqual(run(["frobnicate", self.path]).returncode, 2)
        self.assertEqual(run(["dump", "--format", "xml", self.path]).returncode, 2)
        tg.put(self.path, b"hello world, not a vcol file at all......")
        p = run(["dump", self.path])
        self.assertEqual(p.returncode, 1)
        self.assertIn(b"not a valid VCL7", p.stderr)
        self.assertEqual(run(["dump", os.path.join(self.tmp, "missing.vcol")]).returncode, 1)
        self.assertIn(b"vcol", run(["--version"]).stdout)


class Container(Base):
    def test_container_dump_inspect_and_limit(self):
        rng = np.random.default_rng(4)
        path = os.path.join(self.tmp, "c.vcol")
        data = {"a": rng.integers(0, 300, 9000), "b": rng.choice(["x", "y", "z"], 9000), "c": np.arange(9000) / 4}
        with vp.VcolStreamWriter(path) as w:
            for s in range(0, 9000, 3000):
                w.write_row_group({k: v[s:s + 3000] for k, v in data.items()})
        rows = jsonl(path, "--row-id")
        self.assertEqual([r["_row"] for r in rows], list(range(9000)))
        self.assertEqual([r["a"] for r in rows], data["a"].tolist())
        self.assertEqual([r["b"] for r in rows], data["b"].tolist())
        self.assertEqual([r["c"] for r in rows], data["c"].tolist())
        self.assertEqual(len(jsonl(path, "--limit", "3500")), 3500)
        want = np.flatnonzero((data["a"] == 17) & (data["b"] == "y")).tolist()
        self.assertEqual([r["_row"] for r in jsonl(path, "--where", "a=17", "--where", "b=y", "--row-id")], want)
        p = run(["inspect", "--verify", path])
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn(b"row groups  3", p.stdout)
        sr = vp.VcolStreamReader(path)
        b = tg.raw(path)
        b[sr.row_groups[1]["offset"] + sr.row_groups[1]["length"] - 3] ^= 0x01        # padding/tail of group 1
        tg.put(path, b)
        self.assertEqual(run(["inspect", "--verify", path]).returncode, 1)


class Hostile(Base):
    """Mutated files must give a clean exit status, never a crash or a hang."""

    def setUp(self):
        super().setUp()
        data = tg.nullable_data(1500)
        data["f"] = np.random.default_rng(2).random(1500)
        data["tz"] = [datetime(2024, 1, 1, tzinfo=timezone.utc)] * 1500
        self.save(data)
        self.raw = tg.raw(self.path)
        self.hl = struct.unpack_from("<Q", self.raw, 8)[0]
        self.dl = struct.unpack_from("<Q", self.raw, 16)[0]

    def refresh(self, b):
        struct.pack_into("<I", b, 24, zlib.crc32(bytes(b[32:32 + self.hl])) & 0xFFFFFFFF)

    def exit_code(self, b, *args):
        tg.put(self.path, b)
        p = run(["dump", "--format", "jsonl", *args, self.path], timeout=30)
        self.assertGreaterEqual(p.returncode, 0, f"killed by signal {-p.returncode}: {p.stderr[-300:]}")
        self.assertLessEqual(p.returncode, 1)
        self.assertNotIn(b"Sanitizer", p.stderr)
        return p.returncode

    def test_mutated_headers_and_data(self):
        rng = np.random.default_rng(21)
        outcomes = {0: 0, 1: 0}
        for i in range(int(os.environ.get("VCOL_FUZZ_ROUNDS", "150"))):
            b = bytearray(self.raw)
            region = self.hl if i % 3 else len(b) - 32 - self.hl
            base = 32 if i % 3 else 32 + self.hl
            for _ in range(int(rng.integers(1, 5))):
                b[base + int(rng.integers(0, region))] = int(rng.integers(0, 256))
            if i % 3:
                self.refresh(b)                 # exercise the structural checks, not just the CRC
            outcomes[self.exit_code(b)] += 1
        self.assertGreater(outcomes[1], 0)

    def test_truncations(self):
        for cut in (0, 1, 31, 32, 33, 100, self.hl + 31, self.hl + 40, len(self.raw) - 1):
            self.exit_code(bytearray(self.raw[:cut]))

    def test_decompression_bomb_is_capped(self):
        # declare a gigantic raw_len for the first stored column with a valid CRC'd header
        b = bytearray(self.raw)
        n = struct.unpack_from("<I", b, 32)[0]
        sec = {struct.unpack_from("<I", b, 40 + 32 * i)[0]: struct.unpack_from("<Q", b, 48 + 32 * i)[0] for i in range(n)}
        col0 = 32 + sec[3]
        struct.pack_into("<Q", b, col0 + 48, 1 << 40)
        self.refresh(b)
        self.exit_code(b)
        p = run(["dump", "--max-column-bytes", "4096", self.path])
        self.assertEqual(p.returncode, 1)


class FuzzRegressions(Base):
    """Inputs the fuzzer once broke the reader with must now be handled cleanly (checksums skipped, as in the fuzz build)."""

    def test_regression_seeds(self):
        d = os.path.join(ROOT, "fuzz", "regress")
        seeds = [os.path.join(d, n) for n in sorted(os.listdir(d))] if os.path.isdir(d) else []
        self.assertTrue(seeds)
        out = os.path.join(tempfile.mkdtemp(prefix="vcolreplay"), "replay")
        self.addCleanup(shutil.rmtree, os.path.dirname(out), ignore_errors=True)
        cmd = ["gcc", "-g", "-O1", "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-DVCOL_FUZZ_SKIP_CRC",
               "-std=gnu11", os.path.join(ROOT, "fuzz", "replay_main.c"), os.path.join(ROOT, "fuzz", "fuzz_reader.c"),
               os.path.join(ROOT, "vcol_read.c"), os.path.join(ROOT, "vcol_core.c"), "-o", out, "-ldl", "-lz", "-lm"]
        try:
            subprocess.run(cmd, check=True, capture_output=True)
        except (subprocess.CalledProcessError, FileNotFoundError) as e:
            self.skipTest(f"no sanitizer toolchain: {getattr(e, 'stderr', e)}")
        for seed in seeds:
            with self.subTest(seed=os.path.basename(seed)):
                p = subprocess.run([out, seed], capture_output=True, timeout=60, env={**os.environ, "ASAN_OPTIONS": "detect_leaks=1"})
                self.assertEqual(p.returncode, 0, p.stderr.decode(errors="replace")[-600:])


if __name__ == "__main__":
    unittest.main()
