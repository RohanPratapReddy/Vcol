//! Starting a wrapper, talking to it, ending it. Every process goes through the launcher (utils/addons/launch.c), which sets the locks before the first byte of the add-on runs.
//!
//! Who does what: one thread writes into the process, one reads its answers and turns them into types, one keeps what it says on its error output. The caller only looks into channels, so a silent
//! add-on can hold nobody for longer than its limit. All channels are short: whoever is faster waits.
#![forbid(unsafe_code)]
use crate::description::Description;
use crate::message::{self, kind, Answer, Open, Packet};
use crate::picture::{Picture, Samples};
use crate::registry::{self, Permit};
use crate::table::{Call, Input, Meaning, Output, Row, INPUT};
use crate::wire;
use crate::words::{printable, Limits, Matrix, Operation, Range, Time};
use crate::{io, Refusal, Result};
use std::collections::{HashMap, VecDeque};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::process::{Child, ChildStdin, Command, Stdio};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::mpsc::{self, Receiver, RecvTimeoutError, Sender, SyncSender, TryRecvError, TrySendError};
use std::sync::{Arc, Condvar, Mutex, MutexGuard, OnceLock};
use std::thread;
use std::time::{Duration, Instant};

/// Packets on their way, and answers that wait.
const AHEAD: usize = 16;
const WAITING: usize = 4;
/// Bytes of answers that are kept while a packet waits for its turn: 16 pictures in 4K with 16 bits.
const KEPT_MOST: usize = 1 << 30;
const SAID_MOST: usize = 64 << 10;
const IDLE: Duration = Duration::from_secs(30);

/// A poisoned lock only says that another thread has panicked; what these locks guard is whole at any time.
pub(crate) fn lock<T>(m: &Mutex<T>) -> MutexGuard<'_, T> { m.lock().unwrap_or_else(|e| e.into_inner()) }

/// An empty folder for one process. It goes with it.
pub struct WorkDir(PathBuf);
impl WorkDir {
    pub fn new() -> Result<Self> {
        static NEXT: AtomicU64 = AtomicU64::new(0);
        let p = registry::folder()?.join("run").join(format!("{}-{}-{}", std::process::id(), registry::nanos(), NEXT.fetch_add(1, Ordering::Relaxed)));
        registry::make_dir(&p)?;
        Ok(Self(p))
    }
    pub fn path(&self) -> &Path { &self.0 }
}
impl Drop for WorkDir {
    fn drop(&mut self) {
        // Windows lets a folder go only when the last process that started in it has quite ended, a moment after it was told to
        for _ in 0..if cfg!(windows) { 40 } else { 1 } {
            match std::fs::remove_dir_all(&self.0) { Err(e) if e.kind() != std::io::ErrorKind::NotFound => std::thread::sleep(Duration::from_millis(if cfg!(windows) { 25 } else { 0 })), _ => return }
        }
    }
}

/// What the launcher has to know. No text of a query and no name of a file of the user is among it.
#[derive(Debug, Clone)]
pub struct Launch {
    /// For allowlist.json and denylist.json: addon:NAME.
    pub name: String,
    /// The folder with Vcol's copy of the add-on, and the wrapper in it.
    pub folder: PathBuf,
    pub program: PathBuf,
    /// The interpreter, for Python and the like.
    pub with: Option<PathBuf>,
    pub helpers: bool,
    pub without: u8,
    pub threads: u32,
    pub devices: u8,
    pub limits: Limits,
    pub words: Vec<String>,
}

type Started = Result<Child>;
struct Job { command: Command, back: SyncSender<Started> }
/// All processes are started by one thread that never ends: on Linux "end with your parent" means the thread that started it, and the threads of a query come and go. It also ends processes that nobody uses.
fn starter() -> &'static Mutex<Sender<Job>> {
    static S: OnceLock<Mutex<Sender<Job>>> = OnceLock::new();
    S.get_or_init(|| {
        let (tx, rx) = mpsc::channel::<Job>();
        let r = thread::Builder::new().name("vcol-addons".into()).spawn(move || loop {
            match rx.recv_timeout(Duration::from_secs(5)) {
                Ok(mut j) => { let _ = j.back.send(j.command.spawn().map_err(|e| Refusal::Io(format!("the launcher of add-ons cannot be started: {e}")))); }
                Err(RecvTimeoutError::Timeout) => drop_idle(),
                Err(RecvTimeoutError::Disconnected) => return,
            }
        });
        drop(r);                                                      // without the thread the channel is closed, and every start says so
        Mutex::new(tx)
    })
}
fn start(l: &Launch, work: &WorkDir) -> Result<Child> {
    let launcher = registry::launcher()?;
    let (settings, private) = (registry::settings(), registry::folder()?.parent().map(Path::to_path_buf));
    let name = format!("addon:{}", l.name);
    for p in [Some(&l.program), l.with.as_ref()].into_iter().flatten() { crate::lists::may(settings.as_deref(), private.as_deref(), &name, Some(p))?; }
    let mut c = Command::new(launcher);
    c.arg("__addon").arg(pair("folder", &l.folder)).arg(pair("work", work.path())).arg(pair("run", &l.program));
    if let Some(w) = &l.with { c.arg(pair("with", w)); }
    c.arg(format!("memory={}", l.limits.memory)).arg(format!("without={}", l.without)).arg(format!("threads={}", l.threads)).arg(format!("devices={}", l.devices)).arg(format!("helpers={}", u8::from(l.helpers))).arg(format!("parent={}", std::process::id()));
    c.arg("--").args(&l.words);
    c.env_clear().current_dir(work.path()).stdin(Stdio::piped()).stdout(Stdio::piped()).stderr(Stdio::piped());
    let (back, rx) = mpsc::sync_channel(1);
    let gone = || Refusal::Io("the thread that starts add-ons is not there".into());
    lock(starter()).send(Job { command: c, back }).map_err(|_| gone())?;
    rx.recv().map_err(|_| gone())?
}
/// Windows: the container of a copy that is taken away. Only the launcher can say its name.
#[cfg(windows)]
pub(crate) fn forget_container(dir: &Path) {
    use std::os::windows::process::CommandExt;
    let Ok(l) = registry::launcher() else { return };
    let _ = Command::new(l).arg("__addon").arg(pair("gone", dir)).stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null()).creation_flags(0x0800_0000).status();      // no window
}
#[cfg(not(windows))]
pub(crate) fn forget_container(_: &Path) {}
fn pair(k: &str, p: &Path) -> std::ffi::OsString {
    let mut s = std::ffi::OsString::from(k);
    s.push("=");
    s.push(p);
    s
}

/// What the process says for people; the first 64 KiB of it.
type Said = Arc<Mutex<Vec<u8>>>;
fn listen(c: &mut Child) -> Said {
    let said = Said::default();
    if let Some(mut e) = c.stderr.take() {
        let to = Arc::clone(&said);
        let _ = thread::Builder::new().name("vcol-addon-says".into()).spawn(move || {
            let mut b = [0u8; 4096];
            while let Ok(n) = e.read(&mut b) {
                if n == 0 { break; }
                let mut t = lock(&to);
                let room = SAID_MOST.saturating_sub(t.len());
                t.extend_from_slice(&b[..n.min(room)]);               // the rest is read and dropped, or the process would wait
            }
        });
    }
    said
}
fn last_words(s: &Said) -> String {
    let t = lock(s);
    let t = String::from_utf8_lossy(&t);
    t.lines().rev().find(|l| !l.trim().is_empty()).map(|l| format!(": {}", printable(l.trim(), 200))).unwrap_or_default()
}
fn wait(c: &mut Child, most: Duration) -> Option<i32> {
    let until = Instant::now() + most;
    let mut nap = Duration::from_micros(200);
    loop {
        match c.try_wait() {
            Ok(Some(s)) => return Some(s.code().unwrap_or(-1)),
            Ok(None) if Instant::now() < until => { thread::sleep(nap); nap = (nap * 2).min(Duration::from_millis(20)); }
            _ => { end(c); return None; }
        }
    }
}
fn end(c: &mut Child) {
    let _ = c.kill();
    let _ = c.wait();                                                 // or it would stay behind as a zombie
}

/// `describe` and `check`: a command without input. -> its output, its exit code, and the last line that it says for people
pub fn once(l: &Launch, most: u64) -> Result<(Vec<u8>, i32, String)> {
    let work = WorkDir::new()?;
    let mut c = start(l, &work)?;
    drop(c.stdin.take());
    let said = listen(&mut c);
    let (tx, rx) = mpsc::sync_channel(1);
    if let Some(o) = c.stdout.take() {
        let _ = thread::Builder::new().name("vcol-addon-reads".into()).spawn(move || {
            let mut b = Vec::new();
            let r = o.take(most + 1).read_to_end(&mut b);
            let _ = tx.send(r.map(|_| b));
        });
    }
    let limit = Duration::from_secs(l.limits.seconds.into());
    let out = match rx.recv_timeout(limit) {
        Ok(Ok(b)) if b.len() as u64 <= most => b,
        Ok(Ok(_)) => { end(&mut c); return Err(Refusal::Broken("it says more than allowed".into())); }
        Ok(Err(e)) => { end(&mut c); return Err(Refusal::Broken(format!("its answer cannot be read: {e}"))); }
        Err(_) => { end(&mut c); return Err(Refusal::Broken(format!("it was silent for {} seconds", l.limits.seconds))); }
    };
    match wait(&mut c, limit) {
        Some(code @ (0..=119)) => Ok((out, code, last_words(&said))),
        Some(code) => Err(Refusal::Broken(format!("it ended with {code}{}", last_words(&said)))),
        None => Err(Refusal::Broken("it did not end".into())),
    }
}
/// What a wrapper says about itself.
pub fn describe(l: &Launch) -> Result<Description> {
    let (out, code, said) = once(l, 1 << 20)?;
    if code != 0 { return Err(Refusal::Broken(format!("'describe' ended with {code}{said}"))); }
    let mut r = out.as_slice();
    let Some((k, body)) = wire::receive(&mut r, 1 << 20)? else { return Err(Refusal::Broken("'describe' said nothing".into())) };
    if !r.is_empty() { return Err(Refusal::Broken("'describe' said more than one message".into())); }
    match Answer::read(k, body, &Limits::default(), (0, 0))? { Answer::Description(d) => Ok(*d), _ => Err(Refusal::Broken("'describe' said something else".into())) }
}

/* ---------------------------------------------------------------- how many at once, and which ones fail */

#[derive(Default)]
struct Use { running: u32, starts: VecDeque<i64>, broken: VecDeque<Instant> }
fn uses() -> &'static (Mutex<HashMap<String, Use>>, Condvar) {
    static U: OnceLock<(Mutex<HashMap<String, Use>>, Condvar)> = OnceLock::new();
    U.get_or_init(Default::default)
}
/// One process that may run. Gives its place back.
struct Turn(String);
impl Drop for Turn {
    fn drop(&mut self) {
        let (m, c) = uses();
        if let Some(u) = lock(m).get_mut(&self.0) { u.running = u.running.saturating_sub(1); }
        c.notify_all();
    }
}
fn turn(p: &Permit) -> Result<Turn> {
    let name = p.entry.description.name.to_string();
    let (m, c) = uses();
    let mut until = Instant::now() + Duration::from_secs(p.limits.seconds.into());
    let mut all = lock(m);
    loop {
        let u = all.entry(name.clone()).or_default();
        while u.broken.front().is_some_and(|t| t.elapsed() > Duration::from_secs(60)) && u.broken.len() < 3 { u.broken.pop_front(); }
        if u.broken.len() >= 3 { return Err(Refusal::NotAllowed(format!("{name} has failed three times within a minute and stays off until this program ends, or until: vcol addon on {name}"))); }
        while u.starts.front().is_some_and(|t| *t <= p.now - 3600) { u.starts.pop_front(); }
        if p.per_hour.is_some_and(|h| u.starts.len() >= h as usize) { return Err(Refusal::NotAllowed(format!("{name} may not be used here: it was asked as often as allowed within an hour"))); }
        if u.running < p.processes {
            u.running += 1;
            if p.per_hour.is_some() { u.starts.push_back(p.now); }
            return Ok(Turn(name));
        }
        let left = until.saturating_duration_since(Instant::now());
        if left.is_zero() { return Err(Refusal::NotAllowed(format!("{name} is busy: {} of it run already", p.processes))); }
        let (a, w) = c.wait_timeout(all, left).unwrap_or_else(|e| e.into_inner());
        all = a;
        if !w.timed_out() { until = Instant::now() + Duration::from_secs(p.limits.seconds.into()); }      // one has ended, so waiting makes sense
    }
}
fn has_failed(name: &str) { lock(&uses().0).entry(name.into()).or_default().broken.push_back(Instant::now()); }
/// Places that are free now, for a film that is cut into parts.
pub fn places(p: &Permit) -> u32 { p.processes.saturating_sub(lock(&uses().0).get(p.name()).map_or(0, |u| u.running)) }
/// `vcol addon on`: failures of before are forgotten.
pub fn forgive(name: &str) { if let Some(u) = lock(&uses().0).get_mut(name) { u.broken.clear(); } }

/* ---------------------------------------------------------------- one request */

enum Outgoing { Message { kind: u8, head: Vec<u8>, body: Vec<u8> }, Raw(Vec<u8>) }
enum Event { Answer(Answer), End, Bad(Refusal) }

fn writer(mut to: ChildStdin, from: Receiver<Outgoing>) {
    #[cfg(unix)]
    registry::quiet(std::os::fd::AsRawFd::as_raw_fd(&to));
    #[cfg(not(unix))]
    registry::quiet(-1);                                                // a closed pipe is an error here, and no signal that ends the whole program
    while let Ok(s) = from.recv() {
        let r = match s { Outgoing::Message { kind, head, body } => wire::send(&mut to, kind, &[&head, &body]), Outgoing::Raw(b) => to.write_all(&b) };
        if r.is_err() { return; }                                     // it has ended; the reader finds out why
    }
}
fn reader(mut from: impl Read, to: &SyncSender<Event>, limits: &Limits, of: &Mutex<(u32, u32)>) {
    let mut left = limits.bytes;
    loop {
        let e = match wire::receive(&mut from, left.min(1 << 32)) {
            Ok(None) => Event::End,
            Ok(Some((k, b))) => {
                left = left.saturating_sub(b.len() as u64);
                let size = *lock(of);
                Answer::read(k, b, limits, size).map_or_else(Event::Bad, Event::Answer)
            }
            Err(e) => Event::Bad(e),
        };
        let last = !matches!(e, Event::Answer(_));
        if to.send(e).is_err() || last { return; }
    }
}
/// Bare pixels or samples of a command: cut into pictures of the size that was asked for.
struct Bare { output: Output, width: u32, height: u32, count: u64, rate: u32, channels: u32, from: f64, step: f64 }
fn bare(mut from: impl Read, to: &SyncSender<Event>, limits: &Limits, b: &Bare) {
    let (mut left, mut k) = (limits.bytes, 0u64);
    let r: Result<()> = (|| loop {
        let most = match b.output {
            Output::Pixels(l) => l.bytes(b.width, b.height).ok_or_else(|| Refusal::TooLarge("a picture too large".into()))?,
            Output::Samples(s) => (1u64 << 20) / (s.bytes_each() * u64::from(b.channels)) * (s.bytes_each() * u64::from(b.channels)),
            Output::Messages => return Err(Refusal::Broken("messages are read elsewhere".into())),
        };
        let mut v = Vec::new();
        let n = (&mut from).take(most).read_to_end(&mut v).map_err(|e| Refusal::Broken(format!("its answers cannot be read: {e}")))? as u64;
        if n == 0 {
            if matches!(b.output, Output::Pixels(_)) && b.count > 0 && k != b.count { return Err(Refusal::Damaged(format!("{k} pictures came, {} were asked for", b.count))); }
            return Ok(());
        }
        left = left.checked_sub(n).ok_or_else(|| Refusal::TooLarge("the answer is larger than allowed".into()))?;
        let a = match b.output {
            Output::Pixels(l) => {
                if n != most || (b.count > 0 && k >= b.count) { return Err(Refusal::Broken("its output is not as long as the pictures that were asked for".into())); }
                Answer::Picture(Picture::new(Time::from_seconds(b.from + b.step * k as f64)?, b.width, b.height, l, if b.height >= 720 { Matrix::Bt709 } else { Matrix::Bt601 }, Range::Limited, v, limits)?)
            }
            Output::Samples(s) => Answer::Samples(Samples::new(Time::from_seconds(b.from)?, b.rate, b.channels, s, v)?),
            Output::Messages => return Err(Refusal::Broken("messages are read elsewhere".into())),
        };
        k += 1;
        if to.send(Event::Answer(a)).is_err() { return Ok(()); }
    })();
    let _ = to.send(r.map_or_else(Event::Bad, |()| Event::End));
}

/// One request to one add-on. Dropping it ends the process, wherever it is.
pub struct Session {
    permit: Permit,
    open: Open,
    child: Option<Child>,
    to: Option<SyncSender<Outgoing>>,
    from: Option<Receiver<Event>>,
    said: Said,
    /// Size of the picture in which things are searched; the reader needs it for its test.
    of: Arc<Mutex<(u32, u32)>>,
    ready: VecDeque<Answer>,
    /// How many `Done` are still to come.
    owed: u64,
    /// What was sent and what came back, so that an add-on cannot go on for ever with answers that nobody wants.
    sent: u64,
    came: u64,
    finished: bool,
    closed: bool,
    failed: bool,
    file: Option<std::fs::File>,
    work: WorkDir,
    _turn: Turn,
}

/// Which input the caller has to give.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Wants { Packets, Bare, File }

pub fn wants(r: &Row) -> Wants {
    match &r.call { Call::Serve if matches!(r.operation, Operation::VideoFrames | Operation::SoundSamples) => Wants::Packets, Call::Command { input: Input::Packets, .. } => Wants::Bare, _ => Wants::File }
}

impl Session {
    /// A permit is used up by this: whoever wants to start again has to ask the conditions again.
    pub fn start(permit: Permit, open: Open) -> Result<Self> {
        if let Some(mut s) = kept(&permit) {
            (s.permit, s.open) = (permit, open);
            (s.finished, s.closed, s.sent, s.came) = (false, false, 0, 0);
            if s.greet(false).is_ok() { return Ok(s); }
            let again = (s.permit.clone(), s.open.clone());           // it has ended in the meantime
            drop(s);                                                  // gives its place back first
            return Self::start(again.0, again.1);                     // there is one less that is kept
        }
        if permit.keep { drop_kept(permit.entry.description.name.as_str()); }      // those that wait for something else must not take the places
        permit.entry.unchanged()?;
        let turn = turn(&permit)?;
        let mut s = Self {
            work: WorkDir::new()?, permit, open, child: None, to: None, from: None, said: Said::default(), of: Arc::default(), ready: VecDeque::new(), owed: 0, sent: 0, came: 0, finished: false, closed: false, failed: false,
            file: None, _turn: turn,
        };
        let row = s.permit.row();
        let command = matches!(row.call, Call::Command { .. });
        if row.input_as_file() {
            let p = s.work.path().join(INPUT);
            s.file = Some(std::fs::OpenOptions::new().write(true).create_new(true).open(&p).map_err(|e| io(&p, e))?);
            return Ok(s);                                             // it starts when its file is whole
        }
        if command { s.run()?; } else { s.run()?; s.greet(true)?; }
        Ok(s)
    }
    pub fn name(&self) -> &str { self.permit.entry.description.name.as_str() }
    pub fn wants(&self) -> Wants {
        wants(self.permit.row())
    }
    fn run(&mut self) -> Result<()> {
        let words = self.permit.row().translate(&self.permit.values(&self.open))?;
        registry::note(&format!("add-on {} {}: {}", self.permit.entry.description.name, self.permit.entry.description.version, words.join(" ")));
        let l = self.permit.entry.launch(self.permit.limits, self.permit.threads, self.permit.devices, words)?;
        let mut c = start(&l, &self.work)?;
        self.said = listen(&mut c);
        let (Some(stdin), Some(stdout)) = (c.stdin.take(), c.stdout.take()) else { end(&mut c); return Err(Refusal::Io("a process without pipes".into())) };
        let (to, rx) = mpsc::sync_channel(AHEAD);
        let (tx, from) = mpsc::sync_channel(WAITING);
        let (limits, of) = (self.permit.limits, Arc::clone(&self.of));
        let how = match &self.permit.row().call {
            Call::Command { output, .. } if *output != Output::Messages => {
                let scales = self.permit.row().scales();
                let (width, height) = if scales { (self.open.want_width, self.open.want_height) } else { (self.open.width, self.open.height) };
                if self.open.operation == Operation::SoundSamples && (self.open.rate == 0 || self.open.channels == 0) { end(&mut c); return Err(Refusal::Unsupported("the file does not say how many channels it has and how fast they are, and this add-on gives bare samples".into())); }
                Some(Bare { output: *output, width, height, count: self.open.count, rate: self.open.rate, channels: self.open.channels, from: self.open.from, step: self.open.step })
            }
            _ => None,
        };
        let a = thread::Builder::new().name("vcol-addon-writes".into()).spawn(move || writer(stdin, rx));
        let b = thread::Builder::new().name("vcol-addon-reads".into()).spawn(move || match how { Some(b) => bare(stdout, &tx, &limits, &b), None => reader(stdout, &tx, &limits, &of) });
        self.child = Some(c);                                         // from here on dropping the session ends it
        if a.is_err() || b.is_err() { return Err(Refusal::Io("no thread for an add-on".into())); }
        (self.to, self.from) = (Some(to), Some(from));
        Ok(())
    }
    fn greet(&mut self, new: bool) -> Result<()> {
        if new {
            self.push(Outgoing::Message { kind: kind::HELLO, head: message::hello(&self.permit.limits), body: Vec::new() })?;
            match self.event(true)? {
                Some(Event::Answer(Answer::Is(d))) if *d == self.permit.entry.description => {}
                Some(Event::Answer(Answer::Is(_))) => return Err(self.broken("it says something else about itself than when it was added")),
                _ => return Err(self.broken("it did not say who it is")),
            }
        }
        self.push(Outgoing::Message { kind: kind::OPEN, head: self.open.write(), body: Vec::new() })?;
        match self.event(true)? { Some(Event::Answer(Answer::Ready)) => Ok(()), Some(Event::Answer(Answer::Refused(r))) => Err(self.says(r)), _ => Err(self.broken("it did not say whether it is ready")) }
    }

    /* ---- in */

    pub fn packet(&mut self, p: &Packet<'_>) -> Result<()> {
        match self.wants() {
            Wants::Packets => { self.owed += 1; self.sent += 1; self.push(Outgoing::Message { kind: kind::PACKET, head: p.head(), body: p.bytes.to_vec() }) }
            Wants::Bare => self.bare(p.bytes),
            Wants::File => Err(Refusal::Invalid("this add-on wants the whole file".into())),
        }
    }
    fn bare(&mut self, b: &[u8]) -> Result<()> {
        if let Some(f) = &mut self.file { return f.write_all(b).map_err(|e| io(self.work.path(), e)); }
        for part in b.chunks(wire::PIECE) { self.push(Outgoing::Raw(part.to_vec()))?; }
        Ok(())
    }
    pub fn file(&mut self, b: &[u8]) -> Result<()> {
        if matches!(self.permit.row().call, Call::Command { .. }) { return self.bare(b); }
        self.owed += 1;
        self.push(Outgoing::Message { kind: kind::FILE, head: Vec::new(), body: b.to_vec() })
    }
    pub fn model(&mut self, b: &[u8]) -> Result<()> {
        self.owed += 1;
        self.push(Outgoing::Message { kind: kind::MODEL, head: Vec::new(), body: b.to_vec() })
    }
    pub fn look(&mut self, p: &Picture) -> Result<()> {
        *lock(&self.of) = (p.width(), p.height());
        self.owed += 1;
        self.push(Outgoing::Message { kind: kind::LOOK, head: message::picture_head(p), body: p.data().to_vec() })
    }
    /// Nothing more comes. What is still owed can be fetched with `next`.
    pub fn finish(&mut self) -> Result<()> {
        if self.finished { return Ok(()); }
        self.finished = true;
        if matches!(self.permit.row().call, Call::Command { .. }) {
            if self.file.take().is_some() { self.run()?; }
            self.to = None;                                           // the end of its input
            return Ok(());
        }
        self.owed += 1;
        self.push(Outgoing::Message { kind: kind::FINISH, head: Vec::new(), body: Vec::new() })
    }
    fn push(&mut self, mut s: Outgoing) -> Result<()> {
        let until = Instant::now() + Duration::from_secs(self.permit.limits.seconds.into());
        loop {
            let Some(to) = &self.to else { return Err(Refusal::Invalid("this request has ended".into())) };
            match to.try_send(s) {
                Ok(()) => return Ok(()),
                Err(TrySendError::Full(b)) => s = b,
                // a command need not read all of its input; its exit code says whether that was right
                Err(TrySendError::Disconnected(_)) if matches!(self.permit.row().call, Call::Command { .. }) => return Ok(()),
                Err(TrySendError::Disconnected(_)) => return Err(self.ended()),
            }
            // it is behind: its answers have to be taken meanwhile, or both sides wait for each other
            match self.from.as_ref().map(|f| f.recv_timeout(Duration::from_millis(5))) {
                Some(Ok(e)) => {
                    self.take(e)?;
                    if self.ready.iter().map(Answer::size).sum::<usize>() > KEPT_MOST { return Err(self.broken("it gives more and more answers and takes no packets")); }
                }
                Some(Err(RecvTimeoutError::Timeout)) if Instant::now() < until => {}
                Some(Err(RecvTimeoutError::Timeout)) => return Err(self.silent()),
                _ => return Err(self.ended()),
            }
        }
    }

    /* ---- out */

    fn event(&mut self, wait: bool) -> Result<Option<Event>> {
        let Some(from) = &self.from else { return Ok(None) };
        let e = if wait { from.recv_timeout(Duration::from_secs(self.permit.limits.seconds.into())) } else {
            match from.try_recv() { Ok(e) => Ok(e), Err(TryRecvError::Empty) => return Ok(None), Err(TryRecvError::Disconnected) => Err(RecvTimeoutError::Disconnected) }
        };
        match e {
            Ok(Event::Bad(r)) => Err(self.says(r)),
            Ok(Event::End) if matches!(self.permit.row().call, Call::Serve) => Err(self.ended()),
            Ok(e) => Ok(Some(e)),
            Err(RecvTimeoutError::Timeout) => Err(self.silent()),
            Err(RecvTimeoutError::Disconnected) => Err(self.ended()),
        }
    }
    /// Which answers may come now. Any other one ends the add-on.
    fn take(&mut self, e: Event) -> Result<()> {
        let a = match e { Event::Answer(a) => a, Event::Bad(r) => return Err(self.says(r)), Event::End if matches!(self.permit.row().call, Call::Serve) => return Err(self.ended()), Event::End => return self.exit() };
        let a = match a { Answer::Refused(r) => return Err(self.says(r)), a => a };
        use Operation::*;
        match (&a, self.open.operation) {
            (Answer::Done, _) if self.owed > 0 => { self.owed -= 1; if self.owed == 0 && self.finished { self.closed = true; } return Ok(()); }
            (Answer::Picture(_), VideoFrames | PictureDecode) | (Answer::Samples(_), SoundSamples) | (Answer::Tags(_), TagsRead) | (Answer::Found(_), DetectFind) => {}
            _ => return Err(self.broken("it gave an answer that nobody asked for")),
        }
        self.came += 1;
        let most = if self.wants() == Wants::Packets { self.sent * 4 + 1024 } else { 1 << 20 };
        if self.came > most { return Err(self.broken("it gives far more answers than there is to answer")); }
        self.ready.push_back(a);
        Ok(())
    }
    /// The next answer. `wait` false: only if one is there. None: nothing now, or with `wait` nothing more.
    pub fn next(&mut self, wait: bool) -> Result<Option<Answer>> {
        loop {
            if let Some(a) = self.ready.pop_front() { return Ok(Some(a)); }
            if self.closed || self.from.is_none() { return Ok(None); }
            match self.event(wait)? { Some(e) => self.take(e)?, None => return Ok(None) }
        }
    }
    /// A command has said everything: its exit code counts.
    fn exit(&mut self) -> Result<()> {
        self.closed = true;
        let Some(mut c) = self.child.take() else { return Ok(()) };
        let Some(code) = wait(&mut c, Duration::from_secs(self.permit.limits.seconds.into())) else { return Err(self.silent()) };
        if code < 0 || code >= 120 { let t = last_words(&self.said); return Err(self.broken(&format!("it ended with {code}{t}"))); }
        let t = last_words(&self.said);
        match self.permit.row().exit(code) { Meaning::Done => Ok(()), Meaning::Unsupported => Err(self.says(Refusal::Unsupported(format!("it cannot do this{t}")))), Meaning::Damaged => Err(self.says(Refusal::Damaged(format!("the data are damaged{t}")))), Meaning::TooLarge => Err(self.says(Refusal::TooLarge(format!("too large{t}")))) }
    }

    /* ---- errors */

    fn broken(&mut self, what: &str) -> Refusal { self.says(Refusal::Broken(what.into())) }
    fn silent(&mut self) -> Refusal { self.broken(&format!("it was silent for {} seconds", self.permit.limits.seconds)) }
    fn ended(&mut self) -> Refusal {
        let code = self.child.as_mut().and_then(|c| wait(c, Duration::from_millis(200)));
        let t = last_words(&self.said);
        self.broken(&format!("it ended while it worked{}{t}", code.map(|c| format!(" (with {c})")).unwrap_or_default()))
    }
    fn says(&mut self, r: Refusal) -> Refusal {
        let first = !std::mem::replace(&mut self.failed, true);
        let name = self.name().to_owned();
        let named = |t: String| if t.starts_with("the add-on ") { t } else { format!("the add-on {name}: {t}") };
        let r = match r {
            Refusal::Broken(t) => { if first { has_failed(&name); } Refusal::Broken(named(t)) }
            Refusal::Unsupported(t) => Refusal::Unsupported(named(t)),
            Refusal::Damaged(t) => Refusal::Damaged(named(t)),
            Refusal::TooLarge(t) => Refusal::TooLarge(named(t)),
            r => r,
        };
        if first { registry::note(&r.to_string()); }
        r
    }
    /// The request is over. With `keep` the process may wait for the next file of the same account.
    pub fn close(mut self) {
        let good = self.closed && !self.failed && self.owed == 0 && self.ready.is_empty() && self.to.is_some() && self.child.is_some();
        if good && self.permit.keep && matches!(self.permit.row().call, Call::Serve) {
            self.ready.clear();
            lock(pool()).push(Kept { since: Instant::now(), session: self });
        }
    }
}
impl Drop for Session {
    fn drop(&mut self) {
        self.to = None;
        if let Some(c) = &mut self.child { end(c); }
        self.from = None;                                             // the reader stops at its next answer
    }
}

struct Kept { since: Instant, session: Session }
fn pool() -> &'static Mutex<Vec<Kept>> {
    static P: OnceLock<Mutex<Vec<Kept>>> = OnceLock::new();
    P.get_or_init(Mutex::default)
}
/// One that waits for the same account, the same row and the same limits.
fn kept(p: &Permit) -> Option<Session> {
    if !p.keep || p.per_hour.is_some() { return None; }
    let mut all = lock(pool());
    let k = all.iter().position(|k| k.session.permit.same(p))?;
    Some(all.swap_remove(k).session)
}
fn drop_idle() {
    let old: Vec<Kept> = { let mut all = lock(pool()); let (old, young) = std::mem::take(&mut *all).into_iter().partition(|k| k.since.elapsed() > IDLE); *all = young; old };
    drop(old);                                                        // without the lock: ending a process takes a moment
}
/// `off` and `remove`: also those that wait.
pub fn drop_kept(name: &str) {
    let old: Vec<Kept> = { let mut all = lock(pool()); let (old, rest) = std::mem::take(&mut *all).into_iter().partition(|k| k.session.name() == name); *all = rest; old };
    drop(old);
}
/// When the program ends.
pub fn end_all() { let all = std::mem::take(&mut *lock(pool())); drop(all); }

/* ---------------------------------------------------------------- functions */

/// A process that serves functions (functions.rs): the same launcher, locks, limits, threads and turns as a `Session`, without packets or files.
/// It is greeted once and then gets one CALL after the other; nothing is kept for another query.
pub struct Talk { name: String, seconds: u32, child: Option<Child>, to: Option<SyncSender<Outgoing>>, from: Option<Receiver<Event>>, said: Said, failed: bool, _work: WorkDir, _turn: Turn }
impl Talk {
    pub fn open(p: &Permit, protocol: u32) -> Result<Self> {
        p.entry.unchanged()?;
        let turn = turn(p)?;
        let work = WorkDir::new()?;
        let l = p.entry.launch(p.limits, p.threads, p.devices, vec!["serve".into()])?;
        registry::note(&format!("add-on {} {}: functions", p.entry.description.name, p.entry.description.version));
        let mut c = start(&l, &work)?;
        let said = listen(&mut c);
        let (Some(stdin), Some(stdout)) = (c.stdin.take(), c.stdout.take()) else { end(&mut c); return Err(Refusal::Io("a process without pipes".into())) };
        let (to, rx) = mpsc::sync_channel(AHEAD);
        let (tx, from) = mpsc::sync_channel(WAITING);
        let limits = p.limits;
        let a = thread::Builder::new().name("vcol-addon-writes".into()).spawn(move || writer(stdin, rx));
        let b = thread::Builder::new().name("vcol-addon-reads".into()).spawn(move || reader(stdout, &tx, &limits, &Mutex::new((0, 0))));
        let mut t = Self { name: p.name().to_owned(), seconds: p.limits.seconds, child: Some(c), to: Some(to), from: Some(from), said, failed: false, _work: work, _turn: turn };
        if a.is_err() || b.is_err() { return Err(Refusal::Io("no thread for an add-on".into())); }
        let mut hello = message::hello(&p.limits);
        hello[..4].copy_from_slice(&protocol.to_le_bytes());
        t.send(kind::HELLO, hello, Vec::new())?;
        match t.answer()? {
            Answer::Is(d) if *d == p.entry.description => Ok(t),
            Answer::Is(_) => Err(t.broken("it says something else about itself than when it was added")),
            _ => Err(t.broken("it did not say who it is")),
        }
    }
    pub fn send(&mut self, kind: u8, head: Vec<u8>, body: Vec<u8>) -> Result<()> {
        let until = Instant::now() + Duration::from_secs(self.seconds.into());
        let mut s = Outgoing::Message { kind, head, body };
        loop {
            let Some(to) = &self.to else { return Err(Refusal::Invalid("this add-on has ended".into())) };
            match to.try_send(s) {
                Ok(()) => return Ok(()),
                Err(TrySendError::Full(b)) if Instant::now() < until => { s = b; thread::sleep(Duration::from_millis(2)); }
                Err(_) => return Err(self.broken(&format!("it took nothing for {} seconds, or it has ended", self.seconds))),
            }
        }
    }
    /// The next answer; a refusal of the add-on is given as an error.
    pub fn answer(&mut self) -> Result<Answer> {
        let Some(from) = &self.from else { return Err(Refusal::Invalid("this add-on has ended".into())) };
        match from.recv_timeout(Duration::from_secs(self.seconds.into())) {
            Ok(Event::Answer(Answer::Refused(r))) => Err(self.mark(r)),
            Ok(Event::Answer(a)) => Ok(a),
            Ok(Event::Bad(r)) => Err(self.mark(r)),
            Ok(Event::End) | Err(RecvTimeoutError::Disconnected) => { let t = last_words(&self.said); Err(self.broken(&format!("it ended while it worked{t}"))) }
            Err(RecvTimeoutError::Timeout) => { let s = self.seconds; Err(self.broken(&format!("it was silent for {s} seconds"))) }
        }
    }
    pub fn broken(&mut self, what: &str) -> Refusal { self.mark(Refusal::Broken(what.into())) }
    fn mark(&mut self, r: Refusal) -> Refusal {
        let first = !std::mem::replace(&mut self.failed, true);
        let name = self.name.clone();
        let named = |t: String| if t.starts_with("the add-on ") { t } else { format!("the add-on {name}: {t}") };
        let r = match r { Refusal::Broken(t) => { if first { has_failed(&name); } Refusal::Broken(named(t)) } Refusal::Unsupported(t) => Refusal::Unsupported(named(t)), r => r };
        self.to = None;                                               // after a fault nothing more is sent
        if first { registry::note(&r.to_string()); }
        r
    }
}
impl Drop for Talk {
    fn drop(&mut self) {
        self.to = None;                                               // the end of its input: it may end by itself
        if let Some(c) = &mut self.child { if wait(c, Duration::from_millis(500)).is_none() { end(c); } }
        self.from = None;
    }
}
