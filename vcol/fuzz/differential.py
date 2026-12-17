"""Differential attack on the two readers: take a valid file, mutate its header or master table, RE-SEAL every checksum (so the checksum gate does not hide the
change), and require that the C reader and the pure-Python reference reader reach the same verdict (accept or reject) and that neither crashes or allocates without
bound. A disagreement means one reader is looser than the specification, which is where parser bugs live.

    python fuzz/differential.py WORKDIR [--n 5000] [--seed 1] [files...]        (default files: conformance/*.vcol except container.vcol)
Exit status 1 when a disagreement, crash or timeout was found; the offending files are kept in WORKDIR/findings."""
import argparse
import glob
import hashlib
import json
import os
import random
import struct
import subprocess
import sys
import zlib

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")


def reseal(b):
    """Recomputes the master CRC, the master SHA-256 in the header, the header SHA-256 and the footer CRC. Returns None when the layout is too broken to find them."""
    b = bytearray(b)
    if len(b) < 56 + 32 + 72:
        return None
    ft = len(b) - 72
    fver = struct.unpack_from("<H", b, ft + 4)[0]
    hdr_len, _ds, _de, moff, mlen = struct.unpack_from("<QQQQQ", b, ft + 16)
    if hdr_len < 120 or hdr_len > ft or moff + mlen > ft:
        return None
    csz, psz, xsz = struct.unpack_from("<III", b, 75)
    pos = 87 + (36 if fver >= 3 else 0) + (8 + csz) + (8 + psz) + ((8 + xsz) if xsz else 0)
    if pos + 32 > hdr_len:
        return None
    master = bytes(b[moff:moff + mlen])
    b[pos:pos + 32] = hashlib.sha256(master).digest()
    b[24:56] = hashlib.sha256(bytes(b[56:hdr_len])).digest()
    struct.pack_into("<I", b, ft + 56, zlib.crc32(master))
    struct.pack_into("<I", b, ft + 60, zlib.crc32(bytes(b[ft:ft + 60])))
    return bytes(b)


def mutate(b, rnd):
    ft = len(b) - 72
    hdr_len = struct.unpack_from("<Q", b, ft + 16)[0]
    moff, mlen = struct.unpack_from("<QQ", b, ft + 40)
    regions = [(56, min(hdr_len, ft)), (moff, min(moff + mlen, ft))]
    out = bytearray(b)
    for _ in range(rnd.choice((1, 1, 1, 2, 3, 6))):
        lo, hi = rnd.choice(regions)
        if hi - lo < 8:
            continue
        p = rnd.randrange(lo, hi - 8)
        k = rnd.randrange(8)
        if k == 0:
            out[p] ^= 1 << rnd.randrange(8)
        elif k == 1:
            out[p] = rnd.randrange(256)
        elif k == 2:
            struct.pack_into("<I", out, p, rnd.choice((0, 1, 2, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, rnd.getrandbits(32))))
        elif k == 3:
            struct.pack_into("<Q", out, p, rnd.choice((0, 1, 2**31, 2**32, 2**63 - 1, 2**63, 2**64 - 1, rnd.getrandbits(64), rnd.getrandbits(20))))
        elif k == 4:
            v = struct.unpack_from("<I", out, p)[0]
            struct.pack_into("<I", out, p, (v + rnd.choice((-1, 1, -8, 8))) & 0xFFFFFFFF)
        elif k == 5:
            q = rnd.randrange(lo, hi - 8)
            out[p:p + 8], out[q:q + 8] = out[q:q + 8], out[p:p + 8]
        elif k == 6:
            n = rnd.randrange(1, 9)
            out[p:p + n] = bytes(n)
        else:
            out[p:p + 8] = b"\xff" * 8
    return bytes(out)


CHILD = r'''
import json, os, resource, sys
resource.setrlimit(resource.RLIMIT_AS, (3 << 30, 3 << 30))
sys.path.insert(0, %r)
from vcol import table as vt, core
out = []
for p in sys.argv[1:]:
    r = {}
    for be in ("c", "python"):
        try:
            with vt.Table(p, backend=be) as t:
                t.verify()
            r[be] = "ok"
        except MemoryError:
            r[be] = "MEMORY"
        except Exception as e:
            r[be] = "err"
    out.append(r)
    sys.stdout.write(json.dumps(r) + "\n"); sys.stdout.flush()
''' % ROOT


def run_batch(paths, timeout):
    p = subprocess.run([sys.executable, "-I", "-c", CHILD] + paths, capture_output=True, text=True, timeout=timeout)
    lines = [json.loads(x) for x in p.stdout.splitlines() if x.startswith("{")]
    return p.returncode, lines, p.stderr[-300:]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("work")
    ap.add_argument("--n", type=int, default=2000)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--batch", type=int, default=50)
    ap.add_argument("files", nargs="*")
    a = ap.parse_args()
    files = a.files or [f for f in sorted(glob.glob(os.path.join(ROOT, "conformance", "*.vcol"))) if "container" not in f]
    os.makedirs(os.path.join(a.work, "findings"), exist_ok=True)
    rnd = random.Random(a.seed)
    stats = {"both_ok": 0, "both_err": 0, "disagree": 0, "crash": 0, "memory": 0}
    done = 0
    while done < a.n:
        batch = []
        for k in range(a.batch):
            src = rnd.choice(files)
            data = open(src, "rb").read()
            m = reseal(mutate(data, rnd)) if rnd.random() < 0.97 else mutate(data, rnd)
            if m is None:
                continue
            p = os.path.join(a.work, "m%d.vcol" % k)
            with open(p, "wb") as f:
                f.write(m)
            batch.append(p)
        try:
            rc, res, err = run_batch(batch, 600)
        except subprocess.TimeoutExpired:
            rc, res, err = -999, [], "timeout"
        if rc != 0 or len(res) != len(batch):
            bad = batch[len(res)] if len(res) < len(batch) else batch[0]
            stats["crash"] += 1
            keep = os.path.join(a.work, "findings", "crash-%d-%d.vcol" % (a.seed, done))
            os.replace(bad, keep)
            print("CRASH/TIMEOUT rc=%s file=%s stderr=%s" % (rc, keep, err.strip()[-200:]))
        for p, r in zip(batch, res):
            if "MEMORY" in r.values():
                stats["memory"] += 1
                keep = os.path.join(a.work, "findings", "mem-%d-%d.vcol" % (a.seed, done))
                os.replace(p, keep)
                print("MEMORY", keep, r)
            elif r["c"] != r["python"]:
                stats["disagree"] += 1
                keep = os.path.join(a.work, "findings", "disagree-%s-%d-%d.vcol" % (r["c"], a.seed, done))
                os.replace(p, keep)
                print("DISAGREE c=%s python=%s %s" % (r["c"], r["python"], keep))
            elif r["c"] == "ok":
                stats["both_ok"] += 1
            else:
                stats["both_err"] += 1
            done += 1
    print(json.dumps(stats))
    return 1 if (stats["disagree"] or stats["crash"] or stats["memory"]) else 0


if __name__ == "__main__":
    sys.exit(main())
