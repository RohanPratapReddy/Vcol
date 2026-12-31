//! The functions for C. vcol/src/backend/utils/app/door.h declares them by hand: change both together. All `unsafe` of this crate is here.
#![deny(unsafe_op_in_unsafe_fn)]
use crate::serve::{open, Answer, Door, House, Line, Rules};
use std::ffi::{c_char, c_int, c_void, CStr, CString};
use std::net::TcpListener;
use std::panic::{catch_unwind, AssertUnwindSafe};

/// What `get` fills in. `kind` and `body` stay where they are for as long as the program runs; `body` null: `text`, which ends with a zero, is what is sent.
#[repr(C)]
pub struct VcolDoorPage { pub kind: *const c_char, pub body: *const u8, pub n: u64, pub gzip: c_int, pub text: [c_char; 64] }
pub struct VcolDoorLine(Line);
pub struct VcolDoor(#[allow(dead_code)] Door);

/// The functions behind the door. All of them may be called from several threads at once, those with a guest one after the other for each guest.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct VcolDoorHouse {
    pub ctx: *mut c_void,
    /// The number of the answer: 200, 400, 403, 404.
    pub get: unsafe extern "C" fn(ctx: *mut c_void, path: *const c_char, origin: c_int, out: *mut VcolDoorPage) -> c_int,
    /// The guest, or null. `line` is good until `gone` comes back.
    pub come: unsafe extern "C" fn(ctx: *mut c_void, line: *const VcolDoorLine) -> *mut c_void,
    /// 0, or the number the connection ends with. The bytes may be written over.
    pub ask: unsafe extern "C" fn(guest: *mut c_void, p: *mut u8, n: u64) -> c_int,
    pub wait: unsafe extern "C" fn(guest: *mut c_void),
    pub gone: unsafe extern "C" fn(guest: *mut c_void),
}
// SAFETY: whoever calls vcol_door_open promises that its functions may be called from every thread
unsafe impl Send for VcolDoorHouse {}
unsafe impl Sync for VcolDoorHouse {}
pub struct Guest { of: *mut c_void, _line: Box<VcolDoorLine> }
// SAFETY: as above; only one thread has it at a time
unsafe impl Send for Guest {}

impl House for VcolDoorHouse {
    type Guest = Guest;
    fn get(&self, path: &str, origin: bool) -> Answer {
        let mut o = VcolDoorPage { kind: std::ptr::null(), body: std::ptr::null(), n: 0, gzip: 0, text: [0; 64] };
        // the head of a request has no zero in it
        let Ok(p) = CString::new(path) else { return broken() };
        // SAFETY: path and out are good until it comes back
        let code = unsafe { (self.get)(self.ctx, p.as_ptr(), c_int::from(origin), &mut o) };
        zeroize::Zeroize::zeroize(&mut p.into_bytes());
        // SAFETY: C promises that kind is a text for as long as the program runs
        let Some(kind) = (!o.kind.is_null()).then(|| unsafe { CStr::from_ptr(o.kind) }).and_then(|k| k.to_str().ok()) else { return broken() };
        let body = if o.body.is_null() {
            o.text[63] = 0;
            // SAFETY: it ends within the 64 bytes
            unsafe { CStr::from_ptr(o.text.as_ptr()) }.to_bytes().to_vec().into()
        } else {
            let Ok(n) = usize::try_from(o.n) else { return broken() };
            // SAFETY: C promises that these bytes stay for as long as the program runs
            unsafe { std::slice::from_raw_parts(o.body, n) }.into()
        };
        Answer { code: u16::try_from(code).unwrap_or(400), kind, body, gzip: o.gzip != 0 }
    }
    fn come(&self, line: Line) -> Option<Guest> {
        let line = Box::new(VcolDoorLine(line));
        // SAFETY: the box moves with the guest and does not move what is in it
        let of = unsafe { (self.come)(self.ctx, &*line) };
        (!of.is_null()).then_some(Guest { of, _line: line })
    }
    fn ask(&self, g: &mut Guest, m: &mut [u8]) -> Result<(), u16> {
        // SAFETY: the guest is there until gone, and the bytes until it comes back
        match unsafe { (self.ask)(g.of, m.as_mut_ptr(), m.len() as u64) } { 0 => Ok(()), why => Err(u16::try_from(why).unwrap_or(1011)) }
    }
    // SAFETY: the guest is there until gone, which is called once
    fn wait(&self, g: &mut Guest) { unsafe { (self.wait)(g.of) } }
    fn gone(&self, g: Guest) { unsafe { (self.gone)(g.of) } }
}
fn broken() -> Answer { Answer { code: 400, kind: "text/plain; charset=utf-8", body: b"no request\n"[..].into(), gzip: false } }

/// # Safety
/// `fd` is a socket that listens, and nobody else uses or closes it from here on.
#[cfg(unix)]
unsafe fn listener(fd: i64) -> Option<TcpListener> {
    // SAFETY: the promise of the caller
    i32::try_from(fd).ok().filter(|&fd| fd >= 0).map(|fd| unsafe { std::os::fd::FromRawFd::from_raw_fd(fd) })
}
/// # Safety
/// As above.
#[cfg(windows)]
unsafe fn listener(fd: i64) -> Option<TcpListener> {
    // SAFETY: the promise of the caller
    u64::try_from(fd).ok().map(|fd| unsafe { std::os::windows::io::FromRawSocket::from_raw_socket(fd) })
}

/// Opens the door at a socket that listens, which belongs to it from here on. most: bytes of a message. Null: it did not work, and `err` says why.
///
/// # Safety
/// `house` and `host` are good until this comes back, its functions and `ctx` until `vcol_door_close` does; `fd` listens; `err` points at `errlen` bytes that can be written, or is null.
#[no_mangle]
pub unsafe extern "C" fn vcol_door_open(fd: i64, host: *const c_char, most: u64, house: *const VcolDoorHouse, err: *mut c_char, errlen: usize) -> *mut VcolDoor {
    let made = catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: the promise of the caller
        let l = unsafe { listener(fd) }.ok_or("no socket")?;
        if house.is_null() || host.is_null() { return Err("invalid argument".to_string()); }
        // SAFETY: the promise of the caller
        let (house, host) = unsafe { (*house, CStr::from_ptr(host)) };
        let rules = Rules::new(host.to_str().map_err(|e| e.to_string())?.into(), usize::try_from(most).map_err(|e| e.to_string())?);
        open(l, house, rules).map_err(|e| e.to_string())
    }));
    let why = match made {
        Ok(Ok(d)) => return Box::into_raw(Box::new(VcolDoor(d))),
        Ok(Err(why)) => why,
        Err(_) => "the door itself failed".into(),
    };
    if !err.is_null() && errlen > 0 {
        let mut k = why.len().min(errlen - 1);
        while !why.is_char_boundary(k) { k -= 1; }
        // SAFETY: k < errlen, and the text is not the memory of the caller
        unsafe {
            std::ptr::copy_nonoverlapping(why.as_ptr(), err.cast::<u8>(), k);
            *err.add(k) = 0;
        }
    }
    std::ptr::null_mut()
}
/// Nobody comes in any more, and all connections end; what was being asked is finished first, and `gone` was called for everyone when this comes back.
///
/// # Safety
/// `d` is from `vcol_door_open` and is not used again, or it is null. Not from one of the functions of the house.
#[no_mangle]
pub unsafe extern "C" fn vcol_door_close(d: *mut VcolDoor) {
    if d.is_null() { return; }
    // SAFETY: the promise of the caller
    let d = unsafe { Box::from_raw(d) };
    let _ = catch_unwind(AssertUnwindSafe(|| drop(d)));
}
/// One whole answer. Comes back when it has gone out: 0, or -1: this page is not there any more. From every thread; answers go out in the order in which they come here.
///
/// # Safety
/// `l` is from `come`, and `gone` has not come back yet; `p` points at `n` bytes.
#[no_mangle]
pub unsafe extern "C" fn vcol_door_say(l: *const VcolDoorLine, p: *const u8, n: u64) -> c_int {
    let Ok(n) = usize::try_from(n) else { return -1 };
    if l.is_null() || (p.is_null() && n > 0) || n > isize::MAX as usize { return -1; }
    // SAFETY: the promise of the caller
    let (l, p) = unsafe { (&*l, if n == 0 { &[] } else { std::slice::from_raw_parts(p, n) }) };
    match catch_unwind(AssertUnwindSafe(|| l.0.say(p))) { Ok(true) => 0, _ => -1 }
}
