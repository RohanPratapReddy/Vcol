//! commands.json: the commands of Vcol under names of your own, commands made of several of them, and commands that are frozen (.dmp/design/commands.md). It lies beside addon.json.
//!
//! This is only a translator: it turns the words that somebody typed into words that Vcol has already, or says that they are frozen. It runs nothing, and no word ever goes through a shell.
//!
//! One list for each use of Vcol: `vcol` (the program), `sql`, `doc`, `key` (the languages of databases), `fs`, `dataset`, `ver` (versions), `archive`. An entry:
//!     name        what is typed
//!     run         what Vcol does then; without it the entry is about the command of Vcol that has this name
//!     frozen      true: refused, wherever it would run, also as a step of another entry
//!     ask         true: a question comes first
//!     keep_going  true: the next step runs also when one failed
//!     note        for people
//! `default` says for each use what happens to the commands of Vcol that no entry names: "allow", or "deny": then only what has an entry works.
//! A step means a command of Vcol itself, never another entry, so nothing can go round in circles.
use crate::json::{line, Json};
use crate::words::printable;
use crate::{invalid, io, Refusal, Result};
use std::fmt::Write;
use std::fs;
use std::path::Path;

pub const FILE: &str = "commands.json";
pub const CAME: &str = include_str!("../lists/commands.json");
pub const USES: [&str; 8] = ["vcol", "sql", "doc", "key", "fs", "dataset", "ver", "archive"];
const SQL: usize = 1;
const DOC: usize = 2;
const KEY: usize = 3;
/// These always work and keep their meaning, or nobody could repair the file any more.
pub const ALWAYS: &[&str] = &["commands", "help", "version", "completion", "setup", "lists", "settings"];
/// No step: what they change decides what may start, and that is asked for each time.
const NO_STEP: &[&str] = &["commands", "setup", "lists", "addon", "settings"];
const MOST: usize = 10_000;
/// The first words of commands in SQL. They are looked for inside of others too: WITH .. DELETE, EXPLAIN DELETE, CREATE TRIGGER .. BEGIN DELETE.
const VERBS: &[&str] = &["select", "insert", "update", "delete", "merge", "truncate", "drop", "create", "alter", "call", "values", "copy", "grant", "revoke", "refresh", "replace", "execute", "do", "attach", "detach", "import", "export", "vacuum", "restore"];
const SQL_MORE: &[&str] = &["with", "explain", "begin", "commit", "rollback", "start", "savepoint", "release", "set", "show", "use", "prepare", "deallocate", "declare", "fetch", "close", "analyze", "reindex", "comment", "calc", "lock", "listen", "notify", "keep", "pragma", "describe", "checkpoint", "run", "end", "reset", "table", "move", "abort", "discard", "cluster", "schedule", "security"];
const DOCS: &[&str] = &["find", "aggregate", "count", "distinct", "explain", "insert", "update", "delete", "bulkwrite", "findandmodify", "create", "drop", "dropdatabase", "collmod", "converttocapped", "renamecollection", "createindexes", "dropindexes", "listcollections", "listindexes", "listdatabases", "collstats", "dbstats", "committransaction", "aborttransaction", "starttransaction", "ping", "hello", "buildinfo", "$out", "$merge"];

#[derive(Debug, Clone, Default, PartialEq)]
pub struct Entry { pub name: String, pub steps: Vec<Vec<String>>, pub frozen: bool, pub ask: bool, pub keep_going: bool, pub note: Option<String> }
#[derive(Debug, Clone, Default)]
pub struct Book { pub there: bool, pub deny: [bool; 8], pub uses: [Vec<Entry>; 8], pub wrong: Vec<(usize, String)> }
/// What a command of somebody's own means now.
#[derive(Debug, Clone, PartialEq)]
pub struct Plan { pub steps: Vec<Vec<String>>, pub ask: bool, pub keep_going: bool, pub yes: bool, pub note: String }

pub fn number(u: &str) -> Result<usize> { USES.iter().position(|x| *x == u).ok_or_else(|| Refusal::Invalid(format!("'{}' is no use of Vcol; there are: {}", printable(u, 40), USES.join(", ")))) }
fn is_language(u: usize) -> bool { (SQL..=KEY).contains(&u) }

/// The documents know a few commands under many names; all that delete are one here, as they are in the library.
fn plain(u: usize, name: &str) -> String {
    let n = name.split_whitespace().collect::<Vec<_>>().join(" ");
    if u != DOC { return if u == SQL || u == KEY { n.to_ascii_lowercase() } else { n }; }
    let n = n.to_ascii_lowercase();
    match n.as_str() {
        "deleteone" | "deletemany" | "remove" => "delete".into(),
        "insertone" | "insertmany" | "save" => "insert".into(),
        "updateone" | "updatemany" | "replaceone" => "update".into(),
        "findone" => "find".into(),
        "findoneandupdate" | "findoneandreplace" | "findoneanddelete" => "findandmodify".into(),
        "countdocuments" | "estimateddocumentcount" => "count".into(),
        "createindex" => "createindexes".into(),
        "dropindex" => "dropindexes".into(),
        _ => n,
    }
}
fn check_name(u: usize, e: &Entry) -> Result<()> {
    let n = e.name.as_str();
    let words: Vec<&str> = n.split(' ').collect();
    let good = |w: &str| !w.is_empty() && !w.starts_with(['-', '.']) && w.chars().all(|c| c.is_alphanumeric() || "_-.$".contains(c));
    if n.len() > 100 || !words.iter().all(|w| good(w)) { return invalid(format!("'{}' is no name: letters, digits, _ - . and one space between two words", printable(n, 60))); }
    if u == 0 && ALWAYS.contains(&words[0]) { return invalid(format!("'{}' always stays as it is", words[0])); }
    let most = match u { 0 | KEY => 2, SQL => 4, _ => 1 };
    if words.len() > if e.steps.is_empty() { most } else { 1 } { return invalid(format!("'{}': {}", printable(n, 60), if e.steps.is_empty() { "too many words" } else { "a command of your own has a name of one word" })); }
    let l = plain(u, n);
    let first = l.split(' ').next().unwrap_or("");
    if !e.steps.is_empty() {
        if u == SQL && (VERBS.contains(&first) || SQL_MORE.contains(&first)) { return invalid(format!("'{n}' begins commands of SQL, so nothing else can be called so")); }
        if u == DOC && matches!(first, "db" | "show" | "use") { return invalid(format!("'{n}' begins commands for documents, so nothing else can be called so")); }
    }
    Ok(())
}
/// Is it a command that Vcol has? `known`: lines "fs make ls stat ..", for the uses that are no languages.
fn is_known(u: usize, name: &str, known: &str) -> bool {
    let l = plain(u, name);
    let first = l.split(' ').next().unwrap_or("");
    match u {
        SQL => VERBS.contains(&first) || SQL_MORE.contains(&first),
        DOC => DOCS.contains(&first),
        _ => { let mut lines = known.lines().filter_map(|x| x.split_once(' ')).filter(|(w, _)| *w == USES[u]).peekable(); lines.peek().is_none() || lines.any(|(_, all)| all.split(' ').any(|w| w == first)) }
    }
}

/* ---------------------------------------------------------------- places for values */

#[derive(Debug, PartialEq)]
enum Part<'a> { Text(&'a str), Value(usize, Option<&'a str>), Rest }
/// {1}, {2=something}, {*}. Any other bracket is itself, so documents and JSON can be written as they are.
fn parts(s: &str) -> Vec<Part<'_>> {
    let (mut out, mut from, mut at) = (Vec::new(), 0, 0);
    while let Some(o) = s[at..].find('{').map(|x| x + at) {
        at = o + 1;
        let Some(c) = s[at..].find('}').map(|x| x + at) else { break };
        let inside = &s[at..c];
        let (no, other) = inside.split_once('=').map_or((inside, None), |(a, b)| (a, Some(b)));
        let p = if inside == "*" { Part::Rest } else if (1..=2).contains(&no.len()) && no.bytes().all(|b| b.is_ascii_digit()) && no != "0" && no != "00" { Part::Value(no.parse().unwrap_or(1), other) } else { continue };
        if o > from { out.push(Part::Text(&s[from..o])); }
        out.push(p);
        at = c + 1;
        from = at;
    }
    if from < s.len() || out.is_empty() { out.push(Part::Text(&s[from..])); }
    out
}
/// The largest $N of a command in SQL, outside of quotes.
fn dollars(s: &str) -> usize {
    let mut most = 0;
    for t in tokens(s) { if let Token::Other(w) = t { if let Some(n) = w.strip_prefix('$').and_then(|n| n.parse::<usize>().ok()) { most = most.max(n); } } }
    most
}
struct Needs { must: usize, most: usize, rest: bool, any: bool }
fn needs(u: usize, e: &Entry) -> Needs {
    let mut n = Needs { must: 0, most: 0, rest: false, any: false };
    if u == SQL { n.most = e.steps.iter().map(|s| dollars(&s[0])).max().unwrap_or(0); n.must = n.most; n.any = true; return n; }
    let mut has_default = [false; 100];
    for w in e.steps.iter().flatten() { for p in parts(w) { match p {
        Part::Value(k, d) => { n.any = true; n.most = n.most.max(k); has_default[k] |= d.is_some(); }
        Part::Rest => { n.any = true; n.rest = true; }
        Part::Text(_) => {}
    } } }
    n.must = (1..=n.most).rev().find(|k| !has_default[*k]).unwrap_or(0);
    n
}

/* ---------------------------------------------------------------- reading */

fn steps(u: usize, v: &Json) -> Result<Vec<Vec<String>>> {
    let text = |j: &Json| j.text().map(str::to_owned);
    let bad = || Refusal::Invalid(if u == SQL || u == DOC { "run has to be a text, or a list of texts" } else { "run has to be a list of words, or a list of such lists" }.into());
    let l: Vec<Vec<String>> = if u == SQL || u == DOC {
        match v { Json::Text(s) => vec![vec![s.clone()]], Json::List(l) => l.iter().map(|x| text(x).map(|s| vec![s])).collect::<Option<_>>().ok_or_else(bad)?, _ => return Err(bad()) }
    } else {
        let one = |l: &[Json]| l.iter().map(text).collect::<Option<Vec<String>>>();
        match v { Json::List(l) if matches!(l.first(), Some(Json::Text(_))) => vec![one(l).ok_or_else(bad)?], Json::List(l) => l.iter().map(|x| if let Json::List(w) = x { one(w) } else { None }).collect::<Option<_>>().ok_or_else(bad)?, _ => return Err(bad()) }
    };
    if l.is_empty() || l.len() > 100 { return invalid("run needs 1 to 100 steps"); }
    for s in &l {
        let first = s.first().map_or("", |w| w.trim());
        if first.is_empty() { return invalid("a step is empty"); }
        if s.len() > 1000 || s.iter().any(|w| w.contains('\0')) { return invalid("a step has more than 1000 words, or a zero byte in it"); }
        if u == SQL && parts(&s[0]).iter().any(|p| !matches!(p, Part::Text(_))) { return invalid("in SQL a value stands as $1, $2, not as {1}: it is never put into the text"); }
        if u != SQL && u != DOC {
            if parts(first).iter().any(|p| !matches!(p, Part::Text(_))) || first.starts_with('-') { return invalid(format!("'{}': a step begins with the name of a command", printable(first, 40))); }
            if u == 0 && (NO_STEP.contains(&first) || first.starts_with("__")) { return invalid(format!("'{}' cannot be a step: it changes what Vcol may do", printable(first, 40))); }
            if s.iter().any(|w| w != "{*}" && parts(w).contains(&Part::Rest)) { return invalid("{*} stands for whole words, so it is a word of its own"); }
        } else if u == DOC && parts(&s[0]).contains(&Part::Rest) { return invalid("{*} is for words; documents have {1}, {2}"); }
    }
    Ok(l)
}
fn entry(u: usize, v: &Json) -> Result<Entry> {
    let Json::Object(m) = v else { return invalid("an entry has to be an object: {\"name\": \"rm\", \"frozen\": true}") };
    if let Some((k, _)) = m.iter().find(|(k, _)| !["name", "run", "frozen", "ask", "keep_going", "note"].contains(&k.as_str())) { return invalid(format!("\"{}\" is not known here; known are: name, run, frozen, ask, keep_going, note", printable(k, 40))); }
    let flag = |k: &str| match v.get(k) { None | Some(Json::Bool(false)) => Ok(false), Some(Json::Bool(true)) => Ok(true), Some(_) => invalid(format!("{k} has to be true or false")) };
    let e = Entry {
        name: v.get("name").and_then(Json::text).ok_or_else(|| Refusal::Invalid("it has no name".into()))?.to_owned(),
        steps: v.get("run").map_or(Ok(vec![]), |r| steps(u, r))?,
        frozen: flag("frozen")?, ask: flag("ask")?, keep_going: flag("keep_going")?,
        note: match v.get("note") { None => None, Some(n) => Some(n.text().ok_or_else(|| Refusal::Invalid("note has to be a text".into()))?.to_owned()) },
    };
    check_name(u, &e)?;
    if e.ask && e.steps.is_empty() && is_language(u) { return invalid("ask is for commands of your own here; one of the language itself can be frozen"); }
    if e.keep_going && e.steps.len() < 2 { return invalid("keep_going goes with several steps"); }
    Ok(e)
}
pub fn parse(b: &[u8]) -> Result<Book> {
    let bad = |t: String| Refusal::Invalid(format!("{FILE}: {t}"));
    let r = Json::parse(b).map_err(|e| bad(e.to_string()))?;
    let Json::Object(top) = &r.value else { return Err(bad("it has to be an object {..}".into())) };
    match r.value.get("version") { Some(Json::Int(1)) => {} Some(Json::Int(n)) if *n > 1 => return Err(bad(format!("version {n} was written by a newer Vcol"))), _ => return Err(bad("\"version\": 1 is missing".into())) }
    let mut k = Book { there: true, ..Book::default() };
    let word = |j: &Json| match j.text() { Some("allow") => Ok(false), Some("deny") => Ok(true), _ => Err(bad("default has to be \"allow\" (all commands work that are not frozen) or \"deny\" (only those that have an entry)".into())) };
    let mut before = 0;                                               // where each entry begins: `starts` has the values two levels down, in the order of the file
    for (key, v) in top {
        match (key.as_str(), v) {
            ("version", _) => {}
            ("default", Json::Object(m)) => for (u, d) in m { k.deny[number(u).map_err(|e| bad(e.to_string()))?] = word(d)?; },
            ("default", d) => k.deny = [word(d)?; 8],
            (_, Json::List(l)) => {
                let u = number(key).map_err(|e| bad(e.to_string()))?;
                if l.len() > MOST { return Err(bad(format!("more than {MOST} entries for {key}"))); }
                for (n, v) in l.iter().enumerate() {
                    let at = r.starts.get(before + n).map_or(0, |&s| line(b, s));
                    let one = entry(u, v).and_then(|e| if k.uses[u].iter().any(|x| plain(u, &x.name) == plain(u, &e.name)) { invalid(format!("'{}' is there twice", printable(&e.name, 60))) } else { Ok(e) });
                    match one {
                        Ok(e) => k.uses[u].push(e),
                        // a command of somebody's own that is wrong is none. What may be about freezing and cannot be understood: then nobody knows what is frozen
                        Err(e) if v.get("run").is_some() && v.get("frozen").is_none() => k.wrong.push((at, format!("{key}: {e}"))),
                        Err(e) => return Err(bad(format!("line {at}: {key}: {e}"))),
                    }
                }
            }
            _ => { number(key).map_err(|e| bad(e.to_string()))?; return Err(bad(format!("{key} has to be a list [..]"))); }
        }
        before += match v { Json::List(x) => x.len(), Json::Object(x) => x.len(), _ => 0 };
    }
    Ok(k)
}
/// `dir` None: no folder for settings; then nothing is changed and nothing frozen.
pub fn read(dir: Option<&Path>) -> Result<Book> {
    let Some(p) = dir.map(|d| d.join(FILE)) else { return Ok(Book::default()) };
    match crate::wishes::read_bytes(&p)? {
        Some(b) => parse(&b).map_err(|e| Refusal::Invalid(e.to_string().replacen(FILE, &p.display().to_string(), 1))),
        None => Ok(Book::default()),
    }
}

/* ---------------------------------------------------------------- SQL and documents as far as names go */

#[derive(Debug, PartialEq, Clone, Copy)]
enum Token<'a> { Word(&'a str), Str(&'a str), Mark(u8), Other(&'a str) }
/// Words, texts in quotes, marks. Comments are left out; what stands between $$ and $$ is read as if the marks were not there, since it is commands again.
fn tokens(s: &str) -> impl Iterator<Item = Token<'_>> {
    let b = s.as_bytes();
    let mut at = 0;
    std::iter::from_fn(move || loop {
        let c = *b.get(at)?;
        let from = at;
        let word = |c: u8| c.is_ascii_alphanumeric() || c == b'_' || c >= 0x80;
        match c {
            _ if c.is_ascii_whitespace() => at += 1,
            b'-' if b.get(at + 1) == Some(&b'-') => at = s[at..].find('\n').map_or(b.len(), |x| at + x),
            b'/' if b.get(at + 1) == Some(&b'*') => {
                let mut deep = 0;                                     // comments can hold comments
                while at < b.len() { if b[at..].starts_with(b"/*") { deep += 1; at += 2; } else if b[at..].starts_with(b"*/") { deep -= 1; at += 2; if deep == 0 { break; } } else { at += 1; } }
            }
            b'\'' | b'"' | b'`' => {
                // \' is a quote inside of a text only in E'..' and in documents; read both ways the end can lie elsewhere, so the nearer end counts for SQL and what follows is read as commands: rather too much is found than too little
                at += 1;
                while at < b.len() && b[at] != c { at += 1; }
                let t = &s[from + 1..at];
                at = (at + 1).min(b.len());
                return Some(Token::Str(t));
            }
            b'$' => {
                at += 1;
                while at < b.len() && word(b[at]) { at += 1; }
                if b.get(at) == Some(&b'$') && !b.get(from + 1).is_some_and(u8::is_ascii_digit) { at += 1; continue; }
                return Some(Token::Other(&s[from..at]));
            }
            _ if word(c) => { while at < b.len() && word(b[at]) { at += 1; } let w = &s[from..at]; return Some(if c.is_ascii_digit() { Token::Other(w) } else { Token::Word(w) }); }
            _ => { at += 1; return Some(Token::Mark(c)); }
        }
    })
}
/// The commands in a text of SQL: at its beginning, and wherever another one can begin. Each with up to four words. It ends with the first command, unless that one holds others.
fn commands_in(s: &str) -> Vec<Vec<String>> {
    let (mut out, mut open): (Vec<Vec<String>>, Vec<usize>) = (Vec::new(), Vec::new());
    let (mut first, mut last) = (String::new(), Token::Mark(b';'));
    for t in tokens(s) {
        if let Token::Word(w) = t {
            let w = w.to_ascii_lowercase();
            for &k in &open { out[k].push(w.clone()); }
            open.retain(|&k| out[k].len() < 4);
            let body = matches!(first.as_str(), "create" | "do" | "declare" | "begin" | "prepare" | "alter");
            let starts = match last {
                Token::Mark(m) => first.is_empty() || matches!(m, b'(' | b')') || (m == b';' && body),
                Token::Word(l) => match l.to_ascii_lowercase().as_str() {
                    "explain" | "analyze" | "verbose" => first == "explain",
                    "then" | "else" | "begin" | "loop" | "as" => body || first == "merge",
                    "do" => body || first == "insert",
                    "materialized" => first == "with",
                    _ => false,
                },
                _ => false,
            };
            if first.is_empty() || (starts && VERBS.contains(&w.as_str())) {
                if first.is_empty() { first.clone_from(&w); }
                out.push(vec![w]);
                open.push(out.len() - 1);
            }
        } else {
            open.clear();                                             // DROP "x": the words of a name end with what is no word
            if t == Token::Mark(b';') && !first.is_empty() && !matches!(first.as_str(), "create" | "do" | "declare" | "alter") { break; }
        }
        last = t;
    }
    out
}
/// The names of a command for documents, as the library gets it: {"delete": "orders", ..}. All that it does besides counts too: the steps of bulkWrite, $out, findAndModify that removes.
fn names_in(s: &str) -> Vec<String> {
    let mut out: Vec<String> = Vec::new();
    let (mut key, mut was): (Option<&str>, Option<&str>) = (None, None);
    for t in tokens_json(s) {
        match t {
            Token::Str(w) | Token::Word(w) => {
                if was == Some("remove") && w == "true" && out.first().is_some_and(|f| f == "findandmodify") { out.push("delete".into()); }
                key = Some(w);
            }
            Token::Mark(b':') => {
                if let Some(k) = key {
                    let l = plain(DOC, k);
                    if out.is_empty() { out.push(l); }
                    else if matches!(k, "$out" | "$merge") { out.push(l); if out[0] != "insert" { out.push("insert".into()); } }
                    else if out[0] == "bulkwrite" && matches!(k, "insert" | "update" | "delete") { out.push(k.into()); }
                }
                was = key.take();
                continue;
            }
            _ => key = None,
        }
        was = None;
    }
    if out.first().is_some_and(|f| f == "findandmodify") && !out.iter().any(|x| x == "delete") { out.push("update".into()); }
    out
}
/// The same for JSON: \" does not end a text.
fn tokens_json(s: &str) -> impl Iterator<Item = Token<'_>> {
    let b = s.as_bytes();
    let mut at = 0;
    std::iter::from_fn(move || {
        while b.get(at).is_some_and(u8::is_ascii_whitespace) { at += 1; }
        let c = *b.get(at)?;
        let from = at;
        at += 1;
        if c == b'"' || c == b'\'' {
            while at < b.len() && b[at] != c { at += if b[at] == b'\\' { 2 } else { 1 }; }
            let end = at.min(b.len());
            at = end + 1;
            return Some(s.get(from + 1..end).map_or(Token::Other(""), Token::Str));
        }
        let word = |c: u8| c.is_ascii_alphanumeric() || matches!(c, b'_' | b'$' | b'.' | b'-' | b'+') || c >= 0x80;
        if !word(c) { return Some(Token::Mark(c)); }
        while at < b.len() && word(b[at]) { at += 1; }
        Some(Token::Word(&s[from..at]))
    })
}

/* ---------------------------------------------------------------- the two questions */

impl Book {
    fn find(&self, u: usize, name: &str) -> Option<&Entry> { let n = plain(u, name); self.uses[u].iter().find(|e| plain(u, &e.name) == n) }
    /// Has anything to be asked for this use at all?
    pub fn holds(&self, u: usize) -> bool { self.deny[u] || self.uses[u].iter().any(|e| e.frozen) }
    fn refuse(u: usize, e: &Entry) -> Refusal {
        let shown = if u == 0 { format!("vcol {}", e.name) } else { format!("{} ({})", e.name, USES[u]) };
        Refusal::NotAllowed(format!("'{shown}' is frozen{}: {FILE}, vcol commands unfreeze takes it back", e.note.as_ref().map_or_else(String::new, |n| format!(" ({})", printable(n, 200)))))
    }
    fn closed(u: usize, name: &str) -> Refusal { Refusal::NotAllowed(format!("'{}' does not work here: for {} only what stands in {FILE} is allowed (vcol commands)", printable(name, 60), USES[u])) }
    /// May these words run? `own`: they are a step of an entry; then what is not named counts as allowed, what is frozen stays frozen. -> has a question to come first?
    pub fn may_words(&self, u: usize, words: &[&str], own: bool) -> Result<bool> {
        let Some(first) = words.first() else { return Ok(false) };
        if u == 0 && ALWAYS.contains(first) { return Ok(false); }
        let f = plain(u, first);
        let two = words.get(1).map(|w| format!("{f} {}", plain(u, w)));
        // an entry with steps is another command that has this name; as a step the name means that of Vcol
        let mine = |e: &&Entry| { let n = plain(u, &e.name); (n == f || two.as_ref() == Some(&n)) && (e.frozen || e.steps.is_empty()) };
        let l: Vec<&Entry> = self.uses[u].iter().filter(mine).collect();
        if let Some(e) = l.iter().find(|e| e.frozen) { return Err(Self::refuse(u, e)); }
        if self.deny[u] && !own && l.is_empty() { return Err(Self::closed(u, first)); }
        Ok(!own && l.iter().any(|e| e.ask))
    }
    /// The same for a text of one of the languages.
    pub fn may_text(&self, u: usize, text: &str, own: bool) -> Result<()> {
        if !self.holds(u) { return Ok(()); }
        if u == KEY { let w: Vec<&str> = text.split(' ').collect(); return self.may_words(u, &w, own).map(|_| ()); }
        let all: Vec<String> = if u == SQL { commands_in(text).into_iter().map(|w| w.join(" ")).collect() } else { names_in(text) };
        let fits = |c: &str, e: &Entry| { let n = plain(u, &e.name); c == n || c.strip_prefix(n.as_str()).is_some_and(|r| r.starts_with(' ')) };
        for c in &all { if let Some(e) = self.uses[u].iter().find(|e| e.frozen && e.steps.is_empty() && fits(c, e)) { return Err(Self::refuse(u, e)); } }
        if self.deny[u] && !own {
            // WITH only leads to the command behind it
            for c in all.iter().filter(|c| !(u == SQL && all.len() > 1 && c.split(' ').next() == Some("with"))) {
                if !self.uses[u].iter().any(|e| e.steps.is_empty() && fits(c, e)) { return Err(Self::closed(u, c.split(' ').next().unwrap_or(""))); }
            }
        }
        Ok(())
    }
    pub fn is(&self, u: usize, word: &str) -> bool { self.find(u, word).is_some_and(|e| !e.steps.is_empty()) }
    /// Are these words a command of somebody's own? words[0] is its name. None: no, so they mean what Vcol means by them.
    pub fn plan(&self, u: usize, words: &[&str]) -> Result<Option<Plan>> {
        let Some(e) = words.first().and_then(|w| self.find(u, w)).filter(|e| !e.steps.is_empty()) else { return Ok(None) };
        if e.frozen { return Err(Self::refuse(u, e)); }
        let n = needs(u, e);
        let mut args = words[1..].to_vec();
        let is_yes = |a: &&str| matches!(*a, "-y" | "--yes");
        let yes = !is_language(u) && args.iter().any(|a| is_yes(&a));
        let append = !n.any && e.steps.len() == 1 && !is_language(u) || (u == KEY && !n.any && e.steps.len() == 1);
        if yes && !n.rest && !append { args.retain(|a| !is_yes(&a)); }
        if args.len() < n.must || (args.len() > n.most && !n.rest && !append) {
            let how = if n.must == n.most { format!("{}", n.most) } else { format!("{} to {}", n.must, n.most) };
            return invalid(format!("'{}' takes {}{how} {}, and {} came: {}", e.name, if n.rest { "at least " } else { "" }, if how == "1" { "value" } else { "values" }, args.len(), usage(u, e)));
        }
        let value = |k: usize, d: Option<&str>| args.get(k - 1).copied().or(d).unwrap_or("").to_owned();
        let steps = e.steps.iter().map(|s| {
            let mut out: Vec<String> = Vec::new();
            for w in s {
                if u == SQL { out.push(w.clone()); continue; }
                if w == "{*}" { out.extend(args.iter().skip(n.most).map(|a| (*a).to_owned())); continue; }
                out.push(parts(w).into_iter().map(|p| match p { Part::Text(t) => t.to_owned(), Part::Value(k, d) if u == DOC => literal(&value(k, d)), Part::Value(k, d) => value(k, d), Part::Rest => String::new() }).collect());
            }
            if append { out.extend(args.iter().map(|a| (*a).to_owned())); }
            out
        }).collect();
        Ok(Some(Plan { steps, ask: e.ask, keep_going: e.keep_going, yes, note: e.note.clone().unwrap_or_default() }))
    }
}
/// A value inside of a document: numbers, true, false and null as they are, everything else as a text in quotes, so it can never become a part of the command. text:5 is the text 5.
fn literal(v: &str) -> String {
    let t = v.strip_prefix("text:");
    if t.is_none() && matches!(Json::parse(v.as_bytes()).map(|r| r.value), Ok(Json::Null | Json::Bool(_) | Json::Int(_) | Json::Number(_))) { return v.trim().to_owned(); }
    let mut s = String::new();
    crate::picture::quote(&mut s, t.unwrap_or(v));
    s
}
fn usage(u: usize, e: &Entry) -> String {
    let n = needs(u, e);
    let mut s = match u { 0 => format!("vcol {}", e.name), SQL..=KEY => e.name.clone(), 5 => format!("vcol dataset FOLDER {}", e.name), _ => format!("vcol {} FILE {}", USES[u], e.name) };
    for k in 1..=n.most {
        let d = e.steps.iter().flatten().flat_map(|w| parts(w)).find_map(|p| match p { Part::Value(x, Some(d)) if x == k && u != SQL => Some(d.to_owned()), _ => None });
        let _ = match d { Some(d) => write!(s, " [VALUE{k}={d}]"), None => write!(s, " VALUE{k}") };
    }
    if n.rest || !n.any { s.push_str(if n.rest || (e.steps.len() == 1 && u != DOC) { " [MORE...]" } else { "" }); }
    s
}

/* ---------------------------------------------------------------- changing */

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Change { Freeze, Unfreeze, Add, Remove, Ask, Unask, Allow, Unallow, DefaultAllow, DefaultDeny, Reset }
impl Change {
    pub fn from_number(n: i32) -> Result<Self> { use Change::*; [Freeze, Unfreeze, Add, Remove, Ask, Unask, Allow, Unallow, DefaultAllow, DefaultDeny, Reset].get(usize::try_from(n - 1).unwrap_or(99)).copied().ok_or_else(|| Refusal::Invalid("invalid argument".into())) }
}
/// `r#use`: one of USES, or "" for all with the defaults. `run`: JSON as it stands in the file, for Add; `keep_going` too. -> did it change anything
#[allow(clippy::too_many_arguments)]
pub fn change(dir: &Path, what: Change, r#use: &str, name: &str, note: Option<&str>, run: Option<&str>, keep_going: bool, known: &str) -> Result<bool> {
    let _held = crate::wishes::hold(dir)?;
    let p = dir.join(FILE);
    if what == Change::Reset {                                        // the one that was there stays beside it
        match fs::rename(&p, p.with_extension("json.old")) { Ok(()) => {} Err(e) if e.kind() == std::io::ErrorKind::NotFound => {} Err(e) => return Err(io(&p, e)) }
        crate::wishes::write_new(&p, CAME.as_bytes())?;
        return Ok(true);
    }
    let b = crate::wishes::read_bytes(&p)?.unwrap_or_else(|| CAME.as_bytes().to_vec());
    let old = parse(&b).map_err(|e| Refusal::Invalid(format!("{e}. It is not written over: repair it first ({}), or vcol commands reset", p.display())))?;
    let mut v = Json::parse(&b)?.value;
    if matches!(what, Change::DefaultAllow | Change::DefaultDeny) {
        let deny = what == Change::DefaultDeny;
        let mut now = old.deny;
        if r#use.is_empty() { now = [deny; 8]; } else { now[number(r#use)?] = deny; }
        v.set("default", Json::Object(USES.iter().zip(now).map(|(u, d)| ((*u).to_owned(), Json::Text(if d { "deny" } else { "allow" }.into()))).collect()));
        return write(&p, &v).map(|()| now != old.deny);
    }
    let u = number(r#use)?;
    let name = &name.split_whitespace().collect::<Vec<_>>().join(" ");
    let mut l = match v.get(r#use) { Some(Json::List(l)) => l.clone(), _ => vec![] };
    let at = l.iter().position(|e| e.get("name").and_then(Json::text).is_some_and(|n| plain(u, n) == plain(u, name)));
    let unknown = || Refusal::Invalid(format!("Vcol has no command '{}' for {}, so nothing would be held by that", printable(name, 60), r#use));
    let mine = at.is_some_and(|k| l[k].get("run").is_some());
    let mut new = Json::Object(vec![("name".into(), Json::Text(name.clone()))]);
    let flag = match what { Change::Freeze | Change::Unfreeze => "frozen", _ => "ask" };
    match what {
        Change::Freeze | Change::Ask | Change::Allow => {
            if !mine && !is_known(u, name, known) { return Err(unknown()); }
            let e = match at { Some(k) => &mut l[k], None => { l.push(new); l.last_mut().ok_or_else(unknown)? } };
            let was = e.clone();
            if what != Change::Allow { e.set(flag, Json::Bool(true)); }
            if let Some(n) = note { e.set("note", Json::Text(n.into())); }
            if at.is_some() && *e == was { return Ok(false); }
        }
        Change::Unfreeze | Change::Unask => {
            let Some(k) = at.filter(|&k| l[k].get(flag) == Some(&Json::Bool(true))) else { return Ok(false) };
            l[k].remove(flag);
            if ["run", "frozen", "ask"].iter().all(|f| l[k].get(f).is_none()) { l.remove(k); }      // nothing is left of it
        }
        Change::Unallow => match at { Some(k) if !mine && l[k].get("frozen").is_none() => { l.remove(k); } _ => return Ok(false) },
        Change::Remove => match at { Some(k) if mine => { l.remove(k); } _ => return Ok(false) },
        Change::Add => {
            if at.is_some() { return Err(Refusal::NotAllowed(format!("'{name}' is there already: vcol commands remove {name} takes it out"))); }
            new.set("run", Json::parse(run.ok_or_else(|| Refusal::Invalid("invalid argument".into()))?.as_bytes())?.value);
            if keep_going { new.set("keep_going", Json::Bool(true)); }
            if let Some(n) = note { new.set("note", Json::Text(n.into())); }
            let e = entry(u, &new)?;
            if !is_language(u) { for s in &e.steps { if !is_known(u, &s[0], known) { return invalid(format!("a step begins with '{}', and Vcol has no such command for {}", printable(&s[0], 40), r#use)); } } }
            l.push(new);
        }
        _ => return invalid("invalid argument"),
    }
    v.set(r#use, Json::List(l));
    write(&p, &v)?;
    Ok(true)
}
fn write(p: &Path, v: &Json) -> Result<()> {
    let mut s = String::new();
    v.write(&mut s, 0);
    s.push('\n');
    parse(s.as_bytes())?;                                             // what is written can be read
    crate::wishes::write_new(p, s.as_bytes())
}
/// commands.json as Vcol comes with it, if there is none -> was it made
pub fn make(dir: &Path) -> Result<bool> {
    let _held = crate::wishes::hold(dir)?;
    let p = dir.join(FILE);
    if fs::symlink_metadata(&p).is_ok() { return Ok(false); }
    crate::wishes::write_new(&p, CAME.as_bytes())?;
    Ok(true)
}
/// {"there", "default": {"vcol": "allow", ..}, "commands": [{"use", "name", "own", "frozen", "ask", "keep_going", "note", "usage", "steps", "known"}], "wrong": [{"line", "why"}]}
pub fn show(k: &Book, known: &str) -> String {
    let t = |s: &str| Json::Text(s.into());
    let obj = |m: Vec<(&str, Json)>| Json::Object(m.into_iter().map(|(k, v)| (k.to_owned(), v)).collect());
    let mut all = Vec::new();
    for (u, l) in k.uses.iter().enumerate() { for e in l {
        let own = !e.steps.is_empty();
        let good = if own { is_language(u) || e.steps.iter().all(|s| is_known(u, &s[0], known)) } else { is_known(u, &e.name, known) };
        all.push(obj(vec![("use", t(USES[u])), ("name", t(&e.name)), ("own", Json::Bool(own)), ("frozen", Json::Bool(e.frozen)), ("ask", Json::Bool(e.ask)), ("keep_going", Json::Bool(e.keep_going)), ("note", t(e.note.as_deref().unwrap_or(""))),
            ("usage", t(&if own { usage(u, e) } else { String::new() })), ("steps", Json::List(e.steps.iter().map(|s| Json::List(s.iter().map(|w| t(w)).collect())).collect())), ("known", Json::Bool(good))]));
    } }
    let mut s = String::new();
    obj(vec![("there", Json::Bool(k.there)), ("default", obj(USES.iter().zip(k.deny).map(|(u, d)| (*u, t(if d { "deny" } else { "allow" }))).collect())), ("commands", Json::List(all)),
        ("wrong", Json::List(k.wrong.iter().map(|(n, w)| obj(vec![("line", Json::Int(i64::try_from(*n).unwrap_or(0))), ("why", t(w))])).collect()))]).write(&mut s, 9);
    s
}
/// {"ask", "keep_going", "yes", "note", "steps": [[..], ..]}
pub fn plan_json(p: &Plan) -> String {
    let m = [("ask", Json::Bool(p.ask)), ("keep_going", Json::Bool(p.keep_going)), ("yes", Json::Bool(p.yes)), ("note", Json::Text(p.note.clone())),
        ("steps", Json::List(p.steps.iter().map(|s| Json::List(s.iter().map(|w| Json::Text(w.clone())).collect())).collect()))];
    let mut s = String::new();
    Json::Object(m.into_iter().map(|(k, v)| (k.to_owned(), v)).collect()).write(&mut s, 9);
    s
}

#[cfg(test)]
mod tests {
    use super::*;
    fn book(s: &str) -> Book { parse(format!("{{\"version\": 1, {s}}}").as_bytes()).unwrap() }
    fn steps_of(b: &Book, u: usize, w: &[&str]) -> Vec<Vec<String>> { b.plan(u, w).unwrap().unwrap().steps }

    #[test]
    fn the_one_that_comes_along_changes_nothing() {
        let b = parse(CAME.as_bytes()).unwrap();
        for u in 0..8 { assert!(!b.holds(u)); assert!(b.plan(u, &["ls"]).unwrap().is_none()); }
        parse(b"{\"version\": 1}").unwrap();
        for bad in ["{}", "[]", "{\"version\": 2}", "{\"version\": 1, \"cli\": []}", "{\"version\": 1, \"vcol\": {}}", "{\"version\": 1, \"default\": \"no\"}", "{\"version\": 1, \"default\": {\"x\": \"deny\"}}"] { assert!(parse(bad.as_bytes()).is_err(), "{bad}"); }
    }
    #[test]
    fn names_values_and_steps() {
        let b = book(r#""vcol": [{"name": "show", "run": ["cat"]}, {"name": "tidy", "run": [["backup", "{1}", "{1}.bak"], ["vacuum", "{1}"]]}, {"name": "top", "run": ["head", "{1}", "-n", "{2=5}", "{*}"], "ask": true},
            {"name": "js", "run": ["blocks", "{1}", "{\"do\": \"run\", \"x\": {}}"]}]"#);
        assert_eq!(steps_of(&b, 0, &["show", "a.vcol", "--json"]), [["cat", "a.vcol", "--json"]]);
        assert_eq!(steps_of(&b, 0, &["tidy", "a b"]), [vec!["backup", "a b", "a b.bak"], vec!["vacuum", "a b"]]);
        assert_eq!(steps_of(&b, 0, &["top", "f"]), [["head", "f", "-n", "5"]]);
        assert_eq!(steps_of(&b, 0, &["top", "f", "9", "--csv", "x"]), [["head", "f", "-n", "9", "--csv", "x"]]);
        assert_eq!(steps_of(&b, 0, &["js", "f"])[0][2], "{\"do\": \"run\", \"x\": {}}");
        assert!(b.plan(0, &["tidy"]).unwrap_err().to_string().contains("vcol tidy VALUE1"));
        assert!(b.plan(0, &["tidy", "a", "b"]).is_err());
        assert!(b.plan(0, &["tidy", "a", "--yes"]).unwrap().unwrap().yes);
        assert!(b.plan(0, &["top", "f"]).unwrap().unwrap().ask);
        assert!(b.plan(0, &["cat", "f"]).unwrap().is_none());
    }
    #[test]
    fn values_never_become_commands() {
        let b = book(r#""sql": [{"name": "today", "run": "SELECT * FROM t WHERE a = $1 AND b = '$7' AND c < $2"}], "doc": [{"name": "over", "run": "db.t.find({price: {$gt: {1}}})"}]"#);
        assert_eq!(steps_of(&b, SQL, &["TODAY", "1", "2"]), [["SELECT * FROM t WHERE a = $1 AND b = '$7' AND c < $2"]]);
        assert!(b.plan(SQL, &["today", "1"]).is_err() && b.plan(SQL, &["today", "1", "2", "3"]).is_err());
        assert_eq!(steps_of(&b, DOC, &["over", "10"]), [["db.t.find({price: {$gt: 10}})"]]);
        assert_eq!(steps_of(&b, DOC, &["over", "0}}); db.t.drop() //"]), [["db.t.find({price: {$gt: \"0}}); db.t.drop() //\"}})"]]);
        assert_eq!(steps_of(&b, DOC, &["over", "text:10"]), [["db.t.find({price: {$gt: \"10\"}})"]]);
        assert_eq!(steps_of(&b, DOC, &["over", "{\"$gt\": 1}"])[0][0], "db.t.find({price: {$gt: \"{\\\"$gt\\\": 1}\"}})");
        assert_eq!(book(r#""sql": [{"name": "x", "run": "SELECT {1}"}]"#).wrong.len(), 1);
    }
    #[test]
    fn frozen_words() {
        let b = book(r#""vcol": [{"name": "rm", "frozen": true, "note": "ask Ann"}, {"name": "db drop", "frozen": true}, {"name": "vacuum", "ask": true}, {"name": "ls", "run": ["cat"], "frozen": true}], "default": {"fs": "deny"}, "fs": [{"name": "ls"}], "key": [{"name": "flushall", "frozen": true}, {"name": "CONFIG SET", "frozen": true}]"#);
        for own in [false, true] {
            assert!(b.may_words(0, &["rm", "f"], own).unwrap_err().to_string().contains("ask Ann"));
            assert!(b.may_words(0, &["db", "drop"], own).is_err());
        }
        assert!(!b.may_words(0, &["db", "list"], false).unwrap());
        assert!(b.may_words(0, &["vacuum"], false).unwrap() && !b.may_words(0, &["vacuum"], true).unwrap());
        assert!(b.plan(0, &["ls"]).is_err());
        assert!(b.may_words(4, &["ls"], false).is_ok() && b.may_words(4, &["rm"], false).is_err() && b.may_words(4, &["rm"], true).is_ok());
        assert!(b.may_text(KEY, "FlushAll", false).is_err() && b.may_text(KEY, "config set", false).is_err() && b.may_text(KEY, "config get", false).is_ok());
        assert!(b.may_words(0, &["help"], false).is_ok());
    }
    #[test]
    fn frozen_sql_is_found_wherever_a_command_begins() {
        let b = book(r#""sql": [{"name": "DELETE", "frozen": true}, {"name": "drop  table", "frozen": true}]"#.replace("  ", " ").as_str());
        for bad in ["delete from t", " -- x\n/* a /* b */ c */ DELETE FROM t", "WITH x AS (SELECT 1) DELETE FROM t", "WITH d AS (DELETE FROM t RETURNING *) SELECT * FROM d", "EXPLAIN ANALYZE DELETE FROM t", "DROP TABLE t", "drop /* */ table t",
            "CREATE TRIGGER x AFTER INSERT ON t BEGIN DELETE FROM u; END", "CREATE FUNCTION f() AS $$ BEGIN DELETE FROM t; END $$", "PREPARE p AS DELETE FROM t", "MERGE INTO t USING s ON a = b WHEN MATCHED THEN DELETE", "DO $x$ BEGIN DROP TABLE t; END $x$"] {
            assert!(b.may_text(SQL, bad, false).is_err(), "{bad}");
        }
        for good in ["SELECT 'delete from t'", "SELECT * FROM t -- delete", "CREATE TABLE t (a int REFERENCES u ON DELETE CASCADE)", "DROP VIEW t", "SELECT \"delete\" FROM t", "INSERT INTO t VALUES ('drop table')", "SELECT 1; DELETE FROM t"] {
            assert!(b.may_text(SQL, good, false).is_ok(), "{good}");      // the last: only the first command is asked for, the next one when it runs
        }
        let b = book(r#""default": {"sql": "deny"}, "sql": [{"name": "select"}, {"name": "create view"}]"#);
        for good in ["select 1", "WITH a AS (SELECT 1) SELECT * FROM a", "(SELECT 1)", "CREATE VIEW v AS SELECT 1"] { assert!(b.may_text(SQL, good, false).is_ok(), "{good}"); }
        for bad in ["update t set a = 1", "WITH a AS (UPDATE t SET a = 1 RETURNING a) SELECT * FROM a", "BEGIN", "CREATE TABLE t (a int)", "WITH"] { assert!(b.may_text(SQL, bad, false).is_err(), "{bad}"); }
        assert!(b.may_text(SQL, "update t set a = 1", true).is_ok());
    }
    #[test]
    fn frozen_documents() {
        let b = book(r#""doc": [{"name": "deleteMany", "frozen": true}, {"name": "$out", "frozen": true}]"#);
        for bad in [r#"{"delete": "t", "deletes": []}"#, r#"{delete: "t"}"#, r#"{"bulkWrite": 1, "ops": [{"insert": 0}, {"delete": 0}]}"#, r#"{"findAndModify": "t", "remove": true}"#, r#"{"aggregate": "t", "pipeline": [{"$out": "x"}]}"#] { assert!(b.may_text(DOC, bad, false).is_err(), "{bad}"); }
        for good in [r#"{"find": "t", "filter": {"delete": 1, "x": "\"delete\": "}}"#, r#"{"insert": "delete"}"#, r#"{"findAndModify": "t", "update": {"remove": true}, "new": true}"#] { assert_eq!(b.may_text(DOC, good, false).is_ok(), !good.contains("remove"), "{good}"); }
        let b = book(r#""doc": [{"name": "insert", "frozen": true}]"#);
        assert!(b.may_text(DOC, r#"{"aggregate": "t", "pipeline": [{"$merge": "x"}]}"#, false).is_err());
    }
    #[test]
    fn wrong_entries() {
        let b = book("\"vcol\": [\n{\"name\": \"a\", \"run\": [\"lists\"]}, {\"name\": \"b\", \"run\": []},\n{\"name\": \"help\", \"run\": [\"cat\"]}, {\"name\": \"c\", \"run\": [\"{1}\"]}, {\"name\": \"d e\", \"run\": [\"cat\"]}]");
        assert_eq!(b.wrong.iter().map(|w| w.0).collect::<Vec<_>>(), [2, 2, 3, 3, 3]);
        for s in [r#""vcol": [{"name": "rm", "frozn": true}]"#, r#""vcol": [{"name": "rm", "frozen": 1}]"#, r#""vcol": [{"name": "commands", "frozen": true}]"#, r#""vcol": [{"name": "rm"}, {"name": "rm", "frozen": true}]"#, r#""vcol": ["rm"]"#] {
            assert!(parse(format!("{{\"version\": 1, {s}}}").as_bytes()).is_err(), "{s}");
        }
    }
    #[test]
    fn changing() {
        let d = std::env::temp_dir().join(format!("vcol-commands-{}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        fs::create_dir_all(&d).unwrap();
        let known = "vcol ls cat rm vacuum backup db\nfs ls rm";
        let go = |w, u: &str, n: &str, run: Option<&str>| change(&d, w, u, n, None, run, false, known);
        assert!(go(Change::Freeze, "vcol", "rm", None).unwrap() && !go(Change::Freeze, "vcol", "rm", None).unwrap());
        assert!(go(Change::Freeze, "vcol", "remove", None).unwrap_err().to_string().contains("no command"));
        assert!(go(Change::Freeze, "sql", "dorp table", None).is_err() && go(Change::Freeze, "sql", "Drop  Table", None).unwrap());
        assert!(go(Change::Freeze, "vcol", "commands", None).is_err() && go(Change::Freeze, "web", "x", None).is_err());
        assert!(go(Change::Add, "vcol", "tidy", Some(r#"[["vacuum", "{1}"], ["cat", "{1}"]]"#)).unwrap());
        assert!(go(Change::Add, "vcol", "tidy", Some(r#"["ls"]"#)).is_err() && go(Change::Add, "vcol", "t2", Some(r#"["tidy"]"#)).is_err());
        assert!(go(Change::Add, "sql", "select", Some("\"SELECT 1\"")).is_err());
        assert!(go(Change::Ask, "vcol", "tidy", None).unwrap());
        let b = read(Some(&d)).unwrap();
        assert!(b.plan(0, &["tidy", "f"]).unwrap().unwrap().ask && b.may_words(0, &["rm"], false).is_err() && b.may_text(SQL, "drop table t", false).is_err());
        assert!(show(&b, known).contains("vcol tidy VALUE1"));
        assert!(go(Change::Unfreeze, "vcol", "rm", None).unwrap() && !go(Change::Unfreeze, "vcol", "rm", None).unwrap());
        assert!(go(Change::Remove, "vcol", "tidy", None).unwrap() && !go(Change::Remove, "vcol", "tidy", None).unwrap());
        assert!(go(Change::DefaultDeny, "fs", "", None).unwrap() && go(Change::Allow, "fs", "ls", None).unwrap());
        let b = read(Some(&d)).unwrap();
        assert!(b.uses[0].is_empty() && b.may_words(4, &["ls"], false).is_ok() && b.may_words(4, &["rm"], false).is_err() && b.may_words(5, &["read"], false).is_ok());
        assert!(go(Change::DefaultAllow, "", "", None).unwrap());
        let p = d.join(FILE);
        crate::wishes::write_new(&p, b"broken").unwrap();
        assert!(read(Some(&d)).is_err() && go(Change::Freeze, "vcol", "rm", None).is_err() && go(Change::Reset, "", "", None).unwrap());
        assert_eq!(fs::read_to_string(&p).unwrap(), CAME);
        fs::remove_dir_all(&d).unwrap();
    }
}
