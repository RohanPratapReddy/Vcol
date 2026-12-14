import os
import random
import sys
import tempfile
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from vcol import fast as vcol9_fast  # noqa: E402
from vcol import table as vt  # noqa: E402

HAVE_C = vcol9_fast.available()
BACKENDS = ("c", "python") if HAVE_C else ("python",)
TMP = os.environ.get("TMPDIR") or None


def words(rnd, n):
    base = ["", "a", "ab", "abc", "abd", "b", "é", "éa", "日本", "日本語", "😀", "z" * 300, "A", "a b", "\n", "\t"]
    out = list(base)
    while len(out) < n:
        out.append("".join(rnd.choice("abcdé日😀 ") for _ in range(rnd.randint(0, 12))))
    return out


class TextTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP)
        rnd = random.Random(5)
        pool = words(rnd, 3000)
        n = 20000
        cls.text = [rnd.choice(pool) for _ in range(n)]
        cls.ascii = [rnd.choice(["x", "xy", "xyz", "", "q" * 40]) for _ in range(n)]
        cls.nul = [None if i % 7 == 0 else cls.text[i] for i in range(n)]
        cls.path = cls.dir.name + "/t.vcol"
        vt.write_table({"t": cls.text, "a": cls.ascii, "n": cls.nul, "k": np.arange(n)}, cls.path)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def backends(self):
        for be in BACKENDS:
            yield be, vt.Table(self.path, backend=be)

    def test_read_equals_source_on_both_backends(self):
        for be, t in self.backends():
            with t:
                self.assertEqual(t.column("t").tolist(), self.text, be)
                self.assertEqual(t.column("a").tolist(), self.ascii, be)
                self.assertEqual(t.column("n").tolist(), self.nul, be)

    def test_take_decodes_only_the_requested_rows(self):
        rows = np.array([5, 0, 19999, 5, 123, 7])
        for be, t in self.backends():
            with t:
                for name, src in (("t", self.text), ("a", self.ascii), ("n", self.nul)):
                    self.assertEqual(t.take(name, rows).tolist(), [src[i] for i in rows], (be, name))

    def test_fetch_every_distinct_string_and_absent_ones(self):
        probes = sorted(set(self.text))[:400] + ["", "abcd", "zz", "é́", "日", "日本語語", "~", "\x00", "a" * 301]
        for be, t in self.backends():
            with t:
                for s in probes:
                    exp = np.array([i for i, x in enumerate(self.text) if x == s], dtype=np.int64)
                    got = t.fetch({"t": s})
                    self.assertTrue(np.array_equal(got, exp), (be, s))
                self.assertEqual(len(t.fetch({"t": 5})), 0)             # not a string
                exp = np.array([i for i in range(len(self.nul)) if self.nul[i] is None])
                self.assertTrue(np.array_equal(t.fetch({"n": None}), exp))

    @unittest.skipUnless(HAVE_C, "C reader not available")
    def test_c_text_find_matches_a_linear_search(self):
        with vcol9_fast.CoreC(self.path) as r:
            i = r.idx["t"]
            table = sorted(set(self.text))
            for s in table[:300] + ["", "zzzz", "aa", "ab\x01"]:
                got = r.text_find(i, s.encode())
                self.assertEqual(got, table.index(s) if s in table else -1, s)
            self.assertEqual(r.text_find(i, b""), table.index(""))

    @unittest.skipUnless(HAVE_C, "C reader not available")
    def test_strings_survive_closing_the_file(self):
        with vt.Table(self.path, backend="c") as t:
            col = t.column("t")
            t.strings(t.r.idx["t"])
        self.assertEqual(col.tolist(), self.text)

    @unittest.skipUnless(HAVE_C, "C reader not available")
    def test_text_table_rejects_a_corrupt_table(self):
        b = bytearray(open(self.path, "rb").read())
        with vcol9_fast.CoreC(self.path) as r:
            e = r.ext[r.idx["a"]]
        self.assertGreater(e["count"], 0)
        # flip bits across the file: the reader must either fail or return the original strings, never garbage
        rnd = random.Random(3)
        bad = self.dir.name + "/bad.vcol"
        for _ in range(40):
            c = bytearray(b)
            c[rnd.randrange(len(c))] ^= 1 << rnd.randrange(8)
            open(bad, "wb").write(c)
            try:
                with vt.Table(bad, backend="c") as t:
                    got = t.column("t").tolist()
            except Exception:
                continue
            self.assertEqual(got, self.text)


if __name__ == "__main__":
    unittest.main()
