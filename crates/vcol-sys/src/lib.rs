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
}
