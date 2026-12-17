"""Seed inputs for fuzz/fuzz_engine: python tests/make_engine_fuzz_seeds.py DIR  (a dataset with one segment, and two lock files). See fuzz/fuzz_engine.c for the input format."""
import ctypes
import glob
import os
import shutil
import struct
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from vcol import fast  # noqa: E402


def main(out):
    os.makedirs(out, exist_ok=True)
    L = fast.lib()
    err = ctypes.create_string_buffer(512)
    with tempfile.TemporaryDirectory() as tmp:
        ds, seg = os.path.join(tmp, "ds").encode(), os.path.join(tmp, "seg.vcol").encode()
        shutil.copy(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "conformance", "numeric.vcol"), seg)
        assert L.v9e_dataset_init(ds, err, 512) == 0, err.value
        v, r = ctypes.c_uint64(), ctypes.c_uint32()
        assert L.v9e_publish(ds, seg, 0, -1, 1000, 10, ctypes.byref(v), ctypes.byref(r), err, 512) == 0, err.value
        man = open(glob.glob(os.path.join(ds.decode(), "MANIFEST-00000002.txt"))[0], "rb").read()
        sg = open(glob.glob(os.path.join(ds.decode(), "seg-*.vcol"))[0], "rb").read()
    with open(os.path.join(out, "seed_dataset"), "wb") as f:
        f.write(b"\x00" + struct.pack("<H", len(man)) + man + sg)
    with open(os.path.join(out, "seed_lock_dead_pid"), "wb") as f:
        f.write(b"\x01" + b"4194999\n")
    with open(os.path.join(out, "seed_lock_garbage"), "wb") as f:
        f.write(b"\x01" + b"garbage")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "corpus_e")
