"""Round-trip, parity and corruption tests for VCL7/VCL8. Run: python -m unittest discover -s tests"""
import os, shutil, struct, sys, tempfile, unittest
from datetime import datetime, timedelta

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import numpy as np
import volumetric_engine as ve
import vcol_format as vf
import vcol_py as vp


def make_data(n=6000, seed=3):
    rng = np.random.default_rng(seed)
    base = datetime(2020, 1, 1)
    return {
        "region": rng.choice(["us", "eu", "apac", "latam"], n).tolist(),
        "code": rng.integers(0, 50, n).tolist(),
        "big": rng.integers(-10**9, 10**9, n).tolist(),
        "price": (rng.integers(0, 100000, n) / 100).tolist(),
        "ratio": rng.random(n).tolist(),
        "name": [f"user_{int(x)}" for x in rng.integers(0, 3000, n)],
        "ts": [base + timedelta(seconds=int(x)) for x in rng.integers(0, 10**7, n)],
        "flag": rng.integers(0, 2, n).astype(bool).tolist(),
    }


def same(expected, got):
    if isinstance(expected[0], datetime):
        return np.array_equal(np.array(expected, dtype="datetime64[us]"), got)
    return np.array_equal(np.asarray(expected), got)


def read_bytes(path):
    with open(path, "rb") as f:
        return f.read()


def write_bytes(path, data):
    with open(path, "wb") as f:
        f.write(data)


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.data = make_data()
        self.path = os.path.join(self.tmp, "t.vcol")

    def fit(self, zero_copy=False, data=None):
        eng = ve.DecomposingVolumetricEngine(zero_copy=zero_copy)
        eng.fit(data or self.data, compare_parquet=False)
        return eng

    def check_read(self, r, data=None):
        data = data or self.data
        out = r.read_table()
        self.assertEqual(list(out), list(data))
        for k, v in data.items():
            self.assertTrue(same(v, out[k]), k)
        self.assertEqual(list(r.read_columns(["name", "code"])), ["name", "code"])

    def truth(self, **preds):
        d = self.data
        return [i for i in range(len(d["code"])) if all(d[k][i] == v for k, v in preds.items())]


class RoundTrip(Base):
    def test_python_reader_and_writer(self):
        for zc in (False, True):
            eng = self.fit(zc)
            ve.save_vcol(eng, self.path, zero_copy=zc)
            t = self.truth(region="eu", code=7)
            self.assertTrue(t)
            with ve.VcolReader(self.path) as r:
                r.verify()
                self.check_read(r)
                self.assertEqual(r.query_and({"region": "eu", "code": 7}).tolist(), t)
            self.assertEqual(eng.query_and({"region": "eu", "code": 7}).tolist(), t)

    def test_c_reader_and_writer(self):
        for zc in (False, True):
            eng = self.fit(zc)
            vp.save_vcol_c(eng, self.path, zero_copy=zc)
            t = self.truth(region="eu", code=7)
            with vp.VcolCReader(self.path) as r:
                r.verify()
                self.check_read(r)
                self.assertEqual(r.query_and({"region": "eu", "code": 7}).tolist(), t)
                streamed = np.sort(np.concatenate([b for b, _ in r.query_stream({"region": "eu", "code": 7})]))
                self.assertEqual(streamed.tolist(), t)

    def test_python_and_c_writers_agree_byte_for_byte(self):
        eng = self.fit()
        p2 = os.path.join(self.tmp, "c.vcol")
        ve.save_vcol(eng, self.path)
        vp.save_vcol_c(eng, p2)
        self.assertEqual(read_bytes(self.path), read_bytes(p2))

    def test_header_is_binary(self):
        ve.save_vcol(self.fit(), self.path)
        raw = read_bytes(self.path)
        self.assertEqual(raw[:4], b"VCL7")
        self.assertNotIn(b'"col_table"', raw)

    def test_float_scaling_is_lossless(self):
        # 0.1 + 0.2 style values must survive exactly, not be snapped to a decimal grid
        vals = [0.1 + 0.2, 0.3, 1.1 * 3, 2.5, 0.1 + 0.2, 0.3] * 50
        data = {"x": vals, "k": [i % 3 for i in range(len(vals))]}
        eng = self.fit(data=data)
        ve.save_vcol(eng, self.path)
        with ve.VcolReader(self.path) as r:
            self.assertTrue(np.array_equal(r.read_columns(["x"])["x"], np.array(vals)))

    def test_unsupported_input_rejected(self):
        for bad in ({"a": []}, {"a": [1, "x"]}, {"a": [1, 2.5, "x"]}, {"a": [object()]},
                    {"a": np.array([2**63], dtype=np.uint64)}, {"a": [2**70]}):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                self.fit(data=bad)


class Corruption(Base):
    def setUp(self):
        super().setUp()
        ve.save_vcol(self.fit(), self.path)
        self.raw = read_bytes(self.path)
        self.hl = struct.unpack_from("<Q", self.raw, 8)[0]

    def _open_all(self, blob):
        p = os.path.join(self.tmp, "bad.vcol")
        write_bytes(p, blob)
        for opener in (ve.VcolReader, vp.VcolCReader):
            with self.assertRaises((vf.VcolFormatError, OSError)):
                with opener(p) as r:
                    r.verify()
                    r.read_table()

    def test_header_bit_flip(self):
        b = bytearray(self.raw); b[40] ^= 0xFF
        self._open_all(bytes(b))

    def test_bad_magic(self):
        self._open_all(b"VCL5" + self.raw[4:])

    def test_truncated(self):
        self._open_all(self.raw[:-9])

    def test_data_bit_flip(self):
        b = bytearray(self.raw); b[32 + self.hl + 5] ^= 0xFF
        self._open_all(bytes(b))

    def test_unknown_prefix_flag(self):
        b = bytearray(self.raw); b[7] = 0x80
        with self.assertRaises(vf.VcolFormatError):
            vf.parse_prefix(bytes(b), len(b))

    def test_fuzzed_headers_never_crash_python_or_c(self):
        rng = np.random.default_rng(0)
        data_len = struct.unpack_from("<Q", self.raw, 16)[0]
        p = os.path.join(self.tmp, "fz.vcol")
        for i in range(300):
            b = bytearray(self.raw)
            for _ in range(int(rng.integers(1, 6))):
                b[32 + int(rng.integers(0, self.hl))] = int(rng.integers(0, 256))
            try:
                vf.parse_header(bytes(b[32:32 + self.hl]), data_len, None)
            except vf.VcolFormatError:
                pass
            # also recompute the CRC so the structural validators (not the CRC) are exercised
            import zlib
            struct.pack_into("<I", b, 24, zlib.crc32(bytes(b[32:32 + self.hl])) & 0xFFFFFFFF)
            write_bytes(p, bytes(b))
            for opener in (ve.VcolReader, vp.VcolCReader):
                try:
                    with opener(p) as r:
                        r.query_and({"region": "eu"})
                except (vf.VcolFormatError, OSError, ValueError, KeyError):
                    pass


class Container(Base):
    def test_vcl8_roundtrip_and_pruning(self):
        path = os.path.join(self.tmp, "c.vcol")
        n = 3000
        rng = np.random.default_rng(5)
        batches = []
        with vp.VcolStreamWriter(path) as w:
            for g in range(3):
                b = {"gid": [g * 1000 + int(x) for x in rng.integers(0, 50, n)],
                     "tag": rng.choice(["a", "b", "c"], n).tolist(),
                     "v": rng.integers(0, 10, n).tolist()}
                batches.append(b)
                w.write_row_group(b)
        r = vp.VcolStreamReader(path)
        self.assertEqual(r.total_rows, 3 * n)
        # pruning: gid in 2000..2049 only exists in group 2
        self.assertEqual(sum(1 for rg in r.row_groups if r._rg_can_match(rg, {"gid": 2010})), 1)
        got = np.sort(np.concatenate([x for x, _ in r.query_stream({"gid": 2010, "tag": "b"})]))
        allgid = sum((b["gid"] for b in batches), [])
        alltag = sum((b["tag"] for b in batches), [])
        want = [i for i in range(3 * n) if allgid[i] == 2010 and alltag[i] == "b"]
        self.assertEqual(got.tolist(), want)
        full = r.read_columns()
        self.assertEqual(full["gid"].tolist(), allgid)
        self.assertEqual(full["tag"].tolist(), alltag)

    def test_vcl8_corrupt_footer_rejected(self):
        path = os.path.join(self.tmp, "c.vcol")
        with vp.VcolStreamWriter(path) as w:
            w.write_row_group({"a": [1, 2, 3, 1], "b": ["x", "y", "x", "y"]})
        raw = bytearray(read_bytes(path))
        raw[-40] ^= 0xFF
        write_bytes(path, bytes(raw))
        with self.assertRaises((ValueError, vf.VcolFormatError)):
            vp.VcolStreamReader(path)


if __name__ == "__main__":
    unittest.main()
