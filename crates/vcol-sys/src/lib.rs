#![allow(non_camel_case_types, non_snake_case)]

use std::os::raw::{c_char, c_int, c_void};

// vcol.c calls them
pub use vcol_safe_ffi::{vcol_safe_check, vcol_safe_parts_close, vcol_safe_parts_open, vcol_safe_parts_read, vcol_safe_reveal, vcol_safe_unseal, vcol_safe_unseal_with};
#[doc(hidden)]
pub use vcol_safe_ffi::addons;

#[repr(C)]
pub struct VuLimits {
    pub max_file_bytes: u64,
    pub max_rows: u64,
    pub max_decoded: u64,
    pub max_columns: u32,
}
/// utils/utils.h
#[repr(C)]
pub struct W5SafeOpt {
    pub keys: *const *const c_char,
    pub nkeys: u32,
    pub sig_path: *const c_char,
    pub schema: *const c_void,
    pub limits: VuLimits,
    pub parts: c_int,
    pub no_nan: c_int,
    pub secret: *const u8,
    pub file: *const c_char,
    pub min_version: u64,
    pub attributes: *mut c_char,
    pub seal_keys: *const *const c_char,
    pub nseal_keys: u32,
    pub seal_password: *const c_char,
    pub need_seal: c_int,
    pub min_seal: u64,
    pub sealed_by: *mut c_char,
    pub seal_set: *const c_char,
    pub trust_sealed: c_int,
}

#[repr(C)]
pub struct W5Many {
    _private: [u8; 0],
}

/// A column for the memory of a graphics card: see vcol.h
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct W5Card {
    pub kind: c_int,
    pub k: c_char,
    pub w: c_int,
    pub unit: c_int,
    pub places: c_int,
    pub ndim: u32,
    pub shape: [u32; 8],
    pub rows: u64,
    pub bytes: u64,
    pub may_null: c_int,
    pub work_size: u64,
    pub to: u64,
    pub to_size: u64,
    pub mask: u64,
    pub mask_size: u64,
    pub work: u64,
    pub nulls: u64,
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
    pub states: *const u8,
    pub numbers: *const i64,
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
    pub until: i64,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct W5Integrity {
    pub hdr_sha256: [u8; 32],
    pub meta_sha256: [u8; 32],
    pub data_sha256: [u8; 32],
    /// Where the repair bytes are, in bytes from the start of the file.
    pub hdr_ecc_start: u64,
    pub hdr_ecc_size: u64,
    pub meta_ecc_start: u64,
    pub meta_ecc_size: u64,
    pub data_ecc_start: u64,
    pub data_ecc_size: u64,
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
    /// trees, graphs, state machines, code (utils/graphs/graph.h, code.h, utils/statemachine/statemachine.h): not in this crate yet, always NULL
    pub tree: *const c_void,
    pub graph: *const c_void,
    pub machine: *const c_void,
    pub code: *const c_void,
    /// structs, complex numbers, fractions, enums: [`w5_form_in`] fills them
    pub field: *const W5In,
    pub nfield: u32,
    pub sname: *const u8,
    pub sname_len: u32,
    pub states: *const u8,
    pub numbers: *const i64,
    pub old_names: c_int,
    pub plain: c_int,
    pub text: *const u8,
    pub text_ends: *const u64,
}

/// What the library makes for a column; it lives until [`w5b_keep_free`].
#[repr(C)]
pub struct W5Keep {
    pub p: *mut *mut c_void,
    pub n: u32,
    pub cap: u32,
}
pub const W5F_TEXT: c_int = 0;
pub const W5F_JSON: c_int = 1;
pub const W5F_RAW: c_int = 2;

extern "C" {
    pub fn w5_form_in(texts: *const W5In, how: c_int, kind: *const c_char, form: *const c_char, o: *mut W5In, keep: *mut W5Keep, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5b_keep_free(keep: *mut W5Keep);
    pub fn w5_form_kind(dtype: u32) -> *const c_char;
    pub fn w5set_col_dtype(s: *const W5Many, col: u32) -> u32;
    pub fn w5set_form(s: *mut W5Many, col: u32) -> *mut c_char;
    pub fn w5set_find_col(s: *mut W5Many, name: *const u8, len: u32) -> i64;
    pub fn w5_change_more(w: *mut W5Write, new_names: c_int, permissions: *const c_char, no_inner: c_int, err: *mut c_char, errlen: usize) -> c_int;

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
    pub fn v9_set_untrusted(on: c_int);
    pub fn v9_get_untrusted() -> c_int;

    pub fn w5set_open(
        path: *const c_char,
        profile: c_int,
        err: *mut c_char,
        errlen: usize,
    ) -> *mut W5Many;
    pub fn w5set_close(s: *mut W5Many);
    pub fn w5set_rows(s: *const W5Many) -> u64;
    pub fn w5set_ncols(s: *const W5Many) -> u32;
    pub fn w5set_card_ask(s: *mut W5Many, col: u32, start: u64, count: u64, out: *mut W5Card, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5set_card_read(s: *mut W5Many, col: u32, start: u64, count: u64, card: *mut W5Card, err: *mut c_char, errlen: usize) -> c_int;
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
    pub fn w5_sign_inside(path: *const c_char, private_path: *const c_char, password: *const c_char, file: *const c_char, time: *const c_char, version: i64, fp: *mut c_char, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5_sign_remove(path: *const c_char, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5_seal(path: *const c_char, out: *const c_char, secret: *const u8, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5_unseal(path: *const c_char, out: *const c_char, secret: *const u8, err: *mut c_char, errlen: usize) -> c_int;
    pub fn w5set_open_sealed(path: *const c_char, secret: *const u8, profile: c_int, err: *mut c_char, errlen: usize) -> *mut W5Many;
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
    pub fn vdb_address(path: *const c_char, database: *const c_char, table: *const c_char) -> *mut c_char;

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
    pub fn w5_change_days(w: *mut W5Write, days: u32);
    pub fn w5_change_lepton(w: *mut W5Write, on: c_int);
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
    pub fn vcol_box_program(path: *const c_char);
    pub fn w5set_open_safe(path: *const c_char, o: *const W5SafeOpt, fp: *mut c_char, err: *mut c_char, errlen: usize) -> *mut W5Many;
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

// ---- database files: porting/rust/rsport.h, and what db/db.h and db/nosql/nosql.h say of results and Keys sessions

#[repr(C)]
pub struct Vdb {
    _private: [u8; 0],
}
#[repr(C)]
pub struct VdbResult {
    _private: [u8; 0],
}
#[repr(C)]
pub struct VdbKeys {
    _private: [u8; 0],
}
#[repr(C)]
pub struct VdbKeyConn {
    _private: [u8; 0],
}

/// Text with a length; `p` null: none.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct VrsStr {
    pub p: *const u8,
    pub n: usize,
}

#[repr(C)]
pub struct VrsErr {
    pub code: i32,
    pub message: [c_char; 508],
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct VdbCell {
    pub kind: c_int,
    pub i: i64,
    pub f: f64,
    pub p: *const c_char,
    pub n: u64,
}

pub const VDB_T_NULL: c_int = 0;
pub const VDB_T_BOOL: c_int = 1;
pub const VDB_T_INT: c_int = 2;
pub const VDB_T_FLOAT: c_int = 3;
pub const VDB_T_DECIMAL: c_int = 4;
pub const VDB_T_DATE: c_int = 5;
pub const VDB_T_TEXT: c_int = 6;
pub const VDB_T_BYTES: c_int = 7;
pub const VDB_T_JSON: c_int = 8;

pub const VRS_CREATE: i32 = 1;
pub const VRS_READ_ONLY: i32 = 2;
pub const VRS_NO_COMPANION: i32 = 4;
pub const VRS_NORMAL: i32 = 8;
pub const VRS_PURGE_NOW: i32 = 16;
pub const VRS_KEEP_DAYS: i32 = 8;

pub const VDB_DO_USE: i32 = 1;
pub const VDB_DO_BEGIN: i32 = 2;
pub const VDB_DO_BEGIN_NOW: i32 = 3;
pub const VDB_DO_COMMIT: i32 = 4;
pub const VDB_DO_ROLLBACK: i32 = 5;
pub const VDB_DO_SAVEPOINT: i32 = 6;
pub const VDB_DO_RELEASE: i32 = 7;
pub const VDB_DO_WAL_ON: i32 = 8;
pub const VDB_DO_WAL_OFF: i32 = 9;
pub const VDB_DO_CHECKPOINT: i32 = 10;
pub const VDB_DO_VACUUM: i32 = 11;
pub const VDB_DO_VERIFY: i32 = 12;
pub const VDB_DO_STATE: i32 = 13;
pub const VDB_DO_DATABASES: i32 = 14;
pub const VDB_DO_TABLES: i32 = 15;
pub const VDB_DO_CREATE_DB: i32 = 16;
pub const VDB_DO_RENAME_DB: i32 = 17;
pub const VDB_DO_DROP_DB: i32 = 18;
pub const VDB_DO_RENAME: i32 = 19;
pub const VDB_DO_DROP: i32 = 20;
pub const VDB_DO_FOLD: i32 = 21;
pub const VDB_DO_BLOCK: i32 = 22;
pub const VDB_DO_TO_PLAIN: i32 = 23;
pub const VDB_DO_CODE_LIST: i32 = 24;
pub const VDB_DO_CODE_APPROVE: i32 = 25;
pub const VDB_DO_CODE_PUT: i32 = 26;
pub const VDB_DO_CODE_DROP: i32 = 27;
pub const VDB_DO_CODE_CHECK: i32 = 28;
pub const VDB_DO_LOGIN: i32 = 29;
pub const VDB_DO_CODE_LOOK: i32 = 30;
pub const VDB_DO_CODE_SET: i32 = 31;
pub const VDB_DO_CODE_CHANGES: i32 = 32;
pub const VDB_DO_CODE_USES: i32 = 33;
pub const VDB_DO_CODE_ALTER: i32 = 34;
pub const VDB_DO_CODE_IMPORT: i32 = 35;
pub const VDB_DO_TRIAL: i32 = 36;
pub const VDB_DO_CODE_STEP: i32 = 37;
pub const VDB_DO_CODE_RIGHTS: i32 = 38;
pub const VDB_DO_CODE_SHEET: i32 = 39;
pub const VDB_DO_CODE_TEXT: i32 = 40;

pub const VCOL_WORK_START: i32 = 1;
pub const VCOL_WORK_WAIT: i32 = 2;
pub const VCOL_WORK_NEXT: i32 = 3;
pub const VCOL_WORK_CANCEL: i32 = 4;
pub const VCOL_WORK_FORGET: i32 = 5;
pub const VCOL_WORK_STATE: i32 = 6;
pub const VCOL_WORK_LIMITS: i32 = 7;
pub const VCOL_WORK_DRAIN: i32 = 8;
pub const VCOL_WORK_END: i32 = 9;

pub const VCOL_LOG_START: i32 = 1;
pub const VCOL_LOG_STOP: i32 = 2;
pub const VCOL_LOG_FLUSH: i32 = 3;
pub const VCOL_LOG_LEVELS: i32 = 4;
pub const VCOL_LOG_LIMITS: i32 = 5;
pub const VCOL_LOG_OUTPUT: i32 = 6;
pub const VCOL_LOG_REMOVE: i32 = 7;
pub const VCOL_LOG_METRICS: i32 = 8;
pub const VCOL_LOG_END: i32 = 9;
pub const VCOL_LOG_AUDIT_START: i32 = 20;
pub const VCOL_LOG_AUDIT_STOP: i32 = 21;
pub const VCOL_LOG_AUDIT_EVENT: i32 = 22;
pub const VCOL_LOG_AUDIT_SIGN: i32 = 23;
pub const VCOL_LOG_AUDIT_VERIFY: i32 = 24;
pub const VCOL_LOG_CRASH_ON: i32 = 30;
pub const VCOL_LOG_CRASH_OFF: i32 = 31;

/// One record of the log, only there during the call (`porting/rust/rsport.h`).
#[repr(C)]
pub struct VrsLogRecord {
    pub wall_ns: u64,
    pub seq: u64,
    pub trace_id: u64,
    pub span_id: u64,
    pub raw: *const c_void,
    pub message: VrsStr,
    pub subsystem: VrsStr,
    pub code: VrsStr,
    pub file: VrsStr,
    pub func: VrsStr,
    pub level: i32,
    pub sys_errno: i32,
    pub line: u32,
    pub pid: u32,
    pub tid: u32,
}
/// `kind`: 1 text, 3 `i`, 4 `u`, 5 `f`, 6 a boolean in `i`.
#[repr(C)]
pub struct VrsLogField {
    pub name: VrsStr,
    pub text: VrsStr,
    pub i: i64,
    pub u: u64,
    pub f: f64,
    pub kind: i32,
}
/// Neither may unwind.
pub type VrsLogFn = unsafe extern "C" fn(ctx: *mut c_void, r: *const VrsLogRecord) -> i32;
pub type VrsLogDone = unsafe extern "C" fn(ctx: *mut c_void);

extern "C" {
    pub fn vrs_log(what: i32, options: VrsStr, out: *mut WJBuf, e: *mut VrsErr) -> i32;
    pub fn vrs_work(what: i32, options: VrsStr, out: *mut WJBuf, e: *mut VrsErr) -> i32;
    pub fn vrs_archive(options: VrsStr, data: VrsStr, out: *mut WJBuf, e: *mut VrsErr) -> i32;
    pub fn vrs_fs(options: VrsStr, data: VrsStr, out: *mut WJBuf, e: *mut VrsErr) -> i32;
    pub fn vrs_versions(options: VrsStr, out: *mut WJBuf, e: *mut VrsErr) -> i32;
    pub fn vrs_perms(options: VrsStr, out: *mut WJBuf, e: *mut VrsErr) -> i32;
    pub fn vrs_submit(options: VrsStr, run: Option<unsafe extern "C" fn(usize) -> i64>, over: Option<unsafe extern "C" fn(usize, i64)>, ctx: usize, out: *mut WJBuf, e: *mut VrsErr) -> i32;
    pub fn vrs_log_field(raw: *const c_void, at: *mut u32, out: *mut VrsLogField) -> i32;
    pub fn vrs_log_to(levels: VrsStr, f: Option<VrsLogFn>, done: Option<VrsLogDone>, ctx: *mut c_void, e: *mut VrsErr) -> i32;
}

extern "C" {
    pub fn vrs_bytes_free(b: *mut WJBuf);
    pub fn vrs_open(path: VrsStr, wait_ms: u32, flags: i32, out: *mut *mut Vdb, e: *mut VrsErr) -> i32;
    pub fn vrs_close(d: *mut Vdb, e: *mut VrsErr) -> i32;
    pub fn vrs_limits(d: *mut Vdb, memory: u64, stop: *const i32);
    pub fn vrs_do(d: *mut Vdb, what: i32, a: VrsStr, b: VrsStr, out: *mut WJBuf, e: *mut VrsErr) -> i64;
    pub fn vrs_exec(d: *mut Vdb, sql: VrsStr, params: *const VdbCell, n: u32, out: *mut *mut VdbResult, e: *mut VrsErr) -> i32;
    pub fn vrs_doc(d: *mut Vdb, command: VrsStr, out: *mut WJBuf, e: *mut VrsErr) -> i32;
    pub fn vrs_import(dump: VrsStr, dst: VrsStr, options: VrsStr, report: *mut WJBuf, e: *mut VrsErr) -> i32;
    pub fn vrs_export(src: VrsStr, dump: VrsStr, options: VrsStr, report: *mut WJBuf, e: *mut VrsErr) -> i32;
    pub fn vrs_sizes(out: *mut usize, n: usize) -> usize;
    pub fn vrs_backup(path: VrsStr, dst: VrsStr, e: *mut VrsErr) -> i32;
    pub fn vrs_key_open(d: *mut Vdb, sync: i32, memory: u64, out: *mut *mut VdbKeys, e: *mut VrsErr) -> i32;
    pub fn vrs_key_tick(s: *mut VdbKeys, e: *mut VrsErr) -> i32;
    pub fn vrs_key_flush(s: *mut VdbKeys, e: *mut VrsErr) -> i32;
    pub fn vrs_key_close(s: *mut VdbKeys, e: *mut VrsErr) -> i32;
    pub fn vrs_key(c: *mut VdbKeyConn, words: *const VrsStr, n: u32, out: *mut WJBuf, e: *mut VrsErr) -> i32;

    pub fn vdb_key_connect(s: *mut VdbKeys) -> *mut VdbKeyConn;
    pub fn vdb_key_leave(c: *mut VdbKeyConn);
    pub fn vdb_key_abandon(s: *mut VdbKeys);
    pub fn vdb_key_mail(c: *mut VdbKeyConn, out: *mut WJBuf) -> c_int;

    pub fn vdb_result_changed(s: *const VdbResult) -> u64;
    pub fn vdb_result_last_id(s: *const VdbResult) -> i64;
    pub fn vdb_result_notice(s: *const VdbResult) -> *const c_char;
    pub fn vdb_result_rows(s: *const VdbResult) -> u64;
    pub fn vdb_result_cols(s: *const VdbResult) -> u32;
    pub fn vdb_result_name(s: *const VdbResult, col: u32) -> *const c_char;
    pub fn vdb_result_cell(s: *mut VdbResult, row: u64, col: u32) -> *const VdbCell;
    pub fn vdb_result_free(s: *mut VdbResult);
}

#[cfg(test)]
mod tests {
    use super::*;
    /// The structures above are written by hand: a field that only C has would shift all that follow it.
    #[test]
    fn structures_as_in_c() {
        macro_rules! sizes { ($($t:ident)*) => { [$((stringify!($t), std::mem::size_of::<$t>())),*] } }
        let own = sizes!(VuLimits W5SafeOpt W5Val WJBuf W5VersionInfo W5Integrity W5DateTime W5ScanOpt W5Range W5Op W5StreamOpt W5Arr W5In W5FileStats W5ColInfo W5Pred ArrowSchema ArrowArray W5IO W5Card VrsStr VrsErr VdbCell VrsLogRecord VrsLogField W5Keep);
        let mut c = vec![0usize; own.len()];
        assert_eq!(unsafe { vrs_sizes(c.as_mut_ptr(), c.len()) }, own.len());
        for ((name, size), c) in own.iter().zip(&c) {
            assert_eq!(size, c, "{name}");
        }
    }
}
