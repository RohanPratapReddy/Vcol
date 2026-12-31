//! The service of the app (utils/app/desk.h) in this program. All of its logic is in C; this only carries bytes.
use std::ffi::{c_char, c_int, c_void, CStr, CString};
use std::path::Path;
use std::sync::RwLock;
use tauri::ipc::{Channel, InvokeResponseBody};

// links the C library and the safe reader that it calls
extern crate vcol_sys;

#[repr(C)]
struct Raw {
    _p: [u8; 0],
}
type Say = unsafe extern "C" fn(*mut c_void, *const u8, u64);
extern "C" {
    fn vdk_open(d: *mut *mut Raw, password: *const c_char, locked: *mut c_int, err: *mut c_char, errlen: usize) -> c_int;
    fn vdk_page(d: *mut Raw, say: Say, ctx: *mut c_void, err: *mut c_char, errlen: usize) -> c_int;
    fn vdk_ask(d: *mut Raw, p: *const u8, n: u64) -> c_int;
    fn vdk_folder(d: *mut Raw, path: *const c_char, no: *mut u32, err: *mut c_char, errlen: usize) -> c_int;
    fn vdk_name(d: *const Raw, no: u32, name: *mut c_char, room: usize) -> c_int;
    fn vdk_close(d: *mut Raw);
}

type Said = Channel<InvokeResponseBody>;

/// Not null and not closed yet. The functions of desk.h may be called from every thread.
struct Handle(*mut Raw);
unsafe impl Send for Handle {}
unsafe impl Sync for Handle {}

/// The lock is for its beginning and its end: the calls in between only read it. `page` keeps two pages from beginning at once.
#[derive(Default)]
pub struct Service {
    d: RwLock<Option<Handle>>,
    page: std::sync::Mutex<()>,
}

pub enum Open {
    Ready,
    Locked(String),
}

fn text(err: &[c_char]) -> String {
    // SAFETY: the C side ends it with a zero, and it was all zeros before
    unsafe { CStr::from_ptr(err.as_ptr()) }.to_string_lossy().into_owned()
}

/// Called by threads of the C side, one at a time. The last call has no bytes: nobody uses ctx after it.
unsafe extern "C" fn say(ctx: *mut c_void, p: *const u8, n: u64) {
    if p.is_null() {
        let said = Box::from_raw(ctx.cast::<Said>());
        let _ = said.send(InvokeResponseBody::Raw(Vec::new()));
        return;
    }
    let said = &*ctx.cast::<Said>();
    let _ = said.send(InvokeResponseBody::Raw(std::slice::from_raw_parts(p, n as usize).to_vec()));
}

impl Service {
    pub fn open(&self, password: Option<&str>) -> Result<Open, String> {
        let mut d = self.d.write().map_err(|_| "broken")?;
        if d.is_some() {
            return Ok(Open::Ready);
        }
        let pw = password.map(CString::new).transpose().map_err(|_| "This password cannot be right.")?;
        let (mut raw, mut locked, mut err) = (std::ptr::null_mut(), 0, [0 as c_char; 600]);
        // SAFETY: all pointers are good until the call returns
        let rc = unsafe { vdk_open(&mut raw, pw.as_ref().map_or(std::ptr::null(), |p| p.as_ptr()), &mut locked, err.as_mut_ptr(), err.len()) };
        if let Some(p) = pw {
            p.into_bytes().fill(0);
        }
        if rc == 0 {
            *d = Some(Handle(raw));
            Ok(Open::Ready)
        } else if locked != 0 {
            Ok(Open::Locked(text(&err)))
        } else {
            Err(text(&err))
        }
    }

    pub fn page(&self, said: Said) -> Result<(), String> {
        let _one = self.page.lock().map_err(|_| "broken")?;
        self.with(|d| {
            let ctx = Box::into_raw(Box::new(said));
            let mut err = [0 as c_char; 600];
            // SAFETY: ctx is given back by the last call of say; when the page did not begin there is none
            if unsafe { vdk_page(d, say, ctx.cast(), err.as_mut_ptr(), err.len()) } != 0 {
                drop(unsafe { Box::from_raw(ctx) });
                return Err(text(&err));
            }
            Ok(())
        })
    }

    /// Several messages, each behind its length: 4 bytes, the smallest first.
    pub fn ask(&self, mut all: &[u8]) -> Result<(), String> {
        self.with(|d| {
            while let Some((n, rest)) = all.split_first_chunk::<4>() {
                let one = rest.get(..u32::from_le_bytes(*n) as usize).ok_or("a broken message")?;
                // SAFETY: the C side copies it
                if unsafe { vdk_ask(d, one.as_ptr(), one.len() as u64) } != 0 {
                    return Err("there is no page".into());
                }
                all = &rest[one.len()..];
            }
            Ok(())
        })
    }

    /// The number of this folder, or of the one that this file is in.
    pub fn folder(&self, path: &Path) -> Result<u32, String> {
        let p = path.to_str().and_then(|s| CString::new(s).ok()).ok_or_else(|| format!("{}: this name is no text", path.display()))?;
        self.with(|d| {
            let (mut no, mut err) = (0, [0 as c_char; 600]);
            // SAFETY: as above
            match unsafe { vdk_folder(d, p.as_ptr(), &mut no, err.as_mut_ptr(), err.len()) } {
                0 => Ok(no),
                _ => Err(text(&err)),
            }
        })
    }

    pub fn folders(&self) -> Vec<String> {
        self.with(|d| {
            let mut name = [0 as c_char; 1100];
            // SAFETY: as above
            Ok((0..).map_while(|k| (unsafe { vdk_name(d, k, name.as_mut_ptr(), name.len()) } == 0).then(|| text(&name))).collect())
        })
        .unwrap_or_default()
    }

    pub fn close(&self) {
        if let Ok(Some(d)) = self.d.write().map(|mut d| d.take()) {
            // SAFETY: nobody else has it any more
            unsafe { vdk_close(d.0) }
        }
    }

    fn with<T>(&self, f: impl FnOnce(*mut Raw) -> Result<T, String>) -> Result<T, String> {
        match self.d.read().map_err(|_| "broken")?.as_ref() {
            Some(d) => f(d.0),
            None => Err("Vcol is locked or closing.".into()),
        }
    }
}
