//! settings.json: how Vcol looks, what it writes into its logs, how long it keeps things, what it may do (.dmp/design/settings.md). It lies beside addon.json, and one table, `ALL`, says everything
//! about it: names, kinds, defaults, words for people. The file that Vcol comes with, the checks and `vcol settings` are all made from that table.
//!
//! The file is one object with names like "log.level", as the settings of an editor. Comments (`//`, `/* */`) and a comma behind the last entry are allowed, and stay when Vcol changes a value.
//! What is missing has its default, and a value that is the default counts as not said. A value that is wrong is left out, with its line; where that would allow more than was meant (`strict`), the
//! narrow side counts instead. Never in it: passwords, keys, tokens, approvals, libraries to load.
//!
//! What goes before the file: a word on the command line, then the variable of the system (`var`).
use crate::json::{line, Json};
use crate::words::printable;
use crate::{invalid, io, Refusal, Result};
use std::collections::HashMap;
use std::ffi::{CStr, CString};
use std::fmt::Write;
use std::fs;
use std::path::Path;

pub const FILE: &str = "settings.json";
/// The file as Vcol comes with it. A test holds it to `ALL`; `UPDATE_SETTINGS=1 cargo test` writes it anew.
pub const CAME: &str = include_str!("../lists/settings.json");
const LEVELS: &[&str] = &["off", "error", "warn", "info", "debug", "trace"];
const PARTS: &[&str] = &["core", "reader", "writer", "safe", "sign", "seal", "utils", "db", "wal", "sql", "doc", "key", "import", "export", "port", "log"];
const OPS: &[&str] = &["open", "open_safe", "read", "write", "append", "update", "commit", "wal_flush", "checkpoint", "fold", "statement", "import", "export"];
const COLOURS: &[&str] = &["command", "table", "number", "text", "program", "variable"];

#[derive(Debug, Clone, Copy, PartialEq)]
pub enum Is {
    Flag,
    Number(i64, i64),
    Word(&'static [&'static str]),
    Text,
    /// Objects: the names that may stand in it, and what each of them has.
    Colours,
    Levels,
    Times,
}
pub struct Setting {
    pub key: &'static str,
    pub is: Is,
    /// As it stands in the file.
    pub first: &'static str,
    /// The variable that goes before it, "" : none.
    pub var: &'static str,
    /// What counts when the value is wrong, for those that protect something. "": the default.
    pub strict: &'static str,
    pub about: &'static str,
}
const fn s(key: &'static str, is: Is, first: &'static str, var: &'static str, about: &'static str) -> Setting { Setting { key, is, first, var, strict: "", about } }
const fn p(key: &'static str, is: Is, first: &'static str, strict: &'static str, about: &'static str) -> Setting { Setting { key, is, first, var: "", strict, about } }
use Is::*;
pub const ALL: &[Setting] = &[
    s("appearance.theme", Word(&["system", "light", "dark"]), "\"system\"", "", "Colours of all windows, pages and of vcol tui; system: as the computer has it"),
    s("appearance.colors", Word(&["standard", "colorblind", "own"]), "\"standard\"", "", "colorblind: without red against green; own: appearance.ownColors"),
    s("appearance.ownColors", Colours, "{}", "", "Colours of code, like {\"command\": \"#7a3ff2\"}: command, table, number, text, program, variable"),
    s("appearance.textSize", Word(&["small", "normal", "large", "largest"]), "\"normal\"", "", "Text of windows and pages"),
    s("appearance.codeSize", Word(&["small", "normal", "large", "largest"]), "\"normal\"", "", "Commands and tables of windows and pages"),

    s("terminal.colors", Word(&["all", "none"]), "\"all\"", "", "vcol tui: none leaves the colours of the terminal as they are"),
    s("terminal.signs", Word(&["all", "ascii"]), "\"all\"", "", "ascii for old terminals and fonts"),
    s("terminal.tableLines", Word(&["all", "columns", "none"]), "\"all\"", "", "Lines between rows and columns"),
    s("terminal.keyBar", Word(&["all", "two", "one"]), "\"all\"", "", "Lines of the bar of keys at the bottom"),
    s("terminal.keyNames", Word(&["short", "full"]), "\"short\"", "", "^Q or Ctrl+Q"),
    s("terminal.mouse", Flag, "true", "", "Clicks and the wheel; false: the terminal marks and copies as usual"),
    s("terminal.leftSide", Word(&["auto", "always", "never"]), "\"auto\"", "", "The list on the left; auto: when there is room"),
    s("terminal.start", Word(&["look", "ask"]), "\"look\"", "", "What is allowed after the start: only looking, or changes after a question"),
    s("terminal.oldValues", Word(&["30 days", "7 days", "90 days", "for ever", "not at all"]), "\"30 days\"", "", "So long a change made there can be taken back"),
    s("terminal.remember", Flag, "true", "", "Commands and files from before, also for the next time"),
    s("terminal.viKeys", Flag, "false", "", "h j k l move, as in vim"),

    s("output.color", Word(&["auto", "always", "never"]), "\"auto\"", "", "Colours in what commands print (--color)"),
    s("output.format", Word(&["auto", "grid", "json", "csv", "tsv"]), "\"auto\"", "", "How rows look on a terminal (--grid, --json, --csv, --tsv). Scripts and pipes always get the same"),
    s("output.wide", Flag, "false", "", "Do not cut long values in a table (--wide)"),

    s("log.level", Word(LEVELS), "\"off\"", "VCOL_LOG", "What goes into the log of the program: this and everything worse"),
    s("log.parts", Levels, "{}", "VCOL_LOG", "Another level for some parts, like {\"wal\": \"trace\", \"sql\": \"off\"}: core reader writer safe sign seal utils db wal sql doc key import export port log"),
    s("log.to", Word(&["files", "screen"]), "\"files\"", "", "screen: standard error"),
    s("log.folder", Text, "\"\"", "VCOL_LOG_DIR", "Whole path; empty: the folder of this account for logs"),
    s("log.format", Word(&["json", "text", "logfmt"]), "\"json\"", "", "How a line of the files looks"),
    s("log.hideNames", Flag, "false", "", "Names of files, tables and columns only as a hash"),
    s("log.errorTexts", Flag, "false", "", "Also the texts of errors. They can quote a value of a table"),
    s("log.keepDays", Number(-1, 36_500), "30", "VCOL_LOG_MAX_DAYS", "Older files go; -1: never"),
    s("log.maxFiles", Number(-1, 1_000_000), "100", "VCOL_LOG_MAX_FILES", "The oldest go; -1: any number"),
    s("log.maxFileMb", Number(-1, 1_000_000), "50", "VCOL_LOG_MAX_FILE_MB", "Then a new file begins; -1: never"),
    s("log.maxTotalMb", Number(-1, 100_000_000), "1024", "VCOL_LOG_MAX_TOTAL_MB", "All together; the oldest go; -1: any size"),
    s("log.compressAfterDays", Number(-1, 36_500), "1", "VCOL_LOG_COMPRESS_DAYS", "-1: never"),
    s("log.slowMs", Times, "{}", "", "A warning when it took longer, like {\"commit\": 200}: open open_safe read write append update commit wal_flush checkpoint fold statement import export"),
    s("log.crashReports", Text, "\"\"", "VCOL_CRASH", "Folder for a report when the program breaks down, or \"stderr\"; empty: none"),

    s("audit.file", Text, "\"\"", "VCOL_AUDIT", "Every change, chained so that nothing can be taken out; empty: none"),
    s("audit.actor", Text, "\"\"", "VCOL_AUDIT_ACTOR", "Who stands in it; empty: the user of the system"),

    s("fileLog.keepDays", Number(1, 36_500), "30", "", "The log beside a file (vcol filelog FILE)"),
    s("fileLog.maxMb", Number(1, 24), "16", "", "The oldest entries go"),
    s("history.always", Flag, "false", "", "Every .vcol file that is changed gets a history (vcol history), not only those where it was switched on"),
    s("history.maxEntries", Number(0, i64::MAX), "65536", "", "Of a new history; 0: any number"),

    s("database.checkpointMb", Number(1, 1024), "4", "", "What waits in FILE.wal goes into the file when it is so large. Larger: commits get slower"),
    s("database.checkpointCommits", Number(1, 1_000_000), "1000", "", ".. or after so many commits"),
    s("database.checkpointSeconds", Number(0, 31_536_000), "0", "", ".. or after so long; 0: only by size and number. A command that ends does it at once"),
    s("database.durability", Word(&["full", "normal"]), "\"full\"", "", "normal: faster with a WAL, but a power cut may take the last commits"),
    s("database.waitSeconds", Number(1, 86_400), "10", "", "So long a change waits for others that write"),
    s("database.idleSeconds", Number(0, 86_400), "0", "", "Old values leave the file when nobody wrote for so long; 0: 2 seconds, and more for a large file"),
    s("database.memoryMb", Number(1, 1_048_576), "256", "", "One command may use so much"),

    s("autosave.on", Flag, "true", "", "Changes that wait in memory are saved by themselves; a file can have times of its own (vcol autosave)"),
    s("autosave.afterMs", Number(0, 86_400_000), "1000", "", "So long after the last change; 1000 is the least; 0: not by this"),
    s("autosave.everyMs", Number(0, 86_400_000), "5000", "", "Also while the work goes on; 0: not by this"),

    s("versions.keepOldValues", Flag, "false", "", "A change keeps what it deletes or replaces, as with --keep or --keep-days"),
    s("versions.keepDays", Number(0, 36_500), "30", "", ".. for so long; 0: for ever"),
    s("versions.author", Text, "\"\"", "VCOL_AUTHOR", "Who stands in new versions (vcol ver)"),
    s("versions.maxDiffs", Number(1, 1024), "16", "", "Of new families: after so many differences in a row a version is stored whole"),
    s("versions.maxPercent", Number(1, 100), "50", "", ".. and when a difference is larger than this part of the whole"),
    s("versions.cleanDays", Number(0, 100_000), "30", "", "vcol ver FILE clean leaves what is younger"),
    s("versions.copiesDays", Number(1, 36_500), "30", "", "Private copies for git and code that nobody used so long go"),

    s("app.opens", Word(&["window", "browser", "tab", "nothing"]), "\"window\"", "", "vcol app: a window of its own, the browser as a window, a normal tab, or only the address"),
    s("app.start", Word(&["databases", "hub", "archive", "files", "versions", "dataset"]), "\"databases\"", "", "Which app comes first (--of)"),
    s("app.port", Number(0, 65_535), "0", "", "0: any free one"),
    s("app.idleSeconds", Number(1, 86_400), "30", "", "It ends so long after the last page has gone"),

    p("permissions.confirm", Word(&["ask", "never"]), "\"ask\"", "\"ask\"", "never: no question before data are deleted or replaced, as with --yes. What lets a program start is always asked"),
    p("permissions.readOnly", Flag, "false", "true", "Vcol changes no .vcol file and makes none, except copies, backups and exports"),
    s("permissions.trustFiles", Flag, "true", "VCOL_UNTRUSTED", "false: every file is read as one from somebody else: slower, with less memory"),

    p("utilities.app", Flag, "true", "false", "vcol app"),
    p("utilities.terminal", Flag, "true", "false", "vcol tui, also inside of vcol app"),
    p("utilities.network", Flag, "true", "false", "vcol net: servers, and other computers"),
    p("utilities.office", Flag, "true", "false", "LibreOffice, when you linked it"),
    p("utilities.media", Flag, "true", "false", "ffmpeg, when you linked it"),
    p("utilities.git", Flag, "true", "false", "git, when you linked it"),
    p("utilities.code", Flag, "true", "false", "vcol dev: compilers that you linked"),
    p("utilities.addons", Flag, "true", "false", "Add-ons that you added"),
    p("utilities.mount", Flag, "true", "false", "File systems as a folder of this computer"),

    s("runtime.threads", Number(0, 4096), "0", "VCOL_THREADS", "0: as many as there are processors"),
    s("runtime.memoryMb", Number(0, 1_073_741_824), "0", "VCOL_LIMIT_MB", "Most memory that one block of a file may ask for; 0: as Vcol has it"),
    s("runtime.mapFiles", Flag, "true", "VCOL_NO_MMAP", "false: files are read, not mapped into memory"),
    s("runtime.kernels", Text, "\"\"", "VCOL_KERNELS", "Instructions of the processor, plain, sse2, avx2, avx512 or neon; empty: the best there are"),
    s("runtime.scratchFolder", Text, "\"\"", "VCOL_TMP_DIR", "Whole path of a folder for what is only needed for a moment; empty: that of the system"),
];
#[cfg(test)]
const TITLES: &[(&str, &str)] = &[
    ("appearance", "How it looks: windows, pages, terminal"), ("terminal", "vcol tui"), ("output", "What commands print"), ("log", "The log of the program"), ("audit", "A trail that can be proven"),
    ("fileLog", "Log and history of single files"), ("database", "Databases: when what waits goes into the file, and how"), ("autosave", "Saving by itself"), ("versions", "Versions"), ("app", "vcol app"),
    ("permissions", "What is allowed, and what is asked"), ("utilities", "Parts that can be switched off. false: it does not start, also not from a page"), ("runtime", "The computer"),
];

pub fn find(key: &str) -> Option<&'static Setting> { ALL.iter().find(|x| x.key == key) }
#[cfg(test)]
fn group(key: &str) -> &str { key.split('.').next().unwrap_or("") }
fn inside(is: Is) -> &'static [&'static str] { match is { Colours => COLOURS, Levels => PARTS, Times => OPS, _ => &[] } }
fn first(x: &Setting) -> Json { Json::parse(x.first.as_bytes()).map_or(Json::Null, |r| r.value) }

/// Is this a value for it?
fn fits(x: &Setting, v: &Json) -> Result<()> {
    let hex = |t: &str| t.len() == 7 && t.starts_with('#') && t[1..].bytes().all(|b| b.is_ascii_hexdigit());
    match (x.is, v) {
        (Flag, Json::Bool(_)) => Ok(()),
        (Flag, _) => invalid("it is true or false"),
        (Number(a, b), Json::Int(n)) if (a..=b).contains(n) => Ok(()),
        (Number(a, b), _) => if b == i64::MAX { invalid(format!("it is a whole number from {a} on")) } else { invalid(format!("it is a whole number from {a} to {b}")) },
        (Word(l), Json::Text(t)) if l.contains(&t.as_str()) => Ok(()),
        (Word(l), _) => invalid(format!("it is one of: {}", l.join(", "))),
        (Text, Json::Text(t)) if t.len() <= 4000 && !t.chars().any(char::is_control) => {
            if ["log.folder", "runtime.scratchFolder", "audit.file"].contains(&x.key) && !t.is_empty() && !Path::new(t).is_absolute() { return invalid("it is a whole path, from the top on"); }
            Ok(())
        }
        (Text, _) => invalid("it is a text in one line"),
        (is, Json::Object(m)) => {
            for (k, v) in m {
                if !inside(is).contains(&k.as_str()) { return invalid(format!("\"{}\" is not known in it; known are: {}", printable(k, 40), inside(is).join(", "))); }
                match (is, v) {
                    (Colours, Json::Text(t)) if hex(t) => {}
                    (Levels, Json::Text(t)) if LEVELS.contains(&t.as_str()) => {}
                    (Times, Json::Int(n)) if (1..=86_400_000).contains(n) => {}
                    (Colours, _) => return invalid(format!("{k}: a colour is like \"#7a3ff2\"")),
                    (Levels, _) => return invalid(format!("{k}: it is one of: {}", LEVELS.join(", "))),
                    _ => return invalid(format!("{k}: it is a number of milliseconds")),
                }
            }
            Ok(())
        }
        _ => invalid("it is an object, like {}"),
    }
}

/* ---------------------------------------------------------------- the text of the file */

/// Comments and commas behind a last entry become spaces, so that every byte stays where it was.
fn plain(b: &[u8]) -> Vec<u8> {
    let (mut o, mut at, mut comma) = (b.to_vec(), 0, None);
    while at < b.len() {
        match b[at] {
            b'"' => { at += 1; while at < b.len() && b[at] != b'"' { at += if b[at] == b'\\' { 2 } else { 1 }; } at += 1; comma = None; }
            b'/' if b.get(at + 1) == Some(&b'/') => while at < b.len() && b[at] != b'\n' { o[at] = b' '; at += 1; },
            b'/' if b.get(at + 1) == Some(&b'*') => {
                let Some(end) = b[at + 2..].windows(2).position(|w| w == b"*/").map(|x| at + 2 + x + 2) else { return o };      // it never ends: no JSON, at this line
                for c in &mut o[at..end] { if *c != b'\n' { *c = b' '; } }
                at = end;
            }
            b',' => { comma = Some(at); at += 1; }
            b'}' | b']' => { if let Some(c) = comma.take() { o[c] = b' '; } at += 1; }
            c => { if !c.is_ascii_whitespace() { comma = None; } at += 1; }
        }
    }
    o
}
/// Where the values of the object at the top stand, and where they end. Only for text that was read as JSON.
fn spans(b: &[u8]) -> Vec<(usize, usize)> {
    let (mut o, mut deep, mut at, mut from, mut last) = (Vec::new(), 0, 0, None, 0);
    while at < b.len() {
        let c = b[at];
        let start = at;
        if c == b'"' { at += 1; while at < b.len() && b[at] != b'"' { at += if b[at] == b'\\' { 2 } else { 1 }; } }
        at += 1;
        if c.is_ascii_whitespace() { continue; }
        if matches!(c, b'}' | b']') { deep -= 1; }
        if deep == 1 && c == b':' { from = Some(None); continue; }
        if (deep == 1 && c == b',') || deep == 0 { if let Some(Some(f)) = from.take() { o.push((f, last)); } }
        if from == Some(None) { from = Some(Some(start)); }
        if matches!(c, b'{' | b'[') { deep += 1; }
        last = at.min(b.len());
    }
    o
}
struct Text0 { raw: Vec<u8>, top: Vec<(String, Json)>, at: Vec<(usize, usize)> }
fn take(raw: Vec<u8>) -> Result<Text0> {
    let bad = |t: String| Refusal::Invalid(format!("{FILE}: {t}"));
    let b = plain(&raw);
    let r = Json::parse(&b).map_err(|e| bad(e.to_string()))?;
    let Json::Object(top) = r.value else { return Err(bad("it has to be an object {..}".into())) };
    match top.iter().find(|x| x.0 == "version").map(|x| &x.1) { None | Some(Json::Int(1)) => {} Some(Json::Int(n)) if *n > 1 => return Err(bad(format!("version {n} was written by a newer Vcol"))), _ => return Err(bad("\"version\" is 1".into())) }
    let at = spans(&b);
    if at.len() != top.len() { return Err(bad("it cannot be taken apart".into())); }
    Ok(Text0 { raw, top, at })
}

/* ---------------------------------------------------------------- reading */

/// The settings as they count, for C: texts by name, only of what is not the default.
#[derive(Debug, Default)]
pub struct Book { pub there: bool, set: Vec<(&'static str, Json)>, texts: HashMap<String, CString>, vars: HashMap<&'static str, CString>, pub wrong: Vec<(usize, String)> }
fn said(v: &Json) -> String { match v { Json::Text(t) => t.clone(), v => { let mut s = String::new(); v.write(&mut s, 9); s } } }

pub fn parse(raw: &[u8]) -> Result<Book> {
    let t = take(raw.to_vec())?;
    let mut b = Book { there: true, ..Book::default() };
    for ((k, v), (from, _)) in t.top.iter().zip(&t.at) {
        if k == "version" { continue; }
        let at = line(&t.raw, *from);
        let Some(x) = find(k) else { b.wrong.push((at, format!("\"{}\" is no setting (vcol settings shows all)", printable(k, 60)))); continue };
        let v = match fits(x, v) {
            Ok(()) => v.clone(),
            Err(e) => {
                b.wrong.push((at, format!("{k}: {e}. {} counts", if x.strict.is_empty() { x.first } else { x.strict })));
                if x.strict.is_empty() { continue; }
                Json::parse(x.strict.as_bytes())?.value
            }
        };
        if v != first(x) { b.set.push((x.key, v)); }
    }
    b.ready();
    Ok(b)
}
impl Book {
    pub fn value(&self, key: &str) -> Option<&Json> { self.set.iter().find(|x| x.0 == key).map(|x| &x.1) }
    fn ready(&mut self) {
        let c = |t: String| CString::new(t).unwrap_or_default();
        for (k, v) in &self.set {
            self.texts.insert((*k).into(), c(said(v)));
            if let Json::Object(m) = v { for (n, v) in m { self.texts.insert(format!("{k}.{n}"), c(said(v))); } }
        }
        for x in ALL.iter().filter(|x| !x.var.is_empty()) {
            let Some(v) = self.value(x.key) else { continue };
            let t = match x.key {
                "log.level" | "log.parts" => {
                    let mut t = self.value("log.level").map_or("off".into(), said);
                    if let Some(Json::Object(m)) = self.value("log.parts") { for (n, v) in m { let _ = write!(t, ",{n}={}", said(v)); } }
                    t
                }
                "permissions.trustFiles" | "runtime.mapFiles" => "1".into(),      // the variable says the opposite
                _ => said(v),
            };
            self.vars.insert(x.var, c(t));
        }
    }
    /// The value as a text; None: the default counts.
    pub fn text(&self, key: &str) -> Option<&CStr> { self.texts.get(key).map(CString::as_c_str) }
    /// What stands here for a variable of the system that is not set.
    pub fn var(&self, name: &str) -> Option<&CStr> { self.vars.get(name).map(CString::as_c_str) }
}
/// `dir` None: no folder for settings, so all defaults.
pub fn read(dir: Option<&Path>) -> Result<Book> {
    let Some(p) = dir.map(|d| d.join(FILE)) else { return Ok(Book::default()) };
    match crate::wishes::read_bytes(&p)? {
        Some(b) => parse(&b).map_err(|e| Refusal::Invalid(e.to_string().replacen(FILE, &p.display().to_string(), 1))),
        None => Ok(Book::default()),
    }
}

/* ---------------------------------------------------------------- showing and changing */

/// JSON {"settings": [{"key", "value", "default", "from", "changed", "kind", "about", ["choices"], ["least", "most"], ["names"]}], "wrong": [{"line", "why"}]}. `only`: one name, or the beginning of names.
pub fn show(b: &Book, only: &str) -> Result<String> {
    let mut l = Vec::new();
    let t = |s: &str| Json::Text(s.into());
    for x in ALL.iter().filter(|x| only.is_empty() || x.key == only || x.key.strip_prefix(only).is_some_and(|r| r.starts_with('.') || only.ends_with('.'))) {
        let var = std::env::var(x.var).ok().filter(|v| !x.var.is_empty() && !v.is_empty());
        let own = b.value(x.key);
        let mut m = vec![
            ("key".into(), t(x.key)), ("value".into(), own.cloned().unwrap_or_else(|| first(x))), ("default".into(), first(x)),
            ("from".into(), if var.is_some() { Json::Text(format!("variable {}", x.var)) } else if own.is_some() { t(FILE) } else { t("built in") }),
            ("changed".into(), Json::Bool(own.is_some())),
            ("kind".into(), t(match x.is { Flag => "flag", Number(..) => "number", Word(_) => "word", Text => "text", _ => "object" })), ("about".into(), t(x.about)),
        ];
        if let Some(v) = var { m.push(("variable".into(), Json::Text(v))); }
        if let Word(w) = x.is { m.push(("choices".into(), Json::List(w.iter().map(|w| t(w)).collect()))); }
        if let Number(a, b) = x.is { m.push(("least".into(), Json::Int(a))); m.push(("most".into(), Json::Int(b))); }
        if !inside(x.is).is_empty() { m.push(("names".into(), Json::List(inside(x.is).iter().map(|w| t(w)).collect()))); }
        l.push(Json::Object(m));
    }
    if l.is_empty() { return invalid(format!("'{}' is no setting (vcol settings shows all)", printable(only, 60))); }
    let w = b.wrong.iter().map(|(n, y)| Json::Object(vec![("line".into(), Json::Int(*n as i64)), ("why".into(), t(y))])).collect();
    let mut o = String::new();
    Json::Object(vec![("settings".into(), Json::List(l)), ("wrong".into(), Json::List(w))]).write(&mut o, 9);
    Ok(o)
}
/// A value as people type it: on, 30, dark, or JSON for an object.
fn typed(x: &Setting, t: &str) -> Result<Json> {
    let v = match x.is {
        Flag => match t.to_ascii_lowercase().as_str() { "true" | "on" | "yes" => Json::Bool(true), "false" | "off" | "no" => Json::Bool(false), _ => Json::Null },
        Number(..) => t.parse().map_or(Json::Null, Json::Int),
        Word(_) | Text => Json::Text(t.into()),
        _ => Json::parse(t.as_bytes()).map_or(Json::Null, |r| r.value),
    };
    fits(x, &v).map_err(|e| Refusal::Invalid(format!("{}: {e}", x.key)))?;
    Ok(v)
}
fn entry(x: &Setting, v: &str) -> String { format!("  // {}{}\n  \"{}\": {v}", x.about, match x.is { Word(w) => format!(" [{}]", w.join(" | ")), _ => String::new() }, x.key) }
#[cfg(test)]
fn came() -> String {
    let mut o = String::from("// Settings of Vcol. Change them here, or with: vcol settings set log.level info\n// A line that is missing counts as it stands here. Never in here: passwords and keys\n{\n  \"version\": 1");
    let mut before = "";
    for x in ALL {
        let g = group(x.key);
        if g != before && g != "history" { let _ = write!(o, ",\n\n  /* {} */\n{}", TITLES.iter().find(|t| t.0 == g).map_or(g, |t| t.1), entry(x, x.first)); } else { let _ = write!(o, ",\n{}", entry(x, x.first)); }
        before = g;
    }
    o.push_str("\n}\n");
    o
}
fn put(raw: &mut Vec<u8>, x: &Setting, v: &Json) -> Result<()> {
    let t = take(raw.clone())?;
    let mut s = String::new();
    v.write(&mut s, 9);
    match t.top.iter().position(|e| e.0 == x.key) {
        Some(k) => { raw.splice(t.at[k].0..t.at[k].1, s.bytes()); }
        None if *v == first(x) => {}
        None => {
            // behind the last value; a comma that stands there already stays the one between the two
            let b = plain(raw);
            let end = b.iter().rposition(|c| *c == b'}').unwrap_or(b.len());
            let last = t.at.last().map_or_else(|| b.iter().position(|c| *c == b'{').map_or(0, |x| x + 1), |x| x.1);
            let has = code(&raw[last..end], b',').map(|c| last + c + 1);
            let new = format!("{}\n  \"{}\": {s}", if t.at.is_empty() || has.is_some() { "" } else { "," }, x.key);
            let to = has.unwrap_or(last);
            let more = if raw[to..end].contains(&b'\n') { "" } else { "\n" };
            raw.splice(to..to, new.into_bytes().into_iter().chain(more.bytes()));
        }
    }
    Ok(())
}
/// The first `c` outside of comments.
fn code(b: &[u8], c: u8) -> Option<usize> {
    let mut at = 0;
    while at < b.len() {
        if b[at] == b'/' && b.get(at + 1) == Some(&b'/') { while at < b.len() && b[at] != b'\n' { at += 1; } }
        else if b[at] == b'/' && b.get(at + 1) == Some(&b'*') { at = b[at + 2..].windows(2).position(|w| w == b"*/").map_or(b.len(), |x| at + 2 + x + 2); }
        else if b[at] == c { return Some(at); }
        else { at += 1; }
    }
    None
}
fn load(dir: &Path) -> Result<Vec<u8>> {
    let p = dir.join(FILE);
    let raw = crate::wishes::read_bytes(&p)?.unwrap_or_else(|| CAME.as_bytes().to_vec());
    take(raw).map(|t| t.raw).map_err(|e| Refusal::Invalid(format!("{}. It is not written over: repair it, or vcol settings reset", e.to_string().replacen(FILE, &p.display().to_string(), 1))))
}
/// Pairs of name and value; value None: the default. "log.parts.wal" is one entry of an object. All or none. -> how many are different now.
pub fn set(dir: &Path, pairs: &[(&str, Option<&str>)]) -> Result<usize> {
    let _held = crate::wishes::hold(dir)?;
    let mut raw = load(dir)?;
    let before = raw.clone();
    let mut n = 0;
    for (key, value) in pairs {
        let was = parse(&raw)?;
        let old = |x: &Setting| was.value(x.key).cloned().unwrap_or_else(|| first(x));
        let (x, v) = if let Some(x) = find(key) { (x, value.map_or_else(|| Ok(first(x)), |t| typed(x, t))?) } else {
            let (up, name) = key.rsplit_once('.').unwrap_or((key, ""));
            let x = find(up).filter(|x| !inside(x.is).is_empty()).ok_or_else(|| Refusal::Invalid(format!("'{}' is no setting (vcol settings shows all)", printable(key, 60))))?;
            let mut v = old(x);
            match value { None => v.remove(name), Some(t) => v.set(name, if x.is == Times { t.parse().map_or(Json::Null, Json::Int) } else { Json::Text((*t).into()) }) }
            fits(x, &v).map_err(|e| Refusal::Invalid(format!("{}: {e}", x.key)))?;
            (x, v)
        };
        if old(x) != v { n += 1; }
        put(&mut raw, x, &v)?;
    }
    let p = dir.join(FILE);
    parse(&raw)?;
    if raw != before || !p.exists() { crate::wishes::write_new(&p, &raw)?; }
    Ok(n)
}
/// Settings that the file does not have yet, with their defaults and what they are for: after an update, or for a file that was begun by hand. -> how many.
pub fn fill(dir: &Path) -> Result<usize> {
    let _held = crate::wishes::hold(dir)?;
    let mut raw = load(dir)?;
    let mut n = 0;
    for x in ALL {
        let t = take(raw.clone())?;
        if t.top.iter().any(|e| e.0 == x.key) { continue; }
        let b = plain(&raw);
        let end = b.iter().rposition(|c| *c == b'}').unwrap_or(b.len());
        let last = t.at.last().map_or_else(|| b.iter().position(|c| *c == b'{').map_or(0, |x| x + 1), |x| x.1);
        let has = code(&raw[last..end], b',').map(|c| last + c + 1);
        let to = has.unwrap_or(last);
        let more = if raw[to..end].contains(&b'\n') { "" } else { "\n" };
        raw.splice(to..to, format!("{}\n{}{more}", if t.at.is_empty() || has.is_some() { "" } else { "," }, entry(x, x.first)).into_bytes());
        n += 1;
    }
    parse(&raw)?;
    let p = dir.join(FILE);
    if n > 0 || !p.exists() { crate::wishes::write_new(&p, &raw)?; }
    Ok(n)
}
/// The file as Vcol comes with it; the one that was there is kept as settings.json.old.
pub fn reset(dir: &Path) -> Result<bool> {
    let _held = crate::wishes::hold(dir)?;
    let p = dir.join(FILE);
    if fs::read(&p).is_ok_and(|b| b == CAME.as_bytes()) { return Ok(false); }
    if p.exists() { let old = dir.join(format!("{FILE}.old")); fs::rename(&p, &old).map_err(|e| io(&old, e))?; }
    crate::wishes::write_new(&p, CAME.as_bytes())?;
    Ok(true)
}
/// -> true: it was made now.
pub fn make(dir: &Path) -> Result<bool> {
    let _held = crate::wishes::hold(dir)?;
    let p = dir.join(FILE);
    if p.exists() { return Ok(false); }
    crate::wishes::write_new(&p, CAME.as_bytes())?;
    Ok(true)
}

#[cfg(test)]
mod tests {
    use super::*;
    fn t(b: &Book, k: &str) -> Option<String> { b.text(k).map(|x| x.to_str().unwrap().into()) }
    fn v(b: &Book, k: &str) -> Option<String> { b.var(k).map(|x| x.to_str().unwrap().into()) }
    #[test]
    fn the_file_and_the_table_say_the_same() {
        if std::env::var_os("UPDATE_SETTINGS").is_some() { fs::write(concat!(env!("CARGO_MANIFEST_DIR"), "/lists/settings.json"), came()).unwrap(); return; }
        assert_eq!(CAME, came(), "UPDATE_SETTINGS=1 cargo test -p vcol-addons --lib settings writes it anew");
        let b = parse(CAME.as_bytes()).unwrap();
        assert!(b.set.is_empty() && b.wrong.is_empty() && b.texts.is_empty() && b.vars.is_empty());
        for (k, x) in ALL.iter().enumerate() {
            fits(x, &first(x)).unwrap();
            assert!(ALL[..k].iter().all(|y| y.key != x.key) && TITLES.iter().any(|t| t.0 == group(x.key)) | (group(x.key) == "history"), "{}", x.key);
            assert!(x.strict.is_empty() || fits(x, &Json::parse(x.strict.as_bytes()).unwrap().value).is_ok());
        }
    }
    #[test]
    fn reading() {
        let b = parse(b"// mine\n{\"version\": 1, /* a , } */ \"log.level\": \"warn\", // x\n \"log.parts\": {\"wal\": \"trace\",},\n\"log.keepDays\": 30, \"runtime.mapFiles\": false, \"app.port\": 8080,\n}\n").unwrap();
        assert_eq!((t(&b, "log.level"), t(&b, "log.parts.wal"), t(&b, "log.keepDays"), t(&b, "app.port")), (Some("warn".into()), Some("trace".into()), None, Some("8080".into())));
        assert_eq!((v(&b, "VCOL_LOG"), v(&b, "VCOL_NO_MMAP"), v(&b, "VCOL_LOG_MAX_DAYS"), v(&b, "HOME")), (Some("warn,wal=trace".into()), Some("1".into()), None, None));
        assert_eq!(v(&parse(b"{\"log.parts\": {\"sql\": \"debug\"}}").unwrap(), "VCOL_LOG"), Some("off,sql=debug".into()));
        assert_eq!(t(&parse(b"{\"audit.actor\": \"a // b, }\"}").unwrap(), "audit.actor"), Some("a // b, }".into()));
        for bad in [&b"[]"[..], b"{", b"{\"version\": 2}", b"{\"app.port\": 1 \"x\": 2}", b"{\"app.port\": 1, \"app.port\": 2}", b"{} /* no end", b"{,}x", b""] { assert!(parse(bad).is_err(), "{}", String::from_utf8_lossy(bad)); }
    }
    #[test]
    fn a_wrong_value_never_allows_more() {
        let b = parse(b"{\"app.port\": 70000,\n\"permissions.readOnly\": \"no\",\n\"utilities.git\": 1,\n\"permissions.confirm\": \"nevr\",\n\"log.folder\": \"logs\",\n\"colour\": 1}").unwrap();
        assert_eq!(b.wrong.iter().map(|w| w.0).collect::<Vec<_>>(), [1, 2, 3, 4, 5, 6]);
        assert_eq!((t(&b, "app.port"), t(&b, "permissions.readOnly"), t(&b, "utilities.git"), t(&b, "permissions.confirm")), (None, Some("true".into()), Some("false".into()), None));
    }
    #[test]
    fn changing_leaves_the_rest_as_it_was() {
        let d = std::env::temp_dir().join(format!("vcol-settings-{}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        fs::create_dir_all(&d).unwrap();
        let p = d.join(FILE);
        let put = |s: &str| crate::wishes::write_new(&p, s.as_bytes()).unwrap();
        let now = || fs::read_to_string(&p).unwrap();
        for (was, then) in [
            ("{}", "{\n  \"app.port\": 81\n}"), ("{\n  \"version\": 1\n}\n", "{\n  \"version\": 1,\n  \"app.port\": 81\n}\n"), ("{\"version\": 1, // one, two\n}", "{\"version\": 1,\n  \"app.port\": 81 // one, two\n}"),
            ("{\"app.port\" : 5 , \"output.wide\": true}", "{\"app.port\" : 81 , \"output.wide\": true}"), ("{\"version\": 1 // a, b\n}", "{\"version\": 1,\n  \"app.port\": 81 // a, b\n}"),
            ("{\"log.parts\": {\"wal\": \"off\"}, \"app.port\": 1}//}", "{\"log.parts\": {\"wal\": \"off\"}, \"app.port\": 81}//}"),
        ] { put(was); assert_eq!(set(&d, &[("app.port", Some("81"))]).unwrap(), 1, "{was}"); assert_eq!(now(), then); assert_eq!(set(&d, &[("app.port", Some("81"))]).unwrap(), 0); }
        put("{}");
        assert_eq!(set(&d, &[("log.parts.wal", Some("trace")), ("log.slowMs.commit", Some("20")), ("terminal.mouse", Some("off"))]).unwrap(), 3);
        assert_eq!(set(&d, &[("log.parts.wal", None), ("terminal.mouse", None), ("app.start", Some("databases"))]).unwrap(), 2);
        let b = read(Some(&d)).unwrap();
        assert_eq!((t(&b, "log.slowMs.commit"), b.set.len()), (Some("20".into()), 1));
        let old = now();
        for bad in [("app.prot", "1"), ("app.port", "x"), ("log.parts.wla", "off"), ("log.parts.wal", "loud"), ("log.slowMs", "7"), ("app.port.x", "1"), ("version", "2"), ("audit.actor", "a\nb")] { assert!(set(&d, &[("app.port", Some("7")), (bad.0, Some(bad.1))]).is_err(), "{bad:?}"); }
        assert_eq!(now(), old);
        assert_eq!(fill(&d).unwrap(), ALL.len() - 3);
        assert!(fill(&d).unwrap() == 0 && read(Some(&d)).unwrap().set.len() == 1);
        put("{ broken");
        assert!(set(&d, &[("app.port", Some("7"))]).is_err() && now() == "{ broken" && read(Some(&d)).is_err());
        assert!(reset(&d).unwrap() && !reset(&d).unwrap() && now() == CAME && fs::read_to_string(d.join("settings.json.old")).unwrap() == "{ broken");
        for x in ALL { if let Word(w) = x.is { set(&d, &[(x.key, w.last().copied())]).unwrap(); } }
        assert!(read(Some(&d)).unwrap().wrong.is_empty());
        fs::remove_dir_all(&d).unwrap();
    }
    #[test]
    fn showing() {
        let b = parse(b"{\"app.port\": 81}").unwrap();
        let j = Json::parse(show(&b, "app").unwrap().as_bytes()).unwrap().value;
        let Some(Json::List(l)) = j.get("settings") else { panic!() };
        assert!(l.len() == 4 && l.iter().any(|x| x.get("key").and_then(Json::text) == Some("app.port") && x.get("value") == Some(&Json::Int(81)) && x.get("changed") == Some(&Json::Bool(true))));
        assert!(show(&b, "ap").is_err() && show(&b, "").unwrap().len() > 5000);
    }
}
