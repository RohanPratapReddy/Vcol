"""The C reader must agree with the Python reader on every conformance vector and reject what it rejects."""
import ctypes
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, ROOT)
from vcol import core as vcol9  # noqa: E402

LIB = os.path.join(ROOT, "vcol", "libvcol9.so")
NAMES = ["numeric", "text_nulls", "logical", "clustered", "raw_blocks"]


class Pred(ctypes.Structure):
    _fields_ = [("col", ctypes.c_uint32), ("is_float", ctypes.c_int), ("i", ctypes.c_int64), ("d", ctypes.c_double)]


def load():
    if not os.path.exists(LIB) or os.path.getmtime(LIB) < os.path.getmtime(os.path.join(ROOT, "native", "vcol9_read.c")):
        if shutil.which("gcc") is None:
            raise unittest.SkipTest("no C compiler")
        subprocess.run(["make", "-C", ROOT, "vcol/libvcol9.so"], check=True, capture_output=True)
    lib = ctypes.CDLL(LIB)
    if not lib.v9_have_zstd():
        raise unittest.SkipTest("libzstd cannot be loaded")
    lib.v9_open_path.restype = ctypes.c_void_p
    lib.v9_open_path.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_size_t]
    lib.v9_close.argtypes = [ctypes.c_void_p]
    lib.v9_nrows.restype = ctypes.c_uint64
    lib.v9_nrows.argtypes = [ctypes.c_void_p]
    lib.v9_ncols.restype = ctypes.c_uint32
    lib.v9_ncols.argtypes = [ctypes.c_void_p]
    lib.v9_col_name.restype = ctypes.c_void_p
    lib.v9_col_name.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32)]
    lib.v9_col_dtype.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
    lib.v9_col_itemsize.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
    lib.v9_read_column.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint64, ctypes.c_char_p, ctypes.c_size_t]
    lib.v9_verify.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t]
    lib.v9_fetch.argtypes = [ctypes.c_void_p, ctypes.POINTER(Pred), ctypes.c_uint32, ctypes.POINTER(ctypes.POINTER(ctypes.c_uint64)),
                             ctypes.POINTER(ctypes.c_uint64), ctypes.c_char_p, ctypes.c_size_t]
    lib.v9_free.argtypes = [ctypes.c_void_p]
    return lib


DT = {1: "i1", 2: "i2", 3: "i4", 4: "i8", 5: "u1", 6: "u2", 7: "u4", 8: "u8", 9: "f4", 10: "f8"}


class CReader:
    def __init__(self, lib, path):
        self.lib, self.err = lib, ctypes.create_string_buffer(256)
        self.h = lib.v9_open_path(path.encode(), 0, self.err, 256)
        if not self.h:
            raise ValueError(self.err.value.decode())
        self.n = lib.v9_nrows(self.h)
        self.names = []
        for i in range(lib.v9_ncols(self.h)):
            ln = ctypes.c_uint32()
            p = lib.v9_col_name(self.h, i, ctypes.byref(ln))
            self.names.append(ctypes.string_at(p, ln.value).decode())

    def close(self):
        self.lib.v9_close(self.h)

    def verify(self):
        if self.lib.v9_verify(self.h, self.err, 256) != 0:
            raise ValueError(self.err.value.decode())

    def column(self, i):
        dt = np.dtype(DT[self.lib.v9_col_dtype(self.h, i)])
        out = np.empty(self.n, dt)
        if self.lib.v9_read_column(self.h, i, out.ctypes.data, out.nbytes, self.err, 256) != 0:
            raise ValueError(self.err.value.decode())
        return out

    def fetch(self, preds):
        arr = (Pred * len(preds))(*preds)
        rows, cnt = ctypes.POINTER(ctypes.c_uint64)(), ctypes.c_uint64()
        if self.lib.v9_fetch(self.h, arr, len(preds), ctypes.byref(rows), ctypes.byref(cnt), self.err, 256) != 0:
            raise ValueError(self.err.value.decode())
        out = np.ctypeslib.as_array(rows, (cnt.value,)).copy() if cnt.value else np.empty(0, np.uint64)
        self.lib.v9_free(rows)
        return out.astype(np.int64)


class CReaderTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.lib = load()

    def test_columns_and_fetch_match_python(self):
        for name in NAMES:
            path = f"{ROOT}/conformance/{name}.vcol"
            c = CReader(self.lib, path)
            try:
                c.verify()
                with vcol9.Reader(path) as r:
                    self.assertEqual(c.names, r.names)
                    for i, nm in enumerate(r.names):
                        a, b = c.column(i), r.column(nm)
                        self.assertEqual(a.dtype, b.dtype)
                        self.assertTrue(np.array_equal(a.view(np.uint8), np.ascontiguousarray(b).view(np.uint8)), (name, nm))
                        vals = np.unique(b)
                        for v in [vals[0], vals[len(vals) // 2], vals[-1]]:
                            p = Pred(i, int(b.dtype.kind == "f"), 0 if b.dtype.kind == "f" else int(v), float(v) if b.dtype.kind == "f" else 0.0)
                            self.assertTrue(np.array_equal(c.fetch([p]), r.fetch({nm: v.item()})), (name, nm, v))
                    # two predicates
                    ints = [i for i, nm in enumerate(r.names) if r.parts[i].dtype.kind in "iu"]
                    if len(ints) >= 2:
                        i, j = ints[0], ints[1]
                        a, b = r.column(r.names[i]), r.column(r.names[j])
                        va, vb = int(a[5]), int(b[5])
                        exp = r.fetch({r.names[i]: va, r.names[j]: vb})
                        got = c.fetch([Pred(i, 0, va, 0.0), Pred(j, 0, vb, 0.0)])
                        self.assertTrue(np.array_equal(got, exp), name)
                    # a value that is not there
                    self.assertEqual(len(c.fetch([Pred(0, 0, 123456789012, 0.0)])), 0)
            finally:
                c.close()

    def test_rejects_every_flipped_byte(self):
        with tempfile.TemporaryDirectory() as d:
            for name in NAMES:
                good = open(f"{ROOT}/conformance/{name}.vcol", "rb").read()
                step = 1 if len(good) < 6000 else 7
                for pos in list(range(0, len(good), step)) + list(range(len(good) - 100, len(good))):
                    b = bytearray(good)
                    b[pos] ^= 1 << (pos % 8)
                    open(f"{d}/m.vcol", "wb").write(b)
                    try:
                        c = CReader(self.lib, f"{d}/m.vcol")
                    except ValueError:
                        continue
                    try:
                        c.verify()
                    except ValueError:
                        continue
                    finally:
                        c.close()
                    self.fail(f"{name}: flip at byte {pos} accepted by the C reader")

    def test_truncation_and_extension(self):
        with tempfile.TemporaryDirectory() as d:
            for name in NAMES:
                good = open(f"{ROOT}/conformance/{name}.vcol", "rb").read()
                for bad in (good[:-1], good[:-72], good[:100], good + b"\0"):
                    open(f"{d}/m.vcol", "wb").write(bad)
                    with self.assertRaises(ValueError):
                        CReader(self.lib, f"{d}/m.vcol")


if __name__ == "__main__":
    unittest.main()
