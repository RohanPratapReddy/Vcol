"""Fixes from the audit in docs/VULNERABILITIES.md: lock files of live holders, segment names, temporary file names, spreadsheet formulas, the automatic build."""
import csv
import os
import shutil
import sys
import tempfile
import time
import unittest

import numpy as np

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
sys.path.insert(0, ROOT)
from vcol import _files, engine as eng, fast  # noqa: E402
from vcol import convert  # noqa: E402

TMP = os.environ.get("TMPDIR") or None


class Hardening(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(dir=TMP)

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def _try_lock(self, content, age):
        ds = eng.Dataset.create(os.path.join(self.dir, "ds%d" % int(time.time() * 1e6)))
        lock = os.path.join(ds.path, ".lock")
        with open(lock, "w") as f:
            f.write(content)
        t = time.time() - age
        os.utime(lock, (t, t))
        with eng.transaction() as txn:
            try:
                txn.lock(ds, 0.3)
                return True
            except Exception:
                return False

    @unittest.skipUnless(fast.available(), "C library not available")
    def test_a_live_holder_keeps_its_lock_however_old(self):
        self.assertFalse(self._try_lock("1:0:aa", 700))                 # pid 1 is alive: not stolen after 10 minutes

    @unittest.skipUnless(fast.available(), "C library not available")
    def test_dead_or_unreadable_holders_are_replaced(self):
        self.assertTrue(self._try_lock("4194999:0:aa", 0))              # no such process
        self.assertTrue(self._try_lock("garbage", 700))                 # no pid and old
        self.assertFalse(self._try_lock("garbage", 0))                  # no pid but fresh: wait

    def test_temp_names_are_unpredictable_and_distinct(self):
        names = {_files.temp_path("x.vcol", "tmp") for _ in range(200)}
        self.assertEqual(len(names), 200)
        for n in names:
            self.assertRegex(n, r"^x\.vcol\.tmp\d+\.[0-9a-f]{16}$")

    def test_no_predictable_temp_name_is_left_in_the_python_layer(self):
        for f in ("convert.py", "table.py", "container.py", "sign.py"):
            src = open(os.path.join(ROOT, "vcol", f)).read()
            self.assertNotIn("getpid()}", src, f)

    def test_formula_escaping(self):
        try:
            import pyarrow  # noqa: F401
        except ImportError:
            self.skipTest("pyarrow not installed")
        from vcol import table as vt
        src = os.path.join(self.dir, "f.vcol")
        vt.write_table({"=cmd": np.array(["=HYPERLINK(\"http://x\")", "+1+1", "@SUM(A1)", "-2+3", "plain", "a=b"], dtype=object)}, src)
        raw, safe = os.path.join(self.dir, "raw.csv"), os.path.join(self.dir, "safe.csv")
        convert.from_vcol(src, raw)
        convert.from_vcol(src, safe, escape_formulas=True)
        a = list(csv.reader(open(raw)))
        b = list(csv.reader(open(safe)))
        self.assertEqual(a[0][0], "=cmd")                                 # off by default: the data is written as it is
        self.assertEqual(a[1][0], '=HYPERLINK("http://x")')
        self.assertEqual(b[0][0], "'=cmd")
        self.assertEqual([r[0] for r in b[1:]], ["'=HYPERLINK(\"http://x\")", "'+1+1", "'@SUM(A1)", "'-2+3", "plain", "a=b"])

    def test_autobuild_is_refused_for_a_writable_tree_and_by_switch(self):
        os.environ["VCOL_NO_AUTOBUILD"] = "1"
        try:
            self.assertIn("VCOL_NO_AUTOBUILD", fast._safe_to_build())
        finally:
            del os.environ["VCOL_NO_AUTOBUILD"]
        if os.name == "posix":
            old = fast.ROOT
            fast.ROOT = self.dir
            os.chmod(self.dir, 0o777)
            try:
                self.assertIn("writable", fast._safe_to_build())
            finally:
                fast.ROOT = old


if __name__ == "__main__":
    unittest.main()
