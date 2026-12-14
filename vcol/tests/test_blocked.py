"""Blocked columns (codec 19): written by Python, read by Python and C, fetched in C by decoding single blocks."""
import os
import random
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, ".."))
sys.path.insert(0, HERE)
import numpy as np
import volumetric_engine as ve
import vcol_py as vp
import vcol_format as vf
import test_gaps as tg


def big_data(n=70_000, seed=2):
    rng = np.random.default_rng(seed)
    return {
        "cont": np.round(rng.random(n) * 500, 4),                       # sorted float dictionary (~50k values)
        "w": rng.integers(0, 10**6, n) * 3,                              # int dictionary / int_delta parts
        "cat": rng.integers(0, 300, n),
        "lab": [f"L{c}" for c in rng.integers(0, 40, n)],
        "wide": rng.integers(0, 10**9, n),
        "nul": [None if x % 7 == 0 else int(x % 1000) for x in rng.integers(0, 10**5, n)],
    }


class Blocked(tg.Base):
    def setUp(self):
        super().setUp()
        self._min = ve.BLOCKED_MIN_RAW
        ve.BLOCKED_MIN_RAW = 100 * 1024          # make 120k-row columns eligible without generating gigabytes
        self.addCleanup(setattr, ve, "BLOCKED_MIN_RAW", self._min)

    def blocked_columns(self, path=None):
        with ve.VcolReader(path or self.path) as r:
            return [c["name"] for c in r._parsed["columns"] if c["codec"] == vf.CODEC_BLOCKED]

    def test_written_read_and_fetched_correctly(self):
        data = big_data()
        for layout in ("volumetric", "flat"):
            with self.subTest(layout=layout):
                self.save(data, layout=layout)
                names = self.blocked_columns()
                self.assertTrue(names, "no column was stored blocked; the test would prove nothing")
                with ve.VcolReader(self.path) as r:
                    out = r.read_table()
                for k, v in data.items():
                    a = np.asarray([x for x in v if x is not None]) if k == "nul" else np.asarray(v)
                    g = np.ma.compressed(out[k]) if k == "nul" else np.asarray(out[k])
                    self.assertTrue(np.array_equal(g, a), k)
                with vp.VcolCReader(self.path) as r:
                    r.verify()
                    c_out = r.read_table()
                    for k in data:
                        self.assertTrue(np.array_equal(np.ma.getdata(c_out[k]), np.ma.getdata(out[k])), k)
                rng = random.Random(5)
                n = len(data["w"])
                with vp.VcolCReader(self.path) as r:
                    for _ in range(40):
                        i = rng.randrange(n)
                        preds = {"cont": float(data["cont"][i]), "w": int(data["w"][i])} if _ % 2 else {"w": int(data["w"][i])}
                        r.use_c_query = False
                        want = r.query_and(preds)
                        r.use_c_query = True
                        self.assertTrue(np.array_equal(r.query_and(preds), want), preds)
                        self.assertTrue(len(want) >= 1)
                    for absent in ({"cont": 12345.678}, {"cont": -1.0}, {"w": 7}):
                        self.assertEqual(len(r.query_and(absent)), 0)

    def test_never_option_keeps_single_blobs_and_sizes_stay_close(self):
        data = big_data()
        self.save(data, layout="volumetric")
        auto = os.path.getsize(self.path)
        eng = ve.DecomposingVolumetricEngine(layout="volumetric", blocks="never")
        eng.fit(data, compare_parquet=False)
        ve.save_vcol(eng, self.path)
        self.assertEqual(self.blocked_columns(), [])
        never = os.path.getsize(self.path)
        self.assertLessEqual(auto, never * 1.03, (auto, never))             # blocking costs little in total
        with self.assertRaises(ValueError):
            ve.DecomposingVolumetricEngine(blocks="sometimes")

    def test_fetch_touches_only_the_needed_block(self):
        n = 300_000
        rng = np.random.default_rng(8)
        keys = rng.permutation(n).astype(np.int64) * 3 + 1               # 60k distinct values: a sorted blocked dictionary
        self.save({"k": keys, "pad": rng.integers(0, 5, n)}, layout="flat")
        col, base = self.dictionary_column("k")
        self.assertEqual(col["codec"], vf.CODEC_BLOCKED)
        nb = int.from_bytes(tg.raw(self.path)[base + col["blob_off"] + 8:base + col["blob_off"] + 12], "little")
        self.assertGreater(nb, 3)
        raw = tg.raw(self.path)
        hdr = 20 + 4 * (nb + 1) + 4 * nb + 8 * nb
        raw[base + col["blob_off"] + hdr + 5] ^= 0xFF                      # damage a byte inside block 0 only
        tg.put(self.path, raw)
        lo_row, hi_row = int(np.argmin(keys)), int(np.argmax(keys))        # smallest value: block 0; largest: last block
        with vp.VcolCReader(self.path) as r:
            self.assertEqual(r.query_and({"k": int(keys[hi_row])}).tolist(), [hi_row])      # never reads block 0
            with self.assertRaisesRegex(Exception, "CRC"):
                r.query_and({"k": int(keys[lo_row])})
        with vp.VcolCReader(self.path) as r:
            with self.assertRaisesRegex(Exception, "CRC"):
                r.verify()
        with ve.VcolReader(self.path) as r:
            with self.assertRaises(vf.VcolFormatError):
                r.read_table()

    def dictionary_column(self, raw_name):
        with ve.VcolReader(self.path) as r:
            col = next(c for c in r._parsed["columns"] if c["name"] == raw_name + "__base")
            return col, r._data_base

    def test_validator_rejects_blocked_text_and_validity(self):
        import zlib
        self.save(tg.nullable_data(300))
        with ve.VcolReader(self.path) as r:
            cols = r._parsed["columns"]
            idxs = [next(i for i, c in enumerate(cols) if c["ltype"] == lt) for lt in (vf.LT_UTF8, vf.LT_VALIDITY)]
        raw = tg.raw(self.path)
        hl = int.from_bytes(raw[8:16], "little")
        head = raw[32:32 + hl]
        n = int.from_bytes(head[0:4], "little")
        col_off = next(int.from_bytes(head[16 + 32 * i:24 + 32 * i], "little") for i in range(n)
                       if int.from_bytes(head[8 + 32 * i:12 + 32 * i], "little") == 3)
        for idx in idxs:
            b = bytearray(raw)
            b[32 + col_off + idx * 64 + 17] = vf.CODEC_BLOCKED
            b[24:28] = (zlib.crc32(bytes(b[32:32 + hl])) & 0xFFFFFFFF).to_bytes(4, "little")
            tg.put(self.path, b)
            with self.assertRaises(vf.VcolFormatError):
                ve.VcolReader(self.path)
            with self.assertRaises(OSError):
                vp.VcolCReader(self.path)


if __name__ == "__main__":
    unittest.main()
