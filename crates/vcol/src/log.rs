//! What the library does: its log, its numbers, an audit trail and crash reports. All of it is done by the C library; this module only carries values.
//! `VCOL_LOG`, `VCOL_LOG_DIR` and `VCOL_AUDIT` work without any of these calls. Rust has no end of the program that a library could wait for: call [`close`] before it.

use crate::db::{call, text, Buf, DbError, Result, NONE};
use std::fmt::Write;
use std::os::raw::c_void;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::path::Path;
use std::slice;
use std::time::Duration;
use vcol_sys as sys;
use vcol_sys::{VrsLogField, VrsLogRecord, VrsStr};

/// Options for the C library: a JSON object.
struct Json(String);
impl Json {
    fn new() -> Self {
        Json("{".to_string())
    }
    fn key(&mut self, name: &str) {
        if self.0.len() > 1 {
            self.0.push(',');
        }
        quote(&mut self.0, name);
        self.0.push(':');
    }
    fn text(mut self, name: &str, v: Option<&str>) -> Self {
        if let Some(v) = v {
            self.key(name);
            quote(&mut self.0, v);
        }
        self
    }
    fn raw(mut self, name: &str, v: &str) -> Self {
        self.key(name);
        self.0.push_str(v);
        self
    }
    fn flag(self, name: &str, v: bool) -> Self {
        if v { self.raw(name, "true") } else { self }
    }
    fn end(mut self) -> String {
        self.0.push('}');
        self.0
    }
}
fn quote(o: &mut String, s: &str) {
    o.push('"');
    for c in s.chars() {
        match c {
            '"' | '\\' => {
                o.push('\\');
                o.push(c);
            }
            c if (c as u32) < 32 => {
                let _ = write!(o, "\\u{:04x}", c as u32);
            }
            c => o.push(c),
        }
    }
    o.push('"');
}
fn run(what: i32, options: &str) -> Result<String> {
    let mut o = Buf::new();
    let t = if options.is_empty() { NONE } else { text(options) };
    call(|e| i64::from(unsafe { sys::vrs_log(what, t, &mut o.0, e) }))?;
    Ok(o.json())
}
fn path_text(p: &Path) -> Result<&str> {
    p.to_str().ok_or_else(|| DbError { code: -1, message: "the path is not UTF-8".to_string() })
}

/// How much the log files may hold. 0: as it is, -1: no limit.
#[derive(Debug, Clone, Copy, Default)]
pub struct Limits {
    pub max_age_days: i64,
    pub max_files: i64,
    pub max_total_bytes: i64,
    pub max_file_bytes: i64,
    pub compress_after_days: i64,
}
impl Limits {
    fn json(&self) -> String {
        format!(
            "{{\"max_age_days\":{},\"max_files\":{},\"max_total_bytes\":{},\"max_file_bytes\":{},\"compress_after_days\":{}}}",
            self.max_age_days, self.max_files, self.max_total_bytes, self.max_file_bytes, self.compress_after_days
        )
    }
}
/// Options of [`start`]. The default: `VCOL_LOG` and `VCOL_LOG_DIR` count, else level info on stderr.
#[derive(Debug, Clone, Default)]
pub struct Options<'a> {
    /// `info`, or `info,wal=trace`.
    pub level: Option<&'a str>,
    /// Log files in this folder.
    pub dir: Option<&'a str>,
    pub app: Option<&'a str>,
    /// The caller writes, there is no thread.
    pub sync: bool,
    pub queue_slots: u32,
    pub drop_oldest: bool,
    pub hide_names: bool,
    pub with_error_text: bool,
    pub no_env: bool,
    pub no_output: bool,
    pub limits: Limits,
}
/// Starts the log.
pub fn start(o: &Options) -> Result<()> {
    let j = Json::new().text("level", o.level).text("dir", o.dir).text("app", o.app).flag("sync", o.sync).flag("drop_oldest", o.drop_oldest);
    let j = j.flag("hide_names", o.hide_names).flag("with_error_text", o.with_error_text).flag("no_env", o.no_env).flag("no_output", o.no_output);
    let j = j.raw("queue_slots", &o.queue_slots.to_string()).raw("limits", &o.limits.json()).end();
    run(sys::VCOL_LOG_START, &j).map(drop)
}
/// Writes what is left and ends the log.
pub fn stop() -> Result<()> {
    run(sys::VCOL_LOG_STOP, "").map(drop)
}
/// Ends the log and the audit trail; an error says that events are missing in the trail.
pub fn close() -> Result<()> {
    run(sys::VCOL_LOG_END, "").map(drop)
}
/// Returns when all that was logged before is written. Not from inside the function of [`log_to`].
pub fn flush(wait: Duration) -> Result<()> {
    let ms = wait.as_millis().min(i32::MAX as u128);
    run(sys::VCOL_LOG_FLUSH, &Json::new().raw("timeout_ms", &ms.to_string()).end()).map(drop)
}
/// Sets levels (`None`: changes nothing) -> the level of every subsystem, as JSON.
pub fn levels(levels: Option<&str>) -> Result<String> {
    run(sys::VCOL_LOG_LEVELS, &Json::new().text("levels", levels).end())
}
/// Changes the limits of the log files.
pub fn limits(l: &Limits) -> Result<()> {
    run(sys::VCOL_LOG_LIMITS, &l.json()).map(drop)
}
/// One more output of a running log, as JSON: `{"to":"dir","dir":"/var/log/app","level":"warn"}`; all members are in `porting/tools/logs/logs.h`.
pub fn output(options: &str) -> Result<()> {
    run(sys::VCOL_LOG_OUTPUT, options).map(drop)
}
/// Takes an output away: console, file, syslog, socket, database, rust.
pub fn remove(name: &str) -> Result<()> {
    run(sys::VCOL_LOG_REMOVE, &Json::new().text("name", Some(name)).end()).map(drop)
}
/// What the library did and how long it took: JSON, or a table for people.
pub fn metrics(table: bool) -> Result<String> {
    run(sys::VCOL_LOG_METRICS, &Json::new().flag("text", table).end())
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
pub enum Level {
    Trace = 1,
    Debug,
    Info,
    Warn,
    Error,
    Fatal,
}
/// A value beside the message.
#[derive(Debug, Clone, Copy, PartialEq)]
pub enum Field<'a> {
    Text(&'a str),
    Int(i64),
    Uint(u64),
    Float(f64),
    Bool(bool),
}
/// One record. Everything in it is borrowed for the call.
pub struct Record<'a>(&'a VrsLogRecord);

/// # Safety
/// `s` has to live as long as 'a.
unsafe fn borrowed<'a>(s: VrsStr) -> &'a str {
    if s.p.is_null() {
        return "";
    }
    let b = unsafe { slice::from_raw_parts(s.p, s.n) };
    match std::str::from_utf8(b) {
        Ok(t) => t,
        Err(e) => std::str::from_utf8(&b[..e.valid_up_to()]).unwrap_or(""), // a message may have been cut inside a character
    }
}
impl<'a> Record<'a> {
    pub fn level(&self) -> Level {
        match self.0.level {
            1 => Level::Trace,
            2 => Level::Debug,
            4 => Level::Warn,
            5 => Level::Error,
            6 => Level::Fatal,
            _ => Level::Info,
        }
    }
    pub fn message(&self) -> &'a str {
        unsafe { borrowed(self.0.message) }
    }
    /// core, reader, writer, safe, sign, seal, utils, db, wal, sql, doc, keys, import, export, port or log.
    pub fn subsystem(&self) -> &'a str {
        unsafe { borrowed(self.0.subsystem) }
    }
    /// The class of an error, or "".
    pub fn code(&self) -> &'a str {
        unsafe { borrowed(self.0.code) }
    }
    pub fn file(&self) -> &'a str {
        unsafe { borrowed(self.0.file) }
    }
    pub fn function(&self) -> &'a str {
        unsafe { borrowed(self.0.func) }
    }
    pub fn line(&self) -> u32 {
        self.0.line
    }
    pub fn errno(&self) -> i32 {
        self.0.sys_errno
    }
    /// Since 1970.
    pub fn time(&self) -> Duration {
        Duration::from_nanos(self.0.wall_ns)
    }
    /// Rises by one: a gap is a record that was dropped.
    pub fn sequence(&self) -> u64 {
        self.0.seq
    }
    /// Trace and span, 0: none.
    pub fn trace(&self) -> (u64, u64) {
        (self.0.trace_id, self.0.span_id)
    }
    pub fn process(&self) -> (u32, u32) {
        (self.0.pid, self.0.tid)
    }
    pub fn fields(&self) -> Vec<(&'a str, Field<'a>)> {
        let none = VrsStr { p: std::ptr::null(), n: 0 };
        let (mut at, mut all) = (0u32, Vec::new());
        let mut f = VrsLogField { name: none, text: none, i: 0, u: 0, f: 0.0, kind: 0 };
        while unsafe { sys::vrs_log_field(self.0.raw, &mut at, &mut f) } == 1 {
            let v = match f.kind {
                1 => Field::Text(unsafe { borrowed(f.text) }),
                3 => Field::Int(f.i),
                4 => Field::Uint(f.u),
                5 => Field::Float(f.f),
                _ => Field::Bool(f.i != 0),
            };
            all.push((unsafe { borrowed(f.name) }, v));
        }
        all
    }
}

type Callback = Box<dyn Fn(&Record) + Send + Sync>;

// a panic of the function, or of what it owns when it is dropped, ends here: it must not go through C
unsafe extern "C" fn log_record(ctx: *mut c_void, r: *const VrsLogRecord) -> i32 {
    let f = unsafe { &*(ctx as *const Callback) };
    let r = Record(unsafe { &*r });
    match catch_unwind(AssertUnwindSafe(|| f(&r))) {
        Ok(()) => 0,
        Err(p) => {
            std::mem::forget(p); // dropping what was thrown could throw again
            1
        }
    }
}
unsafe extern "C" fn log_done(ctx: *mut c_void) {
    let f = unsafe { Box::from_raw(ctx as *mut Callback) };
    if let Err(p) = catch_unwind(AssertUnwindSafe(|| drop(f))) {
        std::mem::forget(p);
    }
}
/// Gives the records of the library to a function, and starts the log if needed. It runs in the thread of the log and holds up nobody else (with `sync`: in the thread that logs).
/// `levels`: as in [`Options`]. A later call replaces the function.
pub fn log_to(levels: Option<&str>, f: impl Fn(&Record) + Send + Sync + 'static) -> Result<()> {
    let b: Box<Callback> = Box::new(Box::new(f));
    let ctx = Box::into_raw(b) as *mut c_void;
    // C gives ctx back with log_done, also after an error
    call(|e| i64::from(unsafe { sys::vrs_log_to(levels.map_or(NONE, text), Some(log_record), Some(log_done), ctx, e) })).map(drop)
}

/// Options of [`audit_start`]. `key`: a private key for signed marks. `actor`: who the process works for, `None`: the user of the system.
#[derive(Debug, Clone, Default)]
pub struct Audit<'a> {
    pub key: Option<&'a str>,
    pub password: Option<&'a str>,
    pub actor: Option<&'a str>,
}
/// Writes from now on every change, signature, encryption and export of this process to a file, on the disk before the call returns.
pub fn audit_start(path: impl AsRef<Path>, o: &Audit) -> Result<()> {
    let p = path_text(path.as_ref())?;
    run(sys::VCOL_LOG_AUDIT_START, &Json::new().text("path", Some(p)).text("key", o.key).text("password", o.password).text("actor", o.actor).end()).map(drop)
}
/// Signs and closes the trail; an error if events are missing in it.
pub fn audit_stop() -> Result<()> {
    run(sys::VCOL_LOG_AUDIT_STOP, "").map(drop)
}
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Outcome {
    Ok,
    Denied,
    Error,
}
/// An event of the program itself. An error means that it is not on the disk. `actor` `None`: the one of [`audit_start`].
pub fn audit_event(actor: Option<&str>, action: &str, resource: &str, outcome: Outcome, meta: &[(&str, Field)]) -> Result<()> {
    let mut m = Json::new();
    for (k, v) in meta {
        m = match v {
            Field::Text(t) => m.text(k, Some(*t)),
            Field::Int(x) => m.raw(k, &x.to_string()),
            Field::Uint(x) if *x > i64::MAX as u64 => m.text(k, Some(&x.to_string())),
            Field::Uint(x) => m.raw(k, &x.to_string()),
            Field::Float(x) if !x.is_finite() => m.raw(k, "null"),
            Field::Float(x) => m.raw(k, &format!("{x:?}")),
            Field::Bool(x) => m.raw(k, if *x { "true" } else { "false" }),
        };
    }
    let how = match outcome {
        Outcome::Ok => "ok",
        Outcome::Denied => "denied",
        Outcome::Error => "error",
    };
    let j = Json::new().text("actor", actor).text("action", Some(action)).text("resource", Some(resource)).text("outcome", Some(how)).raw("meta", &m.end());
    run(sys::VCOL_LOG_AUDIT_EVENT, &j.end()).map(drop)
}
/// Signs now -> the newest mark. Keep it on another machine.
pub fn audit_sign() -> Result<String> {
    run(sys::VCOL_LOG_AUDIT_SIGN, "")
}
/// Checks an audit file -> JSON; its member `good` says whether the chain is whole. `keys`: files with public keys for the marks.
pub fn audit_verify(path: impl AsRef<Path>, keys: &[&str]) -> Result<String> {
    let mut l = "[".to_string();
    for (k, v) in keys.iter().enumerate() {
        if k > 0 {
            l.push(',');
        }
        quote(&mut l, v);
    }
    l.push(']');
    run(sys::VCOL_LOG_AUDIT_VERIFY, &Json::new().text("path", Some(path_text(path.as_ref())?)).raw("keys", &l).end())
}

/// A report when the process crashes: into a file, or to stderr. The handler of Rust for stack overflows is called after it. `VCOL_CRASH` alone is refused in Rust programs,
/// because that handler is there already.
pub fn crash_to(path: Option<&Path>) -> Result<()> {
    let p = path.map(path_text).transpose()?;
    run(sys::VCOL_LOG_CRASH_ON, &Json::new().text("path", p).end()).map(drop)
}
/// Puts back the handlers that were there before.
pub fn crash_off() -> Result<()> {
    run(sys::VCOL_LOG_CRASH_OFF, "").map(drop)
}
