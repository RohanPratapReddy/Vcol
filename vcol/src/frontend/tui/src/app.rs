//! What is open, what a key does, and what vcol answers.
use crate::edit::Edit;
use crate::gate::{self, Effect};
use crate::grid::{Depth, Grid, Look, C};
use crate::help::{self, Form};
use crate::json::J;
use crate::keys::{Code, Input, Key};
use crate::rows;
use crate::run::{self, Out, Runner};
use crate::settings::Settings;
use crate::view::{self, s, tabs, Kind, Look as How, Span, View, B, W};
use std::collections::HashMap;
use std::sync::mpsc::Sender;
use std::time::{Duration, Instant};

pub enum Ev { Input(Vec<u8>), Done(u64, Out), Gone }
#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Mode { Look, Ask, Change }
#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Focus { Tabs, Side, Main, Line }
/// A place to type in, for clicks: which text, and which line of it
#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Spot { Line, Query(usize), Value(usize), Find, With(usize), Text(usize), Sure, Form(usize) }
/// A change that may be waiting for a yes
#[derive(Clone, Default)]
pub struct Change { pub args: Vec<String>, pub input: Option<Vec<u8>>, pub back: Option<Vec<String>>, pub query: bool,
    /// The words that keep the old values are from this program: they can be left out again
    pub kept: bool }
#[derive(Clone, Copy, PartialEq)]
pub enum JobState { Waits, Runs, Done }
pub struct Job { pub change: Change, pub file: String, pub state: JobState, pub id: u64, pub since: Instant, pub out: Out }
pub struct Asked { pub change: Change, pub lines: Vec<Vec<Span>>, pub on: usize }
pub struct Last { pub sign: char, pub args: Vec<String>, pub ms: u128, pub lines: Vec<Vec<Span>> }
pub enum Sort { Text, Check, Choice(Vec<String>), Secret }
pub struct Input1 { pub name: String, pub label: String, pub val: Edit, pub kind: Sort }
/// Something on top of the rest
pub enum Over {
    With { title: String, fields: Vec<Input1>, on: usize, go: Go },
    Pick { title: String, items: Vec<(String, String)>, on: usize, marks: Option<Vec<bool>>, go: &'static str, note: String },
    Show { title: String, left: Vec<B>, cur: usize, top: usize, right: usize },
    Text { title: String, ed: Edit, go: Go },
    Sure { title: String, lines: Vec<String>, need: String, typed: Edit, change: Change },
    Commands { find: Edit, on: usize },
    /// A long list and letters that shorten it
    Search { title: String, all: Vec<(String, String)>, find: Edit, on: usize, go: &'static str },
    Form(Box<Form>),
}
#[derive(Clone)]
pub enum Go { Words(String), Named(&'static str) }
enum Tag { Load(u64, usize, usize), Side(u64, usize), Detail(u64, String), Rows(u64, i64), Count(u64), Name(u64), Show(Vec<String>, bool), Probe(Change), Dry, Job, Help(String, Vec<String>), List, Fs(String), Open(String, bool), Values(String), Check(Change), Options(String), Found(u64, String) }
#[derive(Clone, Copy, PartialEq)]
pub enum Hit { Tab(usize), Side(usize), Row(usize, usize), Cell(i64, usize), Line, Mode, Button(usize), Item(usize), Bar(Key) }

pub struct App {
    pub views: Vec<View>, pub focus: Focus, pub mode: Mode, pub over: Vec<Over>, pub asked: Option<Asked>, pub last: Option<Last>, pub jobs: Vec<Job>, pub undo: Vec<Vec<String>>,
    pub line: Edit, pub past: crate::past::Past, ahead: Vec<View>, pub said: Vec<String>, pub said_at: usize, pub commands: Vec<help::Cmd>, pub helps: HashMap<String, String>, pub grid: Grid, pub hits: Vec<(usize, usize, usize, usize, Hit)>, pub look: Look, pub set: Settings, pub side: Option<bool>, pub end: bool, pub dirty: bool, pub cursor: Option<(usize, usize)>, pub foot: Vec<(String, String)>, pub said_to_terminal: String,
    pub secret: HashMap<String, String>, run: Runner<Ev>, tags: HashMap<u64, Tag>, serial: u64, detail_at: Option<(Instant, String)>, front: Option<u64>, why: String, pub plain: Vec<String>, pub is_plain: bool, height: usize, wide: usize, ground: Option<u32>,
}
/// What stands under a command while it runs, until vcol says how far it is
pub const RUNS: &str = "runs";
pub fn size() -> (usize, usize) { crate::term::size().unwrap_or((120, 32)) }

impl App {
    pub fn new(to: Sender<Ev>, set: Settings, mode: Option<Mode>, plain: bool) -> App {
        let (w, h) = if plain { (100, 30) } else { size() }; let look = set.look(None); let (past, said) = if plain { Default::default() } else { crate::past::Past::read(set.folder(), set.remember == 0) }; let said_at = said.len();
        let mut a = App { views: vec![], focus: Focus::Main, mode: mode.unwrap_or(set.mode()), over: vec![], asked: None, last: None, jobs: vec![], undo: vec![], line: Edit::default(), past, ahead: vec![], said, said_at, commands: vec![], helps: HashMap::new(), grid: Grid::new(w, h), hits: vec![], look, set, side: None, end: false, dirty: true, cursor: None, foot: vec![], said_to_terminal: String::new(), secret: HashMap::new(), run: Runner::new(to, Ev::Done), tags: HashMap::new(), serial: 1, detail_at: None, front: None, why: String::new(), plain: vec![], is_plain: plain, height: 10, wide: w, ground: None };
        a.quiet(&["help"], Tag::List); a
    }
    pub fn v(&self) -> &View { &self.views[self.views.len() - 1] }
    pub fn vm(&mut self) -> &mut View { let n = self.views.len() - 1; &mut self.views[n] }
    pub fn tab(&self) -> &'static view::Tab { &tabs(self.v().kind)[self.v().tab] }
    pub fn runs(&self) -> usize { self.jobs.iter().filter(|j| j.state != JobState::Done).count() }
    pub fn tail(&self, id: u64) -> Vec<String> { self.run.live.get(&id).map(|l| l.tail(200)).unwrap_or_default() }
    pub fn reading(&self) -> bool { self.front.is_some() || self.v().query.wait.is_some() }
    fn quiet(&mut self, a: &[&str], t: Tag) -> u64 { self.begin(&view::words(a), None, t) }
    /// How far something is, if vcol knows it: "41 %, packing", or "packing: 41 % of this step"
    pub fn far(&self, id: u64) -> Option<String> { self.run.live.get(&id).and_then(|l| l.far()).map(|f| if f.whole { format!("{} %, {}", f.percent, f.step) } else { format!("{}: {} % of this step", f.step, f.percent) }) }
    /// What is read just now for the eyes
    pub fn read_far(&self) -> Option<String> { [self.front, self.v().query.wait, self.v().rows.wait].into_iter().flatten().find_map(|i| self.far(i)) }
    fn begin(&mut self, a: &[String], input: Option<Vec<u8>>, t: Tag) -> u64 {
        // whatever its caller believes: what is not known as harmless starts only as a job, after the mode was asked
        let (a, input) = self.locked(a.to_vec(), input); let whole = matches!(t, Tag::Job); debug_assert!(whole || gate::effect(&a) != Effect::Change || matches!(t, Tag::Open(..)), "{a:?}");
        let id = self.run.start(&a, input, whole); self.tags.insert(id, t); id
    }
    /// A sealed file whose password is known gets it over the standard input, never as a word of the command
    fn locked(&self, mut a: Vec<String>, input: Option<Vec<u8>>) -> (Vec<String>, Option<Vec<u8>>) { if input.is_none() && !a.iter().any(|w| w.contains("password")) { if let Some(p) = a.iter().find_map(|w| self.secret.get(w.split('@').next().unwrap_or(""))) { let p = format!("{p}\n"); a.extend(view::words(&["--seal-password-file", "-"])); return (a, Some(p.into_bytes())) } } (a, input) }

    // -------------------------------------------------------------- opening
    pub fn push(&mut self, kind: Kind, path: &str) -> &mut View { let mut v = View::new(kind, path); self.serial += 1; v.serial = self.serial; self.views.push(v); self.ahead.clear(); self.remember_file(kind, path); self.focus = Focus::Main; self.detail_at = None; self.dirty = true; self.vm() }
    /// The first thing to open; below it is the folder that it is in, so there is always a way back
    pub fn start(&mut self, path: &str) { self.open(path); if self.views.is_empty() { let p = std::path::Path::new(path.split('@').next().unwrap_or("")).parent().map(|p| p.to_string_lossy().into_owned()).unwrap_or_default(); self.push(Kind::Folder, if p.is_empty() { "." } else { &p }); } self.load() }
    /// Finds out what it is, from its bytes and not from its name, and opens it
    pub fn open(&mut self, path: &str) {
        let base = path.split('@').next().unwrap_or(path); let p = std::path::Path::new(if base.is_empty() { "." } else { base });
        if p.is_dir() { let kind = if p.join("_vcol").is_dir() { Kind::Dataset } else { Kind::Folder }; self.push(kind, path); return }
        if base.ends_with(".ptn.lku") { self.push(Kind::Parts, path); return }
        if [".csv", ".tsv", ".jsonl", ".ndjson", ".xlsx", ".sql", ".graphml"].iter().any(|e| base.to_lowercase().ends_with(e)) { self.form("import", vec![gate::path(path)]); return }
        let known = path.contains('@') || !std::path::Path::new(&format!("{}.ver.lku", base.strip_suffix(".vcol").unwrap_or("\0"))).is_file(); let a = view::words(&["file", &gate::path(base), "--json"]); self.begin(&a, None, Tag::Open(path.into(), known));
    }
    fn opened(&mut self, path: String, o: Out, known: bool) {
        let j = view::all(&o.out).first().cloned().unwrap_or(J::Null); let k = j.get("kind").show(); if o.code > 1 || k.is_empty() { self.fail(&view::words(&["file", &path]), &o); return }
        if k.contains("encrypted") && !self.secret.contains_key(&path) { self.over.push(Over::With { title: format!("{path} is encrypted"), fields: vec![field("path", "File", &path, Sort::Text), field("password", "Password", "", Sort::Secret)], on: 1, go: Go::Named("password") }); self.dirty = true; return }
        let kind = if !known { Kind::Ver } else if k.contains("archive") { Kind::Archive } else if k.contains("database") { Kind::Db } else if k.contains("table") || k.contains("encrypted") { Kind::Table } else { self.tell('✗', &format!("{path}: {k}. i imports what Vcol can read"), C::Warn); return };
        if kind == Kind::Db && !path.contains('@') { self.quiet(&["fs", &gate::path(&path), "stat", "/", "--json"], Tag::Fs(format!("open {path}"))); return }
        let db = k.contains("database"); let v = self.push(kind, &path); if db { v.set("inner", "db") } self.load()
    }
    pub fn tell(&mut self, sign: char, t: &str, c: C) { self.last = Some(Last { sign, args: vec![], ms: 0, lines: t.lines().take(3).map(|l| vec![s(l, c)]).collect() }); if self.is_plain { self.plain.push(t.into()) } self.dirty = true }
    fn fail(&mut self, a: &[String], o: &Out) {
        let mut l: Vec<Vec<Span>> = o.err.lines().chain(o.out.lines()).filter(|x| !x.trim().is_empty()).take(2).map(|x| vec![s(x.strip_prefix("vcol ").unwrap_or(x), C::Bad)]).collect(); if l.is_empty() { l.push(vec![s("it said nothing", C::Dim)]) }
        let next = match o.code { 5 => "Another program has the file. Reading goes on; Ctrl+L tries again.", 6 => "Nothing in it was changed. k in the list of files shows what can be mended.", 7 => "It is not allowed: by the file, by your rights, or because it is open for reading only.", 8 => "Nothing was changed.", 4 => "The name is not there, or not here.", _ => "" };
        let end = l.len() - 1; l[end].push(s(format!("   ends with {}: {}", o.code, view::code(o.code)), C::Dim)); if !next.is_empty() { l.push(vec![s(next, C::Dim)]) }
        if self.is_plain { for x in &l { self.plain.push(x.iter().map(|y| y.0.as_str()).collect::<String>()) } }
        self.last = Some(Last { sign: '✗', args: a.to_vec(), ms: o.ms, lines: l }); self.dirty = true
    }
    // -------------------------------------------------------------- reading what is shown
    /// Everything of all views is read anew
    pub fn again(&mut self) { for v in &mut self.views { self.serial += 1; v.serial = self.serial; v.states.iter_mut().for_each(|x| if let Some(x) = x { x.outs.clear() }); v.side_outs.clear(); v.rows.again() } self.dirty = true }
    fn filled(&self, t: &str) -> Result<(Vec<String>, Option<String>), String> { let v = self.v(); gate::fill(t, &|n| self.value(v, n)) }
    fn value(&self, v: &View, n: &str) -> Option<String> { if let Some(k) = n.strip_prefix('.') { let j = &v.row()?.data; let x = j.get(k); return if x.null() { None } else { Some(x.show()) } } v.vars.get(n).cloned() }
    /// Starts what is missing for the open tab
    pub fn load(&mut self) {
        if self.views.is_empty() { return }
        let (kind, serial, tab) = { let v = self.v(); (v.kind, v.serial, v.tab) }; let sides = view::side_loads(kind);
        if self.v().side_outs.len() != sides.len() { self.vm().side_outs = vec![None; sides.len()]; for (i, t) in sides.iter().enumerate() { match self.filled(t) { Ok((a, _)) if !a.is_empty() => { self.begin(&a, None, Tag::Side(serial, i)); } _ => self.vm().side_outs[i] = Some(Out::default()) } } }
        if (kind == Kind::Ver && self.v().var("branch").is_empty()) || (matches!(kind, Kind::Parts | Kind::Db | Kind::Table) && self.v().var("table").is_empty() && self.v().side_outs.iter().any(|x| x.is_none())) { return }
        let t = self.tab();
        match t.look {
            How::Page => {
                if self.v().states[tab].as_ref().is_some_and(|x| x.outs.len() == t.loads.len() && !(x.outs.is_empty() && x.page.left.is_empty() && x.page.right.is_empty())) { return }
                let mut st = self.vm().states[tab].take().unwrap_or_default(); st.outs = vec![None; t.loads.len()]; st.of.clear(); self.vm().states[tab] = Some(st);
                for (i, l) in t.loads.iter().enumerate() { match self.filled(l) { Ok((a, _)) if !a.is_empty() => { self.begin(&a, None, Tag::Load(serial, tab, i)); } _ => if let Some(st) = &mut self.vm().states[tab] { st.outs[i] = Some(Out::default()) } } }
                self.fill();
            }
            How::Rows => {
                if kind == Kind::Dataset { if let Some(o) = self.v().side_outs.first().and_then(|x| x.as_ref()) { let f: Vec<i64> = view::all(&o.out).iter().map(|x| x.get("rows").int()).collect(); let r = self.vm(); if r.rows.only.is_empty() && r.rows.total.is_none() && r.var("state").is_empty() { r.rows.total = Some(f.iter().sum()) } } else { return } }
                self.name();
                if kind == Kind::Parts && self.v().rows.only.is_empty() && self.v().rows.total.is_none() { let n = self.v().side.iter().find(|x| x.set.iter().any(|y| y.0 == "table" && y.1 == self.v().var("table"))).and_then(|x| x.right.trim_end_matches(" ◂").replace(',', "").parse().ok()); self.vm().rows.total = n }
                if kind == Kind::Db && self.v().var("table").is_empty() { return }
                if let Some(n) = self.v().rows.wants() { let a = rows::command(self.v(), n); if a.is_empty() { let r = &mut self.vm().rows; r.read = true; r.total = Some(0); return } let id = self.begin(&a, None, Tag::Rows(serial, n)); self.vm().rows.wait = Some(id); }
                if !self.v().rows.counted && (self.v().rows.name != "\0" || self.v().rows.only.is_empty()) { self.vm().rows.counted = true; let a = rows::count(self.v()); if !a.is_empty() { let id = self.begin(&a, None, Tag::Count(serial)); self.vm().rows.count = Some(id) } }
            }
            How::Query => self.name()
        }
    }
    /// How SQL calls the table: in a file with versions it is not the name of the table
    fn name(&mut self) { if !self.v().rows.name.is_empty() { return } let v = self.v(); if !v.var("table").is_empty() { let n = v.var("table").to_string(); self.vm().rows.name = n } else if v.kind == Kind::Table { let (at, serial) = (v.var("at").to_string(), v.serial); self.vm().rows.name = "\0".into(); self.quiet(&["sql", &at, "--read-only", "SHOW TABLES", "--json"], Tag::Name(serial)); } }
    /// The page out of the answers that are there
    fn fill(&mut self) {
        let t = self.tab(); let v = self.v(); let Some(st) = v.state() else { return }; let mut p = (t.fill)(v, &st.outs);
        if v.kind == Kind::Jobs { p = self.job_page() } if v.kind == Kind::Keys { p = self.help_page() }
        let n: Vec<usize> = p.left.iter().filter_map(|b| if let B::T(t) = b { Some(t.rows.len()) } else { None }).collect(); let Some(st) = self.vm().state_mut() else { return };
        st.cur.resize(n.len(), 0); st.top.resize(n.len(), 0); for (c, n) in st.cur.iter_mut().zip(&n) { *c = (*c).min(n.saturating_sub(1)) } if st.part >= n.len() || n[st.part] == 0 { st.part = n.iter().position(|x| *x > 0).unwrap_or(0) } st.page = p; self.dirty = true
    }
    fn job_page(&self) -> view::Page {
        let mut p = view::Page { facts: format!("{} run or wait", self.runs()), ..Default::default() };
        let rows = self.jobs.iter().enumerate().rev().map(|(i, j)| { let far = if j.state == JobState::Runs { self.far(j.id) } else { None }; let (t, c) = match j.state { JobState::Waits => ("waits", C::Warn), JobState::Runs => (far.as_deref().unwrap_or("runs"), C::Command), JobState::Done => if j.out.stopped { ("stopped", C::Warn) } else if j.out.code == 0 { ("done", C::Good) } else { (view::code(j.out.code), C::Bad) } }; let sec = if j.state == JobState::Done { j.out.ms as u64 / 1000 } else { j.since.elapsed().as_secs() }; view::Row { cells: vec![s(self.shown(&j.change.args), C::Ink), s(&j.file, C::Table), s(t, c), s(if j.state == JobState::Waits { String::new() } else { format!("{sec} s") }, C::Number)], data: J::Num(i.to_string()) } }).collect();
        p.left.push(B::T(view::Tbl { title: String::new(), heads: vec![("Job".into(), false), ("File".into(), false), ("State".into(), false), ("Time".into(), true)], rows, none: "Nothing runs. Every change is a job; long ones go on while you do something else.".into() })); p.left.push(B::L(vec![])); p.left.push(B::L(vec![s("Two changes of one file go in the order they came. Leaving asks first while something runs.", C::Dim)])); p
    }
    pub fn shown(&self, a: &[String]) -> String { let mut o = vec![]; let mut hide = false; for w in a { o.push(if hide { "..".into() } else { w.clone() }); hide = w == "-p" || w == "--param" } run::shown(&o) }

    // -------------------------------------------------------------- what vcol answered
    pub fn done(&mut self, id: u64, o: Out) {
        self.run.live.remove(&id); if self.front == Some(id) { self.front = None } self.dirty = true; let Some(tag) = self.tags.remove(&id) else { return };
        match tag {
            Tag::List => if o.code == 127 { self.fail(&view::words(&["help"]), &o); if let Some(l) = &mut self.last { l.lines.push(vec![s("The program vcol does all the work here. Put it beside this one, or name it in the variable VCOL.", C::Warn)]) } } else { { self.commands = help::list(&o.out); self.commands.retain(|c| c.name != "tui"); if self.views.last().is_some_and(|v| v.kind == Kind::Keys) { self.fill() } } },
            Tag::Options(c) => { if o.code == 0 { self.helps.insert(c, o.out); if self.focus == Focus::Line && self.over.is_empty() { self.complete() } } else { self.tell('·', &format!("There is no command {c}."), C::Mid) } }
            Tag::Found(n, t) => if o.stopped { self.tell('·', "Stopped.", C::Mid) } else if o.code > 1 { self.fail(&view::words(&["grep"]), &o) } else { self.found_whole(n, t, &o.out) },
            Tag::Help(c, w) => { self.helps.insert(c.clone(), o.out); self.form(&c, w) }
            Tag::Load(serial, tab, i) => { if self.v().serial == serial { if let Some(Some(st)) = self.vm().states.get_mut(tab) { if let Some(x) = st.outs.get_mut(i) { *x = Some(o) } } if self.v().tab == tab { self.fill(); if self.v().kind == Kind::Folder { self.find_fs() } } } }
            Tag::Side(serial, i) => { if let Some(v) = self.views.iter_mut().find(|v| v.serial == serial) { if let Some(x) = v.side_outs.get_mut(i) { *x = Some(o) } } self.sides() }
            Tag::Detail(serial, of) => { let (t, v) = (self.tab(), self.v()); if v.serial == serial { if let (Some((_, f)), Some(r), Some(st)) = (t.detail, v.row(), v.state()) { if st.of == of { let d = f(v, &r.data, &o); if let Some(st) = self.vm().state_mut() { st.detail = d } } } } }
            Tag::Rows(serial, start) => { if let Some(v) = self.views.iter_mut().find(|v| v.serial == serial) { rows::take(&mut v.rows, &o, start) } }
            Tag::Count(serial) => { if let Some(v) = self.views.iter_mut().find(|v| v.serial == serial) { v.rows.count = None; if o.code == 0 { v.rows.total = view::all(&o.out).first().map(|x| x.get("rows").int()) } } }
            Tag::Name(serial) => { if let Some(v) = self.views.iter_mut().find(|v| v.serial == serial) { if let Some(x) = view::all(&o.out).first() { v.rows.name = x.get("table").show() } if !v.rows.only.is_empty() { v.rows.counted = false } } }
            Tag::Show(a, query) => { if query { self.answer(a, o) } else { self.show(a, o) } }
            Tag::Probe(c) => { let refused = o.code == 7 && o.err.contains("for reading only"); if refused || (o.code == 7 && o.out.contains("for reading only")) { self.vm().query.wait = None; self.change(c) } else if c.query { self.answer(gate::read_only(&c.args), o) } else { self.show(gate::read_only(&c.args), o) } }
            Tag::Dry => { if let Some(a) = &mut self.asked { let c = if o.code > 1 { C::Bad } else { C::Warn }; a.lines.extend(o.out.lines().chain(o.err.lines().filter(|l| !l.contains("--json did nothing"))).take(2).map(|l| vec![s(l, c)])) } if self.is_plain { for l in o.out.lines().take(3) { self.plain.push(l.into()) } } }
            Tag::Fs(p) => { if let Some(p) = p.strip_prefix("open ") { let k = if o.code == 0 { Kind::Fs } else { Kind::Db }; self.push(k, p); } else if let Some(i) = self.views.iter().position(|v| v.kind == Kind::Folder && v.vars.contains_key(&format!("fs:{p}"))) { self.views[i].set(&format!("fs:{p}"), if o.code == 0 { "yes" } else { "no" }); if o.code == 0 && i + 1 == self.views.len() { self.fill() } } }
            Tag::Open(p, known) => self.opened(p, o, known),
            Tag::Values(c) => { let items: Vec<(String, String)> = view::all(&o.out).iter().map(|x| (if x.get("v").null() { "\0".into() } else { rows::literal(x.get("v")) }, view::many(x.get("n").int()))).collect(); if let Some(Over::Pick { items: i, marks, go: "filter", note, .. }) = self.over.last_mut() { if *note == c && o.code == 0 { *marks = Some(vec![false; items.len()]); *i = items } } }
            Tag::Check(c) => self.checked(c, o),
            Tag::Job => self.finished(id, o),
        }
        if self.over.is_empty() && self.asked.is_none() { self.load() }
        if self.v().kind == Kind::Jobs { self.fill() }
    }
    fn sides(&mut self) {
        let v = self.v(); if v.side_outs.iter().any(|x| x.is_none()) && v.kind == Kind::Ver { return }
        if v.kind == Kind::Ver && v.var("branch").is_empty() {
            let a = v.side_outs[0].clone().unwrap_or_default(); let b = view::all(&a.out); if a.code > 1 || b.is_empty() { let c = view::words(&["ver", v.var("file"), "branch"]); self.fail(&c, &a); if self.views.len() > 1 { self.views.pop(); } return }
            let open = b.iter().find(|x| x.get("open").yes()).or(b.first()).cloned().unwrap_or(J::Null); let other = b.iter().find(|x| x.get("name") != open.get("name") && !x.get("closed").yes()).map(|x| x.get("name").show()).unwrap_or_default(); let v = self.vm(); v.set("branch", &open.get("name").show()); v.set("open", &open.get("name").show()); v.set("a", &open.get("name").show()); v.set("b", &other);
        }
        let v = self.v(); let mut it = view::side(v, &v.side_outs); let mut first = None;
        if matches!(v.kind, Kind::Db | Kind::Parts | Kind::Table) && v.var("table").is_empty() { first = it.iter().find(|x| x.set.iter().any(|y| y.0 == "table") && !x.set.iter().any(|y| y.0 == "form" && y.1 == "nosql")).or(it.iter().find(|x| x.set.iter().any(|y| y.0 == "table"))).map(|x| x.set.clone()) }
        if v.kind == Kind::Dataset { if let Some(f) = v.side_outs[0].as_ref().and_then(|o| view::all(&o.out).first().map(|x| x.get("file").show())) { let f = format!("{}/{f}", v.var("file")); self.vm().set("one", &f) } }
        let v = self.vm(); if let Some(x) = first { for (k, w) in x { v.set(k, &w) } }
        let table = v.var("table").to_string(); let dir = v.var("dir").to_string(); let branch = v.var("branch").to_string(); let db = v.var("db").to_string();
        for x in &mut it { if x.set.is_empty() { continue } let g = |k: &str| x.set.iter().find(|y| y.0 == k).map(|y| y.1.clone()); if g("table") == Some(table.clone()) && g("db").unwrap_or(db.clone()) == db && !table.is_empty() { x.right = format!("{} ◂", x.right) } }
        v.side_cur = it.iter().position(|x| { let g = |k: &str| x.set.iter().find(|y| y.0 == k).map(|y| y.1.as_str()); match v.kind { Kind::Db => g("table") == Some(&table) && g("db") == Some(&db), Kind::Parts | Kind::Table => g("table") == Some(&table), Kind::Archive | Kind::Fs => g("dir") == Some(&dir), Kind::Ver => g("branch") == Some(&branch), _ => false } }).unwrap_or(v.side_cur.min(it.len().saturating_sub(1))); v.side = it; self.dirty = true
    }
    /// A file system looks like a database from outside: asked once for each, and only for the first ones of a folder
    fn find_fs(&mut self) { let a: Vec<String> = self.v().states[self.v().tab].as_ref().map(|x| x.page.left.iter().filter_map(|b| if let B::T(t) = b { Some(t) } else { None }).flat_map(|t| &t.rows).filter(|r| r.data.get("kind").show() == "database").map(|r| r.data.get("path").show()).take(40).collect()).unwrap_or_default(); for p in a { let k = format!("fs:{p}"); if !self.v().vars.contains_key(&k) { self.vm().set(&k, "?"); self.quiet(&["fs", &gate::path(&p), "stat", "/", "--json"], Tag::Fs(p)); } } }
    fn answer(&mut self, a: Vec<String>, o: Out) {
        let q = &mut self.vm().query; q.wait = None; q.cur = 0; q.top = 0; q.right = 0; if o.code > 1 { q.said = o.err.clone(); q.page = view::Page::default(); self.fail(&a, &o); return }
        let j = view::all(&o.out); let left = if a[0] == "blocks" { block_rows(&j) } else if a[0] == "key" || j.is_empty() { o.out.lines().map(|l| B::L(vec![s(l, C::Text)])).collect() } else { vec![B::T(view::generic("", &j, "No rows."))] };
        let n = if a[0] == "key" { o.out.lines().count() } else { j.len() }; let empty = left.is_empty(); q.page = view::Page { left, right: vec![], facts: String::new() }; q.said = if empty { "done, there is no answer".into() } else { String::new() };
        if self.is_plain { let t = plain_rows(&j, &o.out); self.plain.extend(t) } let what = view::plural(n as i64, if a[0] == "key" { "line" } else { "row" }); self.good(a, &o, &format!("{what}{}", if o.cut { ", cut: it was too much" } else { "" }))
    }
    fn good(&mut self, a: Vec<String>, o: &Out, t: &str) { self.last = Some(Last { sign: '✓', args: a, ms: o.ms, lines: vec![vec![s(t, C::Mid)]] }) }
    /// The answer of a command that only looks
    fn show(&mut self, a: Vec<String>, o: Out) {
        if o.code > 1 { self.fail(&a, &o); if self.is_plain || o.out.trim().is_empty() { return } }
        let j = if o.out.trim_start().starts_with(['{', '[']) { view::all(&o.out) } else { vec![] }; let title = format!("vcol {}", self.shown(&a)); let err: Vec<&str> = o.err.lines().filter(|l| !l.contains("--json did nothing")).collect();
        let mut left = if j.is_empty() { tabbed(&o.out).unwrap_or_else(|| view::content(&o.out, 20_000)) } else if j.len() == 1 { j[0].pretty().lines().map(|l| B::L(vec![s(l, C::Text)])).collect() } else { vec![B::T(view::generic("", &j, ""))] }; for l in err.iter().take(20) { left.push(B::L(vec![s(*l, C::Mid)])) } if o.cut { left.push(B::L(vec![s("It was too much: this is only the beginning.", C::Warn)])) }
        if self.is_plain { let t = plain_rows(&j, &o.out); self.plain.extend(t); self.plain.extend(err.iter().map(|x| x.to_string())); if o.code == 1 { self.plain.push("Nothing found, or different.".into()) } return }
        if o.code <= 1 { let short = o.out.lines().count() <= 1 && o.out.len() < 100; let t = if o.out.trim().is_empty() { err.first().map(|x| x.to_string()).unwrap_or(if o.code == 1 { "nothing found, or different".into() } else { "done, there is no answer".into() }) } else if short { o.out.trim().to_string() } else { view::plural(o.out.lines().count() as i64, "line") }; self.good(a, &o, &t); if short { return } }
        self.over.push(Over::Show { title, left, cur: 0, top: 0, right: 0 })
    }
    // -------------------------------------------------------------- doing
    /// Runs a command, whoever wrote it: what only looks runs at once, everything else as the mode allows
    pub fn go(&mut self, args: Vec<String>, input: Option<String>, query: bool) { self.go_back(args, input, query, None) }
    fn go_back(&mut self, args: Vec<String>, input: Option<String>, query: bool, back: Option<Vec<String>>) {
        if args.is_empty() { return } if gate::needs_terminal(&args) { self.tell('✗', "shell needs a terminal of its own. The tab Query does the same here.", C::Warn); return }
        let c = Change { args, input: input.map(|x| x.into_bytes()), back, query, kept: false };
        match gate::effect(&c.args) {
            Effect::Look => { let a = c.args.clone(); let id = self.begin(&a, c.input, Tag::Show(a.clone(), query)); self.front = Some(id); if query { self.vm().query.wait = Some(id) } }
            Effect::Ask => { let a = gate::read_only(&c.args); let id = self.begin(&a, c.input.clone(), Tag::Probe(c.clone())); self.front = Some(id); if query { self.vm().query.wait = Some(id) } }
            Effect::Change => self.change(c),
        }
        self.dirty = true
    }
    fn change(&mut self, mut c: Change) {
        // nothing goes for good by accident: what is deleted or replaced stays for the time that the settings say
        if let Some(d) = self.set.days() { if gate::keeps(&c.args) { c.args = gate::kept(&c.args, d); c.kept = true } }
        match self.mode {
            Mode::Look => { if self.is_plain { self.plain.push("Nothing can be changed in this mode. Type: mode ask".into()) } self.last = Some(Last { sign: '✗', args: c.args, ms: 0, lines: vec![vec![s("nothing can be changed in this mode", C::Bad), s("   Shift+Tab: Ask first", C::Mid)]] }) }
            Mode::Ask => { let lines = vec![]; if let Some(a) = gate::dry(&c.args) { self.begin(&a, None, Tag::Dry); } if self.is_plain { self.plain.push(format!("This would run: vcol {}", self.shown(&c.args))) } self.asked = Some(Asked { change: c, lines, on: 0 }) }
            Mode::Change => self.job(c),
        }
    }
    /// The buttons under a question
    pub fn buttons(&self) -> Vec<(&'static str, char)> { let mut b = vec![("Yes", 'y'), ("No", 'n')]; if let Some(a) = &self.asked { if a.change.kept { b.push(("Yes, and for good", 'g')) } else if gate::keeps(&a.change.args) { b.push(("Yes, and keep the old values", 'k')) } } b.push(("Always in this session", 'a')); b }
    pub fn answered(&mut self, k: char) {
        let Some(mut a) = self.asked.take() else { return }; self.dirty = true;
        match k { 'n' => { self.tell('·', "Nothing was done", C::Mid); return } 'k' => a.change.args = gate::kept(&a.change.args, 0), 'g' => { a.change.args = gate::let_go(&a.change.args); a.change.kept = false } 'a' => self.mode = Mode::Change, _ => {} }
        self.job(a.change)
    }
    fn job(&mut self, c: Change) {
        if c.query { self.vm().query.wait = None }
        let file = gate::file(&c.args); let wait = self.jobs.iter().any(|j| j.state != JobState::Done && j.file == file && !file.is_empty() && !gate::endless(&j.change.args)) && !gate::endless(&c.args);
        self.last = Some(Last { sign: if gate::endless(&c.args) { '·' } else { '…' }, args: c.args.clone(), ms: 0, lines: vec![vec![s(if wait { "waits for the change of this file before it" } else if gate::endless(&c.args) { "runs until it is stopped, see Ctrl+O, Jobs" } else { RUNS }, C::Mid)]] });
        self.jobs.push(Job { change: c, file, state: JobState::Waits, id: 0, since: Instant::now(), out: Out::default() }); self.next()
    }
    /// Starts what may start now
    fn next(&mut self) {
        for i in 0..self.jobs.len() {
            if self.jobs[i].state != JobState::Waits || self.jobs[..i].iter().any(|j| j.state != JobState::Done && j.file == self.jobs[i].file && !j.file.is_empty() && !gate::endless(&j.change.args)) { continue }
            let c = self.jobs[i].change.clone(); let id = self.begin(&c.args, c.input, Tag::Job); let j = &mut self.jobs[i]; j.id = id; j.state = JobState::Runs; j.since = Instant::now(); self.dirty = true
        }
    }
    fn finished(&mut self, id: u64, o: Out) {
        let Some(i) = self.jobs.iter().position(|j| j.id == id) else { return }; self.jobs[i].state = JobState::Done; self.jobs[i].out = o.clone(); let c = self.jobs[i].change.clone(); self.next();
        if o.stopped { self.last = Some(Last { sign: '·', args: c.args, ms: o.ms, lines: vec![vec![s("stopped", C::Warn)]] }); self.again(); return }
        // vcol itself asks before something is gone for good: nothing was done yet, and here nobody could answer it
        if o.code == 2 && o.err.contains("In a script, say --yes") {
            self.jobs.remove(i); let lines: Vec<String> = o.err.lines().filter(|l| !l.contains("In a script")).map(|l| l.into()).collect(); let need = lines.iter().flat_map(|l| l.split_whitespace()).zip(lines.iter().flat_map(|l| l.split_whitespace().skip(1))).find(|(n, w)| w.starts_with("row") && n.replace(',', "").parse::<u64>().is_ok_and(|n| n > 1)).map(|x| x.0.replace(',', "")).unwrap_or_default();
            let mut lines = lines; let why = std::mem::take(&mut self.why); if !why.is_empty() { if let Some(l) = lines.first_mut() { *l = l.replace(" (--keep keeps them)", "") } lines.push(why) } let mut c = c; c.args.push("--yes".into()); if self.is_plain { self.plain.extend(lines.iter().cloned()) } self.over.push(Over::Sure { title: "For good?".into(), lines, need, typed: Edit::default(), change: c }); self.last = None; return
        }
        // not every table can keep them: then it is asked whether it may be done without
        if o.code == 3 && c.kept && gate::cannot(&o.err) && gate::rest(&c.args, &o.err).is_some() {
            self.jobs.remove(i); let why = o.err.lines().find(|l| gate::cannot(l)).unwrap_or("").split_once(": ").map(|x| x.1).unwrap_or(&o.err).to_string(); let mut c = c; let begin = gate::begin(&c.args, &o.err); let part = gate::failed(&o.err).is_some(); c.args = gate::rest(&c.args, &o.err).unwrap_or_default(); c.kept = part;
            if self.is_plain { self.plain.push(why.clone()) }
            // rm asks by itself, and says how many rows it is
            if c.args[0] == "rm" { self.job(c); self.why = why } else { let mut lines = vec![why]; if let Some(n) = gate::failed(&o.err) { lines.push(match begin - 1 { 0 => format!("This is command {n}. None of the commands was done yet."), 1 => format!("This is command {n}. The one before it is done, and is not done again."), k => format!("This is command {n}. The first {k} are done, and are not done again.") }); lines.push(if n > begin { "It belongs to a transaction, which is done again as a whole and would keep nothing: its old values are gone for good. The other commands still keep theirs." } else { "Only this one would keep nothing: its old values are gone for good. The others still keep theirs." }.into()) } else { lines.push("Without keeping them the old values are gone for good.".into()) } if self.is_plain { self.plain.extend(lines[1..].iter().cloned()) } self.over.push(Over::Sure { title: "For good?".into(), lines, need: String::new(), typed: Edit::default(), change: c }); self.last = None } return
        }
        if c.query && o.code <= 1 { self.answer(c.args.clone(), o.clone()) }
        if o.code > 1 { self.fail(&c.args, &o); self.again(); self.load(); return }
        let text = o.out.lines().chain(o.err.lines()).filter(|l| !l.contains("--json did nothing") && !l.trim().is_empty()).map(|x| x.to_string()).collect::<Vec<_>>(); if !c.query { if text.len() > 4 && !self.is_plain { let left = view::content(&o.out, 20_000); self.over.push(Over::Show { title: format!("vcol {}", self.shown(&c.args)), left, cur: 0, top: 0, right: 0 }) } let t = text.iter().take(2).cloned().collect::<Vec<_>>().join("   "); self.good(c.args.clone(), &o, if t.is_empty() { if o.code == 1 { "nothing found, or different" } else { "done" } } else { &t }) }
        if self.is_plain && !c.query { self.plain.extend(if text.is_empty() { vec!["Done.".into()] } else { text.iter().take(200).cloned().collect() }) }
        if o.code == 0 { if let Some(b) = self.way_back(&c, &text) { self.undo.push(b); if let Some(l) = self.last.as_mut().and_then(|l| l.lines.first_mut()) { l.push(s("   Ctrl+Z takes it back", C::Dim)) } } else if matches!(c.args[0].as_str(), "rm" | "set") { if let Some(l) = self.last.as_mut().and_then(|l| l.lines.first_mut()) { l.push(s("   the old values were not kept", C::Dim)) } } else if c.kept && c.args.iter().any(|w| { let w = w.to_lowercase(); w.contains("delete") || w.contains("update") || w.contains("replace") }) { let t = format!("   the old values are kept {}: tab Versions", self.set.keeps()); if let Some(l) = self.last.as_mut().and_then(|l| l.lines.first_mut()) { l.push(s(t, C::Dim)) } } }
        self.again(); self.load()
    }
    /// The command that takes this change back, if there is one
    fn way_back(&self, c: &Change, said: &[String]) -> Option<Vec<String>> {
        if let Some(b) = &c.back { return if b.is_empty() { None } else { Some(b.clone()) } } let w = c.args.first()?.as_str(); if !matches!(w, "set" | "rm" | "append" | "paste" | "restore") { return None }
        let file = c.args.get(1)?.clone(); let get = |n: &[&str]| c.args.iter().position(|x| n.contains(&x.as_str())).and_then(|i| c.args.get(i + 1)).cloned();
        if let Some(n) = said.iter().find_map(|l| l.strip_prefix("version ").and_then(|x| x.trim().parse::<u64>().ok())) { let mut o = view::words(&["restore", &file, &n.to_string()]); if let Some(d) = get(&["--db"]) { o.extend(["--db".into(), d]) } if let Some(t) = get(&["-t", "--table"]) { o.extend(["-t".into(), t]) } return Some(o) }
        // without a kept version the old values are gone when vcol ends; only what was added can still be taken away
        if w == "append" && get(&["-t", "--table"]).is_none() { return Some(view::words(&["restore", &file, "--undo"])) } None
    }
    pub fn take_back(&mut self) { match self.undo.pop() { Some(a) => self.go_back(a, None, false, Some(vec![])), None => self.tell('·', "There is nothing that this session could take back. Kept versions are in the tab Versions.", C::Mid) } }
    pub fn stop(&mut self) -> bool { if let Some(id) = self.v().rows.wait { if self.far(id).is_some() { self.run.stop(id); return true } } if let Some(id) = self.front.take().or(self.v().query.wait) { self.run.stop(id); return true } false }
    pub fn stop_all(&self) { for id in self.run.live.keys() { self.run.stop(*id) } }

    // -------------------------------------------------------------- questions with fields, forms
    pub fn form(&mut self, cmd: &str, words: Vec<String>) {
        if let Some(t) = self.helps.get(cmd) { if t.is_empty() { self.tell('✗', "There is no help for it", C::Warn); return } let mut f = help::form(cmd, t); f.fill(&words); self.over.push(Over::Form(Box::new(f))); self.dirty = true; return }
        let a = if let Some(w) = cmd.strip_prefix("ver ") { view::words(&["ver", "x", w, "--help"]) } else { view::words(&["help", cmd]) }; self.begin(&a, None, Tag::Help(cmd.into(), words));
    }
    /// The words that fit a command where one is now
    pub fn known(&self, cmd: &str) -> Vec<String> {
        let v = self.v(); let first = cmd.split(' ').next().unwrap_or(""); if matches!(first, "keygen" | "addon" | "net" | "app" | "work" | "mounts" | "unmount" | "completion" | "icon" | "version" | "help" | "audit" | "merge" | "pack") { return vec![] }
        let mut o = vec![]; if v.kind == Kind::Folder { if let Some(r) = v.row() { let k = r.data.get("kind").show(); let is = match first { "archive" => k == "archive", "fs" | "mount" => k == "file system", "dataset" => k == "dataset", "partitions" => false, _ => k != "folder" }; if is { o.push(gate::path(&r.data.get("path").show())) } } return o }
        if first == "partitions" || v.path.is_empty() { return o } o.push(v.var("file").to_string());
        if !v.var("table").is_empty() && self.commands.iter().any(|c| c.name == first) && matches!(first, "cat" | "head" | "tail" | "wc" | "stat" | "schema" | "code" | "diff" | "grep" | "find" | "cut" | "get" | "step" | "append" | "paste" | "set" | "rm" | "cp" | "split" | "export" | "rules" | "note" | "log" | "restore" | "fold" | "versions" | "scope") { if !v.var("db").is_empty() { o.extend(["--db".into(), v.var("db").to_string()]) } o.extend(["-t".into(), v.var("table").to_string()]) } o
    }
    fn standard(&self, d: &str) -> String { let mut o = String::new(); let mut r = d; while let Some(i) = r.find('{') { let Some(e) = r[i..].find('}') else { break }; let n = &r[i + 1..i + e]; if !n.is_empty() && n.chars().all(|c| c.is_ascii_lowercase() || c == '.' || c == '_') { o += &r[..i]; o += &self.value(self.v(), n).unwrap_or_default(); r = &r[i + e + 1..] } else { break } } o + r }
    pub fn with(&mut self, title: &str, f: &[(&str, &str, &str)], go: Go) {
        let fields: Vec<Input1> = f.iter().map(|(n, l, d)| match *d { "[ ]" | "[x]" => field(n, l, if *d == "[x]" { "x" } else { "" }, Sort::Check), d if d.contains('|') => { let c: Vec<String> = d.split('|').map(|x| x.into()).collect(); let mut i = field(n, l, "", Sort::Text); i.val = Edit::new(&c[0]); i.kind = Sort::Choice(c); i } d => field(n, l, &self.standard(d), Sort::Text) }).collect();
        let on = fields.iter().position(|x| x.val.t.is_empty() && !matches!(x.kind, Sort::Check)).unwrap_or(0); self.over.push(Over::With { title: title.into(), fields, on, go }); self.dirty = true
    }
    fn words_go(&mut self, t: &str, have: &HashMap<String, String>) -> bool {
        let r = { let v = self.v(); gate::fill(t, &|n| have.get(n).cloned().or_else(|| self.value(v, n))) };
        match r { Ok((a, input)) => { self.go(a, input, false); true } Err(n) => { let t = match n.as_str() { "table" => "Choose a table on the left first.".into(), x if have.contains_key(x) => format!("{x} is empty: it is needed."), _ => "Choose a line first: this needs one of another kind, or there is none.".to_string() }; self.tell('✗', &t, C::Warn); false } }
    }
    pub fn act(&mut self, w: &'static W) {
        match w { W::Do(t) => { self.words_go(t, &HashMap::new()); } W::With(t, f, c) => self.with(t, f, Go::Words(c.to_string())), W::Fn(n) => self.named(n, HashMap::new()), W::Form(c, t) => match self.filled(t) { Ok((a, _)) => self.form(c, a), Err(_) => { let k = self.known(c); self.form(c, k) } } }
    }
    fn text(&mut self, title: &str, t: &str, go: Go) { self.over.push(Over::Text { title: title.into(), ed: Edit::lines(t), go }); self.dirty = true }
    fn pick(&mut self, title: &str, items: &[(&str, &str)], go: &'static str) { self.over.push(Over::Pick { title: title.into(), items: items.iter().map(|x| (x.0.into(), x.1.into())).collect(), on: 0, marks: None, go, note: String::new() }); self.dirty = true }
    fn chosen(&self) -> Vec<String> { let v = self.v(); let Some(st) = v.state() else { return vec![] }; st.page.left.iter().find_map(|b| if let B::T(t) = b { Some(st.chosen.iter().filter_map(|i| t.rows.get(*i)).map(|r| r.data.get("path").show()).collect()) } else { None }).unwrap_or_default() }
    fn to_tab(&mut self, i: usize) { if i < tabs(self.v().kind).len() { self.keep_path(); self.vm().tab = i; self.focus = Focus::Main; self.detail_at = None; self.dirty = true; self.load(); if self.v().kind == Kind::Keys || self.v().state().is_some_and(|x| !x.outs.is_empty()) { self.fill() } } }
    /// The file chosen in a file system stays chosen for the tabs Rights and Versions
    fn keep_path(&mut self) { if self.v().kind == Kind::Fs && self.v().tab == 0 { if let Some(p) = self.v().row().map(|r| r.data.get("path").show()) { if self.v().var("path") != p { let v = self.vm(); v.set("path", &p); for i in [1, 3] { if let Some(Some(s)) = v.states.get_mut(i) { s.outs.clear() } } } } } }
    fn fresh(&mut self) { self.serial += 1; let n = self.serial; let v = self.vm(); v.serial = n; v.states.iter_mut().for_each(|x| *x = None); v.side_outs.clear(); v.rows = Default::default(); self.detail_at = None; self.load() }
    fn set_go(&mut self, k: &str, w: &str) { self.vm().set(k, w); let t = self.v().tab; self.vm().states[t] = None; self.load() }
    pub fn row_words(&self) -> Vec<String> { let v = self.v(); let mut o = vec![v.var("file").to_string()]; if !v.var("table").is_empty() { if !v.var("db").is_empty() { o.extend(["--db".into(), v.var("db").into()]) } o.extend(["-t".into(), v.var("table").into()]) } o }
    fn may_edit(&mut self) -> bool { let v = self.v(); let t = if !matches!(v.kind, Kind::Db | Kind::Table) { "The rows of a set are changed with u in the tab Files; those of a dataset by adding files." } else if !v.rows.before.is_empty() { "This is the table as it was: it cannot be changed." } else { return true }; self.tell('✗', t, C::Warn); false }

    /// What belongs to the interface itself. `h`: what was typed for it
    pub fn named(&mut self, n: &'static str, h: HashMap<String, String>) {
        let get = |k: &str| h.get(k).cloned().unwrap_or_default(); let asked = !h.is_empty(); let data = self.v().row().map(|r| r.data.clone()).unwrap_or(J::Null); let path = data.get("path").show();
        match n {
            "open" => if !path.is_empty() { if data.get("name").show() == ".." { let p = self.v().path.clone(); let up = std::path::Path::new(if p.is_empty() { "." } else { &p }).join(".."); let up = std::fs::canonicalize(&up).map(|x| x.to_string_lossy().trim_start_matches(r"\\?\").to_string()).unwrap_or(p); self.open(&up) } else { let k = data.get("kind").show(); if k == "key" { self.tell('·', "A key: it is named where a file is sealed, signed or sent.", C::Mid) } else { self.open(&path) } } },
            "new" => if !asked { self.pick("Something new", &[("database", "tables, documents, keys and programs in one file"), ("table", "a table file out of CSV, JSON lines, Excel .."), ("dataset", "a folder of files as one table"), ("partitions", "a table cut into many files"), ("archive", "a folder as one small file"), ("file system", "folders and files inside one file, with rights"), ("keys", "NAME.key for you, NAME.pub for everybody")], "new") } else { let d = self.v().path.clone(); let at = |n: &str| if d.is_empty() || d == "." { n.to_string() } else { format!("{d}/{n}") }; match get("pick").as_str() { "database" => self.form("init", vec![at("new.vcol")]), "table" => self.form("import", vec![]), "dataset" => self.with("A dataset: a folder, and the first files in it", &[("dir", "Folder", ""), ("files", "Files, named from the folder on", "")], Go::Words("dataset {dir} add {w:files}".into())), "partitions" => self.form("partitions", view::words(&["add", &at("new.ptn.lku")])), "archive" => self.named("pack", HashMap::new()), "file system" => self.with("A new file system", &[("name", "New file", &at("files.vcol")), ("mode", "Rights as", "linux|mask8|mask16")], Go::Words("fs {name} make --mode {mode}".into())), _ => self.form("keygen", vec![]) } },
            "pack" => self.with("A folder as one small file; it is proved before the file is there", &[("dir", "Folder", ""), ("to", "New file", ""), ("sha", "A SHA-256 for every file", "[ ]"), ("lepton", "JPEG a fifth smaller, slower to unpack", "[ ]"), ("owners", "Keep owners", "[ ]")], Go::Words("archive {to} pack {dir} [--sha256{?sha}] [--lepton{?lepton}] [--owners{?owners}]".into())),
            "import" => { let k = data.get("kind").show(); self.form("import", if k == "can be imported" { vec![gate::path(&path)] } else { vec![] }) }
            "choose" => { let n = self.v().row().is_some(); if let Some(st) = self.vm().state_mut() { let i = st.cur[st.part]; if n && !st.chosen.remove(&i) { st.chosen.insert(i); } } self.step(1) }
            "join" => { let c = self.chosen(); if c.len() < 2 { self.tell('·', "Choose two files or more with Space first.", C::Mid) } else if !asked { self.pick("Join the chosen files", &[("merge", "one table with the rows of all: they need the same columns"), ("pack", "one plain file with a table for each"), ("partitions pack", "a set: large tables, only the files that are needed are read")], "join") } else { let p = get("pick"); let mut w: Vec<String> = c.iter().map(|x| gate::path(x)).collect(); if p == "partitions pack" { let mut a = view::words(&["pack", "new.ptn.lku"]); a.append(&mut w); self.form("partitions", a) } else { w.insert(0, "all.vcol".into()); self.form(&p, w) } } }
            "diff" => { let c = self.chosen(); if c.len() == 2 { self.go(view::words(&["diff", &gate::path(&c[0]), &gate::path(&c[1]), "--json"]), None, false) } else { self.with("What is different", &[("a", "One", "{.path}"), ("b", "Other", "")], Go::Words("diff {a} {b} --json".into())) } }
            "safety" => { let p = if self.v().kind == Kind::Folder { path } else { self.v().path.split('@').next().unwrap_or("").into() }; if !p.is_empty() && !std::path::Path::new(&p).is_dir() { self.push(Kind::Safety, &p); self.load() } }
            "branches" => { let p = self.v().path.split('@').next().unwrap_or("").to_string(); if std::path::Path::new(&format!("{}.ver.lku", p.strip_suffix(".vcol").unwrap_or(&p))).is_file() { self.push(Kind::Ver, &p); self.load() } else { self.with("This file has no branches yet: version 1 becomes main", &[("note", "Note", "")], Go::Words("ver {file} init [-m {note}]".into())) } }
            "password" => { let p = get("path"); self.secret.insert(gate::path(&p), get("password")); self.push(Kind::Table, &p); self.load() }
            "seal" | "hide" => { let hide = n == "hide"; if !asked { let f = self.v().path.clone(); let to = format!("{f}x"); if hide { self.with("Encrypt into a new file", &[("to", "New file", &to), ("key", "Your key", ""), ("who", "Who can open it: public keys", ""), ("note", "Note, readable by all", ""), ("password", "Or a password, 14 characters or more", "")], Go::Named("hide")) } else { self.with("Everybody can read it, every change is found", &[("key", "Your key", ""), ("note", "Note, readable by all", ""), ("password", "Or a password, 14 characters or more", "")], Go::Named("seal")) } if let Some(Over::With { fields, .. }) = self.over.last_mut() { if let Some(x) = fields.last_mut() { x.kind = Sort::Secret } } } else { let mut a = view::words(&["seal", self.v().var("file")]); if hide { a.push(get("to")); a.push("--hide".into()); for w in run::words(&get("who")).unwrap_or_default() { a.extend(["--to".into(), w]) } } for (k, o) in [("key", "--key"), ("note", "--note")] { if !get(k).is_empty() { a.extend([o.into(), get(k)]) } } let mut i = None; if get("key").is_empty() { if get("password").is_empty() { self.tell('✗', "A key or a password is needed", C::Warn); return } a.extend(view::words(&["--password-file", "-"])); i = Some(format!("{}\n", get("password"))) } self.go(a, i, false) } }
            // --- versions
            "version" => { if data.get("version").null() { return } let p = format!("{}@{}", self.v().path, data.get("version").text()); self.open_like(&p, &p) }
            "work" => { let v = self.v(); let b = v.var("branch").to_string(); let j = v.side_outs.first().and_then(|x| x.as_ref()).map(|x| view::all(&x.out)).unwrap_or_default(); let own = j.iter().find(|x| x.get("name").show() == b).map(|x| x.get("work").show()).unwrap_or_default(); let p = v.path.clone(); if own.is_empty() || own == view_base(&p) || own == p { self.open_like(&p, &p) } else { self.open_like(&format!("{p}@{b}"), &format!("{p}@{b}:work")) } }
            "compare" => if !asked { let (a, b) = (self.v().var("a").to_string(), if data.get("version").null() || self.v().tab != 0 { self.v().var("b").to_string() } else { data.get("version").text() }); self.with("Compare: branches, labels, numbers, dev~1", &[("a", "One", &a), ("b", "Other", &b)], Go::Named("compare")) } else { self.vm().set("a", &get("a")); self.vm().set("b", &get("b")); self.vm().states[2] = None; self.to_tab(2) },
            // --- folders inside
            "inside" => { let k = data.get("kind").show(); if path.is_empty() { return } if k == "folder" { self.vm().set("dir", &path); self.fresh() } else { let f = self.v().var("file").to_string(); let c = if self.v().kind == Kind::Fs { "fs" } else { "archive" }; self.go(view::words(&[c, &f, "cat", &path]), None, false) } }
            "up" => { let d = self.v().var("dir").to_string(); if d.is_empty() || d == "/" { self.back() } else { let p = view::parent(&d); let p = if p.is_empty() && self.v().kind == Kind::Fs { "/".into() } else { p }; self.vm().set("dir", &p); self.fresh() } }
            "hunt" => if !asked { let (n, t) = (self.v().var("names").to_string(), self.v().var("text").to_string()); self.with("Search in the archive", &[("text", "A text in all files", &t), ("names", "Names, like **/*.md", &n)], Go::Named("hunt")) } else { self.vm().set("names", &get("names")); self.set_go("text", &get("text")) },
            "delete" => { let r = if data.get("kind").show() == "folder" { "fs {file} rm {.path} --recursive" } else { "fs {file} rm {.path}" }; self.words_go(r, &h); }
            "as" => if !asked { self.with("See everything as this user; empty: as yourself", &[("as", "User", "{.name}")], Go::Named("as")) } else { let w = get("as"); self.vm().set("as", &w); self.vm().set("who", &w); self.fresh(); self.to_tab(0) },
            "who" => if !asked { self.with("Why may they, or why not?", &[("who", "User", "{who}")], Go::Named("who")) } else { let w = get("who"); self.set_go("who", &w) },
            "ids" => if !asked { self.with("Which files have these rows?", &[("ids", "Ids", "7,9000")], Go::Named("ids")) } else { let w = get("ids"); self.set_go("ids", &w) },
            "host" => if !asked { self.with("Connect to a server", &[("host", "Address, host:port", "{host}"), ("key", "Your key, NAME.key", "{key}"), ("server", "Its public key or fingerprint", "{server}")], Go::Named("host")) } else { for k in ["host", "key", "server"] { let w = get(k); self.vm().set(k, &w) } self.fresh() },
            "now" => { self.vm().set("state", ""); self.fresh() }
            "history" => if !asked { self.with("Only these entries", &[("who", "Person", "{who}"), ("kind", "What: append, update ..", "{kind}"), ("from", "From (UTC)", "{from}"), ("to", "To (UTC)", "{to}")], Go::Named("history")) } else { for k in ["who", "kind", "from", "to"] { let w = get(k); self.vm().set(k, &w) } let t = self.v().tab; self.vm().states[t] = None; self.load() },
            "rules" | "note" => { let i = if n == "rules" { 2 } else { 3 }; let t = self.v().state().and_then(|x| x.outs.get(i).cloned().flatten()).map(|x| x.out).unwrap_or_default(); let t = crate::json::parse(t.trim()).map(|j| j.pretty()).unwrap_or("{\n  \n}".into()); let c = format!("{n} {{file}} {{T}} -f - <{{text}}"); self.text(if n == "rules" { "Rules of the table, as JSON: keys, checks, defaults. What is here replaces all of them" } else { "Note of the table, a JSON object" }, &t, Go::Words(c)) }
            "write" => { let q = self.v().var("programs").to_string(); if q.is_empty() { return } self.text(&format!("Commands for {q}; they run later, with r"), "", Go::Words("write {programs} --add -f - <{text}".into())) }
            "program" => { let t = self.v().var("table").to_string(); let q = &mut self.vm().query; q.kind = 0; q.text[0] = Edit::lines(&format!("CREATE TRIGGER name\nAFTER UPDATE ON {}\nFOR EACH ROW BEGIN\n  \nEND", if t.is_empty() { "a_table" } else { &t })); self.to_tab(2) }
            // --- jobs, settings
            "job" => { let i = data.int() as usize; if let Some(j) = self.jobs.get(i) { let t = if j.state == JobState::Done { format!("{}\n{}", j.out.out, j.out.err) } else { self.tail(j.id).join("\n") }; let title = format!("vcol {}", self.shown(&j.change.args)); self.over.push(Over::Show { title, left: view::content(if t.trim().is_empty() { "It has said nothing yet." } else { &t }, 5000), cur: 0, top: 0, right: 0 }) } }
            "stop" => { let i = data.int() as usize; if let Some(j) = self.jobs.get_mut(i) { if j.state == JobState::Waits { j.state = JobState::Done; j.out.stopped = true } else if j.state == JobState::Runs { let id = j.id; self.run.stop(id) } } self.fill() }
            "help find" if !asked => self.with("Only lines with this word; empty: all", &[("find", "Word", "")], Go::Named("help find")),
            "help press" | "help form" | "help text" | "help find" => self.help_named(n, h.get("find").cloned()),
            "defaults" => { self.set.defaults(); crate::term::set_mouse(self.set.mouse && !self.is_plain); self.side = None; self.looks(); self.fill(); self.tell('·', "All settings are as in the beginning.", C::Mid) }
            "setting" | "settings back" => { if let Some(i) = self.v().state().map(|x| x.cur.first().copied().unwrap_or(0)) { self.set.turn(i, if n == "setting" { 1 } else { -1 }); if i == crate::settings::LEFT { self.side = None } crate::term::set_mouse(self.set.mouse && !self.is_plain); self.looks(); self.fill() } }
            "leave" => match get("pick").as_str() { "stay" | "" => {} "wait" => self.with("wait", &[], Go::Named("wait")), _ => { self.stop_all(); self.end = true } },
            "find" => { let t = get("text"); if t.is_empty() { return } self.past.find = t; self.past.at = None; self.find_next(false) }
            "places" => match get("pick").as_str() { "files" => { self.views.truncate(1); self.again(); self.load() } "recent" => self.recent(), "network" => self.place(Kind::Network), "jobs" => self.place(Kind::Jobs), "add-ons" => self.place(Kind::Addons), "help" => self.help_tab(0), "commands" => self.help_tab(2), "how to" => self.help_tab(3), "settings" => self.help_tab(view::SETTINGS_TAB), _ => {} },
            // --- rows
            _ => self.row_act(n, &h),
        }
        self.dirty = true
    }
    fn open_like(&mut self, file: &str, at: &str) { let db = std::fs::File::open(file.split('@').next().unwrap_or("")).is_ok() && self.v().var("inner") == "db"; let v = self.push(if db { Kind::Db } else { Kind::Table }, file); v.set("at", at); self.load() }
    pub fn help_tab(&mut self, i: usize) { self.over.clear(); self.place(Kind::Keys); self.to_tab(i) }
    pub fn refill(&mut self) { self.fill() }
    fn place(&mut self, k: Kind) { if self.v().kind == k { return } self.push(k, ""); self.load() }
    fn row_act(&mut self, n: &'static str, h: &HashMap<String, String>) {
        let get = |k: &str| h.get(k).cloned().unwrap_or_default(); let asked = !h.is_empty(); let r = &self.v().rows; let col = r.cols.get(r.col).cloned().unwrap_or_default(); let here = r.here().cloned(); let cell = here.as_ref().and_then(|x| x.1.get(r.col).cloned()).unwrap_or(J::Null); let number = here.as_ref().and_then(|x| x.0);
        let list = |r: &rows::Rows| if r.chosen.is_empty() { number.map(|n| n.to_string()).unwrap_or_default() } else { r.chosen.iter().map(|x| x.to_string()).collect::<Vec<_>>().join(",") };
        match n {
            "undo" => self.take_back(),
            "edit" => { if !self.may_edit() { return } let Some(i) = number else { self.tell('·', "There is no row here.", C::Mid); return };
                if !asked { self.with(&format!("{col}, row {i}"), &[("value", "New value", ""), ("null", "null, no value at all", "[ ]")], Go::Named("edit")); if let Some(Over::With { fields, .. }) = self.over.last_mut() { fields[0].val = Edit::new(&cell.show()); if cell.null() { fields[1].val = Edit::new("x") } } return }
                let null = !get("null").is_empty(); let new = get("value"); self.past.value = Some((new.clone(), null)); if (null && cell.null()) || (!null && !cell.null() && new == cell.show()) { self.tell('·', "It is the same as before.", C::Mid); return }
                let json = matches!(cell, J::Arr(_) | J::Obj(_)); let one = |v: &str, null: bool| if null { format!("{col}:=null") } else if json { format!("{col}:={v}") } else { format!("{col}={v}") }; let mut a = vec!["set".to_string()]; let w = self.row_words(); a.extend(w.clone()); let mut b = a.clone(); a.push(one(&new, null)); b.push(one(&cell.show(), cell.null())); for x in [&mut a, &mut b] { x.extend(["--row".into(), i.to_string()]) }
                self.check(Change { args: a, back: Some(b), ..Change::default() }) }
            "repeat" => { let Some((t, null)) = self.past.value.clone() else { self.tell('·', "Change a value with e first; then . gives the same value to the cell where you are.", C::Mid); return }; self.row_act("edit", &HashMap::from([("value".to_string(), t), ("null".to_string(), if null { "x".to_string() } else { String::new() })])) }
            "drop" => { if !self.may_edit() { return } let l = list(&self.v().rows); if l.is_empty() { return } let mut a = vec!["rm".to_string()]; a.extend(self.row_words()); a.extend(["--row".into(), l]); if self.v().rows.chosen.is_empty() { self.check(Change { args: a, ..Change::default() }) } else { self.go(a, None, false) } }
            "add" => { if !self.may_edit() { return } let c = self.v().rows.cols.clone(); if c.is_empty() { self.tell('·', "The columns are not known: the table has no rows. i adds from a file, or INSERT in Query.", C::Mid); return } if !asked { let f: Vec<(&str, &str, &str)> = c.iter().map(|x| (x.as_str(), x.as_str(), "")).collect(); self.with("A new row; what is empty becomes null", &f, Go::Named("add")); return }
                let like: Vec<J> = (0..c.len()).map(|i| self.v().rows.rows.iter().map(|x| x.1.get(i).cloned().unwrap_or(J::Null)).find(|x| !x.null()).unwrap_or(J::Null)).collect(); let mut o = vec![]; for (k, l) in c.iter().zip(like) { let t = get(k); if t.is_empty() { continue } let v = match l { J::Str(_) | J::Null => J::Str(t), _ => crate::json::parse(&t).unwrap_or(J::Str(t)) }; o.push((k.clone(), v)) } let mut a = vec!["append".to_string()]; let mut w = self.row_words(); let f = w.remove(0); a.extend([f, "-".into()]); a.extend(w); a.extend(["--from".into(), "jsonl".into()]); self.go(a, Some(J::Obj(o).text() + "\n"), false) }
            "append" => { let w = self.row_words(); self.form("append", w) }
            "mark" => { if let Some(i) = number { let r = &mut self.vm().rows; if !r.chosen.remove(&i) { r.chosen.insert(i); } let c = r.cur + 1; r.go(c) } self.load() }
            "value" => { if here.is_none() { return } if self.v().kind == Kind::Parts || self.v().kind == Kind::Dataset || number.is_none() { let left = view::content(&if let J::Str(x) = &cell { x.clone() } else { cell.pretty() }, 5000); self.over.push(Over::Show { title: col, left, cur: 0, top: 0, right: 0 }) } else { let v = self.v(); let mut a = vec!["get".to_string(), v.var("at").into()]; a.extend(self.row_words().into_iter().skip(1)); a.extend(["-c".into(), col, "--row".into(), number.unwrap_or(0).to_string()]); if !v.rows.before.is_empty() { a.extend(["--at".into(), v.rows.before.clone()]) } self.go(a, None, false) } }
            "filter" => { if !asked && matches!(self.v().kind, Kind::Parts | Kind::Dataset) { let old = self.v().rows.only.clone(); self.over_key_w(); if let Some(Over::With { fields, .. }) = self.over.last_mut() { if old.is_empty() && !col.is_empty() { let c = rows::plain_name(&col); fields[0].val = Edit::new(&if cell.null() { format!("{c} is null") } else if matches!(cell, J::Arr(_) | J::Obj(_)) { format!("{c} ") } else { format!("{c} = {}", rows::literal(&cell)) }) } } return }
                if !asked { let sql = self.v().rows.name.clone(); let items = vec![("text".to_string(), "write the condition: total > 5 and city is not null".to_string())]; self.over.push(Over::Pick { title: format!("Only rows where {col} is ..   Space chooses, Enter uses it"), items, on: 0, marks: None, go: "filter", note: col.clone() });
                    if !sql.is_empty() && sql != "\0" { let q = |x: &str| format!("\"{}\"", x.replace('"', "\"\"")); let mut a = view::words(&["sql", self.v().var("at"), "--read-only", "--json"]); if !self.v().var("db").is_empty() { a.extend(["--db".into(), self.v().var("db").into()]) } a.push(format!("SELECT {} AS v, count(*) AS n FROM {} GROUP BY {} ORDER BY n DESC LIMIT 40", q(&col), q(&sql), q(&col))); self.begin(&a, None, Tag::Values(col)); } }
                else if let Some(t) = h.get("only") { self.only(t.clone()) } }
            "sort" => { if !self.v().rows.before.is_empty() { self.tell('✗', "A table as it was cannot be sorted.", C::Warn); return } let c = self.v().rows.cols.clone(); let now = self.v().rows.sort.clone(); let items = c.iter().map(|x| (x.clone(), now.iter().position(|y| &y.0 == x).map(|i| format!("{} {}", i + 1, if now[i].1 { "largest first" } else { "smallest first" })).unwrap_or_default())).collect(); let on = self.v().rows.col; self.over.push(Over::Pick { title: "Sort   Space: up, down, not".into(), items, on, marks: None, go: "sort", note: String::new() }) }
            "goto" => if !asked { self.with("Go to row", &[("n", "Number", "")], Go::Named("goto")) } else { let i = get("n").replace(',', "").trim().parse().unwrap_or(0); self.vm().rows.go(i); self.load() },
            "copy" => { let t = if self.v().rows.chosen.is_empty() { cell.show() } else { let r = &self.v().rows; r.rows.iter().filter(|x| x.0.is_some_and(|n| r.chosen.contains(&n))).map(|x| x.1.iter().map(|y| y.show()).collect::<Vec<_>>().join("\t")).collect::<Vec<_>>().join("\n") }; self.copy(&t) }
            "export" => { let mut w = self.row_words(); w[0] = self.v().var("at").into(); w.insert(1, String::new()); w.remove(1); if !self.v().rows.only.is_empty() { w.extend(["-w".into(), self.v().rows.only.clone()]) } self.form("export", w) }
            "scope" => { let l = list(&self.v().rows); let mut a: HashMap<String, String> = HashMap::new(); a.insert("rows".into(), l); let r = a["rows"].clone(); let c = col.clone(); self.with("Rows and columns with versions of their own", &[("name", "Name", ""), ("rows", "Rows", &r), ("cols", "Columns", &c)], Go::Words("scope {file} {name} {T} [--row {rows}] [-c {cols}]".into())) }
            "whose" => { let p = self.v().path.split('@').next().unwrap_or("").to_string(); let Some(i) = number else { return }; if !std::path::Path::new(&format!("{}.ver.lku", p.strip_suffix(".vcol").unwrap_or(&p))).is_file() { self.tell('·', "Only a file with branches knows that. The tab History knows who changed what.", C::Mid); return } let mut a = view::words(&["ver", &p, "who"]); if let Some((_, b)) = self.v().path.split_once('@') { a.push(b.into()) } if !self.v().var("table").is_empty() { a.extend(["-t".into(), self.v().var("table").into()]) } a.extend(["-c".into(), col, "--row".into(), i.to_string()]); self.go(a, None, false) }
            "before" => { let d = self.v().row().map(|r| r.data.get("version").show()).unwrap_or_default(); if d.is_empty() { return } let (k, p) = (self.v().kind, self.v().path.clone()); let vars = self.v().vars.clone(); let v = self.push(k, &p); v.vars = vars; v.rows.before = d; self.load() }
            _ => {}
        }
        self.dirty = true
    }
    /// The rows are read anew from the first one on; who still reads the old ones stops
    pub fn anew(&mut self) { if let Some(id) = self.v().rows.wait { self.run.stop(id) } let r = &mut self.vm().rows; r.again(); r.cur = 0; r.top = 0; self.load() }
    pub fn only(&mut self, t: String) { self.vm().rows.only = t; self.anew() }
    pub fn copy(&mut self, t: &str) { self.said_to_terminal += &format!("\x1b]52;c;{}\x07", base64(t.as_bytes())); self.tell('✓', &format!("copied: {}", crate::grid::cut(t.lines().next().unwrap_or(""), 60)), C::Mid) }
    /// Before one row is changed: is it still the row that is on the screen? Another program may have been faster
    fn check(&mut self, c: Change) { if self.mode == Mode::Look { self.change(c); return } let Some(i) = c.args.iter().position(|x| x == "--row").and_then(|k| c.args.get(k + 1)).cloned() else { return }; let mut a = view::words(&["cat", self.v().var("file")]); a.extend(self.row_words().into_iter().skip(1)); a.extend(view::words(&["--number", "--skip", &i, "--rows", "1", "--json"])); self.begin(&a, None, Tag::Check(c)); }
    fn checked(&mut self, c: Change, o: Out) {
        let n: i64 = c.args.iter().position(|x| x == "--row").and_then(|k| c.args.get(k + 1)).and_then(|x| x.parse().ok()).unwrap_or(-1); let now: Vec<J> = view::all(&o.out).first().map(|x| x.obj().iter().skip(1).map(|y| y.1.clone()).collect()).unwrap_or_default(); let old = self.v().rows.rows.iter().find(|x| x.0 == Some(n)).cloned();
        let Some((_, old)) = old else { return }; if o.code > 1 { self.fail(&c.args, &o); return } if now != old { self.tell('✗', "The row is no longer what is on the screen: another program changed it. It was read anew; look again.", C::Warn); self.again(); self.load(); return }
        let edit = c.args[0] == "set"; let r = &self.v().rows; let (col, was) = (r.cols.get(r.col).cloned().unwrap_or_default(), old.get(r.col).cloned().unwrap_or(J::Null)); let set = c.args.iter().find(|x| x.starts_with(&col) && x.contains('=')).cloned().unwrap_or_default(); self.change(c);
        if let Some(a) = &mut self.asked { a.lines = if edit { let to = set[col.len()..].trim_start_matches(':').trim_start_matches('=').to_string(); vec![vec![s("1 row would be changed   ", C::Warn), s(format!("{col}  "), C::Mid), s(format!(" {} ", crate::grid::cut(&view::value(&was).0, 40)), C::OnGone), s(" → ", C::Dim), s(format!(" {} ", crate::grid::cut(&to, 40)), C::OnAdded)]] } else { vec![vec![s("1 row would be deleted   ", C::Warn), s(crate::grid::cut(&old.iter().map(|x| view::value(x).0).collect::<Vec<_>>().join(", "), 80), C::OnGone)]] } }
    }
    pub fn run_query(&mut self, plan: bool) { let v = self.v(); let kind = v.query.kind; if v.query.text[kind].t.is_empty() { let t = v.query.first(v); self.vm().query.text[kind] = Edit::lines(&t) } let v = self.v(); let q = &v.query; let t = q.text[kind].text(); let a = q.command(v, plan); if a.is_empty() || q.wait.is_some() { return } if v.query.places() > v.query.values.len() { let n = v.query.places(); self.vm().query.values.resize(n, Edit::default()); self.vm().query.on = 1; self.dirty = true; return } let q = &mut self.vm().query; q.said.clear(); self.remember_query(kind, &t); self.go(a, None, true) }

    // -------------------------------------------------------------- moving
    pub fn step(&mut self, by: i64) {
        self.dirty = true;
        match self.focus { Focus::Side => { let v = self.vm(); let n = v.side.len(); if n > 0 { v.side_cur = (v.side_cur as i64 + by).clamp(0, n as i64 - 1) as usize } } _ => match self.tab().look {
            How::Rows => { let r = &mut self.vm().rows; let c = r.cur.saturating_add(by); r.go(c); self.load() }
            How::Query => { let q = &mut self.vm().query; let n = q.page.left.iter().map(|b| if let B::T(t) = b { t.rows.len() } else { 1 }).sum::<usize>(); q.cur = (q.cur as i64).saturating_add(by).clamp(0, n.saturating_sub(1) as i64) as usize }
            How::Page => { if let Some(st) = self.vm().state_mut() { let n: Vec<usize> = st.page.left.iter().filter_map(|b| if let B::T(t) = b { Some(t.rows.len()) } else { None }).collect(); if n.is_empty() { return } let p = st.part; let c = st.cur[p] as i64 + by;
                // from the end of one table into the next one
                if by.abs() == 1 && c < 0 { if let Some(q) = (0..p).rev().find(|q| n[*q] > 0) { st.part = q; st.cur[q] = n[q] - 1 } } else if by.abs() == 1 && c >= n[p] as i64 { if let Some(q) = (p + 1..n.len()).find(|q| n[*q] > 0) { st.part = q; st.cur[q] = 0 } } else { st.cur[p] = c.clamp(0, n[p].saturating_sub(1) as i64) as usize } } self.settle() }
        } }
    }
    /// The right side follows when the choice stands still for a moment
    pub fn settle(&mut self) {
        let Some(d) = self.tab().detail else { return }; let v = self.v(); let (Some(r), Some(st)) = (v.row(), v.state()) else { return }; let of = format!("{}:{}", st.cur[st.part], r.data.text()); if st.of == of { return }
        if (d.0)(v, &r.data).is_some() { if self.detail_at.as_ref().map(|x| &x.1) != Some(&of) { self.detail_at = Some((Instant::now() + Duration::from_millis(120), of)) } } else { let x = (d.1)(v, &r.data, &Out::default()); if let Some(st) = self.vm().state_mut() { st.of = of; st.detail = x } self.dirty = true }
    }
    /// Called now and then; says how long it may wait until the next time
    pub fn tick(&mut self) -> Duration {
        if self.views.is_empty() { return Duration::from_millis(200) } self.settle();
        if self.detail_at.as_ref().is_some_and(|x| x.0 <= Instant::now()) { let of = self.detail_at.take().map(|x| x.1).unwrap_or_default(); if let (Some(d), Some(r)) = (self.tab().detail, self.v().row()) { if let Some(a) = (d.0)(self.v(), &r.data) { let serial = self.v().serial; if let Some(st) = self.vm().state_mut() { st.of = of.clone(); st.detail.clear() } self.begin(&a, None, Tag::Detail(serial, of)); self.dirty = true } } }
        if self.runs() > 0 && self.v().kind == Kind::Jobs { self.fill() } else if self.runs() > 0 || self.read_far().is_some() { self.dirty = true }
        if self.detail_at.is_some() { Duration::from_millis(40) } else if self.runs() > 0 { Duration::from_millis(500) } else { Duration::from_millis(250) }
    }
    pub fn back(&mut self) { if self.views.len() > 1 { let k = self.v().kind; if let Some(v) = self.views.pop() { if k != Kind::Keys { self.ahead.push(v); if self.ahead.len() > 10 { self.ahead.remove(0); } } } self.focus = Focus::Main; self.detail_at = None; self.dirty = true; if k != Kind::Keys && self.v().state().is_some_and(|x| x.outs.is_empty()) { self.load() } else { self.load(); self.fill() } } else { self.tell('·', "Ctrl+Q ends the program.", C::Mid) } }
    /// Forward again, to the screen that Esc left
    fn forward(&mut self) { let Some(mut v) = self.ahead.pop() else { self.tell('·', "There is no screen to go forward to.", C::Mid); return }; self.serial += 1; v.serial = self.serial; v.states.iter_mut().flatten().for_each(|x| x.outs.clear()); v.side_outs.clear(); v.rows.again(); v.query.wait = None; self.views.push(v); self.focus = Focus::Main; self.detail_at = None; self.dirty = true; self.load() }
    pub fn options(&mut self, c: &str) { let a = if let Some(w) = c.strip_prefix("ver ") { view::words(&["ver", "x", w, "--help"]) } else { view::words(&["help", c]) }; self.begin(&a, None, Tag::Options(c.into())); }
    pub fn find_whole(&mut self, a: &[String], serial: u64, t: String) { let id = self.begin(a, None, Tag::Found(serial, t)); self.front = Some(id) }
    /// Where letters are typed just now, below any window
    fn typing(&mut self) -> Option<&mut Edit> { if self.focus == Focus::Line { return Some(&mut self.line) } if self.focus != Focus::Main || self.tab().look != How::Query { return None } let q = &mut self.vm().query; let i = q.kind; if q.on == 0 { Some(&mut q.text[i]) } else { q.values.get_mut(q.on - 1) } }
    pub fn side_open(&self) -> bool { !self.v().side.is_empty() && self.side.unwrap_or(match self.set.left { 1 => true, 2 => false, _ => self.wide >= 100 }) }
    fn enter_side(&mut self) { let Some((set, tab)) = self.v().side.get(self.v().side_cur).map(|x| (x.set.clone(), x.tab)) else { return }; if set.is_empty() && tab.is_none() { return } let v = self.vm(); let form = set.iter().find(|x| x.0 == "form").map(|x| x.1.clone()); for (k, w) in &set { v.set(k, w) } if v.kind == Kind::Ver && tab.is_none() { let b = v.var("branch").to_string(); if b != v.var("a") { v.set("b", &b) } } if let Some(t) = tab { v.tab = t } if form.as_deref() == Some("nosql") { let n = v.var("table").to_string(); let i = if n == "keys" { 2 } else { 1 }; v.query.kind = i; if i == 1 { v.query.text[1] = Edit::lines(&format!("db.{n}.find().limit(50)")) } } let q = std::mem::take(&mut self.vm().query); self.fresh(); self.vm().query = q; self.focus = Focus::Main }
    fn leave(&mut self) { if self.runs() == 0 { self.end = true } else { let n = self.runs(); let t = format!("Leave? {}", view::plural(n as i64, "job") + if n == 1 { " runs" } else { " run" }); self.pick(&t, &[("stay", "go on here"), ("stop", "stop them and leave; an unfinished change leaves nothing behind")], "leave") } }

    // -------------------------------------------------------------- keys
    pub fn input(&mut self, i: Input) {
        self.dirty = true;
        match i {
            Input::Ground(c) => { self.ground = Some(c); self.look = self.set.look(self.ground); self.grid.forget() }
            Input::Paste(t) => match self.over.last_mut() { Some(Over::With { fields, on, .. }) => if matches!(fields[*on].kind, Sort::Text | Sort::Secret) { fields[*on].val.put(&t) }, Some(Over::Text { ed, .. }) => ed.put(&t), Some(Over::Commands { find, .. } | Over::Search { find, .. }) => find.put(&t), Some(Over::Form(f)) => { let s = f.seen(); if let Some(&k) = s.get(f.cur) { f.fields[k].val.put(&t) } } Some(_) => {} None => if self.focus == Focus::Line { self.line.put(&t) } else if self.asked.is_none() && self.tab().look == How::Query && self.focus == Focus::Main { let q = &mut self.vm().query; if q.on == 0 { q.text[q.kind].put(&t) } else if q.on - 1 < q.values.len() { q.values[q.on - 1].put(&t) } } },
            Input::Wheel(down, ..) => { let by = if down { 3 } else { -3 }; if let Some(Over::Show { cur, .. }) = self.over.last_mut() { *cur = (*cur as i64 + by).max(0) as usize } else if self.over.is_empty() { for _ in 0..3 { self.step(by.signum()) } } }
            Input::Click(x, y) => { if self.aim(x, y) { return } let Some(h) = self.hits.iter().rev().find(|h| h.0 == y && h.2 <= x && x < h.3 && h.1 == 0).map(|h| h.4) else { return }; match h { Hit::Bar(k) => self.key(k), Hit::Button(i) => { if let Some(b) = self.buttons().get(i).map(|b| b.1) { self.answered(b) } } Hit::Item(i) => { if let Some(Over::Pick { on, .. } | Over::Commands { on, .. } | Over::Search { on, .. }) = self.over.last_mut() { *on = i } } _ if !self.over.is_empty() || self.asked.is_some() => {} Hit::Tab(i) => self.to_tab(i), Hit::Side(i) => { self.vm().side_cur = i; self.focus = Focus::Side; self.enter_side() } Hit::Line => self.focus = Focus::Line, Hit::Mode => self.turn(), Hit::Row(p, i) => { self.focus = Focus::Main; if let Some(st) = self.vm().state_mut() { let same = st.part == p && st.cur[p] == i; st.part = p; st.cur[p] = i; if same { self.main(crate::keys::key(Code::Enter)) } } self.settle() } Hit::Cell(r, c) => { self.focus = Focus::Main; let v = &mut self.vm().rows; v.cur = r; v.col = c; self.load() } } }
            Input::Key(k) => self.key(k),
        }
    }
    /// A click into a text puts the cursor there. Only what lies on top counts
    fn aim(&mut self, x: usize, y: usize) -> bool {
        if self.asked.is_some() { return false } let Some(&(_, c, _, from, secret, spot)) = self.grid.spots.iter().rev().find(|p| p.0 == y && p.1 <= x + 1 && x < p.2) else { return false }; let col = x.saturating_sub(c);
        match (spot, self.over.last_mut()) {
            (Spot::Find, Some(Over::Commands { find, .. } | Over::Search { find, .. })) => find.aim(0, from, col, false), (Spot::Text(l), Some(Over::Text { ed, .. })) => ed.aim(l, from, col, false), (Spot::Sure, Some(Over::Sure { typed, .. })) => typed.aim(0, from, col, false),
            (Spot::With(k), Some(Over::With { fields, on, .. })) => { let Some(f) = fields.get_mut(k) else { return false }; *on = k; match f.kind { Sort::Check => f.val = Edit::new(if f.val.t.is_empty() { "x" } else { "" }), _ => f.val.aim(0, from, col, secret) } }
            (Spot::Form(k), Some(Over::Form(f))) => { let Some(&i) = f.seen().get(k) else { return false }; let x = &mut f.fields[i]; if x.long.starts_with('-') && x.meta.is_empty() { if f.cur == k { x.on = !x.on } } else if c > 0 { x.val.aim(0, from, col, false) } f.cur = k }
            (Spot::Line, None) => { self.focus = Focus::Line; self.line.aim(0, from, col, false) }
            (Spot::Query(l), None) => { self.focus = Focus::Main; let q = &mut self.vm().query; q.on = 0; let i = q.kind; q.text[i].aim(l, from, col, false) }
            (Spot::Value(i), None) => { self.focus = Focus::Main; let q = &mut self.vm().query; q.on = i + 1; if let Some(v) = q.values.get_mut(i) { v.aim(0, from, col, false) } }
            _ => return false,
        }
        true
    }
    fn looks(&mut self) { self.look = self.set.look(self.ground); if let Err(e) = self.set.save() { self.tell('✗', &format!("The settings cannot be kept: {e}"), C::Warn) } self.grid.forget(); self.dirty = true }
    /// The lines in tables on and off, for good
    fn lines(&mut self, w: &str) { let t = self.set.lines(w); self.tell('·', &format!("Tables: {t}. Ctrl+G, or: lines on, lines off, lines columns"), C::Mid); self.looks(); if self.v().kind == Kind::Keys { self.fill() } }
    fn turn(&mut self) { self.mode = match self.mode { Mode::Look => Mode::Ask, Mode::Ask => Mode::Change, Mode::Change => Mode::Look } }
    pub fn key(&mut self, k: Key) {
        self.dirty = true; let mut k = k;
        // h j k l and G as in vim, where nothing is typed; with Alt they are what they were
        if self.set.vim == 1 && !k.ctrl && self.asked.is_none() && (matches!(self.over.last(), Some(Over::Show { .. } | Over::Pick { .. })) || self.over.is_empty() && self.typing().is_none()) {
            if let Code::Char(c @ ('h' | 'j' | 'k' | 'l' | 'G')) = k.code { if k.alt { k.alt = false } else { k = crate::keys::key(match c { 'h' => Code::Left, 'j' => Code::Down, 'k' => Code::Up, 'l' => Code::Right, _ => Code::End }) } }
        }
        if k.ctrl { if let Code::Char(c) = k.code { match c { 'q' => { self.over.clear(); self.asked = None; self.leave(); return } 'l' => { self.grid.forget(); self.again(); self.load(); return } 'g' => { self.lines(""); return } 'c' => { if !self.stop() { self.tell('·', "Esc goes back, Ctrl+Q ends the program.", C::Mid) } return } _ => {} } } }
        if !self.over.is_empty() { self.over_key(k); return }
        if self.asked.is_some() { let b = self.buttons(); let n = b.len(); if let Some(a) = &mut self.asked { match k.code { Code::Left => a.on = (a.on + n - 1) % n, Code::Right | Code::Tab => a.on = (a.on + 1) % n, Code::Enter => { let c = b[a.on].1; self.answered(c) } Code::Esc => self.answered('n'), Code::Char(c) if b.iter().any(|x| x.1 == c) => self.answered(c), _ => {} } } return }
        match (k.code, k.ctrl, k.alt) {
            (Code::Tab, false, _) if k.shift => { self.turn(); return }
            (Code::Char('b'), true, _) => { let o = self.side_open(); self.side = Some(!o); if o && self.focus == Focus::Side { self.focus = Focus::Main } return }
            (Code::Char('o'), true, _) => { self.pick("Places", &[("files", "back to the first folder"), ("network", "files on other machines, and this one as a server"), ("jobs", "what runs, and what is done"), ("add-ons", "decoders and finders that you bring along"), ("help", "what the keys do"), ("commands", "all commands, with their options"), ("how to", "steps for the things people do most"), ("settings", "colours, lines, the bar of keys, how long old values are kept"), ("recent", "files that were open before; also Ctrl+E")], "places"); return }
            (Code::F(1), ..) => { self.help_tab(0); return }
            (Code::F(9), ..) => { self.help_tab(view::SETTINGS_TAB); return }
            (Code::Char('p'), true, _) => { self.over.push(Over::Commands { find: Edit::default(), on: 0 }); return }
            (Code::Char('z'), true, _) => { if let Some(e) = self.typing() { e.key(k); } else { self.take_back() } return }
            (Code::Char('f'), true, _) => { self.find_ask(); return }
            (Code::F(3), ..) => { self.find_next(k.shift); return }
            (Code::Char('r'), true, _) => { self.earlier(); return }
            (Code::Char('e'), true, _) if self.typing().is_none() => { self.recent(); return }
            (Code::Left, false, true) if self.typing().is_none() => { self.back(); return }
            (Code::Right, false, true) if self.typing().is_none() => { self.forward(); return }
            (Code::Char(c @ '1'..='9'), false, true) => { self.to_tab(c as usize - '1' as usize); return }
            (Code::Esc, ..) => { if self.stop() { return } if self.focus != Focus::Main { self.focus = Focus::Main } else if self.tab().look == How::Query && self.v().query.on != 3000 { self.vm().query.on = 3000 } else if self.tab().look == How::Rows && !(self.v().rows.only.is_empty() && self.v().rows.chosen.is_empty()) { if self.v().rows.chosen.is_empty() { self.only(String::new()) } else { self.vm().rows.chosen.clear() } } else { self.back() } return }
            _ => {}
        }
        if self.focus == Focus::Tabs {
            let (t, n) = (self.v().tab, tabs(self.v().kind).len());
            match k.code {
                Code::Left => { self.to_tab((t + n - 1) % n); self.focus = Focus::Tabs } Code::Right => { self.to_tab((t + 1) % n); self.focus = Focus::Tabs } Code::Home => { self.to_tab(0); self.focus = Focus::Tabs } Code::End => { self.to_tab(n - 1); self.focus = Focus::Tabs }
                Code::Char(c @ '1'..='9') => self.to_tab(c as usize - '1' as usize), Code::Down | Code::Enter | Code::Tab => self.focus = Focus::Main, Code::Up => {} _ => { self.focus = Focus::Main; self.main(k) }
            } return
        }
        match self.focus { Focus::Tabs => {} Focus::Line => self.line_key(k), Focus::Side => match k.code { Code::Up => self.step(-1), Code::Down => self.step(1), Code::PgUp => self.step(-15), Code::PgDn => self.step(15), Code::Home => self.step(-1 << 40), Code::End => self.step(1 << 40), Code::Enter | Code::Right => self.enter_side(), Code::Tab => self.focus = Focus::Main, _ => self.common(k) }, Focus::Main => self.main(k) }
    }
    /// Nothing is above the chosen line: Up goes on to the tabs
    fn at_top(&self) -> bool { if tabs(self.v().kind).len() < 2 { return false } match self.tab().look { How::Rows => self.v().rows.cur == 0, How::Query => self.v().query.on > 2000 && self.v().query.cur == 0, How::Page => self.v().state().is_none_or(|x| x.cur.iter().take(x.part + 1).all(|c| *c == 0)) } }
    fn common(&mut self, k: Key) { match k.code { Code::Char('/') => self.over.push(Over::Commands { find: Edit::default(), on: 0 }), Code::Char('?') => self.help_tab(0), Code::Char(':') => self.focus = Focus::Line, Code::Char('[') => { let t = self.v().tab; if t > 0 { self.to_tab(t - 1) } } Code::Char(']') => { let t = self.v().tab; self.to_tab(t + 1) } _ => {} } }
    fn main(&mut self, k: Key) {
        let look = self.tab().look; let page = self.height.saturating_sub(4).max(3) as i64;
        if look == How::Query && self.query_key(k) { return }
        match k.code {
            Code::Char('d') if k.ctrl => self.step((page / 2).max(1)), Code::Char('u') if k.ctrl => self.step(-(page / 2).max(1)),
            Code::Tab => self.focus = Focus::Line,
            Code::Up if self.at_top() => self.focus = Focus::Tabs,
            Code::Up => self.step(-1), Code::Down => self.step(1), Code::PgUp => self.step(-page), Code::PgDn => self.step(page), Code::Home => self.step(-1 << 40), Code::End => self.step(1 << 40),
            Code::Left | Code::Right if self.v().kind == Kind::Keys && self.v().tab == view::SETTINGS_TAB => self.named(if k.code == Code::Left { "settings back" } else { "setting" }, HashMap::new()),
            Code::Left | Code::Right if look == How::Rows => { let r = &mut self.vm().rows; let n = r.cols.len(); r.col = if k.code == Code::Left { r.col.saturating_sub(1) } else { (r.col + 1).min(n.saturating_sub(1)) } }
            Code::Left | Code::Right => { let l = k.code == Code::Left; if look == How::Query { let q = &mut self.vm().query; q.right = if l { q.right.saturating_sub(1) } else { q.right + 1 } } else if let Some(st) = self.vm().state_mut() { st.right = if l { st.right.saturating_sub(1) } else { st.right + 1 } } }
            _ => {
                if k.ctrl { return } let name = match k.code { Code::Enter => "Enter".to_string(), Code::Back => "Back".into(), Code::Char(' ') => "Space".into(), Code::Char(c) => c.to_string(), _ => return };
                if let Some(a) = self.tab().acts.iter().find(|a| a.key == name) { self.act(&a.what) } else if name == "y" { let t = self.v().row().map(|r| r.cells.iter().map(|c| c.0.clone()).collect::<Vec<_>>().join("\t")); if let Some(t) = t { self.copy(&t) } } else { self.common(k) }
            }
        }
    }
    /// `on`: 0 the text, 1.. the values for $1.., above 2000 the answer
    fn query_key(&mut self, k: Key) -> bool {
        let q = &mut self.vm().query; let vals = q.places().min(q.values.len());
        match k.code {
            Code::F(5) => { self.run_query(false); true } Code::Enter if k.ctrl || k.alt => { self.run_query(false); true } Code::F(6) => { if q.kind == 0 { self.run_query(true) } true } Code::F(7) => { q.all = !q.all; true } Code::F(4) => { q.kind = (q.kind + 1) % 4; q.on = 0; let t = self.v().var("table").to_string(); let q = &mut self.vm().query; if q.kind == 3 && q.text[3].t.is_empty() { q.text[3] = Edit::lines(&format!("{{\"do\": \"run\",{} \"steps\": [\n  {{\"do\": \"filter\", \"where\": \"[column] = 1\"}},\n  {{\"do\": \"formula\", \"name\": \"Tax\", \"formula\": \"=ROUND([column]*0.2, 2)\"}}\n]}}", if t.is_empty() { String::new() } else { format!(" \"table\": {},", J::Str(t).text()) })) } true }
            Code::Tab => { let past = q.on > 2000; q.on = if past { 0 } else if q.on < vals { q.on + 1 } else { 3000 }; if past { self.focus = Focus::Line } true }
            Code::Right if q.on == 0 && q.text[q.kind].t.is_empty() => { let v = self.v(); let (i, t) = (v.query.kind, v.query.first(v)); self.vm().query.text[i] = Edit::lines(&t); true }
            _ if q.on == 0 => { let i = q.kind; if !q.text[i].key(k) && k.code == Code::Up { self.focus = Focus::Tabs } true } _ if q.on <= vals => { let i = q.on - 1; if k.code == Code::Enter { self.run_query(false) } else { q.values[i].key(k); } true }
            Code::Enter => { let t = q.page.left.iter().find_map(|b| if let B::T(t) = b { t.rows.get(q.cur).map(|r| r.data.pretty()) } else { None }); if let Some(t) = t { self.over.push(Over::Show { title: "one row".into(), left: view::content(&t, 5000), cur: 0, top: 0, right: 0 }) } true }
            Code::Char('e') => { q.on = 0; true } Code::Char('y') => { let t = q.page.left.iter().find_map(|b| if let B::T(t) = b { t.rows.get(q.cur).map(|r| r.data.text()) } else { None }); if let Some(t) = t { self.copy(&t) } true }
            _ => false,
        }
    }
    fn line_key(&mut self, k: Key) {
        match k.code {
            Code::Enter => { let t = self.line.text(); match crate::past::before(&t, &self.said) { Some(Ok(x)) => { self.line = Edit::new(&x); self.tell('·', "Enter runs it.", C::Mid); return } Some(Err(e)) => { self.tell('✗', &e, C::Warn); return } None => {} } self.line = Edit::default(); self.focus = Focus::Main; self.typed(&t) }
            Code::Char('/') if self.line.t.is_empty() => self.over.push(Over::Commands { find: Edit::default(), on: 0 }), Code::Char('?') if self.line.t.is_empty() => self.help_tab(0),
            Code::Up | Code::Down => { let n = self.said.len(); if n == 0 { return } self.said_at = if k.code == Code::Up { self.said_at.saturating_sub(1) } else { (self.said_at + 1).min(n) }; self.line = Edit::new(self.said.get(self.said_at).map(|x| x.as_str()).unwrap_or("")) }
            Code::Right | Code::End if !k.ctrl && self.hint().is_some() => { let h = self.hint().unwrap_or_default(); self.line.put(&h) }
            Code::Char('.') if k.alt => if let Some(Ok(t)) = crate::past::before("!$", &self.said) { self.line.put(&t) },
            Code::Tab => if self.line.t.is_empty() { self.focus = if self.side_open() { Focus::Side } else { Focus::Main } } else { self.complete() },
            _ => { self.line.key(k); }
        }
    }
    /// A line that somebody typed
    pub fn typed(&mut self, t: &str) {
        let raw = t; let long = self.long(t.trim()); let t = long.trim(); if t.is_empty() { return } let w = match run::words(t) { Ok(w) => w, Err(e) => { self.tell('✗', &e, C::Bad); return } }; let secret = gate::quiet(&w); if !secret { self.remember(raw) } self.said_at = self.said.len();
        let mut w = w; if w[0] == "vcol" { w.remove(0); } let Some(f) = w.first().map(|x| x.trim_start_matches('/').to_string()) else { return }; w[0] = f.clone();
        match f.as_str() {
            "alias" => self.alias(t.split_once(' ').map_or("", |x| x.1)), "unalias" => self.unalias(t.split_once(' ').map_or("", |x| x.1)), "recent" => self.recent(), "forward" => self.forward(), "forget" => { self.past.forget(); self.said.clear(); self.said_at = 0; self.tell('✓', "Commands, queries and files from before are forgotten.", C::Good) }
            "settings" => self.help_tab(view::SETTINGS_TAB), "keys" => self.help_tab(1), "howto" => self.help_tab(3), "help" if w.len() == 1 && !self.is_plain => self.help_tab(2),
            "undo" => self.take_back(), "tui" => self.tell('·', "This is vcol tui.", C::Mid), "lines" => match w.get(1).map(|x| x.as_str()) { None => self.lines(""), Some(x @ ("on" | "off" | "columns")) => self.lines(x), _ => self.tell('✗', "lines on, lines off, or lines columns", C::Warn) }, "end" | "quit" | "exit" => self.leave(), "open" => match w.get(1) { Some(p) => { let p = p.clone(); self.open(&p) } None => self.tell('✗', "open what?", C::Warn) }, "back" => self.back(),
            "mode" => { match w.get(1).map(|x| x.as_str()) { Some("look") => self.mode = Mode::Look, Some("ask") => self.mode = Mode::Ask, Some("change") => self.mode = Mode::Change, _ => {} } let t = format!("Mode: {}.", match self.mode { Mode::Look => "look only, nothing can be changed", Mode::Ask => "ask first", Mode::Change => "change, done at once" }); self.tell('·', &t, C::Mid) }
            _ if self.commands.is_empty() || self.commands.iter().any(|c| c.name == f) => if w.len() == 1 && !matches!(f.as_str(), "help" | "version" | "mounts" | "ls" | "file") && !self.is_plain { let k = self.known(&f); self.form(&f, k) } else { self.go(w, None, false) },
            _ => { let near = self.commands.iter().filter(|c| c.name.starts_with(f.get(..1).unwrap_or("")) || c.name.contains(&f)).take(6).map(|c| c.name.clone()).collect::<Vec<_>>().join(", "); self.tell('✗', &format!("There is no command {f}.   {near}"), C::Warn) }
        }
    }
    pub fn found(&self, t: &str) -> Vec<(String, String, String)> {
        let t = t.trim().to_lowercase(); let mut o: Vec<(usize, String, String, String)> = vec![]; let rank = |n: &str, x: &str| if t.is_empty() { Some(3) } else if n == t { Some(0) } else if n.starts_with(&t) { Some(1) } else if n.contains(&t) { Some(2) } else if x.to_lowercase().contains(&t) { Some(3) } else { None };
        for c in &self.commands { if let Some(r) = rank(&c.name, &c.text) { o.push((r, c.name.clone(), c.text.clone(), c.group.clone())) } } for (w, x) in help::VER { let n = format!("ver {w}"); if t.is_empty() { continue } if let Some(r) = rank(&n, x).or(rank(w, x)) { o.push((r + 1, n, x.into(), "Versions".into())) } }
        for (n, x) in [("settings", "colours, lines, keys, mouse, how long old values are kept; also F9"), ("keys", "all keys of all screens; also F1"), ("howto", "steps for the things people do most"), ("recent", "files that were open before; also Ctrl+E"), ("alias", "your short names for commands"), ("forget", "clears the list of commands and files from before")] { if let (false, Some(r)) = (t.is_empty(), rank(n, x)) { o.push((r, n.into(), x.into(), "This program".into())) } }
        for (n, x) in &self.past.names { if let Some(r) = rank(n, x) { o.push((r, n.clone(), format!("your own: {x}"), "This program".into())) } }
        if let (false, Some(r)) = (t.is_empty(), rank("lines", "the grid lines of tables on, off")) { o.push((r, "lines".into(), "the grid lines of tables on, off; also Ctrl+G".into(), "This program".into())) }
        if t.is_empty() { let mut g: Vec<String> = vec![]; for x in &o { if !g.contains(&x.3) { g.push(x.3.clone()) } } o.sort_by_key(|x| g.iter().position(|y| y == &x.3)) } else { o.sort_by_key(|x| x.0) } o.into_iter().map(|x| (x.1, x.2, x.3)).collect()
    }
    fn over_key(&mut self, k: Key) {
        let Some(mut o) = self.over.pop() else { return }; if k.code == Code::Esc { if matches!(o, Over::Sure { .. }) { self.tell('·', "Nothing was done", C::Mid) } return }
        match &mut o {
            Over::Commands { find, on } => {
                let list = self.found(&find.text()); match k.code { Code::Up => *on = on.saturating_sub(1), Code::Down => *on = (*on + 1).min(list.len().saturating_sub(1)), Code::PgDn => *on = (*on + 10).min(list.len().saturating_sub(1)), Code::PgUp => *on = on.saturating_sub(10),
                    Code::Enter => { let t = find.text(); if t.trim() == "undo" { self.take_back() } else if list.get(*on).is_some_and(|x| x.0 == "lines") && !t.contains(' ') { self.lines("") } else if let Some(x) = list.get(*on).filter(|x| x.2 == "This program") { let c = x.0.clone(); self.typed(&c) } else if t.contains(' ') && !t.starts_with("ver ") { self.typed(&t) } else if let Some(x) = list.get(*on) { let c = x.0.clone(); let w = self.known(&c); self.form(&c, w) } return }
                    _ => { if find.key(k) { *on = 0 } } }
            }
            Over::Search { all, find, on, go, .. } => {
                let l: Vec<&(String, String)> = all.iter().filter(|x| crate::past::fits(&x.0, &find.text())).collect(); let end = l.len().saturating_sub(1); *on = (*on).min(end);
                match k.code { Code::Up => *on = on.saturating_sub(1), Code::Down => *on = (*on + 1).min(end), Code::Char('r') if k.ctrl => *on = (*on + 1).min(end), Code::PgUp => *on = on.saturating_sub(10), Code::PgDn => *on = (*on + 10).min(end), Code::Enter | Code::Tab => { if let Some(p) = l.get(*on).map(|x| (*x).clone()) { let go = *go; self.taken(go, p); return } } _ => if find.key(k) { *on = 0 } }
            }
            Over::Pick { items, on, marks, go, note, .. } => {
                let n = items.len(); let go = *go;
                match k.code {
                    Code::Up => *on = on.saturating_sub(1), Code::Down => *on = (*on + 1).min(n.saturating_sub(1)), Code::PgUp => *on = on.saturating_sub(10), Code::PgDn => *on = (*on + 10).min(n.saturating_sub(1)),
                    Code::Char('w') if go == "filter" => { let old = self.v().rows.only.clone(); self.with("Only these rows: = != < <= > >= ^= between, is null; joined by and, or by or", &[("only", "Condition", "")], Go::Named("filter")); if let Some(Over::With { fields, .. }) = self.over.last_mut() { fields[0].val = Edit::new(&old) } return }
                    Code::Char('x') if go == "filter" => { self.only(String::new()); return }
                    Code::Char(' ') if go == "sort" => { let c = items[*on].0.clone(); let s = &mut self.vm().rows.sort; match s.iter().position(|x| x.0 == c) { None => s.push((c, false)), Some(i) if !s[i].1 => s[i].1 = true, Some(i) => { s.remove(i); } } let s = s.clone(); for x in items.iter_mut() { x.1 = s.iter().position(|y| y.0 == x.0).map(|i| format!("{} {}", i + 1, if s[i].1 { "largest first" } else { "smallest first" })).unwrap_or_default() } }
                    Code::Char(' ') if marks.is_some() => if let Some(m) = marks { if let Some(x) = m.get_mut(*on) { *x = !*x } },
                    Code::Enter => {
                        if go == "sort" { self.anew(); return }
                        if go == "filter" { let Some(m) = marks else { self.over_key_w(); return }; if !m.iter().any(|x| *x) { if let Some(x) = m.get_mut(*on) { *x = true } } let c: Vec<String> = items.iter().zip(m.iter()).filter(|x| *x.1).map(|x| if x.0 .0 == "\0" { format!("{note} is null") } else { format!("{note} = {}", x.0 .0) }).collect(); self.only(c.join(" or ")); return }
                        let p = items.get(*on).map(|x| x.0.clone()).unwrap_or_default(); 
                        if let Some(f) = go.strip_prefix("field ") { let f: usize = f.parse().unwrap_or(0); if let Some(Over::Form(x)) = self.over.last_mut() { x.fields[f].val = Edit::new(&p) } return }
                        if go == "choice" { if let Some(Over::Form(x)) = self.over.last_mut() { let s = x.seen(); if let Some(&i) = s.get(x.cur) { x.fields[i].val = Edit::new(&p) } } return }
                        self.named(go, HashMap::from([("pick".to_string(), p)])); return
                    }
                    _ => {}
                }
            }
            Over::With { fields, on, go, .. } => {
                let n = fields.len(); if n == 0 { return }
                match k.code {
                    Code::Tab if k.shift => *on = (*on + n - 1) % n, Code::Tab | Code::Down => *on = (*on + 1) % n, Code::Up => *on = (*on + n - 1) % n,
                    Code::Enter => { let h: HashMap<String, String> = fields.iter().map(|f| (f.name.clone(), f.val.text())).collect(); let ok = match go.clone() { Go::Words(t) => self.words_go(&t, &h), Go::Named(x) => { self.named(x, h); true } }; if ok { return } }
                    _ => { let f = &mut fields[*on]; match &f.kind { Sort::Check => if matches!(k.code, Code::Char(' ') | Code::Left | Code::Right) { f.val = Edit::new(if f.val.t.is_empty() { "x" } else { "" }) }, Sort::Choice(c) => { let i = c.iter().position(|x| *x == f.val.text()); let m = c.len(); match k.code { Code::Char(' ') | Code::Right => f.val = Edit::new(&c[i.map_or(0, |i| (i + 1) % m)]), Code::Left => f.val = Edit::new(&c[i.map_or(0, |i| (i + m - 1) % m)]), _ => { f.val.key(k); } } } _ => { f.val.key(k); } } }
                }
            }
            Over::Text { ed, go, .. } => match k.code { Code::F(5) | Code::F(2) => { let h = HashMap::from([("text".to_string(), ed.text())]); if let Go::Words(t) = go.clone() { if self.words_go(&t, &h) { return } } } Code::Char('s') if k.ctrl => { let h = HashMap::from([("text".to_string(), ed.text())]); if let Go::Words(t) = go.clone() { if self.words_go(&t, &h) { return } } } _ => { ed.key(k); } },
            Over::Show { left, cur, right, .. } => { let n: usize = left.iter().map(|b| if let B::T(t) = b { t.rows.len() } else { 1 }).sum(); let page = self.height.max(6) - 4; match k.code { Code::Up => *cur = cur.saturating_sub(1), Code::Down => *cur += 1, Code::PgUp => *cur = cur.saturating_sub(page), Code::PgDn | Code::Char(' ') => *cur += page, Code::Home => *cur = 0, Code::End => *cur = n, Code::Left => *right = right.saturating_sub(1), Code::Right => *right += 1, Code::Enter | Code::Char('q') => return, Code::Char('y') => { let t: Vec<String> = left.iter().flat_map(|b| match b { B::L(l) => vec![l.iter().map(|x| x.0.as_str()).collect::<String>()], B::H(h) => vec![h.clone()], B::T(t) => t.rows.iter().map(|r| r.cells.iter().map(|c| c.0.clone()).collect::<Vec<_>>().join("\t")).collect() }).collect(); self.copy(&t.join("\n")) } _ => {} } *cur = (*cur).min(n.saturating_sub(1)) }
            Over::Sure { need, typed, change, .. } => match k.code { Code::Enter => if !need.is_empty() && typed.text().trim() == need { let c = change.clone(); self.job(c); return }, Code::Char('y') if need.is_empty() => { let c = change.clone(); self.job(c); return } Code::Char('k') if gate::keeps(&change.args) => { let mut c = change.clone(); c.args.retain(|x| x != "--yes"); c.args.push("--keep".into()); self.job(c); return } Code::Char('n') => { self.tell('·', "Nothing was done", C::Mid); return } _ => { typed.key(k); } },
            Over::Form(f) => {
                let s = f.seen(); let n = s.len(); if n == 0 { if k.code == Code::Enter { if let Ok(a) = f.args() { self.go(a, None, false) } return } self.over.push(o); return } f.cur = f.cur.min(n - 1); let i = s[f.cur];
                match k.code {
                    Code::Up => f.cur = (f.cur + n - 1) % n, Code::Down | Code::Tab if !k.shift => f.cur = (f.cur + 1) % n, Code::Tab => f.cur = (f.cur + n - 1) % n, Code::PgDn => f.cur = (f.cur + 10).min(n - 1), Code::PgUp => f.cur = f.cur.saturating_sub(10), Code::F(3) => { f.every = !f.every; f.cur = 0; f.top = 0 }
                    Code::F(2) => { let c = help::choices(&f.cmd, &f.fields[i]); if !c.is_empty() { let items = c.iter().map(|x| (x.to_string(), String::new())).collect(); let title = f.fields[i].long.clone(); self.over.push(o); self.over.push(Over::Pick { title, items, on: 0, marks: None, go: "choice", note: String::new() }); return } }
                    Code::F(8) => { if let Ok(a) = f.args() { let t = format!("vcol {}", self.shown(&a)); self.copy(&t) } }
                    Code::Enter => match f.args() { Ok(a) => { self.go(a, None, false); return } Err(e) => { self.tell('✗', &e, C::Warn); if let Some(p) = s.iter().position(|&k| f.fields[k].needed && f.fields[k].val.t.is_empty()) { f.cur = p } } },
                    _ => { let x = &mut f.fields[i]; if x.long.starts_with('-') && x.meta.is_empty() { if matches!(k.code, Code::Char(' ') | Code::Left | Code::Right) { x.on = !x.on } } else { x.val.key(k); } }
                }
            }
        }
        self.over.push(o)
    }
    fn over_key_w(&mut self) { let old = self.v().rows.only.clone(); self.with("Only these rows: = != < <= > >= ^= between, is null; joined by and, or by or", &[("only", "Condition", "")], Go::Named("filter")); if let Some(Over::With { fields, .. }) = self.over.last_mut() { fields[0].val = Edit::new(&old) } }
    pub fn resize(&mut self, w: usize, h: usize) { self.grid = Grid::new(w.max(1), h.max(1)); self.wide = w; self.dirty = true }
    /// Is something still being read for what is shown?
    pub fn waits(&self) -> bool { self.tags.values().any(|t| !matches!(t, Tag::Job)) }
    pub fn sure(&mut self, c: Change) { self.job(c) }
    pub fn choose(&mut self, t: &str) -> bool { let Some(i) = self.v().side.iter().position(|x| x.set.iter().any(|y| y.0 == "table" && y.1 == t)) else { return false }; self.vm().side_cur = i; self.enter_side(); true }
    pub fn tall(&mut self, h: usize) { self.height = h }
    pub fn colours(&self) -> bool { self.look.depth != Depth::None }
}
/// Lines with tabs, the first one with names, are a table
fn tabbed(t: &str) -> Option<Vec<B>> {
    let l: Vec<Vec<&str>> = t.lines().take(20_000).map(|x| x.split('\t').collect()).collect(); let n = l.first()?.len(); if n < 2 || l.len() < 2 || l.iter().any(|x| x.len() != n) || l[0].iter().any(|x| x.is_empty()) { return None }
    let num = |c: usize| l[1..].iter().all(|x| x[c] == "\\N" || x[c].parse::<f64>().is_ok()); let right: Vec<bool> = (0..n).map(num).collect(); let rows = l[1..].iter().map(|x| view::Row { cells: x.iter().zip(&right).map(|(v, r)| if *v == "\\N" { s("null", C::Dim) } else { s(*v, if *r { C::Number } else { C::Text }) }).collect(), data: J::Null }).collect();
    Some(vec![B::T(view::Tbl { title: String::new(), heads: l[0].iter().map(|x| x.to_string()).zip(right.iter().cloned()).collect(), rows, none: String::new() })])
}
fn view_base(p: &str) -> &str { p.rsplit(['/', '\\']).next().unwrap_or(p) }
pub fn field(n: &str, l: &str, v: &str, kind: Sort) -> Input1 { Input1 { name: n.into(), label: l.into(), val: Edit { secret: matches!(kind, Sort::Secret), ..Edit::new(v) }, kind } }
/// The rows of an answer in lines, for people who listen: name and value
pub fn plain_rows(j: &[J], t: &str) -> Vec<String> {
    if j.is_empty() || !j.iter().all(|x| matches!(x, J::Obj(_))) { return t.lines().map(|x| x.chars().map(crate::grid::harmless).collect()).collect() }
    let mut o = vec![]; for (i, x) in j.iter().enumerate() { if j.len() > 1 { o.push(format!("Row {} of {}.", i + 1, j.len())) } for (k, v) in x.obj() { o.push(format!("{k} {}", view::value(v).0).chars().map(crate::grid::harmless).collect()) } } o
}
fn block_rows(j: &[J]) -> Vec<B> {
    let Some(x) = j.first() else { return vec![] }; let c: Vec<String> = x.get("columns").arr().iter().map(|c| if let J::Str(n) = c { n.clone() } else { c.get("name").show() }).collect(); if c.is_empty() { return x.pretty().lines().map(|l| B::L(vec![s(l, C::Text)])).collect() }
    let short = |v: &J| if let J::Num(n) = v { if n.len() > 15 { if let Ok(f) = n.parse::<f64>() { return J::Num(format!("{}", (f * 1e10).round() / 1e10)) } } v.clone() } else { v.clone() };
    let rows: Vec<J> = x.get("rows").arr().iter().map(|r| if let J::Arr(a) = r { J::Obj(c.iter().cloned().zip(a.iter().map(short)).collect()) } else { r.clone() }).collect(); vec![B::T(view::generic("", &rows, "No rows."))]
}
fn base64(b: &[u8]) -> String { const T: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"; let mut o = String::new(); for c in b.chunks(3) { let n = (c[0] as u32) << 16 | (*c.get(1).unwrap_or(&0) as u32) << 8 | *c.get(2).unwrap_or(&0) as u32; for i in 0..4 { o.push(if i <= c.len() { T[(n >> (18 - 6 * i) & 63) as usize] as char } else { '=' }) } } o }
#[cfg(test)]
mod tests { #[test] fn sixty_four() { assert_eq!(super::base64(b"Vcol"), "VmNvbA=="); assert_eq!(super::base64(b"abc"), "YWJj"); assert_eq!(super::base64(b""), "") } }
