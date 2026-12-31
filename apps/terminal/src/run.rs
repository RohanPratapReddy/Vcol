//! The program vcol does all the work; here it is started, watched and stopped.
use std::collections::HashMap;
use std::io::{Read, Write};
use std::path::PathBuf;
use std::process::{Child, Command, Stdio};
use std::sync::{atomic::{AtomicBool, Ordering}, mpsc::Sender, Arc, Mutex};
use std::time::{Duration, Instant};
/// More of an answer than this is not kept
pub const MOST: usize = 16 << 20;

#[derive(Clone, Default, Debug)]
pub struct Out { pub code: i32, pub out: String, pub err: String, pub ms: u128, pub cut: bool, pub stopped: bool }
#[derive(Default)]
pub struct Live { pub out: Mutex<Vec<u8>>, pub err: Mutex<Vec<u8>>, child: Mutex<Option<Child>>, stop: AtomicBool, cut: AtomicBool }
/// How far vcol is: {"progress":"reading","done":N,"total":N,"whole":41.5} on its standard error, asked for with VCOL_PROGRESS
const FAR: &str = "{\"progress\":";
fn without(t: &str) -> String { if !t.contains(FAR) { return t.into() } t.split_inclusive('\n').filter(|l| !l.starts_with(FAR)).collect() }
/// whole: percent of the command. Not every command can tell it: then it is percent of the step
#[derive(Debug, PartialEq)]
pub struct Far { pub step: String, pub percent: u32, pub whole: bool }
fn far(b: &[u8]) -> Option<Far> {
    let b = &b[b.len().saturating_sub(8192)..]; let t = String::from_utf8_lossy(&b[..b.iter().rposition(|c| *c == b'\n')?]).into_owned(); let l = t.lines().rfind(|l| l.starts_with(FAR))?;
    let j = crate::json::parse(l)?; let (n, all) = (j.get("done").int(), j.get("total").int()); if all <= 0 { return None } let step = j.get("progress").show();
    if let Some(w) = j.get("whole").num() { return Some(Far { step, percent: w.clamp(0.0, 100.0) as u32, whole: true }) } Some(Far { step, percent: (n.clamp(0, all) as f64 * 100.0 / all as f64) as u32, whole: false })
}
impl Live {
    /// How much of it is done, and the step it is in. None: vcol does not know, or not yet
    pub fn far(&self) -> Option<Far> { far(&self.err.lock().unwrap_or_else(|e| e.into_inner())) }
    pub fn stop(&self) { self.stop.store(true, Ordering::SeqCst); if let Some(c) = self.child.lock().unwrap_or_else(|e| e.into_inner()).as_mut() { kill(c) } }
    /// The last lines, while it still runs
    pub fn tail(&self, n: usize) -> Vec<String> { let mut o = vec![]; for b in [&self.out, &self.err] { let b = b.lock().unwrap_or_else(|e| e.into_inner()); let s = b.len().saturating_sub(8192); o.extend(String::from_utf8_lossy(&b[s..]).lines().filter(|l| !l.contains("\"progress\":")).map(String::from)) } let k = o.len().saturating_sub(n); o.split_off(k) }
}
#[cfg(unix)]
fn kill(c: &mut Child) {
    // first asked, so that it can put things in order: a mounted folder, an unfinished file
    extern "C" { fn kill(p: i32, s: i32) -> i32; }
    unsafe { kill(c.id() as i32, 15); }
}
#[cfg(not(unix))]
fn kill(c: &mut Child) { let _ = c.kill(); }

pub struct Runner<E> { pub program: PathBuf, pub to: Sender<E>, pub wrap: fn(u64, Out) -> E, pub live: HashMap<u64, Arc<Live>>, next: u64 }
/// Where vcol is: named by VCOL, beside this program, or where the system looks for programs
pub fn program() -> PathBuf {
    if let Some(p) = std::env::var_os("VCOL").filter(|p| !p.is_empty()) { return p.into() }
    let name = if cfg!(windows) { "vcol.exe" } else { "vcol" };
    if let Some(p) = std::env::current_exe().ok().and_then(|p| p.parent().map(|d| d.join(name))).filter(|p| p.is_file()) { return p }
    name.into()
}
/// What lies in the Config.vcol of a folder: lookup files of sets and of versions are no files of their own any more
pub fn kept(folder: &str) -> Vec<String> {
    let a = ["config".into(), "list".into(), crate::gate::path(if folder.is_empty() { "." } else { folder }), "--json".into()]; let o = one(&program(), &a, None, false, &Arc::new(Live::default()));
    crate::view::all(&o.out).iter().map(|x| x.get("name").show()).filter(|x| !x.is_empty()).collect()
}
/// Such a file is there, by itself or in the Config.vcol beside it
pub fn there(path: &str) -> bool {
    let p = std::path::Path::new(path); let Some(name) = p.file_name() else { return p.exists() };
    p.exists() || kept(&p.parent().map(|x| x.to_string_lossy().into_owned()).unwrap_or_default()).iter().any(|x| **x == *name.to_string_lossy())
}
/// The file has versions and branches
pub fn versioned(path: &str) -> bool { path.ends_with(".vcol") && there(&format!("{}.ver.lku", path.strip_suffix(".vcol").unwrap_or(path))) }
impl<E: Send + 'static> Runner<E> {
    pub fn new(to: Sender<E>, wrap: fn(u64, Out) -> E) -> Self { Runner { program: program(), to, wrap, live: HashMap::new(), next: 1 } }
    /// Starts vcol with these words. `whole`: a change, it is never stopped because it says too much
    pub fn start(&mut self, args: &[String], input: Option<Vec<u8>>, whole: bool) -> u64 {
        let id = self.next; self.next += 1; let live = Arc::new(Live::default()); self.live.insert(id, live.clone());
        let (to, wrap, program, args) = (self.to.clone(), self.wrap, self.program.clone(), args.to_vec());
        std::thread::spawn(move || { let o = one(&program, &args, input, whole, &live); let _ = to.send(wrap(id, o)); });
        id
    }
    pub fn stop(&self, id: u64) { if let Some(l) = self.live.get(&id) { l.stop() } }
}
pub fn one(program: &PathBuf, args: &[String], input: Option<Vec<u8>>, whole: bool, live: &Arc<Live>) -> Out {
    let t = Instant::now(); let mut c = Command::new(program);
    c.args(args).stdin(if input.is_some() { Stdio::piped() } else { Stdio::null() }).stdout(Stdio::piped()).stderr(Stdio::piped()).env("NO_COLOR", "1").env("VCOL_PROGRESS", "json");
    #[cfg(unix)] {
        use std::os::unix::process::CommandExt; extern "C" { fn setsid() -> i32; }
        // without a terminal of its own it can neither write into our screen nor read our keys; passwords go through its standard input
        unsafe { c.pre_exec(|| { setsid(); Ok(()) }); }
    }
    #[cfg(windows)] { use std::os::windows::process::CommandExt; c.creation_flags(0x0800_0000); }
    let mut child = match c.spawn() { Ok(x) => x, Err(e) => return Out { code: 127, err: format!("{} cannot be started: {e}\nPut vcol beside this program, or name it in the variable VCOL", program.display()), ..Out::default() } };
    let (out, err, stdin) = (child.stdout.take(), child.stderr.take(), child.stdin.take()); *live.child.lock().unwrap_or_else(|e| e.into_inner()) = Some(child);
    if live.stop.load(Ordering::SeqCst) { live.stop() }
    let feed = std::thread::spawn(move || if let (Some(mut s), Some(b)) = (stdin, input) { let _ = s.write_all(&b); });
    let l = live.clone(); let second = std::thread::spawn(move || if let Some(e) = err { drain(e, &l.err, &l, true) });
    if let Some(o) = out { drain(o, &live.out, live, whole) }
    let _ = second.join(); let _ = feed.join();
    let code = loop {
        if let Some(c) = live.child.lock().unwrap_or_else(|e| e.into_inner()).as_mut() { match c.try_wait() { Ok(Some(s)) => break s.code().unwrap_or(-1), Ok(None) => {} Err(_) => break -1 } }
        std::thread::sleep(Duration::from_millis(2));
    };
    let take = |b: &Mutex<Vec<u8>>| String::from_utf8_lossy(&std::mem::take(&mut *b.lock().unwrap_or_else(|e| e.into_inner()))).into_owned(); let cut = live.cut.load(Ordering::SeqCst);
    Out { code: if cut && !whole { 0 } else { code }, out: take(&live.out), err: without(&take(&live.err)), ms: t.elapsed().as_millis(), cut, stopped: live.stop.load(Ordering::SeqCst) && !cut }
}
fn drain(mut f: impl Read, to: &Mutex<Vec<u8>>, live: &Live, whole: bool) {
    let mut b = vec![0u8; 65536];
    while let Ok(n) = f.read(&mut b) {
        if n == 0 { break }
        let mut o = to.lock().unwrap_or_else(|e| e.into_inner()); let room = MOST.saturating_sub(o.len()); o.extend_from_slice(&b[..n.min(room)]);
        if n > room && !live.cut.swap(true, Ordering::SeqCst) && !whole { drop(o); live.stop() }
    }
}

/// A line into words, as a shell does it: quotes and backslash, nothing else
pub fn words(t: &str) -> Result<Vec<String>, String> {
    let (mut o, mut w, mut open, mut has) = (vec![], String::new(), None, false); let mut it = t.chars().peekable();
    while let Some(c) = it.next() {
        match (open, c) {
            (Some(q), c) if c == q => open = None,
            (None, '"' | '\'') => { open = Some(c); has = true }
            (None | Some('"'), '\\') if !cfg!(windows) || matches!(it.peek(), Some('"' | '\\')) => match it.next() { Some(n) => { if open.is_some() && !matches!(n, '"' | '\\' | '$' | '`') { w.push('\\') } w.push(n); has = true } None => w.push('\\') },
            (None, c) if c.is_whitespace() => if has || !w.is_empty() { o.push(std::mem::take(&mut w)); has = false },
            (_, c) => w.push(c),
        }
    }
    if open.is_some() { return Err("a quote is not closed".into()) }
    if has || !w.is_empty() { o.push(w) }
    Ok(o)
}
/// The words as they can be typed into a shell
pub fn shown(a: &[String]) -> String {
    a.iter().map(|w| if !w.is_empty() && w.chars().all(|c| c.is_alphanumeric() || "-_./=:,@%+~".contains(c)) { w.clone() } else if !w.contains(['"', '$', '`', '\\', '!']) { format!("\"{w}\"") } else { format!("'{}'", w.replace('\'', "'\\''")) }).collect::<Vec<_>>().join(" ")
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn how_far() {
        let t = b"a note\n{\"progress\":\"reading\",\"done\":5,\"total\":10}\n{\"progress\":\"packing\",\"done\":1,\"total\":3}\n{\"progress\":\"pack"; assert_eq!(far(t), Some(Far { step: "packing".into(), percent: 33, whole: false })); assert_eq!(far(b"{\"progress\":\"packing\",\"done\":1,\"total\":3,\"whole\":61.9}\n"), Some(Far { step: "packing".into(), percent: 61, whole: true })); assert_eq!(far(b"a note\n"), None); assert_eq!(far(b""), None);
        assert_eq!(without("a\n{\"progress\":\"x\",\"done\":0,\"total\":1}\nb"), "a\nb");
    }
    #[test]
    fn there_and_back() { for a in [vec!["set", "a b.vcol", "x='1'", "-w", "id = \"7\" $x"], vec!["", "é", "a\\b"]] { let a: Vec<String> = a.iter().map(|x| x.to_string()).collect(); assert_eq!(words(&shown(&a)).unwrap(), a) } assert!(words("a 'b").is_err()); assert!(words("  ").unwrap().is_empty()) }
}
