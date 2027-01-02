//! The functions for C. utils/addons/addons.h declares the same structs, numbers and functions by hand: change both together.
//! All `unsafe` of this crate is here: borrowing what the caller has, and writing answers into its memory. Nothing that an add-on says passes here before its type was checked.
#![deny(unsafe_op_in_unsafe_fn)]
use crate::commands::Book;
use crate::conditions::{Asker, Now, Place};
use crate::message::{Answer, Open, Packet};
use crate::picture::{Found, Picture};
use crate::process::{Session, Wants};
use crate::registry::{self, Candidate, Need, Setup};
use crate::words::{Limits, Matrix, Operation, PixelLayout, Range, SampleKind, ShortName, Time};
use crate::{Refusal, Result};
use std::ffi::{c_char, c_int, c_void, CStr, CString};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::path::{Path, PathBuf};

pub const NOBODY: c_int = 1;
pub const NOT_ALLOWED: c_int = 2;
pub const UNSUPPORTED: c_int = 3;
pub const DAMAGED: c_int = 4;
pub const TOO_LARGE: c_int = 5;
pub const BROKEN: c_int = 6;
pub const INVALID: c_int = 7;
pub const IO: c_int = 8;
fn number(r: &Refusal) -> c_int {
    match r {
        Refusal::Nobody(_) => NOBODY,
        Refusal::NotAllowed(_) => NOT_ALLOWED,
        Refusal::Unsupported(_) => UNSUPPORTED,
        Refusal::Damaged(_) => DAMAGED,
        Refusal::TooLarge(_) => TOO_LARGE,
        Refusal::Broken(_) => BROKEN,
        Refusal::Invalid(_) => INVALID,
        Refusal::Io(_) => IO,
    }
}

#[repr(C)]
pub struct VcolAddonSetup {
    pub folder: *const c_char,
    pub launcher: *const c_char,
    pub asker: u32,
    pub quiet: Option<extern "C" fn(c_int)>,
    pub ask: Option<extern "C" fn(*const c_char, *const c_char) -> c_int>,
    pub log: Option<extern "C" fn(*const c_char)>,
    /// The folder of addon.json, or null.
    pub settings: *const c_char,
}
/// What is needed, about what, for whom, and when. 0 and null: not known.
#[repr(C)]
pub struct VcolAddonAsk {
    pub operation: u32,
    pub background: u32,
    pub codec: *const c_char,
    pub config: *const u8,
    pub config_len: u64,
    pub width: u32,
    pub height: u32,
    pub want_width: u32,
    pub want_height: u32,
    pub length: f64,
    pub from: f64,
    pub to: f64,
    pub step: f64,
    pub count: u64,
    pub rate: u32,
    pub channels: u32,
    pub account: *const c_char,
    pub path: *const c_char,
    pub now: i64,
    pub offset: i32,
    /// Who asks, when it is somebody else than what `vcol_addon_setup` said: a request that came over the network. 0: the same.
    pub asker: u32,
    /// Threads for one process of it. 0: as many as there are processors.
    pub threads: u32,
}
/// `data` stays until the next call for the same request.
#[repr(C)]
pub struct VcolAddonAnswer {
    /// 1 a picture, 2 samples, 3 JSON.
    pub kind: u32,
    pub width: u32,
    pub height: u32,
    pub channels: u32,
    /// Bits that count in a number. Above 8 it has two bytes, the lower one first; 32, for samples, four.
    pub bits: u32,
    pub rate: u32,
    /// 0: grey, or red, green, blue (and how opaque), place by place. Else planes: 1 Yuv, with 2 the colour planes are half as wide, with 4 half as high (rounded up).
    pub planes: u32,
    /// Of Yuv: 1 BT.601, 2 BT.709, 3 BT.2020; `full` 1: black is 0.
    pub matrix: u32,
    pub full: u32,
    /// Samples: 1 floating point.
    pub real: u32,
    pub time: f64,
    pub data: *const u8,
    pub len: u64,
}
pub struct VcolAddon { session: Option<Session>, held: Vec<u8> }

/// Runs `f`; an error or a panic becomes a number and a message. A panic here is a mistake of the port, and must not end the program.
///
/// # Safety
/// `err` points at `errlen` bytes that can be written, or is null.
unsafe fn guarded<T>(why: &mut c_int, err: *mut c_char, errlen: usize, f: impl FnOnce() -> Result<T>) -> Option<T> {
    let r = catch_unwind(AssertUnwindSafe(f)).unwrap_or_else(|_| Err(Refusal::Broken("the port for add-ons has failed itself".into())));
    let e = match r {
        Ok(v) => { *why = 0; return Some(v); }
        Err(e) => e,
    };
    *why = number(&e);
    if !err.is_null() && errlen > 0 {
        let text = e.to_string();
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
/// # Safety
/// `p` points at `n` bytes that nobody changes meanwhile, or `n` is 0.
unsafe fn bytes<'a>(p: *const u8, n: u64) -> Result<&'a [u8]> {
    if n == 0 { return Ok(&[]); }
    let n = usize::try_from(n).ok().filter(|&n| n <= isize::MAX as usize && !p.is_null()).ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
    // SAFETY: not null, not too long, and the caller promises the rest
    Ok(unsafe { std::slice::from_raw_parts(p, n) })
}
/// # Safety
/// `p` is null or a text with a zero at its end.
unsafe fn text<'a>(p: *const c_char) -> Result<Option<&'a str>> {
    // SAFETY: the promise of the caller
    if p.is_null() { Ok(None) } else { Ok(Some(unsafe { CStr::from_ptr(p) }.to_str()?)) }
}
/// # Safety
/// As `text`.
unsafe fn needed<'a>(p: *const c_char) -> Result<&'a str> { unsafe { text(p) }?.ok_or_else(|| Refusal::Invalid("invalid argument".into())) }
fn give(out: &mut *mut c_char, s: String) -> Result<()> {
    *out = CString::new(s).map_err(|_| Refusal::Broken("a text with a zero".into()))?.into_raw();
    Ok(())
}

/// 0, or why not. Has to come before everything else; again when something of it changes.
///
/// # Safety
/// `s` points at a struct whose texts are null or end with a zero.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_setup(s: *const VcolAddonSetup, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promises of the caller, here and in all functions below
    unsafe {
        guarded(&mut why, err, errlen, || {
            let s = s.as_ref().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            let folder = PathBuf::from(needed(s.folder)?);
            if !folder.is_absolute() { return Err(Refusal::Invalid("the folder for add-ons needs a whole path".into())); }
            let asker = u8::try_from(s.asker).ok().and_then(|n| Asker::from_number(n).ok()).ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            let settings = text(s.settings)?.map(PathBuf::from);
            if settings.as_ref().is_some_and(|p| !p.is_absolute()) { return Err(Refusal::Invalid("the folder of addon.json needs a whole path".into())); }
            registry::set_up(Setup { folder, launcher: text(s.launcher)?.map(PathBuf::from), asker, quiet: s.quiet, ask: s.ask, log: s.log, settings });
            Ok(())
        });
    }
    why
}
/// # Safety
/// The texts of `a` are null or end with a zero.
unsafe fn place(a: &VcolAddonAsk) -> Result<Place> {
    let asker = if a.asker == 0 { registry::asker() } else { u8::try_from(a.asker).map_err(|_| Refusal::Invalid("invalid argument".into())).and_then(Asker::from_number)? };
    // SAFETY: the promise of the caller
    let (account, path) = unsafe { (text(a.account)?, text(a.path)?) };
    Ok(Place { asker, background: a.background != 0, account: account.map(str::to_owned), path: path.map(str::to_owned) })
}
fn operation(n: u32) -> Result<Operation> { u8::try_from(n).map_err(|_| Refusal::Invalid("invalid argument".into())).and_then(Operation::from_number) }

/// 1: an add-on that is switched on answers this. Its conditions are not asked yet.
///
/// # Safety
/// `codec` ends with a zero.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_here(op: u32, codec: *const c_char) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe { guarded(&mut why, std::ptr::null_mut(), 0, || Ok(registry::any(operation(op)?, &ShortName::new(needed(codec)?)?))) }.unwrap_or(false).into()
}
/// NULL, with `why` one of the numbers above.
///
/// # Safety
/// `a` points at a struct whose pointers are null or what its fields say; `why` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_open(a: *const VcolAddonAsk, why: *mut c_int, err: *mut c_char, errlen: usize) -> *mut VcolAddon {
    let mut w = 0;
    // SAFETY: the promise of the caller
    let s = unsafe {
        guarded(&mut w, err, errlen, || {
            let a = a.as_ref().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            let (operation, codec) = (operation(a.operation)?, ShortName::new(needed(a.codec)?)?);
            if [a.length, a.from, a.to, a.step].iter().any(|v| !v.is_finite() || *v < 0.0) { return Err(Refusal::Invalid("a time that is no time".into())); }
            let need = Need { operation, codec: codec.clone(), width: a.width, height: a.height, seconds: a.length, threads: a.threads };
            let place = place(a)?;
            let permit = registry::choose(&need, &place, &Now::new(a.now, a.offset))?;
            let open = Open {
                operation, utility: permit.row().utility.clone(), codec, config: bytes(a.config, a.config_len)?.to_vec(), width: a.width, height: a.height,
                want_width: if a.want_width == 0 { a.width } else { a.want_width }, want_height: if a.want_height == 0 { a.height } else { a.want_height },
                from: a.from, to: a.to, step: a.step, count: a.count, rate: a.rate, channels: a.channels, threads: permit.threads, devices: permit.devices, limits: permit.limits(),
            };
            Session::start(permit, open)
        })
    };
    if !why.is_null() {
        // SAFETY: the promise of the caller
        unsafe { why.write(w) };
    }
    s.map_or(std::ptr::null_mut(), |s| Box::into_raw(Box::new(VcolAddon { session: Some(s), held: Vec::new() })))
}
/// What a request would get, without starting anything: `wants` as `vcol_addon_wants`, and how many processes may work on parts of it at the same time. 0, or why nobody answers.
///
/// # Safety
/// As `vcol_addon_open`; `wants` and `processes` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_plan(a: *const VcolAddonAsk, wants: *mut c_int, processes: *mut u32, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let bad = || Refusal::Invalid("invalid argument".into());
            let (a, wants, processes) = (a.as_ref().ok_or_else(bad)?, wants.as_mut().ok_or_else(bad)?, processes.as_mut().ok_or_else(bad)?);
            let need = Need { operation: operation(a.operation)?, codec: ShortName::new(needed(a.codec)?)?, width: a.width, height: a.height, seconds: a.length, threads: a.threads };
            let p = registry::choose(&need, &place(a)?, &Now::new(a.now, a.offset))?;
            *wants = match crate::process::wants(p.row()) { Wants::Packets => 0, Wants::Bare => 1, Wants::File => 2 };
            // one start may be counted, and a card is not faster when several share it
            // a decoder that uses all threads by itself gains nothing from more processes (measured: up to 15 % slower); one that is held to a few leaves room for them
            let room = a.threads.max(1) / p.threads.max(1);
            *processes = if p.per_hour.is_some() || p.devices != 0 { 1 } else { crate::process::places(&p).min(room).max(1) };
            Ok(())
        });
    }
    why
}
/// # Safety
/// `s` came from `vcol_addon_open`, was not closed, and no other thread uses it.
unsafe fn with<T>(s: *mut VcolAddon, err: *mut c_char, errlen: usize, f: impl FnOnce(&mut Session, &mut Vec<u8>) -> Result<T>) -> (c_int, Option<T>) {
    let mut why = 0;
    // SAFETY: the promise of the caller
    let v = unsafe {
        guarded(&mut why, err, errlen, || {
            let s = s.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            f(s.session.as_mut().ok_or_else(|| Refusal::Invalid("this request has ended".into()))?, &mut s.held)
        })
    };
    (why, v)
}
/// What this request wants to get: 0 packets with their times, 1 packets for a command, 2 the whole file.
///
/// # Safety
/// As `with`; the same holds for the functions below.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_wants(s: *mut VcolAddon) -> c_int {
    // SAFETY: the promise of the caller
    unsafe { with(s, std::ptr::null_mut(), 0, |s, _| Ok(match s.wants() { Wants::Packets => 0, Wants::Bare => 1, Wants::File => 2 })) }.1.unwrap_or(2)
}
/// # Safety
/// As `vcol_addon_wants`; `p` points at `n` bytes.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_packet(s: *mut VcolAddon, time: f64, key: c_int, show: c_int, p: *const u8, n: u64, err: *mut c_char, errlen: usize) -> c_int {
    // SAFETY: the promise of the caller
    unsafe { with(s, err, errlen, |s, _| s.packet(&Packet { time: Time::from_seconds(time)?, key: key != 0, show: show != 0, bytes: bytes(p, n)? })) }.0
}
/// # Safety
/// As `vcol_addon_packet`.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_file(s: *mut VcolAddon, p: *const u8, n: u64, err: *mut c_char, errlen: usize) -> c_int {
    // SAFETY: the promise of the caller
    unsafe { with(s, err, errlen, |s, _| s.file(bytes(p, n)?)) }.0
}
/// A network, and the picture in which it searches: red, green, blue, 8 bits each.
///
/// # Safety
/// As `vcol_addon_packet`; `rgb` points at `w * h * 3` bytes.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_search(s: *mut VcolAddon, model: *const u8, n: u64, rgb: *const u8, w: u32, h: u32, err: *mut c_char, errlen: usize) -> c_int {
    // SAFETY: the promise of the caller
    unsafe {
        with(s, err, errlen, |s, _| {
            let l = Limits::default();
            if w > l.width || h > l.height { return Err(Refusal::TooLarge("the picture is too large for an add-on".into())); }
            let all = PixelLayout::Rgb8.bytes(w, h).ok_or_else(|| Refusal::TooLarge("the picture is too large for an add-on".into()))?;
            let p = Picture::new(Time::from_seconds(0.0)?, w, h, PixelLayout::Rgb8, Matrix::Bt709, Range::Full, bytes(rgb, all)?.to_vec(), &l)?;
            s.model(bytes(model, n)?)?;
            s.look(&p)
        })
    }.0
}
/// # Safety
/// As `vcol_addon_wants`.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_finish(s: *mut VcolAddon, err: *mut c_char, errlen: usize) -> c_int {
    // SAFETY: the promise of the caller
    unsafe { with(s, err, errlen, |s, _| s.finish()) }.0
}
/// 1: an answer is in `out`. 0: none is there now, or with `wait` none comes any more. -1: it failed, `why` and `err` say how.
///
/// # Safety
/// As `vcol_addon_wants`; `out` and `why` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_next(s: *mut VcolAddon, wait: c_int, out: *mut VcolAddonAnswer, why: *mut c_int, err: *mut c_char, errlen: usize) -> c_int {
    // SAFETY: the promise of the caller
    let (w, v) = unsafe {
        with(s, err, errlen, |s, held| {
            let mut a = VcolAddonAnswer { kind: 0, width: 0, height: 0, channels: 0, bits: 0, rate: 0, planes: 0, matrix: 0, full: 0, real: 0, time: 0.0, data: std::ptr::null(), len: 0 };
            match s.next(wait != 0)? {
                None => return Ok(None),
                Some(Answer::Picture(p)) => {
                    (a.kind, a.width, a.height, a.time) = (1, p.width(), p.height(), p.time().seconds());
                    let l = p.layout();
                    (a.channels, a.bits) = (l.channels(), l.depth());
                    if l.is_yuv() {
                        let (w, h) = l.chroma(4, 4);                  // which directions this layout halves
                        a.planes = 1 | if w == 2 { 2 } else { 0 } | if h == 2 { 4 } else { 0 };
                        (a.matrix, a.full) = (p.matrix().number().into(), (p.range() == Range::Full).into());
                    }
                    *held = p.into_data();
                }
                Some(Answer::Samples(p)) => {
                    (a.kind, a.channels, a.rate, a.bits, a.time) = (2, p.channels(), p.rate(), p.kind().bytes_each() as u32 * 8, p.time().seconds());
                    a.real = (p.kind() == SampleKind::F32).into();
                    *held = p.into_data();
                }
                Some(Answer::Tags(t)) => { a.kind = 3; *held = t.json().into_bytes(); }
                Some(Answer::Found(f)) => { a.kind = 3; *held = Found::json(&f).into_bytes(); }
                Some(_) => return Err(Refusal::Broken("an answer that is none".into())),
            }
            (a.data, a.len) = (held.as_ptr(), held.len() as u64);
            Ok(Some(a))
        })
    };
    if !why.is_null() {
        // SAFETY: the promise of the caller
        unsafe { why.write(w) };
    }
    match v {
        Some(Some(a)) if !out.is_null() => {
            // SAFETY: the promise of the caller
            unsafe { out.write(a) };
            1
        }
        Some(_) => 0,
        None => -1,
    }
}
/// Ends the process, unless the owner lets it wait for the next file.
///
/// # Safety
/// `s` came from `vcol_addon_open` and is not used any more, or is null.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_close(s: *mut VcolAddon) {
    if s.is_null() { return; }
    // SAFETY: the promise of the caller
    let mut b = unsafe { Box::from_raw(s) };
    if let Some(s) = b.session.take() { let _ = catch_unwind(AssertUnwindSafe(|| s.close())); }
}
/// All processes that wait. For the end of the program.
#[no_mangle]
pub extern "C" fn vcol_addon_end() { let _ = catch_unwind(registry::end); }

/* ---------------------------------------------------------------- the owner's commands */

/// Copies an add-on, asks it what it is, and tries it. Nothing is registered yet. `out`: JSON {"entry", "table", "notes", "second", "before"}, for `vcol_addon_free`. NULL: refused.
///
/// # Safety
/// The texts end with a zero, `with` and `conditions` may be null; `out` and `why` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_look(path: *const c_char, with: *const c_char, conditions: *const c_char, now: i64, out: *mut *mut c_char, why: *mut c_int, err: *mut c_char, errlen: usize) -> *mut c_void {
    let mut w = 0;
    // SAFETY: the promise of the caller
    unsafe {
        let r = guarded(&mut w, err, errlen, || {
            let out = out.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            let c = Candidate::look(Path::new(needed(path)?), text(with)?.map(Path::new), text(conditions)?.unwrap_or(""), now)?;
            let mut s = format!("{{\"entry\":{},\"table\":[{}],\"notes\":[", registry::entry_json(c.entry()), registry::rows_of(c.entry()).join(","));
            for (k, n) in c.notes.iter().enumerate() {
                if k > 0 { s.push(','); }
                crate::picture::quote(&mut s, n);
            }
            s.push_str(&format!("],\"second\":{},\"before\":", c.needs_second_yes()));
            match c.before() { Some(b) => s.push_str(&registry::entry_json(&b)), None => s.push_str("null") }
            s.push('}');
            give(out, s)?;
            Ok(c)
        });
        if !why.is_null() { why.write(w); }
        r.map_or(std::ptr::null_mut(), |c| Box::into_raw(Box::new(c)).cast())
    }
}
/// `yes`, `second`: what the owner answered. Without the needed yes the copy goes away. 0, or why not.
///
/// # Safety
/// `c` came from `vcol_addon_look` and is used up by this.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_accept(c: *mut c_void, yes: c_int, second: c_int, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            if c.is_null() { return Err(Refusal::Invalid("invalid argument".into())); }
            Box::from_raw(c.cast::<Candidate>()).accept(yes != 0, second != 0)
        });
    }
    why
}
/// `what`: 1 the list, 2 the table (`name` may be null), 3 test again. JSON for `vcol_addon_free`. 0, or why not.
///
/// # Safety
/// As `vcol_addon_look`.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_tell(what: c_int, name: *const c_char, out: *mut *mut c_char, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let out = out.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            let s = match what {
                1 => registry::list_json()?,
                2 => registry::table_json(text(name)?)?,
                4 => crate::functions::catalog(text(name)?)?,
                5 => crate::functions::rows(text(name)?)?,
                6 => crate::libraries::look(needed(name)?)?,
                3 => {
                    let mut s = String::from("[");
                    for (k, n) in registry::test(needed(name)?)?.iter().enumerate() {
                        s.push_str(if k > 0 { ",{\"result\":" } else { "{\"result\":" });
                        crate::picture::quote(&mut s, n);
                        s.push('}');
                    }
                    s.push(']');
                    s
                }
                _ => return Err(Refusal::Invalid("invalid argument".into())),
            };
            give(out, s)
        });
    }
    why
}
/// `what`: 1 on, 2 off, 3 remove, 4 set `conditions`, 5 would these allow more than now? `wider` (may be null) gets that for 4 and 5. 0, or why not.
///
/// # Safety
/// As `vcol_addon_look`.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_change(what: c_int, name: *const c_char, conditions: *const c_char, wider: *mut c_int, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let name = needed(name)?;
            match what {
                1 | 2 => registry::power(name, what == 1),
                3 => registry::remove(name),
                4 | 5 => {
                    let w = registry::set(name, needed(conditions)?, what == 4)?;
                    if let Some(x) = wider.as_mut() { *x = w.into(); }
                    Ok(())
                }
                _ => Err(Refusal::Invalid("invalid argument".into())),
            }
        });
    }
    why
}
/// The command that a request would become, with its values. Starts nothing. Text for `vcol_addon_free`.
///
/// # Safety
/// As `vcol_addon_open`; `out` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_show(a: *const VcolAddonAsk, out: *mut *mut c_char, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let (a, out) = (a.as_ref().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?, out.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?);
            let need = Need { operation: operation(a.operation)?, codec: ShortName::new(needed(a.codec)?)?, width: a.width, height: a.height, seconds: a.length, threads: a.threads };
            let place = place(a)?;
            let p = registry::choose(&need, &place, &Now::new(a.now, a.offset))?;
            let v = crate::table::Values {
                codec: need.codec, width: if a.want_width == 0 { a.width } else { a.want_width }, height: if a.want_height == 0 { a.height } else { a.want_height }, from: a.from, to: a.to, step: a.step, count: a.count, rate: a.rate,
                channels: a.channels, most_bytes: p.limits().bytes, threads: p.threads, devices: p.devices,
            };
            give(out, format!("{} {}", p.name(), p.row().translate(&v)?.join(" ")))
        });
    }
    why
}
/* ---------------------------------------------------------------- addon.json (wishes.rs) */

/// `what`: 1 what `vcol addon sync` has to do (JSON in `out`), 2 the link of `name` anew, 3 the registry into addon.json (`out`: how many), 4 unlink `name`, 5 confirm `name` again (a new random
/// number and hash, after a question), 6 the check of all at the start of `vcol app` (`out`: [{"name", "why"}]), 7 where the key of addon.dat is (`out`, words). 0, or why not.
///
/// # Safety
/// As `vcol_addon_look`; `out` can be written for 1, 3, 6 and 7.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_sync(what: c_int, name: *const c_char, out: *mut *mut c_char, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            match what {
                1 => give(out.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?, registry::plan()?),
                2 => registry::relink(needed(name)?),
                3 => { let n = registry::take_over()?; give(out.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?, n.to_string()) }
                4 => registry::unlink(needed(name)?),
                5 => registry::confirm(needed(name)?),
                6 => give(out.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?, registry::scan()?),
                7 => give(out.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?, crate::secrets::key_where().to_owned()),
                _ => Err(Refusal::Invalid("invalid argument".into())),
            }
        });
    }
    why
}
/// The locks that the owner lets go for a program of addon.json (wishes::program_without). 0, or why not.
///
/// # Safety
/// `settings` and `name` end with a zero; `without` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_program_locks(settings: *const c_char, name: *const c_char, without: *mut u32, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let w = without.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            *w = crate::wishes::program_without(Path::new(needed(settings)?), needed(name)?)?.into();
            Ok(())
        });
    }
    why
}
/// A program of addon.json (LibreOffice, ffmpeg, git). `use_`: what for ("viewers", "versions"). `state`: 0 not there, 1 on (`out`: its path, for `vcol_addon_free`), 2 off. 0, or why not.
///
/// # Safety
/// `settings`, `name`, `use_` end with a zero; `state` and `out` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_program(settings: *const c_char, name: *const c_char, use_: *const c_char, state: *mut c_int, out: *mut *mut c_char, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let (state, out) = (state.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?, out.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?);
            *out = std::ptr::null_mut();
            // the folder of addon.dat is that of the registry: vcol_addons_ready has to come first, else the hash could not be checked
            let private = registry::folder()?;
            match crate::wishes::program(Path::new(needed(settings)?), Some(&private), needed(name)?, needed(use_)?)? {
                crate::wishes::Program::Missing => { *state = 0; Ok(()) }
                crate::wishes::Program::Off => { *state = 2; Ok(()) }
                crate::wishes::Program::On(p) => { *state = 1; give(out, p.into_os_string().into_string().map_err(|_| Refusal::Invalid("a path that is not UTF-8".into()))?) }
            }
        });
    }
    why
}
/// May a program of addon.json work out formulas for this account, now (its `limits`)? `memory` in MiB and `seconds`: what they allow, 0: they say nothing. 0, or why not.
///
/// # Safety
/// `settings` and `name` end with a zero, `a` as in `vcol_addon_fn_find`; `memory` and `seconds` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_program_may(settings: *const c_char, name: *const c_char, a: *const VcolAddonAsk, memory: *mut u32, seconds: *mut u32, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let bad = || Refusal::Invalid("invalid argument".into());
            let (a, memory, seconds) = (a.as_ref().ok_or_else(bad)?, memory.as_mut().ok_or_else(bad)?, seconds.as_mut().ok_or_else(bad)?);
            let (m, s) = crate::wishes::program_may(Path::new(needed(settings)?), needed(name)?, &place(a)?, &Now::new(a.now, a.offset))?;
            *memory = m.map_or(0, |m| u32::try_from(m >> 20).unwrap_or(u32::MAX).max(1));
            *seconds = s.unwrap_or(0);
            Ok(())
        });
    }
    why
}
/// Links a program in addon.json, with its link (`path`), or unlinks it (null). `uses`: "viewers" or "versions", for a new entry; may be null. 0, or why not.
///
/// # Safety
/// The texts end with a zero; `path` and `uses` may be null.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_program_set(settings: *const c_char, name: *const c_char, path: *const c_char, uses: *const c_char, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let u: Vec<&str> = text(uses)?.map(|u| u.split(',').filter(|x| !x.is_empty()).collect()).unwrap_or_default();
            crate::wishes::set_program(Path::new(needed(settings)?), Some(&registry::folder()?), needed(name)?, text(path)?.map(Path::new), &u)
        });
    }
    why
}
/// Makes addon.json with nothing in it, if there is none; one that is there stays as it is. `made`: 1 when it was made now. 0, or why not.
///
/// # Safety
/// `settings` ends with a zero; `made` may be null.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_json_make(settings: *const c_char, made: *mut c_int, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let p = Path::new(needed(settings)?).join(crate::wishes::FILE);
            let mut o = std::fs::OpenOptions::new();
            o.write(true).create_new(true);
            #[cfg(unix)]
            { use std::os::unix::fs::OpenOptionsExt; o.mode(0o600); }
            let new = match o.open(&p) {
                Ok(mut f) => { use std::io::Write; f.write_all(crate::wishes::EMPTY.as_bytes()).and_then(|()| f.sync_all()).map_err(|e| crate::io(&p, e))?; true }
                Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => false,
                Err(e) => return Err(crate::io(&p, e)),
            };
            if let Some(m) = made.as_mut() { *m = new.into(); }
            Ok(())
        });
    }
    why
}
/// allowlist.json and denylist.json (lists.rs): may Vcol start this? `dir`: the folder of settings, `private`: that of the account; null: there is none. `program`: its file, or null. 0, or why not.
///
/// # Safety
/// The texts end with a zero or are null; `name` is there.
#[no_mangle]
pub unsafe extern "C" fn vcol_lists_may(dir: *const c_char, private: *const c_char, name: *const c_char, program: *const c_char, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe { guarded(&mut why, err, errlen, || crate::lists::may(text(dir)?.map(Path::new), text(private)?.map(Path::new), needed(name)?, text(program)?.map(Path::new))); }
    why
}
/// `what`: 1 allow, 2 take out of allowlist.json, 3 deny, 4 take out of denylist.json, 5 defaultallow, 6 defaultdeny, 7 both as Vcol came with them. `name`: for 1 to 4; `note`: for 1 and 3, or null.
/// `changed`: 0 when it was so already. 0, or why not.
///
/// # Safety
/// The texts end with a zero; `name` and `note` may be null; `changed` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_lists_change(dir: *const c_char, private: *const c_char, what: c_int, name: *const c_char, note: *const c_char, changed: *mut c_int, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let c = changed.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            *c = crate::lists::change(Path::new(needed(dir)?), Path::new(needed(private)?), crate::lists::Change::from_number(what)?, text(name)?.unwrap_or(""), text(note)?)?.into();
            Ok(())
        });
    }
    why
}
/// What counts now, as JSON (lists::show); for `vcol_addon_free`. 0, or why not.
///
/// # Safety
/// The texts end with a zero or are null; `out` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_lists_show(dir: *const c_char, private: *const c_char, out: *mut *mut c_char, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe { guarded(&mut why, err, errlen, || give(out.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?, crate::lists::show(text(dir)?.map(Path::new), text(private)?.map(Path::new)))); }
    why
}
/// Makes allowlist.json (`deny` 0) or denylist.json (1) as Vcol comes with it, if there is none. `made`: 1 when it was made now. 0, or why not.
///
/// # Safety
/// `dir` ends with a zero; `made` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_lists_make(dir: *const c_char, deny: c_int, made: *mut c_int, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let m = made.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            *m = crate::lists::make(Path::new(needed(dir)?), if deny == 0 { crate::lists::Which::Allow } else { crate::lists::Which::Deny })?.into();
            Ok(())
        });
    }
    why
}
/// commands.json (commands.rs), read once: a book for the functions below. `dir`: the folder of settings, null: there is none. 0, or why not; then `out` is null.
///
/// # Safety
/// `dir` ends with a zero or is null; `out` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_commands_open(dir: *const c_char, out: *mut *mut Book, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let o = out.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            *o = std::ptr::null_mut();
            *o = Box::into_raw(Box::new(crate::commands::read(text(dir)?.map(Path::new))?));
            Ok(())
        });
    }
    why
}
/// # Safety
/// `b` came from `vcol_commands_open` and is not used any more, or is null.
#[no_mangle]
pub unsafe extern "C" fn vcol_commands_close(b: *mut Book) {
    // SAFETY: the promise of the caller
    if !b.is_null() { drop(unsafe { Box::from_raw(b) }); }
}
/// # Safety
/// `b` is an open book; `words` has `n` texts that end with a zero.
unsafe fn words<'a>(b: *const Book, words: *const *const c_char, n: u32) -> Result<(&'a Book, Vec<&'a str>)> {
    // SAFETY: the promise of the caller
    let b = unsafe { b.as_ref() }.ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
    // SAFETY: as above
    Ok((b, (0..n as usize).map(|k| unsafe { needed(*words.add(k)) }).collect::<Result<_>>()?))
}
/// May the command of Vcol with these words run (`use`: 0 vcol, 1 sql, 2 doc, 3 key, 4 fs, 5 dataset, 6 ver, 7 archive)? `own` 1: it is a step of an entry. `ask`: 1 when a question has to come first.
/// 0, or why not.
///
/// # Safety
/// As `words`; `ask` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_commands_may(b: *const Book, r#use: c_int, n: u32, w: *const *const c_char, own: c_int, ask: *mut c_int, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let (b, w) = words(b, w, n)?;
            let a = ask.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            *a = b.may_words(which(r#use)?, &w, own != 0)?.into();
            Ok(())
        });
    }
    why
}
fn which(u: c_int) -> Result<usize> { usize::try_from(u).ok().filter(|u| *u < crate::commands::USES.len()).ok_or_else(|| Refusal::Invalid("invalid argument".into())) }
/// The same for a command of a language: 1 SQL, 2 a document {"delete": ..}, 3 the first words of a command for keys. Bytes that are no UTF-8 are read as signs that no name has.
///
/// # Safety
/// `b` is an open book; `text` has `n` bytes.
#[no_mangle]
pub unsafe extern "C" fn vcol_commands_text(b: *const Book, r#use: c_int, text: *const u8, n: usize, own: c_int, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let b = b.as_ref().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            let t: &[u8] = if n == 0 || text.is_null() { &[] } else { std::slice::from_raw_parts(text, n) };
            b.may_text(which(r#use)?, &String::from_utf8_lossy(t), own != 0)
        });
    }
    why
}
/// Does anything have to be asked for this use? 1: yes.
///
/// # Safety
/// `b` is an open book or null.
#[no_mangle]
pub unsafe extern "C" fn vcol_commands_holds(b: *const Book, r#use: c_int) -> c_int {
    // SAFETY: the promise of the caller
    unsafe { b.as_ref() }.is_some_and(|b| which(r#use).is_ok_and(|u| b.holds(u))).into()
}
/// Is this word a command of somebody's own? 1: yes.
///
/// # Safety
/// `b` is an open book or null; `word` has `n` bytes.
#[no_mangle]
pub unsafe extern "C" fn vcol_commands_is(b: *const Book, r#use: c_int, word: *const u8, n: usize) -> c_int {
    if word.is_null() || n == 0 || n > 200 { return 0; }
    // SAFETY: the promise of the caller
    let (b, w) = unsafe { (b.as_ref(), std::slice::from_raw_parts(word, n)) };
    b.is_some_and(|b| std::str::from_utf8(w).is_ok_and(|w| which(r#use).is_ok_and(|u| b.is(u, w)))).into()
}
/// What the words mean when their first one is a command of somebody's own: JSON as commands::plan_json says, for `vcol_addon_free`. `out` null: it is none. 0, or why not.
///
/// # Safety
/// As `words`; `out` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_commands_plan(b: *const Book, r#use: c_int, n: u32, w: *const *const c_char, out: *mut *mut c_char, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let o = out.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            *o = std::ptr::null_mut();
            let (b, w) = words(b, w, n)?;
            match b.plan(which(r#use)?, &w)? { Some(p) => give(o, crate::commands::plan_json(&p)), None => Ok(()) }
        });
    }
    why
}
/// All entries as JSON (commands::show), for `vcol_addon_free`. `known`: a line for each use, "fs make ls ..". 0, or why not.
///
/// # Safety
/// `b` is an open book; `known` ends with a zero; `out` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_commands_show(b: *const Book, known: *const c_char, out: *mut *mut c_char, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let o = out.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            give(o, crate::commands::show(b.as_ref().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?, needed(known)?))
        });
    }
    why
}
/// `what`: 1 freeze, 2 unfreeze, 3 add, 4 remove, 5 ask, 6 unask, 7 allow, 8 unallow, 9 defaultallow, 10 defaultdeny, 11 as Vcol came with it. `use`: its word; "" with 9 and 10: all. `run`: JSON, for 3.
/// `changed`: 0 when it was so already. 0, or why not.
///
/// # Safety
/// The texts end with a zero; `note` and `run` may be null; `changed` can be written.
#[no_mangle]
#[allow(clippy::too_many_arguments)]
pub unsafe extern "C" fn vcol_commands_change(dir: *const c_char, what: c_int, r#use: *const c_char, name: *const c_char, note: *const c_char, run: *const c_char, keep_going: c_int, known: *const c_char, changed: *mut c_int, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let c = changed.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            *c = crate::commands::change(Path::new(needed(dir)?), crate::commands::Change::from_number(what)?, needed(r#use)?, needed(name)?, text(note)?, text(run)?, keep_going != 0, needed(known)?)?.into();
            Ok(())
        });
    }
    why
}
/// Makes commands.json as Vcol comes with it, if there is none. `made`: 1 when it was made now. 0, or why not.
///
/// # Safety
/// `dir` ends with a zero; `made` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_commands_make(dir: *const c_char, made: *mut c_int, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let m = made.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            *m = crate::commands::make(Path::new(needed(dir)?))?.into();
            Ok(())
        });
    }
    why
}
/* ---------------------------------------------------------------- settings.json (settings.rs) */

/// settings.json, read once. `dir`: the folder of settings, null: there is none, so all defaults. 0, or why not; then `out` is null.
///
/// # Safety
/// `dir` ends with a zero or is null; `out` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_settings_open(dir: *const c_char, out: *mut *mut crate::settings::Book, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let o = out.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            *o = std::ptr::null_mut();
            *o = Box::into_raw(Box::new(crate::settings::read(text(dir)?.map(Path::new))?));
            Ok(())
        });
    }
    why
}
/// `var` 0: the value of a setting ("log.level", "log.slowMs.commit") as a text; else what stands in for the variable of this name. NULL: the default counts. It lives as long as the book.
///
/// # Safety
/// `b` is an open book or null; `name` ends with a zero.
#[no_mangle]
pub unsafe extern "C" fn vcol_settings_text(b: *const crate::settings::Book, var: c_int, name: *const c_char) -> *const c_char {
    if name.is_null() { return std::ptr::null(); }
    // SAFETY: the promise of the caller
    let (b, n) = unsafe { (b.as_ref(), CStr::from_ptr(name)) };
    b.zip(n.to_str().ok()).and_then(|(b, n)| if var != 0 { b.var(n) } else { b.text(n) }).map_or(std::ptr::null(), CStr::as_ptr)
}
/// JSON as settings::show says, for `vcol_addon_free`. `only`: one name or the beginning of names, "": all. 0, or why not.
///
/// # Safety
/// `b` is an open book; `only` ends with a zero; `out` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_settings_show(b: *const crate::settings::Book, only: *const c_char, out: *mut *mut c_char, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let o = out.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            give(o, crate::settings::show(b.as_ref().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?, needed(only)?)?)
        });
    }
    why
}
/// `what`: 1 set (`w`: names and values in turn), 2 back to the default (`w`: names), 3 fill, 4 as Vcol came with it, 5 make it when there is none. `changed`: how many are different now. 0, or why not.
///
/// # Safety
/// `dir` and the `n` texts of `w` end with a zero; `changed` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_settings_change(dir: *const c_char, what: c_int, n: u32, w: *const *const c_char, changed: *mut c_int, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let bad = || Refusal::Invalid("invalid argument".into());
            let c = changed.as_mut().ok_or_else(bad)?;
            let d = Path::new(needed(dir)?);
            let l = if n == 0 { &[][..] } else if w.is_null() { return Err(bad()) } else { std::slice::from_raw_parts(w, n as usize) };
            let l = l.iter().map(|x| needed(*x)).collect::<Result<Vec<_>>>()?;
            let many = match what {
                1 if !l.is_empty() && l.len() % 2 == 0 => crate::settings::set(d, &l.chunks(2).map(|x| (x[0], Some(x[1]))).collect::<Vec<_>>())?,
                2 if !l.is_empty() => crate::settings::set(d, &l.iter().map(|x| (*x, None)).collect::<Vec<_>>())?,
                3 => crate::settings::fill(d)?,
                4 => crate::settings::reset(d)?.into(),
                5 => crate::settings::make(d)?.into(),
                _ => return Err(bad()),
            };
            *c = c_int::try_from(many).unwrap_or(c_int::MAX);
            Ok(())
        });
    }
    why
}
/// # Safety
/// `s` came from one of the functions above, or is null.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_free(s: *mut c_char) {
    // SAFETY: the promise of the caller
    if !s.is_null() { drop(unsafe { CString::from_raw(s) }); }
}

/* ---------------------------------------------------------------- functions in formulas */

/// What C needs to know of a function before it makes its columns. Types are pairs (kind, inner) as in columns.rs.
#[repr(C)]
pub struct VcolAddonFnInfo {
    /// 1 row, 2 all, 3 list
    pub kind: u32,
    pub result: u32,
    pub result_inner: u32,
    pub result_blank: u32,
    pub same: u32,
    /// Inputs a call needs at least, and at most (u32::MAX: the last one repeats).
    pub need: u32,
    pub most: u32,
    pub inputs: u32,
    pub types: [u8; 128],
    /// 1: optional, with a default; 2: blanks are passed instead of skipped.
    pub flags: [u8; 64],
}
pub struct VcolAddonFn { caller: crate::functions::Caller, held: Vec<u8> }

/// A function of an add-on that may be used here and now: `full` as SHOP.PRICE. NULL, with `why`: missing (NOBODY), not allowed, or broken. A formula is then not accepted.
///
/// # Safety
/// `full` ends with a zero; `a` as in `vcol_addon_open` (only account, path, now, offset, asker, background count); `info` and `why` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_fn_find(full: *const c_char, a: *const VcolAddonAsk, info: *mut VcolAddonFnInfo, why: *mut c_int, err: *mut c_char, errlen: usize) -> *mut VcolAddonFn {
    let mut w = 0;
    // SAFETY: the promise of the caller
    let f = unsafe {
        guarded(&mut w, err, errlen, || {
            let a = a.as_ref().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            let place = place(a)?;
            let found = crate::functions::find(needed(full)?, &place, &Now::new(a.now, a.offset))?;
            if let Some(i) = info.as_mut() {
                let f = found.function();
                let (need, most) = f.arity();
                *i = VcolAddonFnInfo { kind: f.kind.number().into(), result: f.result.kind.number().into(), result_inner: f.result.inner.into(), result_blank: f.result_blank.into(), same: f.same.into(),
                    need: need as u32, most: most.map_or(u32::MAX, |m| m as u32), inputs: f.inputs.len() as u32, types: [0; 128], flags: [0; 64] };
                for (k, x) in f.inputs.iter().enumerate().take(64) {
                    i.types[2 * k] = x.ty.kind.number();
                    i.types[2 * k + 1] = x.ty.inner;
                    i.flags[k] = u8::from(x.default.is_some()) | u8::from(x.blank_pass) << 1;
                }
            }
            Ok(crate::functions::Caller::new(found))
        })
    };
    if !why.is_null() {
        // SAFETY: the promise of the caller
        unsafe { why.write(w) };
    }
    f.map_or(std::ptr::null_mut(), |c| Box::into_raw(Box::new(VcolAddonFn { caller: c, held: Vec::new() })))
}
/// The default of an optional input as it would stand in a formula, or NULL. Stays until the next call with `f`.
///
/// # Safety
/// `f` from `vcol_addon_fn_find`.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_fn_default(f: *mut VcolAddonFn, input: u32) -> *const c_char {
    // SAFETY: the promise of the caller
    let Some(f) = (unsafe { f.as_mut() }) else { return std::ptr::null() };
    let Some(d) = f.caller.found().function().inputs.get(input as usize).and_then(|i| i.default.clone()) else { return std::ptr::null() };
    f.held = d.into_bytes();
    f.held.push(0);
    f.held.as_ptr().cast()
}
/// One block: `cols` columns (columns.rs) of `rows` rows each. `more` 1: pieces of kind all or list follow, nothing comes back yet (`out` gets NULL).
/// `out`/`outlen`: u16 columns, the result columns, u32 errors, then each error as u32 row, u32 length, text. It stays until the next call with `f`. 0, or why not.
///
/// # Safety
/// `f` from `vcol_addon_fn_find`; `p` points at `n` bytes; `out` and `outlen` can be written.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_fn_call(f: *mut VcolAddonFn, p: *const u8, n: u64, cols: u32, rows: u32, more: c_int, out: *mut *const u8, outlen: *mut u64, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let f = f.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            let (out, outlen) = (out.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?, outlen.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?);
            // our own columns are checked too: a wrong block from C must not reach an add-on
            let inputs = crate::columns::read_all(bytes(p, n)?, cols as usize, u64::MAX).map_err(|e| Refusal::Invalid(format!("Vcol made a wrong block: {e}")))?;
            (*out, *outlen) = (std::ptr::null(), 0);
            let Some(r) = f.caller.call(&inputs, rows, more != 0)? else { return Ok(()) };
            let mut e = crate::wire::Enc::default();
            e.u16(r.columns.len() as u16);
            for c in &r.columns { c.write(&mut e); }
            e.u32(r.failed.len() as u32);
            for (row, t) in &r.failed { e.u32(*row).u32(t.len() as u32); e.0.extend_from_slice(t.as_bytes()); }
            f.held = e.0;
            (*out, *outlen) = (f.held.as_ptr(), f.held.len() as u64);
            Ok(())
        });
    }
    why
}
/// The process of the function ends with this.
///
/// # Safety
/// `f` from `vcol_addon_fn_find`, or NULL.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_fn_close(f: *mut VcolAddonFn) {
    if f.is_null() { return; }
    // SAFETY: the promise of the caller
    let b = unsafe { Box::from_raw(f) };
    let _ = catch_unwind(AssertUnwindSafe(move || drop(b)));
}

/* ---------------------------------------------------------------- LibreOffice and ffmpeg in formulas (programs.rs) */

/// `what` 1: is `name` a function of Calc that may be asked (out: its name in capitals); 2: one ffmpeg filter `name` with `options` (out: the text for -vf or -af). 0, or why not.
///
/// # Safety
/// `name` ends with a zero, `options` too or is null; `out` can be written, for `vcol_addon_free`.
#[no_mangle]
pub unsafe extern "C" fn vcol_addon_program_check(what: c_int, name: *const c_char, options: *const c_char, out: *mut *mut c_char, err: *mut c_char, errlen: usize) -> c_int {
    let mut why = 0;
    // SAFETY: the promise of the caller
    unsafe {
        guarded(&mut why, err, errlen, || {
            let out = out.as_mut().ok_or_else(|| Refusal::Invalid("invalid argument".into()))?;
            let s = match what { 1 => crate::programs::calc_name(needed(name)?)?, 2 => crate::programs::ffmpeg_filter(needed(name)?, text(options)?.unwrap_or(""))?, _ => return Err(Refusal::Invalid("invalid argument".into())) };
            give(out, s)
        });
    }
    why
}
