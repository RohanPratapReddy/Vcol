//! Database files: many databases and tables in one `.vcol` file, with SQL, document and key commands. All of it is done by the C library; this module only carries values.

use std::ffi::CStr;
use std::fmt;
use std::marker::PhantomData;
use std::os::raw::{c_char, c_int};
use std::ptr;
use std::slice;
use std::sync::atomic::{AtomicI32, Ordering};
use std::sync::mpsc::{channel, RecvTimeoutError, Sender};
use std::sync::Arc;
use std::thread::JoinHandle;
use std::time::{Duration, Instant};
use vcol_sys as sys;
use vcol_sys::{VdbCell, VrsErr, VrsStr, WJBuf};

/// An error of a database file; `code` is one of the `VU_E_` numbers of the C library.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DbError {
    pub code: i32,
    pub message: String,
}
impl DbError {
    /// Another program holds the lock: the same call may work later.
    pub fn is_busy(&self) -> bool {
        self.code == -6
    }
    /// Another writer changed the same rows: begin again.
    pub fn is_conflict(&self) -> bool {
        self.code == -12
    }
}
impl fmt::Display for DbError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.message)
    }
}
impl std::error::Error for DbError {}
impl From<DbError> for crate::VcolError {
    fn from(e: DbError) -> Self {
        crate::VcolError(e.message)
    }
}
pub type Result<T> = std::result::Result<T, DbError>;

fn bad(message: &str) -> DbError {
    DbError { code: -1, message: message.to_string() }
}
pub(crate) fn text(s: &str) -> VrsStr {
    bytes(s.as_bytes())
}
pub(crate) fn bytes(b: &[u8]) -> VrsStr {
    VrsStr { p: b.as_ptr(), n: b.len() }
}
pub(crate) const NONE: VrsStr = VrsStr { p: ptr::null(), n: 0 };

/// Calls into the library with room for its error.
pub(crate) fn call(f: impl FnOnce(*mut VrsErr) -> i64) -> Result<i64> {
    let mut e = VrsErr { code: 0, message: [0; 508] };
    let rc = f(&mut e);
    if rc < 0 {
        let m = unsafe { CStr::from_ptr(e.message.as_ptr()) }.to_string_lossy().into_owned();
        return Err(DbError { code: rc as i32, message: if m.is_empty() { "vcol error".to_string() } else { m } });
    }
    Ok(rc)
}
pub(crate) struct Buf(pub(crate) WJBuf);
impl Buf {
    pub(crate) fn new() -> Self {
        Buf(WJBuf { p: ptr::null_mut(), n: 0, cap: 0 })
    }
    pub(crate) fn get(&self) -> &[u8] {
        if self.0.p.is_null() {
            return &[];
        }
        unsafe { slice::from_raw_parts(self.0.p, self.0.n as usize) }
    }
    pub(crate) fn json(&self) -> String {
        String::from_utf8_lossy(self.get()).into_owned()
    }
}
impl Drop for Buf {
    fn drop(&mut self) {
        unsafe { sys::vrs_bytes_free(&mut self.0) }
    }
}

/// A value of a result, or a parameter. Decimals, dates and JSON are text, exactly as they are kept.
#[derive(Debug, Clone, PartialEq)]
pub enum Value {
    Null,
    Bool(bool),
    Int(i64),
    Float(f64),
    Decimal(String),
    Date(String),
    Text(String),
    Bytes(Vec<u8>),
    Json(String),
}
macro_rules! into_value {
    ($($t:ty => $f:expr),*) => { $(impl From<$t> for Value { fn from(v: $t) -> Self { $f(v) } })* };
}
into_value!(bool => Value::Bool, i64 => Value::Int, f64 => Value::Float, String => Value::Text, Vec<u8> => Value::Bytes,
    i32 => |v| Value::Int(i64::from(v)), u32 => |v| Value::Int(i64::from(v)), &str => |v: &str| Value::Text(v.to_string()), &[u8] => |v: &[u8]| Value::Bytes(v.to_vec()));
impl<T: Into<Value>> From<Option<T>> for Value {
    fn from(v: Option<T>) -> Self {
        v.map_or(Value::Null, Into::into)
    }
}
impl Value {
    fn cell(&self) -> VdbCell {
        let mut c = VdbCell { kind: sys::VDB_T_NULL, i: 0, f: 0.0, p: ptr::null(), n: 0 };
        let mut put = |kind: c_int, b: &[u8]| {
            c.kind = kind;
            c.p = b.as_ptr() as *const c_char;
            c.n = b.len() as u64;
        };
        match self {
            Value::Null => {}
            Value::Bool(v) => {
                c.kind = sys::VDB_T_BOOL;
                c.i = i64::from(*v);
            }
            Value::Int(v) => {
                c.kind = sys::VDB_T_INT;
                c.i = *v;
            }
            Value::Float(v) => {
                c.kind = sys::VDB_T_FLOAT;
                c.f = *v;
            }
            Value::Decimal(s) => put(sys::VDB_T_DECIMAL, s.as_bytes()),
            Value::Date(s) => put(sys::VDB_T_DATE, s.as_bytes()),
            Value::Text(s) => put(sys::VDB_T_TEXT, s.as_bytes()),
            Value::Bytes(b) => put(sys::VDB_T_BYTES, b),
            Value::Json(s) => put(sys::VDB_T_JSON, s.as_bytes()),
        }
        c
    }
    fn of(c: &VdbCell) -> Value {
        let b = if c.p.is_null() { &[] } else { unsafe { slice::from_raw_parts(c.p as *const u8, c.n as usize) } };
        let s = || String::from_utf8_lossy(b).into_owned();
        match c.kind {
            sys::VDB_T_BOOL => Value::Bool(c.i != 0),
            sys::VDB_T_INT => Value::Int(c.i),
            sys::VDB_T_FLOAT => Value::Float(c.f),
            sys::VDB_T_DECIMAL => Value::Decimal(s()),
            sys::VDB_T_DATE => Value::Date(s()),
            sys::VDB_T_TEXT => Value::Text(s()),
            sys::VDB_T_BYTES => Value::Bytes(b.to_vec()),
            sys::VDB_T_JSON => Value::Json(s()),
            _ => Value::Null,
        }
    }
}

/// The answer of a command; an iterator over its rows.
pub struct Rows {
    p: *mut sys::VdbResult,
    at: u64,
}
unsafe impl Send for Rows {}
impl Rows {
    pub fn columns(&self) -> Vec<String> {
        (0..unsafe { sys::vdb_result_cols(self.p) }).map(|k| unsafe { CStr::from_ptr(sys::vdb_result_name(self.p, k)) }.to_string_lossy().into_owned()).collect()
    }
    /// Rows of the whole answer.
    pub fn count_all(&self) -> u64 {
        unsafe { sys::vdb_result_rows(self.p) }
    }
    /// Rows added, changed or removed.
    pub fn changed(&self) -> u64 {
        unsafe { sys::vdb_result_changed(self.p) }
    }
    pub fn last_id(&self) -> i64 {
        unsafe { sys::vdb_result_last_id(self.p) }
    }
    /// What the command did not do as its words say, or "".
    pub fn notice(&self) -> String {
        unsafe { CStr::from_ptr(sys::vdb_result_notice(self.p)) }.to_string_lossy().into_owned()
    }
}
impl Iterator for Rows {
    type Item = Vec<Value>;
    fn next(&mut self) -> Option<Vec<Value>> {
        if self.at >= self.count_all() {
            return None;
        }
        let n = unsafe { sys::vdb_result_cols(self.p) };
        let mut row = Vec::with_capacity(n as usize);
        for k in 0..n {
            let c = unsafe { sys::vdb_result_cell(self.p, self.at, k) }; // lasts until the next call
            assert!(!c.is_null(), "vcol: out of memory");
            row.push(Value::of(unsafe { &*c }));
        }
        self.at += 1;
        Some(row)
    }
    fn size_hint(&self) -> (usize, Option<usize>) {
        let n = (self.count_all() - self.at) as usize;
        (n, Some(n))
    }
}
impl Drop for Rows {
    fn drop(&mut self) {
        unsafe { sys::vdb_result_free(self.p) }
    }
}

/// How a file is opened. The default: it must exist, is written to, and every commit is on the disk when the call returns.
#[derive(Debug, Clone, Default)]
pub struct DbOptions {
    pub create: bool,
    pub read_only: bool,
    pub no_companion: bool,
    /// With a WAL: a power cut may take the last commits.
    pub normal: bool,
    /// Old values of UPDATE and DELETE leave the file with every change, not once when it is idle or closed. Slow on large tables.
    pub purge_now: bool,
    /// For so many days what a change deletes or replaces can be got back, as with `Change::keep_days`; at most 3,650,000. 0: off.
    pub keep_days: u32,
    /// For the writers' lock, 0: ten seconds.
    pub wait_ms: u32,
    /// For one command, 0: 256 MiB.
    pub memory: u64,
    pub database: Option<String>,
}

/// Ends the command that runs, from another thread. It stays set until `clear`.
#[derive(Clone)]
pub struct Stop(Arc<AtomicI32>);
impl Stop {
    pub fn set(&self) {
        self.0.store(1, Ordering::Relaxed)
    }
    pub fn clear(&self) {
        self.0.store(0, Ordering::Relaxed)
    }
}

/// A file with many databases and tables. `&mut self`: a transaction belongs to the handle, so threads that write open one each.
pub struct Db {
    p: *mut sys::Vdb,
    stop: Arc<AtomicI32>,
}
unsafe impl Send for Db {}
impl Drop for Db {
    fn drop(&mut self) {
        unsafe { sys::vrs_close(self.p, ptr::null_mut()) };
    }
}

impl Db {
    pub fn open(path: &str, o: &DbOptions) -> Result<Db> {
        let flags: i32 = [(o.create, sys::VRS_CREATE), (o.read_only, sys::VRS_READ_ONLY), (o.no_companion, sys::VRS_NO_COMPANION), (o.normal, sys::VRS_NORMAL), (o.purge_now, sys::VRS_PURGE_NOW)].iter().filter(|f| f.0).map(|f| f.1).sum::<i32>() | (o.keep_days.min(3_650_000) as i32) << sys::VRS_KEEP_DAYS;
        let mut p = ptr::null_mut();
        call(|e| i64::from(unsafe { sys::vrs_open(text(path), o.wait_ms, flags, &mut p, e) }))?;
        let mut d = Db { p, stop: Arc::new(AtomicI32::new(0)) };
        unsafe { sys::vrs_limits(p, o.memory, d.stop.as_ptr()) };
        if let Some(name) = &o.database {
            d.use_database(name)?;
        }
        Ok(d)
    }
    /// Closes and says whether that worked; dropping does the same without a word. An open transaction is rolled back.
    pub fn close(self) -> Result<()> {
        let d = std::mem::ManuallyDrop::new(self);
        let stop = unsafe { ptr::read(&d.stop) }; // lives until the library is done
        let r = call(|e| i64::from(unsafe { sys::vrs_close(d.p, e) })).map(|_| ());
        drop(stop);
        r
    }
    pub fn stopper(&self) -> Stop {
        Stop(self.stop.clone())
    }

    fn go(&mut self, what: i32, a: Option<&str>, b: Option<&str>) -> Result<(i64, String)> {
        let mut o = Buf::new();
        let n = call(|e| unsafe { sys::vrs_do(self.p, what, a.map_or(NONE, text), b.map_or(NONE, text), &mut o.0, e) })?;
        Ok((n, o.json()))
    }
    fn done(&mut self, what: i32, a: Option<&str>, b: Option<&str>) -> Result<()> {
        self.go(what, a, b).map(|_| ())
    }
    /// The database in which the names of tables are looked up.
    pub fn use_database(&mut self, name: &str) -> Result<()> {
        self.done(sys::VDB_DO_USE, Some(name), None)
    }
    pub fn begin(&mut self) -> Result<()> {
        self.done(sys::VDB_DO_BEGIN, None, None)
    }
    /// Takes the writers' lock now, so the commit cannot conflict.
    pub fn begin_now(&mut self) -> Result<()> {
        self.done(sys::VDB_DO_BEGIN_NOW, None, None)
    }
    pub fn commit(&mut self) -> Result<()> {
        self.done(sys::VDB_DO_COMMIT, None, None)
    }
    pub fn rollback(&mut self) -> Result<()> {
        self.done(sys::VDB_DO_ROLLBACK, None, None)
    }
    pub fn savepoint(&mut self, name: &str) -> Result<()> {
        self.done(sys::VDB_DO_SAVEPOINT, Some(name), None)
    }
    pub fn rollback_to(&mut self, name: &str) -> Result<()> {
        self.done(sys::VDB_DO_ROLLBACK, Some(name), None)
    }
    pub fn release(&mut self, name: &str) -> Result<()> {
        self.done(sys::VDB_DO_RELEASE, Some(name), None)
    }
    pub fn create_database(&mut self, name: &str, settings: Option<&str>) -> Result<()> {
        self.done(sys::VDB_DO_CREATE_DB, Some(name), settings)
    }
    pub fn rename_database(&mut self, name: &str, to: &str) -> Result<()> {
        self.done(sys::VDB_DO_RENAME_DB, Some(name), Some(to))
    }
    pub fn drop_database(&mut self, name: &str) -> Result<()> {
        self.done(sys::VDB_DO_DROP_DB, Some(name), None)
    }
    /// Small commits go to a log first, with one flush.
    pub fn wal(&mut self, on: bool) -> Result<()> {
        self.done(if on { sys::VDB_DO_WAL_ON } else { sys::VDB_DO_WAL_OFF }, None, None)
    }
    /// Triggers, functions, procedures and scripts: `{"revision","approved","hash","objects":[..]}`. `texts`: with what they say.
    pub fn programs(&mut self, texts: bool) -> Result<String> {
        self.go(sys::VDB_DO_CODE_LIST, texts.then_some("text"), None).map(|r| r.1)
    }
    /// They may run on this computer. `hash`: the one of the list that was shown.
    pub fn approve_programs(&mut self, hash: &str) -> Result<()> {
        self.done(sys::VDB_DO_CODE_APPROVE, Some(hash), None)
    }
    /// A `CREATE [OR REPLACE]` command. `revision`: of the list it was made from, `None`: whichever.
    pub fn save_program(&mut self, text: &str, revision: Option<u64>) -> Result<()> {
        self.done(sys::VDB_DO_CODE_PUT, Some(text), revision.map(|r| r.to_string()).as_deref())
    }
    pub fn drop_program(&mut self, kind: &str, name: &str) -> Result<()> {
        self.done(sys::VDB_DO_CODE_DROP, Some(kind), Some(name))
    }
    /// Looks for mistakes: `{"ok":true,..}` or `{"ok":false,"line","column","length","message"}`. Nothing is saved, nothing runs.
    pub fn check_program(&mut self, text: &str) -> Result<String> {
        self.go(sys::VDB_DO_CODE_CHECK, Some(text), None).map(|r| r.1)
    }
    /// The text of a program, or of many commands, for an editor: words, all mistakes, the parts of the head, places of the commands, and what they name that is not there.
    pub fn look_at_program(&mut self, text: &str) -> Result<String> {
        self.go(sys::VDB_DO_CODE_LOOK, Some(text), None).map(|r| r.1)
    }
    /// `{"text"}`: the program with other settings, a JSON object with name, time, events, columns, table, each, condition, parameters, returns or body. Nothing is saved.
    pub fn set_program(&mut self, text: &str, settings: &str) -> Result<String> {
        self.go(sys::VDB_DO_CODE_SET, Some(text), Some(settings)).map(|r| r.1)
    }
    /// What is different from the state that was approved last on this computer.
    pub fn program_changes(&mut self) -> Result<String> {
        self.go(sys::VDB_DO_CODE_CHANGES, None, None).map(|r| r.1)
    }
    /// Where programs name a table, function, procedure or script.
    pub fn program_uses(&mut self, kind: &str, name: &str) -> Result<String> {
        self.go(sys::VDB_DO_CODE_USES, Some(kind), Some(name)).map(|r| r.1)
    }
    /// `{"kind","name","to": the new name,"off": true or false}` as one change.
    pub fn alter_program(&mut self, spec: &str, revision: Option<u64>) -> Result<()> {
        self.done(sys::VDB_DO_CODE_ALTER, Some(spec), revision.map(|r| r.to_string()).as_deref())
    }
    /// `CREATE` commands of programs, one after the other: all of them, or none.
    pub fn import_programs(&mut self, text: &str, revision: Option<u64>) -> Result<()> {
        self.done(sys::VDB_DO_CODE_IMPORT, Some(text), revision.map(|r| r.to_string()).as_deref())
    }
    /// `GRANT` and `REVOKE`, one after the other as one change: all of them, or none.
    pub fn change_rights(&mut self, text: &str, revision: Option<u64>) -> Result<()> {
        self.done(sys::VDB_DO_CODE_RIGHTS, Some(text), revision.map(|r| r.to_string()).as_deref())
    }
    /// A test run: until `end_trial` nothing is saved, whatever the commands say about transactions.
    pub fn begin_trial(&mut self) -> Result<()> {
        self.done(sys::VDB_DO_TRIAL, Some("on"), None)
    }
    /// Takes everything back, and gives the `COMMIT`s and the triggers `AFTER COMMIT` that were not done.
    pub fn end_trial(&mut self) -> Result<String> {
        self.go(sys::VDB_DO_TRIAL, None, None).map(|r| r.1)
    }
    /// Starts and guides a run that stops at breakpoints and goes on step by step; ask and answer: `vdb_code_step` in `db.h`.
    pub fn step(&mut self, ask: &str) -> Result<String> {
        self.go(sys::VDB_DO_CODE_STEP, Some(ask), None).map(|r| r.1)
    }
    /// Commands that are written and run in the `.qvcol` itself: save, add, get, list, drop, clear, run, again; ask and answer: `vdb_code_text` in `db.h`.
    pub fn texts(&mut self, ask: &str) -> Result<String> {
        self.go(sys::VDB_DO_CODE_TEXT, Some(ask), None).map(|r| r.1)
    }
    /// Saves, reads, lists, renames and drops saved views of blocks; ask and answer: `vdb_code_sheet` in `db.h`.
    pub fn sheet(&mut self, ask: &str) -> Result<String> {
        self.go(sys::VDB_DO_CODE_SHEET, Some(ask), None).map(|r| r.1)
    }
    /// For files with `SET RIGHTS passwords`.
    pub fn login(&mut self, name: &str, password: &str) -> Result<()> {
        self.done(sys::VDB_DO_LOGIN, Some(name), Some(password))
    }
    pub fn logout(&mut self) -> Result<()> {
        self.done(sys::VDB_DO_LOGIN, None, None)
    }
    pub fn checkpoint(&mut self) -> Result<()> {
        self.done(sys::VDB_DO_CHECKPOINT, None, None)
    }
    pub fn vacuum(&mut self) -> Result<()> {
        self.done(sys::VDB_DO_VACUUM, None, None)
    }
    pub fn fold(&mut self, table: &str) -> Result<()> {
        self.done(sys::VDB_DO_FOLD, Some(table), None)
    }
    /// A table as a file of its own, for `Table::open`.
    pub fn to_plain(&mut self, table: &str, path: &str) -> Result<()> {
        self.done(sys::VDB_DO_TO_PLAIN, Some(table), Some(path))
    }
    /// JSON.
    pub fn state(&mut self) -> Result<String> {
        self.go(sys::VDB_DO_STATE, None, None).map(|r| r.1)
    }
    /// JSON.
    pub fn databases(&mut self) -> Result<String> {
        self.go(sys::VDB_DO_DATABASES, None, None).map(|r| r.1)
    }
    /// JSON.
    pub fn tables(&mut self) -> Result<String> {
        self.go(sys::VDB_DO_TABLES, None, None).map(|r| r.1)
    }
    /// Every rule on every row: how many rows break one, and which (JSON).
    pub fn verify(&mut self, table: Option<&str>) -> Result<(i64, String)> {
        self.go(sys::VDB_DO_VERIFY, table, None)
    }

    /// One SQL command. Values belong into `params`, never into the text.
    pub fn exec(&mut self, sql: &str, params: &[Value]) -> Result<Rows> {
        let cells: Vec<VdbCell> = params.iter().map(Value::cell).collect();
        let mut p = ptr::null_mut();
        call(|e| i64::from(unsafe { sys::vrs_exec(self.p, text(sql), cells.as_ptr(), cells.len() as u32, &mut p, e) }))?;
        Ok(Rows { p, at: 0 })
    }
    /// One document command as Extended JSON, e.g. `{"find":"orders","filter":{}}` -> its reply.
    pub fn doc(&mut self, command: &str) -> Result<String> {
        let mut o = Buf::new();
        call(|e| i64::from(unsafe { sys::vrs_doc(self.p, text(command), &mut o.0, e) }))?;
        Ok(o.json())
    }
    /// Uses the file for key commands, until the `Keys` is closed or dropped. `memory`: for decoded values, 0: 256 MiB.
    pub fn keys(&mut self, sync: KeySync, memory: u64) -> Result<Keys<'_>> {
        let mut s = ptr::null_mut();
        call(|e| i64::from(unsafe { sys::vrs_key_open(self.p, sync as i32, memory, &mut s, e) }))?;
        let h = Handle(s);
        let (end, ends) = channel::<()>();
        let tick = std::thread::spawn(move || {
            let h = h;
            while ends.recv_timeout(Duration::from_millis(100)) == Err(RecvTimeoutError::Timeout) {
                unsafe { sys::vrs_key_tick(h.0, ptr::null_mut()) }; // an error comes again with the next flush
            }
        });
        Ok(Keys { s, end: Some(end), tick: Some(tick), stop: self.stop.clone(), db: PhantomData })
    }
}

/// A dump into a database file, all of it or nothing -> a report (JSON). `options`: JSON or "", see `goport.h`.
pub fn import_dump(dump: &str, dst: &str, options: &str) -> Result<String> {
    let mut o = Buf::new();
    call(|e| i64::from(unsafe { sys::vrs_import(text(dump), text(dst), text(options), &mut o.0, e) }))?;
    Ok(o.json())
}
/// A file as a dump -> a report (JSON).
pub fn export_dump(src: &str, dump: &str, options: &str) -> Result<String> {
    let mut o = Buf::new();
    call(|e| i64::from(unsafe { sys::vrs_export(text(src), text(dump), text(options), &mut o.0, e) }))?;
    Ok(o.json())
}
/// One state of the whole file, while others go on.
pub fn backup(path: &str, dst: &str) -> Result<()> {
    call(|e| i64::from(unsafe { sys::vrs_backup(text(path), text(dst), e) })).map(|_| ())
}

/// When changes of key commands are written.
#[repr(i32)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum KeySync {
    /// Every command is a commit; other programs may write to the keys.
    Each = 0,
    /// The keys are held; an answer comes after its commit.
    Always = 1,
    /// The keys are held; a crash takes the last second.
    EverySec = 2,
    /// The keys are held; written by `flush` and `close`.
    No = 3,
}

/// An answer to a key command. `Error`: one that begins with -, such as WRONGTYPE.
#[derive(Debug, Clone, PartialEq)]
pub enum Reply {
    Nil,
    Status(String),
    Error(String),
    Int(i64),
    Double(f64),
    Bool(bool),
    Bulk(Vec<u8>),
    Array(Vec<Reply>),
    Map(Vec<(Reply, Reply)>),
}

struct Handle(*mut sys::VdbKeys);
unsafe impl Send for Handle {}

/// The key side of a file; sessions come from `connect` and may be used in other threads.
pub struct Keys<'a> {
    s: *mut sys::VdbKeys,
    end: Option<Sender<()>>,
    tick: Option<JoinHandle<()>>,
    stop: Arc<AtomicI32>,
    db: PhantomData<&'a mut Db>,
}
unsafe impl Send for Keys<'_> {}
unsafe impl Sync for Keys<'_> {} // the library has a lock of its own for the sessions of one VdbKeys
impl Keys<'_> {
    pub fn connect(&self) -> KeyConn<'_> {
        KeyConn { c: unsafe { sys::vdb_key_connect(self.s) }, mail: Vec::new(), of: PhantomData }
    }
    /// Writes what is not written yet.
    pub fn flush(&self) -> Result<()> {
        call(|e| i64::from(unsafe { sys::vrs_key_flush(self.s, e) })).map(|_| ())
    }
    /// Ends commands that wait, from another thread, until `clear`.
    pub fn stopper(&self) -> Stop {
        Stop(self.stop.clone())
    }
    fn end(&mut self) {
        self.end.take();
        if let Some(t) = self.tick.take() {
            let _ = t.join();
        }
    }
    /// Writes and closes. After an error everything that was not written is lost; `flush` before it can be tried again.
    pub fn close(mut self) -> Result<()> {
        self.shut()
    }
    fn shut(&mut self) -> Result<()> {
        self.end();
        if self.s.is_null() {
            return Ok(());
        }
        let r = call(|e| i64::from(unsafe { sys::vrs_key_close(self.s, e) })).map(|_| ());
        if r.is_err() {
            unsafe { sys::vdb_key_abandon(self.s) };
        }
        self.s = ptr::null_mut();
        r
    }
}
impl Drop for Keys<'_> {
    fn drop(&mut self) {
        let _ = self.shut();
    }
}

/// One session: SELECT, MULTI, WATCH and SUBSCRIBE belong to it.
pub struct KeyConn<'a> {
    c: *mut sys::VdbKeyConn,
    mail: Vec<Reply>,
    of: PhantomData<&'a ()>,
}
unsafe impl Send for KeyConn<'_> {}
impl Drop for KeyConn<'_> {
    fn drop(&mut self) {
        unsafe { sys::vdb_key_leave(self.c) }
    }
}
impl KeyConn<'_> {
    /// One command. A command that waits, such as BLPOP, does so in this call.
    pub fn run<W: AsRef<[u8]>>(&mut self, words: &[W]) -> Result<Reply> {
        let w: Vec<VrsStr> = words.iter().map(|w| bytes(w.as_ref())).collect();
        let mut o = Buf::new();
        call(|e| i64::from(unsafe { sys::vrs_key(self.c, w.as_ptr(), w.len() as u32, &mut o.0, e) }))?;
        let mut b = o.get();
        if b.is_empty() {
            return Ok(Reply::Nil); // CLIENT REPLY OFF
        }
        let first = resp(&mut b).ok_or_else(|| bad("bad answer"))?;
        self.keep(b)?; // SUBSCRIBE a b: an answer for each
        Ok(first)
    }
    fn keep(&mut self, mut b: &[u8]) -> Result<()> {
        while !b.is_empty() {
            self.mail.push(resp(&mut b).ok_or_else(|| bad("bad answer"))?);
        }
        Ok(())
    }
    /// The next message of the channels this session has subscribed to; `None` when `wait` is over.
    pub fn receive(&mut self, wait: Duration) -> Result<Option<Reply>> {
        let until = Instant::now() + wait;
        loop {
            if self.mail.is_empty() {
                let mut o = Buf::new();
                unsafe { sys::vdb_key_mail(self.c, &mut o.0) };
                self.keep(o.get())?;
            }
            if !self.mail.is_empty() {
                return Ok(Some(self.mail.remove(0)));
            }
            let left = until.saturating_duration_since(Instant::now());
            if left.is_zero() {
                return Ok(None);
            }
            std::thread::sleep(left.min(Duration::from_millis(5)));
        }
    }
}

/// One value of the protocol RESP, version 2 or 3.
fn resp(b: &mut &[u8]) -> Option<Reply> {
    let end = b.windows(2).position(|w| w == b"\r\n")?;
    let (kind, line) = (*b.first()?, String::from_utf8_lossy(b.get(1..end)?).into_owned());
    *b = &b[end + 2..];
    Some(match kind {
        b'+' | b'(' => Reply::Status(line),
        b'-' => Reply::Error(line),
        b'_' => Reply::Nil,
        b'#' => Reply::Bool(line == "t"),
        b',' => Reply::Double(line.parse().ok()?),
        b':' => Reply::Int(line.parse().ok()?),
        _ => {
            let n: i64 = line.parse().ok()?;
            if n < 0 {
                return Some(Reply::Nil);
            }
            let n = n as usize;
            match kind {
                b'$' | b'=' | b'!' => {
                    let v = b.get(..n)?.to_vec();
                    *b = b.get(n + 2..)?;
                    if kind == b'!' {
                        Reply::Error(String::from_utf8_lossy(&v).into_owned())
                    } else {
                        Reply::Bulk(v)
                    }
                }
                b'*' | b'~' | b'>' => Reply::Array((0..n).map(|_| resp(b)).collect::<Option<_>>()?),
                b'%' | b'|' => Reply::Map((0..n).map(|_| Some((resp(b)?, resp(b)?))).collect::<Option<_>>()?),
                _ => return None,
            }
        }
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    struct Dir(std::path::PathBuf);
    impl Dir {
        fn new(name: &str) -> Dir {
            let p = std::env::temp_dir().join(format!("vcol_rs_db_{}_{}", name, std::process::id()));
            std::fs::create_dir_all(&p).unwrap();
            Dir(p)
        }
        fn at(&self, f: &str) -> String {
            self.0.join(f).to_str().unwrap().to_string()
        }
    }
    impl Drop for Dir {
        fn drop(&mut self) {
            let _ = std::fs::remove_dir_all(&self.0);
        }
    }
    fn create(p: &str) -> Db {
        Db::open(p, &DbOptions { create: true, ..Default::default() }).unwrap()
    }

    #[test]
    fn sql() {
        let t = Dir::new("sql");
        let p = t.at("d.vcol");
        let mut d = create(&p);
        d.exec("CREATE TABLE t (id serial PRIMARY KEY, name text, price numeric(10,2), ok boolean, f double precision, day date, raw bytea, doc json)", &[]).unwrap();
        let v = vec![Value::from("ü\n'x"), Value::Decimal("12.50".into()), true.into(), 0.1.into(), Value::Date("2026-12-24".into()), Value::Bytes(vec![0, 255, 1]), Value::Json(r#"{"a":[1,2]}"#.into())];
        let r = d.exec("INSERT INTO t (name, price, ok, f, day, raw, doc) VALUES ($1,$2,$3,$4,$5,$6,$7), (NULL,NULL,NULL,NULL,NULL,NULL,NULL)", &v).unwrap();
        assert_eq!((r.changed(), r.last_id()), (2, 2));
        let r = d.exec("SELECT * FROM t ORDER BY id", &[]).unwrap();
        assert_eq!(r.columns()[..2], ["id", "name"]);
        let rows: Vec<_> = r.collect();
        assert_eq!((rows.len(), &rows[0][0], &rows[0][1..], &rows[1][1]), (2, &Value::Int(1), &v[..], &Value::Null));
        d.begin().unwrap();
        d.exec("DELETE FROM t", &[]).unwrap();
        d.rollback().unwrap();
        assert_eq!(d.exec("SELECT count(*) FROM t", &[]).unwrap().next().unwrap(), [Value::Int(2)]);
        let e = d.exec("INSERT INTO t (id) VALUES (1)", &[]).err().unwrap();
        assert!(e.code < 0 && !e.message.is_empty(), "{e:?}");
        assert!(d.exec("SELECT 1\0", &[]).is_err());
        d.exec("CREATE TABLE big (n bigint)", &[]).unwrap();
        d.exec("INSERT INTO big WITH RECURSIVE s(n) AS (SELECT 1 UNION ALL SELECT n + 1 FROM s WHERE n < 10000) SELECT n FROM s", &[]).unwrap();
        let stop = d.stopper();
        let (s, began) = (stop.clone(), Instant::now());
        let t2 = std::thread::spawn(move || {
            std::thread::sleep(Duration::from_millis(50));
            s.set();
        });
        assert!(d.exec("SELECT count(*) FROM big a, big b, big c WHERE a.n + b.n = c.n * 2 + 1", &[]).is_err());
        assert!(began.elapsed() < Duration::from_secs(10));
        t2.join().unwrap();
        stop.clear();
        assert!(d.check_program("CREATE FUNCTION f() RETURNS int BEGIN RETURN 1; END").unwrap().contains("\"ok\":true"));
        assert!(d.look_at_program("SELECT x FROM nowhere").unwrap().contains("\"name\":\"nowhere\""));
        assert!(d.set_program("CREATE FUNCTION f() RETURNS int BEGIN RETURN 1; END", "{\"name\":\"g\"}").unwrap().contains("FUNCTION g()"));
        assert!(d.program_changes().unwrap().contains("\"objects\":[]") && d.program_uses("table", "t").unwrap().contains("\"uses\":[]"));
        d.texts("{\"do\":\"save\",\"text\":\"SELECT 7; SELECT 8\"}").unwrap();
        assert!(d.texts("{\"do\":\"run\"}").unwrap().contains("\"ok\":true,\"done\":2"));
        assert!(d.texts("{\"do\":\"get\"}").unwrap().contains("SELECT 8"));
        d.texts("{\"do\":\"drop\"}").unwrap();
        assert!(d.sheet("{\"do\":\"list\"}").unwrap().contains("\"sheets\":[]"));
        assert!(d.alter_program("{}", None).is_err() && d.import_programs("SELECT 1", None).is_err() && d.change_rights("GRANT select ON * TO nobody", None).is_err());
        d.begin_trial().unwrap();
        assert_eq!(d.end_trial().unwrap(), "{\"not_done\":[]}");
        assert!(d.step("{\"do\":\"start\",\"text\":\"SELECT 7\",\"ms\":5000}").unwrap().contains("\"rows\":[[7]]"));
        assert!(d.programs(true).unwrap().contains("\"objects\":[]"));
        assert!(d.approve_programs("00").is_err() && d.drop_program("function", "f").is_err() && d.login("a", "b").is_err());
        d.logout().unwrap();
        assert_eq!(d.verify(None).unwrap().0, 0);
        d.to_plain("t", &t.at("plain.vcol")).unwrap();
        assert_eq!(crate::Table::open(t.at("plain.vcol")).unwrap().rows(), 2);
        d.close().unwrap();
        backup(&p, &t.at("copy.vcol")).unwrap();
        export_dump(&p, &t.at("d.sql"), r#"{"kind":"postgres"}"#).unwrap();
        import_dump(&t.at("d.sql"), &t.at("again.vcol"), "").unwrap();
        assert!(import_dump(&t.at("d.sql"), &t.at("no.vcol"), r#"{"kind":"oracle"}"#).unwrap_err().message.contains("oracle"));
        assert_eq!(Db::open(&t.at("none.vcol"), &DbOptions::default()).err().unwrap().code, -2);
    }

    #[test]
    fn doc() {
        let t = Dir::new("doc");
        let mut d = create(&t.at("d.vcol"));
        d.doc(r#"{"insert":"o","documents":[{"_id":1,"a":"x"},{"_id":2,"a":"y"}]}"#).unwrap();
        let s = d.doc(r#"{"find":"o","filter":{"a":"y"}}"#).unwrap();
        assert!(s.contains(r#""y""#) && !s.contains(r#""x""#), "{s}");
        assert!(d.doc(r#"{"nothing":1}"#).is_err());
    }

    #[test]
    fn keys() {
        for mode in [KeySync::Each, KeySync::Always, KeySync::EverySec, KeySync::No] {
            let t = Dir::new(&format!("keys{}", mode as i32));
            let p = t.at("d.vcol");
            let mut d = create(&p);
            let r = d.keys(mode, 0).unwrap();
            let bulk = |s: &str| Reply::Bulk(s.into());
            {
                let (mut a, mut b) = (r.connect(), r.connect());
                assert_eq!(a.run(&[&b"SET"[..], b"k", &[0, 255]]).unwrap(), Reply::Status("OK".into()));
                assert_eq!(b.run(&["GET", "k"]).unwrap(), Reply::Bulk(vec![0, 255]));
                assert!(matches!(b.run(&["LPUSH", "k", "1"]).unwrap(), Reply::Error(e) if e.starts_with("WRONGTYPE")));
                b.run(&["SUBSCRIBE", "c", "d"]).unwrap();
                a.run(&["PUBLISH", "c", "hello"]).unwrap();
                b.receive(Duration::from_secs(1)).unwrap();
                assert_eq!(b.receive(Duration::from_secs(1)).unwrap(), Some(Reply::Array(vec![bulk("message"), bulk("c"), bulk("hello")])));
                std::thread::scope(|s| {
                    let w = s.spawn(|| r.connect().run(&["BLPOP", "l", "10"]).unwrap());
                    std::thread::sleep(Duration::from_millis(30));
                    a.run(&["RPUSH", "l", "7"]).unwrap();
                    assert_eq!(w.join().unwrap(), Reply::Array(vec![bulk("l"), bulk("7")]));
                });
            }
            r.close().unwrap();
            d.close().unwrap();
            let mut d = Db::open(&p, &DbOptions::default()).unwrap();
            let r = d.keys(KeySync::Each, 0).unwrap();
            assert_eq!(r.connect().run(&["STRLEN", "k"]).unwrap(), Reply::Int(2));
        }
    }
}
