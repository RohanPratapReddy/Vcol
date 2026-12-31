//! What is on the screens: for every kind of file its tabs, the commands that fill them, and what can be done there.
use crate::grid::C;
use crate::json::{lines, parse, J};
use crate::run::Out;
use std::collections::{BTreeSet, HashMap};

pub type Span = (String, C);
#[derive(Clone)]
pub struct Row { pub cells: Vec<Span>, pub data: J }
#[derive(Default, Clone)]
pub struct Tbl { pub title: String, pub heads: Vec<(String, bool)>, pub rows: Vec<Row>, pub none: String }
#[derive(Clone)]
pub enum B { T(Tbl), L(Vec<Span>), H(String) }
#[derive(Default)]
pub struct Page { pub left: Vec<B>, pub right: Vec<B>, pub facts: String }
/// What a key does. `Do`: a command; it is shown, asked for or refused, as the mode says. `With`: some words are typed before. `Form`: the form of a command, filled in. `Fn`: something of the interface
pub enum W { Do(&'static str), With(&'static str, &'static [(&'static str, &'static str, &'static str)], &'static str), Form(&'static str, &'static str), Fn(&'static str) }
pub struct Act { pub key: &'static str, pub name: &'static str, pub what: W }
const fn act(key: &'static str, name: &'static str, what: W) -> Act { Act { key, name, what } }
pub type Detail = (fn(&View, &J) -> Option<Vec<String>>, fn(&View, &J, &Out) -> Vec<B>);
#[derive(Clone, Copy, PartialEq)]
pub enum Look { Page, Rows, Query }
pub struct Tab { pub name: &'static str, pub look: Look, pub loads: &'static [&'static str], pub fill: fn(&View, &[Option<Out>]) -> Page, pub acts: &'static [Act], pub detail: Option<Detail> }
#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Kind { Folder, Table, Db, Ver, Dataset, Parts, Archive, Fs, Safety, Network, Jobs, Addons, Keys }
pub struct Side { pub deep: usize, pub text: String, pub right: String, pub colour: C, pub set: Vec<(&'static str, String)>, pub tab: Option<usize> }
#[derive(Default)]
pub struct State { pub outs: Vec<Option<Out>>, pub page: Page, pub cur: Vec<usize>, pub top: Vec<usize>, pub part: usize, pub chosen: BTreeSet<usize>, pub detail: Vec<B>, pub of: String, pub right: usize }
pub struct View { pub kind: Kind, pub path: String, pub vars: HashMap<String, String>, pub tab: usize, pub side: Vec<Side>, pub side_cur: usize, pub side_top: usize, pub side_outs: Vec<Option<Out>>, pub states: Vec<Option<State>>, pub serial: u64, pub rows: crate::rows::Rows, pub query: crate::query::Query }
impl View {
    pub fn new(kind: Kind, path: &str) -> View {
        let mut vars = HashMap::new(); vars.insert("file".into(), crate::gate::path(path)); vars.insert("at".into(), crate::gate::path(path));
        if let Some(s) = path.strip_suffix(".vcol") { vars.insert("programs".into(), format!("{s}.qvcol")); }
        let mut v = View { kind, path: path.into(), vars, tab: 0, side: vec![], side_cur: 0, side_top: 0, side_outs: vec![], states: vec![], serial: 0, rows: Default::default(), query: Default::default() };
        if kind == Kind::Fs { v.set("dir", "/") } v.states = tabs(kind).iter().map(|_| None).collect(); v
    }
    pub fn var(&self, n: &str) -> &str { self.vars.get(n).map(|x| x.as_str()).unwrap_or("") }
    pub fn set(&mut self, n: &str, v: &str) { self.vars.insert(n.into(), v.into()); }
    pub fn state(&self) -> Option<&State> { self.states.get(self.tab).and_then(|x| x.as_ref()) }
    pub fn state_mut(&mut self) -> Option<&mut State> { self.states.get_mut(self.tab).and_then(|x| x.as_mut()) }
    /// The chosen line of the table that has the keys
    pub fn row(&self) -> Option<&Row> { let s = self.state()?; let t = s.page.left.iter().filter_map(|b| if let B::T(t) = b { Some(t) } else { None }).nth(s.part)?; t.rows.get(*s.cur.get(s.part)?) }
    pub fn base(&self) -> &str { self.path.rsplit(['/', '\\']).next().filter(|x| !x.is_empty()).unwrap_or(&self.path) }
}
// ------------------------------------------------------------------ small things
pub fn s(t: impl Into<String>, c: C) -> Span { (t.into(), c) }
fn l(t: &str, c: C) -> B { B::L(vec![s(t, c)]) }
fn gap() -> B { B::L(vec![]) }
pub fn many(n: i64) -> String { let t = n.unsigned_abs().to_string(); let mut o = String::new(); for (i, c) in t.chars().enumerate() { if i > 0 && (t.len() - i).is_multiple_of(3) { o.push(',') } o.push(c) } if n < 0 { o.insert(0, '-') } o }
pub fn plural(n: i64, w: &str) -> String { format!("{} {w}{}", many(n), if n == 1 { "" } else { "s" }) }
pub fn size(n: i64) -> String { if n < 1024 { return format!("{n} B") } let mut v = n as f64; let mut u = 0; while v >= 1023.5 && u < 5 { v /= 1024.0; u += 1 } let x = ["B", "KB", "MB", "GB", "TB", "PB"][u]; if v < 9.95 { format!("{v:.1} {x}") } else { format!("{v:.0} {x}") } }
/// A time as people say it: today 17:44, Dec 29 17:44, 2025-11-30
pub fn day(t: &str) -> String {
    let now = time(std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map_or(0, |x| x.as_millis() as i64)); if t.len() < 16 || !t.is_ascii() || now.len() < 16 { return t.into() }
    if t[..10] == now[..10] { return format!("today {}", &t[11..16]) } if t[..4] != now[..4] { return t[..10].into() } let m = t[5..7].parse::<usize>().unwrap_or(1).clamp(1, 12) - 1; format!("{} {} {}", ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"][m], &t[8..10], &t[11..16])
}
/// A time that is written down in UTC, as the clock of this computer shows it
fn utc(t: &str) -> String {
    let n: Vec<i64> = t.split(|c: char| !c.is_ascii_digit()).filter_map(|x| x.parse().ok()).collect(); if n.len() < 5 { return t.into() } let (y, m) = if n[1] > 2 { (n[0], n[1] - 3) } else { (n[0] - 1, n[1] + 9) };
    let days = 365 * y + y.div_euclid(4) - y.div_euclid(100) + y.div_euclid(400) + (153 * m + 2) / 5 + n[2] - 1 - 719468; day(&time((days * 86400 + n[3] * 3600 + n[4] * 60) * 1000))
}
/// Milliseconds since 1970, as the clock of this computer shows them
pub fn time(ms: i64) -> String {
    let (t, mut tm) = (ms.div_euclid(1000), [0i32; 32]);
    #[cfg(unix)] { extern "C" { fn localtime_r(t: *const i64, tm: *mut i32) -> *mut i32; } if unsafe { localtime_r(&t, tm.as_mut_ptr()) }.is_null() { return String::new() } }
    #[cfg(windows)] { extern "C" { fn _localtime64_s(tm: *mut i32, t: *const i64) -> i32; } if unsafe { _localtime64_s(tm.as_mut_ptr(), &t) } != 0 { return String::new() } }
    format!("{:04}-{:02}-{:02} {:02}:{:02}", tm[5] + 1900, tm[4] + 1, tm[3], tm[2], tm[1])
}
pub fn code(n: i32) -> &'static str { match n { 0 => "done", 1 => "nothing found, or different", 2 => "wrong use", 3 => "failed", 4 => "not there", 5 => "busy, try again", 6 => "damaged", 7 => "not allowed", 8 => "the data does not fit", 127 => "vcol was not found", _ => "ended by itself" } }
/// A table out of lines of JSON. A column is "Head|field|how": n number, b bytes, t name, d dim, x text, c command, v variable, m time in ms, y yes or nothing, l list, s short time
pub fn table(title: &str, rows: &[J], cols: &[&str], none: &str) -> Tbl {
    let c: Vec<Vec<&str>> = cols.iter().map(|c| c.split('|').collect()).collect();
    Tbl { title: title.into(), none: none.into(), heads: c.iter().map(|c| (c[0].to_string(), matches!(c[2], "n" | "b"))).collect(), rows: rows.iter().map(|j| Row { cells: c.iter().map(|c| cell(j.get(c[1]), c[2])).collect(), data: j.clone() }).collect() }
}
fn cell(v: &J, how: &str) -> Span {
    if v.null() { return s(if how == "d" || how == "y" { "" } else { "-" }, C::Dim) }
    match how {
        "n" => s(if let J::Num(n) = v { if n.contains(['.', 'e']) { n.clone() } else { many(v.int()) } } else { v.show() }, C::Number), "b" => s(size(v.int()), C::Number), "t" => s(v.show(), C::Table), "c" => s(v.show(), C::Command), "v" => s(v.show(), C::Variable), "x" => s(v.show(), C::Text),
        "m" => s(day(&time(v.int())), C::Dim), "y" => if v.yes() { s("yes", C::Good) } else { s("", C::Dim) }, "s" => s(day(&v.show()), C::Dim), "u" => s(utc(&v.show()), C::Dim), "l" => s(v.arr().iter().map(|x| x.show()).collect::<Vec<_>>().join(", "), C::Table), "d" => s(v.show(), C::Dim), _ => s(v.show(), C::Mid),
    }
}
pub fn facts(kv: &[(&str, Span)]) -> Vec<B> { let w = kv.iter().map(|x| x.0.chars().count()).max().unwrap_or(0) + 2; kv.iter().filter(|x| !x.1 .0.is_empty()).map(|(k, v)| B::L(vec![s(format!("{k:<w$}"), C::Dim), v.clone()])).collect() }
fn js(o: &[Option<Out>], i: usize) -> Vec<J> { o.get(i).and_then(|x| x.as_ref()).map(|x| all(&x.out)).unwrap_or_default() }
/// Lines of JSON, or one list of them
pub fn all(t: &str) -> Vec<J> { match parse(t.trim()) { Some(J::Arr(a)) => a, Some(x) => vec![x], None => lines(t) } }
fn there(o: &[Option<Out>], i: usize) -> bool { o.get(i).is_some_and(|x| x.is_some()) }
fn out(o: &[Option<Out>], i: usize) -> Out { o.get(i).and_then(|x| x.clone()).unwrap_or_default() }
fn trouble(p: &mut Page, o: &[Option<Out>], i: usize) { let x = out(o, i); if x.code > 1 || (x.code != 0 && x.out.is_empty() && !x.err.is_empty()) { for t in x.err.lines().take(4) { p.left.push(l(t.strip_prefix("vcol ").unwrap_or(t), C::Warn)) } } }
fn read(o: &[Option<Out>], i: usize, t: &str) -> String { if there(o, i) { t.into() } else { "reading ..".into() } }
pub fn words(a: &[&str]) -> Vec<String> { a.iter().map(|x| x.to_string()).collect() }
/// Text of a file as lines, or bytes as numbers when it is no text
pub fn content(t: &str, most: usize) -> Vec<B> {
    if t.contains('\0') || t.chars().take(2000).filter(|c| *c == '\u{FFFD}').count() > 20 { return vec![l("It is no text. Take it out to open it with another program.", C::Dim), l(&plural(t.len() as i64, "byte"), C::Number)] }
    let mut o: Vec<B> = t.lines().take(most).map(|x| l(&x.replace('\t', "    ").chars().take(2000).collect::<String>(), C::Text)).collect(); if t.lines().nth(most).is_some() { o.push(l("..", C::Dim)) } o
}
fn join(d: &str, n: &str) -> String { if d.is_empty() { n.into() } else if d.ends_with('/') { format!("{d}{n}") } else { format!("{d}/{n}") } }
pub fn parent(d: &str) -> String { let t = d.trim_end_matches('/'); match t.rfind('/') { Some(0) => "/".into(), Some(i) => t[..i].into(), None => String::new() } }

// ------------------------------------------------------------------ a folder
const KINDS: [(&str, &[&str]); 7] = [("All", &[]), ("Tables", &["table"]), ("Databases", &["database"]), ("Datasets", &["dataset", "partitions"]), ("Versioned", &["*versions"]), ("Archives", &["archive"]), ("File systems", &["file system"])];
/// What vcol says about a folder, and beside it what it leaves out: folders, sets, encrypted files, and what can be imported
fn folder(v: &View, o: &[Option<Out>]) -> Page {
    let mut p = Page::default(); let mut r = vec![]; let dir = if v.path.is_empty() { "." } else { &v.path }; let files = js(o, 0); let mut seen: Vec<(String, bool, i64, i64)> = vec![];
    if let Ok(d) = std::fs::read_dir(dir) { for e in d.flatten().take(20_000) { let n = e.file_name().to_string_lossy().into_owned(); let m = e.metadata().ok(); let t = m.as_ref().and_then(|m| m.modified().ok()).and_then(|t| t.duration_since(std::time::UNIX_EPOCH).ok()).map_or(0, |t| t.as_millis() as i64); seen.push((n, m.as_ref().is_some_and(|m| m.is_dir()), m.map_or(0, |m| m.len() as i64), t)) } }
    let kept: Vec<(String, i64)> = js(o, 1).iter().map(|x| (x.get("name").show(), x.get("bytes").int())).collect(); let names: BTreeSet<&str> = seen.iter().map(|x| x.0.as_str()).chain(kept.iter().map(|x| x.0.as_str())).collect(); let here = |n: &str| if v.path.is_empty() || v.path == "." { n.to_string() } else { join(&v.path, n) };
    let mut add = |name: &str, kind: &str, size: Option<i64>, changed: String, state: Span| { let versions = name.strip_suffix(".vcol").is_some_and(|x| names.contains(format!("{x}.ver.lku").as_str())); let k = KINDS[v.tab].1; if !(k.is_empty() || k.contains(&kind) || (k.contains(&"*versions") && versions)) { return }
        let st = if versions { s("branches", C::Program) } else { state };
        r.push(Row { cells: vec![s(name, if kind == "folder" { C::Mid } else { C::Ink }), s(kind, if matches!(kind, "folder" | "can be imported" | "key") { C::Dim } else { C::Table }), s(size.map_or(String::new(), self::size), C::Number), s(day(&changed), C::Dim), st], data: J::Obj(vec![("name".into(), J::Str(name.into())), ("path".into(), J::Str(here(name))), ("kind".into(), J::Str(kind.into())), ("versions".into(), J::Bool(versions)), ("size".into(), J::Num(size.unwrap_or(0).to_string()))]) }) };
    if v.tab == 0 { let up = std::fs::canonicalize(dir).ok().is_some_and(|x| x.parent().is_some()); if up { add("..", "folder", None, String::new(), s("", C::Dim)) } }
    let mut d: Vec<_> = seen.iter().filter(|x| x.1 && !x.0.starts_with('.') && !x.0.ends_with(".versions") && !x.0.ends_with(".vcol.data")).collect(); d.sort();
    for x in d { let set = std::path::Path::new(dir).join(&x.0).join("_vcol").is_dir(); add(&x.0, if set { "dataset" } else { "folder" }, None, time(x.3), s("", C::Dim)) }
    for j in &files { let n = j.get("file").show(); if n == "Config.vcol" { continue } let fs = v.var(&format!("fs:{}", here(&n))) == "yes"; let k = j.get("kind").show(); let k = if k.starts_with("table") { "table".to_string() } else { k }; let may = j.get("permissions").show(); add(&n, if fs { "file system" } else { &k }, Some(j.get("size").int()), j.get("changed").show().chars().take(16).collect(), if may.is_empty() || may == "rwacduvp" { s("", C::Dim) } else { s(format!("only {may}"), C::Warn) }) }
    let mut f: Vec<_> = seen.iter().filter(|x| !x.1 && !x.0.starts_with('.')).collect(); f.sort();
    for x in f { let low = x.0.to_lowercase(); let k = if low.ends_with(".ptn.lku") { "partitions" } else if low.ends_with(".vcolx") { "encrypted" } else if low.ends_with(".pub") || low.ends_with(".key") { "key" } else if [".csv", ".tsv", ".jsonl", ".ndjson", ".xlsx", ".sql", ".pkl", ".pickle", ".rdb", ".graphml", ".parquet"].iter().any(|e| low.ends_with(e)) && !low.ends_with(".parquet") { "can be imported" } else { continue }; add(&x.0, k, Some(x.2), time(x.3), s("", C::Dim)) }
    for (n, size) in kept.iter().filter(|x| x.0.ends_with(".ptn.lku") && !seen.iter().any(|y| y.0 == x.0)) { add(n, "partitions", Some(*size), String::new(), s("", C::Dim)) }
    let known = r.iter().filter(|x| !matches!(x.data.get("kind").show().as_str(), "folder" | "can be imported" | "key")).count() as i64; p.facts = format!("{} · {}", plural(known, "file"), size(r.iter().map(|x| x.data.get("size").int()).sum()));
    if out(o, 0).code > 1 { trouble(&mut p, o, 0) }
    p.left.push(B::T(Tbl { title: String::new(), heads: [("Name", false), ("Kind", false), ("Size", true), ("Changed", false), ("State", false)].map(|x| (x.0.to_string(), x.1)).into(), rows: r, none: read(o, 0, "Nothing here that Vcol can open. n makes something new.") })); p
}
fn folder_detail(_: &View, j: &J) -> Option<Vec<String>> { let p = crate::gate::path(&j.get("path").show()); match j.get("kind").show().as_str() { "database" | "table" | "archive" => Some(words(&["stat", &p, "--json"])), "file system" => Some(words(&["fs", &p, "tenants", "--json"])), "dataset" => Some(words(&["dataset", &p, "list", "--json"])), "partitions" => Some(words(&["partitions", "list", &p])), "encrypted" => Some(words(&["file", &p, "--json"])), _ => None } }
fn folder_right(_: &View, j: &J, o: &Out) -> Vec<B> {
    let k = j.get("kind").show(); let a = all(&o.out); let x = a.first().cloned().unwrap_or(J::Null); let num = |f: &str| if x.get(f).null() { s("", C::Dim) } else { s(many(x.get(f).int()), C::Number) }; let mut r = facts(&[("kind", s(&k, C::Table))]);
    match k.as_str() {
        "partitions" => { for t in x.get("tables").arr() { r.push(B::L(vec![s(t.get("name").show(), C::Table), s(format!("  {}", plural(t.get("rows").int(), "row")), C::Number)])) } r.extend(facts(&[("files", s(many(x.get("files").arr().len() as i64), C::Number)), ("state", num("state"))])) }
        "dataset" => { r.extend(facts(&[("rows", s(many(a.iter().map(|x| x.get("rows").int()).sum()), C::Number)), ("files", s(many(a.len() as i64), C::Number))])); if let Some(t) = o.err.lines().next() { r.push(l(t, C::Dim)) } }
        "encrypted" => r.push(l("It opens with its key or password.", C::Mid)),
        _ => r.extend(facts(&[("tables", num("tables")), ("rows", num("rows")), ("columns", num("columns")), ("in use", if x.get("live").null() { s("", C::Dim) } else { s(size(x.get("live").int()), C::Number) }), ("free", if x.get("dead").int() > 0 { s(format!("{}, vacuum gives it back", size(x.get("dead").int())), C::Warn) } else { s("", C::Dim) }), ("tenants", if k == "file system" && !a.is_empty() { s(many(a.len() as i64), C::Number) } else { s("", C::Dim) }), ("you may", s(may(&x.get("permissions").show()), C::Mid))])),
    }
    if o.code > 1 { r.extend(o.err.lines().take(3).map(|t| l(t, C::Warn))) }
    r
}
pub fn may(p: &str) -> String { if p == "rwacduvp" { return "do everything".into() } p.chars().filter_map(|c| Some(match c { 'r' => "read", 'w' => "write", 'a' => "append", 'c' => "create", 'd' => "delete", 'u' => "update", 'v' => "keep versions", 'p' => "partition", _ => return None })).collect::<Vec<_>>().join(", ") }
const FOLDER: &[Act] = &[
    act("Enter", "open it", W::Fn("open")), act("n", "new ..", W::Fn("new")), act("i", "import", W::Fn("import")), act("c", "copy", W::With("Copy", &[("to", "New file", "")], "cp {.path} {to}")), act("m", "rename", W::With("Another name; its history and programs go along", &[("to", "New name", "{.path}")], "mv {.path} {to}")),
    act("b", "back up", W::With("A copy while others go on working", &[("to", "Into", "")], "backup {.path} {to}")), act("v", "verify", W::Do("verify {.path}")), act("k", "safety, seal, keys", W::Fn("safety")), act("Space", "choose several", W::Fn("choose")), act("j", "join the chosen", W::Fn("join")), act("d", "compare two", W::Fn("diff")), act("t", "changed now", W::Do("touch {.path}")),
];

// ------------------------------------------------------------------ a database, a table
fn columns(v: &View, o: &[Option<Out>]) -> Page {
    let mut p = Page::default(); let st = js(o, 0); let st = st.first().cloned().unwrap_or(J::Null); let per = js(o, 1); let mut f: Vec<J> = st.get("fields").arr().to_vec(); if f.is_empty() { f = per.iter().map(|x| J::Obj(vec![("name".into(), x.get("column").clone()), ("type".into(), x.get("type").clone())])).collect() }
    for x in &mut f { let q = per.iter().find(|y| y.get("column") == x.get("name")).map(|y| y.get("personal").clone()).unwrap_or(J::Null); if let J::Obj(o) = x { o.push(("personal".into(), q)) } }
    p.facts = format!("{} · {}", plural(f.len() as i64, "column"), plural(st.get("rows").int(), "row")); trouble(&mut p, o, 0);
    p.left.push(B::T(table("", &f, &["Column|name|", "Type|type|", "Nulls|nulls|n", "Smallest|min|x", "Largest|max|x", "Personal?|personal|v"], &read(o, 0, "The table has no columns yet.")))); p.left.push(gap());
    p.left.extend(facts(&[("segments", s(many(st.get("segments").int()), C::Number)), ("changes", s(format!("{} waiting to be folded in, {}", many(st.get("changes").int()), size(st.get("change_bytes").int())), C::Mid))]));
    p.right.push(B::H("Rules".into())); let r = out(o, 2).out; match parse(r.trim()) { Some(J::Obj(a)) if !a.is_empty() => p.right.extend(J::Obj(a).pretty().lines().map(|x| l(x, C::Text))), _ => p.right.push(l(&read(o, 2, "none"), C::Dim)) }
    p.right.push(gap()); p.right.push(B::H("Note".into())); let n = out(o, 3).out; if n.trim().is_empty() { p.right.push(l(&read(o, 3, "none"), C::Dim)) } else { p.right.extend(parse(n.trim()).map(|j| j.pretty()).unwrap_or(n).lines().map(|x| l(x, C::Text))) }
    let _ = v; p
}
const COLUMNS_DB: &[Act] = &[
    act("a", "add a column", W::With("Add a column", &[("name", "Name", ""), ("type", "Type", "text|i8|f8|bool|date|timestamp|json|bytes")], "sql {file} [--db {db}] \"ALTER TABLE {q:table} ADD COLUMN {q:name} {type}\"")), act("r", "rename", W::With("Rename the column", &[("new", "New name", "{.name}")], "mv {file} {.name} {new} {T}")),
    act("t", "other type", W::With("Another type for the column", &[("type", "Type", "text|i8|i4|f8|f4|bool|date|timestamp|json")], "sql {file} [--db {db}] \"ALTER TABLE {q:table} ALTER COLUMN {q:.name} TYPE {type}\"")), act("x", "drop it", W::Do("rm {file} {T} -c {.name}")),
    act("l", "how it is stored", W::With("How the table is stored from now on", &[("json", "As JSON", "{\"layout\":\"chunked\",\"level\":9}")], "fold {file} {T} --storage {json}")), act("e", "edit the rules", W::Fn("rules")), act("n", "edit the note", W::Fn("note")), act("i", "stored methods", W::Do("code {at} {T} -c {.name}")),
];
const COLUMNS: &[Act] = &[act("r", "rename", W::With("Rename the column", &[("new", "New name", "{.name}")], "mv {file} {.name} {new} {T}")), act("x", "drop it", W::Do("rm {file} {T} -c {.name}")), act("p", "add columns from a file", W::Form("paste", "{file} {T}")), act("e", "edit the rules", W::Fn("rules")), act("n", "edit the note", W::Fn("note")), act("i", "stored methods", W::Do("code {at} {T} -c {.name}"))];
fn programs(_: &View, o: &[Option<Out>]) -> Page {
    let mut p = Page::default(); let a: Vec<J> = js(o, 0).into_iter().filter(|x| !matches!(x.get("kind").show().as_str(), "user" | "grant")).collect(); let new = js(o, 1); p.facts = format!("{} · {} new", plural(a.len() as i64, "program"), new.len()); trouble(&mut p, o, 0);
    p.left.push(B::T(table("", &a, &["Name|name|", "Kind|kind|", "Table|table|t", "State|state|"], &read(o, 0, "No triggers, functions or procedures yet."))));
    if !new.is_empty() { p.left.push(gap()); p.left.push(l(&format!("! {} new or changed since they were allowed here: they do not run yet", new.len()), C::Warn)); for x in new.iter().take(5) { p.left.push(l(&format!("  {} {}", x.get("kind").show(), x.get("name").show()), C::Mid)) } p.left.push(l("Allowed is the text, not the name: when a letter changes, it waits again. The yes counts for the whole file.", C::Dim)) }
    p.left.push(B::T(table("Commands in the .qvcol file", &js(o, 2), &["No|number|n", "State|state|", "Kind|kind|c", "Line|line|n"], &read(o, 2, "none")))); p
}
fn program_right(_: &View, j: &J, _: &Out) -> Vec<B> { let mut r = vec![B::H(format!("{} {}", j.get("kind").show(), j.get("name").show()))]; r.extend(content(&j.get("text").show().replace(';', ";\n"), 200)); r }
const PROGRAMS: &[Act] = &[
    act("y", "allow on this computer", W::Do("programs {file} --approve")), act("n", "new", W::Fn("program")), act("x", "drop", W::Do("sql {file} \"DROP {.kind} {q:.name}\"")), act("w", "write commands into the file", W::Fn("write")), act("r", "run the rest", W::Do("run {programs}")), act("g", "one of them again", W::Do("run {programs} --again {.number}")),
    act("c", "take the done ones out", W::Do("text {programs} --clear")), act("v", "the whole text", W::Do("programs {file} --text")), act("V", "commands that are written in the file", W::Do("text {programs}")),
];
fn users(_: &View, o: &[Option<Out>]) -> Page {
    let mut p = Page::default(); let (u, g) = (js(o, 0), js(o, 1)); let r = js(o, 2); let on = r.first().map(|x| x.get("rights").show()).unwrap_or_default(); p.facts = format!("{} · rights {on}", plural(u.len() as i64, "user")); trouble(&mut p, o, 0);
    p.left.push(B::T(table("Users", &u, &["Name|name|", "Known by|known_by|d", "Roles|roles|t"], &read(o, 0, "No users: everybody who can open the file may do all."))));
    p.left.push(B::T(table("Rights", &g, &["User|name|", "On|on|d", "Object|object|t", "May|rights|x"], &read(o, 1, "Nobody was given anything."))));
    p.left.push(l(&if on == "off" { "Rights are off: they are written down but not asked for. SET RIGHTS in Query switches them on.".into() } else { format!("Rights are {on}. You are {}.", r.first().map(|x| x.get("user").show()).unwrap_or_default()) }, if on == "off" { C::Warn } else { C::Dim })); p
}
const USERS: &[Act] = &[
    act("n", "new user", W::With("A new user", &[("name", "Name", "")], "sql {file} \"CREATE USER {q:name}\"")), act("g", "give a right", W::With("Give a right", &[("right", "Right", "SELECT|INSERT|UPDATE|DELETE|ALL"), ("on", "Table", "{table}"), ("name", "To", "{.name}")], "sql {file} [--db {db}] \"GRANT {right} ON {q:on} TO {q:name}\"")),
    act("t", "take away", W::With("Take a right away", &[("right", "Right", "SELECT|INSERT|UPDATE|DELETE|ALL"), ("on", "Table", "{table}"), ("name", "From", "{.name}")], "sql {file} [--db {db}] \"REVOKE {right} ON {q:on} FROM {q:name}\"")), act("x", "remove the user", W::Do("sql {file} \"DROP USER {q:.name}\"")), act("p", "what may be done with the file", W::Fn("safety")),
];
fn copies(_: &View, o: &[Option<Out>]) -> Page {
    let mut p = Page::default(); let r = js(o, 0); let r = r.first().cloned().unwrap_or(J::Null); let st = js(o, 1); let st = st.first().cloned().unwrap_or(J::Null); let role = r.get("role").show(); p.facts = if role.is_empty() { "no copies".into() } else { format!("node {} · {role}", r.get("node").show()) };
    p.left.push(B::H("Copies that follow".into()));
    if role.is_empty() { p.left.push(l(&read(o, 0, "This file has no copies that follow it. i makes it the first one."), C::Mid)) } else { p.left.extend(facts(&[("node", s(r.get("node").show(), C::Table)), ("role", s(role, C::Good)), ("term", s(r.get("term").text(), C::Number)), ("generation", s(r.get("generation").text(), C::Number)), ("transaction", s(r.get("transaction").text(), C::Number))])); p.left.push(l("Only this node is known here; the others answer for themselves.", C::Dim)) }
    p.left.push(gap()); p.left.push(B::H("When this file is lost".into())); p.left.push(l("Open a copy and promote it: it becomes the one that takes changes. What the last moment brought may be missing there.", C::Mid)); p.left.push(gap()); p.left.push(B::H("Waiting for the file".into())); let w = st.get("wal").int(); p.left.push(l(&if w > 0 { format!("{} in the WAL. It goes in by itself when idle; k does it now.", size(w)) } else { read(o, 1, "Nothing waits in a WAL.") }, C::Mid)); p
}
const COPIES: &[Act] = &[
    act("b", "back up now", W::With("A copy while others go on working", &[("to", "Into", "")], "backup {file} {to}")), act("d", "compare with a copy", W::With("What is different", &[("to", "The copy", "")], "diff {file} {to} {T}")), act("i", "make this the first one", W::With("This file is the one that is written to", &[("node", "Name of this node", "one")], "replica {file} init {node}")),
    act("s", "send to copies", W::With("Sends to every copy that comes, as a job, until it is stopped", &[("socket", "Socket", "")], "replica {file} serve {socket}")), act("f", "make a copy that follows", W::With("A copy that follows, as a job", &[("to", "New file", ""), ("node", "Its name", "two"), ("socket", "Socket", "")], "replica {to} follow {node} {socket}")),
    act("p", "promote", W::Do("replica {file} promote")), act("l", "leave", W::Do("replica {file} leave")), act("k", "write the WAL now", W::Do("checkpoint {file}")),
];
fn care(v: &View, o: &[Option<Out>]) -> Page {
    let mut p = Page::default(); let (t, d) = (js(o, 0), js(o, 1)); p.facts = d.first().map(|x| x.get("size").show()).unwrap_or_default(); trouble(&mut p, o, 0);
    if v.kind == Kind::Db { p.left.push(B::T(table("Tables", &t, &["Database|database|", "Table|table|t", "Rows|rows|n", "Bytes|size|b", "Segments|segments|n", "Form|form|d"], &read(o, 0, "No tables yet.")))) }
    p.left.push(B::T(table("Bytes of the file", &d, &["Size|size|x", "What|what|"], &read(o, 1, "")))); if v.kind == Kind::Db { p.left.push(B::T(table("Databases", &js(o, 2), &["Name|name|t", "Tables|tables|n", "Rows|rows|n", "Bytes|bytes|b"], &read(o, 2, "")))) } p
}
const CARE_DB: &[Act] = &[
    act("v", "vacuum: give free space back", W::Do("vacuum {file}")), act("f", "fold changes in", W::Do("fold {file} --db {.database} -t {.table}")), act("n", "new database", W::With("A new database in the file", &[("name", "Name", "")], "db {file} create {name}")), act("r", "rename a database", W::With("Rename the database", &[("new", "New name", "{.name}")], "db {file} rename {.name} {new}")), act("x", "drop a database", W::Do("db {file} drop {.name}")),
    act("t", "drop a table", W::Do("rm {file} --db {.database} -t {.table} --drop")), act("a", "attach a file", W::Form("db", "{file} attach")), act("d", "detach into a file", W::With("A database into a file of its own", &[("to", "New file", "")], "db {file} detach {.name} {to}")), act("p", "a table as a plain file", W::With("A table as a plain file", &[("to", "New file", "")], "db {file} to-plain {.table} {to} --db {.database}")), act("w", "WAL on, off", W::With("Write changes into a WAL first", &[("on", "WAL", "on|off")], "db {file} wal {on}")), act("k", "write the WAL now", W::Do("checkpoint {file}")),
];
const CARE_TABLE: &[Act] = &[act("f", "fold changes in", W::Do("fold {file} {T}")), act("v", "verify", W::Do("verify {file}")), act("d", "make a database of it", W::Form("init", "{file}")), act("s", "split into files", W::Form("split", "{file}")), act("m", "more: safety, seal, keys", W::Fn("safety")), act("k", "branches", W::Fn("branches"))];
fn kept(_: &View, o: &[Option<Out>]) -> Page {
    let mut p = Page::default(); let a = js(o, 0); p.facts = plural(a.len() as i64, "version"); p.left.push(l("Kept inside the file with a change (--keep). Branches are something else: B.", C::Dim)); if out(o, 0).code > 3 { trouble(&mut p, o, 0) }
    p.left.push(B::T(table("", &a, &["Version|version|n", "Time|time|s", "Rows|rows|n", "Bytes|bytes|b", "What|what|", "Label|label|x", "Scope|scope|t", "Until|until|s"], &read(o, 0, "No version yet: a change keeps one when it is made with --keep."))));
    let sc = js(o, 1); let sc: Vec<J> = sc.first().map(|x| x.obj().iter().map(|(k, v)| J::Obj(vec![("name".into(), J::Str(k.clone())), ("what".into(), J::Str(v.text()))])).collect()).unwrap_or_default();
    p.left.push(B::T(table("Scopes: rows and columns with versions of their own", &sc, &["Name|name|t", "What|what|"], &read(o, 1, "none")))); p
}
const KEPT: &[Act] = &[
    act("Enter", "the table as it was before it", W::Fn("before")), act("g", "go back", W::Do("restore {file} {.version} {T}")), act("k", "go back, keep what is now", W::Do("restore {file} {.version} {T} --keep")), act("u", "undo the last change", W::Fn("undo")), act("n", "new scope", W::With("Rows and columns with versions of their own", &[("name", "Name", ""), ("where", "Only rows", ""), ("columns", "Columns", "")], "scope {file} {name} {T} [-w {where}] [-c {columns}]")),
    act("d", "forget the scope", W::Do("scope {file} {.name} {T} --drop")), act("p", "pack versions", W::Do("versions {file} {T} --pack")), act("x", "delete the older ones", W::Do("versions {file} {T} --drop-before {.version}")),
];
fn history(v: &View, o: &[Option<Out>]) -> Page {
    let mut p = Page::default(); let a = js(o, 0); let on = js(o, 1); let st = |k: &str| on.iter().find(|x| x.get("what").show() == k).map(|x| x.get("value").show()).unwrap_or_default(); p.facts = if st("on") == "true" { format!("on · {} entries", st("held")) } else { "off".into() };
    let f: Vec<String> = ["who", "kind", "from", "to"].iter().filter(|k| !v.var(k).is_empty()).map(|k| format!("{k} {}", v.var(k))).collect(); if !f.is_empty() { p.left.push(l(&f.join("   "), C::Text)) }
    if out(o, 0).code == 4 { p.left.push(l("The history of this file is off. o switches it on; it is kept beside the file, never in it.", C::Mid)); return p }
    trouble(&mut p, o, 0); p.left.push(B::T(table("", &a, &["Time|time|u", "Who|who|", "What|what|c", "Table|table|t", "Rows|rows|", "Columns|columns|", "How|how|d"], &read(o, 0, "Nothing was done yet, or nothing fits.")))); p
}
const HISTORY: &[Act] = &[act("f", "filter", W::Fn("history")), act("o", "switch on", W::Do("history {file} on")), act("x", "switch off", W::Do("history {file} off")), act("m", "how much is kept", W::With("How many entries are kept", &[("n", "At most", "65536")], "history {file} on --most {n}"))];

// ------------------------------------------------------------------ versions and branches
fn versions(v: &View, o: &[Option<Out>]) -> Page {
    let mut p = Page::default(); let a = js(o, 0); let graph = out(o, 1).out; p.facts = plural(a.len() as i64, "version"); trouble(&mut p, o, 0);
    let mut t = table("", &a, &["|graph|", "Version|version|n", "Note|note|x", "Time|time|m", "Branch|branch|t", "Labels|labels|l", "Author|author|", "Stored|file_bytes|b"], &read(o, 0, "No versions yet."));
    for r in &mut t.rows { let n = format!("* {} ", r.data.get("version").text()); let g = graph.lines().find(|x| x.contains(&n)).and_then(|x| x.split(&n).next().map(|y| format!("{y}*"))).unwrap_or("*".into()); r.cells[0] = s(g.replace('*', "●").replace('|', "│"), C::Command) }
    p.left.push(B::T(t)); p.left.push(gap()); p.left.push(l("Every command can read them:", C::Dim)); let b = v.path.clone(); p.left.push(l(&format!("{b}@dev   {b}@7   {b}@label   {b}@dev~2   {b}@dev:work"), C::Table)); p
}
fn version_detail(v: &View, j: &J) -> Option<Vec<String>> { Some(if j.get("parent").null() { words(&["ver", v.var("file"), "show", &j.get("version").text(), "--json"]) } else { words(&["ver", v.var("file"), "compare", &j.get("parent").text(), &j.get("version").text(), "--rows", "-n", "40", "--json"]) }) }
fn version_right(_: &View, j: &J, o: &Out) -> Vec<B> {
    let mut r = vec![B::H(format!("version {}", j.get("version").text()))]; r.extend(facts(&[("branch", s(j.get("branch").show(), C::Table)), ("note", s(j.get("note").show(), C::Text)), ("after", s(j.get("parent").show(), C::Number)), ("and", s(j.get("second").show(), C::Number)), ("rows", s(many(j.get("rows").int()), C::Number)), ("stored", s(format!("{}, {}", if j.get("complete").yes() { "complete" } else { "diff" }, size(j.get("file_bytes").int())), C::Mid)), ("kept", s(if j.get("keep").yes() { "for good" } else { "" }, C::Good))])); r.push(gap());
    r.extend(changes(&all(&o.out)).into_iter().take(60)); r
}
/// What `ver compare` says, for people
fn changes(a: &[J]) -> Vec<B> {
    let mut r = vec![]; let Some(x) = a.first() else { return r };
    for t in x.get("tables").arr() { let n = |k: &str, w: &str| { let c = t.get(k).int(); if c > 0 { Some(plural(c, w)) } else { None } }; let mut w: Vec<String> = [n("cells", "cell"), n("rows_in", "new row"), n("rows_out", "row gone").map(|x| x.replace("gones", "gone").replace("row gone", "gone")), n("columns_in", "new column"), n("columns_out", "column gone")].into_iter().flatten().collect(); if t.get("rules").yes() { w.push("rules".into()) } if t.get("new").yes() { w.push("a new table".into()) } let name = t.get("table").show(); r.push(B::L(vec![s(if name.is_empty() { "the table".into() } else { name }, C::Table), s(format!("  {}", if w.is_empty() { "the same".into() } else { w.join(", ") }), C::Mid)])) }
    for t in x.get("rows").arr() { for c in t.get("places").arr() { let head = format!("{} row {}  {}", c.get("sign").show(), c.get("row").show(), c.get("column").show()); r.push(l(head.trim_end(), C::Mid)); if !c.get("before").null() || !c.get("after").null() { r.push(B::L(vec![s("  ", C::Dim), s(if c.get("before").null() { "null".into() } else { c.get("before").show() }, C::OnGone), s("  →  ", C::Dim), s(if c.get("after").null() { "null".into() } else { c.get("after").show() }, C::OnAdded)])) } } } r
}
const VERSIONS: &[Act] = &[
    act("Enter", "open the table as it was", W::Fn("version")), act("t", "open the table of the branch", W::Fn("work")), act("c", "compare", W::Fn("compare")), act("b", "new branch from here", W::With("A new branch; it copies nothing", &[("name", "Name", "")], "ver {file} branch {name} --from {.version}")), act("s", "switch to the branch", W::Do("ver {file} switch {branch}")),
    act("p", "pick this change", W::With("Only this change, into another branch", &[("into", "Into", "{open}")], "ver {file} pick {.version} --into {into}")), act("r", "revert it", W::Do("ver {file} revert {.version} --into {branch}")), act("l", "label it", W::With("A name for this version", &[("name", "Label", "")], "ver {file} label {name} {.version}")), act("o", "save as a file", W::With("A version as an ordinary file", &[("to", "New file", "")], "ver {file} export {.version} {to}")),
    act("z", "set the branch back to it", W::Do("ver {file} reset {.version} --into {branch}")), act("e", "rename, protect, close a branch", W::Form("ver branch", "{file} {branch}")), act("x", "delete the branch", W::Do("ver {file} branch {branch} --delete")),
];
fn work(v: &View, o: &[Option<Out>]) -> Page {
    let mut p = Page::default(); let a = js(o, 0); let x = a.first().cloned().unwrap_or(J::Null); p.facts = if x.get("changed").yes() { "not committed".into() } else { "nothing to commit".into() }; if out(o, 0).code > 1 { trouble(&mut p, o, 0) }
    p.left.push(B::L(vec![s("on ", C::Dim), s(x.get("branch").show(), C::Table), s(format!(", version {}", x.get("version").show()), C::Mid), s(if x.get("prime").null() { String::new() } else { format!("     {} forward, {} backward of {}", x.get("forward").text(), x.get("backward").text(), x.get("prime").show()) }, C::Dim)]));
    if x.get("merge").yes() { p.left.push(l("A merge into this branch is open: see the tab Merge.", C::Warn)) } p.left.push(gap()); p.left.push(B::H("Not committed".into())); let c = changes(&js(o, 1)); if x.get("changed").yes() { p.left.extend(c.into_iter().take(200)) } else { p.left.push(l(&read(o, 0, "Nothing. t opens the table to change it."), C::Mid)) }
    p.left.push(B::T(table("Put aside", &js(o, 2), &["Name|name|t", "Note|note|x", "Branch|branch|", "Time|time|m"], &read(o, 2, "nothing")))); let _ = v; p
}
const WORK: &[Act] = &[
    act("c", "commit", W::With("Commit: only what changed is stored", &[("note", "Note", ""), ("author", "Author", ""), ("complete", "A complete file, no diff", "[ ]"), ("checkpoint", "As a checkpoint", "[ ]")], "ver {file} commit {branch} [-m {note}] [--author {author}] [--full{?complete}] [--checkpoint{?checkpoint}]")), act("t", "open the table", W::Fn("work")), act("a", "put aside", W::With("Puts the changes aside", &[("note", "Note", "")], "ver {file} stash save --into {branch} [-m {note}]")), act("g", "take back what was put aside", W::Do("ver {file} stash take {.name}")), act("f", "forget what was put aside", W::Do("ver {file} stash drop {.name}")), act("x", "discard the changes", W::Do("ver {file} discard {branch}")),
];
fn compared(v: &View, o: &[Option<Out>]) -> Page {
    let mut p = Page::default(); let (a, b) = (v.var("a"), v.var("b")); if a.is_empty() || b.is_empty() { p.left.push(l("Which two? c chooses them: branches, labels or numbers of versions.", C::Mid)); return p }
    let x = js(o, 0); let x = x.first().cloned().unwrap_or(J::Null); trouble(&mut p, o, 0); p.left.push(B::L(vec![s(a, C::Table), s("  with  ", C::Dim), s(b, C::Table)])); let sum: Vec<J> = x.get("tables").arr().to_vec(); let mut rows = vec![];
    for t in x.get("rows").arr() { for c in t.get("places").arr() { let mut c = c.clone(); if let J::Obj(o) = &mut c { o.push(("table".into(), t.get("table").clone())); o.push(("what".into(), J::Str(match c_sign(o) { '+' => "new", '-' => "gone", _ => "changed" }.into()))) } rows.push(c) } }
    p.facts = plural(rows.len() as i64, "place"); p.left.push(B::T(table("", &rows, &["Table|table|t", "Row|row|n", "What|what|", "Column|column|", &format!("{a}|before|x"), &format!("{b}|after|x")], &read(o, 0, "No row is different.")))); p.left.push(B::T(table("Tables", &sum, &["Table|table|t", "Cells|cells|n", "New rows|rows_in|n", "Rows gone|rows_out|n", "New columns|columns_in|n", "Columns gone|columns_out|n", "Rules|rules|y"], &read(o, 0, "")))); p
}
fn c_sign(o: &[(String, J)]) -> char { o.iter().find(|x| x.0 == "sign").and_then(|x| x.1.show().chars().next()).unwrap_or('~') }
const COMPARE: &[Act] = &[act("c", "other ones", W::Fn("compare")), act("m", "merge the second into the first", W::With("Merge", &[("from", "From", "{b}"), ("into", "Into", "{a}"), ("note", "Note", "")], "ver {file} merge {from} --into {into} [-m {note}]")), act("w", "who changed this cell last", W::Do("ver {file} who [-t {.table}] -c {.column} --row {.row}"))];
fn merge(v: &View, o: &[Option<Out>]) -> Page {
    let mut p = Page::default(); let a = js(o, 0); let open = a.iter().filter(|x| x.get("take").null()).count(); p.facts = if a.is_empty() { "no merge is open".into() } else { format!("a merge is open · {open} to decide") };
    if a.is_empty() { p.left.push(l(&read(o, 0, &format!("No merge into {} waits for a decision.", v.var("branch"))), C::Mid)); p.left.push(gap()) } else { p.left.push(l(&if open > 0 { format!("{open} of {} need you: 1 ours, 2 theirs, 3 another value", a.len()) } else { "All is decided: f makes the version.".into() }, if open > 0 { C::Warn } else { C::Good })) }
    if !a.is_empty() { p.left.push(B::T(table("", &a, &["No|n|n", "Kind|kind|d", "Table|table|t", "Row|row|n", "Column|column|", "Before|before|x", "Ours|ours|x", "Theirs|theirs|x", "Taken|take|c"], ""))) }
    for (k, t) in [("rebase", "put a branch on top of another one"), ("squash", "several versions into one"), ("pick", "one version only"), ("revert, reset", "take back")] { p.left.push(B::L(vec![s(format!("{k:<15}"), C::Command), s(t, C::Dim)])) } p
}
const MERGE: &[Act] = &[
    act("m", "begin a merge", W::With("Merge: brings the versions of a branch into another one", &[("from", "From", ""), ("into", "Into", "{branch}"), ("note", "Note", "")], "ver {file} merge {from} --into {into} [-m {note}]")), act("1", "ours", W::Do("ver {file} resolve {.n} ours --into {branch}")), act("2", "theirs", W::Do("ver {file} resolve {.n} theirs --into {branch}")), act("3", "another value", W::With("Another value", &[("value", "Value", "")], "ver {file} resolve {.n} {value} --into {branch}")), act("A", "ours for all", W::Do("ver {file} resolve ours --all --into {branch}")), act("T", "theirs for all", W::Do("ver {file} resolve theirs --all --into {branch}")),
    act("f", "finish", W::Do("ver {file} finish {branch}")), act("x", "stop, all as before", W::Do("ver {file} stop {branch}")), act("r", "rebase", W::Form("ver rebase", "{file} {branch}")), act("q", "squash", W::Form("ver squash", "{file}")),
];
fn room(_: &View, o: &[Option<Out>]) -> Page {
    let mut p = Page::default(); let a = js(o, 0); p.facts = format!("{} · {}", plural(a.len() as i64, "version"), size(a.iter().map(|x| x.get("file_bytes").int()).sum())); trouble(&mut p, o, 0);
    p.left.push(B::T(table("Versions", &a, &["Version|version|n", "Complete|complete|y", "Bytes|file_bytes|b", "Diffs before it|steps|n", "Branches|branches|l", "Labels|labels|l", "Kept|keep|y"], &read(o, 0, "")))); p.left.push(B::T(table("Labels", &js(o, 1), &["Name|name|t", "Version|version|n", "Time|time|m"], &read(o, 1, "none"))));
    let c = js(o, 2); let c = c.first().cloned().unwrap_or(J::Null); p.left.push(B::H("Clean up".into())); let n = c.get("versions").arr().len() + c.get("files").arr().len(); p.left.push(l(&if out(o, 2).code > 1 { out(o, 2).err.trim().to_string() } else if n == 0 { read(o, 2, "Nothing that no branch and no label needs, older than 30 days.") } else { format!("{n} can go, {}", size(c.get("bytes").int())) }, C::Mid)); p
}
const ROOM: &[Act] = &[
    act("n", "new label", W::With("A name for a version", &[("name", "Label", ""), ("version", "Version", "{.version}")], "ver {file} label {name} {version}")), act("d", "delete the label", W::Do("ver {file} label {.name} --delete")), act("c", "clean up", W::With("Removes versions that nothing reaches", &[("days", "Older than days", "30"), ("deep", "Also those that others are laid over", "[ ]")], "ver {file} clean --days {days} [--deep{?deep}]")),
    act("x", "delete rows for good", W::With("Rows out of EVERY version: for a person who asks for it", &[("where", "Rows where", "")], "ver {file} clean --purge [-t {table}] -w {where}")), act("l", "limits", W::With("When a version becomes complete", &[("diffs", "Diffs in a row, at most", "20"), ("percent", "A diff larger than %", "50")], "ver {file} limits --diffs {diffs} --percent {percent}")), act("v", "verify all", W::Do("ver {file} verify")), act("f", "make it complete", W::Do("ver {file} complete {.version}")), act("k", "keep for good", W::Do("ver {file} keep {.version} on")), act("b", "rebuild the list", W::Do("ver {file} rebuild")), act("p", "where its file is", W::Do("ver {file} path {.version}")),
];

// ------------------------------------------------------------------ archives
fn inside(v: &View, o: &[Option<Out>]) -> Page {
    let mut p = Page::default(); let d = v.var("dir").to_string(); let mut a = js(o, 0); trouble(&mut p, o, 0); a.sort_by_key(|x| (x.get("kind").show() != "folder", x.get("path").show()));
    for x in &mut a { let n = x.get("path").show(); let folder = x.get("kind").show() == "folder"; if let J::Obj(o) = x { o.push(("name".into(), J::Str(format!("{}{}", n.rsplit('/').next().unwrap_or(&n), if folder { "/" } else { "" })))) } } p.facts = plural(a.len() as i64, "name"); if !d.is_empty() { p.left.push(l(&format!("{d}/"), C::Table)) }
    p.left.push(B::T(table("", &a, &["Name|name|", "Size|size|n", "Changed|changed|s", "Mode|mode|d", "Leads to|target|d"], &read(o, 0, "Empty.")))); p
}
fn inside_detail(v: &View, j: &J) -> Option<Vec<String>> { if j.get("kind").show() == "file" && j.get("size").int() <= 1 << 20 { Some(words(&["archive", v.var("file"), "cat", &j.get("path").show()])) } else { None } }
fn inside_right(_: &View, j: &J, o: &Out) -> Vec<B> { let mut r = vec![B::H(j.get("path").show())]; if j.get("size").int() > 1 << 20 { r.push(l("Large: Enter shows its beginning.", C::Dim)) } if o.code > 1 { r.extend(o.err.lines().map(|t| l(t, C::Warn))) } else { r.extend(content(&o.out, 400)) } r }
const INSIDE: &[Act] = &[
    act("Enter", "look into it", W::Fn("inside")), act("Back", "one folder up", W::Fn("up")), act("u", "unpack this", W::With("Unpack", &[("into", "Into the folder", "out"), ("force", "Replace files that are there", "[ ]"), ("flat", "Without the folders above", "[ ]"), ("restore", "Owners and attributes too", "[ ]")], "archive {file} unpack {into} {.path} [--force{?force}] [--flat{?flat}] [--restore{?restore}]")), act("U", "unpack all", W::With("Unpack all", &[("into", "Into the folder", "out"), ("force", "Replace files that are there", "[ ]"), ("restore", "Owners and attributes too", "[ ]")], "archive {file} unpack {into} [--force{?force}] [--restore{?restore}]")),
    act("a", "add or replace", W::With("Add or replace", &[("from", "File or folder", ""), ("to", "Path in the archive", "")], "archive {file} put {from} [{to}]")), act("m", "move", W::With("Another path", &[("to", "New path", "{.path}")], "archive {file} mv {.path} {to}")), act("x", "delete", W::Do("archive {file} rm {.path}")),
];
fn hunt(v: &View, o: &[Option<Out>]) -> Page {
    let mut p = Page::default(); let (n, t) = (v.var("names"), v.var("text")); if n.is_empty() && t.is_empty() { p.left.push(l("f searches for names, or for a text in all files.", C::Mid)); p.left.push(l("* stays in one folder, ** does not: **/*.md", C::Dim)); return p }
    if !t.is_empty() { let a = js(o, 0); p.facts = plural(a.len() as i64, "place"); if out(o, 0).code > 1 { trouble(&mut p, o, 0) } p.left.push(B::T(table(&format!("Text: {t}"), &a, &["File|path|t", "Line|line|n", "Text|text|x"], &read(o, 0, "Nothing found.")))) }
    if !n.is_empty() { if out(o, 1).code > 1 { trouble(&mut p, o, 1) } p.left.push(B::T(table(&format!("Names: {n}"), &js(o, 1), &["File|path|t", "Size|size|n", "Changed|changed|s"], &read(o, 1, "Nothing found.")))) } p
}
const HUNT: &[Act] = &[act("f", "search", W::Fn("hunt")), act("Enter", "look into it", W::Fn("inside")), act("u", "unpack this file", W::With("Unpack", &[("into", "Into the folder", "out")], "archive {file} unpack {into} {.path}"))];
fn packing(_: &View, o: &[Option<Out>]) -> Page { let mut p = Page::default(); trouble(&mut p, o, 0); p.left.push(B::T(table("About this archive", &js(o, 0), &["What|what|", "Value|value|n"], &read(o, 0, "")))); p.left.push(gap()); p.left.push(l("Packing proves itself: the new file appears only after everything was unpacked again and compared.", C::Dim)); p }
const PACKING: &[Act] = &[act("t", "test", W::Do("archive {file} test")), act("c", "clean: dead bytes go", W::Do("archive {file} clean")), act("r", "repack", W::With("Pack anew; nobody else may have it open", &[("to", "New file, or empty: in place", ""), ("lepton", "JPEG a fifth smaller, slower to unpack", "[ ]"), ("sha", "A SHA-256 for every file", "[ ]")], "archive {file} repack [{to}] [--lepton{?lepton}] [--sha256{?sha}]")), act("p", "pack another folder", W::Fn("pack"))];

// ------------------------------------------------------------------ file systems
fn files(v: &View, o: &[Option<Out>]) -> Page {
    let mut p = Page::default(); let d = v.var("dir").to_string(); let mut a = js(o, 0); trouble(&mut p, o, 0); a.sort_by_key(|x| (x.get("kind").show() != "folder", x.get("name").show())); p.facts = plural(a.len() as i64, "name");
    let who = |n: i64| js(o, 1).iter().find(|u| u.get("number").int() == n).map(|u| u.get("name").show()).unwrap_or(n.to_string());
    for x in &mut a { let n = x.get("name").show(); let t = x.get("target").show(); let folder = x.get("kind").show() == "folder"; let own = who(x.get("owner").int()); if let J::Obj(o) = x { o.push(("path".into(), J::Str(join(&d, &n)))); o.push(("shown".into(), J::Str(format!("{n}{}{}", if folder { "/" } else { "" }, if t.is_empty() { String::new() } else { format!(" → {t}") })))); o.push(("by".into(), J::Str(own))) } }
    p.left.push(B::L(vec![s(&d, C::Table), s(if v.var("as").is_empty() { String::new() } else { format!("   as {}", v.var("as")) }, C::Warn)])); p.left.push(B::T(table("", &a, &["Name|shown|", "Size|size|n", "Changed|changed|s", "Mode|mode|d", "Owner|by|", "Versions|versions|y"], &read(o, 0, "Empty.")))); p
}
fn file_right(_: &View, j: &J, _: &Out) -> Vec<B> { let mut r = vec![B::H(j.get("name").show())]; r.extend(facts(&[("kind", s(j.get("kind").show(), C::Table)), ("names", s(j.get("names").show(), C::Number)), ("owner", s(j.get("by").show(), C::Mid)), ("notes", s(if j.get("attributes").yes() { "some" } else { "none" }, C::Mid))])); r.push(gap()); r.push(l("You may", C::Mid)); let m = j.get("you may").show(); if m.is_empty() { r.push(l("nothing", C::Bad)) } let w: Vec<&str> = m.split(',').collect(); for x in w.chunks(3) { r.push(l(&x.join(" "), C::Ink)) } r.push(gap()); r.push(l("Why? In the tab Rights.", C::Dim)); r }
const FILES: &[Act] = &[
    act("Enter", "open, or look into it", W::Fn("inside")), act("Back", "one folder up", W::Fn("up")), act("p", "put in", W::With("Put a file, or a folder with all in it", &[("from", "From", ""), ("to", "To", "{dir}")], "fs {file} put {from} {to}")), act("g", "get out", W::With("Get it out", &[("to", "Into", "{.name}"), ("force", "Replace a file that is there", "[ ]")], "fs {file} get {.path} {to} [--force{?force}]")), act("n", "new folder", W::With("A new folder", &[("name", "Path", "{dir}")], "fs {file} mkdir {name}")),
    act("r", "rename, move", W::With("Another path", &[("to", "New path", "{.path}")], "fs {file} mv {.path} {to}")), act("l", "another name for it", W::With("A second name, or a link", &[("to", "New name", "{.path}"), ("sym", "A link by name", "[ ]")], "fs {file} ln {.path} {to} [--symbolic{?sym}]")), act("t", "notes", W::With("A note of the file", &[("name", "Name", "user.note"), ("value", "Text", "")], "fs {file} attr {.path} {name} {value}")), act("x", "delete", W::Fn("delete")), act("=", "see it as somebody", W::Fn("as")),
];
fn rights(v: &View, o: &[Option<Out>]) -> Page {
    let mut p = Page::default(); let path = v.var("path"); let who = v.var("who"); if path.is_empty() { p.left.push(l("Choose a file in the tab Files first.", C::Mid)); return p } p.facts = if who.is_empty() { path.into() } else { format!("{path} · {who}") };
    if who.is_empty() { p.left.push(l("w asks for a user: why may they, or why not?", C::Mid)) } else {
        let a = js(o, 0); let a = a.first().cloned().unwrap_or(J::Null); trouble(&mut p, o, 0); let in_ = |k: &str, r: &str| { let t = a.get(k).show(); t == "all" || t.split(',').any(|x| x == r) };
        let rows = ["read", "write", "append", "delete", "execute", "export", "write-acl", "audit", "read-meta", "write-meta", "lock", "rename", "discover", "delegate", "read-acl", "own"].iter().map(|r| { let (m, g, li, d, so) = (in_("class", r), in_("grant", r), in_("limit", r), in_("deny", r), in_("right", r)); let y = |b: bool| if b { s("✓", C::Good) } else { s("·", C::Dim) }; Row { cells: vec![s(*r, C::Ink), y(m), y(g), y(li), if d { s("✗", C::Bad) } else { s("·", C::Dim) }, if so { s("yes", C::Good) } else { s("no", C::Bad) }, s(if d { "a rule forbids it" } else if so && m { "by the mode" } else if so { "by a rule" } else if (m || g) && !li { "over the limit" } else { "nobody gave it" }, C::Mid)], data: J::Null } }).collect();
        p.left.push(B::L(vec![s("Why may ", C::Dim), s(who, C::Table), s(" do this with ", C::Dim), s(path, C::Table), s("?", C::Dim)])); p.left.push(B::T(Tbl { heads: ["Right", "Mode", "Rule", "Limit", "Deny", "So", "Because"].map(|x| (x.to_string(), false)).into(), rows, title: String::new(), none: String::new() })); p.left.push(l("So = (mode or rule) and limit, and no deny. A deny always wins.", C::Dim))
    }
    p.left.push(B::T(table(&format!("Rules on {path}"), &js(o, 1), &["No|number|n", "Who|who|n", "Effect|effect|", "Rights|rights|x", "Where|where|", "By|by|n"], &read(o, 1, "none; those of the folders above count too")))); p
}
const RIGHTS: &[Act] = &[
    act("w", "for whom", W::Fn("who")), act("n", "new rule", W::With("A new rule", &[("who", "Who", "{who}"), ("effect", "Effect", "grant|deny|limit"), ("rights", "Rights", "read,write"), ("below", "Where", "both|this|below")], "fs {file} rule {path} {who} {effect} {rights} --below {below}")), act("x", "remove the rule", W::Do("fs {file} rule-rm {path} {.number}")), act("o", "owner", W::With("Another owner", &[("own", "USER:GROUP", "")], "fs {file} chown {own} {path}")), act("m", "mode", W::With("Mode: 640, or 8:3F3131, or 16:FFFF11311131", &[("mode", "Mode", "640")], "fs {file} chmod {mode} {path}")),
];
fn people(_: &View, o: &[Option<Out>]) -> Page { let mut p = Page::default(); let (a, t) = (js(o, 0), js(o, 1)); p.facts = format!("{} names · {}", a.len(), plural(t.len() as i64, "tenant")); trouble(&mut p, o, 0); p.left.push(B::T(table("", &a, &["No|number|n", "Name|name|", "Kind|kind|t", "Tenant|tenant|", "Suspended|suspended|y"], &read(o, 0, "")))); p.left.push(B::T(table("Tenants: each sees only its own folder and people", &t, &["No|number|n", "Name|name|", "Stored|bytes|b", "At most|at most|b", "Files|entries|n", "At most|entries at most|n", "Suspended|suspended|y"], &read(o, 1, "none")))); p }
const PEOPLE: &[Act] = &[
    act("n", "new user, group, role", W::With("New", &[("name", "Name", ""), ("kind", "Kind", "user|group|role"), ("tenant", "Tenant", "")], "fs {file} user-add {name} --kind {kind} [--tenant {tenant}]")), act("m", "member of", W::With("Member of a group", &[("group", "Group", ""), ("away", "Take it away", "[ ]")], "fs {file} member {.name} {group} [--delete{?away}]")), act("s", "suspend", W::Do("fs {file} user-add {.name} --suspend")), act("r", "resume", W::Do("fs {file} user-add {.name} --resume")), act("t", "new tenant, limits", W::With("A tenant", &[("name", "Name", "{.name}"), ("bytes", "Bytes at most", "10G"), ("entries", "Files at most", "")], "fs {file} tenant {name} [--bytes {bytes}] [--entries {entries}]")), act("=", "see all as this user", W::Fn("as")),
];
fn older(v: &View, o: &[Option<Out>]) -> Page { let mut p = Page::default(); let path = v.var("path"); if path.is_empty() { p.left.push(l("Choose a file in the tab Files first.", C::Mid)); return p } let a = js(o, 0); p.facts = format!("{path} · {}", plural(a.len() as i64, "version")); if out(o, 0).code > 1 { trouble(&mut p, o, 0) } p.left.push(l(path, C::Table)); p.left.push(B::T(table("", &a, &["No|number|n", "Size|size|n", "Changed|changed|s", "Replaced|replaced|s", "By|by|n"], &read(o, 0, "No older versions of it.")))); p.left.push(gap()); p.left.push(l("Restoring makes a version of what is there now, so it can be undone.", C::Dim)); p }
const OLDER: &[Act] = &[
    act("Enter", "look", W::Do("fs {file} old {path} {.number}")), act("r", "restore", W::Do("fs {file} restore {path} {.number}")), act("g", "get it out", W::With("An older version as a file", &[("to", "New file", "")], "fs {file} old {path} {.number} -o {to}")), act("x", "forget", W::Do("fs {file} forget {path} {.number}")), act("s", "save one now", W::Do("fs {file} save {path}")), act("k", "how many are kept", W::With("Versions kept by themselves", &[("n", "The last", "20"), ("gap", "At most one in seconds", "60")], "fs {file} keep {n} --gap {gap}")),
];
fn mounted(_: &View, o: &[Option<Out>]) -> Page { let mut p = Page::default(); let t = out(o, 0); let a = js(o, 0); p.facts = format!("{} mounted", a.len()); p.left.push(B::T(generic("", &a, &read(o, 0, "Nothing is mounted.")))); if t.code > 1 { trouble(&mut p, o, 0) } p.left.push(gap()); for t in ["Linux: needs FUSE (fusermount3). Windows: the feature \"Projected File System\", once. macOS: its own NFS client.", "A mounted folder is a job here: it ends with the job, or with unmount."] { p.left.push(l(t, C::Dim)) } p }
const MOUNTED: &[Act] = &[act("m", "mount", W::With("As a normal folder or drive", &[("to", "Folder, must be empty", ""), ("user", "As the user", ""), ("ro", "Read only", "[ ]"), ("sync", "Every write on the disk at once: safe, slow", "[ ]"), ("noexec", "No programs from it", "[x]")], "mount {file} {to} [--user {user}] [--read-only{?ro}] [--sync{?sync}] [--no-exec{?noexec}]")), act("u", "unmount", W::With("Unmount", &[("dir", "Folder", "{.folder}")], "unmount {dir}"))];
fn upkeep(_: &View, o: &[Option<Out>]) -> Page { let mut p = Page::default(); let a = js(o, 0); trouble(&mut p, o, 0); let x = a.first().cloned().unwrap_or(J::Null); p.facts = if out(o, 0).code == 0 && there(o, 0) { "checked just now: good".into() } else { String::new() }; p.left.push(B::T(Tbl { title: "Every file unpacked and compared".into(), heads: vec![("What".into(), false), ("Now".into(), true)], rows: x.obj().iter().map(|(k, v)| Row { cells: vec![s(k, C::Mid), cell(v, "n")], data: J::Null }).collect(), none: read(o, 0, "") })); p.left.push(gap()); for (k, t) in [("alike", "what is the same in similar files is kept once"), ("join", "many small blobs become few: faster reading"), ("clean", "room that nobody needs is given back"), ("data files", "large contents in files beside this one")] { p.left.push(B::L(vec![s(format!("{k:<12}"), C::Command), s(t, C::Mid)])) } p }
const UPKEEP: &[Act] = &[act("c", "check again", W::Do("fs {file} check")), act("a", "alike", W::Do("fs {file} alike")), act("j", "join", W::Do("fs {file} join")), act("l", "clean", W::Do("fs {file} clean")), act("d", "data files", W::With("Further bytes go into files of this size", &[("size", "Size", "4G")], "fs {file} data-files {size}")), act("w", "what is logged", W::With("The audit trail; its file is named by VCOL_AUDIT", &[("what", "What", "read,change|change|read,change,must|off")], "fs {file} log {what}")), act("v", "verify a log", W::With("Is a trail whole and unchanged?", &[("log", "File", ""), ("key", "Public key", "")], "audit {log} [--key {key}]"))];

// ------------------------------------------------------------------ datasets and partitions
fn parts(v: &View, o: &[Option<Out>]) -> Page {
    let mut p = Page::default(); let a = js(o, 0); trouble(&mut p, o, 0); let st = out(o, 0).err.lines().next().unwrap_or("").to_string(); p.facts = format!("{} · {st}", plural(a.iter().map(|x| x.get("rows").int()).sum(), "row")); if !v.var("state").is_empty() { p.left.push(l(&format!("as it was in state {}", v.var("state")), C::Warn)) }
    p.left.push(B::T(table("", &a, &["File|file|t", "Rows|rows|n", "Bytes|bytes|b", "SHA-256|sha256|d"], &read(o, 0, "No files yet: a adds some.")))); let names: Vec<String> = a.iter().map(|x| x.get("file").show()).collect(); let old: Vec<J> = std::fs::read_dir(&v.path).map(|d| d.flatten().map(|e| e.file_name().to_string_lossy().into_owned()).filter(|n| n.ends_with(".vcol") && !names.contains(n)).map(|n| J::Obj(vec![("file".into(), J::Str(n))])).collect()).unwrap_or_default();
    if there(o, 0) && v.var("state").is_empty() { p.left.push(B::T(table("In the folder, but not in the table", &old, &["File|file|"], "none"))) } p.left.push(gap()); p.left.push(l("Readers go on with the state that they have. Replaced files stay until you delete them.", C::Dim)); p
}
const PARTS: &[Act] = &[act("a", "add files", W::With("Files are named from the folder on", &[("files", "Files", "{.file}"), ("id", "Delivery, counts only once", ""), ("digest", "With a SHA-256", "[ ]")], "dataset {file} add {w:files} [--id {id}] [--digest{?digest}]")), act("x", "take away", W::Do("dataset {file} remove {.file}")), act("c", "join small files", W::With("Join small files", &[("size", "Up to", "256M")], "dataset {file} compact --size {size}")), act("v", "delete what was replaced", W::With("Files that no kept state needs", &[("states", "Keep the newest states", "1"), ("older", "Replaced hours ago", "24")], "dataset {file} vacuum --states {states} --older {older}")), act("n", "back to now", W::Fn("now"))];
fn set(v: &View, o: &[Option<Out>]) -> Page {
    let mut p = Page::default(); trouble(&mut p, o, 0); let x = js(o, 0).first().cloned().unwrap_or(J::Null); let name = v.var("table"); let t = x.get("tables").arr().iter().find(|t| t.get("name").show() == name).or(x.get("tables").arr().first()).cloned().unwrap_or(J::Null); let f = x.get("files").arr();
    p.facts = format!("{} · {} · state {}", plural(t.get("rows").int(), "row"), plural(f.len() as i64, "file"), x.get("state").text()); let rows: Vec<J> = t.get("files").arr().iter().map(|r| { let n = r.get("file"); let y = f.iter().find(|y| y.get("file") == n).cloned().unwrap_or(J::Null); let a = r.get("first_id").int(); J::Obj(vec![("file".into(), n.clone()), ("name".into(), y.get("name").clone()), ("bytes".into(), y.get("bytes").clone()), ("rows".into(), r.get("rows").clone()), ("first".into(), r.get("first_id").clone()), ("last".into(), J::Num((a + r.get("rows").int() - 1).max(a).to_string())), ("state".into(), y.get("state").clone())]) }).collect();
    p.left.push(B::L(vec![s(t.get("name").show(), C::Table), s(format!("   cut by {}", t.get("split").show()), C::Dim)])); p.left.push(B::T(table("", &rows, &["File|file|n", "Name|name|t", "Rows|rows|n", "First id|first|n", "Last id|last|n", "Bytes|bytes|b", "State|state|"], &read(o, 0, "No files.")))); for w in x.get("warnings").arr() { p.left.push(l(&w.show(), C::Warn)) }
    p.left.push(gap()); p.left.extend(facts(&[("a new file begins", s(match (x.get("limit_rows").int(), x.get("limit_bytes").int()) { (0, 0) => "when it is told to".into(), (r, 0) => format!("after {} rows", many(r)), (0, b) => format!("after {}", size(b)), (r, b) => format!("after {} rows or {}", many(r), size(b)) }, C::Mid)), ("the lookup mends itself", s(format!("error correction {} %", x.get("ecc").text()), C::Mid))])); p
}
const SET: &[Act] = &[
    act("a", "a new table", W::Form("partitions", "add {file}")), act("p", "pack files into the set", W::With("All tables of these files into one file of the set", &[("files", "Files", "")], "partitions pack {file} {w:files}")), act("i", "append rows", W::With("Rows from a file", &[("from", "File", "")], "partitions append {file} {table} {from}")), act("u", "update rows", W::With("New values by id, from a file", &[("from", "File", ""), ("start", "From the id on", "0")], "partitions update {file} {table} {from} --start {start}")),
    act("l", "limits", W::With("When an append begins a new file", &[("rows", "Rows", "1M"), ("bytes", "Bytes", "")], "partitions limits {file} [--limit-rows {rows}] [--limit-bytes {bytes}]")), act("c", "clean", W::Do("partitions clean {file}")), act("o", "rotate this file", W::Do("partitions rotate {file} {table} --file {.file}")), act("b", "rebuild the lookup", W::Do("partitions rebuild {file}")), act("e", "export as one file", W::With("The table as one file", &[("to", "New file", "")], "partitions export {file} {table} {to}")),
];
fn found(v: &View, o: &[Option<Out>]) -> Page { let mut p = Page::default(); if v.var("ids").is_empty() { p.left.push(l("w asks for ids: which files have these rows?", C::Mid)); return p } trouble(&mut p, o, 0); p.left.push(B::T(table(&format!("ids {}", v.var("ids")), &js(o, 0), &["Id|id|n", "Column|column|", "File|file|n", "Row in it|row|n"], &read(o, 0, "They are nowhere.")))); p }
const FOUND: &[Act] = &[act("w", "other ids", W::Fn("ids")), act("x", "delete these rows", W::Do("partitions delete {file} {table} --ids {ids}"))];

// ------------------------------------------------------------------ safety, and what belongs to no file
fn whole(v: &View, o: &[Option<Out>]) -> Page {
    let mut p = Page::default(); let ok = out(o, 0); let a = js(o, 1); let m = a.first().cloned().unwrap_or(J::Null); let st = js(o, 2); let st = st.first().cloned().unwrap_or(J::Null); let good = ok.code == 0; p.facts = v.path.clone();
    p.left.push(B::H("Is it whole?".into())); p.left.push(if !there(o, 0) { l("reading ..", C::Dim) } else if good { l("✓ every byte is as it was written", C::Good) } else { l("✗ something is damaged, or it is closed", C::Bad) }); if !good && there(o, 0) { for t in ok.out.lines().chain(ok.err.lines()).take(12) { p.left.push(l(&format!("  {}", t.replace('\t', "  ")), C::Warn)) } p.left.push(l("Without a yes nothing in a damaged file is changed. f mends it, with a copy before.", C::Mid)) }
    p.left.push(gap()); p.left.push(B::H("What may be done with it".into())); let have = m.get("permissions").show(); let mut line = vec![]; for (c, n) in [('r', "read"), ('w', "write"), ('a', "append"), ('u', "update"), ('d', "delete"), ('c', "create"), ('v', "versions"), ('p', "parts")] { line.push(s(if have.contains(c) { "[x] " } else { "[ ] " }, C::Ink)); line.push(s(format!("{n}  "), if have.contains(c) { C::Mid } else { C::Dim })) } if !have.is_empty() { p.left.push(B::L(line)) } p.left.push(l("Keeps programs from mistakes, not people: against people, seal it.", C::Dim)); p.left.push(gap());
    p.left.extend(facts(&[("error correction", s(if st.get("fec_bytes").int() > 0 { size(st.get("fec_bytes").int()) } else if st.get("fec_bytes").null() { String::new() } else { "none; p adds it".into() }, C::Mid)), ("SHA-256", s(out(o, 3).out.split_whitespace().next().unwrap_or(""), C::Number))])); p
}
const WHOLE: &[Act] = &[
    act("v", "verify again", W::Do("verify {file}")), act("f", "mend it", W::With("Mend, with a copy before", &[("copy", "Copy", "{file}.before")], "repair {file} --fix --backup {copy}")), act("p", "add correction data", W::With("Correction data", &[("n", "Percent", "10")], "repair {file} --protect {n}")), act("r", "rescue unfinished writes", W::Do("repair {file} --rescue")), act("a", "allow", W::With("Allow these too", &[("l", "Letters of rwacduvp", "")], "perms {file} --allow {l}")), act("d", "forbid", W::With("Not these any more", &[("l", "Letters of rwacduvp", "d")], "perms {file} --deny {l}")), act("t", "a ready set", W::With("Exactly these", &[("set", "Which", "all|readonly|append-only|no-delete|inbox|locked")], "perms {file} --set {set}")),
    act("s", "sign", W::Form("sign", "{file}")), act("c", "is the signature or seal right?", W::Form("check", "{file}")), act("h", "history on", W::Do("history {file} on")),
];
fn sealing(_: &View, _: &[Option<Out>]) -> Page { let mut p = Page::default(); p.left.push(B::H("What do you want?".into())); for (k, t, c) in [("s", "Everybody can read it, every change is found", "seal"), ("h", "Only certain people can read it: a new, encrypted file", "seal --hide"), ("n", "Names and statistics hidden, values stay", "seal --hide-structure"), ("u", "Take a seal off, or decrypt", "unseal")] { p.left.push(B::L(vec![s(format!("{k}  "), C::Ink), s(format!("{t:<56}"), C::Mid), s(c, C::Command)])) } p.left.push(gap()); for t in ["A forgotten password or a lost key: nobody can open the file any more, also not we.", "The old file stays beside the encrypted one, readable. Delete it yourself when you want that.", "A password is asked for once in a session; it is never written to a disk or into the list of commands."] { p.left.push(l(t, C::Dim)) } p }
const SEALING: &[Act] = &[act("s", "seal", W::Fn("seal")), act("h", "encrypt", W::Fn("hide")), act("n", "hide names", W::Form("seal", "{file} --hide-structure")), act("u", "unseal, decrypt", W::Form("unseal", "{file}"))];
fn keyring(v: &View, _: &[Option<Out>]) -> Page { let mut p = Page::default(); let d = parent(&v.path); let d = if d.is_empty() { ".".into() } else { d }; let mut a: Vec<String> = std::fs::read_dir(&d).map(|x| x.flatten().map(|e| e.file_name().to_string_lossy().into_owned()).filter(|n| n.ends_with(".key") || n.ends_with(".pub") || n.ends_with(".secret")).collect()).unwrap_or_default(); a.sort(); let r: Vec<J> = a.iter().map(|n| J::Obj(vec![("name".into(), J::Str(n.clone())), ("what".into(), J::Str(if n.ends_with(".pub") { "for everybody" } else { "stays with you" }.into()))])).collect(); p.left.push(B::T(table("Keys in this folder", &r, &["File|name|t", "What|what|"], "none"))); p }
const KEYRING: &[Act] = &[act("n", "a new pair", W::With("NAME.key stays with you, NAME.pub is for everybody", &[("name", "Name", "me"), ("pq", "For sealing (ML-DSA, ML-KEM)", "[x]")], "keygen {name} [--pq{?pq}]")), act("s", "a secret", W::With("A secret for the older way", &[("name", "Name", "s")], "keygen {name} --secret"))];
fn remote(v: &View, o: &[Option<Out>]) -> Page { let mut p = Page::default(); if v.var("host").is_empty() { p.left.push(l("c connects to a server: its address, your key, and its public key.", C::Mid)); p.left.push(l("Both sides have keys: vcol keygen NAME --pq", C::Dim)); return p } trouble(&mut p, o, 0); p.facts = format!("{} · encrypted", v.var("host")); p.left.push(B::T(generic(&format!("Files on {}", v.var("host")), &js(o, 0), &read(o, 0, "Nothing there that you may see.")))); p }
const REMOTE: &[Act] = &[
    act("c", "connect", W::Fn("host")), act("g", "get", W::With("The file comes here, as a job", &[("path", "File there", "{.path}"), ("to", "Here", "")], "net get {host} {path} --key {key} --server {server} [-o {to}]")), act("p", "send one", W::With("Send a file", &[("path", "File", "")], "net put {host} {path} --key {key} --server {server}")), act("s", "SQL there", W::With("Runs on the other computer", &[("path", "File there", "{.path}"), ("sql", "SQL", "")], "net sql {host} {path} {sql} --key {key} --server {server}")), act("f", "follow as a live copy", W::With("A live copy, as a job", &[("path", "File there", "{.path}"), ("to", "Here", ""), ("node", "Its name", "two")], "net follow {host} {path} {to} {node} --key {key} --server {server}")), act("i", "answer time", W::Do("net ping {host} --key {key} --server {server}")),
];
fn serving(_: &View, _: &[Option<Out>]) -> Page { let mut p = Page::default(); for t in ["s  lets other computers in: a folder, your key, and a list of who may do what.", "b  shows files in the browser of this computer; nobody else can reach that."] { p.left.push(l(t, C::Mid)) } p.left.push(gap()); p.left.push(l("The protocol is our own and was not examined by others yet: keep it behind a VPN or a firewall.", C::Warn)); p.left.push(l("Each is a job: it runs until you stop it, or end this program.", C::Dim)); p }
const SERVING: &[Act] = &[act("s", "serve a folder", W::With("Lets other computers in", &[("dir", "Folder", ""), ("key", "Your key", ""), ("clients", "List of who may do what", ""), ("listen", "Address", "127.0.0.1:8266")], "net serve {dir} --key {key} --clients {clients} --listen {listen}")), act("b", "in the browser", W::With("In the browser of this computer", &[("dir", "Folder or file", ".")], "app {dir} --browser"))];
fn nothing(_: &View, _: &[Option<Out>]) -> Page { Page::default() }
const JOBS: &[Act] = &[act("Enter", "what it says", W::Fn("job")), act("x", "stop it", W::Fn("stop")), act("w", "how many tasks fit now", W::Do("work --state")), act("m", "tasks from a file", W::Form("work", ""))];
fn addons(_: &View, o: &[Option<Out>]) -> Page { let mut p = Page::default(); let a = js(o, 0); p.facts = format!("{} there · Vcol ships none", a.len()); p.left.push(B::T(table("", &a, &["Name|name|t", "Version|version|", "State|state|", "For|utilities|", "Conditions|conditions|", "Locks|locks|"], &read(o, 0, "There is no add-on.")))); if out(o, 0).code > 1 { trouble(&mut p, o, 0) } p.left.push(gap()); for t in ["An add-on is a program of yours: it runs apart, without network and without your files. A file can never name or start one.", "Whether you may use a decoder is between you and those who made it or have patents on it."] { p.left.push(l(t, C::Dim)) } p }
const ADDONS: &[Act] = &[act("a", "add one", W::Form("addon", "add")), act("t", "test", W::Do("addon test {.name}")), act("e", "conditions", W::With("Other conditions, instead of those before", &[("set", "Conditions", "")], "addon set {.name} {set}")), act("o", "on", W::Do("addon on {.name}")), act("f", "off", W::Do("addon off {.name}")), act("x", "remove", W::Do("addon remove {.name}")), act("m", "what a command becomes", W::Do("addon table {.name}"))];
/// Every column that the answer has
pub fn generic(title: &str, a: &[J], none: &str) -> Tbl {
    let mut names: Vec<String> = vec![]; for x in a.iter().take(200) { for (k, _) in x.obj() { if !names.contains(k) && names.len() < 200 { names.push(k.clone()) } } }
    if names.is_empty() && !a.is_empty() { return Tbl { title: title.into(), heads: vec![("value".into(), false)], rows: a.iter().map(|x| Row { cells: vec![value(x)], data: x.clone() }).collect(), none: none.into() } }
    let num: Vec<bool> = names.iter().map(|n| a.iter().take(200).map(|x| x.get(n)).filter(|v| !v.null()).all(|v| matches!(v, J::Num(_)))).collect();
    Tbl { title: title.into(), heads: names.iter().cloned().zip(num).collect(), rows: a.iter().map(|x| Row { cells: names.iter().map(|n| value(x.get(n))).collect(), data: x.clone() }).collect(), none: none.into() }
}
pub fn value(v: &J) -> Span { match v { J::Null => s("null", C::Dim), J::Num(n) => s(n, C::Number), J::Bool(b) => s(b.to_string(), C::Program), x => s(x.show().chars().take(4000).collect::<String>(), C::Text) } }

const fn page(name: &'static str, loads: &'static [&'static str], fill: fn(&View, &[Option<Out>]) -> Page, acts: &'static [Act], detail: Option<Detail>) -> Tab { Tab { name, look: Look::Page, loads, fill, acts, detail } }
const ROWS: Tab = Tab { name: "Rows", look: Look::Rows, loads: &[], fill: nothing, acts: crate::rows::ACTS, detail: None };
const ONLY_ROWS: Tab = Tab { name: "Rows", look: Look::Rows, loads: &[], fill: nothing, acts: crate::rows::LOOKS, detail: None };
const QUERY: Tab = Tab { name: "Query", look: Look::Query, loads: &[], fill: nothing, acts: &[], detail: None };
fn none(_: &View, _: &J) -> Option<Vec<String>> { None }
const COLUMN_LOADS: &[&str] = &["stat {at} {T} --deep --json", "schema {at} {T} --personal --json", "rules {file} {T}", "note {file} {T}"];
static FOLDER_TABS: [Tab; 7] = { const F: Option<Detail> = Some((folder_detail, folder_right)); const L: &[&str] = &["ls {file} --json", "config list {file} --json"]; [page("All", L, folder, FOLDER, F), page("Tables", L, folder, FOLDER, F), page("Databases", L, folder, FOLDER, F), page("Datasets", L, folder, FOLDER, F), page("Versions", L, folder, FOLDER, F), page("Archives", L, folder, FOLDER, F), page("File Sys", L, folder, FOLDER, F)] };
static DB: [Tab; 9] = [ROWS, page("Columns", COLUMN_LOADS, columns, COLUMNS_DB, None), QUERY, page("Programs", &["programs {file} --text --json", "programs {file} --changes --json", "text {programs} --state --json"], programs, PROGRAMS, Some((none, program_right))), page("Users", &["sql {file} --read-only \"SHOW USERS\" --json", "sql {file} --read-only \"SHOW GRANTS\" --json", "sql {file} --read-only \"SHOW RIGHTS\" --json"], users, USERS, None), page("Copies", &["replica {file} status", "stat {file} --json"], copies, COPIES, None), page("Care", &["ls {file} --json", "du {file} --json", "db {file} --json"], care, CARE_DB, None), page("Versions", &["log {file} {T} --json", "scope {file} {T}"], kept, KEPT, None), page("History", HISTORY_LOADS, history, HISTORY, None)];
const HISTORY_LOADS: &[&str] = &["history {file} --json --limit 500 [--who {who}] [--kind {kind}] [--from {from}] [--to {to}]", "history {file} state --json"];
static TABLE: [Tab; 6] = [ROWS, page("Columns", COLUMN_LOADS, columns, COLUMNS, None), QUERY, page("Care", &["wc {file} --json", "du {file} --json"], care, CARE_TABLE, None), page("Versions", &["log {file} {T} --json", "scope {file} {T}"], kept, KEPT, None), page("History", HISTORY_LOADS, history, HISTORY, None)];
static VER: [Tab; 5] = [page("Versions", &["ver {file} log {branch} --json", "ver {file} log {branch} --graph"], versions, VERSIONS, Some((version_detail, version_right))), page("Changes", &["ver {file} status {branch} --json", "ver {file} compare {branch} --rows -n 200 --json", "ver {file} stash list --json"], work, WORK, None), page("Compare", &["ver {file} compare {a} {b} --rows -n 2000 --json"], compared, COMPARE, None), page("Merge", &["ver {file} conflicts {branch} --json"], merge, MERGE, None), page("Labels", &["ver {file} log {branch} --all --json", "ver {file} label --json", "ver {file} clean --dry-run --json"], room, ROOM, None)];
static ARCHIVE: [Tab; 3] = [page("Contents", &["archive {file} list [{dir}] --depth 1 --json"], inside, INSIDE, Some((inside_detail, inside_right))), page("Search", &["[archive {file} grep {text} -i -m 5000 --json]", "[archive {file} find {names} --json]"], hunt, HUNT, None), page("Pack", &["archive {file} info --json"], packing, PACKING, None)];
static FS: [Tab; 6] = [page("Files", &["fs {file} ls {dir} --json [--user {as}]", "fs {file} users --json"], files, FILES, Some((none, file_right))), page("Rights", &["[fs {file} why {path} {who} --json]", "[fs {file} rules {path} --json]"], rights, RIGHTS, None), page("People", &["fs {file} users --json", "fs {file} tenants --json"], people, PEOPLE, None), page("Versions", &["[fs {file} versions {path} --json]"], older, OLDER, None), page("Mount", &["mounts --json"], mounted, MOUNTED, None), page("Care", &["fs {file} check --json"], upkeep, UPKEEP, None)];
static DATASET: [Tab; 3] = [page("Files", &["dataset {file} list [--at {state}] --json"], parts, PARTS, None), ONLY_ROWS, page("Columns", &["[schema {one} --json]"], dataset_columns, &[], None)];
fn dataset_columns(_: &View, o: &[Option<Out>]) -> Page { let mut p = Page::default(); trouble(&mut p, o, 0); p.left.push(B::T(table("All files have the same columns", &js(o, 0), &["Column|column|", "Type|type|", "Nulls|nulls|y"], &read(o, 0, "No file yet.")))); p }
static SETS: [Tab; 3] = [page("Files", &["partitions list {file}"], set, SET, None), ONLY_ROWS, page("Find", &["[partitions where {file} {table} --ids {ids} --json]"], found, FOUND, None)];
static SAFETY: [Tab; 3] = [page("State", &["verify {file}", "perms {file} --json", "stat {file} --json", "sum {file}"], whole, WHOLE, None), page("Seal", &[], sealing, SEALING, None), page("Keys", &[], keyring, KEYRING, None)];
static NETWORK: [Tab; 2] = [page("Remote", &["[net ls {host} --key {key} --server {server} --json]"], remote, REMOTE, None), page("Serve", &[], serving, SERVING, None)];
static JOBS_TABS: [Tab; 1] = [page("Jobs", &[], nothing, JOBS, None)];
static ADDON_TABS: [Tab; 1] = [page("Add-ons", &["addon list --json"], addons, ADDONS, None)];
const HELP_KEYS: &[Act] = &[act("Enter", "do it now", W::Fn("help press")), act("v", "the whole text", W::Fn("help text"))];
const HELP_ALL: &[Act] = &[act("f", "find a word", W::Fn("help find")), act("v", "the whole text", W::Fn("help text"))];
const HELP_COMMANDS: &[Act] = &[act("Enter", "its form", W::Fn("help form")), act("f", "find a word", W::Fn("help find")), act("v", "the whole text", W::Fn("help text"))];
const SETTINGS: &[Act] = &[act("Space", "next choice", W::Fn("setting")), act("Enter", "next choice", W::Fn("setting")), act("Left", "choice before", W::Fn("settings back")), act("r", "all as in the beginning", W::Fn("defaults"))];
static KEY_TABS: [Tab; 5] = [page("Screen", &[], nothing, HELP_KEYS, Some((none, crate::bar::key_right))), page("Keys", &[], nothing, HELP_ALL, Some((none, crate::bar::key_right))), page("Commands", &[], nothing, HELP_COMMANDS, Some((crate::bar::command_detail, crate::bar::command_right))), page("How To", &[], nothing, HELP_ALL, Some((none, crate::bar::how_right))), page("Settings", &[], nothing, SETTINGS, Some((none, crate::settings::right)))];
pub const SETTINGS_TAB: usize = 4;
pub fn tabs(k: Kind) -> &'static [Tab] { match k { Kind::Folder => &FOLDER_TABS, Kind::Table => &TABLE, Kind::Db => &DB, Kind::Ver => &VER, Kind::Dataset => &DATASET, Kind::Parts => &SETS, Kind::Archive => &ARCHIVE, Kind::Fs => &FS, Kind::Safety => &SAFETY, Kind::Network => &NETWORK, Kind::Jobs => &JOBS_TABS, Kind::Addons => &ADDON_TABS, Kind::Keys => &KEY_TABS } }

// ------------------------------------------------------------------ the left side
pub fn side_title(v: &View) -> &str { match v.kind { Kind::Db => v.base(), Kind::Ver => "Branches", Kind::Dataset => "States", Kind::Parts => "Tables of the set", Kind::Archive | Kind::Fs => "Folders", Kind::Table => "Tables", _ => "" } }
pub fn side_loads(k: Kind) -> &'static [&'static str] { match k { Kind::Db => &["ls {file} --json", "programs {file} --json"], Kind::Table => &["tables {at} --json"], Kind::Ver => &["ver {file} branch --json", "ver {file} label --json", "ver {file} stash list --json"], Kind::Dataset => &["dataset {file} list --json"], Kind::Parts => &["partitions list {file}"], Kind::Archive => &["archive {file} find \"**\" --json"], Kind::Fs => &["fs {file} ls {dir} --json [--user {as}]"], _ => &[] } }
pub fn side(v: &View, o: &[Option<Out>]) -> Vec<Side> {
    let mut r = vec![]; let mut add = |deep: usize, text: String, right: String, colour: C, set: Vec<(&'static str, String)>, tab: Option<usize>| r.push(Side { deep, text, right, colour, set, tab });
    match v.kind {
        Kind::Db => {
            let t = js(o, 0); let mut dbs: Vec<String> = vec![]; for x in &t { let d = x.get("database").show(); if !dbs.contains(&d) { dbs.push(d) } } dbs.sort_by_key(|d| d != "main");
            for d in &dbs { add(0, format!("▾ {d}"), String::new(), C::Mid, vec![], None); for x in t.iter().filter(|x| &x.get("database").show() == d) { let n = x.get("table").show(); add(1, n.clone(), many(x.get("rows").int()), C::Table, vec![("db", d.clone()), ("table", n), ("form", x.get("form").show())], None) } }
            let p: Vec<J> = js(o, 1).into_iter().filter(|x| !matches!(x.get("kind").show().as_str(), "user" | "grant")).collect(); if !p.is_empty() { add(0, "▾ programs".into(), String::new(), C::Mid, vec![], None); for x in p { add(1, x.get("name").show(), x.get("kind").show(), C::Program, vec![], Some(3)) } }
        }
        Kind::Ver => {
            for x in js(o, 0) { let n = x.get("name").show(); let here = n == v.var("branch"); add(0, format!("{} {n}{}", if here { "›" } else { " " }, if x.get("protected").yes() { " (protected)" } else if x.get("closed").yes() { " (closed)" } else { "" }), x.get("newest").show(), C::Table, vec![("branch", n)], None) }
            let l = js(o, 1); if !l.is_empty() { add(0, "labels".into(), String::new(), C::Mid, vec![], None); for x in l { add(1, x.get("name").show(), x.get("version").show(), C::Variable, vec![("branch", x.get("name").show())], Some(0)) } }
            let l = js(o, 2); if !l.is_empty() { add(0, "put aside".into(), String::new(), C::Mid, vec![], None); for x in l { add(1, x.get("name").show(), x.get("branch").show(), C::Text, vec![], Some(1)) } }
        }
        Kind::Table => { let t = js(o, 0); if t.len() > 1 { for x in t { let n = x.get("name").show(); add(0, n.clone(), many(x.get("rows").int()), C::Table, vec![("table", n)], None) } } }
        Kind::Dataset => { let n = o.first().and_then(|x| x.as_ref()).and_then(|x| x.err.strip_prefix("state ").and_then(|t| t.split(',').next().and_then(|t| t.parse::<i64>().ok()))).unwrap_or(0); for i in (1..=n).rev().take(500) { let here = v.var("state") == i.to_string() || (v.var("state").is_empty() && i == n); add(0, format!("{} {i}", if here { "›" } else { " " }), if i == n { "now".into() } else { String::new() }, C::Number, vec![("state", if i == n { String::new() } else { i.to_string() })], Some(0)) } }
        Kind::Parts => for t in js(o, 0).first().map(|x| x.get("tables").arr().to_vec()).unwrap_or_default() { let n = t.get("name").show(); add(0, n.clone(), many(t.get("rows").int()), C::Table, vec![("table", n)], None); add(1, format!("cut by {}", t.get("split").show()), String::new(), C::Dim, vec![], None) },
        Kind::Archive => { add(0, format!("▾ {}", v.base()), String::new(), C::Mid, vec![("dir", String::new())], Some(0)); for x in js(o, 0).iter().filter(|x| x.get("kind").show() == "folder").take(5000) { let p = x.get("path").show(); add(1 + p.matches('/').count(), p.rsplit('/').next().unwrap_or("").to_string(), String::new(), C::Table, vec![("dir", p)], Some(0)) } }
        Kind::Fs => { let d = v.var("dir").to_string(); add(0, format!("▾ {}", v.base()), String::new(), C::Mid, vec![("dir", "/".into())], Some(0)); let mut at = String::new(); let mut n = 1; for q in d.split('/').filter(|x| !x.is_empty()) { at = format!("{at}/{q}"); add(n, format!("▾ {q}"), String::new(), C::Mid, vec![("dir", at.clone())], Some(0)); n += 1 } for x in js(o, 0).iter().filter(|x| x.get("kind").show() == "folder") { let q = x.get("name").show(); add(n, q.clone(), String::new(), C::Table, vec![("dir", join(&d, &q))], Some(0)) } }
        _ => {}
    }
    r
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn there_is_one_time() { let ms = 1_798_590_000_000i64; let (d, s) = (ms / 86_400_000, ms / 1000 % 86400); assert_eq!(d, 20817); assert_eq!(utc(&format!("2026-12-30 {:02}:{:02}:00.354", s / 3600, s / 60 % 60)), day(&time(ms))) }
    #[test]
    fn numbers() { assert_eq!(many(-1234567), "-1,234,567"); assert_eq!(size(57352), "56 KB"); assert_eq!(size(1 << 30), "1.0 GB"); assert_eq!(parent("/a/b"), "/a"); assert_eq!(parent("/a"), "/"); assert_eq!(parent("a"), "") }
    /// Every action has a key of its own, and every template can be read
    #[test]
    fn actions() { for k in [Kind::Folder, Kind::Table, Kind::Db, Kind::Ver, Kind::Dataset, Kind::Parts, Kind::Archive, Kind::Fs, Kind::Safety, Kind::Network, Kind::Jobs, Kind::Addons, Kind::Keys] { for t in tabs(k) { let mut seen = BTreeSet::new(); for a in t.acts { assert!(seen.insert(a.key), "{:?} {} {}", k, t.name, a.key); if let W::Do(c) | W::With(_, _, c) = a.what { let (w, _) = crate::gate::fill(c, &|_| Some("x".into())).unwrap(); assert!(!w.iter().any(|x| x.contains(['[', ']', '{', '}'])), "{w:?}") } } for c in t.loads { let (w, _) = crate::gate::fill(c, &|_| Some("x".into())).unwrap(); if !w.is_empty() { assert_ne!(crate::gate::effect(&w), crate::gate::Effect::Change, "{w:?}") } } } for c in side_loads(k) { let (w, _) = crate::gate::fill(c, &|_| Some("x".into())).unwrap(); assert_eq!(crate::gate::effect(&w), crate::gate::Effect::Look, "{w:?}") } } }
}
