//! The functions for C. vcol/src/backend/utils/app/wire.h declares them by hand: change both together. All `unsafe` of this crate is here.
#![deny(unsafe_op_in_unsafe_fn)]
use crate::check::{ask, say, Asked, From};
use std::ffi::{c_char, c_int};
use std::panic::catch_unwind;

/// # Safety
/// `err` points at `errlen` bytes that can be written, or is null.
unsafe fn tell(err: *mut c_char, errlen: usize, text: &str) {
    if err.is_null() || errlen == 0 { return; }
    let mut k = text.len().min(errlen - 1);
    while !text.is_char_boundary(k) { k -= 1; }
    // SAFETY: k < errlen, and the text is not the memory of the caller
    unsafe {
        std::ptr::copy_nonoverlapping(text.as_ptr(), err.cast::<u8>(), k);
        *err.add(k) = 0;
    }
}
/// # Safety
/// `p` points at `n` bytes that nobody changes meanwhile, or `n` is 0.
unsafe fn borrowed<'a>(p: *const u8, n: u64) -> Option<&'a [u8]> {
    if n == 0 { return Some(&[]); }
    let n = usize::try_from(n).ok().filter(|&n| n <= isize::MAX as usize && !p.is_null())?;
    // SAFETY: not null, not too long, and the caller promises the rest
    Some(unsafe { std::slice::from_raw_parts(p, n) })
}

/// One question. from: 0 a page before its Hello, 1 a page, 2 another computer. 0: good. 1: refused, `*id` is its number and `err` says why. 2: nobody knows this kind of question. -1: noise, the
/// connection has to end. A mistake in here is noise as well.
///
/// # Safety
/// `p` points at `n` bytes, `id` at a number, `err` at `errlen` bytes that can be written, or it is null.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_wire_ask(p: *const u8, n: u64, from: c_int, id: *mut u64, err: *mut c_char, errlen: usize) -> c_int {
    let from = match from { 1 => From::Page, 2 => From::Computer, _ => From::Stranger };
    // SAFETY: the promise of the caller
    let Some(b) = (unsafe { borrowed(p, n) }) else { return -1 };
    let (rc, no, why) = match catch_unwind(|| ask(b, from)) {
        Ok(Asked::Good { id, .. }) => (0, id, String::new()),
        Ok(Asked::Refused { id, why }) => (1, id, why.to_string()),
        Ok(Asked::Unknown { id }) => (2, id, "this service does not know such a question".into()),
        Ok(Asked::Noise(why)) => (-1, 0, why.to_string()),
        Err(_) => (-1, 0, "the check itself failed".into()),
    };
    // SAFETY: the promise of the caller
    unsafe {
        if !id.is_null() { *id = no; }
        tell(err, errlen, &why);
    }
    rc
}
/// One answer of another computer. 0, or -1 and `err` says why.
///
/// # Safety
/// `p` points at `n` bytes, `err` at `errlen` bytes that can be written, or it is null.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_wire_say(p: *const u8, n: u64, err: *mut c_char, errlen: usize) -> c_int {
    // SAFETY: the promise of the caller
    let why = match (unsafe { borrowed(p, n) }).map(|b| catch_unwind(|| say(b))) {
        Some(Ok(Ok(_))) => return 0,
        Some(Ok(Err(why))) => why.to_string(),
        Some(Err(_)) => "the check itself failed".into(),
        None => "invalid argument".into(),
    };
    // SAFETY: the promise of the caller
    unsafe { tell(err, errlen, &why) };
    -1
}
