//! The rows of a table: only the part that is looked at is read.
use crate::json::J;
use crate::run::Out;
use crate::view::{all, Act, Kind, View, W};
use std::collections::BTreeSet;
/// so many rows are read at once
pub const PART: i64 = 300;
const NUMBER: &str = "__row";
#[derive(Default)]
pub struct Rows { pub cols: Vec<String>, pub rows: Vec<(Option<i64>, Vec<J>)>, pub start: i64, pub total: Option<i64>, pub cur: i64, pub top: i64, pub col: usize, pub left: usize, pub only: String, pub sort: Vec<(String, bool)>, pub chosen: BTreeSet<i64>, pub before: String, pub wait: Option<u64>, pub count: Option<u64>, pub counted: bool, pub read: bool, pub error: String, pub name: String }
const fn a(key: &'static str, name: &'static str, what: &'static str) -> Act { Act { key, name, what: W::Fn(what) } }
pub const ACTS: &[Act] = &[a("e", "edit", "edit"), a("a", "add a row", "add"), a("i", "add from a file", "append"), a(".", "same value again", "repeat"), a("x", "delete", "drop"), a("Space", "choose rows", "mark"), a("Enter", "one value", "value"), a("f", "filter", "filter"), a("s", "sort", "sort"), a("g", "go to row", "goto"), a("y", "copy", "copy"), a("o", "export", "export"), a("m", "mark as scope", "scope"), a("w", "who changed it", "whose"), a("u", "undo", "undo"), a("B", "branches", "branches")];
/// Where rows can only be looked at: sets and datasets
pub const LOOKS: &[Act] = &[a("Enter", "one value", "value"), a("f", "filter", "filter"), a("s", "sort", "sort"), a("g", "go to row", "goto"), a("y", "copy", "copy")];
impl Rows {
    /// Everything is read anew; the place stays
    pub fn again(&mut self) { self.rows.clear(); self.read = false; self.wait = None; self.count = None; self.counted = false; self.total = None; self.error.clear(); self.chosen.clear(); }
    pub fn at(&self, i: i64) -> Option<&(Option<i64>, Vec<J>)> { if i < self.start { None } else { self.rows.get((i - self.start) as usize) } }
    pub fn here(&self) -> Option<&(Option<i64>, Vec<J>)> { self.at(self.cur) }
    pub fn known(&self) -> i64 { self.total.unwrap_or(self.start + self.rows.len() as i64) }
    /// Is the part missing that is looked at?
    pub fn wants(&self) -> Option<i64> {
        if self.wait.is_some() || !self.error.is_empty() { return None } if !self.read || (self.at(self.cur).is_none() && self.known() > 0) { Some((self.cur - PART / 3).max(0)) } else { None } }
    pub fn go(&mut self, to: i64) { let end = if self.total.is_some() || self.rows.len() < PART as usize { self.known() } else { self.known() + 1 }; self.cur = to.clamp(0, (end - 1).max(0)) }
}
/// As conditions and orders of vcol have it: quotes only where they are needed
pub fn plain_name(n: &str) -> String { if !n.is_empty() && !n.starts_with(|c: char| c.is_ascii_digit()) && n.chars().all(|c| c.is_ascii_alphanumeric() || c == '_') { n.into() } else { sql_name(n) } }
/// "300 of 5000 rows"
fn found(e: &str) -> Option<i64> { e.lines().find_map(|l| l.strip_suffix(" rows")?.split_once(" of ").and_then(|x| x.1.parse().ok())) }
fn sql_name(n: &str) -> String { format!("\"{}\"", n.replace('"', "\"\"")) }
fn t(a: &[&str]) -> Vec<String> { a.iter().map(|x| x.to_string()).collect() }
fn table(v: &View) -> Vec<String> { let mut o = vec![]; if !v.var("table").is_empty() { if !v.var("db").is_empty() { o.extend(t(&["--db", v.var("db")])) } o.extend(t(&["-t", v.var("table")])) } o }
/// The command for the rows from `start` on
pub fn command(v: &View, start: i64) -> Vec<String> {
    let r = &v.rows; let n = PART.to_string();
    match v.kind {
        Kind::Parts | Kind::Dataset => {
            let mut o = if v.kind == Kind::Parts { t(&["partitions", "read", v.var("file"), v.var("table"), "--start", &start.to_string(), "--count", &n]) } else { let mut o = t(&["dataset", v.var("file"), "read", "--skip", &start.to_string(), "--rows", &n]); if !v.var("state").is_empty() { o.extend(t(&["--at", v.var("state")])) } o };
            if !r.only.is_empty() { o.extend(t(&["-w", &r.only])) } if !r.sort.is_empty() { o.extend(["--sort".into(), r.sort.iter().map(|(c, down)| format!("{}{}", plain_name(c), if *down { " desc" } else { "" })).collect::<Vec<_>>().join(", ")]) } o.push("--json".into()); return o
        }
        _ => {}
    }
    if r.sort.is_empty() { let mut o = t(&["cat", v.var("at")]); o.extend(table(v)); o.extend(t(&["--number", "--skip", &start.to_string(), "--rows", &n, "--json"])); if !r.only.is_empty() { o.extend(t(&["-w", &r.only])) } if !r.before.is_empty() { o.extend(t(&["--at", &r.before])) } return o }
    let by: Vec<String> = r.sort.iter().map(|(c, down)| format!("{}{}", sql_name(c), if *down { " DESC" } else { "" })).collect();
    let mut o = t(&["sql", v.var("at"), "--read-only", "--json"]); if !v.var("db").is_empty() { o.extend(t(&["--db", v.var("db")])) }
    o.push(format!("SELECT * FROM (SELECT row_number() OVER () - 1 AS {NUMBER}, * FROM {}) q{} ORDER BY {} LIMIT {n} OFFSET {start}", sql_name(&r.name), if r.only.is_empty() { String::new() } else { format!(" WHERE {}", r.only) }, by.join(", "))); o
}
/// How many rows there are
pub fn count(v: &View) -> Vec<String> {
    match v.kind { Kind::Parts | Kind::Dataset => return vec![], _ => {} }
    if v.rows.only.is_empty() { if !v.rows.before.is_empty() { return vec![] } let mut o = t(&["wc", v.var("at"), "--json"]); o.extend(table(v)); return o }
    if v.rows.name.is_empty() || !v.rows.before.is_empty() { return vec![] }
    let mut o = t(&["sql", v.var("at"), "--read-only", "--json"]); if !v.var("db").is_empty() { o.extend(t(&["--db", v.var("db")])) } o.push(format!("SELECT count(*) AS rows FROM {} WHERE {}", sql_name(&v.rows.name), v.rows.only)); o
}
pub fn take(r: &mut Rows, o: &Out, start: i64) {
    r.wait = None; r.read = true; if o.stopped { r.error = "stopped; Ctrl+L reads again".into(); return } if o.code > 1 { r.error = o.err.lines().next().unwrap_or("").into(); r.rows.clear(); return }
    let mut cols: Vec<String> = vec![]; let mut rows = vec![];
    for x in all(&o.out) {
        let mut n = None; let mut w = vec![];
        for (i, (k, v)) in x.obj().iter().enumerate() { if i == 0 && (k == "row" || k == "row_id" || k == NUMBER) { n = Some(v.int()); continue } let p = w.len(); if cols.len() == p { cols.push(k.clone()) } w.push(v.clone()) }
        rows.push((n, w));
    }
    if rows.is_empty() && start > 0 { if r.total.is_none() || r.total > Some(start) { r.total = Some(start) } r.cur = (start - 1).max(0); r.read = false; return }
    if !cols.is_empty() { r.cols = cols } if (rows.len() as i64) < PART { r.total = Some(start + rows.len() as i64) } if let Some(n) = found(&o.err) { r.total = Some(n) }
    r.start = start; r.rows = rows; r.col = r.col.min(r.cols.len().saturating_sub(1)); r.cur = r.cur.min((r.known() - 1).max(0));
}
/// A value as the condition of a filter: numbers as they are, texts in quotes
pub fn literal(v: &J) -> String { match v { J::Num(n) => n.clone(), J::Bool(b) => b.to_string(), x => format!("'{}'", x.show().replace('\'', "''")) } }
