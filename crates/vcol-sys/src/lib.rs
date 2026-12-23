#![allow(non_camel_case_types, non_snake_case)]

use std::os::raw::{c_char, c_int, c_void};

#[repr(C)]
pub struct W5Many {
    _private: [u8; 0],
}

#[repr(C)]
pub struct W5Val {
    pub kind: c_int,
    pub dtype: u32,
    pub rows: u64,
    pub valid: *mut u8,
    pub data: *mut u8,
    pub w: c_int,
    pub k: c_char,
    pub unit: c_int,
    pub places: c_int,
    pub bytes: *mut u8,
    pub ends: *mut u64,
    pub json: c_int,
    pub formats: *mut u8,
    pub lbytes: *const u8,
    pub lends: *const u64,
    pub nlevels: u32,
    pub ndim: u32,
    pub shape: [u32; 8],
    pub shapes: *mut u32,
    pub fixed: c_int,
    pub video: *mut W5Val,
    pub audio: *mut W5Val,
}

/// Options of a change; made by `w5_change_options`, released with `free`.
#[repr(C)]
pub struct W5Write {
    _private: [u8; 0],
}

#[repr(C)]
pub struct WJBuf {
    pub p: *mut u8,
    pub n: u64,
    pub cap: u64,
}

#[repr(C)]
pub struct W5VersionInfo {
    pub version: u64,
    pub rows: u64,
    pub bytes: u64,
    pub time: i64,
    pub pending: c_int,
    pub what: *mut c_char,
    pub label: *mut c_char,
    pub scope: *mut c_char,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct W5Integrity {
    pub hdr_sha256: [u8; 32],
    pub meta_sha256: [u8; 32],
    pub data_sha256: [u8; 32],
    pub hdr_ecc_bit: u64,
    pub meta_ecc_bit: u64,
    pub data_ecc_bit: u64,
}

#[repr(C)]
#[derive(Clone, Copy, Default, Debug, PartialEq, Eq)]
pub struct W5DateTime {
    pub year: i32,
    pub is_leap: u8,
    pub is_bce: u8,
    pub month: u8,
    pub day: u8,
    pub hour: u8,
    pub minute: u8,
    pub second: u8,
    pub ms: u16,
    pub us: u16,
    pub ns: u16,
    pub ps: u16,
    pub fs: u16,
    pub as_: u16,
}

#[repr(C)]
pub struct W5Blob {
    _private: [u8; 0],
}
#[repr(C)]
pub struct W5StreamWriter {
    _private: [u8; 0],
}

/// `cols` NULL or `nc` 0: all columns; `count` 0: to the last row; `batch_rows` 0: 65536; `batch_bytes` 0: no limit.
#[repr(C)]
pub struct W5ScanOpt {
    pub cols: *const u32,
    pub nc: u32,
    pub start: u64,
    pub count: u64,
    pub batch_rows: u64,
    pub batch_bytes: u64,
    pub preds: *const W5Pred,
    pub npreds: u32,
    pub match_any: c_int,
    pub threads: c_int,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct W5Range {
    pub start: u64,
    pub count: u64,
}

pub const W5OP_APPEND: c_int = 1;
pub const W5OP_UPDATE: c_int = 2;
pub const W5OP_DELETE: c_int = 3;
pub const W5OP_UPSERT: c_int = 4;

#[repr(C)]
pub struct W5Op {
    pub op: c_int,
    pub rows: *const u64,
    pub nrows: u64,
    pub in_: *const W5In,
    pub ncols: u32,
    pub key: *const c_char,
}

#[repr(C)]
pub struct W5StreamOpt {
    pub mode: c_int,
    pub key: *const c_char,
    pub batch_rows: u64,
    pub batch_bytes: u64,
}

pub const W5SW_NEW: c_int = 0;
pub const W5SW_APPEND: c_int = 1;
pub const W5SW_UPSERT: c_int = 2;
pub const W5SW_UPDATE: c_int = 3;
pub const W5SW_DELETE: c_int = 4;

pub const W5I_NUMBERS: c_int = 0;
pub const W5I_TEXT: c_int = 2;
pub const W5I_FILES: c_int = 9;

pub const W5V_NUMBERS: c_int = 1;
pub const W5V_DATETIME: c_int = 2;
pub const W5V_DECIMAL: c_int = 3;
pub const W5V_LABELS: c_int = 5;
pub const W5V_BYTES: c_int = 6;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct W5Arr {
    pub code: c_int,
    pub ek: c_char,
    pub ew: c_int,
    pub data: *const c_void,
    pub ndim: u32,
    pub shape: *const u32,
    pub shapes: *const u32,
    pub lossy: c_int,
    pub max_rmse: f64,
    pub has_similarity: c_int,
    pub similarity: f64,
}

/// One column given to a writer; all zero but what its kind needs.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct W5In {
    pub kind: c_int,
    pub name: *const u8,
    pub name_len: u32,
    pub rows: u64,
    pub valid: *const u8,
    pub nk: c_char,
    pub nw: c_int,
    pub values: *const c_void,
    pub unit: c_int,
    pub bytes: *const u8,
    pub ends: *const u64,
    pub codes: *const u32,
    pub places: c_int,
    pub lbytes: *const u8,
    pub lends: *const u64,
    pub nlevels: u32,
    pub ordered: c_int,
    pub yaml: c_int,
    pub mode: c_int,
    pub lossless_yaml: c_int,
    pub key: *const u8,
    pub key_len: u32,
    pub types: *const u8,
    pub types_len: u64,
    pub arr: W5Arr,
    pub audio: W5Arr,
    pub fps: f64,
    pub sample_rate: f64,
    pub has_fps: c_int,
    pub has_rate: c_int,
}

extern "C" {
    pub fn w5scan_open_opt(s: *mut W5Many, o: *const W5ScanOpt, err: *mut c_char, errlen: usize) -> *mut W5Scan;
    pub fn w5scan_rows(sc: *const W5Scan, out: *mut u64) -> u64;
    pub fn w5scan_seek(sc: *mut W5Scan, row: u64);
    pub fn w5v_json(v: *const W5Val, r: u64, ascii: c_int, out: *mut WJBuf) -> c_int;

    pub fn w5set_read_ranges(s: *mut W5Many, cols: *const u32, nc: u32, ranges: *const W5Range, nranges: u64, threads: c_int, outs: *mut W5Val, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5set_find_many(s: *mut W5Many, col: u32, keys: *const W5In, rows: *mut *mut u64, ends: *mut u64, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5_apply(path: *const c_char, ops: *const W5Op, nops: u32, opts: *const W5Write, err: *mut c_char, errlen: usize) -> c_int;

    pub fn w5blob_open(s: *mut W5Many, col: u32, row: u64, out: *mut *mut W5Blob, size: *mut u64, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5blob_read(b: *mut W5Blob, out: *mut u8, cap: u64, err: *mut c_char, errlen: usize) -> i64;
    pub fn w5blob_seek(b: *mut W5Blob, at: u64);
    pub fn w5blob_close(b: *mut W5Blob);

    pub fn w5sw_open_opt(path: *const c_char, opts: *const W5Write, o: *const W5StreamOpt, err: *mut c_char, errlen: usize) -> *mut W5StreamWriter;
    pub fn w5sw_push_rows(sw: *mut W5StreamWriter, rows: *const u64, n: u64, batch: *const W5In, ncols: u32, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5sw_begin(sw: *mut W5StreamWriter, row: *const u64, batch: *const W5In, ncols: u32, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5sw_more(sw: *mut W5StreamWriter, col: u32, p: *const u8, n: u64, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5sw_end(sw: *mut W5StreamWriter, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5sw_push_scan(sw: *mut W5StreamWriter, sc: *mut W5Scan, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5sw_flush(sw: *mut W5StreamWriter, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5sw_finish(sw: *mut W5StreamWriter, total_rows: *mut u64, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5sw_abort(sw: *mut W5StreamWriter);
}

extern "C" {
    pub fn v9_set_default_limit(max_column_bytes: u64);
    pub fn v9_get_default_limit() -> u64;
    pub fn v9_set_no_mmap(on: c_int);
    pub fn v9_get_no_mmap() -> c_int;

    pub fn w5set_open(
        path: *const c_char,
        profile: c_int,
        err: *mut c_char,
        errlen: usize,
    ) -> *mut W5Many;
    pub fn w5set_close(s: *mut W5Many);
    pub fn w5set_rows(s: *const W5Many) -> u64;
    pub fn w5set_ncols(s: *const W5Many) -> u32;
    pub fn w5set_col_name(s: *const W5Many, col: u32, len: *mut u32) -> *const u8;
    pub fn w5set_find_name(s: *const W5Many, name: *const u8, len: u32) -> i64;
    pub fn w5set_find(
        s: *mut W5Many,
        col: u32,
        low: *const u8,
        ll: u64,
        high: *const u8,
        hl: u64,
        rows: *mut *mut u64,
        n: *mut u64,
        err: *mut c_char,
        errlen: usize,
    ) -> c_int;
    pub fn w5set_doc_find(
        s: *mut W5Many,
        col: u32,
        path: *const c_char,
        low: *const u8,
        low_len: u64,
        high: *const u8,
        high_len: u64,
        rows: *mut *mut u64,
        n: *mut u64,
        err: *mut c_char,
        errlen: usize,
    ) -> c_int;
    pub fn w5set_verify(s: *mut W5Many, err: *mut c_char, errlen: usize) -> c_int;

    pub fn w5_fec_add(
        path: *const c_char,
        fec_pct: u8,
        err: *mut c_char,
        errlen: usize,
    ) -> c_int;
    pub fn w5_fec_verify(
        path: *const c_char,
        bad_shards: *mut u32,
        err: *mut c_char,
        errlen: usize,
    ) -> c_int;
    pub fn w5_fec_repair(
        path: *const c_char,
        fix: c_int,
        repaired_shards: *mut u32,
        err: *mut c_char,
        errlen: usize,
    ) -> c_int;

    pub fn w5_keygen(
        private_path: *const c_char,
        public_path: *const c_char,
        password: *const c_char,
        fp: *mut c_char,
        err: *mut c_char,
        errlen: usize,
    ) -> c_int;
    pub fn w5_sign(
        path: *const c_char,
        private_path: *const c_char,
        sig_path: *const c_char,
        password: *const c_char,
        out_path: *mut c_char,
        outlen: usize,
        err: *mut c_char,
        errlen: usize,
    ) -> c_int;
    pub fn w5_check_sig(
        path: *const c_char,
        public_path: *const c_char,
        sig_path: *const c_char,
        fp: *mut c_char,
        err: *mut c_char,
        errlen: usize,
    ) -> c_int;

    pub fn w5_year_encode(year: i32) -> u16;
    pub fn w5_year_decode(code: u16, is_leap: *mut c_int, is_bce: *mut c_int) -> i32;
    pub fn w5_epoch_to_dt(val: i64, unit: c_int, out: *mut W5DateTime) -> c_int;
    pub fn w5_dt_to_epoch(dt: *const W5DateTime, unit: c_int, out: *mut i64) -> c_int;

    pub fn free(ptr: *mut c_void);

    // Phase 1: version, capabilities, unified stats, col_info, schema_diff
    pub fn w5_version() -> *const c_char;
    pub fn w5_capabilities() -> u64;
    pub fn w5set_stats(
        s: *const W5Many,
        out: *mut W5FileStats,
        err: *mut c_char,
        errlen: usize,
    ) -> c_int;
    pub fn w5set_col_info(s: *const W5Many, col: u32, out: *mut W5ColInfo) -> c_int;

    // Phase 2: streaming scan & sparse gather
    pub fn w5scan_open(
        s: *mut W5Many,
        cols: *const u32,
        nc: u32,
        batch_rows: u64,
        threads: c_int,
        err: *mut c_char,
        errlen: usize,
    ) -> *mut W5Scan;
    pub fn w5scan_next(
        sc: *mut W5Scan,
        outs: *mut W5Val,
        got_rows: *mut u64,
        err: *mut c_char,
        errlen: usize,
    ) -> c_int;
    pub fn w5scan_close(sc: *mut W5Scan);
    pub fn w5set_take(
        s: *mut W5Many,
        cols: *const u32,
        nc: u32,
        row_ids: *const u64,
        n: u64,
        outs: *mut W5Val,
        err: *mut c_char,
        errlen: usize,
    ) -> c_int;
    pub fn w5v_free(v: *mut W5Val);

    // Phase 3: compound filter & sparse delete
    pub fn w5set_filter(
        s: *mut W5Many,
        preds: *const W5Pred,
        npreds: u32,
        match_all: c_int,
        rows: *mut *mut u64,
        n: *mut u64,
        err: *mut c_char,
        errlen: usize,
    ) -> c_int;
    pub fn w5_delete_rows(
        path: *const c_char,
        row_ids: *const u64,
        n: u64,
        opts: *const W5Write,
        err: *mut c_char,
        errlen: usize,
    ) -> c_int;

    // Changes and versions
    pub fn w5_change_options(versioned: c_int, scope: *const c_char, label: *const c_char, purge: c_int, version_made: *mut u64) -> *mut W5Write;
    pub fn w5_delete(path: *const c_char, start: u64, count: u64, w: *const W5Write, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5_drop_columns(path: *const c_char, names: *const *const c_char, n: u32, w: *const W5Write, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5_compact(path: *const c_char, w: *const W5Write, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5_changes_pending(path: *const c_char, changes: *mut u64, bytes: *mut u64, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5_versions(path: *const c_char, out: *mut *mut W5VersionInfo, n: *mut u32, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5_versions_free(v: *mut W5VersionInfo, n: u32);
    pub fn w5_versions_pack(path: *const c_char, deep: u32, w: *const W5Write, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5_versions_drop(path: *const c_char, before: u64, w: *const W5Write, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5_diff(path: *const c_char, from: u64, to: u64, scope: *const c_char, out: *mut WJBuf, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5_restore(path: *const c_char, version: u64, scope: *const c_char, w: *const W5Write, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5_scopes(path: *const c_char, out: *mut WJBuf, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5_scope_drop(path: *const c_char, name: *const c_char, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5set_open_at(path: *const c_char, profile: c_int, version: u64, err: *mut c_char, errlen: usize) -> *mut W5Many;
    pub fn w5set_version(s: *const W5Many) -> u64;
    pub fn w5set_row_ids(s: *mut W5Many, start: u64, count: u64, out: *mut u64, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5set_kept(s: *mut W5Many, col: u32, start: u64, count: u64, out: *mut u8, err: *mut c_char, errlen: usize) -> c_int;

    // Phase 4: Arrow C Data Interface
    pub fn w5set_export_arrow(
        s: *mut W5Many,
        cols: *const u32,
        nc: u32,
        start: u64,
        count: u64,
        schema_out: *mut ArrowSchema,
        array_out: *mut ArrowArray,
        err: *mut c_char,
        errlen: usize,
    ) -> c_int;
    pub fn w5set_export_arrow_docs(
        s: *mut W5Many,
        cols: *const u32,
        nc: u32,
        start: u64,
        count: u64,
        paths: c_int,
        schema_out: *mut ArrowSchema,
        array_out: *mut ArrowArray,
        err: *mut c_char,
        errlen: usize,
    ) -> c_int;
    pub fn w5_write_arrow(
        path: *const c_char,
        schema: *const ArrowSchema,
        array: *const ArrowArray,
        opts: *const c_void,
        err: *mut c_char,
        errlen: usize,
    ) -> c_int;

    // Phase 5: virtual IO vtable
    pub fn w5r_open_io(
        io: *const W5IO,
        off: u64,
        len: u64,
        profile: c_int,
        err: *mut c_char,
        errlen: usize,
    ) -> *mut c_void;
}

pub const W5_CAP_ZSTD: u64 = 1 << 0;
pub const W5_CAP_LZMA: u64 = 1 << 1;
pub const W5_CAP_GSRVQ: u64 = 1 << 2;
pub const W5_CAP_DTR5: u64 = 1 << 3;
pub const W5_CAP_URL5: u64 = 1 << 4;
pub const W5_CAP_FEC5: u64 = 1 << 5;
pub const W5_CAP_ED25519: u64 = 1 << 6;
pub const W5_CAP_APPEND_COLS: u64 = 1 << 7;
pub const W5_CAP_ARROW_C: u64 = 1 << 8;
pub const W5_CAP_VIRTUAL_IO: u64 = 1 << 9;
pub const W5_CAP_SIMD_X86: u64 = 1 << 10;

pub const W5_OP_EQ: u8 = 0;
pub const W5_OP_NE: u8 = 1;
pub const W5_OP_LT: u8 = 2;
pub const W5_OP_LE: u8 = 3;
pub const W5_OP_GT: u8 = 4;
pub const W5_OP_GE: u8 = 5;
pub const W5_OP_BETWEEN: u8 = 6;
pub const W5_OP_IS_NULL: u8 = 7;
pub const W5_OP_IS_NOT_NULL: u8 = 8;
pub const W5_OP_PREFIX: u8 = 9;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct W5FileStats {
    pub file_bytes: u64,
    pub logical_bytes: u64,
    pub rows: u64,
    pub fec_bytes: u64,
    pub ncols: u32,
    pub nsegments: u32,
    pub ngroups: u32,
    pub is_container: c_int,
    pub has_fec: c_int,
    pub integrity: W5Integrity,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct W5ColInfo {
    pub name: *const u8,
    pub name_len: u32,
    pub dtype: u32,
    pub group_id: u32,
    pub nsegments: u32,
    pub width: u64,
    pub nulls: u64,
    pub has_hashdir: c_int,
    pub has_timetree: c_int,
}

#[repr(C)]
pub struct W5Scan {
    _private: [u8; 0],
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct W5Pred {
    pub col: u32,
    pub op: u8,
    pub val: *const u8,
    pub val_len: u64,
    pub val2: *const u8,
    pub val2_len: u64,
}

#[repr(C)]
pub struct ArrowSchema {
    pub format: *const c_char,
    pub name: *const c_char,
    pub metadata: *const c_char,
    pub flags: i64,
    pub n_children: i64,
    pub children: *mut *mut ArrowSchema,
    pub dictionary: *mut ArrowSchema,
    pub release: Option<extern "C" fn(*mut ArrowSchema)>,
    pub private_data: *mut c_void,
}

#[repr(C)]
pub struct ArrowArray {
    pub length: i64,
    pub null_count: i64,
    pub offset: i64,
    pub n_buffers: i64,
    pub n_children: i64,
    pub buffers: *mut *const c_void,
    pub children: *mut *mut ArrowArray,
    pub dictionary: *mut ArrowArray,
    pub release: Option<extern "C" fn(*mut ArrowArray)>,
    pub private_data: *mut c_void,
}

#[repr(C)]
pub struct W5IO {
    pub pread: Option<extern "C" fn(*mut c_void, *mut c_void, usize, u64) -> i64>,
    pub pwrite: Option<extern "C" fn(*mut c_void, *const c_void, usize, u64) -> i64>,
    pub size: Option<extern "C" fn(*mut c_void) -> u64>,
    pub close: Option<extern "C" fn(*mut c_void)>,
    pub ctx: *mut c_void,
}
