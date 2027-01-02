//! Which add-ons are there. One file in the folder for settings of this account, and beside it Vcol's own copy of each add-on. Every program of Vcol asks here; none has a list of its own.
#![forbid(unsafe_code)]
use crate::conditions::{devices_here, Asker, Conditions, Now, Place, ALL_LOCKS};
use crate::json::Json;
use crate::wishes;
use crate::secrets;
use crate::description::Description;
use crate::message::{Open, Packet};
use crate::process::{self, lock, Launch, Session};
use crate::table::{Call, Row, Values};
use crate::wire::{Dec, Enc};
use crate::words::{printable, Limits, Operation, ShortName, Time};
use crate::{invalid, io, Refusal, Result};
use sha2::{Digest, Sha256};
use std::ffi::{c_char, c_int, CString};
use std::fs;
use std::io::{Read, Write};
use std::path::{Component, Path, PathBuf};
use std::sync::{Arc, Mutex, OnceLock};
use std::time::{SystemTime, UNIX_EPOCH};

/* ---------------------------------------------------------------- what C has said once */

#[derive(Clone)]
pub struct Setup {
    pub folder: PathBuf,
    /// The program vcol, which starts anew as the launcher.
    pub launcher: Option<PathBuf>,
    pub asker: Asker,
    /// Keeps the signal for closed pipes away from the thread that calls it.
    pub quiet: Option<extern "C" fn(std::ffi::c_int)>,
    /// Name, what for -> 1: yes. Only a program with a terminal has it.
    pub ask: Option<extern "C" fn(*const c_char, *const c_char) -> c_int>,
    pub log: Option<extern "C" fn(*const c_char)>,
    /// The folder of addon.json (wishes.rs). None: there is none, and the registry alone counts.
    pub settings: Option<PathBuf>,
}
static SETUP: Mutex<Option<Setup>> = Mutex::new(None);
pub fn set_up(s: Setup) { *lock(&SETUP) = Some(s); }
fn setup() -> Result<Setup> { lock(&SETUP).clone().ok_or_else(|| Refusal::Nobody("add-ons are not set up in this program".into())) }
pub fn folder() -> Result<PathBuf> { Ok(setup()?.folder) }
pub fn launcher() -> Result<PathBuf> {
    setup()?.launcher.ok_or_else(|| Refusal::Io("the program vcol is needed to start an add-on, and nobody has said where it is (VCOL_BOX, or box_program)".into()))
}
pub fn settings() -> Option<PathBuf> { setup().ok().and_then(|s| s.settings) }
pub fn asker() -> Asker { setup().map_or(Asker::Program, |s| s.asker) }
pub(crate) fn quiet(fd: std::ffi::c_int) { if let Some(f) = lock(&SETUP).as_ref().and_then(|s| s.quiet) { f(fd); } }
pub(crate) fn note(t: &str) {
    let f = lock(&SETUP).as_ref().and_then(|s| s.log);
    if let (Some(f), Ok(t)) = (f, CString::new(t)) { f(t.as_ptr()); }
}
pub fn nanos() -> u128 { SystemTime::now().duration_since(UNIX_EPOCH).map_or(0, |d| d.as_nanos()) }

/* ---------------------------------------------------------------- files */

const FILES_MOST: usize = 4096;
const BYTES_MOST: u64 = 1 << 30;

/// Closed to all other accounts. On Windows the folder for settings is that already.
pub(crate) fn make_dir(p: &Path) -> Result<()> {
    let mut b = fs::DirBuilder::new();
    b.recursive(true);
    #[cfg(unix)]
    { use std::os::unix::fs::DirBuilderExt; b.mode(0o700); }
    b.create(p).map_err(|e| io(p, e))
}
fn close_to_others(p: &Path, run: bool) -> Result<()> {
    #[cfg(unix)]
    { use std::os::unix::fs::PermissionsExt; fs::set_permissions(p, fs::Permissions::from_mode(if run { 0o500 } else { 0o400 })).map_err(|e| io(p, e))?; }
    #[cfg(not(unix))]
    let _ = (p, run);
    Ok(())
}
/// All files below `dir`, by name. Links are refused: what they lead to could be changed later.
fn files(dir: &Path) -> Result<Vec<(String, PathBuf, fs::Metadata)>> {
    let (mut out, mut todo, mut bytes) = (Vec::new(), vec![(String::new(), dir.to_path_buf())], 0u64);
    while let Some((name, d)) = todo.pop() {
        for e in fs::read_dir(&d).map_err(|e| io(&d, e))? {
            let e = e.map_err(|e| io(&d, e))?;
            let p = e.path();
            let own = e.file_name().into_string().map_err(|_| Refusal::Invalid(format!("{}: a name that is not UTF-8", p.display())))?;
            let rel = if name.is_empty() { own } else { format!("{name}/{own}") };
            let m = fs::symlink_metadata(&p).map_err(|e| io(&p, e))?;
            if m.is_dir() { todo.push((rel, p)); } else if m.is_file() { bytes = bytes.saturating_add(m.len()); out.push((rel, p, m)); } else { return invalid(format!("{}: only files and folders can belong to an add-on, no links", p.display())); }
            if out.len() + todo.len() > FILES_MOST || bytes > BYTES_MOST { return invalid(format!("{}: an add-on has at most {FILES_MOST} files and {} MiB", dir.display(), BYTES_MOST >> 20)); }
        }
    }
    out.sort_by(|a, b| a.0.cmp(&b.0));
    Ok(out)
}
fn sha_file(p: &Path) -> Result<[u8; 32]> {
    let mut f = fs::File::open(p).map_err(|e| io(p, e))?;
    let (mut h, mut b) = (Sha256::new(), vec![0u8; 1 << 16]);
    loop {
        match f.read(&mut b).map_err(|e| io(p, e))? { 0 => return Ok(h.finalize().into()), n => h.update(&b[..n]) }
    }
}
/// One SHA-256 for all names and bytes. The lengths stand in it, so that no other folder can give the same row of bytes.
fn sha_all(dir: &Path) -> Result<[u8; 32]> {
    let mut h = Sha256::new();
    for (name, p, m) in files(dir)? {
        h.update((name.len() as u64).to_le_bytes());
        h.update(name.as_bytes());
        h.update(m.len().to_le_bytes());
        h.update(sha_file(&p)?);
    }
    Ok(h.finalize().into())
}
/// Sizes and times: a quick look that nothing was changed since the SHA-256 was compared in this process.
fn stamp(dir: &Path) -> Result<[u8; 32]> {
    let mut h = Sha256::new();
    for (name, _, m) in files(dir)? {
        h.update((name.len() as u64).to_le_bytes());
        h.update(name.as_bytes());
        h.update(m.len().to_le_bytes());
        h.update(m.modified().ok().and_then(|t| t.duration_since(UNIX_EPOCH).ok()).map_or(0, |d| d.as_nanos()).to_le_bytes());
    }
    Ok(h.finalize().into())
}
fn hex(b: &[u8]) -> String { b.iter().map(|x| format!("{x:02x}")).collect() }

/* ---------------------------------------------------------------- entries */

/// One add-on that is registered. Can only come from `Candidate::accept` or from the file that it wrote.
#[derive(Debug, Clone, PartialEq)]
pub struct Entry {
    pub description: Description,
    pub owner: Conditions,
    /// Where it came from, for people.
    pub source: String,
    /// Name of the folder with the copy, and of the wrapper in it.
    folder: String,
    program: String,
    with: Option<String>,
    pub sha256: [u8; 32],
    pub on: bool,
    pub added: i64,
}
fn inside(s: &str) -> Result<&str> {
    let good = !s.is_empty() && !s.contains('\\') && Path::new(s).components().all(|c| matches!(c, Component::Normal(_)));
    if good { Ok(s) } else { invalid("a path that leads elsewhere") }
}
impl Entry {
    fn write(&self, e: &mut Enc) {
        self.description.write(e);
        e.text(&self.owner.to_string()).text(&self.source).text(&self.folder).text(&self.program).text(self.with.as_deref().unwrap_or("")).bytes(&self.sha256).u8(self.on.into()).i64(self.added);
    }
    fn read(d: &mut Dec<'_>) -> Result<Self> {
        Ok(Self {
            description: Description::read(d)?,
            owner: Conditions::parse(d.text(1 << 16)?, true)?,
            source: d.text(1 << 16)?.into(),
            folder: inside(d.text(256)?)?.into(),
            program: inside(d.text(4096)?)?.into(),
            with: Some(d.text(1 << 16)?.to_owned()).filter(|s| !s.is_empty()),
            sha256: d.bytes(32)?.try_into().map_err(|_| Refusal::Invalid("a SHA-256 of a wrong length".into()))?,
            on: d.flag()?,
            added: d.i64()?,
        })
    }
    fn dir(&self) -> Result<PathBuf> { Ok(folder()?.join(&self.folder)) }
    /// Something of it may still be used: a row of its table, or its functions (an add-on may have only functions).
    fn left(&self) -> bool { self.rows().any(|_| true) || (!self.description.functions.is_empty() && crate::functions::allowed_use(&self.owner)) }
    pub fn launch(&self, limits: Limits, threads: u32, devices: u8, words: Vec<String>) -> Result<Launch> {
        let folder = self.dir()?;
        Ok(Launch { name: self.description.name.to_string(), program: folder.join(&self.program), folder, with: self.with.as_ref().map(PathBuf::from), helpers: !self.description.helpers.is_empty(), without: self.owner.without, threads, devices, limits, words })
    }
    /// The copy is the one that was added. The whole SHA-256 once in a process, after that sizes and times.
    pub fn unchanged(&self) -> Result<()> {
        type Seen = Vec<([u8; 32], [u8; 32])>;
        static SEEN: Mutex<Seen> = Mutex::new(Vec::new());
        let dir = self.dir()?;
        let now = stamp(&dir)?;
        if lock(&SEEN).iter().any(|(s, t)| *s == self.sha256 && *t == now) { return Ok(()); }
        if sha_all(&dir)? != self.sha256 { return Err(Refusal::NotAllowed(format!("the add-on {}: its files are not those that were added. Add it again", self.description.name))); }
        let mut all = lock(&SEEN);
        all.retain(|(s, _)| *s != self.sha256);
        all.push((self.sha256, now));
        Ok(())
    }
    /// Rows that the owner has left, each with its number.
    pub fn rows(&self) -> impl Iterator<Item = (usize, &Row)> {
        self.description.rows.iter().enumerate().filter(move |(_, r)| r.codecs.iter().any(|c| self.answers(r, r.operation, c)))
    }
    fn answers(&self, r: &Row, o: Operation, codec: &ShortName) -> bool {
        r.operation == o && r.codecs.contains(codec) && [&self.owner, &self.description.conditions, &r.conditions].iter().all(|c| c.covers(o, &r.utility, codec))
    }
    /// Two add-ons, one question?
    fn meets(&self, o: &Self) -> Option<String> {
        for (_, a) in self.rows() {
            for (_, b) in o.rows() {
                let both = a.codecs.iter().find(|c| self.answers(a, a.operation, c) && o.answers(b, a.operation, c));
                let apart = [&self.owner, &self.description.conditions, &a.conditions].iter().any(|x| [&o.owner, &o.description.conditions, &b.conditions].iter().any(|y| x.apart(y)));
                if let (Some(c), false) = (both, apart) { return Some(format!("{} already answers {} for {c}. Conditions such as codecs= or in= keep two add-ons apart", o.description.name, a.operation)); }
            }
        }
        None
    }
    pub fn level(&self) -> &'static str { if self.owner.without == 0 { "locked" } else { "partly locked" } }
    /// The wrapper in Vcol's copy: what `link` of addon.json leads to.
    pub fn program_path(&self) -> Result<PathBuf> { Ok(self.dir()?.join(&self.program)) }
    pub fn with_path(&self) -> Option<&str> { self.with.as_deref() }
}

/* ---------------------------------------------------------------- addon.json */

/// The mark that this registry stands in one addon.json: its folder. From then on, what is not there does not start. Another folder (a new installation) does not count until the registry was
/// written into it, by `vcol addon sync`, `vcol setup` or any change: so nothing that was allowed stops by itself.
const MARK: &str = "addon.json.mark";
fn marked() -> bool {
    let (Ok(d), Some(s)) = (folder(), settings()) else { return false };
    fs::read(d.join(MARK)).is_ok_and(|b| b == s.as_os_str().as_encoded_bytes())
}
fn mark() -> Result<()> {
    let s = settings().ok_or_else(|| Refusal::Nobody("this program has no folder for addon.json".into()))?;
    let d = folder()?;
    if !d.is_dir() {                                                 // an account that never had an add-on
        fs::create_dir_all(&d).map_err(|e| io(&d, e))?;
        #[cfg(unix)]
        { use std::os::unix::fs::PermissionsExt; fs::set_permissions(&d, fs::Permissions::from_mode(0o700)).map_err(|e| io(&d, e))?; }
    }
    let p = d.join(MARK);
    let t = p.with_extension(format!("mark.{}-{}", std::process::id(), nanos()));
    let mut o = fs::OpenOptions::new();
    o.write(true).create_new(true);
    #[cfg(unix)]
    { use std::os::unix::fs::OpenOptionsExt; o.mode(0o600); }
    let r = o.open(&t).and_then(|mut f| { f.write_all(s.as_os_str().as_encoded_bytes())?; f.sync_all() }).and_then(|()| fs::rename(&t, &p));
    r.map_err(|e| { let _ = fs::remove_file(&t); io(&p, e) })
}
fn same_path(a: &Path, b: &Path) -> bool {
    a == b || matches!((fs::canonicalize(a), fs::canonicalize(b)), (Ok(x), Ok(y)) if x == y)
}
/// May it start, as far as addon.json is concerned? Ok(Some(..)): narrower conditions that stand there and count as well.
pub fn wished(e: &Entry) -> Result<Option<Conditions>> {
    let Some(dir) = settings() else { return Ok(None) };
    let name = e.description.name.as_str();
    if !marked() { return Ok(None); }                                // addon.json does not speak for this registry yet
    let w = wishes::current(&dir)?;
    let file = dir.join(wishes::FILE);
    if !w.there { return Err(Refusal::NotAllowed(format!("{} is missing, so no add-on starts. vcol setup makes an empty one; vcol addon sync then removes what is not in it", file.display()))); }
    if let Some(x) = w.wrong_with(name) { return Err(Refusal::NotAllowed(format!("{} line {}: {}", file.display(), x.line, x.why))); }
    let Some(x) = w.find(name) else { return Err(Refusal::NotAllowed(format!("{name} is not in {}: it was unlinked there. vcol addon sync removes it here as well", file.display()))) };
    let again = || Refusal::NotAllowed(format!("{name} was changed in {} (line {}): vcol addon sync checks it and asks", file.display(), x.line));
    if x.kind != wishes::Kind::Wrapper { return Err(again()); }
    if !x.on { return Err(Refusal::NotAllowed(format!("{name} is switched off in {} (line {})", file.display(), x.line))); }
    if x.path.as_deref().is_some_and(|p| !same_path(p, Path::new(&e.source))) { return Err(again()); }
    if x.with.as_deref().map(Path::to_path_buf) != e.with.as_deref().map(PathBuf::from) && !matches!((&x.with, &e.with), (Some(a), Some(b)) if same_path(a, Path::new(b))) { return Err(again()); }
    if let Some(l) = &x.link { if !wishes::leads_to(&dir, l, &e.program_path()?)? { return Err(Refusal::NotAllowed(format!("the link {l} of {name} leads elsewhere than Vcol's copy. vcol addon sync makes it anew"))); } }
    secrets::check(&folder()?, name, &e.program_path()?, x.hash)?;     // the file behind the link, with the number of the last yes (install-folder.md 4b)
    if let Some(c) = &x.limits {
        // fewer missing locks or less hardware cannot be added to a permit afterwards: such a change waits for sync
        if e.owner.without & !c.without != 0 || e.owner.devices & !c.devices != 0 { return Err(again()); }
        return Ok(Some(c.clone()));
    }
    Ok(None)
}
/// Before a change of the registry: an addon.json that speaks for it and cannot be read refuses the change, so that the two never say different things (a broken file is never written over).
fn wishes_readable() -> Result<()> {
    let Some(d) = settings() else { return Ok(()) };
    if marked() && d.join(wishes::FILE).exists() { wishes::current(&d).map_err(|e| Refusal::NotAllowed(format!("{e}. Nothing was changed: repair it first")))?; }
    Ok(())
}
/// After a change of the registry: the entry in addon.json says the same. The first time all of the registry is written.
fn wish_wrapper(e: &Entry) -> Result<()> {
    if settings().is_none() { return Ok(()); }
    if !marked() { return take_over().map(drop); }
    write_one(e)
}
fn write_one(e: &Entry) -> Result<()> {
    let Some(dir) = settings() else { return Ok(()) };
    let name = e.description.name.clone();
    let link = wishes::make_link(&dir, &name, &e.program_path()?)?;
    // the copy is the one that was allowed: only then a new number and hash. Else it stands there without one, and does not start until it is confirmed
    let hash = e.unchanged().and_then(|()| secrets::stamp_new(&folder()?, name.as_str(), &e.program_path()?)).ok();
    let limits = wishes::limits_json(&e.owner);
    wishes::edit(&dir, |d| {
        let x = d.take(name.as_str());
        x.set("lang", Json::Text("any".into()));
        x.set("type", Json::Text("wrapper".into()));
        x.set("path", Json::Text(e.source.clone()));
        x.set("link", Json::Text(link.clone()));
        match &hash { Some(h) => x.set("hash", Json::Text(secrets::hex(h))), None => x.remove("hash") }
        match &e.with { Some(w) => x.set("with", Json::Text(w.clone())), None => x.remove("with") }
        if e.on { x.remove("on") } else { x.set("on", Json::Bool(false)) }
        match &limits { Some(l) => x.set("limits", l.clone()), None => x.remove("limits") }
        x.set("version", Json::Text(e.description.version.as_str().into()));
        if !e.description.licence.as_str().is_empty() { x.set("licence", Json::Text(e.description.licence.as_str().into())); }
        Ok(())
    }).map_err(|x| Refusal::Io(format!("the registry was changed, but not {}: {x}. Until it is, {name} does not start", dir.join(wishes::FILE).display())))
}
/// One field of the entry, the others as the owner left them. Without an entry: all of it.
fn wish_field(e: &Entry, f: impl Fn(&mut Json)) -> Result<()> {
    let Some(dir) = settings() else { return Ok(()) };
    let name = e.description.name.as_str();
    if !marked() || !wishes::current(&dir)?.entries.iter().any(|w| w.name.as_str() == name) { return wish_wrapper(e); }
    wishes::edit(&dir, |d| { if let Some(x) = d.find(name) { f(x); } Ok(()) })
}
fn unwish(name: &str) -> Result<()> {
    let Some(dir) = settings() else { return Ok(()) };
    if !marked() { take_over()?; }
    wishes::edit(&dir, |d| Ok(d.remove(name)))?;
    wishes::drop_link(&dir, name);
    secrets::forget(&folder()?, name)
}
/// `vcol addon unlink NAME`: out of addon.json, and out of the registry when it is there.
pub fn unlink(name: &str) -> Result<()> {
    if current()?.find(name).is_ok() { return remove(name); }
    let dir = settings().ok_or_else(|| Refusal::Nobody("this program has no folder for addon.json".into()))?;
    if !wishes::edit(&dir, |d| Ok(d.remove(name)))? { return Err(Refusal::Nobody(format!("there is no {} in addon.json", printable(name, 40)))); }
    wishes::drop_link(&dir, name);
    if let Ok(f) = folder() { secrets::forget(&f, name)?; }
    Ok(())
}
/// Writes every add-on of the registry into addon.json that is not there yet. For a registry from before addon.json, once; and by `vcol addon sync`.
pub fn take_over() -> Result<usize> {
    if settings().is_none() { return Ok(0); }
    let mut n = 0;
    for e in &current()?.entries { write_one(e)?; n += 1; }
    if let Some(d) = settings() { if !d.join(wishes::FILE).exists() { wishes::edit(&d, |_| Ok(()))?; } }      // also an empty registry stands in it now
    mark()?;
    Ok(n)
}
/// What `vcol addon sync` has to do, as JSON: [{"do": "add" | "set" | "on" | "off" | "forget" | "link" | "wrong" | "later" | "take over", "name", ..}]. Changes nothing.
pub fn plan() -> Result<String> {
    let dir = settings().ok_or_else(|| Refusal::Nobody("this program has no folder for addon.json".into()))?;
    let w = wishes::current(&dir)?;
    let r = current()?;
    let mut out: Vec<String> = Vec::new();
    let quote = |s: &str| { let mut q = String::new(); crate::picture::quote(&mut q, s); q };
    // first the registry into addon.json, then plan again. A file that was there and is gone: the program asks first
    if !marked() || !w.there { return Ok(format!("[{{\"do\":\"take over\",\"missing\":{}}}]", marked() && !w.there)); }
    for x in &w.wrong { out.push(format!("{{\"do\":\"wrong\",\"line\":{},\"name\":{},\"why\":{}}}", x.line, quote(x.name.as_deref().unwrap_or("")), quote(&x.why))); }
    for x in &w.entries {
        let n = quote(x.name.as_str());
        match x.kind {
            wishes::Kind::Library => out.push(format!("{{\"do\":\"later\",\"name\":{n},\"why\":\"libraries ({}) are not built yet\"}}", x.lang)),
            wishes::Kind::Program => {
                let ok = match (&x.path, &x.link) { (Some(p), Some(l)) => wishes::leads_to(&dir, l, p).unwrap_or(false), (Some(_), None) => false, (None, _) => true };
                if !ok { out.push(format!("{{\"do\":\"link\",\"name\":{n}}}")); }
                // the link is made anew first; then the hash counts for the file of the path
                let hashed = if ok { program_hash(&dir, x) } else { x.path.as_ref().map_or(Ok(()), |p| secrets::check(&folder()?, x.name.as_str(), p, x.hash)) };
                if let Err(why) = hashed { out.push(format!("{{\"do\":\"confirm\",\"name\":{n},\"why\":{}}}", quote(&why.to_string()))); }
            }
            wishes::Kind::Wrapper => {
                let Some(path) = &x.path else { out.push(format!("{{\"do\":\"wrong\",\"line\":{},\"name\":{n},\"why\":\"a wrapper needs a path: the link alone does not say where it came from\"}}", x.line)); continue };
                let conditions = x.limits.as_ref().map(ToString::to_string).unwrap_or_default();
                let p = quote(&path.display().to_string());
                let with = x.with.as_ref().map_or("null".into(), |w| quote(&w.display().to_string()));
                match r.find(x.name.as_str()) {
                    Err(_) => out.push(format!("{{\"do\":\"add\",\"name\":{n},\"path\":{p},\"with\":{with},\"conditions\":{},\"on\":{}}}", quote(&conditions), x.on)),
                    Ok(e) => {
                        let moved = !same_path(path, Path::new(&e.source)) || x.with.as_ref().map(|w| w.display().to_string()) != e.with.clone();
                        if moved { out.push(format!("{{\"do\":\"add\",\"name\":{n},\"path\":{p},\"with\":{with},\"conditions\":{},\"on\":{},\"again\":true}}", quote(&conditions), x.on)); continue; }
                        let c = x.limits.clone().unwrap_or_default();
                        { let c = &c; if *c != e.owner { out.push(format!("{{\"do\":\"set\",\"name\":{n},\"conditions\":{},\"wider\":{}}}", quote(&conditions), e.owner.widens(c))); } }
                        if x.on != e.on { out.push(format!("{{\"do\":\"{}\",\"name\":{n}}}", if x.on { "on" } else { "off" })); }
                        let linked = x.link.as_ref().is_some_and(|l| e.program_path().is_ok_and(|p| wishes::leads_to(&dir, l, &p).unwrap_or(false)));
                        if !linked { out.push(format!("{{\"do\":\"link\",\"name\":{n}}}")); }
                        // Vcol's copy, which the link is made to lead to
                        if let Err(why) = e.program_path().and_then(|p| secrets::check(&folder()?, x.name.as_str(), &p, x.hash)) { out.push(format!("{{\"do\":\"confirm\",\"name\":{n},\"why\":{}}}", quote(&why.to_string()))); }
                    }
                }
            }
        }
    }
    for e in &r.entries {
        let n = e.description.name.as_str();
        if w.find(n).is_none() && w.wrong_with(n).is_none() { out.push(format!("{{\"do\":\"forget\",\"name\":{}}}", quote(n))); }
    }
    Ok(format!("[{}]", out.join(",")))
}
/// The file behind the link of a program of addon.json, against its hash.
fn program_hash(dir: &Path, x: &wishes::Wish) -> Result<()> {
    let at = match (&x.path, &x.link) { (_, Some(l)) => wishes::follow(dir, l)?, (Some(p), None) => p.clone(), (None, None) => return invalid("it needs a path") };
    secrets::check(&folder()?, x.name.as_str(), &at, x.hash)
}
/// A yes again, after the question of `vcol addon sync`: a new random number and hash for the file that is there now. For an add-on, only when Vcol's copy is the one that was allowed.
pub fn confirm(name: &str) -> Result<()> {
    let dir = settings().ok_or_else(|| Refusal::Nobody("this program has no folder for addon.json".into()))?;
    if let Ok(e) = current()?.find(name) { e.unchanged()?; return write_one(e); }
    let w = wishes::current(&dir)?;
    let x = w.find(name).ok_or_else(|| Refusal::Nobody(format!("there is no {} in addon.json", printable(name, 40))))?;
    if x.kind != wishes::Kind::Program { return Err(Refusal::Nobody(format!("{name} is not registered: vcol addon sync adds it first"))); }
    let p = match (&x.path, &x.link) { (Some(p), _) => p.clone(), (None, Some(l)) => wishes::follow(&dir, l)?, (None, None) => return invalid("it needs a path") };
    wishes::set_program(&dir, Some(&folder()?), name, Some(&p), &[])
}
/// At the start of `vcol app`: every entry of addon.json and of the registry, checked as it would be before it starts. Changes nothing. -> [{"name", "why"}], one for each that would not start.
pub fn scan() -> Result<String> {
    let quote = |s: &str| { let mut q = String::new(); crate::picture::quote(&mut q, s); q };
    let Some(dir) = settings() else { return Ok("[]".into()) };
    let mut out: Vec<(String, String)> = Vec::new();
    match wishes::current(&dir) {
        Err(e) => out.push(("addon.json".into(), e.to_string())),
        Ok(w) => {
            for x in &w.wrong { out.push((x.name.clone().unwrap_or_else(|| "addon.json".into()), format!("line {}: {}", x.line, x.why))); }
            let r = current()?;
            for e in r.entries.iter().filter(|e| e.on) {
                if let Err(why) = e.unchanged().and_then(|()| wished(e)) { out.push((e.description.name.to_string(), why.to_string())); }
            }
            for x in &w.entries {
                match x.kind {
                    wishes::Kind::Program if x.on => { if let Err(why) = program_hash(&dir, x) { out.push((x.name.to_string(), why.to_string())); } }
                    wishes::Kind::Wrapper if r.find(x.name.as_str()).is_err() => out.push((x.name.to_string(), "it is not registered yet: vcol addon sync adds it".into())),
                    _ => {}
                }
            }
        }
    }
    Ok(format!("[{}]", out.iter().map(|(n, w)| format!("{{\"name\":{},\"why\":{}}}", quote(n), quote(w))).collect::<Vec<_>>().join(",")))
}
/// The link of one add-on or program, anew.
pub fn relink(name: &str) -> Result<()> {
    let dir = settings().ok_or_else(|| Refusal::Nobody("this program has no folder for addon.json".into()))?;
    let w = wishes::current(&dir)?;
    if let Ok(e) = current()?.find(name) {
        if w.find(name).is_none() { return wish_wrapper(e); }
        let link = wishes::make_link(&dir, &e.description.name, &e.program_path()?)?;
        return wishes::edit(&dir, |d| { if let Some(x) = d.find(name) { x.set("link", Json::Text(link.clone())); } Ok(()) });
    }
    let x = w.find(name).ok_or_else(|| Refusal::Nobody(format!("there is no {name} in addon.json")))?;
    let p = x.path.clone().ok_or_else(|| Refusal::Invalid(format!("{name} has no path to link to")))?;
    let link = wishes::make_link(&dir, &x.name, &p)?;
    wishes::edit(&dir, |d| { if let Some(e) = d.find(name) { e.set("link", Json::Text(link.clone())); } Ok(()) })
}

/* ---------------------------------------------------------------- the file */

#[derive(Debug, Clone, Default)]
pub struct Registry { pub entries: Vec<Arc<Entry>> }
const MAGIC: &[u8; 8] = b"VCOLADD1";
const LIST: &str = "addons.reg";

impl Registry {
    fn read(p: &Path) -> Result<Self> {
        let f = match fs::File::open(p) { Ok(f) => f, Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(Self::default()), Err(e) => return Err(io(p, e)) };
        #[cfg(unix)]
        { use std::os::unix::fs::PermissionsExt; let m = f.metadata().map_err(|e| io(p, e))?; if m.permissions().mode() & 0o022 != 0 { return Err(Refusal::NotAllowed(format!("{}: other accounts can write to it", p.display()))); } }
        let mut b = Vec::new();
        f.take(64 << 20).read_to_end(&mut b).map_err(|e| io(p, e))?;
        let bad = |e: String| Refusal::Io(format!("{}: the list of add-ons is damaged ({e})", p.display()));
        let (body, sum) = b.split_at_checked(b.len().saturating_sub(32)).filter(|(b, s)| b.starts_with(MAGIC) && s.len() == 32).ok_or_else(|| bad("too short, or another file".into()))?;
        if Sha256::digest(body).as_slice() != sum { return Err(bad("wrong SHA-256".into())); }
        let mut d = Dec::new(&body[MAGIC.len()..]);
        let entries = d.list(1000, |d| Entry::read(d).map(Arc::new)).map_err(|e| bad(e.to_string()))?;
        d.end().map_err(|e| bad(e.to_string()))?;
        Ok(Self { entries })
    }
    fn write(&self, p: &Path) -> Result<()> {
        let mut e = Enc(MAGIC.to_vec());
        e.list(&self.entries, |e, x| x.write(e));
        let sum = Sha256::digest(&e.0);
        e.0.extend_from_slice(&sum);
        let t = p.with_extension(format!("{}-{}", std::process::id(), nanos()));
        let mut o = fs::OpenOptions::new();
        o.write(true).create_new(true);
        #[cfg(unix)]
        { use std::os::unix::fs::OpenOptionsExt; o.mode(0o600); }
        let r = o.open(&t).and_then(|mut f| { f.write_all(&e.0)?; f.sync_all() }).and_then(|()| fs::rename(&t, p));
        r.map_err(|e| { let _ = fs::remove_file(&t); io(p, e) })
    }
    pub fn find(&self, name: &str) -> Result<&Arc<Entry>> {
        self.entries.iter().find(|e| e.description.name.as_str() == name).ok_or_else(|| Refusal::Nobody(format!("there is no add-on '{}'", printable(name, 40))))
    }
}
/// The list as it is now. Read again only when the file has changed.
pub fn current() -> Result<Arc<Registry>> {
    type Known = Option<(PathBuf, u64, Option<SystemTime>, Arc<Registry>)>;
    static KNOWN: Mutex<Known> = Mutex::new(None);
    let p = folder()?.join(LIST);
    let (len, when) = fs::metadata(&p).map_or((0, None), |m| (m.len(), m.modified().ok()));
    if let Some((q, l, w, r)) = &*lock(&KNOWN) { if *q == p && *l == len && *w == when { return Ok(Arc::clone(r)); } }
    let r = Arc::new(Registry::read(&p)?);
    *lock(&KNOWN) = Some((p, len, when, Arc::clone(&r)));
    Ok(r)
}
/// Changes the list. Two programs at once wait for each other.
fn change<T>(f: impl FnOnce(&mut Registry) -> Result<T>) -> Result<T> {
    let dir = folder()?;
    make_dir(&dir)?;
    let l = dir.join("addons.lock");
    let held = fs::OpenOptions::new().write(true).create(true).truncate(false).open(&l).map_err(|e| io(&l, e))?;
    held.lock().map_err(|e| io(&l, e))?;
    let p = dir.join(LIST);
    let mut r = Registry::read(&p)?;
    let v = f(&mut r)?;
    r.write(&p)?;
    Ok(v)                                                             // closing the file gives the lock back
}

/* ---------------------------------------------------------------- permits */

/// That one row of one add-on may be started once, here and now. Can only come from `choose`.
#[derive(Debug, Clone)]
pub struct Permit {
    pub(crate) entry: Arc<Entry>,
    row: usize,
    pub(crate) limits: Limits,
    pub(crate) processes: u32,
    pub(crate) per_hour: Option<u32>,
    pub(crate) keep: bool,
    /// For one process.
    pub(crate) threads: u32,
    pub(crate) devices: u8,
    pub(crate) now: i64,
    account: Option<String>,
}
impl Permit {
    pub fn row(&self) -> &Row { &self.entry.description.rows[self.row] }
    pub fn name(&self) -> &str { self.entry.description.name.as_str() }
    pub fn limits(&self) -> Limits { self.limits }
    pub fn values(&self, o: &Open) -> Values {
        Values { codec: o.codec.clone(), width: o.want_width, height: o.want_height, from: o.from, to: o.to, step: o.step, count: o.count, rate: o.rate, channels: o.channels, most_bytes: self.limits.bytes, threads: self.threads, devices: self.devices }
    }
    pub(crate) fn same(&self, o: &Self) -> bool { self.entry == o.entry && self.row == o.row && self.limits == o.limits && self.threads == o.threads && self.devices == o.devices && self.account == o.account }
}
/// What is needed, as Vcol knows it.
#[derive(Debug, Clone)]
pub struct Need { pub operation: Operation, pub codec: ShortName, pub width: u32, pub height: u32, pub seconds: f64, pub threads: u32 }

/// Is there one at all? For deciding quickly whether it is worth to take a file apart.
pub fn any(o: Operation, codec: &ShortName) -> bool {
    current().is_ok_and(|r| r.entries.iter().any(|e| e.on && e.description.rows.iter().any(|x| e.answers(x, o, codec)) && wished(e).is_ok()))
}
/// The row that answers, if all three allow it: Vcol, the wrapper, and the owner.
pub fn choose(need: &Need, place: &Place, now: &Now) -> Result<Permit> {
    let mut why = Refusal::Nobody(format!("no add-on for {} ({}) is switched on", need.codec, need.operation.serves()));
    for e in current()?.entries.iter().filter(|e| e.on) {
        let mut rows = e.description.rows.iter().enumerate().filter(|(_, r)| e.answers(r, need.operation, &need.codec)).peekable();
        if rows.peek().is_none() { continue; }
        let extra = match wished(e) { Ok(x) => x, Err(x) => { why = x; continue } };
        for (k, r) in rows {
            match permit(e, k, r, need, place, now, extra.as_ref()) { Ok(p) => return Ok(p), Err(x) => why = x }
        }
    }
    if matches!(why, Refusal::NotAllowed(_)) {
        note(&why.to_string());
        // clients of a server learn that it is not allowed, not why
        if place.asker == Asker::Server { why = Refusal::NotAllowed(format!("the add-on for {} may not be used here", need.codec)); }
    }
    Err(why)
}
fn permit(e: &Arc<Entry>, k: usize, r: &Row, need: &Need, place: &Place, now: &Now, extra: Option<&Conditions>) -> Result<Permit> {
    let name = e.description.name.as_str();
    let none = Conditions::default();
    let all = [&e.owner, &e.description.conditions, &r.conditions, extra.unwrap_or(&none)];
    let mut limits = Limits::default();
    for c in all {
        c.allows(name, place, now)?;
        c.fits(name, need.width, need.height, need.seconds)?;
        c.limit(&mut limits);
    }
    if all.iter().any(|c| c.ask == Some(true)) { asked(name, need)?; }
    let cores = std::thread::available_parallelism().map_or(1, |n| n.get() as u32);
    Ok(Permit {
        entry: Arc::clone(e), row: k, limits,
        processes: all.iter().filter_map(|c| c.processes).min().unwrap_or(cores),
        per_hour: all.iter().filter_map(|c| c.per_hour).min(),
        keep: e.owner.keep == Some(true) && extra.is_none_or(|x| x.keep != Some(false)),
        threads: all.iter().filter_map(|c| c.threads).chain([if need.threads == 0 { cores } else { need.threads }]).min().unwrap_or(1).max(1),
        devices: devices_here(e.owner.devices),
        now: now.seconds,
        account: place.account.clone(),
    })
}
/// The same for a function in a formula (functions.rs): no row, no codec, no size; the conditions of the owner, the add-on and of addon.json all hold.
pub(crate) fn permit_function(e: &Arc<Entry>, place: &Place, now: &Now, extra: Option<&Conditions>) -> Result<Permit> {
    let name = e.description.name.as_str();
    let none = Conditions::default();
    let all = [&e.owner, &e.description.conditions, extra.unwrap_or(&none)];
    let mut limits = Limits::default();
    for c in all {
        if !crate::functions::allowed_use(c) { return Err(Refusal::NotAllowed(format!("{name} may not be used here: its conditions do not name the use functions"))); }
        c.allows(name, place, now)?;
        c.limit(&mut limits);
    }
    if all.iter().any(|c| c.ask == Some(true)) {
        let need = Need { operation: Operation::FunctionRow, codec: ShortName::new("function")?, width: 0, height: 0, seconds: 0.0, threads: 1 };
        asked(name, &need)?;
    }
    let cores = std::thread::available_parallelism().map_or(1, |n| n.get() as u32);
    Ok(Permit {
        entry: Arc::clone(e), row: usize::MAX, limits,
        processes: all.iter().filter_map(|c| c.processes).min().unwrap_or(cores),
        per_hour: all.iter().filter_map(|c| c.per_hour).min(),
        keep: false,
        threads: all.iter().filter_map(|c| c.threads).min().unwrap_or(1).max(1),
        devices: devices_here(e.owner.devices),
        now: now.seconds,
        account: place.account.clone(),
    })
}
/// `ask=yes`: once in the life of this program, and only where somebody sits at a terminal.
fn asked(name: &str, need: &Need) -> Result<()> {
    static YES: Mutex<Vec<String>> = Mutex::new(Vec::new());
    if lock(&YES).iter().any(|n| n == name) { return Ok(()); }
    let f = setup()?.ask;
    let (Ok(n), Ok(t)) = (CString::new(name), CString::new(need.operation.word())) else { return invalid("a name with a zero") };
    if !f.is_some_and(|f| f(n.as_ptr(), t.as_ptr()) == 1) { return Err(Refusal::NotAllowed(format!("{name} may not be used here: its owner wants to be asked first, and nobody said yes"))); }
    lock(&YES).push(name.into());
    Ok(())
}

/* ---------------------------------------------------------------- registering */

/// Takes a copy away. Windows keeps a container for each copy that ever started: that goes with it.
fn discard(dir: &Path) -> std::io::Result<()> {
    let r = fs::remove_dir_all(dir);
    process::forget_container(dir);
    r
}

/// Copied, described and tried, but not registered. Dropping it takes the copy away.
pub struct Candidate { entry: Entry, dir: PathBuf, taken: bool, pub notes: Vec<String> }
impl Drop for Candidate {
    fn drop(&mut self) { if !self.taken { let _ = discard(&self.dir); } }
}
impl Candidate {
    /// `path`: the wrapper, or a folder in which exactly one file is called wrapper (with any ending). `with`: the interpreter.
    pub fn look(path: &Path, with: Option<&Path>, conditions: &str, now: i64) -> Result<Self> {
        let owner = Conditions::parse(conditions, true)?;
        let root = folder()?;
        make_dir(&root)?;
        clear_old(&root);
        let path = std::path::absolute(path).map_err(|e| io(path, e))?;
        let with = match with {
            None => None,
            Some(w) => {
                let w = std::path::absolute(w).map_err(|e| io(w, e))?;
                if !fs::metadata(&w).map_err(|e| io(&w, e))?.is_file() { return invalid(format!("{}: this is no program", w.display())); }
                Some(w.into_os_string().into_string().map_err(|_| Refusal::Invalid("the path of the interpreter is not UTF-8".into()))?)
            }
        };
        let (from, program) = if fs::metadata(&path).map_err(|e| io(&path, e))?.is_dir() {
            let all = files(&path)?;
            let mut w = all.iter().filter(|(n, ..)| !n.contains('/') && Path::new(n).file_stem().is_some_and(|s| s == "wrapper"));
            let (Some(a), None) = (w.next(), w.next()) else { return invalid(format!("{}: exactly one file with the name 'wrapper' has to lie in the folder", path.display())) };
            let program = a.0.clone();
            (all, program)
        } else {
            let n = path.file_name().and_then(|n| n.to_str()).ok_or_else(|| Refusal::Invalid("the name of the wrapper is not UTF-8".into()))?.to_owned();
            (vec![(n.clone(), path.clone(), fs::metadata(&path).map_err(|e| io(&path, e))?)], n)
        };
        if Path::new(&program).extension().is_some_and(|e| e.eq_ignore_ascii_case("bat") || e.eq_ignore_ascii_case("cmd")) { return invalid("a .bat or .cmd file cannot be a wrapper: it would start a shell"); }

        let name = format!("new-{}-{}", std::process::id(), nanos());
        let dir = root.join(&name);
        make_dir(&dir)?;
        // from here on a failure takes the copy away
        let mut c = Self { entry: Entry { description: nothing()?, owner, source: path.display().to_string(), folder: name, program, with, sha256: [0; 32], on: true, added: now }, dir, taken: false, notes: Vec::new() };
        for (n, p, _) in &from {
            let to = c.dir.join(inside(n)?);
            if let Some(d) = to.parent() { make_dir(d)?; }
            fs::copy(p, &to).map_err(|e| io(p, e))?;
            #[cfg(unix)]
            let run = { use std::os::unix::fs::PermissionsExt; fs::metadata(p).map_err(|e| io(p, e))?.permissions().mode() & 0o100 != 0 };
            #[cfg(not(unix))]
            let run = true;
            close_to_others(&to, run)?;
        }
        c.entry.sha256 = sha_all(&c.dir)?;

        // without other programs: it has not been said yet that there are any
        let first = Launch { helpers: false, ..c.entry.launch(Limits::default(), 1, 0, vec!["describe".into()])? };
        c.entry.description = process::describe(&first).map_err(|e| Refusal::Invalid(format!("it cannot be registered: {e}")))?;
        let d = &c.entry.description;
        for h in &d.helpers {
            let p = c.dir.join(inside(h.path())?);
            if sha_file(&p)? != *h.sha256() { return invalid(format!("the program {} is not the one that the add-on describes", h.path())); }
        }
        // only the wrapper and the programs that it has named can be started
        for (n, p, _) in files(&c.dir)? { close_to_others(&p, n == c.entry.program || d.helpers.iter().any(|h| h.path() == n))?; }
        if !c.entry.left() { return invalid("with these conditions nothing of the add-on would be left"); }
        for e in &current()?.entries {
            if e.description.name != d.name { if let Some(t) = c.entry.meets(e) { return invalid(t); } }
        }
        c.notes = trials(&c.entry)?;
        Ok(c)
    }
    pub fn entry(&self) -> &Entry { &self.entry }
    /// Windows can only forbid other programs or allow all; those there, missing locks and hardware need a yes of their own.
    pub fn needs_second_yes(&self) -> bool { self.entry.owner.without & ALL_LOCKS != 0 || self.entry.owner.devices != 0 || (cfg!(windows) && !self.entry.description.helpers.is_empty()) }
    /// The one before with the same name, whose conditions the owner may want to take over.
    pub fn before(&self) -> Option<Arc<Entry>> { current().ok().and_then(|r| r.find(self.entry.description.name.as_str()).ok().cloned()) }
    /// `yes`, `second`: what the owner has answered.
    pub fn accept(mut self, yes: bool, second: bool) -> Result<()> {
        if !yes || (self.needs_second_yes() && !second) { return Err(Refusal::NotAllowed("nobody said yes".into())); }
        wishes_readable()?;
        let name = self.entry.description.name.to_string();
        let to = format!("{name}-{}", &hex(&self.entry.sha256)[..16]);
        let root = folder()?;
        let old = change(|r| {
            for e in &r.entries {
                if e.description.name.as_str() != name { if let Some(t) = self.entry.meets(e) { return invalid(t); } }      // another program may have added one since `look`
            }
            let old = r.entries.iter().find(|e| e.description.name.as_str() == name).cloned();
            if old.as_ref().is_none_or(|o| o.folder != to) {
                let _ = fs::remove_dir_all(root.join(&to));           // left behind by a program that was ended
                fs::rename(&self.dir, root.join(&to)).map_err(|e| io(&self.dir, e))?;
                process::forget_container(&self.dir);                          // the one of the trial; under the new name it gets another
                self.taken = true;
            }
            self.entry.folder.clone_from(&to);
            r.entries.retain(|e| e.description.name.as_str() != name);
            r.entries.push(Arc::new(self.entry.clone()));
            r.entries.sort_by(|a, b| a.description.name.cmp(&b.description.name));
            Ok(old)
        })?;
        process::drop_kept(&name);
        process::forgive(&name);
        if let Some(o) = old { if o.folder != to { let _ = discard(&root.join(&o.folder)); } }
        note(&format!("add-on {name} {} was added: {}", self.entry.description.version, hex(&self.entry.sha256)));
        wish_wrapper(&self.entry)
    }
}
fn nothing() -> Result<Description> {
    Ok(Description { name: ShortName::new("new")?, version: crate::words::Version::new("0")?, licence: crate::words::Text::default(), utilities: vec![], rows: vec![], helpers: vec![], conditions: Conditions::default(), functions: vec![] })
}
/// Copies and folders of programs that were ended in the middle, after a day.
fn clear_old(root: &Path) {
    let old = |p: &Path| fs::symlink_metadata(p).ok().and_then(|m| m.modified().ok()).and_then(|t| t.elapsed().ok()).is_some_and(|d| d.as_secs() > 86_400);
    for d in [root.to_path_buf(), root.join("run")] {
        let Ok(all) = fs::read_dir(&d) else { continue };
        for p in all.flatten().map(|e| e.path()) {
            let ours = d != *root || p.file_name().and_then(|n| n.to_str()).is_some_and(|n| n.starts_with("new-"));
            if ours && old(&p) { let _ = discard(&p); }
        }
    }
}

/// `check`, and then each row with damaged data: it may refuse or give something, but not crash, hang, or answer what cannot be right.
fn trials(e: &Entry) -> Result<Vec<String>> {
    let failed = |t: String| Refusal::Invalid(format!("it cannot be registered: {t}"));
    let mut l = Limits::default();
    for c in [&e.owner, &e.description.conditions] { c.limit(&mut l); }
    let (_, code, said) = process::once(&e.launch(l, 1, devices_here(e.owner.devices), vec!["check".into()])?, 1 << 20).map_err(|x| failed(format!("'check': {x}")))?;
    if code != 0 { return Err(failed(format!("its own 'check' ended with {code}{said}"))); }
    let mut notes = vec!["check: good".to_owned()];
    let entry = Arc::new(e.clone());
    for (k, r) in e.rows() {
        let codec = r.codecs.iter().find(|c| e.answers(r, r.operation, c)).ok_or_else(|| failed("a row without a codec".into()))?;
        for (n, data) in noise().iter().enumerate() {
            let p = Permit { entry: Arc::clone(&entry), row: k, limits: l, processes: 1, per_hour: None, keep: false, threads: 1, devices: devices_here(e.owner.devices), now: 0, account: None };
            let o = Open { operation: r.operation, utility: r.utility.clone(), codec: codec.clone(), config: data.iter().copied().take(64).collect(), width: 64, height: 48, want_width: 64, want_height: 48, from: 0.0, to: 0.04, step: 0.04, count: 1, rate: 8000, channels: 1, threads: 1, devices: devices_here(e.owner.devices), limits: l };
            match try_row(p, o, data) {
                Ok(()) | Err(Refusal::Unsupported(_) | Refusal::Damaged(_) | Refusal::TooLarge(_)) => {}
                Err(x) => return Err(failed(format!("{} with damaged data ({}): {x}", r.utility, n + 1))),
            }
        }
        notes.push(format!("{}: refuses damaged data properly", r.utility));
    }
    process::forgive(e.description.name.as_str());
    Ok(notes)
}
/// Nothing, zeros, and bytes without order (always the same ones, so that a failure can be repeated).
fn noise() -> [Vec<u8>; 3] {
    let mut x = 0x9E37_79B9_7F4A_7C15u64;
    let wild = (0..4096).map(|_| { x ^= x << 13; x ^= x >> 7; x ^= x << 17; (x >> 32) as u8 }).collect();
    [Vec::new(), vec![0; 512], wild]
}
fn try_row(p: Permit, o: Open, data: &[u8]) -> Result<()> {
    let command = matches!(p.row().call, Call::Command { .. });
    let op = o.operation;
    let mut s = Session::start(p, o)?;
    if op == Operation::DetectFind {
        s.model(data)?;
        let l = Limits::default();
        s.look(&crate::picture::Picture::new(Time::from_seconds(0.0)?, 8, 8, crate::words::PixelLayout::Rgb8, crate::words::Matrix::Bt601, crate::words::Range::Full, vec![7; 192], &l)?)?;
    } else if command || matches!(op, Operation::PictureDecode | Operation::TagsRead) {
        s.file(data)?;
    } else {
        s.packet(&Packet { time: Time::from_seconds(0.0)?, key: true, show: true, bytes: data })?;
    }
    s.finish()?;
    while s.next(true)?.is_some() {}
    Ok(())
}

/* ---------------------------------------------------------------- the owner's commands */

/// -> would this allow more than before? With `yes` it is done.
pub fn set(name: &str, conditions: &str, yes: bool) -> Result<bool> {
    let new = Conditions::parse(conditions, true)?;
    let old = Arc::clone(current()?.find(name)?);
    let wider = old.owner.widens(&new);
    if !yes { return Ok(wider); }
    wishes_readable()?;
    change(|r| {
        let mut e = Entry::clone(r.find(name)?);
        e.owner = new;
        if !e.left() { return invalid("with these conditions nothing of the add-on would be left"); }
        for o in r.entries.iter().filter(|o| o.description.name != e.description.name) { if let Some(t) = e.meets(o) { return invalid(t); } }
        for x in &mut r.entries { if x.description.name == e.description.name { *x = Arc::new(e.clone()); } }
        Ok(())
    })?;
    process::drop_kept(name);
    note(&format!("add-on {name}: its conditions are now: {conditions}"));
    let l = wishes::limits_json(&current()?.find(name)?.owner);
    wish_field(current()?.find(name)?, |x| match &l { Some(l) => x.set("limits", l.clone()), None => x.remove("limits") })?;
    Ok(wider)
}
pub fn power(name: &str, on: bool) -> Result<()> {
    wishes_readable()?;
    change(|r| {
        r.find(name)?;
        for x in &mut r.entries { if x.description.name.as_str() == name { let mut e = Entry::clone(x); e.on = on; *x = Arc::new(e); } }
        Ok(())
    })?;
    if on { process::forgive(name); } else { process::drop_kept(name); }
    note(&format!("add-on {name} was switched {}", if on { "on" } else { "off" }));
    wish_field(current()?.find(name)?, |x| if on { x.remove("on") } else { x.set("on", Json::Bool(false)) })
}
pub fn remove(name: &str) -> Result<()> {
    wishes_readable()?;
    let e = change(|r| { let e = Arc::clone(r.find(name)?); r.entries.retain(|x| x.description.name != e.description.name); Ok(e) })?;
    process::drop_kept(name);
    let d = e.dir()?;
    discard(&d).or_else(|x| if x.kind() == std::io::ErrorKind::NotFound { Ok(()) } else { Err(io(&d, x)) })?;
    note(&format!("add-on {name} was removed"));
    unwish(name)
}
pub fn test(name: &str) -> Result<Vec<String>> {
    let r = current()?;
    let e = r.find(name)?;
    e.unchanged()?;
    trials(e)
}
/// What this process has kept, when it ends.
pub fn end() { static ONCE: OnceLock<()> = OnceLock::new(); ONCE.get_or_init(process::end_all); }
/// For `vcol addon list`: lines of JSON.
pub fn list_json() -> Result<String> {
    let mut s = String::from("[");
    for e in &current()?.entries {
        if s.len() > 1 { s.push(','); }
        s.push_str(&entry_json(e));
    }
    s.push(']');
    Ok(s)
}
pub fn entry_json(e: &Entry) -> String {
    let d = &e.description;
    let utilities = d.utilities.iter().map(|u| format!("{} ({})", u.name, u.does)).collect::<Vec<_>>().join(", ");
    let helpers = d.helpers.iter().map(|h| h.path().to_owned()).collect::<Vec<_>>().join(", ");
    object(&[("name", d.name.as_str()), ("version", d.version.as_str()), ("state", if e.on { "on" } else { "off" }), ("utilities", &utilities), ("conditions", &e.owner.to_string()), ("says", &d.conditions.to_string()), ("locks", e.level()), ("hardware", if e.owner.devices == 0 { "none" } else { "allowed" }),
        ("starts programs", &helpers), ("licence", d.licence.as_str()), ("source", &e.source), ("sha256", &hex(&e.sha256)), ("addon.json", &wished(e).map_or_else(|x| x.to_string(), |_| "linked".into()))])
}
/// For `vcol addon table`. `only`: one add-on.
pub fn table_json(only: Option<&str>) -> Result<String> {
    let r = current()?;
    if let Some(n) = only { r.find(n)?; }
    let mut rows: Vec<String> = Vec::new();
    for e in r.entries.iter().filter(|e| only.is_none_or(|n| e.description.name.as_str() == n)) { rows.extend(rows_of(e)); }
    Ok(format!("[{}]", rows.join(",")))
}
pub fn rows_of(e: &Entry) -> Vec<String> {
    e.rows().map(|(_, r)| {
        let codecs = r.codecs.iter().filter(|c| e.answers(r, r.operation, c)).map(ShortName::to_string).collect::<Vec<_>>().join(",");
        let c = [e.owner.to_string(), e.description.conditions.to_string(), r.conditions.to_string()].into_iter().filter(|s| !s.is_empty()).collect::<Vec<_>>().join(" + ");
        object(&[("operation", r.operation.word()), ("codec", &codecs), ("add-on", e.description.name.as_str()), ("becomes", &r.command()), ("conditions", &c), ("state", if e.on { "on" } else { "off" })])
    }).collect()
}
fn object(v: &[(&str, &str)]) -> String {
    let mut s = String::from("{");
    for (k, x) in v {
        if s.len() > 1 { s.push(','); }
        crate::picture::quote(&mut s, k);
        s.push(':');
        crate::picture::quote(&mut s, x);
    }
    s.push('}');
    s
}
