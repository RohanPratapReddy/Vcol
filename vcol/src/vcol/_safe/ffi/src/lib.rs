//! What `w5set_open_safe` in vcol.c calls before any C code reads a file from others, once a program has said `w5_safe_checker(vcol_safe_check)`.
//! All `unsafe` code of the safe reader is here: borrowing the bytes of the caller, and writing the message.
//! utils/utils.h declares the same struct (VcolSafeLimits) and function by hand: change both together.
#![deny(unsafe_op_in_unsafe_fn)]
use std::ffi::{c_char, c_int};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::sync::OnceLock;
use vcol_safe::{Limits, OpenOptions, SafeFile};

/// 0: the default of the reader.
#[repr(C)]
pub struct VcolSafeLimits {
    pub max_file_bytes: u64,
    pub max_rows: u64,
    pub max_columns: u64,
    pub max_decoded: u64,
    pub no_nan: u64,
}

/// SHA-256 of `n` bytes at `p` into 32 bytes at `out`.
pub type Hasher = unsafe extern "C" fn(p: *const u8, n: usize, out: *mut u8);
static HASHER: OnceLock<Hasher> = OnceLock::new();
fn sha256(b: &[u8]) -> [u8; 32] {
    match HASHER.get() {
        Some(h) => {
            let mut out = [0; 32];
            // SAFETY: a slice, and room for a digest; whoever gave the function promised that it does what `Hasher` says
            unsafe { h(b.as_ptr(), b.len(), out.as_mut_ptr()) };
            out
        }
        None => vcol_safe::integrity::sha256(b),
    }
}

/// Checks every byte and value of a safe file. 0: all is right; -1: refused, and `err` says why.
/// `hasher`: a faster SHA-256 than the one of the reader, the same one in every call, or null.
///
/// # Safety
/// `p` points at `n` bytes that nobody changes during the call, `limits` at a struct, `err` at `errlen` bytes that can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_check(p: *const u8, n: usize, limits: *const VcolSafeLimits, hasher: Option<Hasher>, err: *mut c_char, errlen: usize) -> c_int {
    let done = catch_unwind(AssertUnwindSafe(|| {
        if p.is_null() || limits.is_null() || n > isize::MAX as usize {
            return Err("invalid argument".to_string());
        }
        if let Some(h) = hasher {
            HASHER.get_or_init(|| h);
        }
        // SAFETY: not null, and the caller promises the rest
        let (bytes, l) = unsafe { (std::slice::from_raw_parts(p, n), &*limits) };
        let or = |v: u64, d: u64| if v == 0 { d } else { v };
        let d = Limits::default();
        let limits = Limits {
            max_file_bytes: or(l.max_file_bytes, d.max_file_bytes),
            max_rows: or(l.max_rows, d.max_rows),
            max_columns: or(l.max_columns, d.max_columns),
            max_decoded: or(l.max_decoded, d.max_decoded),
            no_nan: l.no_nan != 0,
            ..d
        };
        SafeFile::open_buf(bytes, &OpenOptions { limits, sha256: Some(sha256), ..Default::default() }).map(drop).map_err(|e| e.to_string())
    }));
    let text = match done {
        Ok(Ok(())) => return 0,
        Ok(Err(e)) => e,
        Err(_) => "the check itself failed".to_string(),                // a bug here must never let a file through
    };
    if !err.is_null() && errlen > 0 {
        let mut k = text.len().min(errlen - 1);
        while !text.is_char_boundary(k) {
            k -= 1;
        }
        // SAFETY: k < errlen, and the text is not the memory of the caller
        unsafe {
            std::ptr::copy_nonoverlapping(text.as_ptr(), err.cast::<u8>(), k);
            *err.add(k) = 0;
        }
    }
    -1
}
