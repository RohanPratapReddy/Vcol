import os, sys, shutil, numpy as np
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from vcol import core as proto
import tempfile
T = tempfile.mkdtemp(prefix="vcol9_")
rng = np.random.default_rng(7); n = 150_001
ts = np.cumsum(rng.integers(0, 2_000_000, n)).astype(np.int64) + 1_700_000_000_000_000        # sorted microsecond timestamps
data = {"ts_sorted": ts, "id_sorted_u4": np.arange(n, dtype=np.uint32) * 3 + 5, "desc_i4": (10**9 - np.arange(n) * 7).astype(np.int32),
        "wrap_u1": (np.arange(n) * 37 % 256).astype(np.uint8), "flag01": (rng.random(n) < 0.3).astype(np.uint8), "flagb": rng.random(n) < 0.5,
        "cat12": rng.integers(0, 12, n).astype(np.int64), "cat300": rng.integers(0, 300, n).astype(np.int32), "cat5000": rng.integers(0, 5000, n).astype(np.int64) * 7,
        "noise": rng.random(n), "f4": np.round(rng.random(n) * 100, 1).astype(np.float32), "const": np.full(n, -3, np.int16),
        "neg": rng.integers(-1000, 1000, n).astype(np.int16), "big": rng.integers(0, 2**62, n)}
def brute(preds):
    m = np.ones(n, bool)
    for k, v in preds.items(): m &= data[k] == v
    return np.flatnonzero(m)
def check(r, tag):
    r.verify()
    for k, v in data.items():
        exp = v.astype(np.uint8) if v.dtype == bool else v
        assert np.array_equal(r.column(k), exp), (tag, k)
    for i in rng.integers(0, n, 12):
        for ks in (["ts_sorted"], ["id_sorted_u4"], ["desc_i4"], ["wrap_u1", "flag01"], ["flagb", "cat12"], ["cat300", "cat5000"], ["noise"], ["f4", "cat12"], ["const", "neg"], ["big"]):
            preds = {k: data[k][i].item() for k in ks}
            assert np.array_equal(r.fetch(preds), brute(preds)), (tag, preds)
    rows = np.sort(rng.integers(0, n, 500))
    for k in data:
        exp = (data[k].astype(np.uint8) if data[k].dtype == bool else data[k])[rows]
        assert np.array_equal(r.take(k, rows), exp), (tag, "take", k)
    perm = rng.permutation(n)[:300]
    assert np.array_equal(r.take("ts_sorted", perm), data["ts_sorted"][perm]), (tag, "take unsorted rows")
seen = set()
for allow in (("bss", "delta", "bits"), ("bss", "delta"), ("bits",), ("delta",), ("bss",), ()):
    for level in (6, 19):
        p = f"{T}/a_{'_'.join(allow) or 'none'}_{level}.vcol"; info = proto.build(data, p, level=level, allow=allow)      # one file per case: Windows cannot rewrite a mapped file
        seen |= set(info["encodings"])
        for crc in (True, False):
            with proto.Reader(p, crc=crc) as r: check(r, (allow, level, crc))
        print(f"allow={allow!s:28s} level={level:2d} file={info['file']:>9d}  {info['encodings']}")
p = f"{T}/z.vcol"; info = proto.build(data, p, profile="zero"); seen |= set(info["encodings"])
with proto.Reader(p) as r: check(r, "zero")
print("zero profile file", info["file"], info["encodings"])
print("encoding paths exercised:", sorted(seen))
for must in ("plain", "plain+bss", "delta", "delta+bss", "delta+bitpack", "bitpack", "dict+const", "dict+plain", "dict+plain+bss", "dict+bitpack"):
    assert must in seen, ("never exercised", must)
info = proto.build(data, f"{T}/a.vcol"); good = open(f"{T}/a.vcol", "rb").read()
def bad(name, b):
    open(f"{T}/m.vcol", "wb").write(b)
    try:
        with proto.Reader(f"{T}/m.vcol") as r: r.verify()
        print("  NOT DETECTED:", name); return False
    except proto.LayoutError: return True
ok = [bad("data", bytes(bytearray(good[:info['header'] + 300]) + bytes([good[info['header'] + 300] ^ 1]) + good[info['header'] + 301:])),
      bad("trunc", good[:-1]), bad("append", good + b"\0"), bad("header", bytes([good[0]]) + good[1:60] + bytes([good[60] ^ 1]) + good[61:])]
assert all(ok); print("tamper checks ok"); shutil.rmtree(T, ignore_errors=True); print("all ok")

shutil.rmtree(T, ignore_errors=True)
