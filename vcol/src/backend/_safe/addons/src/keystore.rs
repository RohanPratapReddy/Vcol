//! The key store of the system, for the seed of the key of addon.dat (secrets.rs; option (c) of .dmp/design/install-folder.md, decided by the user; the stores of Linux and macOS approved 2026-12-31).
//!
//!   Windows   DPAPI (crypt32, part of Windows): the seed lies in addon.key beside addon.dat, sealed by the system for this account
//!   macOS     the login Keychain (Security framework, part of macOS): a generic password, service "Vcol addon.dat", account = the folder of addon.dat
//!   Linux     the Secret Service (GNOME Keyring, KWallet ..) through libsecret, loaded when the program runs and only if it is there; nothing is needed to build Vcol.
//!             Without libsecret or without a session bus (a server, a container, ssh) there is none
//!
//! Where there is none, or it refuses, secrets.rs hides the key in the program instead. The seed is 64 random bytes, kept as 128 hexadecimal digits. The store may ask the user once (a locked keyring).
//! The only `unsafe` outside ffi.rs: the calls into these systems.
use crate::{Refusal, Result};
use std::path::Path;
use zeroize::Zeroizing;

/// Is there one here? Cheap: the store itself is asked only when the seed is needed.
pub fn there() -> bool { imp::there() }
/// Its name, for `vcol setup --where`.
pub fn name() -> &'static str { imp::NAME }
/// The seed for the addon.dat in `dir`. make: draw one and keep it there when there is none.
pub fn seed(dir: &Path, make: bool) -> Result<Zeroizing<[u8; 64]>> { imp::seed(dir, make) }

#[allow(dead_code)]
fn fresh() -> Zeroizing<[u8; 64]> {
    use chacha20poly1305::aead::rand_core::RngCore;
    let mut s = Zeroizing::new([0u8; 64]);
    chacha20poly1305::aead::OsRng.fill_bytes(&mut s[..]);
    s
}
#[allow(dead_code)]
fn to_text(s: &[u8; 64]) -> Zeroizing<String> { Zeroizing::new(crate::secrets::hex(s)) }
#[allow(dead_code)]
fn from_text(t: &[u8]) -> Result<Zeroizing<[u8; 64]>> {
    let bad = || Refusal::NotAllowed("the key store holds a key of a wrong form for addon.dat".into());
    if t.len() != 128 { return Err(bad()); }
    let mut o = Zeroizing::new([0u8; 64]);
    for k in 0..64 {
        let s = std::str::from_utf8(&t[2 * k..2 * k + 2]).map_err(|_| bad())?;
        o[k] = u8::from_str_radix(s, 16).map_err(|_| bad())?;
    }
    Ok(o)
}
#[allow(dead_code)]
fn account(dir: &Path) -> String { dir.display().to_string() }

/* ---------------------------------------------------------------- Windows */

#[cfg(windows)]
#[allow(unsafe_code)]
mod imp {
    use super::{fresh, Refusal, Result};
    use crate::io;
    use std::ffi::c_void;
    use std::fs;
    use std::io::Write;
    use std::path::Path;
    use zeroize::Zeroizing;

    pub const NAME: &str = "the key store of Windows (DPAPI), for this account";
    pub fn there() -> bool { true }
    const FILE: &str = "addon.key";
    const UI_FORBIDDEN: u32 = 0x1;
    const ENTROPY: &[u8] = b"vcol addon.dat seed 1";

    #[repr(C)]
    struct Blob { cb: u32, pb: *mut u8 }
    #[link(name = "crypt32")]
    extern "system" {
        fn CryptProtectData(data_in: *const Blob, description: *const u16, entropy: *const Blob, reserved: *mut c_void, prompt: *mut c_void, flags: u32, data_out: *mut Blob) -> i32;
        fn CryptUnprotectData(data_in: *const Blob, description: *mut *mut u16, entropy: *const Blob, reserved: *mut c_void, prompt: *mut c_void, flags: u32, data_out: *mut Blob) -> i32;
    }
    #[link(name = "kernel32")]
    extern "system" { fn LocalFree(mem: *mut c_void) -> *mut c_void; }

    fn call(input: &[u8], seal: bool) -> Option<Zeroizing<Vec<u8>>> {
        let n = u32::try_from(input.len()).ok()?;
        let i = Blob { cb: n, pb: input.as_ptr().cast_mut() };
        let e = Blob { cb: ENTROPY.len() as u32, pb: ENTROPY.as_ptr().cast_mut() };
        let mut o = Blob { cb: 0, pb: std::ptr::null_mut() };
        // SAFETY: the blobs point at buffers that live during the call; what the system gives back is copied and then freed with LocalFree, as its documentation says
        let ok = unsafe {
            if seal { CryptProtectData(&i, std::ptr::null(), &e, std::ptr::null_mut(), std::ptr::null_mut(), UI_FORBIDDEN, &mut o) }
            else { CryptUnprotectData(&i, std::ptr::null_mut(), &e, std::ptr::null_mut(), std::ptr::null_mut(), UI_FORBIDDEN, &mut o) }
        };
        if ok == 0 || o.pb.is_null() { return None; }
        // SAFETY: on success pb points at cb bytes that the system allocated
        let out = Zeroizing::new(unsafe { std::slice::from_raw_parts(o.pb, o.cb as usize) }.to_vec());
        // SAFETY: wipe and free what the system allocated; it is not used afterwards
        unsafe { std::ptr::write_bytes(o.pb, 0, o.cb as usize); LocalFree(o.pb.cast()); }
        Some(out)
    }
    pub fn seed(dir: &Path, make: bool) -> Result<Zeroizing<[u8; 64]>> {
        let p = dir.join(FILE);
        match fs::read(&p) {
            Ok(b) => {
                let s = call(&b, false).ok_or_else(|| Refusal::NotAllowed(format!("{}: the key store of Windows does not open it for this account", p.display())))?;
                let a: [u8; 64] = s.as_slice().try_into().map_err(|_| Refusal::NotAllowed(format!("{}: a key of a wrong length", p.display())))?;
                Ok(Zeroizing::new(a))
            }
            Err(e) if e.kind() == std::io::ErrorKind::NotFound && make => {
                let s = fresh();
                let b = call(&s[..], true).ok_or_else(|| Refusal::Io("the key store of Windows did not seal the key".into()))?;
                let t = dir.join(format!("{FILE}.{}", std::process::id()));
                let w = fs::OpenOptions::new().write(true).create_new(true).open(&t).and_then(|mut f| { f.write_all(&b)?; f.sync_all() }).and_then(|()| fs::rename(&t, &p));
                w.map_err(|e| { let _ = fs::remove_file(&t); io(&p, e) })?;
                Ok(s)
            }
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => Err(Refusal::NotAllowed(format!("{} is missing", p.display()))),
            Err(e) => Err(io(&p, e)),
        }
    }
}

/* ---------------------------------------------------------------- macOS */

#[cfg(target_os = "macos")]
#[allow(unsafe_code)]
mod imp {
    use super::{account, fresh, from_text, to_text, Refusal, Result};
    use std::ffi::c_void;
    use std::path::Path;
    use zeroize::Zeroizing;

    pub const NAME: &str = "the login Keychain of macOS";
    pub fn there() -> bool { true }
    const SERVICE: &[u8] = b"Vcol addon.dat";
    const NOT_FOUND: i32 = -25300;                                    // errSecItemNotFound

    // the plain calls of the Keychain: old, still there, and without the dictionaries of CoreFoundation
    #[link(name = "Security", kind = "framework")]
    extern "C" {
        fn SecKeychainFindGenericPassword(keychain: *const c_void, service_len: u32, service: *const u8, account_len: u32, account: *const u8, password_len: *mut u32, password: *mut *mut c_void, item: *mut *mut c_void) -> i32;
        fn SecKeychainAddGenericPassword(keychain: *mut c_void, service_len: u32, service: *const u8, account_len: u32, account: *const u8, password_len: u32, password: *const c_void, item: *mut *mut c_void) -> i32;
        fn SecKeychainItemFreeContent(attributes: *mut c_void, data: *mut c_void) -> i32;
        fn SecKeychainGetUserInteractionAllowed(state: *mut u8) -> i32;
        fn SecKeychainSetUserInteractionAllowed(state: u8) -> i32;
    }
    /// Without this the Keychain opens a window when it is locked or missing, and waits for somebody: over SSH, in a service or in a script for ever. So a window only for a person at a terminal; else
    /// an error comes at once. What the program around us had set comes back.
    struct Quiet(Option<u8>);
    impl Quiet {
        fn new() -> Self {
            use std::io::IsTerminal;
            if std::io::stdin().is_terminal() && std::io::stderr().is_terminal() { return Self(None); }
            let mut was = 1u8;
            // SAFETY: `was` is one byte that lives during the call
            unsafe { if SecKeychainGetUserInteractionAllowed(&mut was) != 0 { was = 1; } SecKeychainSetUserInteractionAllowed(0); }
            Self(Some(was))
        }
    }
    impl Drop for Quiet {
        // SAFETY: takes only a number
        fn drop(&mut self) { if let Some(was) = self.0 { unsafe { SecKeychainSetUserInteractionAllowed(was); } } }
    }
    fn find(acct: &[u8]) -> std::result::Result<Option<Zeroizing<Vec<u8>>>, i32> {
        let (mut n, mut p) = (0u32, std::ptr::null_mut::<c_void>());
        // SAFETY: service and account are read for the given lengths; on success the system gives n bytes at p, which are copied, wiped and freed with SecKeychainItemFreeContent
        let r = unsafe { SecKeychainFindGenericPassword(std::ptr::null(), SERVICE.len() as u32, SERVICE.as_ptr(), acct.len() as u32, acct.as_ptr(), &mut n, &mut p, std::ptr::null_mut()) };
        if r == NOT_FOUND { return Ok(None); }
        if r != 0 || p.is_null() { return Err(r); }
        // SAFETY: as above
        let out = Zeroizing::new(unsafe { std::slice::from_raw_parts(p.cast::<u8>(), n as usize) }.to_vec());
        // SAFETY: as above
        unsafe { std::ptr::write_bytes(p.cast::<u8>(), 0, n as usize); SecKeychainItemFreeContent(std::ptr::null_mut(), p); }
        Ok(Some(out))
    }
    pub fn seed(dir: &Path, make: bool) -> Result<Zeroizing<[u8; 64]>> {
        let _quiet = Quiet::new();
        let acct = account(dir);
        let a = acct.as_bytes();
        if a.len() > u32::MAX as usize { return Err(Refusal::Invalid("a folder name that is too long".into())); }
        match find(a) {
            Ok(Some(t)) => from_text(&t),
            Ok(None) if make => {
                let s = fresh();
                let t = to_text(&s);
                // SAFETY: all buffers live during the call and are read for their lengths
                let r = unsafe { SecKeychainAddGenericPassword(std::ptr::null_mut(), SERVICE.len() as u32, SERVICE.as_ptr(), a.len() as u32, a.as_ptr(), t.len() as u32, t.as_ptr().cast(), std::ptr::null_mut()) };
                if r != 0 { return Err(Refusal::Io(format!("the Keychain did not keep the key (error {r})"))); }
                Ok(s)
            }
            Ok(None) => Err(Refusal::NotAllowed("the Keychain holds no key for addon.dat".into())),
            Err(r) => Err(Refusal::NotAllowed(format!("the Keychain does not give the key for addon.dat (error {r}); it may be locked, or asks first whether this program may have it: run vcol addon list in a terminal of this computer"))),
        }
    }
}

/* ---------------------------------------------------------------- Linux and other systems with libsecret */

#[cfg(all(unix, not(target_os = "macos")))]
#[allow(unsafe_code)]
mod imp {
    use super::{account, fresh, from_text, to_text, Refusal, Result};
    use std::ffi::{c_char, c_int, c_void, CStr, CString};
    use std::path::Path;
    use std::sync::OnceLock;
    use zeroize::Zeroizing;

    pub const NAME: &str = "the Secret Service of the desktop (libsecret), for this account";

    extern "C" {
        fn dlopen(file: *const c_char, mode: c_int) -> *mut c_void;
        fn dlsym(handle: *mut c_void, name: *const c_char) -> *mut c_void;
    }
    const RTLD_NOW: c_int = 2;

    #[repr(C)]
    struct Attribute { name: *const c_char, kind: c_int }
    /// SecretSchema of libsecret-1, field by field.
    #[repr(C)]
    struct Schema { name: *const c_char, flags: c_int, attributes: [Attribute; 32], reserved: c_int, reserved1: [*mut c_void; 7] }
    type HashNew = unsafe extern "C" fn(*mut c_void, *mut c_void) -> *mut c_void;
    type HashInsert = unsafe extern "C" fn(*mut c_void, *mut c_void, *mut c_void) -> c_int;
    type HashUnref = unsafe extern "C" fn(*mut c_void);
    type Lookup = unsafe extern "C" fn(*const Schema, *mut c_void, *mut c_void, *mut *mut c_void) -> *mut c_char;
    type Store = unsafe extern "C" fn(*const Schema, *mut c_void, *const c_char, *const c_char, *const c_char, *mut c_void, *mut *mut c_void) -> c_int;
    type Free = unsafe extern "C" fn(*mut c_char);
    type ErrorFree = unsafe extern "C" fn(*mut c_void);
    #[repr(C)]
    struct GError { domain: u32, code: c_int, message: *const c_char }

    struct Lib { hash_new: HashNew, str_hash: *mut c_void, str_equal: *mut c_void, insert: HashInsert, unref: HashUnref, lookup: Lookup, store: Store, free: Free, error_free: ErrorFree }
    // SAFETY: only addresses of functions of a library that stays loaded; libsecret's sync calls may come from any thread
    unsafe impl Send for Lib {}
    unsafe impl Sync for Lib {}

    fn lib() -> Option<&'static Lib> {
        static LIB: OnceLock<Option<Lib>> = OnceLock::new();
        LIB.get_or_init(|| {
            // without a session bus libsecret has nobody to ask, and would only wait
            let bus = std::env::var_os("DBUS_SESSION_BUS_ADDRESS").is_some_and(|v| !v.is_empty())
                || std::env::var_os("XDG_RUNTIME_DIR").is_some_and(|d| Path::new(&d).join("bus").exists());
            if !bus { return None; }
            // SAFETY: a fixed name; the library stays loaded for the life of the process
            let h = unsafe { dlopen(c"libsecret-1.so.0".as_ptr(), RTLD_NOW) };
            if h.is_null() { return None; }
            // SAFETY: each address is that of the function of this name in libsecret or in the GLib that it loaded; the types are those of their headers
            unsafe {
                let f = |n: &CStr| { let p = dlsym(h, n.as_ptr()); (!p.is_null()).then_some(p) };
                Some(Lib {
                    hash_new: std::mem::transmute::<*mut c_void, HashNew>(f(c"g_hash_table_new")?),
                    str_hash: f(c"g_str_hash")?,
                    str_equal: f(c"g_str_equal")?,
                    insert: std::mem::transmute::<*mut c_void, HashInsert>(f(c"g_hash_table_insert")?),
                    unref: std::mem::transmute::<*mut c_void, HashUnref>(f(c"g_hash_table_unref")?),
                    lookup: std::mem::transmute::<*mut c_void, Lookup>(f(c"secret_password_lookupv_sync")?),
                    store: std::mem::transmute::<*mut c_void, Store>(f(c"secret_password_storev_sync")?),
                    free: std::mem::transmute::<*mut c_void, Free>(f(c"secret_password_free")?),
                    error_free: std::mem::transmute::<*mut c_void, ErrorFree>(f(c"g_error_free")?),
                })
            }
        }).as_ref()
    }
    pub fn there() -> bool { lib().is_some() }

    fn schema() -> Schema {
        const NONE: Attribute = Attribute { name: std::ptr::null(), kind: 0 };
        let mut a = [NONE; 32];
        a[0] = Attribute { name: c"vcol".as_ptr(), kind: 0 };       // SECRET_SCHEMA_ATTRIBUTE_STRING
        a[1] = Attribute { name: c"folder".as_ptr(), kind: 0 };
        Schema { name: c"org.vcol.AddonDat".as_ptr(), flags: 0, attributes: a, reserved: 0, reserved1: [std::ptr::null_mut(); 7] }
    }
    fn said(l: &Lib, e: *mut c_void) -> String {
        if e.is_null() { return "no answer".into(); }
        // SAFETY: a GError that libsecret made; its message is a text with a zero at the end; it is freed once
        unsafe {
            let m = (*(e as *const GError)).message;
            let t = if m.is_null() { "no answer".into() } else { CStr::from_ptr(m).to_string_lossy().into_owned() };
            (l.error_free)(e);
            t
        }
    }
    pub fn seed(dir: &Path, make: bool) -> Result<Zeroizing<[u8; 64]>> {
        let l = lib().ok_or_else(|| Refusal::Nobody("there is no Secret Service here".into()))?;
        let folder = CString::new(account(dir)).map_err(|_| Refusal::Invalid("a folder name with a zero byte".into()))?;
        let s = schema();
        // SAFETY: the table holds pointers to texts that live until it is unreferenced at the end; libsecret copies what it keeps
        unsafe {
            let attrs = (l.hash_new)(l.str_hash, l.str_equal);
            if attrs.is_null() { return Err(Refusal::Io("no memory for the Secret Service".into())); }
            (l.insert)(attrs, c"vcol".as_ptr().cast_mut().cast(), c"addon.dat".as_ptr().cast_mut().cast());
            (l.insert)(attrs, c"folder".as_ptr().cast_mut().cast(), folder.as_ptr().cast_mut().cast());
            let mut e: *mut c_void = std::ptr::null_mut();
            let found = (l.lookup)(&s, attrs, std::ptr::null_mut(), &mut e);
            let r = if !found.is_null() {
                let t = from_text(CStr::from_ptr(found).to_bytes());
                (l.free)(found);                                      // secret_password_free wipes it
                t
            } else if !e.is_null() {
                Err(Refusal::NotAllowed(format!("the Secret Service does not give the key for addon.dat: {}", said(l, e))))
            } else if make {
                let k = fresh();
                let t = to_text(&k);
                let tc = CString::new(t.as_bytes()).map_err(|_| Refusal::Invalid("key".into()));
                match tc {
                    Err(x) => Err(x),
                    Ok(tc) => {
                        let tc = Zeroizing::new(tc.into_bytes_with_nul());
                        let ok = (l.store)(&s, attrs, std::ptr::null(), c"Vcol: key of addon.dat".as_ptr(), tc.as_ptr().cast(), std::ptr::null_mut(), &mut e);
                        if ok != 0 && e.is_null() { Ok(k) } else { Err(Refusal::Io(format!("the Secret Service did not keep the key: {}", said(l, e)))) }
                    }
                }
            } else {
                Err(Refusal::NotAllowed("the Secret Service holds no key for addon.dat".into()))
            };
            (l.unref)(attrs);
            r
        }
    }
}

/* ---------------------------------------------------------------- the rest */

#[cfg(not(any(windows, unix)))]
mod imp {
    use super::{Refusal, Result};
    use std::path::Path;
    use zeroize::Zeroizing;
    pub const NAME: &str = "none";
    pub fn there() -> bool { false }
    pub fn seed(_dir: &Path, _make: bool) -> Result<Zeroizing<[u8; 64]>> { Err(Refusal::Nobody("this system has no key store that Vcol uses".into())) }
}
