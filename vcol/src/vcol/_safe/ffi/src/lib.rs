//! What `w5set_open_safe` in vcol.c calls: this reader sees a file from others before any C code does.
//! All `unsafe` code of the safe reader is here: borrowing the bytes of the caller, and writing answers into its memory.
//! utils/utils.h declares the same structs and functions by hand: change both together.
#![deny(unsafe_op_in_unsafe_fn)]
use std::ffi::{c_char, c_int, c_void, CStr};
use std::fs::File;
use std::io::{Cursor, Read, Seek};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::sync::OnceLock;
use vcol_safe::aead::Sealed;
use vcol_safe::{Limits, OpenOptions, PartsFile, PublicKey, SafeFile, Signed};

/// SHA-256 of the byte `tag`, unless it is negative, and `n` bytes at `p` behind it into 32 bytes at `out`.
pub type Hasher = unsafe extern "C" fn(tag: c_int, p: *const u8, n: usize, out: *mut u8);

/// CRC-32 of `n` bytes at `p` that goes on from `start`.
pub type Crc = unsafe extern "C" fn(start: u32, p: *const u8, n: usize) -> u32;

/// 0 and null: the default of the reader, or not asked for.
#[repr(C)]
pub struct VcolSafeOpt {
    pub max_file_bytes: u64,
    pub max_rows: u64,
    pub max_columns: u64,
    pub max_decoded: u64,
    pub no_nan: u64,
    /// Public keys that are trusted, 32 bytes each. One of them must have signed the file.
    pub keys: *const u8,
    pub nkeys: u64,
    /// The text of a detached signature; null: the one inside the file.
    pub sig: *const u8,
    pub sig_len: u64,
    /// 32 bytes: the file is encrypted with them.
    pub secret: *const u8,
    /// The name that must be signed.
    pub file: *const c_char,
    /// The lowest signed version, plus one.
    pub version: u64,
    /// A faster SHA-256 than the one of the reader, the same one in every call.
    pub hasher: Option<Hasher>,
    /// A faster CRC-32 than the one of the reader, the same one in every call. It is used only if it says the same on samples.
    pub crc: Option<Crc>,
}
/// What was found out about a file that is right.
#[repr(C)]
pub struct VcolSafeFound {
    /// Length of the image, without a signature block.
    pub image: u64,
    /// Length of `attributes`.
    pub nattributes: u64,
    /// The key that signed, 64 hex digits; empty: not asked for.
    pub key: [u8; 72],
    /// Signed lines `name=value`.
    pub attributes: [u8; 4096],
}

static HASHER: OnceLock<Hasher> = OnceLock::new();
fn sha256(tag: Option<u8>, b: &[u8]) -> [u8; 32] {
    match HASHER.get() {
        Some(h) => {
            let mut out = [0; 32];
            // SAFETY: a slice, and room for a digest; whoever gave the function promised that it does what `Hasher` says
            unsafe { h(tag.map_or(-1, c_int::from), b.as_ptr(), b.len(), out.as_mut_ptr()) };
            out
        }
        None => vcol_safe::integrity::hash(tag, b),
    }
}

static CRC: OnceLock<Crc> = OnceLock::new();
fn crc32(start: u32, b: &[u8]) -> u32 {
    match CRC.get() {
        // SAFETY: a slice; whoever gave the function promised that it does what `Crc` says
        Some(c) => unsafe { c(start, b.as_ptr(), b.len()) },
        None => vcol_safe::integrity::crc32(start, b),
    }
}

type Answer<T> = Result<T, String>;
fn say<T, E: std::fmt::Display>(r: Result<T, E>) -> Answer<T> {
    r.map_err(|e| e.to_string())
}
/// Runs `f`, and turns an error or a panic into a message. A bug here must never let a file through.
///
/// # Safety
/// `err` points at `errlen` bytes that can be written, or is null.
unsafe fn guarded<T>(err: *mut c_char, errlen: usize, f: impl FnOnce() -> Answer<T>) -> Option<T> {
    let text = match catch_unwind(AssertUnwindSafe(f)) {
        Ok(Ok(v)) => return Some(v),
        Ok(Err(e)) => e,
        Err(_) => "the check itself failed".to_string(),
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
    None
}
/// # Safety
/// `p` points at `n` bytes that nobody changes while the slice is used, or `n` is 0.
unsafe fn bytes<'a>(p: *const u8, n: u64) -> Answer<&'a [u8]> {
    if n == 0 {
        return Ok(&[]);
    }
    let n = usize::try_from(n).ok().filter(|&n| n <= isize::MAX as usize && !p.is_null()).ok_or("invalid argument")?;
    // SAFETY: not null, not too long, and the caller promises the rest
    Ok(unsafe { std::slice::from_raw_parts(p, n) })
}

struct Asked {
    open: OpenOptions,
    file: Option<String>,
    version: Option<u64>,
    secret: Option<[u8; 32]>,
}
/// # Safety
/// `o` points at a struct whose pointers are null or what its fields say.
unsafe fn asked(o: *const VcolSafeOpt) -> Answer<Asked> {
    // SAFETY: the promise of the caller, here and below
    let o = unsafe { o.as_ref() }.ok_or("invalid argument")?;
    if let Some(h) = o.hasher {
        HASHER.get_or_init(|| h);
    }
    if let Some(c) = o.crc {
        CRC.get_or_init(|| c);
        vcol_safe::integrity::faster_crc32(crc32);
    }
    let or = |v: u64, d: u64| if v == 0 { d } else { v };
    let d = Limits::default();
    let limits = Limits {
        max_file_bytes: or(o.max_file_bytes, d.max_file_bytes),
        max_rows: or(o.max_rows, d.max_rows),
        max_columns: or(o.max_columns, d.max_columns),
        max_decoded: or(o.max_decoded, d.max_decoded),
        no_nan: o.no_nan != 0,
        ..d
    };
    let raw = unsafe { bytes(o.keys, o.nkeys.checked_mul(32).ok_or("invalid argument")?) }?;
    let mut keys = Vec::new();
    for k in raw.chunks_exact(32) {
        keys.push(say(PublicKey::from_bytes(&say(k.try_into())?))?);
    }
    let signature = if o.sig.is_null() { None } else { Some(unsafe { bytes(o.sig, o.sig_len) }?.to_vec()) };
    let file = if o.file.is_null() { None } else { Some(say(unsafe { CStr::from_ptr(o.file) }.to_str())?.to_owned()) };
    let version = o.version.checked_sub(1);
    if keys.is_empty() && (signature.is_some() || file.is_some() || version.is_some()) {
        return Err("signature: it means nothing without a key that is trusted".into());
    }
    let secret = if o.secret.is_null() { None } else { Some(say(unsafe { bytes(o.secret, 32) }?.try_into())?) };
    Ok(Asked { open: OpenOptions { limits, keys, signature, sha256: Some(sha256) }, file, version, secret })
}
/// # Safety
/// `found` points at a struct that can be written, or is null.
unsafe fn report(found: *mut VcolSafeFound, size: u64, signed: Option<&Signed>, a: &Asked) -> Answer<()> {
    let mut r = VcolSafeFound { image: size, nattributes: 0, key: [0; 72], attributes: [0; 4096] };
    if let Some(s) = signed {
        say(s.demand(a.file.as_deref(), a.version))?;
        r.key[..64].copy_from_slice(s.key.as_bytes().get(..64).ok_or("a key of a wrong length")?);
        let text: String = s.attributes.iter().map(|(n, v)| format!("{n}={v}\n")).collect();
        r.attributes.get_mut(..text.len()).ok_or("too many attributes")?.copy_from_slice(text.as_bytes());
        r.nattributes = text.len() as u64;
    } else if !a.open.keys.is_empty() {
        return Err("signature: the file is not signed by a key that is trusted".into());
    }
    if !found.is_null() {
        // SAFETY: the promise of the caller
        unsafe { found.write(r) };
    }
    Ok(())
}

/// Checks every byte and value of a safe file in memory. 0: all is right; -1: refused, and `err` says why. An encrypted one is decrypted with
/// `vcol_safe_unseal` first.
///
/// # Safety
/// `p` points at `n` bytes that nobody changes during the call; `o`, `found` and `err` are what their types say, `found` and `err` may be null.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_check(p: *const u8, n: usize, o: *const VcolSafeOpt, found: *mut VcolSafeFound, err: *mut c_char, errlen: usize) -> c_int {
    let run = || {
        // SAFETY: the promises of the caller
        let (b, a) = unsafe { (bytes(p, n as u64)?, asked(o)?) };
        let f = say(SafeFile::open_buf(b, &a.open))?;
        unsafe { report(found, f.size(), f.signed(), &a) }
    };
    // SAFETY: the same
    if unsafe { guarded(err, errlen, run) }.is_some() { 0 } else { -1 }
}

/// Decrypts a file in memory into `out`, which has room for `n` bytes. -> its length, or -1.
///
/// # Safety
/// `p` points at `n` bytes, `secret` at 32, `out` at `n` others that can be written, `err` at `errlen` or is null.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_unseal(p: *const u8, n: usize, secret: *const u8, out: *mut u8, err: *mut c_char, errlen: usize) -> i64 {
    let run = || {
        if out.is_null() || secret.is_null() {
            return Err("invalid argument".to_string());
        }
        // SAFETY: the promises of the caller
        let (b, key) = unsafe { (bytes(p, n as u64)?, bytes(secret, 32)?) };
        let mut s = say(Sealed::open(Cursor::new(b), &say(key.try_into())?))?;
        let size = usize::try_from(s.size()).ok().filter(|&k| k <= n).ok_or("a wrong length")?;
        // zeros first: a slice of memory that was never written must not exist
        // SAFETY: `out` has room for n >= size bytes, and nobody else uses them now
        let to = unsafe {
            std::ptr::write_bytes(out, 0, size);
            std::slice::from_raw_parts_mut(out, size)
        };
        say(s.read_exact(to))?;
        Ok(size as i64)
    };
    // SAFETY: the same
    unsafe { guarded(err, errlen, run) }.unwrap_or(-1)
}

trait Bytes: Read + Seek + Send {}
impl<T: Read + Seek + Send> Bytes for T {}
/// A file that is read in parts.
pub struct VcolSafeParts(PartsFile<Box<dyn Bytes>>);

/// Opens a file with `vcol.hashes`, encrypted or not, for reading in parts. Null: refused, and `err` says why.
///
/// # Safety
/// `path` is a text that ends in 0; `o`, `found` and `err` as for `vcol_safe_check`.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_parts_open(path: *const c_char, o: *const VcolSafeOpt, found: *mut VcolSafeFound, err: *mut c_char, errlen: usize) -> *mut VcolSafeParts {
    let run = || {
        if path.is_null() {
            return Err("invalid argument".to_string());
        }
        // SAFETY: the promises of the caller
        let (path, a) = unsafe { (say(CStr::from_ptr(path).to_str())?, asked(o)?) };
        let named = |e: std::io::Error| format!("{path}: {e}");
        if !std::fs::metadata(path).map_err(named)?.is_file() {        // before opening: a pipe would hold us up
            return Err(format!("{path}: not a regular file"));
        }
        let f = File::open(path).map_err(named)?;
        let from: Box<dyn Bytes> = match &a.secret {
            Some(k) => Box::new(say(Sealed::open(f, k))?),
            None => Box::new(f),
        };
        let f = say(PartsFile::open_from(from, &a.open))?;
        // SAFETY: the same
        unsafe { report(found, f.size(), f.signed(), &a) }?;
        Ok(Box::into_raw(Box::new(VcolSafeParts(f))))
    };
    // SAFETY: the same
    unsafe { guarded(err, errlen, run) }.unwrap_or(std::ptr::null_mut())
}
/// `n` checked bytes of the image from `off`. 0, or -1 and nothing in `out` that may be used.
///
/// # Safety
/// `f` came from `vcol_safe_parts_open` and is not closed, `out` points at `n` bytes that can be written, `err` at `errlen` or is null.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_parts_read(f: *const VcolSafeParts, out: *mut c_void, n: usize, off: u64, err: *mut c_char, errlen: usize) -> c_int {
    let run = || {
        if n == 0 {
            return Ok(());
        }
        // SAFETY: the promises of the caller
        let f = unsafe { f.as_ref() }.ok_or("invalid argument")?;
        if out.is_null() || off.checked_add(n as u64).map_or(true, |e| e > f.0.size()) {
            return Err("outside of the file".to_string());
        }
        // SAFETY: room for n bytes, and zeros first, as above; n is not more than the file has
        let to = unsafe {
            std::ptr::write_bytes(out.cast::<u8>(), 0, n);
            std::slice::from_raw_parts_mut(out.cast::<u8>(), n)
        };
        say(f.0.read_image(off, to))
    };
    // SAFETY: the same
    if unsafe { guarded(err, errlen, run) }.is_some() { 0 } else { -1 }
}
/// # Safety
/// `f` came from `vcol_safe_parts_open`, or is null, and is not used again.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_parts_close(f: *mut VcolSafeParts) {
    if !f.is_null() {
        // SAFETY: it came from Box::into_raw
        let _ = catch_unwind(AssertUnwindSafe(|| drop(unsafe { Box::from_raw(f) })));
    }
}
