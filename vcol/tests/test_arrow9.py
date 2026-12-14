import os
import sys
import tempfile
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from vcol import fast as _fast  # noqa: E402
from vcol import table as vt  # noqa: E402

try:
    import pyarrow as pa
except ImportError:                      # pragma: no cover
    pa = None
TMP = os.environ.get("TMPDIR", tempfile.gettempdir())
BACKENDS = ("c", "python") if _fast.available() else ("python",)


def data(n=60_000, seed=4):
    rng = np.random.default_rng(seed)
    words = np.array(["alpha", "beta", "gamma", "δelta", "日本語", "", "x" * 300], dtype=object)
    s = words[rng.integers(0, 7, n)].copy()
    s[rng.random(n) < 0.1] = None
    return {"id": np.arange(n), "x": rng.normal(size=n), "s": s, "t": words[rng.integers(0, 3, n)], "flag": rng.random(n) < 0.5,
            "when": np.datetime64("2020-01-01", "ms") + rng.integers(0, 10 ** 9, n).astype("m8[ms]"),
            "m": np.ma.masked_array(rng.integers(0, 9, n), mask=rng.random(n) < 0.2)}


@unittest.skipIf(pa is None, "pyarrow not installed")
class ArrowTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP)
        cls.d = data()
        cls.paths = {}
        for tag, kw in (("zstd", {}), ("rawtext", {"raw_text": True}), ("zero", {"profile": "zero"}), ("clustered", {"cluster_by": "x"})):
            cls.paths[tag] = os.path.join(cls.dir.name, tag + ".vcol")
            vt.write_table(cls.d, cls.paths[tag], **kw)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def check(self, tbl, text_mode):
        self.assertEqual(tbl.column_names, list(self.d))
        for k, v in self.d.items():
            col = tbl[k]
            if k in ("s", "t"):
                if text_mode == "dictionary":
                    self.assertTrue(pa.types.is_dictionary(col.type), k)
                got = col.to_pylist()
                self.assertEqual(got, [None if x is None else x for x in v.tolist()], k)
            elif isinstance(v, np.ma.MaskedArray):
                self.assertEqual(col.to_pylist(), [None if m else int(x) for x, m in zip(np.ma.getdata(v), v.mask)], k)
            elif k == "when":
                self.assertTrue(pa.types.is_timestamp(col.type))
                self.assertTrue(np.array_equal(col.to_numpy(zero_copy_only=False).astype("M8[ms]"), v))
            else:
                self.assertTrue(np.array_equal(col.to_numpy(zero_copy_only=False), v), k)

    def test_to_arrow_matches_the_data_for_every_layout_and_backend(self):
        for tag, path in self.paths.items():
            for be in BACKENDS:
                for mode in ("dictionary", "string"):
                    with vt.Table(path, backend=be) as t:
                        self.check(t.to_arrow(text=mode), mode)

    def test_column_selection_and_equality_with_read_all(self):
        with vt.Table(self.paths["zstd"]) as t:
            tbl = t.to_arrow(["s", "id"], text="string")
            self.assertEqual(tbl.column_names, ["s", "id"])
            self.assertEqual(tbl["s"].to_pylist(), t.read_all(["s"])["s"].tolist())

    def test_raw_text_tables_are_stored_uncompressed_and_verify(self):
        from vcol import core
        for tag, raw in (("rawtext", True), ("zero", True), ("zstd", False)):
            with vt.Table(self.paths[tag]) as t:
                t.verify()
            r = core.Reader(self.paths[tag])
            sizes = [(e["len"], e["raw"]) for e in r.ext.values() if e["kind"] == vt.K_TEXT]
            self.assertTrue(sizes)
            if raw:
                for stored, rawlen in sizes:
                    self.assertEqual(stored, rawlen, tag)
            else:
                self.assertTrue(any(stored < rawlen for stored, rawlen in sizes))      # the long repetitive table is compressed
        self.assertGreater(os.path.getsize(self.paths["rawtext"]), os.path.getsize(self.paths["zstd"]))

    def test_an_all_null_text_column(self):
        p = os.path.join(self.dir.name, "n.vcol")
        vt.write_table({"a": np.arange(5), "s": np.array([None] * 5, dtype=object)}, p)
        with vt.Table(p) as t:
            self.assertEqual(t.to_arrow()["s"].to_pylist(), [None] * 5)


if __name__ == "__main__":
    unittest.main()
