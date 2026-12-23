#![allow(non_camel_case_types, non_snake_case)]

use std::os::raw::{c_char, c_int, c_void};

#[repr(C)]
pub struct W5Many {
    _private: [u8; 0],
}

#[repr(C)]
pub struct W5Val {
    pub p: *const u8,
    pub n: u64,
    pub off: *const u64,
    pub valid: *const u8,
    pub hold: *mut c_void,
    pub dt: u32,
    pub elem: u32,
    pub flags: u32,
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
        opts: *const c_void,
        err: *mut c_char,
        errlen: usize,
    ) -> c_int;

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
