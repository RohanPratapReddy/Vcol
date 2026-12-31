//! allowlist.json and denylist.json: which programs Vcol may start (.dmp/design/lists.md). Both lie beside addon.json.
//!
//! Vcol starts nothing by itself, except what stands in allowlist.json; and what stands in denylist.json it never starts, also when the other list has it. So for each start:
//!   1. Is everything blocked? The file `blocked` in the private folder of the account says so, and then neither list is opened (`vcol lists defaultdeny`).
//!   2. `"default": "deny"` in one of the lists says the same, and is noted in `blocked`: from then on only `vcol lists defaultallow` opens it again.
//!   3. denylist.json has it: no.   4. allowlist.json has it: yes.   5. Else: no.
//! A list that cannot be read, or in which something is wrong at the top, blocks everything. One that is not there counts as the one that Vcol came with.
//! `code` in both is about Vcol's own source: vcol/src/tests/forbidden.py holds it against them when Vcol is built. While Vcol runs it says nothing.
use crate::json::{line, Json};
use crate::words::printable;
use crate::{invalid, io, Refusal, Result};
use std::fs;
use std::path::{Path, PathBuf};

pub const ALLOW: &str = "allowlist.json";
pub const DENY: &str = "denylist.json";
/// In the private folder: it is there = everything is blocked. What is in it does not matter.
pub const BLOCKED: &str = "blocked";
pub const CAME_ALLOW: &str = include_str!("../lists/allowlist.json");
pub const CAME_DENY: &str = include_str!("../lists/denylist.json");
/// Everything that Vcol can start.
pub const KNOWN: &[(&str, &str)] = &[
    ("box", "vcol itself, locked in, to unpack files from others"),
    ("terminal", "vcol tui in a page of vcol app"),
    ("tui", "vcol-tui, for vcol tui"),
    ("desktop", "vcol-desktop, for vcol app"),
    ("browser", "the browser, for vcol app"),
    ("open-with", "a program that you pick to open a file with"),
    ("mount", "fusermount3 of Linux, mount_nfs of macOS"),
    ("libreoffice", "LibreOffice, when it is linked"),
    ("ffmpeg", "FFmpeg, when it is linked"),
    ("git", "git, when it is linked"),
    ("addon:*", "your add-ons; one of them: addon:shop"),
    ("dev:*", "your compilers, for vcol dev; one of them: dev:gcc"),
];
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Which { Allow, Deny }
impl Which {
    pub fn file(self) -> &'static str { match self { Which::Allow => ALLOW, Which::Deny => DENY } }
    fn came(self) -> &'static str { match self { Which::Allow => CAME_ALLOW, Which::Deny => CAME_DENY } }
}
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Entry { pub name: String, pub note: Option<String> }
#[derive(Debug, Clone)]
pub struct List { pub there: bool, pub deny_all: bool, pub programs: Vec<Entry>, pub wrong: Vec<(usize, String)>, pub code: usize }

fn family(name: &str, all: &str) -> bool { all.strip_suffix('*').is_some_and(|f| name.starts_with(f) && name.len() > f.len()) }
/// Can this stand in allowlist.json? Only the names above and members of the two families: there is nothing else to allow.
fn allowable(name: &str) -> bool {
    KNOWN.iter().any(|(k, _)| *k == name || (family(name, k) && name.split_once(':').is_some_and(|(_, m)| m.len() <= 100 && m.bytes().all(|b| b.is_ascii_alphanumeric() || b"+-_.".contains(&b)))))
}
fn word(name: &str) -> Result<()> {
    if name.is_empty() || name.len() > 4096 || name.chars().any(char::is_control) { return invalid("a name is a text of 1 to 4096 letters on one line"); }
    if name.contains('*') && !KNOWN.iter().any(|(k, _)| *k == name) { return invalid(format!("'{}': only addon:* and dev:* stand for more than one", printable(name, 60))); }
    Ok(())
}
fn known() -> String { KNOWN.iter().map(|(k, _)| *k).collect::<Vec<_>>().join(", ") }
fn not_allowable(name: &str) -> String { format!("'{}' is nothing that Vcol can start; that is: {}, and one of a family, like addon:shop", printable(name, 60), known()) }

pub fn parse(which: Which, b: &[u8]) -> Result<List> {
    let bad = |t: String| Refusal::Invalid(format!("{}: {t}", which.file()));
    let r = Json::parse(b).map_err(|e| bad(e.to_string()))?;
    let Json::Object(top) = &r.value else { return Err(bad("it has to be an object {..}".into())) };
    if let Some((k, _)) = top.iter().find(|(k, _)| !["version", "default", "programs", "code"].contains(&k.as_str())) { return Err(bad(format!("\"{}\" is not known at the top; known are: version, default, programs, code", printable(k, 40)))); }
    match r.value.get("version") { Some(Json::Int(1)) => {} Some(Json::Int(n)) if *n > 1 => return Err(bad(format!("version {n} was written by a newer Vcol"))), _ => return Err(bad("\"version\": 1 is missing".into())) }
    let deny_all = match r.value.get("default").map(Json::text) { Some(Some("deny")) => true, Some(Some("allow")) => false, _ => return Err(bad("\"default\" has to be \"allow\" (the entries count) or \"deny\" (nothing starts)".into())) };
    let mut l = List { there: true, deny_all, programs: vec![], wrong: vec![], code: 0 };
    match r.value.get("code") { None => {} Some(Json::List(c)) => l.code = c.len(), Some(_) => return Err(bad("code has to be a list [..]".into())) }
    let list = match r.value.get("programs") { None => &[][..], Some(Json::List(p)) => &p[..], Some(_) => return Err(bad("programs has to be a list [..]".into())) };
    if list.len() > 10_000 { return Err(bad("more than 10000 programs".into())); }
    // where each entry begins: `starts` has those of every list two levels down, in the order of the file
    let before: usize = top.iter().take_while(|(k, _)| k != "programs").map(|(_, v)| match v { Json::List(x) => x.len(), Json::Object(x) => x.len(), _ => 0 }).sum();
    for (k, v) in list.iter().enumerate() {
        let at = r.starts.get(before + k).map_or(0, |&s| line(b, s));
        let one: Result<Entry> = (|| {
            let Json::Object(m) = v else { return invalid("an entry has to be an object: {\"name\": \"browser\"}") };
            if let Some((k, _)) = m.iter().find(|(k, _)| k != "name" && k != "note") { return invalid(format!("\"{}\" is not known here; known are: name, note", printable(k, 40))); }
            let name = v.get("name").and_then(Json::text).ok_or_else(|| Refusal::Invalid("it has no name".into()))?;
            word(name)?;
            if which == Which::Allow && !allowable(name) { return invalid(not_allowable(name)); }
            let note = match v.get("note") { None => None, Some(n) => Some(n.text().ok_or_else(|| Refusal::Invalid("note has to be a text".into()))?.to_owned()) };
            Ok(Entry { name: name.into(), note })
        })();
        match one {
            Ok(e) => l.programs.push(e),
            // an exception that is wrong is none. Something that must be blocked and cannot be understood: then nobody knows what, so everything is
            Err(e) if which == Which::Deny => return Err(bad(format!("line {at}: {e}"))),
            Err(e) => l.wrong.push((at, e.to_string())),
        }
    }
    Ok(l)
}
/// `dir` None: this program has no folder for settings; then the lists that Vcol came with count.
pub fn read(dir: Option<&Path>, which: Which) -> Result<List> {
    let p = dir.map(|d| d.join(which.file()));
    let b = match &p { Some(p) => crate::wishes::read_bytes(p)?, None => None };
    match b {
        Some(b) => parse(which, &b).map_err(|e| Refusal::Invalid(e.to_string().replacen(which.file(), &p.map_or_else(String::new, |p| p.display().to_string()), 1))),
        None => parse(which, which.came().as_bytes()).map(|l| List { there: false, ..l }),
    }
}
/// One question to the disk. What cannot be answered counts as yes.
pub fn blocked(private: Option<&Path>) -> bool {
    private.is_some_and(|p| match fs::symlink_metadata(p.join(BLOCKED)) { Ok(_) => true, Err(e) => e.kind() != std::io::ErrorKind::NotFound && e.kind() != std::io::ErrorKind::NotADirectory })
}
fn block(private: &Path) -> Result<()> {
    crate::registry::make_dir(private)?;
    let p = private.join(BLOCKED);
    let mut o = fs::OpenOptions::new();
    o.write(true).create_new(true);
    #[cfg(unix)]
    { use std::os::unix::fs::OpenOptionsExt; o.mode(0o600); }
    match o.open(&p) { Ok(_) => Ok(()), Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => Ok(()), Err(e) => Err(io(&p, e)) }
}
/// A program as it will be found: names without a folder are looked for in PATH, links are followed.
fn real(program: &Path) -> Option<PathBuf> {
    if program.components().count() > 1 || program.is_absolute() { return fs::canonicalize(program).ok(); }
    std::env::split_paths(&std::env::var_os("PATH")?).map(|d| d.join(program)).find(|p| p.is_file()).and_then(|p| fs::canonicalize(p).ok())
}
fn file_name(p: &Path) -> Option<String> { let n = p.file_name()?.to_str()?; Some(n.strip_suffix(".exe").or_else(|| n.strip_suffix(".EXE")).unwrap_or(n).to_owned()) }
/// Does an entry of denylist.json mean this? By the name, the family, the whole path, or the name of the file: whatever fits.
fn means(entry: &str, name: &str, program: Option<&Path>, really: Option<&Path>) -> bool {
    if entry == name || family(name, entry) { return true; }
    let e = Path::new(entry);
    if e.is_absolute() {
        let there = fs::canonicalize(e).ok();
        return [program, really].into_iter().flatten().any(|p| p == e || there.as_deref() == Some(p));
    }
    let same = |a: &str| if cfg!(windows) { a.eq_ignore_ascii_case(entry) } else { a == entry };
    [program, really].into_iter().flatten().filter_map(file_name).any(|n| same(&n))
}
/// May Vcol start this now? `name`: one of KNOWN or of a family; `program`: the file, where it is known.
pub fn may(dir: Option<&Path>, private: Option<&Path>, name: &str, program: Option<&Path>) -> Result<()> {
    let all = || Refusal::NotAllowed(format!("'{name}' is not started: Vcol starts nothing at all now. vcol lists defaultallow lets the lists count again"));
    if blocked(private) { return Err(all()); }
    let no = |e: Refusal| Refusal::NotAllowed(format!("'{name}' is not started: {e}. Until that is repaired Vcol starts nothing"));
    let (d, a) = (read(dir, Which::Deny).map_err(no)?, read(dir, Which::Allow).map_err(no)?);
    if d.deny_all || a.deny_all {
        if let Some(p) = private { let _ = block(p); }               // when it cannot be noted, the list says it again the next time
        return Err(all());
    }
    let really = program.and_then(real);
    if let Some(e) = d.programs.iter().find(|e| means(&e.name, name, program, really.as_deref())) {
        return Err(Refusal::NotAllowed(format!("'{name}' is not started: {DENY} has '{}'{}", printable(&e.name, 200), e.note.as_ref().map_or_else(String::new, |n| format!(" ({})", printable(n, 200))))));
    }
    if a.programs.iter().any(|e| e.name == name || family(name, &e.name)) { return Ok(()); }
    Err(Refusal::NotAllowed(format!("'{name}' is not started: it does not stand in {ALLOW}. vcol lists allow {name} puts it there")))
}

/* ---------------------------------------------------------------- changing */

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Change { Allow, Unallow, Deny, Undeny, DefaultAllow, DefaultDeny, Reset }
impl Change {
    pub fn from_number(n: i32) -> Result<Self> { Ok(match n { 1 => Change::Allow, 2 => Change::Unallow, 3 => Change::Deny, 4 => Change::Undeny, 5 => Change::DefaultAllow, 6 => Change::DefaultDeny, 7 => Change::Reset, _ => return invalid("invalid argument") }) }
}
fn edit<T>(dir: &Path, which: Which, f: impl Fn(&mut Json) -> Result<T>) -> Result<T> {
    let _held = crate::wishes::hold(dir)?;
    let p = dir.join(which.file());
    let b = crate::wishes::read_bytes(&p)?.unwrap_or_else(|| which.came().as_bytes().to_vec());
    parse(which, &b).map_err(|e| Refusal::Invalid(format!("{e}. It is not written over: repair it first ({})", p.display())))?;
    let mut v = Json::parse(&b)?.value;
    let r = f(&mut v)?;
    let mut s = String::new();
    v.write(&mut s, 0);
    s.push('\n');
    parse(which, s.as_bytes())?;                                      // what is written can be read
    crate::wishes::write_new(&p, s.as_bytes())?;
    Ok(r)
}
/// -> did it change anything
pub fn change(dir: &Path, private: &Path, what: Change, name: &str, note: Option<&str>) -> Result<bool> {
    let set = |to: &'static str| -> Result<()> { for w in [Which::Deny, Which::Allow] { edit(dir, w, |v| { v.set("default", Json::Text(to.into())); Ok(()) })?; } Ok(()) };
    match what {
        Change::DefaultDeny => { let was = blocked(Some(private)); block(private)?; set("deny")?; return Ok(!was); }      // the block first: it holds even when a list cannot be written
        Change::DefaultAllow => {
            let was = blocked(Some(private)) || read(Some(dir), Which::Allow)?.deny_all || read(Some(dir), Which::Deny)?.deny_all;
            set("allow")?;                                            // the block last: a list that is wrong keeps everything blocked
            let p = private.join(BLOCKED);
            match fs::remove_file(&p) { Ok(()) => {} Err(e) if e.kind() == std::io::ErrorKind::NotFound => {} Err(e) => return Err(io(&p, e)) }
            return Ok(was);
        }
        // the lists that are compiled into this program; those that were there stay beside them as .old. Whether everything is blocked stays as it is
        Change::Reset => {
            let _held = crate::wishes::hold(dir)?;
            for w in [Which::Deny, Which::Allow] {
                let p = dir.join(w.file());
                match fs::rename(&p, p.with_extension("json.old")) { Ok(()) => {} Err(e) if e.kind() == std::io::ErrorKind::NotFound => {} Err(e) => return Err(io(&p, e)) }
                crate::wishes::write_new(&p, w.came().as_bytes())?;
            }
            return Ok(true);
        }
        _ => {}
    }
    word(name)?;
    if what == Change::Allow && !allowable(name) { return invalid(not_allowable(name)); }
    let which = if matches!(what, Change::Allow | Change::Unallow) { Which::Allow } else { Which::Deny };
    edit(dir, which, |v| {
        let mut l = match v.get("programs") { Some(Json::List(l)) => l.clone(), _ => vec![] };
        let n = l.len();
        let there = l.iter().any(|e| e.get("name").and_then(Json::text) == Some(name));
        if matches!(what, Change::Allow | Change::Deny) {
            if there { return Ok(false); }
            let mut e = vec![("name".to_owned(), Json::Text(name.into()))];
            if let Some(t) = note { e.push(("note".into(), Json::Text(t.into()))); }
            l.push(Json::Object(e));
        } else { l.retain(|e| e.get("name").and_then(Json::text) != Some(name)); }
        let changed = l.len() != n;
        v.set("programs", Json::List(l));
        Ok(changed)
    })
}
/// allowlist.json or denylist.json as Vcol came with it, if there is none -> was it made
pub fn make(dir: &Path, which: Which) -> Result<bool> {
    let _held = crate::wishes::hold(dir)?;
    let p = dir.join(which.file());
    if fs::symlink_metadata(&p).is_ok() { return Ok(false); }
    crate::wishes::write_new(&p, which.came().as_bytes())?;
    Ok(true)
}
/// What counts now, as JSON: {"blocked", "allowlist": {"there", "default", "programs": [{"name", "note"}], "wrong": [{"line", "why"}], "error"}, "denylist": {..}, "known": [{"name", "about", "starts", "why"}]}.
/// `lists` false: blocked, so they were not opened.
pub fn show(dir: Option<&Path>, private: Option<&Path>) -> String {
    let t = |s: &str| Json::Text(s.into());
    let obj = |m: Vec<(&str, Json)>| Json::Object(m.into_iter().map(|(k, v)| (k.to_owned(), v)).collect());
    let is = blocked(private);
    let mut top = vec![("blocked", Json::Bool(is))];
    if !is {
        for (key, w) in [("allowlist", Which::Allow), ("denylist", Which::Deny)] {
            top.push((key, match read(dir, w) {
                Err(e) => obj(vec![("error", t(&e.to_string()))]),
                Ok(l) => obj(vec![("there", Json::Bool(l.there)), ("default", t(if l.deny_all { "deny" } else { "allow" })),
                    ("programs", Json::List(l.programs.iter().map(|e| { let mut m = vec![("name", t(&e.name))]; if let Some(n) = &e.note { m.push(("note", t(n))); } obj(m) }).collect())),
                    ("wrong", Json::List(l.wrong.iter().map(|(n, w)| obj(vec![("line", Json::Int(i64::try_from(*n).unwrap_or(0))), ("why", t(w))])).collect()))]),
            }));
        }
    }
    top.push(("known", Json::List(KNOWN.iter().map(|(n, about)| {
        let ask = n.strip_suffix('*').map_or_else(|| (*n).to_owned(), |f| format!("{f}?"));      // a member that no list names by itself
        let r = may(dir, private, &ask, None);
        obj(vec![("name", t(n)), ("about", t(about)), ("starts", Json::Bool(r.is_ok())), ("why", t(&r.err().map_or_else(String::new, |e| e.to_string().replace(&ask, n))))])
    }).collect())));
    let mut s = String::new();
    obj(top).write(&mut s, 9);
    s
}

#[cfg(test)]
mod tests {
    use super::*;
    struct Dir(PathBuf);
    impl Dir { fn new(n: &str) -> Self { let p = std::env::temp_dir().join(format!("vcol-lists-{n}-{}", std::process::id())); let _ = fs::remove_dir_all(&p); fs::create_dir_all(p.join("own")).unwrap(); #[cfg(unix)] { use std::os::unix::fs::PermissionsExt; fs::set_permissions(&p, fs::Permissions::from_mode(0o700)).unwrap(); } Dir(p) } fn own(&self) -> PathBuf { self.0.join("own") }
        fn may(&self, n: &str) -> Result<()> { may(Some(&self.0), Some(&self.own()), n, None) }
        fn put(&self, w: Which, s: &str) { let p = self.0.join(w.file()); let _ = fs::remove_file(&p); crate::wishes::write_new(&p, s.as_bytes()).unwrap(); } }
    impl Drop for Dir { fn drop(&mut self) { let _ = fs::remove_dir_all(&self.0); } }

    #[test]
    fn the_lists_that_come_along_allow_all_that_is_known() {
        for (n, _) in KNOWN { let n = n.replace('*', "x"); may(None, None, &n, None).unwrap(); }
        assert!(may(None, None, "something", None).is_err());
        assert!(parse(Which::Allow, CAME_ALLOW.as_bytes()).unwrap().wrong.is_empty());
        assert!(parse(Which::Deny, CAME_DENY.as_bytes()).unwrap().code > 0);
    }
    #[test]
    fn deny_wins_and_what_is_not_named_is_blocked() {
        let d = Dir::new("wins");
        assert!(change(&d.0, &d.own(), Change::Deny, "addon:shop", Some("not here")).unwrap());
        assert!(!change(&d.0, &d.own(), Change::Deny, "addon:shop", None).unwrap());
        assert!(d.may("addon:shop").unwrap_err().to_string().contains("not here"));
        d.may("addon:shop2").unwrap();
        change(&d.0, &d.own(), Change::Allow, "addon:shop", None).unwrap();
        assert!(d.may("addon:shop").is_err());
        assert!(change(&d.0, &d.own(), Change::Undeny, "addon:shop", None).unwrap());
        d.may("addon:shop").unwrap();
        change(&d.0, &d.own(), Change::Unallow, "browser", None).unwrap();
        assert!(d.may("browser").unwrap_err().to_string().contains("vcol lists allow browser"));
        for n in ["shell", "addon:", "addon:a b", "addon:sh*", "*", "/bin/sh", ""] { assert!(change(&d.0, &d.own(), Change::Allow, n, None).is_err(), "{n}"); }
        assert!(change(&d.0, &d.own(), Change::Deny, "*", None).is_err());
    }
    #[cfg(unix)]
    #[test]
    fn a_program_is_denied_by_path_link_and_file_name() {
        let d = Dir::new("path");
        let real = d.0.join("real-tool"); fs::write(&real, b"x").unwrap();
        let link = d.0.join("tool"); std::os::unix::fs::symlink(&real, &link).unwrap();
        let ask = |p: &Path| may(Some(&d.0), Some(&d.own()), "dev:gcc", Some(p));
        ask(&link).unwrap();
        for e in [real.to_str().unwrap(), link.to_str().unwrap(), "real-tool", "tool"] {
            change(&d.0, &d.own(), Change::Deny, e, None).unwrap();
            assert!(ask(&link).is_err(), "{e}");
            change(&d.0, &d.own(), Change::Undeny, e, None).unwrap();
        }
        ask(&link).unwrap();
    }
    #[test]
    fn default_deny_blocks_all_and_the_lists_are_not_opened() {
        let d = Dir::new("strict");
        change(&d.0, &d.own(), Change::DefaultDeny, "", None).unwrap();
        d.put(Which::Allow, "this is no JSON");
        let e = d.may("box").unwrap_err().to_string();
        assert!(e.contains("defaultallow") && !e.contains("JSON"), "{e}");
        assert!(show(Some(&d.0), Some(&d.own())).contains("\"blocked\": true"));
        assert!(change(&d.0, &d.own(), Change::DefaultAllow, "", None).is_err());      // a list that is wrong: it stays blocked
        assert!(blocked(Some(&d.own())));
        d.put(Which::Allow, CAME_ALLOW);
        change(&d.0, &d.own(), Change::DefaultAllow, "", None).unwrap();
        d.may("box").unwrap();
        // written by hand: noted at the first start, and taking it back by hand is not enough
        d.put(Which::Deny, &CAME_DENY.replacen("\"default\": \"allow\"", "\"default\": \"deny\"", 1));
        assert!(!blocked(Some(&d.own())) && d.may("box").is_err() && blocked(Some(&d.own())));
        d.put(Which::Deny, CAME_DENY);
        assert!(d.may("box").is_err());
        change(&d.0, &d.own(), Change::DefaultAllow, "", None).unwrap();
        d.may("box").unwrap();
        d.put(Which::Allow, "broken");
        change(&d.0, &d.own(), Change::Reset, "", None).unwrap();
        assert_eq!(fs::read_to_string(d.0.join(ALLOW)).unwrap(), CAME_ALLOW);
        assert_eq!(fs::read_to_string(d.0.join("allowlist.json.old")).unwrap(), "broken");
    }
    #[test]
    fn what_is_wrong_blocks() {
        let d = Dir::new("wrong");
        for s in ["", "[]", "{}", "{\"version\": 1}", "{\"version\": 1, \"default\": true}", "{\"version\": 2, \"default\": \"allow\"}", "{\"version\": 1, \"default\": \"allow\", \"more\": 1}", "{\"version\": 1, \"default\": \"allow\", \"programs\": 3}"] {
            for w in [Which::Allow, Which::Deny] { d.put(w, s); assert!(d.may("box").is_err(), "{s}"); fs::remove_file(d.0.join(w.file())).unwrap(); }
        }
        d.put(Which::Deny, "{\"version\": 1, \"default\": \"allow\", \"programs\": [\n{\"nam\": \"git\"}]}");
        assert!(d.may("box").unwrap_err().to_string().contains("line 2"));
        fs::remove_file(d.0.join(DENY)).unwrap();
        d.put(Which::Allow, "{\"version\": 1, \"default\": \"allow\", \"programs\": [{\"name\": \"box\"},\n{\"name\": \"shell\"}]}");
        d.may("box").unwrap();
        assert_eq!(read(Some(&d.0), Which::Allow).unwrap().wrong[0].0, 2);
        assert!(d.may("git").is_err());
        #[cfg(unix)]
        { use std::os::unix::fs::PermissionsExt; fs::set_permissions(d.0.join(ALLOW), fs::Permissions::from_mode(0o666)).unwrap(); assert!(d.may("box").is_err()); }
    }
}
