//! addon.json: what the owner wants linked, in a file that people can read and change (.dmp/design/install-folder.md, section 4).
//!
//! Two places, two tasks. addon.json says what is wanted; the registry (registry.rs) says what was checked and copied, and keeps the yes. What stands in only one of them is not started:
//!   - an add-on that was deleted from addon.json, or has "on": false there, does not start, at once;
//!   - one that was written there by hand starts only after `vcol addon sync` has checked it and somebody has said yes;
//!   - "limits" there can make it narrower at once; wider only through `sync`, which asks.
//! Programs (LibreOffice, ffmpeg, git) have no copy in the registry: for them addon.json is the only place, and `link` leads to the program.
//!
//! The file is read strictly (json.rs). A mistake in one entry switches off only that entry, with its line; a file that is no JSON at all starts nothing, and Vcol never writes over it.
use crate::conditions::Conditions;
use crate::json::{line, Json};
use crate::words::{printable, ShortName};
use crate::{invalid, io, Refusal, Result};
use std::fs;
use std::io::Write as _;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use std::time::SystemTime;

pub const FILE: &str = "addon.json";
pub const LINKS: &str = "links";
/// The first content of the file, as `vcol setup` writes it.
pub const EMPTY: &str = "{\n  \"version\": 1,\n  \"addons\": []\n}\n";

/// The languages of libraries. `any`: a finished program.
pub const LANGS: &[&str] = &["c", "cpp", "rust", "java", "kotlin", "python", "javascript", "typescript", "ruby", "any"];
const FOR: &[&str] = &["functions", "viewers", "media", "versions", "code"];
const TYPES: &[&str] = &["number", "whole", "decimal", "text", "yesno", "date", "time", "bytes", "object"];
const ENTRY: &[&str] = &["name", "lang", "type", "path", "link", "hash", "func", "on", "with", "files", "for", "limits", "version", "licence", "note"];
const FUNC: &[&str] = &["name", "call", "in", "out", "kind", "same", "on", "state", "why", "link"];
const INPUT: &[&str] = &["name", "type", "default", "repeated", "length_of", "blank"];

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Kind { Library, Wrapper, Program }
impl Kind {
    pub fn word(self) -> &'static str { match self { Kind::Library => "library", Kind::Wrapper => "wrapper", Kind::Program => "program" } }
}

/// One entry that is right.
#[derive(Debug, Clone, PartialEq)]
pub struct Wish {
    pub name: ShortName,
    pub lang: &'static str,
    pub kind: Kind,
    /// Whole paths: relative ones are taken from the folder of addon.json.
    pub path: Option<PathBuf>,
    pub link: Option<String>,
    /// SHA-256 with the random number of addon.dat (secrets.rs); written by Vcol, missing in an entry written by hand.
    pub hash: Option<[u8; 32]>,
    pub on: bool,
    pub with: Option<PathBuf>,
    pub files: Vec<PathBuf>,
    pub uses: Option<Vec<String>>,
    pub limits: Option<Conditions>,
    pub functions: usize,
    pub line: usize,
}
/// One entry that is not.
#[derive(Debug, Clone, PartialEq)]
pub struct Wrong { pub line: usize, pub name: Option<String>, pub why: String }

#[derive(Debug, Clone, Default)]
pub struct Wishes { pub dir: PathBuf, pub there: bool, pub entries: Vec<Wish>, pub wrong: Vec<Wrong> }
impl Wishes {
    pub fn find(&self, name: &str) -> Option<&Wish> { self.entries.iter().find(|w| w.name.as_str() == name) }
    pub fn wrong_with(&self, name: &str) -> Option<&Wrong> { self.wrong.iter().find(|w| w.name.as_deref() == Some(name)) }
}

fn place(dir: &Path, p: &str) -> Result<PathBuf> {
    if p.is_empty() || p.contains('\0') { return invalid("an empty path"); }
    let p = Path::new(p);
    Ok(if p.is_absolute() { p.to_path_buf() } else { dir.join(p) })
}
fn text<'a>(v: &'a Json, what: &str) -> Result<&'a str> { v.text().ok_or_else(|| Refusal::Invalid(format!("{what} has to be a text"))) }
fn flag(v: &Json, what: &str) -> Result<bool> { if let Json::Bool(b) = v { Ok(*b) } else { invalid(format!("{what} is true or false")) } }
fn only(v: &Json, allowed: &[&str], what: &str) -> Result<()> {
    let Json::Object(m) = v else { return invalid(format!("{what} has to be an object {{..}}")) };
    if let Some((k, _)) = m.iter().find(|(k, _)| !allowed.contains(&k.as_str())) {
        return invalid(format!("{what}: \"{}\" is not known here; known are: {}", printable(k, 40), allowed.join(", ")));
    }
    Ok(())
}
fn type_word(t: &str) -> Result<()> {
    let base = t.strip_prefix("list of ").unwrap_or(t);
    if TYPES.contains(&base) && base != "object" || t == "object" { Ok(()) } else { invalid(format!("'{}' is no type; types are {}, and \"list of\" one of them", printable(t, 40), TYPES.join(", "))) }
}
/// Function names as in formulas: letters, digits, `_`, and dots between parts.
fn function_name(s: &str) -> Result<()> {
    let ok = !s.is_empty() && s.len() <= 160 && s.split('.').all(|p| !p.is_empty() && p.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_') && !p.as_bytes()[0].is_ascii_digit());
    if ok { Ok(()) } else { invalid(format!("'{}' is no name of a function: letters, digits and _, with dots between parts", printable(s, 40))) }
}
fn functions(v: &Json) -> Result<usize> {
    let Json::List(l) = v else { return invalid("func has to be a list") };
    if l.len() > 100_000 { return invalid("func: more than 100000 functions"); }
    let mut seen: Vec<String> = Vec::new();
    for (k, f) in l.iter().enumerate() {
        let r: Result<()> = (|| {
            only(f, FUNC, "a function")?;
            let name = text(f.get("name").ok_or_else(|| Refusal::Invalid("it has no name".into()))?, "name")?;
            function_name(name)?;
            let up = name.to_ascii_uppercase();
            if seen.contains(&up) { return invalid(format!("{name} is there twice")); }
            seen.push(up);
            for k in ["call", "state", "why", "link"] { if let Some(x) = f.get(k) { text(x, k)?; } }
            for k in ["same", "on"] { if let Some(x) = f.get(k) { flag(x, k)?; } }
            if let Some(x) = f.get("out") { type_word(text(x, "out")?)?; }
            if let Some(x) = f.get("kind") { let t = text(x, "kind")?; if !["row", "all", "list"].contains(&t) { return invalid("kind is row, all or list"); } }
            if let Some(x) = f.get("in") {
                let Json::List(ins) = x else { return invalid("in has to be a list") };
                for i in ins {
                    only(i, INPUT, "an input")?;
                    text(i.get("name").ok_or_else(|| Refusal::Invalid("an input without a name".into()))?, "the name of an input")?;
                    type_word(text(i.get("type").ok_or_else(|| Refusal::Invalid("an input without a type".into()))?, "type")?)?;
                    if let Some(r) = i.get("repeated") { flag(r, "repeated")?; }
                    if let Some(b) = i.get("blank") { let t = text(b, "blank")?; if t != "pass" && t != "skip" { return invalid("blank is pass or skip"); } }
                    if let Some(l) = i.get("length_of") { text(l, "length_of")?; }
                }
            }
            Ok(())
        })();
        r.map_err(|e| Refusal::Invalid(format!("function {}: {e}", k + 1)))?;
    }
    Ok(l.len())
}
/// {"memory": 512, "for-users": ["ann"], "ask": true} -> the words of conditions.
pub fn limits_text(v: &Json) -> Result<String> {
    let Json::Object(m) = v else { return invalid("limits has to be an object {..}") };
    let mut s = String::new();
    for (k, x) in m {
        if !k.bytes().all(|b| b.is_ascii_lowercase() || b == b'-') || k.is_empty() { return invalid(format!("'{}' is no condition", printable(k, 40))); }
        let one = |x: &Json| -> Result<String> {
            match x {
                Json::Text(t) => Ok(t.clone()),
                Json::Int(i) => Ok(i.to_string()),
                Json::Bool(b) => Ok(if *b { "yes" } else { "no" }.into()),
                _ => invalid(format!("{k}: a text, a number, true or false")),
            }
        };
        let v = match x { Json::List(l) => l.iter().map(one).collect::<Result<Vec<_>>>()?.join(","), x => one(x)? };
        if v.contains('"') || v.is_empty() { return invalid(format!("{k}: an empty value, or one with \"")); }
        if !s.is_empty() { s.push(' '); }
        if v.contains(char::is_whitespace) { s.push_str(&format!("{k}=\"{v}\"")); } else { s.push_str(&format!("{k}={v}")); }
    }
    Ok(s)
}
/// The other way: conditions as an object of addon.json. `Display` of `Conditions` writes what `parse` reads.
pub fn limits_json(c: &Conditions) -> Option<Json> {
    let t = c.to_string();
    if t.is_empty() { return None; }
    let mut m = Vec::new();
    let mut rest = t.as_str();
    while let Some((k, after)) = rest.trim_start().split_once('=') {
        let (v, next) = match after.strip_prefix('"') { Some(q) => q.split_once('"').unwrap_or((q, "")), None => after.split_once(' ').unwrap_or((after, "")) };
        let v = match v.parse::<i64>() { Ok(i) if !k.ends_with("until") && k != "hours" => Json::Int(i), _ => Json::Text(v.into()) };
        m.push((k.trim().to_owned(), v));
        rest = next;
    }
    Some(Json::Object(m))
}
fn entry(dir: &Path, v: &Json, at: usize) -> std::result::Result<Wish, Wrong> {
    let name = v.get("name").and_then(Json::text).map(|s| printable(s, 40));
    let r: Result<Wish> = (|| {
        only(v, ENTRY, "an entry")?;
        let name = ShortName::new(text(v.get("name").ok_or_else(|| Refusal::Invalid("it has no name".into()))?, "name")?)?;
        let lang = text(v.get("lang").ok_or_else(|| Refusal::Invalid("lang is missing: c, cpp, rust, java, kotlin, python, javascript, typescript, ruby or any".into()))?, "lang")?;
        let lang = *LANGS.iter().find(|l| **l == lang).ok_or_else(|| Refusal::Invalid(format!("lang '{}' is not known; known are: {}", printable(lang, 20), LANGS.join(", "))))?;
        let kind = match text(v.get("type").ok_or_else(|| Refusal::Invalid("type is missing: library, wrapper or program".into()))?, "type")? {
            "library" => Kind::Library, "wrapper" => Kind::Wrapper, "program" => Kind::Program,
            t => return invalid(format!("type '{}' is not known; known are: library, wrapper, program", printable(t, 20))),
        };
        if kind != Kind::Library && lang != "any" { return invalid(format!("a {} has lang \"any\"", kind.word())); }
        if kind == Kind::Library && lang == "any" { return invalid("a library is written in one of the languages, not \"any\""); }
        let path = v.get("path").map(|p| text(p, "path").and_then(|p| place(dir, p))).transpose()?;
        let link = v.get("link").map(|l| text(l, "link").map(str::to_owned)).transpose()?;
        if path.is_none() && link.is_none() { return invalid("it needs a path, or a link"); }
        if let Some(l) = &link { if l.is_empty() || l.contains('\0') { return invalid("an empty link"); } }
        let hash = match v.get("hash") {
            None => None,
            Some(h) => Some(crate::secrets::unhex(text(h, "hash")?).ok_or_else(|| Refusal::Invalid("hash has to be 64 hexadecimal digits; Vcol writes it, it is not written by hand".into()))?),
        };
        let with = v.get("with").map(|w| text(w, "with").and_then(|w| place(dir, w))).transpose()?;
        let files = match v.get("files") { None => vec![], Some(Json::List(l)) => l.iter().map(|f| text(f, "files").and_then(|f| place(dir, f))).collect::<Result<_>>()?, Some(_) => return invalid("files has to be a list of texts") };
        let uses = match v.get("for") {
            None => None,
            Some(Json::List(l)) => {
                let u = l.iter().map(|f| text(f, "for").map(str::to_owned)).collect::<Result<Vec<_>>>()?;
                if let Some(x) = u.iter().find(|x| !FOR.contains(&x.as_str())) { return invalid(format!("for: '{}' is not known; known are: {}", printable(x, 20), FOR.join(", "))); }
                Some(u)
            }
            Some(_) => return invalid("for has to be a list, like [\"viewers\"]"),
        };
        let limits = v.get("limits").map(|l| limits_text(l).and_then(|t| Conditions::parse(&t, true))).transpose().map_err(|e| Refusal::Invalid(format!("limits: {e}")))?;
        let functions = v.get("func").map(functions).transpose()?.unwrap_or(0);
        for k in ["version", "licence", "note"] { if let Some(x) = v.get(k) { text(x, k)?; } }
        let on = v.get("on").map(|o| flag(o, "on")).transpose()?.unwrap_or(true);
        Ok(Wish { name, lang, kind, path, link, hash, on, with, files, uses, limits, functions, line: at })
    })();
    r.map_err(|e| Wrong { line: at, name, why: e.to_string() })
}

/// The whole file, read strictly. Missing: `there` is false and nothing is wanted.
pub fn parse(dir: &Path, b: &[u8]) -> Result<Wishes> {
    let r = Json::parse(b).map_err(|e| Refusal::Invalid(format!("{}: {e}", dir.join(FILE).display())))?;
    let bad = |t: &str| Refusal::Invalid(format!("{}: {t}", dir.join(FILE).display()));
    let Json::Object(top) = &r.value else { return Err(bad("it has to be an object: {\"version\": 1, \"addons\": [..]}")) };
    if let Some((k, _)) = top.iter().find(|(k, _)| k != "version" && k != "addons") { return Err(bad(&format!("\"{}\" is not known at the top; known are: version, addons", printable(k, 40)))); }
    match r.value.get("version") {
        Some(Json::Int(1)) => {}
        Some(Json::Int(n)) if *n > 1 => return Err(bad(&format!("version {n} was written by a newer Vcol"))),
        _ => return Err(bad("\"version\": 1 is missing")),
    }
    let list = match r.value.get("addons") { None => &[][..], Some(Json::List(l)) => &l[..], Some(_) => return Err(bad("addons has to be a list [..]")) };
    if list.len() > 1000 { return Err(bad("more than 1000 entries")); }
    let mut w = Wishes { dir: dir.to_path_buf(), there: true, ..Wishes::default() };
    for (k, v) in list.iter().enumerate() {
        let at = r.starts.get(k).map_or(0, |&s| line(b, s));
        match entry(dir, v, at) {
            Ok(e) if w.find(e.name.as_str()).is_some() || w.wrong_with(e.name.as_str()).is_some() => w.wrong.push(Wrong { line: at, name: Some(e.name.to_string()), why: format!("the name {} is there twice", e.name) }),
            Ok(e) => w.entries.push(e),
            Err(e) => w.wrong.push(e),
        }
    }
    // a second entry with a name takes the first one with it: which one was meant is not clear
    let twice: Vec<String> = w.wrong.iter().filter(|x| x.why.contains("there twice") && !x.why.starts_with("function")).filter_map(|x| x.name.clone()).collect();
    for n in twice {
        if let Some(k) = w.entries.iter().position(|e| e.name.as_str() == n) { let e = w.entries.remove(k); w.wrong.push(Wrong { line: e.line, name: Some(n.clone()), why: format!("the name {n} is there twice") }); }
    }
    w.wrong.sort_by_key(|x| x.line);
    Ok(w)
}
pub(crate) fn read_bytes(p: &Path) -> Result<Option<Vec<u8>>> {
    match fs::metadata(p) {
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(None),
        Err(e) => return Err(io(p, e)),
        Ok(m) => {
            if !m.is_file() { return invalid(format!("{}: this is no file", p.display())); }
            if m.len() > crate::json::MOST as u64 { return Err(Refusal::TooLarge(format!("{}: more than {} MiB", p.display(), crate::json::MOST >> 20))); }
            #[cfg(unix)]
            { use std::os::unix::fs::PermissionsExt; if m.permissions().mode() & 0o022 != 0 { return Err(Refusal::NotAllowed(format!("{}: other accounts can write to it, so it is not read. chmod go-w repairs that", p.display()))); } }
        }
    }
    fs::read(p).map(Some).map_err(|e| io(p, e))
}
type Stamp = (u64, Option<SystemTime>, u64);
fn stamp(p: &Path) -> Option<Stamp> {
    let m = fs::metadata(p).ok()?;
    #[cfg(unix)]
    let ino = { use std::os::unix::fs::MetadataExt; m.ino() };
    #[cfg(not(unix))]
    let ino = 0;
    Some((m.len(), m.modified().ok(), ino))
}
/// As it is now. Read again only when the file has changed, so that every use can ask.
pub fn current(dir: &Path) -> Result<Arc<Wishes>> {
    type Known = Vec<(PathBuf, Option<Stamp>, Arc<Wishes>)>;
    static KNOWN: Mutex<Known> = Mutex::new(Vec::new());
    let p = dir.join(FILE);
    let now = stamp(&p);
    if let Some((_, _, w)) = crate::process::lock(&KNOWN).iter().find(|(q, s, _)| *q == p && *s == now && now.is_some()) { return Ok(Arc::clone(w)); }
    let w = Arc::new(match read_bytes(&p)? { None => Wishes { dir: dir.to_path_buf(), ..Wishes::default() }, Some(b) => parse(dir, &b)? });
    let mut k = crate::process::lock(&KNOWN);
    k.retain(|(q, ..)| *q != p);
    k.push((p, now, Arc::clone(&w)));
    Ok(w)
}

/* ---------------------------------------------------------------- links */

/// What a link leads to, in the end. Relative: from the folder of addon.json.
pub fn follow(dir: &Path, link: &str) -> Result<PathBuf> {
    let p = place(dir, link)?;
    fs::canonicalize(&p).map_err(|e| Refusal::Io(format!("the link {link} leads nowhere ({e}). vcol addon sync makes it anew")))
}
/// Is `link` one to `target`?
pub fn leads_to(dir: &Path, link: &str, target: &Path) -> Result<bool> {
    let t = fs::canonicalize(target).map_err(|e| io(target, e))?;
    Ok(follow(dir, link)? == t)
}
/// Makes links/NAME -> target and says what stands in `link`. Windows: normal accounts may not make symbolic links, so there it is the exact path, which needs no search either.
pub fn make_link(dir: &Path, name: &ShortName, target: &Path) -> Result<String> {
    let target = fs::canonicalize(target).map_err(|e| io(target, e))?;
    #[cfg(unix)]
    {
        let d = dir.join(LINKS);
        crate::registry::make_dir(&d)?;
        let l = d.join(name.as_str());
        if fs::symlink_metadata(&l).is_ok_and(|m| m.file_type().is_symlink() && fs::read_link(&l).is_ok_and(|t| t == target)) { return Ok(format!("{LINKS}/{name}")); }
        let t = d.join(format!(".{name}-{}", std::process::id()));
        let _ = fs::remove_file(&t);
        std::os::unix::fs::symlink(&target, &t).map_err(|e| io(&t, e))?;
        fs::rename(&t, &l).map_err(|e| { let _ = fs::remove_file(&t); io(&l, e) })?;
        Ok(format!("{LINKS}/{name}"))
    }
    #[cfg(not(unix))]
    {
        let _ = (dir, name);
        target.into_os_string().into_string().map_err(|_| Refusal::Invalid("a path that is not UTF-8".into()))
    }
}
/// Only a link that Vcol made goes; what it leads to stays.
pub fn drop_link(dir: &Path, name: &str) {
    let l = dir.join(LINKS).join(name);
    if fs::symlink_metadata(&l).is_ok_and(|m| m.file_type().is_symlink()) { let _ = fs::remove_file(&l); }
}

/* ---------------------------------------------------------------- writing */

/// The entries as they stand in the file, in their order; changed by `edit`.
pub struct Doc { pub entries: Vec<Json> }
impl Doc {
    pub fn find(&mut self, name: &str) -> Option<&mut Json> { self.entries.iter_mut().find(|e| e.get("name").and_then(Json::text) == Some(name)) }
    pub fn remove(&mut self, name: &str) -> bool { let n = self.entries.len(); self.entries.retain(|e| e.get("name").and_then(Json::text) != Some(name)); n != self.entries.len() }
    /// The one of this name, made at the end if there is none.
    pub fn take(&mut self, name: &str) -> &mut Json {
        let k = match self.entries.iter().position(|e| e.get("name").and_then(Json::text) == Some(name)) { Some(k) => k, None => { self.entries.push(Json::Object(vec![("name".into(), Json::Text(name.into()))])); self.entries.len() - 1 } };
        &mut self.entries[k]
    }
}
/// Whoever changes a file of this folder holds this until it is written.
pub(crate) fn hold(dir: &Path) -> Result<fs::File> {
    crate::registry::make_dir(dir)?;
    let links = dir.join(LINKS);
    crate::registry::make_dir(&links)?;
    let l = links.join(".lock");
    let held = fs::OpenOptions::new().write(true).create(true).truncate(false).open(&l).map_err(|e| io(&l, e))?;
    held.lock().map_err(|e| io(&l, e))?;
    Ok(held)
}
pub(crate) fn write_new(p: &Path, b: &[u8]) -> Result<()> {
    let t = p.with_extension(format!("json.{}-{}", std::process::id(), crate::registry::nanos()));
    let mut o = fs::OpenOptions::new();
    o.write(true).create_new(true);
    #[cfg(unix)]
    { use std::os::unix::fs::OpenOptionsExt; o.mode(0o600); }
    let r = o.open(&t).and_then(|mut f| { f.write_all(b)?; f.sync_all() }).and_then(|()| fs::rename(&t, p));
    r.map_err(|e| { let _ = fs::remove_file(&t); io(p, e) })
}
/// Changes addon.json: read anew, `f`, written beside it and put in its place in one step. Entries that `f` does not touch stay as they were, with their order and their notes. A file that is no JSON
/// is never written over. Two programs at once wait for each other; one that saved in the meantime is read again, three times at most.
pub fn edit<T>(dir: &Path, f: impl Fn(&mut Doc) -> Result<T>) -> Result<T> {
    let _held = hold(dir)?;
    let p = dir.join(FILE);
    for _ in 0..3 {
        let before = stamp(&p);
        let b = read_bytes(&p)?.unwrap_or_else(|| EMPTY.as_bytes().to_vec());
        let r = Json::parse(&b).map_err(|e| Refusal::Invalid(format!("{}: {e}. It is not written over: repair it first", p.display())))?;
        parse(dir, &b).map_err(|e| Refusal::Invalid(format!("{e}. It is not written over: repair it first")))?;      // the top must be right; wrong entries stay as they are
        let entries = match r.value.get("addons") { Some(Json::List(l)) => l.clone(), _ => vec![] };
        let mut d = Doc { entries };
        let v = f(&mut d)?;
        let mut top = r.value.clone();
        top.set("addons", Json::List(d.entries));
        let mut s = String::new();
        top.write(&mut s, 0);
        s.push('\n');
        parse(dir, s.as_bytes())?;                                    // what is written can be read
        if stamp(&p) != before { continue; }                          // somebody saved in between
        write_new(&p, s.as_bytes())?;
        return Ok(v);
    }
    Err(Refusal::Io(format!("{}: it changes all the time; nothing was written", p.display())))
}

/* ---------------------------------------------------------------- programs: LibreOffice, ffmpeg, git */

/// The state of a program in addon.json.
#[derive(Debug)]
pub enum Program { Missing, Off, On(PathBuf) }
/// `use`: what it is wanted for here ("viewers", "versions"); when the entry says `for`, it has to be in it. private: the folder of addon.dat; there the file behind the link is checked
/// against its hash (secrets.rs), and one that differs does not start.
pub fn program(dir: &Path, private: Option<&Path>, name: &str, use_: &str) -> Result<Program> {
    let w = current(dir)?;
    if let Some(x) = w.wrong_with(name) { return invalid(format!("{} line {}: {}", dir.join(FILE).display(), x.line, x.why)); }
    let Some(e) = w.find(name) else { return Ok(Program::Missing) };
    if e.kind != Kind::Program { return invalid(format!("{} line {}: {name} has to be of \"type\": \"program\"", dir.join(FILE).display(), e.line)); }
    // formulas need the second yes: an entry that says nothing about its use was not asked about them
    if !e.on || e.uses.as_ref().map_or(use_ == "functions", |u| !u.iter().any(|x| x == use_)) { return Ok(Program::Off); }
    let at = match (&e.path, &e.link) {
        (Some(p), Some(l)) => { if !leads_to(dir, l, p)? { return Err(Refusal::NotAllowed(format!("the link {l} of {name} leads elsewhere than its path {}. vcol addon sync makes it anew", p.display()))); } p.clone() }
        (Some(p), None) => p.clone(),
        (None, Some(l)) => follow(dir, l)?,
        (None, None) => return invalid("it needs a path"),
    };
    if let Some(p) = private { crate::secrets::check(p, name, &at, e.hash)?; }
    Ok(Program::On(at))
}
/// May this program work out formulas here and now? Its `limits` hold as those of any add-on; -> memory in bytes and seconds that they allow. A limit that cannot be kept here is a no, not a limit that is passed over.
pub fn program_may(dir: &Path, name: &str, place: &crate::conditions::Place, now: &crate::conditions::Now) -> Result<(Option<u64>, Option<u32>)> {
    let w = current(dir)?;
    let Some(c) = w.find(name).and_then(|e| e.limits.as_ref()) else { return Ok((None, None)) };
    if !crate::functions::allowed_use(c) { return Err(Refusal::NotAllowed(format!("{name} may not be used here: its limits name uses, and functions is not among them"))); }
    c.allows(name, place, now)?;
    for (set, word) in [(c.ask == Some(true), "ask"), (c.per_hour.is_some(), "per-hour"), (c.processes.is_some(), "processes"), (c.threads.is_some(), "threads")] {
        if set { return Err(Refusal::NotAllowed(format!("{name} may not be used in formulas: its limit '{word}' cannot be kept there"))); }
    }
    Ok((c.memory, c.seconds))
}
/// Which locks its owner lets go for a program (`"limits": {"locks": "all-but-.."}`): bits 1 files, 2 network, 4 programs, 8 memory. Only for viewers and converting; functions never get fewer.
pub fn program_without(dir: &Path, name: &str) -> Result<u8> {
    let w = current(dir)?;
    Ok(w.find(name).and_then(|e| e.limits.as_ref()).map_or(0, |c| c.without))
}
/// Links a program (path) or unlinks it (None). The link is made too; `uses` only for a new entry. private: the folder of addon.dat, where a new random number is drawn (this is a yes).
pub fn set_program(dir: &Path, private: Option<&Path>, name: &str, path: Option<&Path>, uses: &[&str]) -> Result<()> {
    let n = ShortName::new(name)?;
    match path {
        None => { edit(dir, |d| Ok(d.remove(name)))?; drop_link(dir, name); if let Some(p) = private { crate::secrets::forget(p, name)?; } Ok(()) }
        Some(p) => {
            let p = std::path::absolute(p).map_err(|e| io(p, e))?;
            let ps = p.to_str().ok_or_else(|| Refusal::Invalid("a path that is not UTF-8".into()))?.to_owned();
            let link = make_link(dir, &n, &p)?;
            let hash = match private { Some(d) => Some(crate::secrets::stamp_new(d, name, &follow(dir, &link)?)?), None => None };
            edit(dir, |d| {
                let e = d.take(name);
                let new = e.get("type").is_none();
                e.set("lang", Json::Text("any".into()));
                e.set("type", Json::Text("program".into()));
                e.set("path", Json::Text(ps.clone()));
                e.set("link", Json::Text(link.clone()));
                match hash { Some(h) => e.set("hash", Json::Text(crate::secrets::hex(&h))), None => e.remove("hash") }
                e.remove("on");
                if new && !uses.is_empty() { e.set("for", Json::List(uses.iter().map(|u| Json::Text((*u).into())).collect())); }
                Ok(())
            })
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    fn dir(n: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("vcol-wishes-{n}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        fs::create_dir_all(&d).unwrap();
        #[cfg(unix)]
        { use std::os::unix::fs::PermissionsExt; fs::set_permissions(&d, fs::Permissions::from_mode(0o700)).unwrap(); }
        d
    }
    fn put(d: &Path, s: &str) {
        let p = d.join(FILE);
        let _ = fs::remove_file(&p);
        write_new(&p, s.as_bytes()).unwrap();
    }
    #[test]
    fn entries_and_mistakes() {
        let d = dir("read");
        put(&d, r#"{"version": 1, "addons": [
  {"name": "shop", "lang": "python", "type": "library", "path": "pricing", "func": [{"name": "PRICE", "in": [{"name": "net", "type": "number"}], "out": "number"}]},
  {"name": "dec", "lang": "any", "type": "wrapper", "path": "/x/dec", "on": false, "limits": {"memory": 512, "for-users": ["ann", "bob"], "ask": true}},
  {"name": "bad", "lang": "go", "type": "library", "path": "x"},
  {"name": "odd", "lang": "any", "type": "wrapper", "path": "/x", "colour": "red"},
  {"name": "twice", "lang": "any", "type": "program", "path": "/a"},
  {"name": "twice", "lang": "any", "type": "program", "path": "/b"},
  {"name": "f", "lang": "c", "type": "library", "path": "/l.so", "func": [{"name": "A"}, {"name": "a"}]}
]}"#);
        let w = current(&d).unwrap();
        assert!(w.there);
        let names: Vec<&str> = w.entries.iter().map(|e| e.name.as_str()).collect();
        assert_eq!(names, ["shop", "dec"]);
        assert_eq!(w.entries[0].path.as_deref(), Some(d.join("pricing").as_path()));
        assert_eq!(w.entries[0].functions, 1);
        assert!(!w.entries[1].on);
        assert_eq!(w.entries[1].limits.as_ref().unwrap().memory, Some(512));
        assert_eq!(w.entries[1].limits.as_ref().unwrap().accounts, ["ann", "bob"]);
        let why: Vec<(usize, &str)> = w.wrong.iter().map(|x| (x.line, x.why.as_str())).collect();
        assert_eq!(why.len(), 5, "{why:?}");
        assert_eq!(why[0].0, 4);
        assert!(why[0].1.contains("lang 'go'"), "{why:?}");
        assert!(why[1].1.contains("colour"), "{why:?}");
        assert!(why.iter().filter(|x| x.1.contains("twice")).count() >= 2, "{why:?}");
        assert!(why.iter().any(|x| x.1.contains("function 2") && x.1.contains("twice")), "{why:?}");
        for bad in [r#"{"version": 2, "addons": []}"#, r#"{"addons": []}"#, r#"{"version": 1, "x": 1}"#, "[]", "{"] {
            put(&d, bad);
            assert!(current(&d).is_err(), "{bad}");
        }
        fs::remove_file(d.join(FILE)).unwrap();
        assert!(!current(&d).unwrap().there);
        let _ = fs::remove_dir_all(&d);
    }
    #[test]
    fn edits_keep_what_they_do_not_touch() {
        let d = dir("edit");
        put(&d, "{\"version\": 1, \"addons\": [{\"name\": \"a\", \"lang\": \"any\", \"type\": \"wrapper\", \"path\": \"/a\", \"note\": \"mine\"}, {\"name\": \"b\", \"lang\": \"go\"}]}");
        edit(&d, |doc| { doc.take("c").set("lang", Json::Text("any".into())); doc.find("a").unwrap().set("on", Json::Bool(false)); Ok(()) }).unwrap();
        let s = fs::read_to_string(d.join(FILE)).unwrap();
        assert!(s.find("\"a\"").unwrap() < s.find("\"b\"").unwrap() && s.find("\"b\"").unwrap() < s.find("\"c\"").unwrap(), "{s}");
        assert!(s.contains("\"note\": \"mine\"") && s.contains("\"lang\": \"go\""), "{s}");
        put(&d, "{\"version\": 1, \"addons\": [");
        assert!(edit(&d, |_| Ok(())).is_err());
        assert_eq!(fs::read_to_string(d.join(FILE)).unwrap(), "{\"version\": 1, \"addons\": [", "a broken file is written over");
        let _ = fs::remove_dir_all(&d);
    }
    #[cfg(unix)]
    #[test]
    fn programs_and_links() {
        let d = dir("program");
        let prog = d.join("tool");
        fs::write(&prog, b"#!/bin/sh\n").unwrap();
        assert!(matches!(program(&d, None, "office", "viewers").unwrap(), Program::Missing));
        set_program(&d, None, "office", Some(&prog), &["viewers"]).unwrap();
        assert!(matches!(program(&d, None, "office", "viewers").unwrap(), Program::On(p) if p == prog));
        assert!(matches!(program(&d, None, "office", "versions").unwrap(), Program::Off));
        let l = d.join(LINKS).join("office");
        assert!(fs::symlink_metadata(&l).unwrap().file_type().is_symlink());
        // the link pointed elsewhere
        let other = d.join("other");
        fs::write(&other, b"x").unwrap();
        fs::remove_file(&l).unwrap();
        std::os::unix::fs::symlink(&other, &l).unwrap();
        assert!(matches!(program(&d, None, "office", "viewers"), Err(Refusal::NotAllowed(_))));
        set_program(&d, None, "office", Some(&prog), &[]).unwrap();
        assert!(matches!(program(&d, None, "office", "viewers").unwrap(), Program::On(_)));
        set_program(&d, None, "office", None, &[]).unwrap();
        assert!(matches!(program(&d, None, "office", "viewers").unwrap(), Program::Missing));
        assert!(fs::symlink_metadata(&l).is_err() && prog.exists());
        let _ = fs::remove_dir_all(&d);
    }
    #[cfg(unix)]
    #[test]
    fn programs_with_hash() {
        use std::os::unix::fs::PermissionsExt;
        let d = dir("hash");
        let private = d.join("private");
        fs::create_dir_all(&private).unwrap();
        fs::set_permissions(&private, fs::Permissions::from_mode(0o700)).unwrap();
        let prog = d.join("tool");
        fs::write(&prog, b"#!/bin/sh\n").unwrap();
        set_program(&d, Some(&private), "office", Some(&prog), &["viewers"]).unwrap();
        let w = current(&d).unwrap();
        assert!(w.find("office").unwrap().hash.is_some());
        assert!(matches!(program(&d, Some(&private), "office", "viewers").unwrap(), Program::On(_)));
        // another file behind the same path
        fs::write(&prog, b"#!/bin/sh\necho other\n").unwrap();
        let e = program(&d, Some(&private), "office", "viewers").unwrap_err().to_string();
        assert!(e.contains("another one"), "{e}");
        // a yes again
        set_program(&d, Some(&private), "office", Some(&prog), &[]).unwrap();
        assert!(matches!(program(&d, Some(&private), "office", "viewers").unwrap(), Program::On(_)));
        // the hash in addon.json changed by hand
        let s = fs::read_to_string(d.join(FILE)).unwrap();
        edit(&d, |x| { if let Some(e) = x.find("office") { e.set("hash", Json::Text("0".repeat(64))); } Ok(()) }).unwrap();
        assert!(program(&d, Some(&private), "office", "viewers").unwrap_err().to_string().contains("somebody changed"));
        // no hash at all: an entry by hand
        edit(&d, |x| { if let Some(e) = x.find("office") { e.remove("hash"); } Ok(()) }).unwrap();
        assert!(program(&d, Some(&private), "office", "viewers").unwrap_err().to_string().contains("by hand"));
        // addon.dat lost
        put(&d, &s);
        fs::remove_file(private.join(crate::secrets::FILE)).unwrap();
        assert!(program(&d, Some(&private), "office", "viewers").unwrap_err().to_string().contains("knows no number"));
        set_program(&d, Some(&private), "office", None, &[]).unwrap();
        let _ = fs::remove_dir_all(&d);
    }
    #[test]
    fn limits_both_ways() {
        let c = Conditions::parse("until=2027-06-30 memory=512 for-users=ann,bob hours=08-18 ask=yes", true).unwrap();
        let j = limits_json(&c).unwrap();
        let back = Conditions::parse(&limits_text(&j).unwrap(), true).unwrap();
        assert_eq!(back, c);
    }
}
