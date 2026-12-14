"""
vcol_py.py — Thin, Type-Safe Python Wrapper for libvcol_core.so (C11)
=====================================================================
Includes:
  1. VcolCReader (VCL7):
       - Zero-RCE mmap reader with strict ctypes bindings
       - query_and(): fast full-result query
       - query_stream(): C11 pread() + POSIX_FADV_DONTNEED streaming iterator
         with dynamic autoscaling & autoshrinking stream window (VcolStreamTuner)
  2. VcolStreamWriter & VcolStreamReader (VCL8 Multi-Row-Group Streaming):
       - Streams multi-GB datasets directly to disk with flat bounded RAM
       - Autoscales/autoshrinks Row-Group batch sizes based on live /proc/meminfo
         available RAM and EWMA batch latency
       - Prunes entire Row Groups via min/max directory stats before touching disk
"""

from __future__ import annotations

import ctypes
import io
import zlib
import os
import subprocess
from typing import Any, Generator, Iterator

import numpy as np

from vcol_format import (
    TRANSFORM_KINDS,
    FLAG_PARQUET,
    PREFIX_SIZE,
    TRAILER_SIZE,
    VcolFormatError,
    build_footer,
    parse_footer,
)
from volumetric_engine import (
    CODEC_NONE,
    NoMatch,
    _eq,
    split_null_predicates,
    translate_predicates,
    unesc_text,
    CODEC_ZSTD,
    DecomposingVolumetricEngine,
    HAS_PYARROW,
    VcolReaderBase,
    assemble_vcol_bytes,
    build_vcol_parts,
)

if HAS_PYARROW:
    import pyarrow.parquet as pq


# =====================================================================
# 1. C Struct Mirror & Auto-Compile Loader
# =====================================================================

class _CStreamTuner(ctypes.Structure):
    _fields_ = [
        ("min_window_bytes", ctypes.c_uint64),
        ("max_window_bytes", ctypes.c_uint64),
        ("current_window_bytes", ctypes.c_uint64),
        ("target_batch_us", ctypes.c_uint64),
        ("ewma_batch_us", ctypes.c_double),
        ("mem_high_water_pct", ctypes.c_double),
        ("mem_low_water_pct", ctypes.c_double),
        ("last_mem_avail_bytes", ctypes.c_uint64),
        ("last_mem_total_bytes", ctypes.c_uint64),
        ("batches_processed", ctypes.c_uint64),
    ]


class _CPred(ctypes.Structure):
    """Mirror of VcolPred (vcol_read.h)."""
    _fields_ = [
        ("column", ctypes.c_void_p), ("column_len", ctypes.c_uint32), ("kind", ctypes.c_int32),
        ("i", ctypes.c_int64), ("u", ctypes.c_uint64), ("d", ctypes.c_double),
        ("s", ctypes.c_void_p), ("slen", ctypes.c_uint64),
    ]


class _CTransformInfo(ctypes.Structure):
    """Mirror of VcolTransformInfo (vcol_read.h)."""
    _fields_ = [("kind", ctypes.c_int32), ("param", ctypes.c_uint32), ("nsub", ctypes.c_uint32),
                ("scale_exp", ctypes.c_uint32), ("nullable", ctypes.c_int32)]


P_INT, P_UINT, P_FLOAT, P_TEXT = 0, 1, 2, 3


def _load_c_lib() -> ctypes.CDLL:
    here = os.path.dirname(os.path.abspath(__file__))
    so_path = os.path.join(here, "libvcol_core.so")
    c_path = os.path.join(here, "vcol_core.c")
    h_path = os.path.join(here, "vcol_core.h")
    srcs = [c_path] + [os.path.join(here, n) for n in ("vcol_read.c", "vcol_read.h")]

    # Auto-compile (or recompile if vcol_core.c / vcol_core.h is newer than .so)
    needs_build = not os.path.exists(so_path)
    if not needs_build and os.path.exists(c_path):
        so_mtime = os.path.getmtime(so_path)
        if any(os.path.exists(s) and os.path.getmtime(s) > so_mtime for s in srcs + [h_path]):
            needs_build = True

    if needs_build:
        if not os.path.exists(c_path):
            raise FileNotFoundError(f"Missing C source: {c_path}")
        cmd = ["gcc", "-O3", "-shared", "-fPIC", "-Wall", "-Wextra", "-Werror", c_path, os.path.join(here, "vcol_read.c"),
               "-o", so_path, "-ldl", "-lz", "-lm"]
        res = subprocess.run(cmd, capture_output=True, text=True)
        if res.returncode != 0:
            raise RuntimeError(f"Failed to compile vcol_core.c:\n{res.stderr}")

    lib = ctypes.CDLL(so_path)

    # System Memory & Dynamic Tuner
    lib.vcol_get_system_memory.argtypes = [ctypes.POINTER(ctypes.c_uint64), ctypes.POINTER(ctypes.c_uint64)]
    lib.vcol_get_system_memory.restype = ctypes.c_int

    lib.vcol_tuner_init.argtypes = [
        ctypes.POINTER(_CStreamTuner),
        ctypes.c_uint64, ctypes.c_uint64, ctypes.c_uint64,
        ctypes.c_double, ctypes.c_double,
    ]
    lib.vcol_tuner_init.restype = None

    lib.vcol_tuner_update.argtypes = [ctypes.POINTER(_CStreamTuner), ctypes.c_uint64, ctypes.c_uint64]
    lib.vcol_tuner_update.restype = ctypes.c_uint64

    lib.vcol_tuner_recommend_rows.argtypes = [
        ctypes.POINTER(_CStreamTuner), ctypes.c_uint64, ctypes.c_uint64, ctypes.c_uint64,
    ]
    lib.vcol_tuner_recommend_rows.restype = ctypes.c_uint64

    # VCL5 Lifecycle & Accessors
    lib.vcol_open.argtypes = [ctypes.c_char_p, ctypes.POINTER(ctypes.c_int)]
    lib.vcol_open.restype = ctypes.c_void_p

    lib.vcol_open_at.argtypes = [ctypes.c_char_p, ctypes.c_uint64, ctypes.c_uint64, ctypes.POINTER(ctypes.c_int)]
    lib.vcol_open_at.restype = ctypes.c_void_p

    lib.vcol_close.argtypes = [ctypes.c_void_p]
    lib.vcol_close.restype = None

    lib.vcol_get_header_ptr.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint64)]
    lib.vcol_get_header_ptr.restype = ctypes.c_void_p

    lib.vcol_get_data_ptr.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_uint64]
    lib.vcol_get_data_ptr.restype = ctypes.c_void_p

    lib.vcol_get_file_size.argtypes = [ctypes.c_void_p]
    lib.vcol_get_file_size.restype = ctypes.c_uint64

    lib.vcol_get_backend_flag.argtypes = [ctypes.c_void_p]
    lib.vcol_get_backend_flag.restype = ctypes.c_uint8

    lib.vcol_get_codec_flag.argtypes = [ctypes.c_void_p]
    lib.vcol_get_codec_flag.restype = ctypes.c_uint8

    # VCL5 Single-File Writer
    lib.vcol_write_file.argtypes = [
        ctypes.c_char_p, ctypes.c_uint8, ctypes.c_uint8,
        ctypes.c_void_p, ctypes.c_uint64,
        ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(ctypes.c_uint64), ctypes.c_uint64,
    ]
    lib.vcol_write_file.restype = ctypes.c_int64

    # VCL6 Streaming Multi-Row-Group Writer & Directory Reader
    lib.vcol_rg_writer_open.argtypes = [ctypes.c_char_p, ctypes.c_uint64, ctypes.c_uint64, ctypes.c_uint64]
    lib.vcol_rg_writer_open.restype = ctypes.c_void_p

    lib.vcol_rg_writer_append_blob.argtypes = [
        ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint64,
        ctypes.POINTER(ctypes.c_uint64), ctypes.POINTER(ctypes.c_uint64),
    ]
    lib.vcol_rg_writer_append_blob.restype = ctypes.c_int64

    lib.vcol_rg_writer_finalize.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint64]
    lib.vcol_rg_writer_finalize.restype = ctypes.c_int64

    lib.vcol_rg_writer_abort.argtypes = [ctypes.c_void_p]
    lib.vcol_rg_writer_abort.restype = None

    lib.vcol_rg_read_directory.argtypes = [
        ctypes.c_char_p, ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(ctypes.c_uint64),
    ]
    lib.vcol_rg_read_directory.restype = ctypes.c_int64

    lib.vcol_free_buffer.argtypes = [ctypes.c_void_p]
    lib.vcol_free_buffer.restype = None

    # Dynamic Disk-Streaming Read Cursor
    lib.vcol_stream_open.argtypes = [
        ctypes.c_char_p, ctypes.c_uint8, ctypes.c_uint32,
        ctypes.POINTER(ctypes.c_uint64), ctypes.POINTER(ctypes.c_uint64),
        ctypes.POINTER(ctypes.c_uint32), ctypes.POINTER(ctypes.c_uint32), ctypes.POINTER(ctypes.c_uint32),
        ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint8),
        ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32), ctypes.POINTER(ctypes.c_uint32),
        ctypes.c_uint64, ctypes.c_uint64, ctypes.c_uint64,
    ]
    lib.vcol_stream_open.restype = ctypes.c_void_p

    lib.vcol_stream_next_zc.argtypes = [
        ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint32), ctypes.c_uint64,
        ctypes.POINTER(ctypes.c_uint64), ctypes.POINTER(ctypes.c_uint64),
    ]
    lib.vcol_stream_next_zc.restype = ctypes.c_int64

    lib.vcol_stream_close.argtypes = [ctypes.c_void_p]
    lib.vcol_stream_close.restype = None

    # Fast C Primitives & Chunk Scanner
    lib.vcol_pack_nibbles.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_void_p]
    lib.vcol_unpack_nibbles.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_void_p]
    lib.vcol_bss_encode.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_uint32, ctypes.c_void_p]
    lib.vcol_bss_decode.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_uint32, ctypes.c_void_p]

    lib.vcol_filter_chunk_zc.argtypes = [
        ctypes.c_void_p, ctypes.c_uint64, ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint8),
        ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32), ctypes.POINTER(ctypes.c_uint32),
        ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32), ctypes.c_uint64,
    ]
    lib.vcol_filter_chunk_zc.restype = ctypes.c_int64

    lib.vcol_bsearch_u8.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_uint8]
    lib.vcol_bsearch_u8.restype = ctypes.c_int64
    lib.vcol_bsearch_u16.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_uint16]
    lib.vcol_bsearch_u16.restype = ctypes.c_int64
    lib.vcol_bsearch_u32.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_uint32]
    lib.vcol_bsearch_u32.restype = ctypes.c_int64
    lib.vcol_bsearch_i64.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_int64]
    lib.vcol_bsearch_i64.restype = ctypes.c_int64
    lib.vcol_bsearch_f64.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_double]
    lib.vcol_bsearch_f64.restype = ctypes.c_int64

    lib.vcolf_open.argtypes = [ctypes.c_char_p, ctypes.c_uint64, ctypes.c_uint64, ctypes.c_uint64,
                               ctypes.c_char_p, ctypes.c_size_t]
    lib.vcolf_open.restype = ctypes.c_void_p
    lib.vcolf_close.argtypes = [ctypes.c_void_p]
    lib.vcolf_close.restype = None
    lib.vcolf_query.argtypes = [ctypes.c_void_p, ctypes.POINTER(_CPred), ctypes.c_uint32,
                                ctypes.POINTER(ctypes.POINTER(ctypes.c_uint32)), ctypes.c_char_p, ctypes.c_size_t]
    lib.vcolf_query.restype = ctypes.c_int64
    lib.vcolf_to_original.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint64, ctypes.c_char_p, ctypes.c_size_t]
    lib.vcolf_to_original.restype = ctypes.c_int
    lib.vcolf_fetch.argtypes = lib.vcolf_query.argtypes
    lib.vcolf_fetch.restype = ctypes.c_int64
    lib.vcolf_transform_index.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_uint32]
    lib.vcolf_transform_index.restype = ctypes.c_int32
    lib.vcolf_transform_info.argtypes = [ctypes.c_void_p, ctypes.c_int32, ctypes.POINTER(_CTransformInfo)]
    lib.vcolf_transform_info.restype = ctypes.c_int
    lib.vcolf_transform_sub_name.argtypes = [ctypes.c_void_p, ctypes.c_int32, ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32)]
    lib.vcolf_transform_sub_name.restype = ctypes.c_void_p
    lib.vcolf_free_rows.argtypes = [ctypes.c_void_p]
    lib.vcolf_free_rows.restype = None

    return lib


_LIB = _load_c_lib()


def get_system_memory_mb() -> tuple[float, float]:
    """Returns (available_MB, total_MB) via C11 /proc/meminfo probe."""
    avail = ctypes.c_uint64(0)
    total = ctypes.c_uint64(0)
    _LIB.vcol_get_system_memory(ctypes.byref(avail), ctypes.byref(total))
    return avail.value / (1024.0 * 1024.0), total.value / (1024.0 * 1024.0)


class DynamicStreamTuner:
    """Python wrapper around C11 VcolStreamTuner (AIMD autoscaling & autoshrinking)."""
    def __init__(
        self,
        min_window_bytes: int = 64 * 1024,
        max_window_bytes: int = 32 * 1024 * 1024,
        target_batch_us: int = 15_000,
        mem_high_water_pct: float = 75.0,
        mem_low_water_pct: float = 55.0,
    ):
        self._c = _CStreamTuner()
        _LIB.vcol_tuner_init(
            ctypes.byref(self._c),
            min_window_bytes, max_window_bytes, target_batch_us,
            mem_high_water_pct, mem_low_water_pct,
        )

    @property
    def current_window_bytes(self) -> int:
        return int(self._c.current_window_bytes)

    @property
    def mem_avail_mb(self) -> float:
        return float(self._c.last_mem_avail_bytes) / (1024.0 * 1024.0)

    def update(self, last_batch_bytes: int, last_batch_us: int) -> int:
        return int(_LIB.vcol_tuner_update(ctypes.byref(self._c), last_batch_bytes, last_batch_us))

    def recommend_rows(self, est_bytes_per_row: int, min_rows: int = 10_000, max_rows: int = 1_000_000) -> int:
        return int(_LIB.vcol_tuner_recommend_rows(ctypes.byref(self._c), est_bytes_per_row, min_rows, max_rows))


# =====================================================================
# =====================================================================
# 2. C-Backed VCL7 Single-File Writer (save_vcol_c)
# =====================================================================

def save_vcol_c(engine: DecomposingVolumetricEngine, filepath: str, zero_copy: bool = False) -> int:
    path_bytes = filepath.encode("utf-8")

    if engine.active_backend == "parquet" and engine.parquet_bytes is not None:
        pq_buf = engine.parquet_bytes
        ptrs = (ctypes.c_void_p * 1)(ctypes.cast(ctypes.c_char_p(pq_buf), ctypes.c_void_p))
        lens = (ctypes.c_uint64 * 1)(len(pq_buf))
        written = _LIB.vcol_write_file(path_bytes, FLAG_PARQUET, CODEC_ZSTD, None, 0, ptrs, lens, 1)
        if written < 0:
            raise OSError(f"vcol_write_file (parquet) failed with code {written}")
        return int(written)

    parts = build_vcol_parts(engine, zero_copy)
    num_blobs = len(parts.blobs)
    c_ptrs = (ctypes.c_void_p * max(1, num_blobs))()
    c_lens = (ctypes.c_uint64 * max(1, num_blobs))()
    for i, b in enumerate(parts.blobs):
        c_ptrs[i] = ctypes.cast(ctypes.c_char_p(b), ctypes.c_void_p)
        c_lens[i] = len(b)
    hdr_ptr = ctypes.cast(ctypes.c_char_p(parts.header), ctypes.c_void_p)
    written = _LIB.vcol_write_file(path_bytes, 0, parts.codec, hdr_ptr, len(parts.header), c_ptrs, c_lens, num_blobs)
    if written < 0:
        raise OSError(f"vcol_write_file failed with code {written}")
    return int(written)


# =====================================================================
# 3. C-Backed VCL7 Reader (with Dynamic Disk Streaming Cursor!)
# =====================================================================

class VcolCReader(VcolReaderBase):
    """
    mmap reader whose open path (prefix, CRC, full header validation) runs in C.
    Columns are copied out of the mapping, so arrays stay valid after close().
    """
    _ZERO_COPY = False

    def __init__(self, filepath: str, offset: int = 0, length: int = 0):
        """
        Opens a VCL7 file, or - with `offset`/`length` - the VCL7 row group stored at that extent of a
        VCL8 container, without copying it out. `length=0` means "to the end of the file".
        """
        self.filepath = filepath
        self._file_offset = int(offset)
        self._length_arg = int(length)
        self._cfile = None              # None: not opened yet; 0: opening failed (use the Python path)
        self._handle: int | None = None
        self._data = None
        self._pq_table: Any = None
        self._lazy_pending = False

        err = ctypes.c_int(0)
        handle = _LIB.vcol_open_at(filepath.encode("utf-8"), self._file_offset, length, ctypes.byref(err))
        if not handle:
            raise OSError(f"vcol_open failed for {filepath!r} (errno={err.value}); "
                          "file is missing, truncated, corrupt or not VCL7")
        self._handle = handle
        # The C open above already validated the prefix, header CRC and the whole header structure. The Python
        # view of the header (needed for full reads, Arrow output, column_info ...) is built on first use, so a
        # plain equality fetch never pays for it.
        self._lazy_pending = True

    def _ensure_parsed(self) -> None:
        if not self._lazy_pending:
            return
        self._lazy_pending = False
        handle = self._handle
        try:
            file_size = int(_LIB.vcol_get_file_size(handle))
            hl = ctypes.c_uint64(0)
            hptr = _LIB.vcol_get_header_ptr(handle, ctypes.byref(hl))
            head_len = PREFIX_SIZE + int(hl.value)
            self._parse_head(ctypes.string_at(hptr - PREFIX_SIZE, head_len), file_size)
            data_len = self._prefix["data_len"]
            dptr = _LIB.vcol_get_data_ptr(handle, 0, data_len)
            if not dptr:
                raise VcolFormatError("data region out of bounds")
            self._data = memoryview((ctypes.c_char * data_len).from_address(dptr)).cast("B")
            if self.is_parquet:
                self.header = {"version": 7, "backend": "parquet", "codec": "zstd", "zero_rce": True, "engine": "C11"}
                if HAS_PYARROW:
                    self._pq_table = pq.read_table(io.BytesIO(bytes(self._data)))
                return
            self.header["engine"] = "C11"
            self._c_bit_widths = (ctypes.c_uint8 * max(1, len(self._linker_tids)))(
                *[self._table_index_meta[t]["index_bits"] for t in self._linker_tids]
            )
        except BaseException:
            self.close()
            raise

    def __getattr__(self, name: str):
        # Only reached when normal lookup fails: an attribute the lazy header parse would have created.
        if name.startswith("__") or not self.__dict__.get("_lazy_pending", False):
            raise AttributeError(name)
        self._ensure_parsed()
        return object.__getattribute__(self, name)

    def close(self) -> None:
        self._lazy_pending = False
        if getattr(self, "_cfile", 0):
            _LIB.vcolf_close(self._cfile)
            self._cfile = 0
        if getattr(self, "_col_cache", None) is not None:
            self._col_cache.clear()
        self._perm = None
        data = getattr(self, "_data", None)
        if data is not None:
            data.release()
            self._data = None
        if getattr(self, "_handle", None) is not None:
            _LIB.vcol_close(self._handle)
            self._handle = None

    def __enter__(self) -> VcolCReader:
        return self

    def __exit__(self, *args) -> None:
        self.close()

    def __del__(self) -> None:
        self.close()

    def _bss_decode(self, buf: bytes, dtype: np.dtype, count: int) -> np.ndarray:
        out = np.empty(count, dtype=dtype)
        _LIB.vcol_bss_decode(ctypes.cast(ctypes.c_char_p(buf), ctypes.c_void_p), count, dtype.itemsize, out.ctypes.data)
        return out

    # -- C fetch path ---------------------------------------------------
    use_c_query = True              # False forces the pure-Python query path (reference for the tests)

    def _c_file(self):
        h = getattr(self, "_cfile", None)
        if h is None:
            err = ctypes.create_string_buffer(256)
            h = _LIB.vcolf_open(self.filepath.encode("utf-8"), self._file_offset, self._length_arg, 0, err, len(err)) or 0
            self._cfile = h
        return h

    @staticmethod
    def _to_c_preds(mapped: dict[str, Any]):
        """Stored-column predicates -> (VcolPred array, keepalive) or None when a value cannot match anything
        (raises TypeError when it is not a type the C path understands)."""
        arr = (_CPred * len(mapped))()
        keep: list[Any] = []
        for k, (name, val) in enumerate(mapped.items()):
            nb = name.encode("utf-8")
            keep.append(nb)
            p = arr[k]
            p.column = ctypes.cast(ctypes.c_char_p(nb), ctypes.c_void_p)
            p.column_len = len(nb)
            if isinstance(val, (bool, np.bool_)):
                p.kind, p.i = P_INT, int(val)
            elif isinstance(val, (int, np.integer)):
                v = int(val)
                if -(1 << 63) <= v < (1 << 63):
                    p.kind, p.i = P_INT, v
                elif v < (1 << 64):
                    p.kind, p.u = P_UINT, v
                else:
                    return None
            elif isinstance(val, (float, np.floating)):
                p.kind, p.d = P_FLOAT, float(val)
            elif isinstance(val, str):
                try:
                    sb = unesc_text(val).encode("utf-8")
                except UnicodeEncodeError:
                    return None                      # a lone surrogate cannot equal any stored (valid UTF-8) string
                keep.append(sb)
                p.kind, p.s, p.slen = P_TEXT, ctypes.cast(ctypes.c_char_p(sb), ctypes.c_void_p), len(sb)
            else:
                raise TypeError(type(val))
        return arr, keep

    def _c_fetch(self, predicates: dict[str, Any]) -> np.ndarray | None:
        """Complete equality fetch in C without the Python header. None = use the general path."""
        if not self.use_c_query or any(v is None for v in predicates.values()):
            return None
        h = self._c_file()
        if not h:
            return None
        schema: dict[str, tuple[str, list[str]]] = {}
        params: dict[str, int] = {}
        info = _CTransformInfo()
        for col in predicates:
            idx = _LIB.vcolf_transform_index(h, col.encode("utf-8"), len(col.encode("utf-8")))
            if idx < 0:
                raise KeyError(col)
            _LIB.vcolf_transform_info(h, idx, ctypes.byref(info))
            kind = TRANSFORM_KINDS[info.kind]
            if kind in ("float_scaled", "float_scaled_bss"):
                kind = f"{kind}:{10 ** info.scale_exp}"
            subs = []
            ln = ctypes.c_uint32(0)
            for k in range(info.nsub):
                ptr = _LIB.vcolf_transform_sub_name(h, idx, k, ctypes.byref(ln))
                subs.append(ctypes.string_at(ptr, ln.value).decode("utf-8"))
            schema[col] = (kind, subs)
            params[col] = info.param
        try:
            mapped = translate_predicates(predicates, schema, params)
        except NoMatch:
            return np.array([], dtype=np.uint32)
        try:
            conv = self._to_c_preds(mapped)
        except TypeError:
            return None
        if conv is None:
            return np.array([], dtype=np.uint32)
        arr, _keep = conv
        rows = ctypes.POINTER(ctypes.c_uint32)()
        err = ctypes.create_string_buffer(256)
        n = _LIB.vcolf_fetch(h, arr, len(mapped), ctypes.byref(rows), err, len(err))
        if n < 0:
            raise VcolFormatError(err.value.decode("utf-8", "replace") or "query failed")
        try:
            return np.ctypeslib.as_array(rows, shape=(n,)).copy() if n else np.array([], dtype=np.uint32)
        finally:
            if rows:
                _LIB.vcolf_free_rows(ctypes.cast(rows, ctypes.c_void_p))

    def query_and(self, predicates: dict[str, Any]) -> np.ndarray:
        fast = self._c_fetch(predicates)
        if fast is not None:
            return fast
        self._ensure_parsed()
        return super().query_and(predicates)

    def _to_original(self, rows: np.ndarray) -> np.ndarray:
        h = self._c_file() if self.use_c_query else 0
        if not h or len(rows) == 0:
            return super()._to_original(rows)
        out = np.array(rows, dtype=np.uint32, order="C", copy=True)
        err = ctypes.create_string_buffer(256)
        if _LIB.vcolf_to_original(h, out.ctypes.data, len(out), err, len(err)) != 0:
            raise VcolFormatError(err.value.decode("utf-8", "replace") or "row permutation failed")
        return out

    def _physical_query(self, predicates: dict[str, Any]) -> np.ndarray:
        h = self._c_file() if self.use_c_query else 0
        if not h:
            return super()._physical_query(predicates)
        for c in predicates:
            if c not in self._transforms:
                raise KeyError(c)
        try:
            mapped = translate_predicates(predicates, self._transforms, self._tparams)
        except NoMatch:
            return np.array([], dtype=np.uint32)
        try:
            conv = self._to_c_preds(mapped)
        except TypeError:
            return super()._physical_query(predicates)
        if conv is None:
            return np.array([], dtype=np.uint32)
        arr, _keep = conv
        rows = ctypes.POINTER(ctypes.c_uint32)()
        err = ctypes.create_string_buffer(256)
        n = _LIB.vcolf_query(h, arr, len(mapped), ctypes.byref(rows), err, len(err))
        if n < 0:
            raise VcolFormatError(err.value.decode("utf-8", "replace") or "query failed")
        try:
            return np.ctypeslib.as_array(rows, shape=(n,)).copy() if n else np.array([], dtype=np.uint32)
        finally:
            if rows:
                _LIB.vcolf_free_rows(ctypes.cast(rows, ctypes.c_void_p))

    def _scan_chunk(self, cid: int, checks: list[tuple[int, int]]) -> np.ndarray:
        if self._codec_flag != CODEC_NONE:
            return super()._scan_chunk(cid, checks)
        _, start, n_rows = self._chunk_view(cid)          # bounds + CRC check
        off, length, _, _ = self._chunk_lookup[cid]
        ptr = _LIB.vcol_get_data_ptr(self._handle, off, length)
        if not ptr:
            raise ValueError(f"Out-of-bounds chunk access for cid={cid}")
        n_preds = len(checks)
        c_dims = (ctypes.c_uint32 * n_preds)(*[self._tid_to_dim[t] for t, _ in checks])
        c_lsbs = (ctypes.c_uint32 * n_preds)(*[lsb for _, lsb in checks])
        out_buf = np.empty(n_rows, dtype=np.uint32)
        n_hit = _LIB.vcol_filter_chunk_zc(
            ptr, length, len(self._linker_tids), self._c_bit_widths, n_preds, c_dims, c_lsbs, start,
            out_buf.ctypes.data_as(ctypes.POINTER(ctypes.c_uint32)), n_rows,
        )
        if n_hit < 0:
            raise RuntimeError(f"vcol_filter_chunk_zc error {n_hit}")
        return out_buf[:n_hit].copy()

    def query_stream(
        self,
        predicates: dict[str, Any],
        batch_cap_rows: int = 65_536,
        min_window_bytes: int = 64 * 1024,
        max_window_bytes: int = 16 * 1024 * 1024,
        target_batch_us: int = 10_000,
    ) -> Generator[tuple[np.ndarray, dict[str, Any]], None, None]:
        """
        Disk-streaming lookup iterator. Yields (original_row_ids_batch, telemetry) with bounded
        memory; the byte window autoscales and autoshrinks with RAM and latency. Batches follow
        chunk order, so ids are ascending within a batch but not across batches. Every chunk is
        CRC-checked before it is scanned (in C for the pread() cursor used with codec NONE).
        """
        if self.is_parquet:
            rows = self.query_and(predicates)
            if len(rows):
                yield rows, {"window_bytes": len(rows) * 4, "mem_avail_mb": get_system_memory_mb()[0]}
            return

        value_preds, _ = split_null_predicates(predicates)
        table_preds, t0_filters = self._resolve_predicates(value_preds)
        if table_preds is None:
            return
        if not table_preds:
            rows = self.query_and(predicates)
            for s in range(0, len(rows), batch_cap_rows):
                yield rows[s : s + batch_cap_rows], {"window_bytes": batch_cap_rows * 4, "mem_avail_mb": get_system_memory_mb()[0]}
            return

        ordered_cids, checks = self._candidates(table_preds)
        if ordered_cids is None:
            return
        pred_dims = [self._tid_to_dim[t] for t, _ in checks]
        pred_lsbs = [lsb for _, lsb in checks]

        def finish(batch: np.ndarray) -> np.ndarray:
            for gid, target_val in t0_filters:
                batch = batch[_eq(self.load_column(gid)[batch], target_val)]
            return self._finish_rows(batch, predicates)

        if self._codec_flag == CODEC_NONE:
            n_ch = len(ordered_cids)
            parsed_chunks = self._parsed["chunks"]
            c_offs   = (ctypes.c_uint64 * n_ch)(*[self._file_offset + self._data_base + self._chunk_lookup[c][0]
                                                  for c in ordered_cids])
            c_lens   = (ctypes.c_uint64 * n_ch)(*[self._chunk_lookup[c][1] for c in ordered_cids])
            c_starts = (ctypes.c_uint32 * n_ch)(*[self._chunk_lookup[c][2] for c in ordered_cids])
            c_nrows  = (ctypes.c_uint32 * n_ch)(*[self._chunk_lookup[c][3] for c in ordered_cids])
            c_crcs   = (ctypes.c_uint32 * n_ch)(*[parsed_chunks[c]["crc32"] for c in ordered_cids])
            n_preds  = len(pred_dims)
            c_dims   = (ctypes.c_uint32 * n_preds)(*pred_dims)
            c_lsbs   = (ctypes.c_uint32 * n_preds)(*pred_lsbs)
            cursor = _LIB.vcol_stream_open(
                self.filepath.encode("utf-8"), CODEC_NONE, n_ch,
                c_offs, c_lens, c_starts, c_nrows, c_crcs,
                len(self._linker_tids), self._c_bit_widths,
                n_preds, c_dims, c_lsbs,
                min_window_bytes, max_window_bytes, target_batch_us,
            )
            if not cursor:
                raise OSError("vcol_stream_open failed.")
            out_buf = np.empty(batch_cap_rows, dtype=np.uint32)
            cur_win = ctypes.c_uint64(0)
            mem_av = ctypes.c_uint64(0)
            try:
                while True:
                    n_hit = _LIB.vcol_stream_next_zc(
                        cursor, out_buf.ctypes.data_as(ctypes.POINTER(ctypes.c_uint32)), batch_cap_rows,
                        ctypes.byref(cur_win), ctypes.byref(mem_av),
                    )
                    if n_hit == -7:
                        raise VcolFormatError("CRC mismatch in a chunk read by the streaming cursor")
                    if n_hit < 0:
                        raise RuntimeError(f"vcol_stream_next_zc error {n_hit}")
                    if n_hit == 0:
                        break
                    batch = finish(out_buf[:n_hit].copy())
                    if len(batch) > 0:
                        yield batch, {"window_bytes": int(cur_win.value),
                                      "mem_avail_mb": round(mem_av.value / (1024.0 * 1024.0), 1)}
            finally:
                _LIB.vcol_stream_close(cursor)
            return

        import time as _time
        tuner = DynamicStreamTuner(min_window_bytes, max_window_bytes, target_batch_us)
        acc_rows: list[np.ndarray] = []
        acc_bytes = 0
        t0 = _time.perf_counter()
        for cid in ordered_cids:
            batch = self._scan_chunk(cid, checks)
            for gid, target_val in t0_filters:
                batch = batch[_eq(self.load_column(gid)[batch], target_val)]
            if len(batch):
                acc_rows.append(batch)
            acc_bytes += self._chunk_lookup[cid][1]
            if acc_bytes >= tuner.current_window_bytes:
                elapsed_us = int((_time.perf_counter() - t0) * 1_000_000)
                next_win = tuner.update(acc_bytes, elapsed_us)
                if acc_rows:
                    out = self._finish_rows(np.concatenate(acc_rows), predicates)
                    acc_rows.clear()
                    if len(out):
                        yield out, {"window_bytes": next_win, "mem_avail_mb": round(tuner.mem_avail_mb, 1)}
                acc_bytes = 0
                t0 = _time.perf_counter()
        if acc_rows:
            out = self._finish_rows(np.concatenate(acc_rows), predicates)
            if len(out):
                yield out, {"window_bytes": tuner.current_window_bytes,
                            "mem_avail_mb": round(tuner.mem_avail_mb, 1)}


def _numeric_stats(vals: Any) -> tuple | None:
    """(min, max) over the non-null, non-NaN numeric values of a column, or None if not numeric."""
    if isinstance(vals, np.ma.MaskedArray):
        vals = vals.compressed()
    if isinstance(vals, np.ndarray) and vals.dtype.kind != "O":
        if vals.dtype.kind in "iu" and len(vals):
            return int(vals.min()), int(vals.max())
        if vals.dtype.kind == "f":
            vals = vals[~np.isnan(vals)]
            return (float(vals.min()), float(vals.max())) if len(vals) else None
        return None
    lst = [v for v in (vals.tolist() if isinstance(vals, np.ndarray) else vals) if v is not None]
    if not lst or any(isinstance(v, bool) for v in lst):
        return None
    if all(isinstance(v, int) for v in lst):
        return min(lst), max(lst)
    if all(isinstance(v, (int, float)) for v in lst):
        fl = [float(v) for v in lst if v == v]
        return (min(fl), max(fl)) if fl else None
    return None


# =====================================================================
# 4. VCL8 Multi-Row-Group Streaming Writer & Reader (Multi-GB Scale!)
# =====================================================================

class VcolStreamWriter:
    """
    Streams arbitrarily large (multi-GB) datasets into a Zero-RCE VCL8 container of
    independent VCL7 row groups with flat bounded RAM. Each row group carries its own row
    permutation, so global row numbers are `row_offset + local original row`.
    Uses the C11 VcolStreamTuner to autoscale/autoshrink row-group sizes.
    """
    def __init__(
        self,
        filepath: str,
        zero_copy: bool = False,
        min_window_bytes: int = 256 * 1024,
        max_window_bytes: int = 32 * 1024 * 1024,
        target_batch_us: int = 50_000,
    ):
        self.filepath = filepath
        self.zero_copy = zero_copy
        self._handle = _LIB.vcol_rg_writer_open(
            filepath.encode("utf-8"), min_window_bytes, max_window_bytes, target_batch_us
        )
        if not self._handle:
            raise OSError(f"vcol_rg_writer_open failed for {filepath!r}")
        self._rg_directory: list[dict[str, Any]] = []
        self._total_rows = 0
        self.tuner = DynamicStreamTuner(min_window_bytes, max_window_bytes, target_batch_us)

    def recommend_batch_rows(self, est_bytes_per_row: int = 64, min_rows: int = 25_000, max_rows: int = 500_000) -> int:
        return self.tuner.recommend_rows(est_bytes_per_row, min_rows, max_rows)

    def write_row_group(self, batch_data: dict[str, list | np.ndarray]) -> dict[str, Any]:
        """Encodes one row group to VCL7, streams it to disk, and frees it from RAM immediately."""
        import time as _time
        t0 = _time.perf_counter()

        stats: dict[str, tuple] = {}
        n_rows = 0
        for col, vals in batch_data.items():
            n_rows = len(vals)
            st = _numeric_stats(vals)
            if st is not None:
                stats[col] = st
        raw_dict = batch_data

        eng = DecomposingVolumetricEngine(zero_copy=self.zero_copy)
        eng.fit(raw_dict, compare_parquet=False)
        rg_bytes = assemble_vcol_bytes(build_vcol_parts(eng, self.zero_copy))

        out_off = ctypes.c_uint64(0)
        out_next_win = ctypes.c_uint64(0)
        ptr = ctypes.cast(ctypes.c_char_p(rg_bytes), ctypes.c_void_p)
        written = _LIB.vcol_rg_writer_append_blob(
            self._handle, ptr, len(rg_bytes), ctypes.byref(out_off), ctypes.byref(out_next_win)
        )
        if written < 0:
            raise OSError(f"vcol_rg_writer_append_blob failed: {written}")

        elapsed_us = int((_time.perf_counter() - t0) * 1_000_000)
        self.tuner.update(len(rg_bytes), elapsed_us)

        entry = {
            "rg_id": len(self._rg_directory),
            "offset": int(out_off.value),
            "length": len(rg_bytes),
            "row_offset": self._total_rows,
            "n_rows": n_rows,
            "crc32": zlib.crc32(rg_bytes) & 0xFFFFFFFF,
            "stats": stats,
        }
        self._rg_directory.append(entry)
        self._total_rows += n_rows
        return {
            "rg_id": entry["rg_id"],
            "rg_bytes": len(rg_bytes),
            "next_window_bytes": int(out_next_win.value),
            "mem_avail_mb": round(self.tuner.mem_avail_mb, 1),
        }

    def finalize(self) -> int:
        if not self._handle:
            return 0
        footer = build_footer(self._rg_directory)
        ptr = ctypes.cast(ctypes.c_char_p(footer), ctypes.c_void_p)
        final_sz = _LIB.vcol_rg_writer_finalize(self._handle, ptr, len(footer))
        self._handle = None
        if final_sz < 0:
            raise OSError(f"vcol_rg_writer_finalize failed: {final_sz}")
        return int(final_sz)

    def close(self) -> None:
        if self._handle is not None:
            _LIB.vcol_rg_writer_abort(self._handle)
            self._handle = None

    def __enter__(self) -> VcolStreamWriter:
        return self

    def __exit__(self, exc_type, *args) -> None:
        if exc_type is None and self._handle is not None:
            self.finalize()
        else:
            self.close()


class VcolStreamReader:
    """
    Zero-RCE multi-row-group reader for VCL8 files: reads only the binary footer (CRC-checked
    in C), prunes whole row groups by min/max stats, then opens each surviving row group in place
    (an mmap'd extent of the container; nothing is copied to temporary files).

    Every header and every column/chunk blob that is actually read is CRC-checked. The per-row-group
    CRC in the footer covers the whole extent (including padding) and is checked by verify(), or on
    every open when the reader is created with verify_row_groups=True.
    """
    def __init__(self, filepath: str, verify_row_groups: bool = False):
        self.filepath = filepath
        self.verify_row_groups = verify_row_groups
        dir_ptr = ctypes.c_void_p(0)
        dir_len = ctypes.c_uint64(0)
        rc = _LIB.vcol_rg_read_directory(filepath.encode("utf-8"), ctypes.byref(dir_ptr), ctypes.byref(dir_len))
        if rc < 0:
            raise ValueError(f"vcol_rg_read_directory failed for {filepath!r} (code={rc})")
        try:
            raw = ctypes.string_at(dir_ptr.value, dir_len.value)
        finally:
            _LIB.vcol_free_buffer(dir_ptr)
        footer_off = os.path.getsize(filepath) - TRAILER_SIZE - len(raw)
        self.row_groups: list[dict[str, Any]] = parse_footer(raw, footer_off)
        self.total_rows: int = sum(rg["n_rows"] for rg in self.row_groups)

    def _rg_can_match(self, rg: dict[str, Any], predicates: dict[str, Any]) -> bool:
        st = rg.get("stats", {})
        for col, val in predicates.items():
            if col in st and isinstance(val, (int, float)) and not isinstance(val, bool):
                lo, hi = st[col]
                if val != val or val < lo or val > hi:
                    return False
        return True

    def _open_rg(self, rg: dict[str, Any]) -> VcolCReader:
        rdr = VcolCReader(self.filepath, rg["offset"], rg["length"])
        if self.verify_row_groups:
            try:
                self._check_rg_crc(rdr, rg)
            except BaseException:
                rdr.close()
                raise
        return rdr

    @staticmethod
    def _check_rg_crc(rdr: VcolCReader, rg: dict[str, Any]) -> None:
        hl = ctypes.c_uint64(0)
        hptr = _LIB.vcol_get_header_ptr(rdr._handle, ctypes.byref(hl))
        extent = (ctypes.c_char * rg["length"]).from_address(hptr - PREFIX_SIZE)
        if (zlib.crc32(memoryview(extent).cast("B")) & 0xFFFFFFFF) != rg["crc32"]:
            raise VcolFormatError(f"row group {rg['rg_id']}: CRC mismatch")

    def verify(self) -> None:
        """Strict mode: the row-group CRCs plus every column and chunk CRC of every row group."""
        for rg in self.row_groups:
            with VcolCReader(self.filepath, rg["offset"], rg["length"]) as rdr:
                self._check_rg_crc(rdr, rg)
                rdr.verify()

    def query_stream(
        self,
        predicates: dict[str, Any],
        batch_cap_rows: int = 65_536,
        min_window_bytes: int = 64 * 1024,
        max_window_bytes: int = 16 * 1024 * 1024,
        target_batch_us: int = 10_000,
    ) -> Iterator[tuple[np.ndarray, dict[str, Any]]]:
        """Streams global (original-order) matching row ids across all non-pruned row groups."""
        for rg in self.row_groups:
            if not self._rg_can_match(rg, predicates):
                continue
            with self._open_rg(rg) as rdr:
                for local_rows, telem in rdr.query_stream(
                    predicates,
                    batch_cap_rows=batch_cap_rows,
                    min_window_bytes=min_window_bytes,
                    max_window_bytes=max_window_bytes,
                    target_batch_us=target_batch_us,
                ):
                    telem["rg_id"] = rg["rg_id"]
                    yield (rg["row_offset"] + local_rows).astype(np.uint64), telem

    def read_columns(self, columns: list[str] | None = None) -> dict[str, np.ndarray]:
        """Reads (a projection of) the whole container back, in original row order."""
        parts: dict[str, list[np.ndarray]] = {}
        for rg in self.row_groups:
            with self._open_rg(rg) as rdr:
                for name, arr in rdr.read_columns(columns).items():
                    parts.setdefault(name, []).append(arr)
        return {name: (np.ma.concatenate(chunks) if any(isinstance(c, np.ma.MaskedArray) for c in chunks)
                       else np.concatenate(chunks))
                for name, chunks in parts.items()}
