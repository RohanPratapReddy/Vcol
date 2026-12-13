"""Nulls, NaN, dtype/timezone preservation, CRC-checked streaming and in-place row groups."""
import ctypes, os, shutil, struct, sys, tempfile, unittest, zlib
from datetime import datetime, timedelta, timezone

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import numpy as np
import volumetric_engine as ve
import vcol_format as vf
import vcol_py as vp


def raw(path):
    with open(path, "rb") as f:
        return bytearray(f.read())


def put(path, data):
    with open(path, "wb") as f:
        f.write(bytes(data))


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.path = os.path.join(self.tmp, "t.vcol")

    def save(self, data, zero_copy=False, c_writer=False, layout="auto"):
        eng = ve.DecomposingVolumetricEngine(zero_copy=zero_copy, layout=layout)
        eng.fit(data, compare_parquet=False)
        (vp.save_vcol_c if c_writer else ve.save_vcol)(eng, self.path, zero_copy=zero_copy)
        return eng

    def readers(self):
        return (ve.VcolReader, vp.VcolCReader)


def nullable_data(n=5000, seed=1):
    rng = np.random.default_rng(seed)
    base = datetime(2021, 5, 1)
    def maybe(vals, p=0.2):
        return [None if rng.random() < p else v for v in vals]
    return {
        "region": maybe(rng.choice(["us", "eu", "apac"], n).tolist()),
        "code": maybe(rng.integers(0, 40, n).tolist()),
        "big": maybe(rng.integers(-10**12, 10**12, n).tolist()),
        "price": maybe((rng.integers(0, 50000, n) / 100).tolist()),
        "ratio": maybe(rng.random(n).tolist()),
        "ok": maybe(rng.integers(0, 2, n).astype(bool).tolist()),
        "ts": maybe([base + timedelta(seconds=int(x), microseconds=int(x) % 977) for x in rng.integers(0, 10**7, n)]),
        "dense": rng.integers(0, 5, n).tolist(),
    }


class Nulls(Base):
    def check(self, data, r):
        out = r.read_table()
        self.assertEqual(list(out), list(data))
        info = r.column_info()
        for k, v in data.items():
            got = out[k]
            nulls = np.array([x is None for x in v])
            if nulls.any():
                self.assertIsInstance(got, np.ma.MaskedArray, k)
                self.assertTrue(info[k]["nullable"], k)
                self.assertTrue(np.array_equal(np.ma.getmaskarray(got), nulls), k)
                keep = ~nulls
                exp = [x for x in v if x is not None]
                gv = np.asarray(got.data)[keep]
            else:
                self.assertNotIsInstance(got, np.ma.MaskedArray, k)
                self.assertFalse(info[k]["nullable"], k)
                exp, gv = v, np.asarray(got)
            if isinstance(exp[0], datetime):
                exp = np.array(exp, dtype="datetime64[us]")
            self.assertTrue(np.array_equal(np.asarray(exp), gv), k)

    def test_roundtrip_all_types_both_readers_and_codecs(self):
        data = nullable_data()
        for zero_copy in (False, True):
            for c_writer in (False, True):
                self.save(data, zero_copy, c_writer)
                for R in self.readers():
                    with R(self.path) as r:
                        r.verify()
                        self.check(data, r)

    def test_query_null_semantics(self):
        data = nullable_data()
        eng = self.save(data)
        n = len(data["dense"])

        def brute(preds):
            keep = np.ones(n, bool)
            for c, v in preds.items():
                keep &= np.array([(x is None) if v is None else (x is not None and x == v) for x in data[c]])
            return np.flatnonzero(keep)

        queries = [{"region": "eu"}, {"region": None}, {"code": 7, "region": None}, {"ok": True},
                   {"ok": None, "dense": 2}, {"big": data["big"][3]}, {"price": data["price"][5], "code": None},
                   {"ts": data["ts"][10]}, {"ts": None}, {"dense": 1}, {"dense": 1, "code": 3, "region": "us"}]
        for q in queries:
            exp = brute(q)
            self.assertTrue(np.array_equal(eng.query_and(q), exp), q)
            for zc in (False, True):
                self.save(data, zc)
                for R in self.readers():
                    with R(self.path) as r:
                        self.assertTrue(np.array_equal(r.query_and(q), exp), (R.__name__, zc, q))
                        if R is vp.VcolCReader:
                            got = [b for b, _ in r.query_stream(q)]
                            got = np.sort(np.concatenate(got)) if got else np.array([], dtype=np.uint32)
                            self.assertTrue(np.array_equal(got, exp), ("stream", zc, q))

    def test_all_null_and_single_null_columns(self):
        data = {"a": [None] * 300, "b": [1] * 299 + [None], "c": list(range(300))}
        self.save(data)
        for R in self.readers():
            with R(self.path) as r:
                out = r.read_table()
                self.assertTrue(np.ma.getmaskarray(out["a"]).all())
                self.assertEqual(np.ma.getmaskarray(out["b"]).sum(), 1)
                self.assertEqual(len(r.query_and({"a": None})), 300)
                self.assertEqual(list(r.query_and({"b": None})), [299])

    def test_masked_array_and_ndarray_inputs(self):
        m = np.ma.masked_array(np.arange(400, dtype=np.int32), mask=np.arange(400) % 7 == 0)
        d = np.array(["2020-01-01", "NaT", "1969-07-20T20:17:40.000123", "2001-02-03"] * 100, dtype="datetime64[us]")
        self.save({"m": m, "d": d})
        for R in self.readers():
            with R(self.path) as r:
                out = r.read_table()
                self.assertEqual(out["m"].dtype, np.int32)
                self.assertTrue(np.array_equal(np.ma.getmaskarray(out["m"]), np.ma.getmaskarray(m)))
                self.assertTrue(np.array_equal(out["m"].compressed(), m.compressed()))
                self.assertTrue(np.array_equal(np.ma.getmaskarray(out["d"]), np.isnat(d)))
                self.assertTrue(np.array_equal(out["d"].compressed(), d[~np.isnat(d)]))

    def test_corrupt_validity_blob_detected(self):
        self.save(nullable_data())
        with ve.VcolReader(self.path) as r:
            cols = r._parsed["columns"]
            base = r._data_base
            c = next(c for c in cols if c["ltype"] == vf.LT_VALIDITY)
        b = raw(self.path)
        b[base + c["blob_off"]] ^= 0x01
        put(self.path, b)
        for R in self.readers():
            with R(self.path) as r, self.assertRaises(vf.VcolFormatError):
                r.read_table()


class ArrowOut(Base):
    def test_read_arrow_matches_read_columns(self):
        import pyarrow as pa
        data = nullable_data(4000)
        data["tz"] = [datetime(2024, 1, 1, tzinfo=timezone.utc) + timedelta(minutes=i) for i in range(4000)]
        data["nul"] = ["a\x00", "b", "c\x01"] * 1333 + ["z"]
        data["f32"] = np.random.default_rng(1).random(4000).astype(np.float32)
        self.save(data)
        for R in self.readers():
            with R(self.path) as r:
                t = r.read_arrow()
                cols = r.read_columns()
                self.assertEqual(t.column_names, list(data))
                for k in data:
                    got = t[k].to_pylist()
                    ref = cols[k]
                    if isinstance(ref, np.ma.MaskedArray):
                        exp = [None if m else v for v, m in zip(ref.data.tolist(), np.ma.getmaskarray(ref))]
                    else:
                        exp = ref.tolist()
                    if k in ("ts",):
                        exp = [None if e is None else e.astype("datetime64[us]").item() for e in
                               [None if x is None else np.datetime64(x) for x in exp]]
                    if k == "tz":
                        got = [g.replace(tzinfo=None) for g in got]
                        exp = [np.datetime64(x, "us").item() if not hasattr(x, "year") else x for x in exp]
                    self.assertEqual(got, exp, k)
                self.assertTrue(pa.types.is_dictionary(t["region"].type))
                self.assertEqual(t["tz"].type.tz, "UTC")
                self.assertEqual(t["f32"].type, pa.float32())
                self.assertEqual(r.read_arrow(["code"]).num_columns, 1)


class Layout(Base):
    def data(self, n=20000):
        rng = np.random.default_rng(12)
        return {"u": rng.integers(0, 1800, n).astype(str), "v": rng.integers(0, 900, n) / 10, "w": rng.integers(0, 9, n),
                "n": [None if x else int(i) for i, x in enumerate(rng.random(n) < 0.1)]}

    def test_each_layout_round_trips_and_queries_identically(self):
        data = self.data()
        exp_q = {"u": data["u"][7], "w": int(data["w"][7])}
        want = np.flatnonzero((data["u"] == exp_q["u"]) & (data["w"] == exp_q["w"]))
        for layout in ("volumetric", "flat", "auto"):
            for zc in (False, True):
                eng = self.save(data, zero_copy=zc, layout=layout)
                self.assertEqual(eng.chosen_layout in ("volumetric", "flat"), True)
                for R in self.readers():
                    with R(self.path) as r:
                        r.verify()
                        out = r.read_table()
                        self.assertTrue(np.array_equal(out["u"], data["u"]), (layout, zc))
                        self.assertTrue(np.array_equal(out["v"], data["v"]), (layout, zc))
                        self.assertTrue(np.array_equal(r.query_and(exp_q), want), (layout, zc, R.__name__))
                        self.assertEqual(len(r.query_and({"n": None})), sum(x is None for x in data["n"]))

    def test_flat_layout_has_no_permutation_and_auto_never_loses(self):
        data = self.data()
        sizes = {}
        for layout in ("volumetric", "flat", "auto"):
            self.save(data, layout=layout)
            sizes[layout] = os.path.getsize(self.path)
            with ve.VcolReader(self.path) as r:
                if layout == "flat":
                    self.assertIsNone(r._parsed["row_perm"])
        self.assertEqual(sizes["auto"], min(sizes["volumetric"], sizes["flat"]))
        with self.assertRaises(ValueError):
            ve.DecomposingVolumetricEngine(layout="bogus")


class Floats(Base):
    def test_nan_inf_negzero_bit_exact(self):
        v = np.array([0.5, np.nan, -0.0, 0.0, np.inf, -np.inf, 1.1, np.nan, 2.25, 0.5] * 40)
        k = np.arange(len(v)) % 4
        self.save({"v": v, "k": k})
        for R in self.readers():
            with R(self.path) as r:
                got = r.read_columns(["v"])["v"]
                self.assertTrue(np.array_equal(got, v, equal_nan=True))
                self.assertTrue(np.array_equal(np.signbit(got), np.signbit(v)))
                self.assertTrue(np.array_equal(r.query_and({"v": float("nan")}), np.flatnonzero(np.isnan(v))))
                self.assertTrue(np.array_equal(r.query_and({"v": 0.0}), np.flatnonzero(v == 0.0)))
                self.assertTrue(np.array_equal(r.query_and({"v": float("inf")}), np.flatnonzero(v == np.inf)))

    def test_unrepresentable_float_predicate_matches_nothing(self):
        vals = [0.12, 0.34, 0.12, 0.5] * 100
        self.save({"x": vals, "k": [i % 3 for i in range(400)]})
        for R in self.readers():
            with R(self.path) as r:
                self.assertEqual(len(r.query_and({"x": 0.123})), 0)       # used to be rounded onto 0.12
                self.assertEqual(len(r.query_and({"x": 0.12})), 200)

    def test_int_delta_exact_for_huge_ints(self):
        rng = np.random.default_rng(5)
        v = (rng.integers(0, 2000, 4000) * 21 + rng.integers(-10, 11, 4000) + 2**61).astype(np.int64)
        v[:10] = [-(2**61), 2**61 - 1, 0, 1, -1, 20, 21, -21, 22, 10]
        eng = self.save({"v": v, "k": np.arange(4000) % 3})
        self.assertIn("int_delta", [k for k, _ in eng.schema_transforms.values()])
        for R in self.readers():
            with R(self.path) as r:
                self.assertTrue(np.array_equal(r.read_columns(["v"])["v"], v))
                for probe in (int(v[0]), int(v[1]), int(v[100]), 12345):
                    self.assertTrue(np.array_equal(r.query_and({"v": probe}), np.flatnonzero(v == probe)), probe)


class Dtypes(Base):
    def test_numpy_dtypes_preserved(self):
        n = 600
        rng = np.random.default_rng(2)
        data = {
            "i8": rng.integers(-100, 100, n).astype(np.int8), "i16": rng.integers(-3000, 3000, n).astype(np.int16),
            "i32": rng.integers(-10**6, 10**6, n).astype(np.int32), "i64": rng.integers(-10**12, 10**12, n),
            "u8": rng.integers(0, 255, n).astype(np.uint8), "u16": rng.integers(0, 60000, n).astype(np.uint16),
            "u32": rng.integers(0, 4 * 10**9, n).astype(np.uint32), "u64": rng.integers(0, 10**12, n).astype(np.uint64),
            "f32": rng.random(n).astype(np.float32), "f64": rng.random(n),
            "b": rng.integers(0, 2, n).astype(bool), "s": np.array([f"s{i % 17}" for i in range(n)]),
        }
        for zc in (False, True):
            self.save(data, zc)
            for R in self.readers():
                with R(self.path) as r:
                    out = r.read_table()
                    info = r.column_info()
                    for k, v in data.items():
                        self.assertEqual(out[k].dtype.kind, v.dtype.kind, k)
                        if v.dtype.kind != "U":
                            self.assertEqual(out[k].dtype, v.dtype, k)
                            self.assertEqual(info[k]["dtype"], v.dtype.name, k)
                        self.assertTrue(np.array_equal(out[k], v), k)

    def test_python_lists_read_back_as_64bit(self):
        self.save({"a": [1, 2, 3] * 50, "b": [1.5, 2.5, 3.5] * 50, "c": [True, False, True] * 50})
        with ve.VcolReader(self.path) as r:
            out = r.read_table()
            self.assertEqual((out["a"].dtype, out["b"].dtype, out["c"].dtype), (np.int64, np.float64, np.bool_))


class Timezones(Base):
    def test_aware_datetimes_keep_the_instant_and_label(self):
        tz = timezone(timedelta(hours=5, minutes=30))
        base = datetime(2024, 3, 9, 12, 0, 0, 123456, tzinfo=tz)
        vals = [base + timedelta(minutes=7 * i) for i in range(500)]
        self.save({"t": vals, "k": [i % 5 for i in range(500)]})
        exp = np.array([v.astimezone(timezone.utc).replace(tzinfo=None) for v in vals], dtype="datetime64[us]")
        for R in self.readers():
            with R(self.path) as r:
                self.assertTrue(np.array_equal(r.read_columns(["t"])["t"], exp))
                self.assertEqual(r.column_info()["t"]["tz"], "+05:30")
                self.assertEqual(list(r.query_and({"t": vals[7]})), [7])
                self.assertEqual(list(r.query_and({"t": vals[7].astimezone(timezone.utc)})), [7])

    def test_naive_has_no_tz_and_mixing_is_rejected(self):
        self.save({"t": [datetime(1969, 7, 20, 20, 17, 40, 5)] * 50 + [datetime(2000, 1, 1)] * 50})
        with ve.VcolReader(self.path) as r:
            self.assertIsNone(r.column_info()["t"]["tz"])
            self.assertEqual(r.read_columns(["t"])["t"][0], np.datetime64("1969-07-20T20:17:40.000005"))
        with self.assertRaises(ValueError):
            self.save({"t": [datetime(2000, 1, 1), datetime(2000, 1, 1, tzinfo=timezone.utc)]})

    def test_datetime_predicate_on_part_the_file_does_not_store(self):
        vals = [datetime(2020, 1, 1 + i % 20, 10, 30, 0) for i in range(300)]    # seconds/ms/us all zero
        self.save({"t": vals, "k": [i % 4 for i in range(300)]})
        for R in self.readers():
            with R(self.path) as r:
                self.assertEqual(len(r.query_and({"t": datetime(2020, 1, 2, 10, 30, 5)})), 0)
                self.assertEqual(len(r.query_and({"t": datetime(2020, 1, 2, 10, 30, 0)})), 15)


class CivilDates(unittest.TestCase):
    def test_civil_to_us_matches_numpy_over_a_wide_range(self):
        rng = np.random.default_rng(6)
        us = rng.integers(-62_135_596_800_000_000 * 2, 253_402_300_799_000_000 * 2, 200_000)   # years ~ -3970 .. 15970
        us = np.concatenate([us, [0, -1, 1, 86_399_999_999, -86_400_000_000, 951_782_400_000_000, 4_107_542_400_000_000]])
        parts = ve._datetime_parts("c", us)
        g = lambda k: parts[f"c__{k}"].astype(np.int64)   # noqa: E731
        got = ve.civil_to_us(g("year"), g("month"), g("day"), g("hour"), g("minute"), g("second"), g("ms"), g("us"))
        self.assertTrue(np.array_equal(got.astype(np.int64), us))


class Streaming(Base):
    def make(self, n=40000):
        rng = np.random.default_rng(9)
        return {"a": rng.integers(0, 300, n), "b": rng.choice(["x", "y", "z"], n), "c": np.arange(n) % 7}

    def test_cursor_rejects_corrupted_chunk(self):
        data = self.make()
        self.save(data, zero_copy=True)
        with ve.VcolReader(self.path) as r:
            base, chunks = r._data_base, r._parsed["chunks"]
        self.assertGreater(len(chunks), 0)
        q = {"a": 3, "b": "y"}
        with vp.VcolCReader(self.path) as r:
            before = np.concatenate([b for b, _ in r.query_stream(q)])
        self.assertTrue(len(before) > 0)
        b = raw(self.path)
        for ch in chunks:                                 # flip one byte in the last row-id block of every chunk
            b[base + ch["blob_off"] + ch["blob_len"] - 1] ^= 0xFF
        put(self.path, b)
        with vp.VcolCReader(self.path) as r:
            with self.assertRaises(vf.VcolFormatError):
                list(r.query_stream(q))

    def test_container_in_place_no_temp_files(self):
        data = self.make(30000)
        cpath = os.path.join(self.tmp, "c.vcol")
        scratch = os.path.join(self.tmp, "scratch")
        os.mkdir(scratch)
        old = os.environ.get("TMPDIR")
        os.environ["TMPDIR"] = scratch
        tempfile.tempdir = None
        try:
            with vp.VcolStreamWriter(cpath, zero_copy=True) as w:
                for s in range(0, 30000, 10000):
                    sl = {k: v[s:s + 10000] for k, v in data.items()}
                    sl["a"] = np.ma.masked_array(sl["a"], mask=(np.arange(10000) % 11 == 0))
                    w.write_row_group(sl)
            sr = vp.VcolStreamReader(cpath)
            sr.verify()
            hits = np.sort(np.concatenate([b for b, _ in sr.query_stream({"a": 5, "b": "x"})]))
            a = data["a"]
            mask = np.zeros(30000, bool)
            for s in range(0, 30000, 10000):
                mask[s:s + 10000][np.arange(10000) % 11 == 0] = True
            exp = np.flatnonzero((a == 5) & (data["b"] == "x") & ~mask)
            self.assertTrue(np.array_equal(hits, exp))
            out = sr.read_columns()
            self.assertTrue(np.array_equal(np.ma.getmaskarray(out["a"]), mask))
            self.assertTrue(np.array_equal(out["c"], data["c"]))
            self.assertEqual(os.listdir(scratch), [])
            self.assertFalse(hasattr(sr, "_with_reader"))
        finally:
            if old is None:
                os.environ.pop("TMPDIR", None)
            else:
                os.environ["TMPDIR"] = old
            tempfile.tempdir = None

    def test_container_detects_corrupt_row_group(self):
        data = self.make(20000)
        cpath = os.path.join(self.tmp, "c.vcol")
        with vp.VcolStreamWriter(cpath, zero_copy=False) as w:
            w.write_row_group({k: v[:10000] for k, v in data.items()})
            w.write_row_group({k: v[10000:] for k, v in data.items()})
        sr = vp.VcolStreamReader(cpath)
        rg = sr.row_groups[1]
        b = raw(cpath)
        b[rg["offset"] + rg["length"] - 9] ^= 0x10
        put(cpath, b)
        sr = vp.VcolStreamReader(cpath)
        with self.assertRaises(vf.VcolFormatError):
            sr.verify()
        with self.assertRaises(vf.VcolFormatError):
            list(vp.VcolStreamReader(cpath, verify_row_groups=True).query_stream({"a": 1}))

    def test_open_at_bounds(self):
        self.save(self.make(2000))
        size = os.path.getsize(self.path)
        for off, ln in ((4, 0), (size + 8, 0), (0, size + 1), (8, 16)):
            with self.subTest(off=off, ln=ln), self.assertRaises(OSError):
                vp.VcolCReader(self.path, off, ln)


class Text(Base):
    def test_trailing_nul_and_soh_survive(self):
        vals = ["a", "a\x00", "a\x00\x00", "", "\x00", "\x01", "a\x01", "a\x01\x01", "mid\x00dle", "é\x00", "plain"] * 60
        self.save({"s": vals, "k": [i % 7 for i in range(len(vals))]})
        for R in self.readers():
            with R(self.path) as r:
                out = r.read_columns(["s"])["s"]
                self.assertEqual(out.tolist(), vals)
                for probe in ("a", "a\x00", "a\x00\x00", "\x00", "\x01", "a\x01"):
                    self.assertEqual(list(r.query_and({"s": probe})), [i for i, v in enumerate(vals) if v == probe], repr(probe))
        for c_writer in (False, True):
            self.save({"s": vals}, c_writer=c_writer)
            with vp.VcolCReader(self.path) as r:
                self.assertEqual(r.read_columns()["s"].tolist(), vals)

    def test_ordinary_text_still_returns_str_arrays(self):
        self.save({"s": ["x", "yy", "zzz"] * 50})
        with ve.VcolReader(self.path) as r:
            self.assertEqual(r.read_columns()["s"].dtype.kind, "U")

    def test_file_stores_real_strings(self):
        # the escape is an in-memory detail: the decompressed text blob holds the unmodified UTF-8
        import zstandard
        self.save({"s": ["a\x00", "b"] * 200})
        with ve.VcolReader(self.path) as r:
            c = r._parsed["columns"][r._name_to_gid["s"]]
            blob = bytes(r._blob(c["blob_off"], c["blob_len"]))
        dict_len = struct.unpack_from("<I", blob, 0)[0]
        body = zstandard.ZstdDecompressor().decompress(blob[4 + dict_len:], max_output_size=c["raw_len"])
        self.assertIn(b"a\x00", body)
        self.assertNotIn(b"a\x00\x01", body)


def _sections(b):
    n = struct.unpack_from("<I", b, 32)[0]
    return {struct.unpack_from("<I", b, 40 + 32 * i)[0]: struct.unpack_from("<QQI", b, 40 + 32 * i + 8) for i in range(n)}


def _refresh_crc(b):
    hl = struct.unpack_from("<Q", b, 8)[0]
    struct.pack_into("<I", b, 24, zlib.crc32(bytes(b[32:32 + hl])) & 0xFFFFFFFF)
    return b


def c_accepts(path):
    err = ctypes.c_int(0)
    h = vp._LIB.vcol_open(path.encode(), ctypes.byref(err))
    if h:
        vp._LIB.vcol_close(h)
    return bool(h)


class ValidatorParity(Base):
    """The C validator must reject whatever the Python validator rejects (it is the first gate)."""

    def setUp(self):
        super().setUp()
        self.save(nullable_data(3000))
        self.raw = raw(self.path)
        self.hl = struct.unpack_from("<Q", self.raw, 8)[0]
        self.dl = struct.unpack_from("<Q", self.raw, 16)[0]
        self.sec = _sections(self.raw)

    def reject_both(self, mutate, label):
        b = bytearray(self.raw)
        mutate(b)
        _refresh_crc(b)
        put(self.path, b)
        with self.assertRaises(vf.VcolFormatError, msg=label):
            vf.parse_header(bytes(b[32:32 + self.hl]), self.dl, None)
        self.assertFalse(c_accepts(self.path), f"C accepted: {label}")

    def test_clean_file_accepted_by_both(self):
        self.assertTrue(c_accepts(self.path))
        vf.parse_header(bytes(self.raw[32:32 + self.hl]), self.dl, None)

    def test_invalid_utf8_name(self):
        s_off, _, _ = self.sec[vf.SEC_STRINGS]
        for bad in (b"\xff", b"\xc0\x80", b"\xed\xa0\x80", b"\xf5\x80\x80\x80"):
            self.reject_both(lambda b, bad=bad: b.__setitem__(slice(32 + s_off, 32 + s_off + len(bad)), bad), repr(bad))

    def test_column_owned_by_another_table(self):
        t_off, _, t_n = self.sec[vf.SEC_TABLES]
        c_off, _, _ = self.sec[vf.SEC_COLUMNS]
        first = struct.unpack_from("<I", self.raw, 32 + t_off + 16)[0]
        tid = struct.unpack_from("<I", self.raw, 32 + c_off + 64 * first + 8)[0]
        self.reject_both(lambda b: struct.pack_into("<I", b, 32 + c_off + 64 * first + 8, tid + 77), "foreign column")

    def test_msb_directory_must_be_sorted(self):
        m_off, _, m_n = self.sec[vf.SEC_MSB_DIR]
        self.assertGreaterEqual(m_n, 2)
        def swap(b):
            a, c = 32 + m_off, 32 + m_off + 32
            ea, ec = bytes(b[a:a + 32]), bytes(b[c:c + 32])
            b[a:a + 32], b[c:c + 32] = ec[:24] + ea[24:], ea[:24] + ec[24:]
        self.reject_both(swap, "unsorted msb dir")

    def test_validity_size_and_row_counts(self):
        c_off, _, c_n = self.sec[vf.SEC_COLUMNS]
        v = next(i for i in range(c_n) if self.raw[32 + c_off + 64 * i + 16] == vf.LT_VALIDITY)
        self.reject_both(lambda b: struct.pack_into("<Q", b, 32 + c_off + 64 * v + 48, 1), "validity raw_len")
        self.reject_both(lambda b: struct.pack_into("<Q", b, 32 + c_off + 64 * v + 40, 5), "validity n_values")

    def test_transform_checks(self):
        r_off, _, _ = self.sec[vf.SEC_TRANSFORMS]
        self.reject_both(lambda b: struct.pack_into("<H", b, 32 + r_off + 10, 0x2000), "unknown param bits")
        self.reject_both(lambda b: b.__setitem__(32 + r_off + 8, 99), "unknown kind")
        self.reject_both(lambda b: b.__setitem__(32 + r_off + 9, 0), "no sub-columns")

    def test_random_mutations_never_split_the_validators(self):
        rng = np.random.default_rng(11)
        for _ in range(250):
            b = bytearray(self.raw)
            for _ in range(int(rng.integers(1, 4))):
                b[32 + int(rng.integers(0, self.hl))] = int(rng.integers(0, 256))
            _refresh_crc(b)
            put(self.path, b)
            try:
                vf.parse_header(bytes(b[32:32 + self.hl]), self.dl, None)
                py = True
            except vf.VcolFormatError:
                py = False
            if c_accepts(self.path):
                self.assertTrue(py, "C accepted a header that Python rejects")


class Compat(Base):
    def test_int_delta_param_is_the_pre_bitfield_value(self):
        # files written before `param` became a bit field stored exactly 21 for int_delta: same bytes now
        rng = np.random.default_rng(3)
        v = (rng.integers(0, 3000, 5000) * 21 + rng.integers(-10, 11, 5000)).tolist()
        self.save({"v": v, "k": [i % 5 for i in range(5000)]})
        with ve.VcolReader(self.path) as r:
            tr = {name: param for name, kind, param, _ in r._parsed["transforms"]}
        self.assertEqual(tr["v"], 21)
        self.assertEqual(tr["k"], 0)


class RowPerm(Base):
    def test_delta_coded_permutation_is_smaller_and_exact(self):
        rng = np.random.default_rng(8)
        n = 30000
        data = {"a": rng.integers(0, 2000, n).astype(str), "b": rng.integers(0, 1001, n) / 10}
        eng = ve.DecomposingVolumetricEngine(layout="volumetric")
        eng.fit(data, compare_parquet=False)
        parts = ve.build_vcol_parts(eng)
        hdr = vf.parse_header(parts.header, parts.data_len, None)
        self.assertEqual(hdr["row_perm"]["mode"], 2)
        permcol = hdr["columns"][hdr["row_perm"]["col_index"]]
        self.assertLess(permcol["blob_len"], 0.6 * 4 * n)         # plain zstd of 15-bit ids is ~2.4 B/row
        ve.save_vcol(eng, self.path)
        for R in self.readers():
            with R(self.path) as r:
                out = r.read_table()
                for k, v in data.items():
                    self.assertTrue(np.array_equal(out[k], v))
                self.assertTrue(np.array_equal(r.query_and({"a": str(data["a"][5])}), np.flatnonzero(data["a"] == data["a"][5])))

    def test_zero_copy_keeps_plain_permutation(self):
        rng = np.random.default_rng(9)
        data = {"a": rng.integers(0, 2000, 8000).astype(str), "b": rng.integers(0, 1001, 8000) / 10}
        self.save(data, zero_copy=True, layout="volumetric")
        with ve.VcolReader(self.path) as r:
            self.assertEqual(r._parsed["row_perm"]["mode"], 1)
            self.assertTrue(np.array_equal(r.read_table()["a"], data["a"]))


if __name__ == "__main__":
    unittest.main()
