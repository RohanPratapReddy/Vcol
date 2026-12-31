//! What was typed and opened before, and short names for commands: kept in small files beside the settings, readable only by their owner.
use crate::app::{App, Go, Over};
use crate::edit::Edit;
use crate::grid::C;
use crate::json::J;
use crate::run;
use crate::view::{s, Kind, Look, B};
use std::io::Write;
use std::path::PathBuf;

const MOST: usize = 1000;
#[derive(Default)]
pub struct Past {
    dir: Option<PathBuf>, pub names: Vec<(String, String)>, pub files: Vec<String>,
    /// what was asked in the tab Query: the language and the text
    pub asked: Vec<(usize, String)>,
    /// what is looked for on the screen, and for a table where it is: the view, the text, the rows
    pub find: String, pub at: Option<(u64, String, Vec<i64>)>, pub back: bool,
    /// the last new value: the text, and whether it is null
    pub value: Option<(String, bool)>,
}
fn flat(t: &str) -> String { t.replace('\\', "\\\\").replace('\n', "\\n") }
fn full(t: &str) -> String { let mut o = String::new(); let mut it = t.chars(); while let Some(c) = it.next() { if c != '\\' { o.push(c) } else { match it.next() { Some('n') => o.push('\n'), Some(x) => o.push(x), None => {} } } } o }
/// Words that may stand beside a secret: such a line is not kept
pub fn secret(t: &str) -> bool { let t = t.to_lowercase(); ["password", "passwd", "identified by", "secret", "token", "api_key", "apikey", "--param"].iter().any(|w| t.contains(w)) }
impl Past {
    pub fn read(dir: Option<PathBuf>, keep: bool) -> (Past, Vec<String>) {
        let mut p = Past { dir, ..Default::default() }; let mut said = vec![]; for l in p.lines("tui.names") { if let Some((n, c)) = l.split_once('=') { p.names.push((n.trim().into(), full(c.trim()))) } }
        if keep {
            let l = p.lines("tui.typed"); let from = l.len().saturating_sub(MOST); if l.len() > 2 * MOST { p.write("tui.typed", &l[from..]) }
            for x in &l[from..] { if let Some((k, t)) = x.split_once(' ') { if k == ":" { said.push(full(t)) } else if let Ok(k @ 0..=3) = k.parse::<usize>() { p.asked.push((k, full(t))) } } }
            p.files = p.lines("tui.opened").iter().map(|x| full(x)).collect()
        } (p, said)
    }
    fn lines(&self, n: &str) -> Vec<String> { self.dir.as_ref().and_then(|d| std::fs::read(d.join(n)).ok()).map(|b| String::from_utf8_lossy(&b).lines().map(|x| x.to_string()).collect()).unwrap_or_default() }
    fn file(&self, n: &str, more: bool) -> Option<std::fs::File> {
        let d = self.dir.as_ref()?; std::fs::create_dir_all(d).ok()?; let mut o = std::fs::OpenOptions::new(); o.create(true); if more { o.append(true); } else { o.write(true).truncate(true); }
        #[cfg(unix)] { use std::os::unix::fs::OpenOptionsExt; o.mode(0o600); } o.open(d.join(n)).ok()
    }
    fn write(&self, n: &str, l: &[String]) { if let Some(mut f) = self.file(n, false) { let _ = f.write_all(l.iter().map(|x| format!("{x}\n")).collect::<String>().as_bytes()); } }
    /// One line more; several programs at once only ever add
    pub fn typed(&self, k: &str, t: &str) { if let Some(mut f) = self.file("tui.typed", true) { let _ = f.write_all(format!("{k} {}\n", flat(t)).as_bytes()); } }
    pub fn opened(&mut self, p: &str, keep: bool) { self.files.retain(|x| x != p); self.files.insert(0, p.into()); self.files.truncate(50); if keep { self.write("tui.opened", &self.files.iter().map(|x| flat(x)).collect::<Vec<_>>()) } }
    fn name(&self) { self.write("tui.names", &self.names.iter().map(|x| format!("{} = {}", x.0, flat(&x.1))).collect::<Vec<_>>()) }
    pub fn forget(&mut self) { for n in ["tui.typed", "tui.opened"] { if let Some(d) = &self.dir { let _ = std::fs::remove_file(d.join(n)); } } self.files.clear(); self.asked.clear() }
}
/// Every word has to be in it, in any order
pub fn fits(t: &str, find: &str) -> bool { let t = t.to_lowercase(); find.to_lowercase().split_whitespace().all(|w| t.contains(w)) }
/// `!!` the last command, `!$` its last word, `!wc` the last one that begins so. Not in quotes, and only as a word. None: nothing of it is there
pub fn before(t: &str, said: &[String]) -> Option<Result<String, String>> {
    let mut o = String::new(); let mut quote = None; let mut any = false; let mut first = true; let mut i = 0; let c: Vec<char> = t.chars().collect();
    while i < c.len() {
        if first && quote.is_none() && c[i] == '!' {
            let w: String = c[i + 1..].iter().take_while(|x| !x.is_whitespace()).collect(); let last = said.last();
            let r = if w == "!" { last.cloned() } else if w == "$" { last.map(|l| word(l)) } else if w.starts_with(|x: char| x.is_alphanumeric()) { said.iter().rev().find(|x| x.starts_with(&w)).cloned() } else { o.push('!'); i += 1; first = false; continue };
            let Some(r) = r else { return Some(Err(format!("No earlier command for !{w}"))) }; o += &r; i += 1 + w.chars().count(); any = true; first = false; continue
        }
        match quote { Some(q) => if c[i] == q { quote = None }, None => if c[i] == '"' || c[i] == '\'' { quote = Some(c[i]) } } first = c[i].is_whitespace(); o.push(c[i]); i += 1
    }
    if any { Some(Ok(o)) } else { None }
}
fn quoted(w: &str) -> String { if w.contains(|c: char| c.is_whitespace() || c == '"' || c == '\'') && !w.contains('"') { format!("\"{w}\"") } else { w.into() } }
fn word(l: &str) -> String { run::words(l).ok().and_then(|w| w.last().map(|x| quoted(x))).unwrap_or_default() }

impl App {
    fn keeps_past(&self) -> bool { self.set.remember == 0 && !self.is_plain }
    /// A line that was typed. One that begins with a space is not kept, and none that may have a secret in it
    pub fn remember(&mut self, raw: &str) { let t = raw.trim(); if raw.starts_with(' ') || secret(t) { return } if self.said.last().map(|x| x.as_str()) != Some(t) { self.said.push(t.into()); if self.keeps_past() { self.past.typed(":", t) } } }
    pub fn remember_query(&mut self, k: usize, t: &str) { if secret(t) || self.past.asked.last().is_some_and(|x| x.0 == k && x.1 == t) { return } self.past.asked.push((k, t.into())); if self.keeps_past() { self.past.typed(&k.to_string(), t) } }
    pub fn remember_file(&mut self, k: Kind, p: &str) {
        if self.is_plain || p.is_empty() || p.contains('@') || !matches!(k, Kind::Table | Kind::Db | Kind::Ver | Kind::Dataset | Kind::Parts | Kind::Archive | Kind::Fs) { return }
        let p = std::path::absolute(p).map(|x| x.to_string_lossy().into_owned()).unwrap_or_else(|_| p.into()); let keep = self.keeps_past(); self.past.opened(&p, keep)
    }
    /// The grey text behind the cursor: how the last command went on that began like this
    pub fn hint(&self) -> Option<String> { let t = self.line.text(); if t.trim().len() < 2 || self.line.at < self.line.t.len() { return None } self.said.iter().rev().find(|x| x.starts_with(&t) && **x != t).map(|x| x[t.len()..].to_string()) }
    pub fn search(&mut self, title: &str, all: Vec<(String, String)>, find: &str, go: &'static str) { if all.is_empty() { self.tell('·', "There is nothing yet.", C::Mid); return } self.over.push(Over::Search { title: title.into(), all, find: Edit::new(find), on: 0, go }); self.dirty = true }
    pub fn earlier(&mut self) {
        if self.tab().look == Look::Query && self.focus != crate::app::Focus::Line { let mut o: Vec<(String, String)> = vec![]; for x in self.past.asked.iter().rev() { let x = (x.1.clone(), crate::query::KINDS[x.0].to_string()); if !o.contains(&x) { o.push(x) } } self.search("Earlier ones", o, "", "past"); return }
        let mut o: Vec<(String, String)> = vec![]; for x in self.said.iter().rev() { if !o.iter().any(|y| y.0 == *x) { o.push((x.clone(), String::new())) } } let t = self.line.text(); self.search("Earlier commands", o, &t, "said")
    }
    pub fn recent(&mut self) { let o = self.past.files.iter().filter(|p| std::path::Path::new(p).exists()).map(|p| { let i = p.rfind(['/', '\\']).map_or(0, |i| i + 1); (p.clone(), p[i..].to_string()) }).collect(); self.search("Recent files", o, "", "recent") }
    pub fn taken(&mut self, go: &str, p: (String, String)) {
        match go {
            "said" => { self.line = Edit::new(&p.0); self.focus = crate::app::Focus::Line } "recent" => { self.open(&p.0); self.load() } "complete" => { let n = self.line_word().chars().count(); self.swap(n, &p.0) }
            "past" => { let k = crate::query::KINDS.iter().position(|x| *x == p.1).unwrap_or(0); let q = &mut self.vm().query; q.kind = k; q.text[k] = Edit::lines(&p.0); q.text[k].at = q.text[k].t.len(); q.on = 0 } _ => {}
        }
    }
    // ---------------------------------------------------------- finishing words
    pub fn line_word(&self) -> String { let t: String = self.line.t[..self.line.at].iter().collect(); t.rsplit([' ', '"', '\'']).next().unwrap_or("").to_string() }
    fn swap(&mut self, n: usize, new: &str) { let in_quotes = self.line.at > n && matches!(self.line.t[self.line.at - n - 1], '"' | '\''); for _ in 0..n { self.line.key(crate::keys::key(crate::keys::Code::Back)); } let new = if in_quotes { new.to_string() } else if let Some(d) = new.strip_suffix(' ') { d.to_string() + " " } else { quoted(new) }; self.line.put(&new) }
    /// Finishes the word before the cursor: a command, an option, a table, a column or a file. Several: a list to choose from
    pub fn complete(&mut self) {
        let t: String = self.line.t[..self.line.at].iter().collect(); let w = self.line_word(); let head = t[..t.len() - w.len()].trim_start(); let head = head.strip_prefix("vcol ").unwrap_or(head); let words: Vec<&str> = head.split_whitespace().collect(); let mut o: Vec<(String, String)> = vec![];
        if words.is_empty() {
            for c in &self.commands { o.push((c.name.clone() + " ", c.text.clone())) } for x in &self.past.names { o.push((x.0.clone() + " ", format!("your own: {}", x.1))) } for (n, x) in OWN { o.push((format!("{n} "), x.to_string())) }
        } else if w.starts_with('-') {
            let c = if words[0] == "ver" && words.len() > 2 { format!("ver {}", words[2]) } else { words[0].to_string() }; let Some(h) = self.helps.get(&c) else { self.options(&c); return };
            for f in crate::help::form(&c, h).fields { if f.long.starts_with('-') { o.push((f.long + " ", f.text)) } }
        } else if matches!(words.last(), Some(&"-t" | &"--table")) { for x in &self.v().side { if let Some(t) = x.set.iter().find(|y| y.0 == "table") { o.push((t.1.clone(), x.right.clone())) } } }
        else if matches!(words.last(), Some(&"-c" | &"--columns" | &"-w" | &"--where" | &"--sort")) { for c in &self.v().rows.cols { o.push((c.clone(), "column".into())) } }
        else { let (d, n) = w.rfind('/').map_or(("", w.as_str()), |i| (&w[..=i], &w[i + 1..])); if let Ok(r) = std::fs::read_dir(if d.is_empty() { "." } else { d }) { for e in r.flatten().take(20_000) { let f = e.file_name().to_string_lossy().into_owned(); if n.starts_with('.') || !f.starts_with('.') { let dir = e.path().is_dir(); o.push((format!("{d}{f}{}", if dir { "/" } else { "" }), if dir { "folder" } else { "" }.into())) } } } o.sort() }
        o.retain(|x| x.0.starts_with(&w)); let Some(a) = o.first().map(|x| x.0.clone()) else { self.tell('·', "Nothing goes on like that.", C::Mid); return }; if o.len() == 1 { self.swap(w.chars().count(), &a); return }
        let mut n = a.chars().count(); for x in &o { n = n.min(a.chars().zip(x.0.chars()).take_while(|(p, q)| p == q).count()) } let same: String = a.chars().take(n).collect(); if same.len() > w.len() { self.line.put(&same[w.len()..]) } else { self.search("Go on with", o, "", "complete") }
    }
    // ---------------------------------------------------------- short names
    /// alias; alias NAME = COMMAND; unalias NAME
    pub fn alias(&mut self, t: &str) {
        let t = t.trim(); if t.is_empty() { if self.past.names.is_empty() { self.tell('·', "No short names yet. One is made with: alias big = cat orders.vcol -w \"total > 100\"", C::Mid) } else { let left = self.past.names.iter().map(|x| B::L(vec![s(format!("{:<14}", x.0), C::Command), s(&x.1, C::Text)])).collect(); self.over.push(Over::Show { title: "Short names".into(), left, cur: 0, top: 0, right: 0 }) } return }
        let Some((n, c)) = t.split_once('=') else { let x = self.past.names.iter().find(|x| x.0 == t).map(|x| format!("{} = {}", x.0, x.1)); self.tell('·', &x.unwrap_or(format!("There is no short name {t}. alias NAME = COMMAND makes it.")), C::Mid); return }; let (n, c) = (n.trim(), c.trim().trim_start_matches("vcol "));
        if n.is_empty() || !n.chars().all(|c| c.is_alphanumeric() || c == '_' || c == '-') || c.is_empty() { self.tell('✗', "alias NAME = COMMAND; the name has letters, numbers, - and _", C::Warn); return }
        if self.commands.iter().any(|c| c.name == n) || OWN.iter().any(|x| x.0 == n) { self.tell('✗', &format!("{n} is a command already."), C::Warn); return } if secret(c) { self.tell('✗', "This may have a secret in it, and short names are kept in a file: it is not made.", C::Warn); return }
        self.past.names.retain(|x| x.0 != n); self.past.names.push((n.into(), c.into())); self.past.names.sort(); if !self.is_plain { self.past.name() } self.tell('✓', &format!("{n} now stands for: {c}"), C::Good)
    }
    pub fn unalias(&mut self, n: &str) { let k = self.past.names.len(); self.past.names.retain(|x| x.0 != n.trim()); if k == self.past.names.len() { self.tell('✗', "There is no such short name. alias shows them.", C::Warn) } else { if !self.is_plain { self.past.name() } self.tell('✓', "The short name is gone.", C::Good) } }
    /// A short name at the beginning becomes its command, once; what is behind it stays
    pub fn long(&self, t: &str) -> String { let (n, rest) = t.split_once(' ').unwrap_or((t, "")); self.past.names.iter().find(|x| x.0 == n).map(|x| format!("{} {rest}", x.1).trim_end().to_string()).unwrap_or_else(|| t.into()) }
    // ---------------------------------------------------------- finding on the screen
    pub fn find_ask(&mut self) { let f = self.past.find.clone(); self.with("Find on this screen", &[("text", "Text", "")], Go::Named("find")); if let Some(Over::With { fields, .. }) = self.over.last_mut() { fields[0].val = Edit::new(&f) } }
    pub fn find_next(&mut self, back: bool) {
        if self.past.find.is_empty() { self.find_ask(); return } let f = self.past.find.to_lowercase(); let has = |t: &str| t.to_lowercase().contains(&f); self.past.back = back;
        if self.tab().look == Look::Rows {
            let v = self.v(); let r = &v.rows; let whole = matches!(v.kind, Kind::Db | Kind::Table) && r.only.is_empty() && r.sort.is_empty();
            if whole {
                // the whole table, also what is not read yet: vcol looks for it
                let serial = v.serial; if !self.past.at.as_ref().is_some_and(|x| x.0 == serial && x.1 == self.past.find) { let mut a = vec!["grep".to_string(), "-F".into(), "-i".into(), "-n".into(), "-m".into(), MOST.to_string(), "--json".into()]; if !r.before.is_empty() { a.extend(["--at".into(), r.before.clone()]) } let mut w = self.row_words(); w[0] = v.var("at").into(); let file = w.remove(0); a.extend(w); a.extend(["--".into(), self.past.find.clone(), file]); let t = self.past.find.clone(); self.find_whole(&a, serial, t); return }
                let l = self.past.at.as_ref().map(|x| x.2.clone()).unwrap_or_default(); let c = r.cur; let i = if back { l.iter().rposition(|x| *x < c).or(l.len().checked_sub(1)) } else { l.iter().position(|x| *x > c).or(if l.is_empty() { None } else { Some(0) }) };
                let Some(i) = i else { let t = format!("Nowhere in this table: {}", self.past.find); self.tell('·', &t, C::Mid); return }; self.vm().rows.go(l[i]); self.load(); self.find_column(); self.found_say(i, l.len(), if l.len() == MOST { "; more are not counted" } else { "" }); return
            }
            let l: Vec<i64> = r.rows.iter().enumerate().filter(|x| x.1 .1.iter().any(|c| has(&c.show()))).map(|x| x.0 as i64 + r.start).collect(); let c = r.cur; let i = if back { l.iter().rposition(|x| *x < c).or(l.len().checked_sub(1)) } else { l.iter().position(|x| *x > c).or(if l.is_empty() { None } else { Some(0) }) };
            let Some(i) = i else { self.tell('·', "Not in the rows that are read now. f filters all of them.", C::Mid); return }; self.vm().rows.go(l[i]); self.find_column(); self.found_say(i, l.len(), " in the rows that are read now; f filters all"); return
        }
        let q = self.tab().look == Look::Query; let v = self.v(); let page = if q { &v.query.page } else { match v.state() { Some(x) => &x.page, None => return } };
        let l: Vec<(usize, usize)> = page.left.iter().filter_map(|b| if let B::T(t) = b { Some(t) } else { None }).enumerate().flat_map(|(p, t)| t.rows.iter().enumerate().filter(|r| r.1.cells.iter().any(|c| has(&c.0))).map(move |r| (p, r.0)).collect::<Vec<_>>()).collect();
        let c = if q { (0, v.query.cur) } else { v.state().map_or((0, 0), |x| (x.part, x.cur.get(x.part).copied().unwrap_or(0))) }; let i = if back { l.iter().rposition(|x| *x < c).or(l.len().checked_sub(1)) } else { l.iter().position(|x| *x > c).or(if l.is_empty() { None } else { Some(0) }) };
        let Some(i) = i else { let t = format!("Not on this screen: {}", self.past.find); self.tell('·', &t, C::Mid); return }; let (p, n) = l[i]; if q { let q = &mut self.vm().query; q.cur = n; q.on = 3000 } else if let Some(st) = self.vm().state_mut() { st.part = p; if let Some(x) = st.cur.get_mut(p) { *x = n } } self.focus = crate::app::Focus::Main; self.settle(); self.found_say(i, l.len(), "")
    }
    fn found_say(&mut self, i: usize, n: usize, more: &str) { let t = format!("{} of {n}: {}   F3 next, Shift+F3 the one before{more}", i + 1, self.past.find); self.tell('·', &t, C::Mid) }
    fn find_column(&mut self) { let f = self.past.find.to_lowercase(); let r = &mut self.vm().rows; if let Some(c) = r.here().and_then(|x| { let hit = |c: &J| c.show().to_lowercase().contains(&f); if x.1.get(r.col).is_some_and(hit) { None } else { x.1.iter().position(hit) } }) { r.col = c } }
    /// What vcol found in the whole table
    pub fn found_whole(&mut self, serial: u64, t: String, out: &str) { if self.v().serial != serial || t != self.past.find { return } let l: Vec<i64> = crate::json::lines(out).iter().map(|x| x.get("row").int()).collect(); let c = self.v().rows.cur; self.past.at = Some((serial, t, l.clone())); if !self.past.back && l.contains(&c) { self.find_column(); let i = l.iter().position(|x| *x == c).unwrap_or(0); self.found_say(i, l.len(), "") } else { self.find_next(self.past.back) } }
}
/// Commands of this program itself
pub const OWN: [(&str, &str); 13] = [("open", "opens a file or a folder"), ("recent", "files that were open before; also Ctrl+E"), ("alias", "a short name for a command"), ("unalias", "takes a short name away"), ("forget", "clears the list of commands and files from before"), ("mode", "look, ask or change"), ("lines", "the grid lines of tables on, off"), ("undo", "takes the last change back"), ("back", "to the screen before"), ("settings", "colours, lines, keys, mouse ..; also F9"), ("keys", "all keys of all screens"), ("howto", "steps for the things people do most"), ("quit", "ends the program")];
#[cfg(test)]
mod tests {
    use super::*;
    #[test] fn earlier_ones() {
        let l = vec!["wc a.vcol".to_string(), "cat \"my file.vcol\"".to_string()]; let b = |t: &str| before(t, &l).map(|x| x.unwrap_or_else(|e| e));
        assert_eq!(b("!!").unwrap(), l[1]); assert_eq!(b("head !$ -n 3").unwrap(), "head \"my file.vcol\" -n 3"); assert_eq!(b("!wc --json").unwrap(), "wc a.vcol --json"); assert_eq!(b("!no").unwrap(), "No earlier command for !no");
        for t in ["cat a -w \"x != 3\"", "cat a -w 'b !! c'", "a!!", "x != 3"] { assert_eq!(b(t), None, "{t}") }
    }
    #[test] fn there_and_back() { for t in ["a\nb", "a\\nb", "\\", "é \"x\""] { assert_eq!(full(&flat(t)), t); assert!(!flat(t).contains('\n')) } assert!(secret("CREATE USER a PASSWORD 'x'") && !secret("select 1")); assert!(fits("cat orders.vcol -n 3", "ord CAT") && !fits("cat", "dog")) }
}
