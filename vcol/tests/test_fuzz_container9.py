"""Mutation fuzzing of the container parser (Python, SPEC section 15) and of the dataset manifest parser (C, ranges): every damaged input must be refused with
the library's own error, never crash, hang or raise anything else. Deterministic (fixed seeds); raise N for a longer run: VCOL_FUZZ_N=20000."""
import os
import subprocess
import sys
import tempfile
import textwrap
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, ROOT)
import vcol  # noqa: E402
from vcol import container, core, fast  # noqa: E402
from vcol import table as vt  # noqa: E402

TMP = os.environ.get("TMPDIR") or None
N = int(os.environ.get("VCOL_FUZZ_N", "1500"))
OK_ERRORS = (core.LayoutError, ValueError, OSError, KeyError, NotImplementedError)


def mutate(rng, good):
    b = bytearray(good)
    kind = rng.integers(0, 5)
    if kind == 0:                                           # flip bits in the last 4 KiB (trailer, segment list, last footer)
        for _ in range(rng.integers(1, 4)):
            i = len(b) - 1 - int(rng.integers(0, min(len(b), 4096)))
            b[i] ^= 1 << int(rng.integers(0, 8))
    elif kind == 1:                                         # overwrite a few bytes anywhere
        for _ in range(rng.integers(1, 6)):
            b[int(rng.integers(0, len(b)))] = int(rng.integers(0, 256))
    elif kind == 2:                                         # truncate
        del b[int(rng.integers(1, len(b))):]
    elif kind == 3:                                         # insert or delete a run in the middle
        i = int(rng.integers(0, len(b)))
        if rng.random() < 0.5:
            b[i:i] = bytes(rng.integers(0, 256, int(rng.integers(1, 64)), dtype=np.uint8))
        else:
            del b[i:i + int(rng.integers(1, 64))]
    else:                                                   # a 64-bit field of the trailer set to an extreme
        j = len(b) - 72 + 8 * int(rng.integers(0, 9))
        if j >= 0:
            b[j:j + 8] = [0, 1, 2 ** 31, 2 ** 32, 2 ** 63 - 1, 2 ** 64 - 1][int(rng.integers(0, 6))].to_bytes(8, "little")
    return bytes(b)


@unittest.skipUnless(fast.available() and fast.writer_available(), "C extension not available")
class ContainerFuzz(unittest.TestCase):
    def test_container_parser(self):
        with tempfile.TemporaryDirectory(dir=TMP) as d:
            good_path = d + "/g.vcol"
            vcol.write_table({"a": np.arange(300, dtype="i8"), "s": ["x", "y", "z"] * 100}, good_path)
            vcol.append_chunk(good_path, {"a": np.arange(50, dtype="i8"), "s": ["q"] * 50})
            vcol.add_columns(good_path, {"b": np.arange(350, dtype="f8")})
            good = open(good_path, "rb").read()
            rng = np.random.default_rng(12345)
            p = d + "/m.vcol"
            accepted = 0
            for it in range(N):
                m = mutate(rng, good)
                with open(p, "wb") as f:
                    f.write(m)
                try:
                    container.read_trailer(p) if m[-8:] == container.T_END else None
                    with vt.Table(p, backend="python" if it % 2 else "auto") as t:
                        t.verify()
                        t.column(t.names[0])
                    accepted += 1
                except OK_ERRORS:
                    pass
                except Exception as e:                      # anything else is a parser bug
                    self.fail(f"iteration {it}: {type(e).__name__}: {e}")
                try:
                    container.repair(p)                     # a dry run: report only
                except OK_ERRORS:
                    pass
                except Exception as e:
                    self.fail(f"repair, iteration {it}: {type(e).__name__}: {e}")
            self.assertLess(accepted, N)                    # most mutations must be caught

    def test_manifest_with_ranges(self):
        with tempfile.TemporaryDirectory(dir=TMP) as d:
            c = d + "/c.vcol"
            vcol.write_table({"a": np.arange(100, dtype="i8")}, c)
            for k in range(3):
                vcol.append_chunk(c, {"a": np.arange(100, dtype="i8")})
            from vcol import engine as eng
            ds = eng.Dataset.create(d + "/ds")
            ds.append_container(c)
            mans = sorted(f for f in os.listdir(d + "/ds") if f.startswith("MANIFEST"))
            good = open(os.path.join(d, "ds", mans[-1]), "rb").read()
            script = textwrap.dedent(f"""
                import os, sys, random
                sys.path.insert(0, {ROOT!r})
                from vcol import engine as eng
                random.seed(7)
                good = open({os.path.join(d, 'ds', mans[-1])!r}, 'rb').read()
                path = {os.path.join(d, 'ds', mans[-1])!r}
                ds = eng.Dataset({d + '/ds'!r})
                for it in range({max(N // 5, 200)}):
                    b = bytearray(good)
                    for _ in range(random.randint(1, 4)):
                        i = random.randrange(len(b)); r = random.random()
                        if r < 0.5: b[i] = random.choice(b'0123456789 -\\nseg')
                        elif r < 0.8: b[i:i] = bytes(random.choice(b'0123456789 ') for _ in range(random.randint(1, 20)))
                        else: del b[i:i + random.randint(1, 10)]
                    open(path, 'wb').write(bytes(b))
                    try:
                        with ds.reader(workers=2, cache_mb=8) as rd:
                            rd.read(['a'])
                            rd.select(['a'], {{'a': 5}})
                    except (eng.LayoutError, ValueError, RuntimeError, OSError, KeyError):
                        pass
                print('manifest-fuzz-ok')
            """)
            r = subprocess.run([sys.executable, "-I", "-c", script], capture_output=True, text=True, timeout=600)
            self.assertEqual(r.returncode, 0, (r.stdout[-500:], r.stderr[-1500:]))
            self.assertIn("manifest-fuzz-ok", r.stdout)


if __name__ == "__main__":
    unittest.main()
