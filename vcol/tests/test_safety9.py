"""Settings for files from untrusted sources: the cap on a decoded column, reading without memory mapping, and pinning libzstd."""
import os
import subprocess
import sys
import tempfile
import unittest

import numpy as np

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
sys.path.insert(0, ROOT)
import vcol  # noqa: E402
from vcol import core, fast  # noqa: E402

TMP = os.environ.get("TMPDIR") or None
HAVE = fast.available() and fast.writer_available()
N = 100_000


def child(code, env=None, path=None):
    e = dict(os.environ, **(env or {}))
    return subprocess.run([sys.executable, "-I", "-c", "import sys; sys.path.insert(0, %r)\n%s" % (ROOT, code), path or ""], env=e, capture_output=True, text=True)


@unittest.skipUnless(HAVE, "C extension not available")
class Safety(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP, ignore_cleanup_errors=True)
        cls.path = os.path.join(cls.dir.name, "t.vcol")
        vcol.write_table({"a": np.arange(N, dtype=np.int64), "s": np.array(["x%d" % (i % 40) for i in range(N)], dtype=object)}, cls.path)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def tearDown(self):
        vcol.configure(limit=1 << 32, mmap=True)

    def test_defaults_and_validation(self):
        self.assertEqual(vcol.configure(), {"limit": core.LIMIT_BYTES, "mmap": not core.NO_MMAP})
        for bad in (0, -5, 1.5, True):
            with self.assertRaises(ValueError):
                vcol.configure(limit=bad)

    def test_cap_stops_a_column_in_the_c_reader(self):
        vcol.configure(limit=N * 8 - 1)                        # one byte short of the int64 column
        with vcol.Table(self.path, backend="c") as t:
            with self.assertRaisesRegex(Exception, "size limit"):
                t.read_all(["a"])
        vcol.configure(limit=N * 8)
        with vcol.Table(self.path, backend="c") as t:
            self.assertEqual(t.read_all(["a"])["a"].tolist(), list(range(N)))

    def test_cap_stops_a_column_in_the_python_reader(self):
        vcol.configure(limit=N * 8 - 1)
        with core.Reader(self.path) as r:
            with self.assertRaisesRegex(core.LayoutError, "size limit"):
                r.column(r.names[0])
        vcol.configure(limit=N * 8)
        with core.Reader(self.path) as r:
            self.assertEqual(len(r.column(r.names[0])), N)

    def test_cap_covers_dictionaries(self):
        """V01: a dictionary is as large as `entries * itemsize`, which a hostile file makes far bigger than the file; it must obey the cap like a column."""
        merge = os.path.join(ROOT, "conformance", "merge.vcol")
        vcol.configure(limit=16)
        refused = 0
        try:
            with vcol.Table(merge, backend="c") as t:
                for name in t.names:
                    try:
                        t.take(name, np.array([0]))
                    except Exception as e:
                        self.assertIn("size limit", str(e))
                        refused += 1
        except Exception as e:                                   # a dictionary decoded while opening is refused as well
            self.assertIn("size limit", str(e))
            refused += 1
        self.assertGreater(refused, 0)
        vcol.configure(limit=1 << 32)
        with vcol.Table(merge, backend="c") as t:
            for name in t.names:
                t.take(name, np.array([0]))

    def test_untrusted_profile(self):
        self.assertEqual(vcol.untrusted(), {"limit": 256 << 20, "mmap": False})

    def test_no_mmap_reads_what_mmap_reads(self):
        with vcol.Table(self.path) as t:
            want = t.read_all()
        vcol.configure(mmap=False)
        for backend in ("c", "python"):
            with vcol.Table(self.path, backend=backend) as t:
                t.verify()
                got = t.read_all()
                self.assertEqual(got["a"].tolist(), want["a"].tolist())
                self.assertEqual(list(got["s"]), list(want["s"]))
                self.assertEqual(t.fetch({"a": 77}).tolist(), [77])

    def test_a_private_copy_survives_truncation(self):
        copy = os.path.join(self.dir.name, "trunc.vcol")
        with open(self.path, "rb") as f, open(copy, "wb") as g:
            g.write(f.read())
        vcol.configure(mmap=False)
        for backend in ("c", "python"):
            with vcol.Table(copy, backend=backend) as t:
                if os.name == "nt":                              # a file cannot be shortened under an open handle there; the copy is already in memory
                    pass
                else:
                    fd = os.open(copy, os.O_WRONLY)
                    os.ftruncate(fd, 100)
                    os.close(fd)
                self.assertEqual(t.read_all(["a"])["a"][:3].tolist(), [0, 1, 2])
                self.assertEqual(t.take("a", np.array([5, 99_999])).tolist(), [5, 99_999])
            with open(self.path, "rb") as f, open(copy, "wb") as g:
                g.write(f.read())

    def test_environment_variables(self):
        code = "import vcol\nt = vcol.Table(sys.argv[1], backend='c')\nprint(len(t.read_all(['a'])['a']))"
        r = child(code, {"VCOL_LIMIT_MB": "100"}, self.path)
        self.assertEqual((r.returncode, r.stdout.strip()), (0, str(N)), r.stderr)
        code2 = "import vcol\nvcol.configure(limit=1000)\nt = vcol.Table(sys.argv[1], backend='c')\nt.read_all(['a'])"
        r = child(code2, None, self.path)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("size limit", r.stderr)
        r = child("import vcol\nt = vcol.Table(sys.argv[1], backend='c')\nt.verify()\nprint('ok')", {"VCOL_NO_MMAP": "1"}, self.path)
        self.assertEqual((r.returncode, r.stdout.strip()), (0, "ok"), r.stderr)

    @unittest.skipIf(sys.platform == "win32", "Windows links libzstd statically")
    @unittest.skipIf(os.environ.get("VCOL_STATIC_ZSTD") == "1", "this build links libzstd statically")
    def test_pinned_zstd_library(self):
        r = child("import vcol\nvcol.Table(sys.argv[1], backend='c').verify()\nprint('ok')", {"VCOL_ZSTD_LIBRARY": os.path.join(self.dir.name, "no-such-libzstd.so")}, self.path)
        self.assertNotEqual(r.returncode, 0)                    # nothing else is tried when a library is pinned

    def test_cli_flags(self):
        from vcol import cli
        for flags in (["--untrusted"], ["--limit-mb", "512"]):
            self.assertEqual(cli.main(flags + ["verify", self.path]) or 0, 0)


if __name__ == "__main__":
    unittest.main()
