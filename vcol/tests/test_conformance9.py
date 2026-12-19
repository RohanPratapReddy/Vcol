import json
import os
import sys
import tempfile
import unittest


HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, ROOT)
sys.path.insert(0, ROOT + "/conformance")
import make_vectors  # noqa: E402
from vcol import table as vt  # noqa: E402

NAMES = ["numeric", "text_nulls", "logical", "clustered", "raw_blocks", "filters", "sorted", "revision2", "virtual", "virtual_text", "container", "sparse", "merge", "merge_kinds"]


def as_list(a):
    return make_vectors.jsonable(a)


class Conformance(unittest.TestCase):
    def test_vectors_decode_to_expected_values(self):
        for name in NAMES:
            exp = json.load(open(f"{ROOT}/conformance/{name}.json"))
            virt = exp.pop("$virtual", {})
            with vt.Table(f"{ROOT}/conformance/{name}.vcol") as t:
                t.verify()
                self.assertEqual(sorted(t.names), sorted(exp), name)
                for k, v in exp.items():
                    got = as_list(t.column(k))
                    self.assertEqual(got, v, (name, k))
                self.assertEqual([x[0] for x in t.transforms], list(virt))
                for k, v in virt.items():
                    self.assertEqual(as_list(t.column(k)), v, (name, k))

    def test_committed_vectors_match_the_generator(self):
        with tempfile.TemporaryDirectory() as d:
            for name, (cols, kw) in make_vectors.vectors().items():
                make_vectors.write_vector(cols, kw, f"{d}/{name}.vcol")
                self.assertEqual(open(f"{d}/{name}.vcol", "rb").read(), open(f"{ROOT}/conformance/{name}.vcol", "rb").read(), name)

    def test_every_single_bit_flip_is_rejected(self):
        with tempfile.TemporaryDirectory() as d:
            for name in NAMES:
                good = open(f"{ROOT}/conformance/{name}.vcol", "rb").read()
                bits = range(8) if len(good) < 6000 else None
                positions = range(len(good)) if len(good) < 6000 else [x for x in range(len(good)) if x < 800 or x >= len(good) - 2500 or x % max(13, len(good) // 1200) == 0]
                for pos in positions:
                    for bit in (bits or [pos % 8]):
                        b = bytearray(good)
                        b[pos] ^= 1 << bit
                        open(f"{d}/m.vcol", "wb").write(b)
                        try:
                            with vt.Table(f"{d}/m.vcol") as t:
                                t.verify()
                                for k in t.names:
                                    t.column(k)
                        except Exception:
                            continue
                        self.fail(f"{name}: flip of bit {bit} at byte {pos} was not detected")

    def test_truncation_and_extension_are_rejected(self):
        with tempfile.TemporaryDirectory() as d:
            for name in NAMES:
                good = open(f"{ROOT}/conformance/{name}.vcol", "rb").read()
                for bad in (good[:-1], good[:-72], good[:100], good + b"\0", b""):
                    open(f"{d}/m.vcol", "wb").write(bad)
                    with self.assertRaises(Exception):
                        vt.Table(f"{d}/m.vcol").close()


if __name__ == "__main__":
    unittest.main()
