//! What `w5set_open_safe` in vcol.c calls: this reader sees a file from others before any C code does.
//! All `unsafe` code of the safe reader is here: borrowing the bytes of the caller, and writing answers into its memory.
//! utils/utils.h declares the same structs and functions by hand: change both together.
#![deny(unsafe_op_in_unsafe_fn)]
use std::ffi::{c_char, c_int, c_void, CStr};
use std::fs::File;
use std::io::{Cursor, Read, Seek};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::sync::{Arc, OnceLock};
use vcol_safe::aead::{version, Sealed, START_LEN};
use vcol_safe::{boxes, reader, Error, Limits, OpenOptions, PartsFile, Password, ProvenFile, PublicKey, SafeBox, SafeFile, Seal, SealKey, SealedFile, SetSeal, Signed};

/// The port for add-ons, so that its functions are in this library too. utils/addons/addons.h declares them for C.
pub use vcol_addons::ffi as addons;
/// The second look at a file system inside a file. fs/check.h declares it for C.
pub use vcol_safe_fs::ffi as fs;
/// Messages of pages and other computers: utils/app/wire.h.
pub use vcol_safe_wire::ffi as wire;
/// The port and the WebSockets of the local service: utils/app/door.h.
pub use vcol_door::ffi as door;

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
    /// The texts of files `NAME.pub` or `NAME.key` (`vcol-key 1`). One of them must have sealed the file; a private one also opens an encrypted file of version 2.
    pub seal_keys: *const *const c_char,
    pub nseal_keys: u64,
    /// The password of the seal or of the encrypted file; with private keys that have one, theirs. Null: none.
    pub seal_password: *const u8,
    pub seal_password_len: u64,
    /// Not 0: the file must have a seal.
    pub need_seal: u64,
    /// The lowest number of its seal.
    pub min_seal: u64,
    /// The path of the lookup file of a set of partitions: the file has to be one of those that were sealed with it. Null: it has a proof of its own.
    pub seal_set: *const c_char,
    /// Not 0: `vcol_safe_parts_open` also takes a file that is no safe file, if somebody who is trusted has sealed it. Then only that is known: every byte is the one that was sealed.
    pub trust_sealed: u64,
    /// Not 0: `vcol_safe_parts_open` takes a file of any kind, decrypts it, proves its signature and its seal, holds it in memory and hands it out WITHOUT HAVING JUDGED IT: for the locked process
    /// (`safe/box.c`) and for nothing else.
    pub hold: u64,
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
    /// Number of the seal; 0: the file has none.
    pub seal: u64,
    /// Milliseconds since 1970.
    pub seal_time: i64,
    pub seal_id: [u8; 16],
    /// Who has proven it: 64 hex digits, or `password`; empty: nobody was asked for.
    pub seal_by: [u8; 72],
    /// 0: a safe file. 1 a table, 2 a table with changes, 3 a database or an archive.
    pub kind: u64,
    /// With a `kind`: not 0: every image in it is a safe file, and all around them is right. 0: only its seal speaks for it.
    pub judged: u64,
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
    any: bool,
    hold: bool,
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
    let password = if o.seal_password.is_null() { None } else { Some(Password::new(unsafe { bytes(o.seal_password, o.seal_password_len) }?)) };
    let mut seal_keys = Vec::new();
    if o.nseal_keys > 0 {
        let n = usize::try_from(o.nseal_keys).ok().filter(|&n| n <= 64 && !o.seal_keys.is_null()).ok_or("invalid argument")?;
        for &k in unsafe { std::slice::from_raw_parts(o.seal_keys, n) } {
            if k.is_null() {
                return Err("invalid argument".into());
            }
            seal_keys.push(say(SealKey::from_text(unsafe { CStr::from_ptr(k) }.to_bytes(), password.as_ref(), &limits))?);
        }
    }
    let set = if o.seal_set.is_null() { None } else { Some(say(unsafe { CStr::from_ptr(o.seal_set) }.to_str())?.to_owned()) };
    let seal_password = if seal_keys.iter().any(SealKey::is_private) { None } else { password };      // else it is that of the key
    let seal_set = match set {
        None => None,
        Some(p) => {
            let b = reader::load(p.as_ref(), 1 << 31).map_err(|e| format!("{p}: {e}"))?;
            Some(Arc::new(SetSeal::open(&b, &seal_keys, seal_password.as_ref(), o.min_seal, &limits).map_err(|e| format!("{p}: {e}"))?))
        }
    };
    Ok(Asked { open: OpenOptions { limits, keys, signature, sha256: Some(sha256), seal_keys, seal_password, need_seal: o.need_seal != 0, min_seal: o.min_seal, seal_set }, file, version, secret, any: o.trust_sealed != 0, hold: o.hold != 0 })
}
/// # Safety
/// `found` points at a struct that can be written, or is null.
unsafe fn report(found: *mut VcolSafeFound, size: u64, signed: Option<&Signed>, seal: Option<&Seal>, (kind, judged): (u8, bool), a: &Asked) -> Answer<()> {
    let mut r = VcolSafeFound { image: size, nattributes: 0, key: [0; 72], attributes: [0; 4096], seal: 0, seal_time: 0, seal_id: [0; 16], seal_by: [0; 72], kind: kind.into(), judged: judged.into() };
    if let Some(s) = seal {
        (r.seal, r.seal_time, r.seal_id) = (s.number, s.time, s.id);
        r.seal_by.get_mut(..s.proven_by.len()).ok_or("a key of a wrong length")?.copy_from_slice(s.proven_by.as_bytes());
    }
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
        unsafe { report(found, f.size(), f.signed(), f.seal(), (0, true), &a) }
    };
    // SAFETY: the same
    if unsafe { guarded(err, errlen, run) }.is_some() { 0 } else { -1 }
}

/// 1: this checker is there. A library without it has the same function in C, and that says 0.
#[no_mangle]
pub extern "C" fn vcol_safe_here() -> c_int {
    1
}

/// Checks every byte of a file of programs (`NAME.qvcol`), as it lies on the disk. 0: all is right, and `digest` (32 bytes) is the one that stands for all of it; -1: refused, and `err` says why.
///
/// # Safety
/// `p` points at `n` bytes that nobody changes during the call, `digest` at 32 bytes that can be written; `err` points at `errlen` bytes that can be written, or is null.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_programs(p: *const u8, n: usize, digest: *mut u8, err: *mut c_char, errlen: usize) -> c_int {
    let run = || {
        // SAFETY: the promise of the caller
        let b = unsafe { bytes(p, n as u64) }?;
        let d = say(vcol_safe::Programs::open(b))?.digest;
        if digest.is_null() {
            return Err("invalid argument".to_string());
        }
        // SAFETY: not null, and the caller promises 32 bytes; the digest is not in the memory of the caller
        unsafe { std::ptr::copy_nonoverlapping(d.as_ptr(), digest, 32) };
        Ok(())
    };
    // SAFETY: the promise of the caller
    if unsafe { guarded(err, errlen, run) }.is_some() { 0 } else { -1 }
}

/// Checks every byte of a file of summaries and pages (`NAME.dvcol`), as it lies on the disk. 0: all is right, and `digest` (32 bytes) is the one that stands for all of it; 1: the same, but a newer
/// release has written it, so it may be read and not be changed; -1: refused, and `err` says why.
///
/// # Safety
/// As for `vcol_safe_programs`.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_dataset(p: *const u8, n: usize, digest: *mut u8, err: *mut c_char, errlen: usize) -> c_int {
    let run = || {
        // SAFETY: the promise of the caller
        let b = unsafe { bytes(p, n as u64) }?;
        let d = say(vcol_safe::Dataset::open(b))?;
        if digest.is_null() {
            return Err("invalid argument".to_string());
        }
        // SAFETY: not null, and the caller promises 32 bytes; the digest is not in the memory of the caller
        unsafe { std::ptr::copy_nonoverlapping(d.digest.as_ptr(), digest, 32) };
        Ok(c_int::from(d.newer))
    };
    // SAFETY: the promise of the caller
    unsafe { guarded(err, errlen, run) }.unwrap_or(-1)
}

/// What the log of a file has: the good blocks at its beginning.
#[repr(C)]
pub struct VcolSafeLog {
    pub of: [u8; 64],
    pub last: [u8; 32],
    pub blocks: u64,
    pub records: u64,
    pub next: u64,
    pub end: u64,
    pub off: c_int,
    pub whole: c_int,
}
/// Looks at the log of a file (`NAME.vcol.log`): its header and the form of all blocks, not into the packed records. 0, and `out`; -1: its header is wrong, and `err` says why.
///
/// # Safety
/// `p`: `n` bytes. `out`: a `VcolSafeLog`. `err`: `errlen` bytes, or null.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_filelog(p: *const u8, n: usize, out: *mut VcolSafeLog, err: *mut c_char, errlen: usize) -> c_int {
    let run = || {
        // SAFETY: the promise of the caller
        let b = unsafe { bytes(p, n as u64) }?;
        let l = say(vcol_safe::filelog::open(b))?;
        if out.is_null() {
            return Err("invalid argument".to_string());
        }
        let l = VcolSafeLog { of: l.of, last: l.last, blocks: l.blocks, records: l.records, next: l.next, end: l.end, off: c_int::from(l.off), whole: c_int::from(l.whole) };
        // SAFETY: not null, and the caller promises that it is one
        unsafe { out.write(l) };
        Ok(())
    };
    // SAFETY: the promise of the caller
    if unsafe { guarded(err, errlen, run) }.is_some() { 0 } else { -1 }
}

/// Copies `n` bytes at `off` to `out`. Not 0: they cannot be read.
pub type Reader = unsafe extern "C" fn(ctx: *mut c_void, out: *mut u8, n: usize, off: u64) -> c_int;

/// One of the two states of a `Config.vcol`.
#[repr(C)]
pub struct VcolSafeState {
    pub generation: u64,
    pub at: u64,
    pub size: u64,
    pub files: u64,
    pub next: u64,
    pub end: u64,
    pub digest: [u8; 32],
}
#[repr(C)]
pub struct VcolSafeConfig {
    pub id: [u8; 32],
    /// 0: from before there were uids, 2: with them.
    pub form: u64,
    /// How many of the next are right: 1 or 2, the newest first.
    pub n: u64,
    pub state: [VcolSafeState; 2],
}
#[repr(C)]
pub struct VcolSafePackage {
    pub id: [u8; 16],
    pub digest: [u8; 32],
    pub list: [u8; 32],
    pub files: u64,
    pub size: u64,
    pub end: u64,
}
#[repr(C)]
pub struct VcolSafePart {
    pub id: [u8; 16],
    pub whole: [u8; 32],
    pub piece: [u8; 32],
    pub number: u32,
    pub parts: u32,
    pub at: u64,
    pub length: u64,
    pub size: u64,
}
/// # Safety
/// `read` keeps what [`Reader`] says for `ctx`.
unsafe fn reading(read: Reader, ctx: *mut c_void) -> impl FnMut(u64, u64) -> vcol_safe::Result<Vec<u8>> {
    move |off, n| {
        let len = usize::try_from(n).ok().filter(|&n| n <= 1 << 30).ok_or(Error::LimitExceeded { limit: "bytes at once", value: n, max: 1 << 30 })?;
        let mut b = vec![0; len];
        // SAFETY: b has room for len bytes, and the caller promises the rest
        if len > 0 && unsafe { read(ctx, b.as_mut_ptr(), len, off) } != 0 {
            return Err(Error::Truncated { needed: off.saturating_add(n), available: off });
        }
        Ok(b)
    }
}
/// The frame of a `Config.vcol` of `size` bytes: header, roots, lists. 0: right, and `out` says what is in it; -1: not.
///
/// # Safety
/// `read` keeps what [`Reader`] says for `ctx`, `out` can be written, and `err` is null or has room for `errlen` bytes.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_config(read: Reader, ctx: *mut c_void, size: u64, out: *mut VcolSafeConfig, err: *mut c_char, errlen: usize) -> c_int {
    let run = || {
        // SAFETY: the promise of the caller
        let c = say(vcol_safe::Config::open(size, &mut unsafe { reading(read, ctx) }))?;
        // SAFETY: the promise of the caller
        let out = unsafe { out.as_mut() }.ok_or("invalid argument")?;
        out.id = c.id;
        out.form = if c.form == vcol_safe::config::Form::Uid { 2 } else { 0 };
        out.n = c.states.len() as u64;
        for (to, s) in out.state.iter_mut().zip(c.states) {
            *to = VcolSafeState { generation: s.generation, at: s.at, size: s.size, files: s.files, next: s.next, end: s.end, digest: s.digest };
        }
        Ok(0)
    };
    // SAFETY: the promise of the caller
    unsafe { guarded(err, errlen, run) }.unwrap_or(-1)
}
/// A list of `files` entries, `n` bytes, before it is written: 0: a reader will take it. `form`: 0 an older `Config.vcol`, 1 a package, 2 a `Config.vcol` with uids.
///
/// # Safety
/// As for `vcol_safe_programs`.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_list(p: *const u8, n: usize, files: u64, low: u64, end: u64, form: c_int, err: *mut c_char, errlen: usize) -> c_int {
    let run = || {
        // SAFETY: the promise of the caller
        let b = unsafe { bytes(p, n as u64) }?;
        let form = match form {
            0 => vcol_safe::config::Form::Old,
            1 => vcol_safe::config::Form::Package,
            _ => vcol_safe::config::Form::Uid,
        };
        say(vcol_safe::config::list(b, files, low, end, form)).map(|_| 0)
    };
    // SAFETY: the promise of the caller
    unsafe { guarded(err, errlen, run) }.unwrap_or(-1)
}
/// The frame of a package of `size` bytes: all but the contents of the files. 0 or -1.
///
/// # Safety
/// As for `vcol_safe_config`.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_package(read: Reader, ctx: *mut c_void, size: u64, out: *mut VcolSafePackage, err: *mut c_char, errlen: usize) -> c_int {
    let run = || {
        // SAFETY: the promise of the caller
        let p = say(vcol_safe::Package::open(size, &mut unsafe { reading(read, ctx) }))?;
        // SAFETY: the promise of the caller
        *unsafe { out.as_mut() }.ok_or("invalid argument")? = VcolSafePackage { id: p.id, digest: p.digest, list: p.list, files: p.files, size: p.size, end: p.end };
        Ok(0)
    };
    // SAFETY: the promise of the caller
    unsafe { guarded(err, errlen, run) }.unwrap_or(-1)
}
/// The first bytes of a part of `size` bytes, and that it is whole. 0 or -1.
///
/// # Safety
/// As for `vcol_safe_config`.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_part(read: Reader, ctx: *mut c_void, size: u64, out: *mut VcolSafePart, err: *mut c_char, errlen: usize) -> c_int {
    let run = || {
        // SAFETY: the promise of the caller
        let p = say(vcol_safe::Part::open(size, &mut unsafe { reading(read, ctx) }))?;
        // SAFETY: the promise of the caller
        *unsafe { out.as_mut() }.ok_or("invalid argument")? = VcolSafePart { id: p.id, whole: p.whole, piece: p.piece, number: p.number, parts: p.parts, at: p.at, length: p.length, size: p.size };
        Ok(0)
    };
    // SAFETY: the promise of the caller
    unsafe { guarded(err, errlen, run) }.unwrap_or(-1)
}

/// The same for a file whose structure is hidden: checks it, and writes the readable image into `out`, which has room for `n` bytes. -> its length, or -1.
///
/// # Safety
/// As for `vcol_safe_check`, and `out` points at `n` other bytes that can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_reveal(p: *const u8, n: usize, o: *const VcolSafeOpt, out: *mut u8, found: *mut VcolSafeFound, err: *mut c_char, errlen: usize) -> i64 {
    let run = || {
        if out.is_null() {
            return Err("invalid argument".to_string());
        }
        // SAFETY: the promises of the caller
        let (b, a) = unsafe { (bytes(p, n as u64)?, asked(o)?) };
        let f = say(SafeFile::open_owned(b.to_vec(), &a.open))?;
        // SAFETY: the same
        unsafe { report(found, f.size(), f.signed(), f.seal(), (0, true), &a) }?;
        let image = f.into_bytes();
        if image.len() > n {
            return Err("a wrong length".to_string());
        }
        // SAFETY: room for n bytes, and the image is memory of our own
        unsafe { std::ptr::copy_nonoverlapping(image.as_ptr(), out, image.len()) };
        Ok(image.len() as i64)
    };
    // SAFETY: the same
    unsafe { guarded(err, errlen, run) }.unwrap_or(-1)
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

/// The same for a file of version 2, with the keys and the password in `o`. The seal inside is not proven yet: that is what `vcol_safe_check` does with the bytes in `out`.
///
/// # Safety
/// As for `vcol_safe_unseal`, and `o` is what its type says.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_unseal_with(p: *const u8, n: usize, o: *const VcolSafeOpt, out: *mut u8, err: *mut c_char, errlen: usize) -> i64 {
    let run = || {
        if out.is_null() {
            return Err("invalid argument".to_string());
        }
        // SAFETY: the promises of the caller
        let (b, a) = unsafe { (bytes(p, n as u64)?, asked(o)?) };
        let mut s = say(Sealed::open_with(Cursor::new(b), &a.open.seal_keys, a.open.seal_password.as_ref(), &a.open.limits))?;
        let size = usize::try_from(s.size()).ok().filter(|&k| k <= n).ok_or("a wrong length")?;
        // SAFETY: as in vcol_safe_unseal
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
pub struct VcolSafeParts(Parts);
enum Parts {
    Safe(Box<PartsFile<Box<dyn Bytes>>>),
    /// Many images, each of them a safe file.
    Many(SafeBox),
    /// Not a safe file: whoever sealed it is trusted.
    Sealed(SealedFile<Box<dyn Bytes>>),
    /// Any file, for the locked process: only who made it is known.
    Held(ProvenFile),
}

/// Opens a file with `vcol.hashes`, a database, a table with changes, or a file with a seal by somebody who is trusted, encrypted or not, for reading in parts. Null: refused, and `err` says why.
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
        let open = || -> Answer<Box<dyn Bytes>> {
            let mut f = File::open(path).map_err(named)?;
            let mut start = Vec::new();
            (&mut f).take(START_LEN as u64).read_to_end(&mut start).map_err(named)?;
            f.rewind().map_err(named)?;
            Ok(match &a.secret {
                Some(k) => Box::new(say(Sealed::open(f, k))?),
                None if version(&start) == 2 => Box::new(say(Sealed::open_with(f, &a.open.seal_keys, a.open.seal_password.as_ref(), &a.open.limits))?),
                None => Box::new(f),
            })
        };
        if a.hold {
            let most = a.open.limits.max_file_bytes;
            let mut b = Vec::new();
            open()?.take(most.saturating_add(1)).read_to_end(&mut b).map_err(named)?;
            if b.len() as u64 > most {
                return Err(format!("limit: a file that is signed or encrypted with a secret and packed is held in memory, and this one has more than {most} bytes (max_file_bytes)"));
            }
            let f = say(ProvenFile::open(b, &a.open))?;
            // SAFETY: the same
            unsafe { report(found, f.bytes().len() as u64, f.signed(), f.seal(), (f.kind(), false), &a) }?;
            return Ok(Box::into_raw(Box::new(VcolSafeParts(Parts::Held(f)))));
        }
        let f = match PartsFile::open_from(open()?, &a.open) {
            Ok(f) => Parts::Safe(Box::new(f)),
            // more than one image: all of it is judged, one image after the other
            Err(Error::UnsupportedProfile { reason }) if !a.any && reason == boxes::WHY => Parts::Many(say(SafeBox::open_from(open()?, &a.open))?),
            // a safe file without the list of hashes is read whole by the caller; every other kind only when it has asked for it
            Err(e @ Error::UnsupportedProfile { .. }) if a.any => Parts::Sealed(SealedFile::open_from(open()?, &a.open).map_err(|why| format!("{why} ({e})"))?),
            Err(e) => return Err(e.to_string()),
        };
        // SAFETY: the same
        match &f {
            Parts::Safe(f) => unsafe { report(found, f.size(), f.signed(), f.seal(), (0, true), &a) }?,
            Parts::Many(f) => unsafe { report(found, f.size(), None, f.seal(), (f.kind(), true), &a) }?,
            Parts::Sealed(f) => unsafe { report(found, f.size(), None, Some(f.seal()), (f.kind(), false), &a) }?,
            Parts::Held(_) => return Err("invalid argument".to_string()),
        }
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
        let size = match &f.0 { Parts::Safe(f) => f.size(), Parts::Many(f) => f.size(), Parts::Sealed(f) => f.size(), Parts::Held(f) => f.bytes().len() as u64 };
        if out.is_null() || off.checked_add(n as u64).map_or(true, |e| e > size) {
            return Err("outside of the file".to_string());
        }
        // SAFETY: room for n bytes, and zeros first, as above; n is not more than the file has
        let to = unsafe {
            std::ptr::write_bytes(out.cast::<u8>(), 0, n);
            std::slice::from_raw_parts_mut(out.cast::<u8>(), n)
        };
        say(match &f.0 { Parts::Safe(f) => f.read_image(off, to), Parts::Many(f) => f.read_at(off, to), Parts::Sealed(f) => f.read_at(off, to),
            Parts::Held(f) => vcol_safe::format::slice(f.bytes(), off, n as u64).map(|b| to.copy_from_slice(b)) })
    };
    // SAFETY: the same
    if unsafe { guarded(err, errlen, run) }.is_some() { 0 } else { -1 }
}
/// Table `k` of a file with many images that was judged: rows and columns as a reader sees them, and its name, `database` 0x1F `table` (no name has such a character); empty in a file that is one
/// table. 0; 1: there are not so many, or it is a file of another kind; -1: the name does not fit into `room` bytes.
///
/// # Safety
/// `f` came from `vcol_safe_parts_open` and is not closed, `rows` and `columns` can be written, `name` points at `room` bytes that can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_safe_parts_table(f: *const VcolSafeParts, k: u64, rows: *mut u64, columns: *mut u64, name: *mut c_char, room: usize) -> c_int {
    let run = || -> Answer<c_int> {
        // SAFETY: the promises of the caller, here and below
        let f = unsafe { f.as_ref() }.ok_or("invalid argument")?;
        let Parts::Many(b) = &f.0 else { return Ok(1) };
        let Some(t) = usize::try_from(k).ok().and_then(|k| b.tables().get(k)) else { return Ok(1) };
        let text = if t.database.is_empty() { String::new() } else { format!("{}\x1f{}", t.database, t.name) };
        if rows.is_null() || columns.is_null() || name.is_null() || text.len() >= room {
            return Ok(-1);
        }
        unsafe {
            rows.write(t.rows);
            columns.write(t.columns.len() as u64);
            std::ptr::copy_nonoverlapping(text.as_ptr(), name.cast::<u8>(), text.len());
            *name.add(text.len()) = 0;
        }
        Ok(0)
    };
    // SAFETY: no text is asked for
    unsafe { guarded(std::ptr::null_mut(), 0, run) }.unwrap_or(-1)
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

// ---- JPEG files as Lepton files (SPEC 19.14); vcol.h declares the same by hand. The crate has no unsafe code; what is here only borrows the memory of the caller
#[cfg(feature = "lepton")]
mod lepton {
    use lepton_jpeg::{catch_unwind_result, decode_lepton, encode_lepton, EnabledFeatures, SingleThreadPool};
    use std::io::Cursor;
    use std::sync::{Condvar, Mutex, PoisonError};

    /// Bytes of a JPEG file at most (W5_LEPTON_MOST in vcol.h), and pixels of a side.
    const MOST: u32 = 64 << 20;
    const SIDE: u32 = 16386;
    /// For the pictures that are worked on at once: about 32 bytes for a byte of the file. A single one always gets its turn.
    const MEMORY: u64 = 2 << 30;
    static USED: Mutex<u64> = Mutex::new(0);
    static FREED: Condvar = Condvar::new();

    struct Room(u64);
    impl Room {
        fn take(file: usize) -> Room {
            let want = (file as u64).saturating_mul(32).min(MEMORY);
            let mut used = USED.lock().unwrap_or_else(PoisonError::into_inner);
            while *used > 0 && *used + want > MEMORY {
                used = FREED.wait(used).unwrap_or_else(PoisonError::into_inner);
            }
            *used += want;
            Room(want)
        }
    }
    impl Drop for Room {
        fn drop(&mut self) {
            *USED.lock().unwrap_or_else(PoisonError::into_inner) -= self.0;
            FREED.notify_all();
        }
    }

    /// One thread for a file, because the caller works on many files at once.
    fn limits(f: EnabledFeatures) -> EnabledFeatures {
        EnabledFeatures { max_jpeg_width: SIDE, max_jpeg_height: SIDE, max_partitions: 1, max_processor_threads: 1, max_jpeg_file_size: MOST, ..f }
    }
    fn back(p: &[u8], out: &mut [u8]) -> bool {
        let features = limits(EnabledFeatures::compat_lepton_vector_read());
        let mut from = p;
        let mut to = out;
        let done = catch_unwind_result(|| decode_lepton(&mut from, &mut to, &features, &SingleThreadPool::default()));
        done.is_ok() && to.is_empty()
    }
    /// The file whose bytes fill `out` exactly.
    pub fn unpack(p: &[u8], out: &mut [u8]) -> bool {
        if out.len() > MOST as usize {
            return false;
        }
        let _room = Room::take(out.len());
        back(p, out)
    }
    /// The smaller form, once the reader has made the same file of it again. None: the file stays as it is.
    pub fn pack(p: &[u8]) -> Option<Vec<u8>> {
        if p.len() < 128 || p.len() > MOST as usize {
            return None;
        }
        let _room = Room::take(p.len());
        let features = limits(EnabledFeatures::compat_lepton_vector_write());
        let mut small = Vec::new();
        catch_unwind_result(|| encode_lepton(&mut Cursor::new(p), &mut Cursor::new(&mut small), &features, &SingleThreadPool::default())).ok()?;
        if small.len() >= p.len() {
            return None;
        }
        let mut again = vec![0u8; p.len()];
        (back(&small, &mut again) && again == p).then_some(small)
    }
}
#[cfg(not(feature = "lepton"))]
mod lepton {
    pub fn unpack(_: &[u8], _: &mut [u8]) -> bool {
        false
    }
    pub fn pack(_: &[u8]) -> Option<Vec<u8>> {
        None
    }
}

/// 1: this library packs JPEG files and reads packed ones.
#[no_mangle]
pub extern "C" fn vcol_lepton_here() -> c_int {
    cfg!(feature = "lepton") as c_int
}
/// A JPEG file of `n` bytes as a Lepton file: its size, which is below `n`; 0: the file stays as it is.
///
/// # Safety
/// `p` points at `n` bytes, `out` at `n` bytes that can be written; the two do not meet.
#[no_mangle]
pub unsafe extern "C" fn vcol_lepton_pack(p: *const u8, n: u64, out: *mut u8) -> u64 {
    let run = || -> Answer<u64> {
        // SAFETY: the promises of the caller
        let Some(small) = lepton::pack(unsafe { bytes(p, n) }?) else { return Ok(0) };
        // SAFETY: the file has fewer than n bytes
        unsafe { std::ptr::copy_nonoverlapping(small.as_ptr(), out, small.len()) };
        Ok(small.len() as u64)
    };
    // SAFETY: no text is asked for
    unsafe { guarded(std::ptr::null_mut(), 0, run) }.unwrap_or(0)
}
/// The JPEG file of `size` bytes again: 0, or -1: damaged, or it has another size.
///
/// # Safety
/// `p` points at `n` bytes, `out` at `size` bytes that were written before and can be written; the two do not meet.
#[no_mangle]
pub unsafe extern "C" fn vcol_lepton_unpack(p: *const u8, n: u64, out: *mut u8, size: u64) -> c_int {
    let run = || -> Answer<bool> {
        let size = usize::try_from(size).map_err(|_| "too large".to_string())?;
        if out.is_null() || size == 0 {
            return Ok(false);
        }
        // SAFETY: the promises of the caller, here and below
        let to = unsafe { std::slice::from_raw_parts_mut(out, size) };
        Ok(lepton::unpack(unsafe { bytes(p, n) }?, to))
    };
    // SAFETY: no text is asked for
    if unsafe { guarded(std::ptr::null_mut(), 0, run) } == Some(true) { 0 } else { -1 }
}
