//! The functions for C. vcol/src/backend/fs/check.h declares the same structs and functions by hand: change both together.
//! All `unsafe` of this crate is here: borrowing what the caller has, and writing answers into its memory.
#![deny(unsafe_op_in_unsafe_fn)]
use crate::rights::{Ask, Rights, Step};
use crate::{branch, pieces, side, Refusal, Result};
use std::ffi::{c_char, c_int};
use std::panic::{catch_unwind, AssertUnwindSafe};

/// Steps on the way to an entry: as many folders as there may be, the top one and the entry.
const STEPS_MOST: u64 = crate::limits::DEEP_MOST as u64 + 2;

#[repr(C)]
pub struct VcolSafeFsStep { pub policy: u64, pub own_grants: u32, pub here: u32 }
#[repr(C)]
pub struct VcolSafeFsAsk { pub user: u64, pub now: i64, pub perm: u64, pub owner: u64, pub group: u64, pub tenant: u64, pub mode: u32, pub kind: u32, pub step: *const VcolSafeFsStep, pub nstep: u64 }
#[repr(C)]
pub struct VcolSafeFsAnswer { pub right: u32, pub cls: u32, pub grant: u32, pub limit: u32, pub deny: u32, pub who: u32 }
pub struct VcolSafeFsRights { rights: Rights }

/// Runs `f`; a refusal or a panic becomes a message. A mistake here must never let anything through.
///
/// # Safety
/// `err` points at `errlen` bytes that can be written, or is null.
unsafe fn guarded<T>(err: *mut c_char, errlen: usize, f: impl FnOnce() -> Result<T>) -> Option<T> {
    let text = match catch_unwind(AssertUnwindSafe(f)) {
        Ok(Ok(v)) => return Some(v),
        Ok(Err(e)) => e.to_string(),
        Err(_) => "the check itself failed".to_string(),
    };
    if !err.is_null() && errlen > 0 {
        let mut k = text.len().min(errlen - 1);
        while !text.is_char_boundary(k) { k -= 1; }
        // SAFETY: k < errlen, and the text is not the memory of the caller
        unsafe {
            std::ptr::copy_nonoverlapping(text.as_ptr(), err.cast::<u8>(), k);
            *err.add(k) = 0;
        }
    }
    None
}
fn invalid() -> Refusal { Refusal("invalid argument".into()) }
/// # Safety
/// `p` points at `n` things that nobody changes meanwhile, or `n` is 0.
unsafe fn borrowed<'a, T>(p: *const T, n: u64) -> Result<&'a [T]> {
    if n == 0 { return Ok(&[]); }
    let n = usize::try_from(n).map_err(|_| invalid())?;
    let bytes = n.checked_mul(std::mem::size_of::<T>()).ok_or_else(invalid)?;
    if p.is_null() || !p.is_aligned() || bytes > isize::MAX as usize { return Err(invalid()); }
    // SAFETY: not null, aligned, not too long, and the caller promises the rest
    Ok(unsafe { std::slice::from_raw_parts(p, n) })
}

/// Every rule of a branch. 0, or -1 and `err` says why.
///
/// # Safety
/// `p` points at `n` bytes, `err` at `errlen` bytes that can be written, or it is null.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_fs_branch(p: *const u8, n: u64, err: *mut c_char, errlen: usize) -> c_int {
    // SAFETY: the promise of the caller, here and below
    unsafe { guarded(err, errlen, || branch::check(borrowed(p, n)?)) }.map_or(-1, |()| 0)
}
/// Every rule of a row of pieces. 0, or -1 and `err` says why.
///
/// # Safety
/// As for `vcol_safe_fs_branch`.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_fs_pieces(p: *const u8, n: u64, err: *mut c_char, errlen: usize) -> c_int {
    // SAFETY: the promise of the caller
    unsafe { guarded(err, errlen, || pieces::check(borrowed(p, n)?)) }.map_or(-1, |()| 0)
}
/// Every rule of a file with several names. 0, or -1 and `err` says why.
///
/// # Safety
/// As for `vcol_safe_fs_branch`.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_fs_shared(p: *const u8, n: u64, err: *mut c_char, errlen: usize) -> c_int {
    // SAFETY: the promise of the caller
    unsafe { guarded(err, errlen, || side::shared(borrowed(p, n)?)) }.map_or(-1, |()| 0)
}
/// Every rule of the attributes of an entry. 0, or -1 and `err` says why.
///
/// # Safety
/// As for `vcol_safe_fs_branch`.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_fs_attributes(p: *const u8, n: u64, err: *mut c_char, errlen: usize) -> c_int {
    // SAFETY: the promise of the caller
    unsafe { guarded(err, errlen, || side::attributes(borrowed(p, n)?)) }.map_or(-1, |()| 0)
}
/// Every rule of the older versions of a file. 0, or -1 and `err` says why.
///
/// # Safety
/// As for `vcol_safe_fs_branch`.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_fs_versions(p: *const u8, n: u64, err: *mut c_char, errlen: usize) -> c_int {
    // SAFETY: the promise of the caller
    unsafe { guarded(err, errlen, || side::versions(borrowed(p, n)?)) }.map_or(-1, |()| 0)
}
/// Users, groups and rules, checked. Null: refused, and `err` says why. It ends with `vcol_safe_fs_rights_close`.
///
/// # Safety
/// As for `vcol_safe_fs_branch`.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_fs_rights_open(p: *const u8, n: u64, err: *mut c_char, errlen: usize) -> *mut VcolSafeFsRights {
    // SAFETY: the promise of the caller
    unsafe { guarded(err, errlen, || Ok(Box::new(VcolSafeFsRights { rights: Rights::open(borrowed(p, n)?)? }))) }.map_or(std::ptr::null_mut(), Box::into_raw)
}
/// # Safety
/// `r` came from `vcol_safe_fs_rights_open` and is not used afterwards, or is null.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_fs_rights_close(r: *mut VcolSafeFsRights) {
    if !r.is_null() {
        // SAFETY: it came from Box::into_raw, and the caller gives it back once
        drop(unsafe { Box::from_raw(r) });
    }
}
/// What somebody may do at an entry. 0; -1: refused, `err` says why, and `out` is not written.
///
/// # Safety
/// `r` is open and used by nobody else meanwhile, `a` points at a question whose `step` has `nstep` steps, `out` at an answer that can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_fs_right(r: *mut VcolSafeFsRights, a: *const VcolSafeFsAsk, out: *mut VcolSafeFsAnswer, err: *mut c_char, errlen: usize) -> c_int {
    let f = || {
        // SAFETY: the promise of the caller, here and below
        let (r, a) = (unsafe { r.as_mut() }.ok_or_else(invalid)?, unsafe { a.as_ref() }.ok_or_else(invalid)?);
        if out.is_null() || a.nstep > STEPS_MOST { return Err(invalid()); }
        let steps: Vec<Step> = unsafe { borrowed(a.step, a.nstep) }?.iter().map(|s| Step { policy: s.policy, own_grants: s.own_grants != 0, here: s.here != 0 }).collect();
        let o = r.rights.right(&Ask { user: a.user, now: a.now, tenant: a.tenant, mode: a.mode, perm: a.perm, kind: a.kind, owner: a.owner, group: a.group }, &steps)?;
        let o = VcolSafeFsAnswer { right: o.right.into(), cls: o.class.into(), grant: o.grant.into(), limit: o.limit.into(), deny: o.deny.into(), who: o.who };
        // SAFETY: not null, and the caller promises that it can be written
        unsafe { out.write(o) };
        Ok(())
    };
    // SAFETY: the promise of the caller
    unsafe { guarded(err, errlen, f) }.map_or(-1, |()| 0)
}
