"""
vcol_py.py — Thin, Type-Safe Python Wrapper for libvcol_core.so (C11)
=====================================================================
Includes:
  1. VcolCReader (VCL5):
       - Zero-RCE mmap reader with strict ctypes bindings
       - query_and(): fast full-result query
       - query_stream(): C11 pread() + POSIX_FADV_DONTNEED streaming iterator
         with dynamic autoscaling & autoshrinking stream window (VcolStreamTuner)
  2. VcolStreamWriter & VcolStreamReader (VCL6 Multi-Row-Group Streaming):
       - Streams multi-GB datasets directly to disk with flat bounded RAM
       - Autoscales/autoshrinks Row-Group batch sizes based on live /proc/meminfo
         available RAM and EWMA batch latency
       - Prunes entire Row Groups via min/max directory stats before touching disk
"""

from __future__ import annotations

import ctypes
import io
import json
import os
import subprocess
import tempfile
from typing import Any, Generator, Iterator

import numpy as np

from volumetric_engine import (
    AdaptiveTextCodec,
    ALLOWED_DTYPES,
    CODEC_NONE,
    CODEC_ZLIB,
    CODEC_ZSTD,
    DecomposingVolumetricEngine,
    HAS_PYARROW,
    HAS_ZSTD,
    _align8,
    compress_bytes,
    decompress_bytes,
    pack_chunk_zero_rowids,
    plan_table_index_meta,
    split_id_by_breaks,
    translate_predicates,
    unpack_chunk_zero_rowids,
)

if HAS_PYARROW:
    import pyarrow.compute as pc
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


def _load_c_lib() -> ctypes.CDLL:
    here = os.path.dirname(os.path.abspath(__file__))
    so_path = os.path.join(here, "libvcol_core.so")
    c_path = os.path.join(here, "vcol_core.c")
    h_path = os.path.join(here, "vcol_core.h")

    # Auto-compile (or recompile if vcol_core.c / vcol_core.h is newer than .so)
    needs_build = not os.path.exists(so_path)
    if not needs_build and os.path.exists(c_path):
        so_mtime = os.path.getmtime(so_path)
        if os.path.getmtime(c_path) > so_mtime or (os.path.exists(h_path) and os.path.getmtime(h_path) > so_mtime):
            needs_build = True

    if needs_build:
        if not os.path.exists(c_path):
            raise FileNotFoundError(f"Missing C source: {c_path}")
        cmd = ["gcc", "-O3", "-shared", "-fPIC", "-Wall", "-Wextra", "-Werror", c_path, "-o", so_path]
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
        ctypes.POINTER(ctypes.c_uint32), ctypes.POINTER(ctypes.c_uint32),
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
# 2. C-Backed VCL5 Single-File Writer (save_vcol_c)
# =====================================================================

def save_vcol_c(engine: DecomposingVolumetricEngine, filepath: str, zero_copy: bool = False) -> int:
    path_bytes = filepath.encode("utf-8")

    if engine.active_backend == "parquet" and engine.parquet_bytes is not None:
        pq_buf = engine.parquet_bytes
        ptrs = (ctypes.c_void_p * 1)(ctypes.cast(ctypes.c_char_p(pq_buf), ctypes.c_void_p))
        lens = (ctypes.c_uint64 * 1)(len(pq_buf))
        written = _LIB.vcol_write_file(path_bytes, 1, CODEC_ZSTD, None, 0, ptrs, lens, 1)
        if written < 0:
            raise OSError(f"vcol_write_file (parquet) failed with code {written}")
        return int(written)

    codec_flag = CODEC_NONE if zero_copy else (CODEC_ZSTD if HAS_ZSTD else CODEC_ZLIB)
    store = engine.store
    n_rows = store.n_rows

    blobs: list[bytes] = []
    rel_cursor = 0

    col_table: dict[str, list[Any]] = {}
    table_col_map: dict[str, list[int]] = {}
    name_to_gid: dict[str, int] = {}
    global_col_id = 0

    for tid, col_names in store.table_catalog.items():
        table_col_map[str(tid)] = []
        for local_cid, col_name in enumerate(col_names):
            arr = store.tables[tid][local_cid]
            if (tid, local_cid) in engine.compressed_text_blobs:
                blob = engine.compressed_text_blobs[(tid, local_cid)]
                codec_name = "adaptive_text"
                dtype_str = "utf8"
            elif store.col_is_bss.get((tid, local_cid), False) and codec_flag != CODEC_NONE:
                raw_arr = np.ascontiguousarray(arr)
                bss_out = np.empty(raw_arr.nbytes, dtype=np.uint8)
                _LIB.vcol_bss_encode(raw_arr.ctypes.data, len(raw_arr), raw_arr.dtype.itemsize, bss_out.ctypes.data)
                blob = compress_bytes(bss_out.tobytes(), codec_flag)
                codec_name = "bss"
                dtype_str = str(arr.dtype)
            else:
                blob = compress_bytes(np.ascontiguousarray(arr).tobytes(), codec_flag)
                codec_name = "raw_numpy"
                dtype_str = str(arr.dtype)

            off = rel_cursor
            length = len(blob)
            blobs.append(blob)
            rel_cursor += _align8(length)

            col_table[str(global_col_id)] = [
                col_name, tid, off, length, dtype_str, len(arr),
                codec_name, bool(store.col_is_sorted.get((tid, local_cid), False)),
            ]
            table_col_map[str(tid)].append(global_col_id)
            name_to_gid[col_name] = global_col_id
            global_col_id += 1

    chunk_index: list[list[int]] = []
    path_to_chunk_id: dict[tuple, int] = {}
    for chunk_id, (chunk_path, (per_table_lsbs, start_row, n_chunk)) in enumerate(store.linker.chunks.items()):
        path_to_chunk_id[chunk_path] = chunk_id
        blob = pack_chunk_zero_rowids(
            store.linker.table_ids, store.linker.table_index_meta, per_table_lsbs, n_chunk, codec_flag,
        )
        off = rel_cursor
        length = len(blob)
        blobs.append(blob)
        rel_cursor += _align8(length)
        chunk_index.append([chunk_id, off, length, start_row, n_chunk])

    table_index_meta: dict[str, dict[str, Any]] = {}
    if store.table_catalog.get(0):
        table_index_meta["0"] = plan_table_index_meta(None, n_rows, is_unique_table=True)
    for tid, meta in store.linker.table_index_meta.items():
        table_index_meta[str(tid)] = meta

    compact_transforms = {
        raw_col: [kind, [name_to_gid[sc] for sc in sub_cols]]
        for raw_col, (kind, sub_cols) in engine.schema_transforms.items()
    }
    msb_dir = {
        f"{tid}:{','.join(map(str, msb_tuple))}": [path_to_chunk_id[p] for p in paths]
        for (tid, msb_tuple), paths in store.linker.msb_hash_dir.items()
    }

    header_dict = {
        "row_count": n_rows,
        "data_bytes": rel_cursor,
        "col_table": col_table,
        "table_col_map": table_col_map,
        "table_index_meta": table_index_meta,
        "schema_transforms": compact_transforms,
        "linker_table_ids": store.linker.table_ids,
        "chunk_index": chunk_index,
        "msb_hash_dir": msb_dir,
    }
    header_raw = json.dumps(header_dict, separators=(",", ":")).encode("utf-8")

    num_blobs = len(blobs)
    c_ptrs = (ctypes.c_void_p * num_blobs)()
    c_lens = (ctypes.c_uint64 * num_blobs)()
    for i, b in enumerate(blobs):
        c_ptrs[i] = ctypes.cast(ctypes.c_char_p(b), ctypes.c_void_p)
        c_lens[i] = len(b)

    hdr_ptr = ctypes.cast(ctypes.c_char_p(header_raw), ctypes.c_void_p)
    written = _LIB.vcol_write_file(
        path_bytes, 0, codec_flag, hdr_ptr, len(header_raw), c_ptrs, c_lens, num_blobs
    )
    if written < 0:
        raise OSError(f"vcol_write_file failed with code {written}")
    return int(written)


# =====================================================================
# 3. C-Backed VCL5 Reader (with Dynamic Disk Streaming Cursor!)
# =====================================================================

class VcolCReader:
    def __init__(self, filepath: str):
        self.filepath = filepath
        self._handle: int | None = None
        self._col_cache: dict[int, np.ndarray] = {}
        self._pq_table: Any = None

        err = ctypes.c_int(0)
        handle = _LIB.vcol_open(filepath.encode("utf-8"), ctypes.byref(err))
        if not handle:
            raise OSError(f"vcol_open failed for {filepath!r} (errno={err.value})")
        self._handle = handle

        backend_flag = int(_LIB.vcol_get_backend_flag(handle))
        self._codec_flag = int(_LIB.vcol_get_codec_flag(handle))

        if backend_flag == 1:
            self.header = {"version": 5, "backend": "parquet", "codec": "zstd", "zero_rce": True, "engine": "C11"}
            if HAS_PYARROW:
                file_sz = int(_LIB.vcol_get_file_size(handle))
                ptr = _LIB.vcol_get_data_ptr(handle, 0, file_sz - 16)
                raw_pq = ctypes.string_at(ptr, file_sz - 16)
                self._pq_table = pq.read_table(io.BytesIO(raw_pq))
            return

        hdr_len = ctypes.c_uint64(0)
        hdr_ptr = _LIB.vcol_get_header_ptr(handle, ctypes.byref(hdr_len))
        if not hdr_ptr or hdr_len.value == 0:
            self.close()
            raise ValueError("Empty or invalid .vcol header.")

        self._data_base = 16 + int(hdr_len.value)
        self.meta = json.loads(ctypes.string_at(hdr_ptr, hdr_len.value).decode("utf-8"))
        codec_names = {CODEC_NONE: "zero_copy_mmap_C", CODEC_ZSTD: "zstd_C", CODEC_ZLIB: "zlib_C"}
        self.header = {
            "version": 5,
            "backend": "volumetric",
            "codec": codec_names.get(self._codec_flag, "unknown"),
            "row_count": self.meta["row_count"],
            "zero_rce": True,
            "engine": "C11",
        }

        self._col_table = {int(k): v for k, v in self.meta["col_table"].items()}
        self._table_index_meta = {int(k): v for k, v in self.meta["table_index_meta"].items()}
        self._name_to_gid = {entry[0]: gid for gid, entry in self._col_table.items()}
        self._transforms = {
            raw_col: (kind, [self._col_table[gid][0] for gid in gids])
            for raw_col, (kind, gids) in self.meta["schema_transforms"].items()
        }
        self._chunk_lookup = {
            cid: (off, length, start_row, n_rows)
            for cid, off, length, start_row, n_rows in self.meta["chunk_index"]
        }

        self._linker_tids: list[int] = self.meta["linker_table_ids"]
        self._tid_to_dim = {tid: idx for idx, tid in enumerate(self._linker_tids)}
        self._c_bit_widths = (ctypes.c_uint8 * len(self._linker_tids))(
            *[self._table_index_meta[tid]["index_bits"] for tid in self._linker_tids]
        )

    def close(self) -> None:
        self._col_cache.clear()
        if self._handle is not None:
            _LIB.vcol_close(self._handle)
            self._handle = None

    def __enter__(self) -> VcolCReader:
        return self

    def __exit__(self, *args) -> None:
        self.close()

    def __del__(self) -> None:
        self.close()

    def load_column(self, col_id: int) -> np.ndarray:
        if col_id in self._col_cache:
            return self._col_cache[col_id]
        _, _, rel_off, length, dtype_str, count, codec_name, _ = self._col_table[col_id]
        if codec_name != "adaptive_text" and dtype_str not in ALLOWED_DTYPES:
            raise ValueError(f"Disallowed dtype: {dtype_str!r}")

        ptr = _LIB.vcol_get_data_ptr(self._handle, rel_off, length)
        if not ptr:
            raise ValueError(f"Out-of-bounds column access for col_id={col_id}")

        raw_bytes = ctypes.string_at(ptr, length)
        if codec_name == "adaptive_text":
            arr = np.array(AdaptiveTextCodec.decompress_column(raw_bytes))
        elif codec_name == "bss":
            dec = decompress_bytes(raw_bytes, self._codec_flag)
            dt = np.dtype(dtype_str)
            out = np.empty(count, dtype=dt)
            _LIB.vcol_bss_decode(ctypes.cast(ctypes.c_char_p(dec), ctypes.c_void_p), count, dt.itemsize, out.ctypes.data)
            arr = out
        elif self._codec_flag == CODEC_NONE:
            arr = np.frombuffer(raw_bytes, dtype=np.dtype(dtype_str), count=count)
        else:
            arr = np.frombuffer(decompress_bytes(raw_bytes, self._codec_flag), dtype=np.dtype(dtype_str))

        self._col_cache[col_id] = arr
        return arr

    def _resolve_predicates(self, predicates: dict[str, Any]):
        mapped_preds = translate_predicates(predicates, self._transforms)
        table_preds: dict[int, int] = {}
        t0_filters: list[tuple[int, Any]] = []

        for sub_col, target_val in mapped_preds.items():
            gid = self._name_to_gid.get(sub_col)
            if gid is None:
                return None, None
            tid = self._col_table[gid][1]
            is_sorted = self._col_table[gid][7]

            if tid == 0:
                t0_filters.append((gid, target_val))
                continue

            arr = self.load_column(gid)
            if is_sorted:
                pos = int(np.searchsorted(arr, target_val))
                if pos >= len(arr) or arr[pos] != target_val:
                    return None, None
                sid = pos
            else:
                hits = np.flatnonzero(arr == target_val)
                if len(hits) == 0:
                    return None, None
                sid = int(hits[0])

            if tid in table_preds and table_preds[tid] != sid:
                return None, None
            table_preds[tid] = sid
        return table_preds, t0_filters

    def query_and(self, predicates: dict[str, Any]) -> np.ndarray:
        if self.header["backend"] == "parquet":
            mask = None
            for col, val in predicates.items():
                cond = pc.equal(self._pq_table[col], val)
                mask = cond if mask is None else pc.and_(mask, cond)
            return np.flatnonzero(mask.to_numpy(zero_copy_only=False)).astype(np.uint32)

        table_preds, t0_filters = self._resolve_predicates(predicates)
        if table_preds is None:
            return np.array([], dtype=np.uint32)

        if table_preds:
            msb_dir = self.meta["msb_hash_dir"]
            candidate_cids: set[int] | None = None
            pred_dims: list[int] = []
            pred_lsbs: list[int] = []
            lsb_checks: list[tuple[int, int]] = []

            for tid, target_sid in table_preds.items():
                msb_tuple, target_lsb = split_id_by_breaks(target_sid, self._table_index_meta[tid]["bit_breaks"])
                key = f"{tid}:{','.join(map(str, msb_tuple))}"
                cids = set(msb_dir.get(key, []))
                if not cids:
                    return np.array([], dtype=np.uint32)
                candidate_cids = cids if candidate_cids is None else (candidate_cids & cids)
                if not candidate_cids:
                    return np.array([], dtype=np.uint32)
                pred_dims.append(self._tid_to_dim[tid])
                pred_lsbs.append(target_lsb)
                lsb_checks.append((tid, target_lsb))

            matched_rows = []
            if self._codec_flag == CODEC_NONE:
                n_preds = len(pred_dims)
                c_dims = (ctypes.c_uint32 * n_preds)(*pred_dims)
                c_lsbs = (ctypes.c_uint32 * n_preds)(*pred_lsbs)
                num_tables = len(self._linker_tids)

                for cid in candidate_cids:
                    rel_off, length, start_row, n_rows = self._chunk_lookup[cid]
                    ptr = _LIB.vcol_get_data_ptr(self._handle, rel_off, length)
                    if not ptr:
                        raise ValueError(f"Out-of-bounds chunk access for cid={cid}")
                    out_buf = np.empty(n_rows, dtype=np.uint32)
                    n_hit = _LIB.vcol_filter_chunk_zc(
                        ptr, length, num_tables, self._c_bit_widths,
                        n_preds, c_dims, c_lsbs, start_row,
                        out_buf.ctypes.data_as(ctypes.POINTER(ctypes.c_uint32)),
                        n_rows,
                    )
                    if n_hit < 0:
                        raise RuntimeError(f"vcol_filter_chunk_zc error {n_hit}")
                    if n_hit > 0:
                        matched_rows.append(out_buf[:n_hit])
            else:
                needed_tids = set(table_preds.keys())
                for cid in candidate_cids:
                    rel_off, length, start_row, n_rows = self._chunk_lookup[cid]
                    ptr = _LIB.vcol_get_data_ptr(self._handle, rel_off, length)
                    if not ptr:
                        raise ValueError(f"Out-of-bounds chunk access for cid={cid}")
                    per_table_lsbs, _ = unpack_chunk_zero_rowids(
                        ctypes.string_at(ptr, length),
                        self._linker_tids, self._table_index_meta, self._codec_flag,
                        needed_tids=needed_tids,
                    )
                    mask = np.ones(n_rows, dtype=np.bool_)
                    for tid, target_lsb in lsb_checks:
                        mask &= (per_table_lsbs[tid] == target_lsb)
                    if np.any(mask):
                        matched_rows.append((start_row + np.flatnonzero(mask)).astype(np.uint32))

            rows = np.concatenate(matched_rows) if matched_rows else np.array([], dtype=np.uint32)
        else:
            rows = np.arange(self.header["row_count"], dtype=np.uint32)

        for gid, target_val in t0_filters:
            if len(rows) == 0:
                return rows
            arr = self.load_column(gid)
            rows = rows[arr[rows] == target_val]
        return rows

    def query_stream(
        self,
        predicates: dict[str, Any],
        batch_cap_rows: int = 65_536,
        min_window_bytes: int = 64 * 1024,
        max_window_bytes: int = 16 * 1024 * 1024,
        target_batch_us: int = 10_000,
    ) -> Generator[tuple[np.ndarray, dict[str, Any]], None, None]:
        """
        True Disk-Streaming Lookup Iterator (pread + POSIX_FADV_DONTNEED):
          - Yields (matched_row_ids_batch, telemetry_dict) with bounded memory.
          - Dynamically autoscales and autoshrinks the byte window per batch
            based on live available RAM and execution latency.
        """
        if self.header["backend"] == "parquet":
            rows = self.query_and(predicates)
            if len(rows):
                yield rows, {"window_bytes": len(rows) * 4, "mem_avail_mb": get_system_memory_mb()[0]}
            return

        table_preds, t0_filters = self._resolve_predicates(predicates)
        if table_preds is None:
            return

        if not table_preds:
            rows = self.query_and(predicates)
            for s in range(0, len(rows), batch_cap_rows):
                yield rows[s : s + batch_cap_rows], {"window_bytes": batch_cap_rows * 4, "mem_avail_mb": get_system_memory_mb()[0]}
            return

        msb_dir = self.meta["msb_hash_dir"]
        candidate_cids: set[int] | None = None
        pred_dims: list[int] = []
        pred_lsbs: list[int] = []
        lsb_checks: list[tuple[int, int]] = []

        for tid, target_sid in table_preds.items():
            msb_tuple, target_lsb = split_id_by_breaks(target_sid, self._table_index_meta[tid]["bit_breaks"])
            key = f"{tid}:{','.join(map(str, msb_tuple))}"
            cids = set(msb_dir.get(key, []))
            if not cids:
                return
            candidate_cids = cids if candidate_cids is None else (candidate_cids & cids)
            if not candidate_cids:
                return
            pred_dims.append(self._tid_to_dim[tid])
            pred_lsbs.append(target_lsb)
            lsb_checks.append((tid, target_lsb))

        ordered_cids = sorted(candidate_cids)

        if self._codec_flag == CODEC_NONE:
            # Pure C11 pread() + POSIX_FADV_DONTNEED + AIMD Tuner Stream!
            n_ch = len(ordered_cids)
            c_offs   = (ctypes.c_uint64 * n_ch)(*[self._data_base + self._chunk_lookup[c][0] for c in ordered_cids])
            c_lens   = (ctypes.c_uint64 * n_ch)(*[self._chunk_lookup[c][1] for c in ordered_cids])
            c_starts = (ctypes.c_uint32 * n_ch)(*[self._chunk_lookup[c][2] for c in ordered_cids])
            c_nrows  = (ctypes.c_uint32 * n_ch)(*[self._chunk_lookup[c][3] for c in ordered_cids])
            n_preds  = len(pred_dims)
            c_dims   = (ctypes.c_uint32 * n_preds)(*pred_dims)
            c_lsbs   = (ctypes.c_uint32 * n_preds)(*pred_lsbs)

            cursor = _LIB.vcol_stream_open(
                self.filepath.encode("utf-8"), CODEC_NONE, n_ch,
                c_offs, c_lens, c_starts, c_nrows,
                len(self._linker_tids), self._c_bit_widths,
                n_preds, c_dims, c_lsbs,
                min_window_bytes, max_window_bytes, target_batch_us,
            )
            if not cursor:
                raise OSError("vcol_stream_open failed.")

            out_buf = np.empty(batch_cap_rows, dtype=np.uint32)
            cur_win = ctypes.c_uint64(0)
            mem_av  = ctypes.c_uint64(0)
            try:
                while True:
                    n_hit = _LIB.vcol_stream_next_zc(
                        cursor,
                        out_buf.ctypes.data_as(ctypes.POINTER(ctypes.c_uint32)),
                        batch_cap_rows,
                        ctypes.byref(cur_win),
                        ctypes.byref(mem_av),
                    )
                    if n_hit < 0:
                        raise RuntimeError(f"vcol_stream_next_zc error {n_hit}")
                    if n_hit == 0:
                        break
                    batch = out_buf[:n_hit].copy()
                    for gid, target_val in t0_filters:
                        arr = self.load_column(gid)
                        batch = batch[arr[batch] == target_val]
                    if len(batch) > 0:
                        yield batch, {
                            "window_bytes": int(cur_win.value),
                            "mem_avail_mb": round(mem_av.value / (1024.0 * 1024.0), 1),
                        }
            finally:
                _LIB.vcol_stream_close(cursor)
        else:
            # Compressed chunk streaming with DynamicStreamTuner
            tuner = DynamicStreamTuner(min_window_bytes, max_window_bytes, target_batch_us)
            needed_tids = set(table_preds.keys())
            acc_rows: list[np.ndarray] = []
            acc_bytes = 0
            import time as _time
            t0 = _time.perf_counter()

            for cid in ordered_cids:
                rel_off, length, start_row, n_rows = self._chunk_lookup[cid]
                ptr = _LIB.vcol_get_data_ptr(self._handle, rel_off, length)
                per_table_lsbs, _ = unpack_chunk_zero_rowids(
                    ctypes.string_at(ptr, length),
                    self._linker_tids, self._table_index_meta, self._codec_flag,
                    needed_tids=needed_tids,
                )
                mask = np.ones(n_rows, dtype=np.bool_)
                for tid, target_lsb in lsb_checks:
                    mask &= (per_table_lsbs[tid] == target_lsb)
                if np.any(mask):
                    batch = (start_row + np.flatnonzero(mask)).astype(np.uint32)
                    for gid, target_val in t0_filters:
                        arr = self.load_column(gid)
                        batch = batch[arr[batch] == target_val]
                    if len(batch):
                        acc_rows.append(batch)
                acc_bytes += length

                if acc_bytes >= tuner.current_window_bytes:
                    elapsed_us = int((_time.perf_counter() - t0) * 1_000_000)
                    next_win = tuner.update(acc_bytes, elapsed_us)
                    if acc_rows:
                        yield np.concatenate(acc_rows), {
                            "window_bytes": next_win,
                            "mem_avail_mb": round(tuner.mem_avail_mb, 1),
                        }
                        acc_rows.clear()
                    acc_bytes = 0
                    t0 = _time.perf_counter()

            if acc_rows:
                yield np.concatenate(acc_rows), {
                    "window_bytes": tuner.current_window_bytes,
                    "mem_avail_mb": round(tuner.mem_avail_mb, 1),
                }


# =====================================================================
# 4. VCL6 Multi-Row-Group Streaming Writer & Reader (Multi-GB Scale!)
# =====================================================================

class VcolStreamWriter:
    """
    Streams arbitrarily large (multi-GB) datasets into a Zero-RCE VCL6 container
    of independent VCL5 Row Groups with flat bounded RAM.
    Uses C11 VcolStreamTuner to dynamically autoscale/autoshrink Row-Group sizes.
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
        """Encodes one Row Group to VCL5, streams it to disk, and frees it from RAM immediately."""
        import time as _time
        t0 = _time.perf_counter()

        # Normalize numpy arrays to lists only if needed for preprocessing; keep min/max stats for pruning
        min_max: dict[str, list[Any]] = {}
        raw_dict: dict[str, list] = {}
        n_rows = 0
        for col, vals in batch_data.items():
            if isinstance(vals, np.ndarray):
                n_rows = len(vals)
                if vals.dtype.kind in ("i", "u", "f"):
                    min_max[col] = [vals.min().item(), vals.max().item()]
                raw_dict[col] = vals.tolist()
            else:
                n_rows = len(vals)
                if n_rows > 0 and isinstance(vals[0], (int, float, str)):
                    min_max[col] = [min(vals), max(vals)]
                raw_dict[col] = vals

        eng = DecomposingVolumetricEngine(zero_copy=self.zero_copy)
        eng.fit(raw_dict, compare_parquet=False)

        with tempfile.NamedTemporaryFile(suffix=".vcol", delete=False) as tmp:
            tmp_path = tmp.name
        try:
            save_vcol_c(eng, tmp_path, zero_copy=self.zero_copy)
            with open(tmp_path, "rb") as tf:
                rg_bytes = tf.read()
        finally:
            if os.path.exists(tmp_path):
                os.remove(tmp_path)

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
            "min_max": min_max,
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
        dir_payload = json.dumps({
            "version": 6,
            "total_rows": self._total_rows,
            "row_groups": self._rg_directory,
        }, separators=(",", ":")).encode("utf-8")
        ptr = ctypes.cast(ctypes.c_char_p(dir_payload), ctypes.c_void_p)
        final_sz = _LIB.vcol_rg_writer_finalize(self._handle, ptr, len(dir_payload))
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
    Zero-RCE Multi-Row-Group Streaming Reader for VCL6 files:
      - Reads ONLY the tiny EOF Row-Group Directory via C11 pread + CRC32 verify.
      - Prunes entire Row Groups via min/max stats without touching their bytes.
      - Streams surviving Row Groups one at a time via VcolCReader.query_stream()
        with dynamic autoscaling/autoshrinking window.
    """
    def __init__(self, filepath: str):
        self.filepath = filepath
        dir_ptr = ctypes.c_void_p(0)
        dir_len = ctypes.c_uint64(0)
        rc = _LIB.vcol_rg_read_directory(filepath.encode("utf-8"), ctypes.byref(dir_ptr), ctypes.byref(dir_len))
        if rc < 0:
            raise ValueError(f"vcol_rg_read_directory failed for {filepath!r} (code={rc})")
        try:
            raw = ctypes.string_at(dir_ptr.value, dir_len.value)
            self.directory = json.loads(raw.decode("utf-8"))
        finally:
            _LIB.vcol_free_buffer(dir_ptr)

        self.total_rows: int = self.directory["total_rows"]
        self.row_groups: list[dict[str, Any]] = self.directory["row_groups"]

    def _rg_can_match(self, rg: dict[str, Any], predicates: dict[str, Any]) -> bool:
        mm = rg.get("min_max", {})
        for col, val in predicates.items():
            if col in mm:
                lo, hi = mm[col]
                if val < lo or val > hi:
                    return False
        return True

    def query_stream(
        self,
        predicates: dict[str, Any],
        batch_cap_rows: int = 65_536,
        min_window_bytes: int = 64 * 1024,
        max_window_bytes: int = 16 * 1024 * 1024,
        target_batch_us: int = 10_000,
    ) -> Iterator[tuple[np.ndarray, dict[str, Any]]]:
        """Streams global matching row IDs across all non-pruned Row Groups."""
        with open(self.filepath, "rb") as f:
            for rg in self.row_groups:
                if not self._rg_can_match(rg, predicates):
                    continue
                f.seek(rg["offset"])
                rg_blob = f.read(rg["length"])
                with tempfile.NamedTemporaryFile(suffix=".vcol", delete=False) as tmp:
                    tmp.write(rg_blob)
                    tmp_path = tmp.name
                try:
                    with VcolCReader(tmp_path) as rdr:
                        for local_rows, telem in rdr.query_stream(
                            predicates,
                            batch_cap_rows=batch_cap_rows,
                            min_window_bytes=min_window_bytes,
                            max_window_bytes=max_window_bytes,
                            target_batch_us=target_batch_us,
                        ):
                            telem["rg_id"] = rg["rg_id"]
                            yield (rg["row_offset"] + local_rows).astype(np.uint64), telem
                finally:
                    if os.path.exists(tmp_path):
                        os.remove(tmp_path)
