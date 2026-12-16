import io
import json
import os
import subprocess
import sys
import tempfile
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, ROOT)
from vcol import table as vt  # noqa: E402
from vcol import cli as vcol_cli  # noqa: E402


def run(*args):
    p = subprocess.run([sys.executable, "-m", "vcol", *args], capture_output=True, text=True, cwd=ROOT)
    return p.returncode, p.stdout, p.stderr


class CliTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory(dir=os.environ.get("TMPDIR") or None)
        cls.path = cls.dir.name + "/t.vcol"
        n = 1000
        r = np.random.default_rng(1)
        cls.cols = {"city": ["oslo", "rome", None, "lima"] * 250, "n": r.integers(0, 5, n), "x": np.round(r.random(n) * 10, 1),
                    "ok": r.random(n) < 0.5, "t": np.datetime64("2024-01-01", "s") + np.arange(n).astype("timedelta64[s]")}
        vt.write_table(cls.cols, cls.path, cluster_by="n")

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def test_inspect_and_json(self):
        rc, out, _ = run("inspect", self.path)
        self.assertEqual(rc, 0)
        self.assertIn("VCL9", out)
        self.assertIn("1,000 rows", out)
        self.assertIn("row-permuted", out)
        rc, out, _ = run("inspect", self.path, "--json")
        info = json.loads(out)
        self.assertEqual(info["rows"], 1000)
        self.assertEqual(info["columns"], 5)
        self.assertTrue(info["row_permutation"])

    def test_inspect_sparse_container_and_repair(self):
        import numpy as np
        import vcol
        d = os.path.join(self.dir.name if hasattr(self, "dir") else os.path.dirname(self.path), "cont")
        os.makedirs(d, exist_ok=True)
        p = os.path.join(d, "c.vcol")
        a = np.zeros(200_000)
        rg = np.random.default_rng(3)
        m = rg.random(len(a)) < 0.005
        a[m] = rg.normal(size=int(m.sum())) * 1e3
        vcol.write_table({"x": a, "k": np.arange(200_000, dtype="i8")}, p)
        rc, out, _ = run("inspect", p)
        self.assertEqual(rc, 0)
        self.assertIn("sparse", out)
        self.assertIn("special values in use: Zero", out)
        vcol.append_chunk(p, {"x": a[:100], "k": np.arange(100, dtype="i8")})
        rc, out, _ = run("inspect", p)
        self.assertEqual(rc, 0)
        self.assertIn("container", out)
        rc, out, _ = run("repair", p)
        self.assertEqual(rc, 0)
        self.assertIn(": ok", out)
        good = open(p, "rb").read()
        with open(p, "ab") as f:
            f.write(b"half an append" * 50)
        rc, out, _ = run("repair", p)
        self.assertNotEqual(rc, 0)
        self.assertEqual(open(p, "rb").read(), good + b"half an append" * 50)      # without --fix nothing changes
        rc, out, _ = run("repair", p, "--fix")
        self.assertEqual(rc, 0)
        self.assertEqual(open(p, "rb").read(), good)
        rc, out, _ = run("verify", p)
        self.assertEqual(rc, 0)

    def test_verify_both_readers_and_corruption(self):
        self.assertEqual(run("verify", self.path)[1].strip(), "ok")
        self.assertEqual(run("verify", self.path, "--python")[1].strip(), "ok")
        bad = self.dir.name + "/bad.vcol"
        b = bytearray(open(self.path, "rb").read())
        b[len(b) // 2] ^= 1
        open(bad, "wb").write(b)
        rc, _, err = run("verify", bad)
        self.assertEqual(rc, 1)
        self.assertIn("vcol:", err)
        self.assertEqual(run("verify", self.dir.name + "/missing.vcol")[0], 1)

    def test_dump_where_and_formats(self):
        rc, out, _ = run("dump", self.path, "--where", "city=lima", "--where", "n=3", "--columns", "city,n", "--row-id")
        self.assertEqual(rc, 0)
        lines = out.strip().split("\n")
        self.assertEqual(lines[0], "_row,city,n")
        exp = [i for i in range(1000) if self.cols["city"][i] == "lima" and self.cols["n"][i] == 3]
        self.assertEqual([int(l.split(",")[0]) for l in lines[1:]], exp)
        rc, out, _ = run("dump", self.path, "--where", "city=null", "--format", "jsonl", "--limit", "3", "--columns", "city,ok")
        recs = [json.loads(l) for l in out.strip().split("\n")]
        self.assertEqual(len(recs), 3)
        self.assertTrue(all(r["city"] is None for r in recs))
        rc, out, _ = run("dump", self.path, "--columns", "t,x", "--limit", "2")
        self.assertEqual(out.strip().split("\n")[1], f"2024-01-01T00:00:00,{self.cols['x'][0]}")

    def test_full_dump_matches_source_order(self):
        buf = io.StringIO()
        total = vcol_cli.dump(self.path, ["n", "city"], [], "csv", None, False, buf)
        self.assertEqual(total, 1000)
        rows = [l.split(",") for l in buf.getvalue().strip().split("\n")[1:]]
        self.assertEqual([int(r[0]) for r in rows], [int(x) for x in self.cols["n"]])
        self.assertEqual([r[1] for r in rows], ["" if c is None else c for c in self.cols["city"]])

    def test_usage_errors(self):
        self.assertEqual(run("dump", self.path, "--columns", "nope")[0], 1)
        self.assertEqual(run("dump", self.path, "--where", "bad")[0], 1)
        self.assertEqual(run("bogus")[0], 2)


if __name__ == "__main__":
    unittest.main()
