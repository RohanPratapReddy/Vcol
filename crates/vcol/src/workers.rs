//! The workers of the library: whole tasks in its own threads. The names of all tasks, of their options and results stand in `workers/workport.h`; both are JSON texts here, for
//! the JSON crate of your choice. When `main` returns, or
//! `std::process::exit` is called, everything that was started is done first; `abort` does not wait.
//!
//! [`spawn`] runs any closure as a task, so every call of this crate can be one, with its columns moved into it: nothing goes through JSON.
//!
//! ```no_run
//! let t = vcol::workers::start(r#"{"op":"append","path":"sales.vcol","rows":[{"id":7}]}"#)?;
//! println!("{}", t.wait()?); // or, in an async function: t.await?
//! # Ok::<(), vcol::db::DbError>(())
//! ```

use crate::db::{call, text, Buf, DbError, Result, NONE};
use std::any::Any;
use std::collections::HashMap;
use std::future::Future;
use std::panic::{catch_unwind, resume_unwind, AssertUnwindSafe};
use std::pin::Pin;
use std::sync::{Arc, Condvar, Mutex, MutexGuard, PoisonError};
use std::task::{Context, Poll, Waker};
use std::time::Duration;
use vcol_sys as sys;

/// The code of a task that was cancelled.
pub const CANCELLED: i32 = -1004;

struct Place<T = Result<String>> {
    now: Mutex<(Option<T>, Option<Waker>)>,
    there: Condvar,
}
impl<T> Default for Place<T> {
    fn default() -> Self {
        Place { now: Mutex::new((None, None)), there: Condvar::new() }
    }
}
impl<T> Place<T> {
    fn wait(&self) -> T {
        let mut now = lock(&self.now);
        loop {
            if let Some(r) = now.0.take() {
                return r;
            }
            now = self.there.wait(now).unwrap_or_else(PoisonError::into_inner);
        }
    }
    fn poll(&self, cx: &mut Context<'_>) -> Poll<T> {
        let mut now = lock(&self.now);
        match now.0.take() {
            Some(r) => Poll::Ready(r),
            None => {
                now.1 = Some(cx.waker().clone());
                Poll::Pending
            }
        }
    }
}
#[derive(Default)]
struct Open {
    tasks: HashMap<u64, Arc<Place>>,
    running: bool,
}
static OPEN: Mutex<Option<Open>> = Mutex::new(None);

fn lock<T>(m: &Mutex<T>) -> MutexGuard<'_, T> {
    m.lock().unwrap_or_else(PoisonError::into_inner)
}
fn run(what: i32, options: &str) -> Result<String> {
    let mut o = Buf::new();
    let t = if options.is_empty() { NONE } else { text(options) };
    call(|e| i64::from(unsafe { sys::vrs_work(what, t, &mut o.0, e) }))?;
    Ok(o.json())
}
/// The number behind a name that stands in front of all texts of a user.
fn number(j: &str, name: &str) -> Option<i64> {
    let at = j.find(name)? + name.len();
    let end = j[at..].find([',', '}']).map_or(j.len(), |n| at + n);
    j[at..end].trim().parse().ok()
}
/// A JSON text without its quotes -> what it says.
fn plain(s: &str) -> String {
    let mut o = String::with_capacity(s.len());
    let mut c = s.chars();
    while let Some(x) = c.next() {
        if x != '\\' {
            o.push(x);
            continue;
        }
        match c.next() {
            Some('n') => o.push('\n'),
            Some('t') => o.push('\t'),
            Some('r') => o.push('\r'),
            Some('b') => o.push('\u{8}'),
            Some('f') => o.push('\u{c}'),
            Some('u') => {
                let mut hex = |skip: usize| u32::from_str_radix(&c.by_ref().take(skip + 4).skip(skip).collect::<String>(), 16);
                let mut v = hex(0).unwrap_or(0xfffd);
                if (0xd800..0xdc00).contains(&v) {
                    let low = hex(2).unwrap_or(0xdc00); // the second half, with \u before it
                    v = 0x10000 + ((v - 0xd800) << 10) + (low.wrapping_sub(0xdc00) & 0x3ff);
                }
                o.push(char::from_u32(v).unwrap_or('\u{fffd}'));
            }
            Some(x) => o.push(x),
            None => {}
        }
    }
    o
}
/// `{"task":1,"op":"read","over":true,"ok":true,"result":..}`, or `"ok":false,"code":-2,"name":"not found","error":".."}`
fn result(j: &str) -> Result<String> {
    const GOOD: &str = "\"ok\":true,\"result\":";
    const SAID: &str = "\"error\":\"";
    if let Some(at) = j.find("\"ok\":") {
        if j[at..].starts_with(GOOD) {
            return Ok(j[at + GOOD.len()..j.len() - 1].to_string());
        }
    }
    let code = number(j, "\"code\":").unwrap_or(-15) as i32;
    let message = j.find(SAID).map(|at| plain(j[at + SAID.len()..].trim_end_matches('}').strip_suffix('"').unwrap_or("")));
    Err(DbError { code, message: message.unwrap_or_else(|| "vcol error".to_string()) })
}

/// One thread takes the results of all tasks; it ends when there is none left.
fn results() {
    loop {
        let r = run(sys::VCOL_WORK_NEXT, "");
        let mut open = lock(&OPEN);
        let o = open.get_or_insert_with(Open::default);
        let j = match r {
            Ok(j) => j,
            Err(e) => {
                o.running = false;
                for (_, p) in o.tasks.drain() {
                    give(&p, Err(e.clone()));
                }
                return;
            }
        };
        let task = number(&j, "{\"task\":");
        let place = task.and_then(|t| o.tasks.remove(&(t as u64)));
        if task.is_none() && o.tasks.is_empty() {
            o.running = false;
            return;
        }
        drop(open);
        if let Some(p) = place {
            give(&p, result(&j));
        }
    }
}
fn give<T>(p: &Place<T>, r: T) {
    let mut now = lock(&p.now);
    now.0 = Some(r);
    let waker = now.1.take();
    drop(now);
    p.there.notify_all();
    if let Some(w) = waker {
        w.wake();
    }
}

/// A task. Its result, a JSON text, comes from [`wait`](Task::wait) or `.await`. One that is dropped goes on.
pub struct Task {
    id: u64,
    place: Arc<Place>,
}
/// Starts a task and returns at once. `options`: a JSON object with `"op"`. Changes of one file are done in the order in which they were started.
/// An error for which `is_busy()` is true: too much is waiting; try again later.
pub fn start(options: &str) -> Result<Task> {
    let inside = options.trim().strip_prefix('{').and_then(|t| t.strip_suffix('}'));
    let inside = inside.ok_or_else(|| DbError { code: -1, message: "the options have to be a JSON object".to_string() })?;
    let comma = if inside.trim().is_empty() { "" } else { "," };
    let mut open = lock(&OPEN); // its result cannot be looked for before it is in the map
    let o = open.get_or_insert_with(Open::default);
    let j = run(sys::VCOL_WORK_START, &format!("{{{inside}{comma}\"next\":true}}"))?;
    let id = number(&j, "{\"task\":").unwrap_or(0) as u64;
    let place = Arc::new(Place::default());
    o.tasks.insert(id, place.clone());
    if !o.running {
        if let Err(e) = std::thread::Builder::new().name("vcol work".to_string()).spawn(results) {
            o.tasks.remove(&id);
            let _ = run(sys::VCOL_WORK_FORGET, &format!("{{\"task\":{id}}}"));
            return Err(DbError { code: -7, message: format!("the task goes on, but no thread can wait for it: {e}") });
        }
        o.running = true;
    }
    Ok(Task { id, place })
}
/// What a frontend like a spreadsheet asks for: formulas, filters, sorting, groups, pivots, lookups and the data of charts, over a table of any size. The file at `path` is only read.
/// `command`: a JSON object. `{"do":"catalog"}` names all functions, steps, conditions and charts, and needs no path. Commands and answers: `utils/blocks/blocks.h`.
pub fn blocks(path: Option<&str>, command: &str) -> Result<String> {
    let path = path.map_or(String::new(), |p| format!("\"path\":{},", quoted(p)));
    start(&format!("{{\"op\":\"blocks\",{path}\"command\":{command}}}"))?.wait()
}
/// What people say about the data of a file: descriptions of its tables, summaries, inputs, sheets and pages. They lie beside it in NAME.dvcol. `command`: a JSON object with `"do"`: `"list"`,
/// `"get"`, `"uses"`, `"save"`, `"drop"` or `"rename"`. Commands and answers: `utils/dataset/dataset.h`.
pub fn dataset(path: &str, command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"dataset\",\"path\":{},\"command\":{command}}}", quoted(path)))?.wait()
}
/// What lies in the Config.vcol of a folder, the file that holds what belongs to its data: programs, pages, histories, lookup files. `path`: the folder or a file in it. `"do"`: `"list"`, `"check"`,
/// `"out"`, `"take"`, `"drop"` or `"tidy"`. Commands and answers: `utils/config/config.h`.
pub fn config(path: &str, command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"config\",\"path\":{},\"command\":{command}}}", quoted(path)))?.wait()
}
/// Which file it is, whatever it is called: path; `"do"`: `"show"`, or `"new"`: one of two copies made by hand becomes a file of its own. Commands and answers: `utils/identity/identity.h`.
pub fn identity(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"identity\",\"command\":{command}}}"))?.wait()
}
/// What was done with a file and how that went: path; `"do"`: `"on"`, `"off"`, `"state"`, `"list"` (limit, level, from, to), `"flush"` or `"discard"`. Commands and answers: `utils/filelog/filelog.h`.
pub fn filelog(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"filelog\",\"command\":{command}}}"))?.wait()
}
/// What people say about an archive, versions or a file system: path, of; `"do"`: `"list"` (check), `"get"` (number), `"save"` (revision, objects) or `"drop"` (revision, numbers). Commands and
/// answers: `utils/notes/notes.h`.
pub fn descriptions(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"descriptions\",\"command\":{command}}}"))?.wait()
}
/// NAME.pkg.vcol: data and all that belongs to them as one file, to send or keep. `"do"`: `"pack"`, `"list"`, `"check"`, `"unpack"` or `"join"`. Commands and answers: `utils/package/package.h`.
pub fn package(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"package\",\"command\":{command}}}"))?.wait()
}
/// A Vcol file that lies in another one. `"do"`: `"info"`, `"verify"`, `"open"` (gives a name that `Table::open` and all functions that read take in this process) or `"close"`. Its `"place"`:
/// `files.data[7]`, also several deep with `::` between them. Commands and answers: `utils/nested/nested.h`.
pub fn nested(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"nested\",\"command\":{command}}}"))?.wait()
}
/// When waiting changes are saved, for a file or as the default: `{"do":"show|on|off|set|reset","path","after_ms","every_ms"}`, see `utils/autosave/autosave.h`.
pub fn autosave(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"autosave\",\"command\":{command}}}"))?.wait()
}
/// Files that are no tables, to look at and to change: Markdown, bytes, texts, Word, PDF. `{"do":"open","path","place","kind","change"}` gives `"view"`, a number for
/// `{"do":"ask","view","ask":{"do":..}}` and `{"do":"close","view"}`; also `"kind"` and `"list"`. See `utils/viewing/viewing.h` and the headers in `utils/viewers`.
pub fn view(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"view\",\"command\":{command}}}"))?.wait()
}
/// Files in a .vcol, opened in other programs of this computer and brought back. `"do"`: `"apps"`, `"open"`, `"list"`, `"state"`, `"take"` or `"close"`, see `utils/viewers/linker.h`.
pub fn link(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"link\",\"command\":{command}}}"))?.wait()
}
/// Documents, tables and slides through a LibreOffice that the user has installed and switched on. `"do"`: `"state"`, `"on"`, `"off"`, `"kinds"`, `"convert"`, `"view"` or `"close"`, see
/// `utils/viewers/external/libreoffice/libreoffice.h`.
pub fn office(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"office\",\"command\":{command}}}"))?.wait()
}
/// Films and sounds through an ffmpeg of the user, see `utils/viewers/external/ffmpeg/ffmpeg.h`.
pub fn ffmpeg(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"ffmpeg\",\"command\":{command}}}"))?.wait()
}
/// Patterns in texts, files, archives, file systems, tables and their versions. `command`: a JSON object with `"do"`: `check`, `find`, `count` or `replace`, see `utils/viewers/regex/regex.h`.
pub fn search(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"search\",\"command\":{command}}}"))?.wait()
}
/// Seals of files: who wrote it, unchanged since, and hidden or encrypted if wanted. what: `keygen` (key, pub), `seal` (path, key; to, level, out), `info`, `check`, `unseal`
/// (path, key), `open` (path, key): a name that everything that reads takes, `close` (seal) or `forget`. Commands and answers: `porting/tools/connect/connect.h`.
pub fn seals(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"seal\",\"command\":{command}}}"))?.wait()
}
/// The encrypted file of users: `place`, `init`, `list`, `add`, `set`, `remove`, `check` (user, password), `rekey`, `providers`, `provider`, `remove_provider`, `protect`,
/// `unprotect` (path) and `unlock` (path); all but place with key. Commands and answers: `porting/tools/connect/connect.h`.
pub fn users(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"users\",\"command\":{command}}}"))?.wait()
}
/// Live copies of a database file: `init` (path, node), `status`, `wait`, `promote`, `leave`, `serve` (path, socket) and `follow` (path, node, socket) until `stop`
/// (replica), `list`. Commands and answers: `porting/tools/connect/connect.h`.
pub fn replica(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"replica\",\"command\":{command}}}"))?.wait()
}
/// A folder of files as one table with its states: `list`, `read`, `add`, `remove`, `compact`, `vacuum`; `files` below folders such as day=2026-12-30, and `name` for such a
/// folder. Commands and answers: `porting/tools/connect/connect.h`.
pub fn folder(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"folder\",\"command\":{command}}}"))?.wait()
}
/// The file system in a .vcol file as a folder of this computer: `open` (path, at), `close` (mount or at), `list`. Commands and answers: `porting/tools/connect/connect.h`.
pub fn mount(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"mount\",\"command\":{command}}}"))?.wait()
}
/// A lock that runs out by itself: `take` (path, ms), `renew`, `check`, `drop` (lease). Commands and answers: `porting/tools/connect/connect.h`.
pub fn lease(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"lease\",\"command\":{command}}}"))?.wait()
}
/// Values from task to task, first in, first out: `new` (size), `send` (channel, value, ms), `receive` (channel, ms), `close`, `free`. Commands and answers:
/// `porting/tools/connect/connect.h`.
pub fn channel(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"channel\",\"command\":{command}}}"))?.wait()
}
/// Files by their age: path, rules [{files, days, then: `remove`, `move` (to), `compact` or `tell`}]; only with apply something is changed. Files of a dataset or of a set
/// are never touched. Commands and answers: `porting/tools/connect/connect.h`.
pub fn tidy(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"tidy\",\"command\":{command}}}"))?.wait()
}
/// Parts of one tree or graph of a table, without reading its whole column: `tree`, `children`, `subtree`, `values`, `graph`, `near`, `touching`; path, column, row, node.
/// Commands and answers: `porting/tools/connect/connect.h`.
pub fn nodes(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"nodes\",\"command\":{command}}}"))?.wait()
}
/// A file on another computer, read there in place: `open` (address, key, server, path) gives a name that everything that reads takes, until `close` (far). Commands and
/// answers: `porting/tools/connect/connect.h`.
pub fn far(options: &str) -> Result<String> {
    let inside = options.trim().strip_prefix('{').ok_or_else(|| DbError { code: -1, message: "the options have to be a JSON object".to_string() })?;
    start(&format!("{{\"op\":\"net\",{inside}"))?.wait()
}
/// A state machine in a cell, what its definition says; nothing is run: `next` (path, column, row, state; event, value or waited_ms) or `doubts`. Commands and answers:
/// `porting/tools/connect/parts.h`.
pub fn machine(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"machine\",\"command\":{command}}}"))?.wait()
}
/// Trees and graphs of other programs: `in` (from, path), `out` (path, to), `of` (edges, nodes, path): a graph from tables, `tree` (parents, path). Nothing in such a file is
/// run. Commands and answers: `porting/tools/connect/parts.h`.
pub fn graphs(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"graphs\",\"command\":{command}}}"))?.wait()
}
/// About a table or a file: `schema`, `personal`, `compare` (with), `check` (schema), `advice`, `note`, `set_note`, `undo`, `split` (to, rows), `domain`, `phone`, `yaml`,
/// `keygen` (key, pub), `crash` (to), `crash_off`. Commands and answers: `porting/tools/connect/parts.h`.
pub fn about(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"about\",\"command\":{command}}}"))?.wait()
}
/// The add-ons that the user has: `list`, `table`, `test`, `off`, `remove` (name) or `run` (name, operation, path). Only the program vcol takes one in or switches it on.
/// Commands and answers: `porting/tools/connect/parts.h`.
pub fn addon(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"addon\",\"command\":{command}}}"))?.wait()
}
/// Many files at the same time: "check", "verify", "digest" or "count"; paths, or path (a folder) with pattern. Commands and answers: `porting/tools/connect/parts.h`.
pub fn files(command: &str) -> Result<String> {
    start(&format!("{{\"op\":\"files\",\"command\":{command}}}"))?.wait()
}
/// Workbooks of Excel. `options`: a JSON object with `"do"`: `"sheets"` (from), `"import"` (from, path; sheet, table, database, every, no_names) or `"export"` (path, to; tables, columns, count,
/// database, cut, replace).
pub fn excel(options: &str) -> Result<String> {
    let inside = options.trim().strip_prefix('{').ok_or_else(|| DbError { code: -1, message: "the options have to be a JSON object".to_string() })?;
    start(&format!("{{\"op\":\"excel\",{inside}"))?.wait()
}
/// The tables of one plain file. `options`: a JSON object with `"path"` and `"do"`: `"list"`, `"add"` (table; rows or from), `"drop"` (table), `"rename"` (table, to), `"pack"` (files; append,
/// replace) or `"unpack"` (to; tables, replace). Options and answers: `db/tables.h`. [`crate::table_address`] is the path under which one of them is read and written like a file.
pub fn tables(options: &str) -> Result<String> {
    let inside = options.trim().strip_prefix('{').ok_or_else(|| DbError { code: -1, message: "the options have to be a JSON object".to_string() })?;
    start(&format!("{{\"op\":\"tables\",{inside}"))?.wait()
}
/// What was done to a file, kept beside it in NAME.vcol.hist; a file has none until it is switched on. `options`: a JSON object with `"path"` and `"do"`: `"on"` (most), `"off"`, `"state"` or
/// `"list"` (table, kind, who, from, to, skip, limit), the newest first. Options and answers: `utils/history/history.h`.
pub fn history(options: &str) -> Result<String> {
    let inside = options.trim().strip_prefix('{').ok_or_else(|| DbError { code: -1, message: "the options have to be a JSON object".to_string() })?;
    start(&format!("{{\"op\":\"history\",{inside}"))?.wait()
}
/// Tables cut into many files, by rows, by columns or both. `options`: a JSON object with `"path"`, the lookup file of the set (NAME.ptn.lku), and `"do"`: `"write"` (table; rows or from; split,
/// column_sets), `"append"`, `"update"` (start), `"delete"` (ids, or start and count), `"read"` (columns, ids or start and count), `"export"` (to), `"where"`, `"pack"` (files: all their tables into one file of the set), `"list"`, `"create"`,
/// `"limits"`, `"clean"` or `"rebuild"`. Options and answers: `utils/partitions/sets.h`.
pub fn partitions(options: &str) -> Result<String> {
    let inside = options.trim().strip_prefix('{').ok_or_else(|| DbError { code: -1, message: "the options have to be a JSON object".to_string() })?;
    start(&format!("{{\"op\":\"partitions\",{inside}"))?.wait()
}
impl Task {
    pub fn id(&self) -> u64 {
        self.id
    }
    /// Until it is done.
    pub fn wait(self) -> Result<String> {
        self.place.wait()
    }
    pub fn is_done(&self) -> bool {
        lock(&self.place.now).0.is_some()
    }
    /// `true`: it had not begun, and will not. A change that has begun is never broken off.
    pub fn cancel(&self) -> bool {
        run(sys::VCOL_WORK_CANCEL, &format!("{{\"task\":{}}}", self.id)).is_ok_and(|j| j.contains("\"cancelled\":true"))
    }
}
impl Future for Task {
    type Output = Result<String>;
    fn poll(self: Pin<&mut Self>, cx: &mut Context<'_>) -> Poll<Self::Output> {
        self.place.poll(cx)
    }
}

enum End<T> {
    Done(T),
    Panic(Box<dyn Any + Send>),
    Cancelled,
}
fn ended<T>(e: End<T>) -> Result<T> {
    match e {
        End::Done(v) => Ok(v),
        End::Panic(p) => resume_unwind(p), // as with a thread: it goes on where the result is asked for
        End::Cancelled => Err(DbError { code: CANCELLED, message: "cancelled".to_string() }),
    }
}
struct Work<F, T> {
    f: Option<F>,
    end: End<T>,
    place: Arc<Place<End<T>>>,
}
unsafe extern "C" fn work_run<F: FnOnce() -> T, T>(ctx: usize) -> i64 {
    let w = &mut *(ctx as *mut Work<F, T>); // the library calls this once, and work_over after it
    if let Some(f) = w.f.take() {
        w.end = match catch_unwind(AssertUnwindSafe(f)) {
            Ok(v) => End::Done(v),
            Err(p) => End::Panic(p),
        };
    }
    0
}
unsafe extern "C" fn work_over<F, T>(ctx: usize, _rc: i64) {
    let Work { f, end, place } = *Box::from_raw(ctx as *mut Work<F, T>);
    let _ = catch_unwind(AssertUnwindSafe(|| drop(f))); // of a cancelled one: nothing may unwind into C
    give(&place, end);
}

/// A closure that runs on a thread of the library. One that is dropped goes on.
pub struct Job<T> {
    id: u64,
    place: Arc<Place<End<T>>>,
}
/// Runs `f` on a thread of the library and returns at once: `spawn(Some("sales.vcol"), move || vcol::apply("sales.vcol", &ops, &change))`. Tasks with the same path run one after
/// the other; `None`: no order. What `f` needs is moved into it, so nobody else can change it meanwhile.
///
/// How much memory `f` holds is not known here, so the free memory of the computer decides: an error for which `is_busy()` is true means that little is left.
pub fn spawn<T: Send + 'static, F: FnOnce() -> T + Send + 'static>(path: Option<&str>, f: F) -> Result<Job<T>> {
    spawn_sized(path, 0, f)
}
/// [`spawn`] with the number of bytes that `f` holds while it waits ([`Column::bytes`](crate::Column::bytes)); 0: not known. All tasks together may hold a quarter of the free memory.
pub fn spawn_sized<T: Send + 'static, F: FnOnce() -> T + Send + 'static>(path: Option<&str>, bytes: u64, f: F) -> Result<Job<T>> {
    let options = match path {
        Some(p) => format!("{{\"path\":{},\"bytes\":{bytes}}}", quoted(p)),
        None => format!("{{\"bytes\":{bytes}}}"),
    };
    let place = Arc::new(Place::default());
    let ctx = Box::into_raw(Box::new(Work { f: Some(f), end: End::Cancelled, place: place.clone() }));
    let mut o = Buf::new();
    let rc = call(|e| i64::from(unsafe { sys::vrs_submit(text(&options), Some(work_run::<F, T>), Some(work_over::<F, T>), ctx as usize, &mut o.0, e) }));
    if let Err(e) = rc {
        drop(unsafe { Box::from_raw(ctx) }); // neither of the two was called, or will be
        return Err(e);
    }
    Ok(Job { id: number(&o.json(), "{\"task\":").unwrap_or(0) as u64, place })
}
pub(crate) fn quoted(s: &str) -> String {
    let mut o = String::from("\"");
    for c in s.chars() {
        match c {
            '"' | '\\' => o.extend(['\\', c]),
            c if (c as u32) < 32 => o.push_str(&format!("\\u{:04x}", c as u32)),
            c => o.push(c),
        }
    }
    o.push('"');
    o
}
impl<T> Job<T> {
    /// Until it is done -> what the closure returned. A panic of the closure goes on here.
    pub fn wait(self) -> Result<T> {
        ended(self.place.wait())
    }
    pub fn is_done(&self) -> bool {
        lock(&self.place.now).0.is_some()
    }
    /// `true`: it had not begun, and will not.
    pub fn cancel(&self) -> bool {
        run(sys::VCOL_WORK_CANCEL, &format!("{{\"task\":{}}}", self.id)).is_ok_and(|j| j.contains("\"cancelled\":true"))
    }
}
impl<T> Future for Job<T> {
    type Output = Result<T>;
    fn poll(self: Pin<&mut Self>, cx: &mut Context<'_>) -> Poll<Self::Output> {
        self.place.poll(cx).map(ended)
    }
}

/// How many threads and tasks there are, and how many may run now, as JSON: that follows what others leave free.
pub fn state() -> Result<String> {
    run(sys::VCOL_WORK_STATE, "")
}
/// The most that is taken, whatever is free: threads that calculate, tasks that may wait for the disk, bytes held for tasks that wait. 0: as measured.
pub fn limits(calculate: u32, wait: u32, bytes: u64) -> Result<()> {
    run(sys::VCOL_WORK_LIMITS, &format!("{{\"calculate\":{calculate},\"wait\":{wait},\"bytes\":{bytes}}}")).map(drop)
}
/// Until everything that was started is done (`None`: as long as it takes) -> how many tasks are left when the time is over.
pub fn drain(most: Option<Duration>) -> Result<u64> {
    let ms = most.map_or(-1, |d| d.as_millis().min(i32::MAX as u128) as i64);
    Ok(number(&run(sys::VCOL_WORK_DRAIN, &format!("{{\"ms\":{ms}}}"))?, "\"left\":").unwrap_or(0) as u64)
}
