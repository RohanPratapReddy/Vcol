"""verify() must use memory for one block, not one column, and must reject every saved fuzz regression input."""
import glob
import os
import subprocess
import sys
import tempfile
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, ROOT)
from vcol import fast as _fast  # noqa: E402
from vcol import table as vt  # noqa: E402

TMP = os.environ.get("TMPDIR", tempfile.gettempdir())
BACKENDS = ("c", "python") if _fast.available() else ("python",)
PROBE = """
import resource, sys
sys.path.insert(0, sys.argv[1])
from vcol import table as vt
unit = 1024 * 1024 if sys.platform == 'darwin' else 1024          # ru_maxrss is in bytes on macOS, kilobytes on Linux
base = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
with vt.Table(sys.argv[2], backend=sys.argv[3]) as t:
    t.verify()
print(base // unit, resource.getrusage(resource.RUSAGE_SELF).ru_maxrss // unit)
"""


class VerifyTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=TMP)
        cls.big = os.path.join(cls.dir.name, "big.vcol")
        rng = np.random.default_rng(3)
        n = 12_000_000                                   # one int64 column is 96 MB decoded and about 15 MB on disk (mapped file pages count in the peak)
        vt.write_table({"a": rng.integers(0, 1000, n), "b": (rng.random(n) < 0.5)}, cls.big, profile="zero")

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    @unittest.skipIf(sys.platform == "win32", "uses the POSIX resource module")
    def test_verify_memory_is_independent_of_column_size(self):
        for be in BACKENDS:
            out = subprocess.run([sys.executable, "-I", "-c", PROBE, ROOT, self.big, be], capture_output=True, text=True, check=True).stdout.split()
            start, peak = int(out[0]), int(out[1])
            self.assertLess(peak - start, 60, f"{be}: verify grew by {peak - start} MB on a 96 MB column")

    def test_saved_fuzz_inputs_are_rejected(self):
        files = sorted(glob.glob(os.path.join(ROOT, "fuzz", "regress", "*.vcol")))
        self.assertTrue(files, "no regression inputs saved")
        for path in files:
            for be in BACKENDS:
                with self.assertRaises(Exception, msg=f"{be} accepted {os.path.basename(path)}"):
                    with vt.Table(path, backend=be) as t:
                        t.verify()


if __name__ == "__main__":
    unittest.main()
