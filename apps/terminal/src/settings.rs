//! How the program looks and begins. Kept in settings.json with all other settings of Vcol, which `vcol settings` reads and writes; only what is changed here is written there.
//! Before that they had a file of their own, tui.conf: it still counts for what settings.json does not say, and with the first change its content goes over there. It is also written when vcol cannot do it.
use crate::app::Mode;
use crate::grid::{Depth, Look, C};
use crate::json::J;
use crate::run::Out;
use crate::view::{s, Page, Row, Tbl, View, B};
use std::path::PathBuf;
pub struct Settings { pub colours: usize, pub signs: usize, pub tables: usize, pub bar: usize, pub names: usize, pub mouse: bool, pub left: usize, pub begins: usize, pub keeps: usize, pub remember: usize, pub vim: usize, was: [usize; 11], on: usize, file: Option<PathBuf>, none: bool }
type One = (&'static str, &'static str, &'static str, &'static str, &'static [(&'static str, &'static str)]);
/// About, name in the file, name on the screen, what it is for, and the choices with a sentence for each. The first choice counts when nothing is said
const ALL: [One; 11] = [
    ("Looks", "colours", "Colours", "The colours of everything. A colour is never the only sign: what it means also stands there in words.", &[("as the terminal", "dark or light, as the ground of your terminal is"), ("dark", "for a dark ground"), ("light", "for a light ground"), ("for colour blindness", "blue and orange instead of green and red"), ("none", "only bold and turned round")]),
    ("Looks", "signs", "Signs", "Lines and signs that not every font has.", &[("all", "thin lines, arrows, check marks"), ("only ASCII", "+, - and |, for old terminals and fonts")]),
    ("Looks", "tables", "Lines in tables", "Thin lines between the rows and columns of tables. Ctrl+G switches them, too.", &[("all lines", "below every row and between columns"), ("only between columns", "rows stand closer together to the eye"), ("no lines", "only space between the columns")]),
    ("Keys", "key bar", "Bar of keys", "The keys that count just now, at the bottom of the screen. What has no room there is in F1.", &[("all keys", "as many lines as it takes, up to a fifth of the screen"), ("two lines", "the most needed ones"), ("one line", "more room for the rows")]),
    ("Keys", "key names", "Names of keys", "How keys with Ctrl are written.", &[("^Q", "short, as the editor nano writes them: ^ is the key Ctrl"), ("Ctrl+Q", "in full")]),
    ("Keys", "mouse", "Mouse", "Clicks on tabs, rows, buttons and the bar of keys, and the wheel.", &[("yes", "to mark text with the mouse, hold Shift"), ("no", "the terminal marks and copies as usual")]),
    ("Screen", "left side", "Left side", "The list of tables, branches or folders. Ctrl+B switches it for now.", &[("when there is room", "from 100 columns on"), ("always", "from 80 columns on"), ("never", "until Ctrl+B")]),
    ("Safety", "begins", "Begins with", "What is allowed after the start. Shift+Tab changes it at any time. To change without being asked is never the beginning.", &[("look only", "nothing can be changed"), ("ask first", "every change is shown, and done after a yes")]),
    ("Safety", "old values", "Old values are kept", "What is deleted or replaced can be got back so long: with Ctrl+Z, or in the tab Versions. The file is a little larger as long as they are in it.", &[("30 days", ""), ("7 days", ""), ("90 days", ""), ("for ever", "until you delete the versions"), ("not at all", "a change is for good; you can still keep them for one change, with k")]),
    ("Typing", "remember", "Remembers", "Commands, queries and files from before, for Ctrl+R and Ctrl+E. A line is never kept when it may have a password in it, or when it begins with a space. The command forget clears them.", &[("until next time", "in a file that only you can read"), ("until the end", "nothing is written down")]),
    ("Typing", "moves", "Keys for moving", "Ctrl+D and Ctrl+U always go half a page.", &[("arrows", ""), ("arrows and h j k l", "as in vim: also G for the end. What these letters did before needs Alt then, and the bar of keys says so")]),
];
/// The same choices as they stand in settings.json, in the order of ALL. Colours are three settings there
const KEPT: [(&str, &[&str]); 11] = [
    ("", &[]), ("terminal.signs", &["all", "ascii"]), ("terminal.tableLines", &["all", "columns", "none"]), ("terminal.keyBar", &["all", "two", "one"]), ("terminal.keyNames", &["short", "full"]), ("terminal.mouse", &["true", "false"]),
    ("terminal.leftSide", &["auto", "always", "never"]), ("terminal.start", &["look", "ask"]), ("terminal.oldValues", &["30 days", "7 days", "90 days", "for ever", "not at all"]), ("terminal.remember", &["true", "false"]), ("terminal.viKeys", &["false", "true"]),
];
fn colours(n: usize) -> &'static [(&'static str, &'static str)] {
    match n {
        1 => &[("appearance.theme", "dark"), ("appearance.colors", "standard"), ("terminal.colors", "all")], 2 => &[("appearance.theme", "light"), ("appearance.colors", "standard"), ("terminal.colors", "all")],
        3 => &[("appearance.colors", "colorblind"), ("terminal.colors", "all")], 4 => &[("terminal.colors", "none")],
        _ => &[("appearance.theme", "system"), ("appearance.colors", "standard"), ("terminal.colors", "all")],
    }
}
/// What settings.json says that is not the default, as choices of ALL
fn said(t: &str) -> Vec<(usize, usize)> {
    let Some(j) = crate::json::parse(t.trim()) else { return vec![] }; let l = j.get("settings").arr(); let of = |k: &str| l.iter().find(|x| x.get("key").show() == k && x.get("changed").yes()).map(|x| x.get("value").show());
    let mut o = vec![]; let (theme, kind) = (of("appearance.theme"), of("appearance.colors"));
    if of("terminal.colors").is_some() { o.push((0, 4)) } else if kind.as_deref() == Some("colorblind") { o.push((0, 3)) } else if let Some(t) = theme { o.push((0, if t == "dark" { 1 } else { 2 })) }
    for (i, (k, w)) in KEPT.iter().enumerate().skip(1) { if let Some(n) = of(k).and_then(|v| w.iter().position(|x| *x == v)) { o.push((i, n)) } } o
}
fn vcol(a: &[&str]) -> Out { let a: Vec<String> = a.iter().map(|x| x.to_string()).collect(); crate::run::one(&crate::run::program(), &a, None, true, &std::sync::Arc::new(crate::run::Live::default())) }
pub const LEFT: usize = 6;
fn name(i: usize, n: usize) -> &'static str { ALL[i].4[n].0 }
fn place() -> Option<PathBuf> { let v = |n: &str| std::env::var_os(n).filter(|x| !x.is_empty()).map(PathBuf::from); let d = if cfg!(windows) { v("APPDATA") } else { v("XDG_CONFIG_HOME").or_else(|| v("HOME").map(|h| h.join(".config"))) }; d.map(|d| d.join("vcol").join("tui.conf")) }
impl Settings {
    fn first() -> Settings { Settings { colours: 0, signs: 0, tables: 0, bar: 0, names: 0, mouse: true, left: 0, begins: 0, keeps: 0, remember: 0, vim: 0, was: [0; 11], on: 0, file: place(), none: std::env::var_os("NO_COLOR").is_some_and(|x| !x.is_empty()) } }
    pub fn read() -> Settings {
        let mut o = Settings::first(); let t = o.file.as_ref().and_then(|f| std::fs::read_to_string(f).ok()).unwrap_or_default();
        for l in t.lines() { if let Some((k, v)) = l.split_once('=') { if let Some(i) = ALL.iter().position(|x| x.1 == k.trim()) { if let Some(n) = ALL[i].4.iter().position(|x| x.0 == v.trim()) { o.put(i, n) } } } }
        for (i, n) in said(&vcol(&["settings", "show", "--json"]).out) { o.put(i, n); o.was[i] = n } o
    }
    pub fn save(&mut self) -> std::io::Result<()> {
        let mut a = vec!["settings", "set"];
        for i in 0..ALL.len() { let n = self.get(i); if n != self.was[i] { if i == 0 { for (k, v) in colours(n) { a.extend([*k, *v]) } } else { a.extend([KEPT[i].0, KEPT[i].1[n]]) } } }
        // two words only: all is as settings.json has it, and only the old file may say something else
        if a.len() == 2 || vcol(&a).code == 0 { for i in 0..ALL.len() { self.was[i] = self.get(i) } if let Some(f) = &self.file { let _ = std::fs::remove_file(f); } return Ok(()) }
        self.save_own()
    }
    fn save_own(&self) -> std::io::Result<()> { let Some(f) = &self.file else { return Ok(()) }; if let Some(d) = f.parent() { std::fs::create_dir_all(d)? } std::fs::write(f, ALL.iter().enumerate().map(|(i, x)| format!("{} = {}\n", x.1, name(i, self.get(i)))).collect::<String>()) }
    fn get(&self, i: usize) -> usize { match i { 0 => self.colours, 1 => self.signs, 2 => self.tables, 3 => self.bar, 4 => self.names, 5 => !self.mouse as usize, 6 => self.left, 7 => self.begins, 8 => self.keeps, 9 => self.remember, _ => self.vim } }
    fn put(&mut self, i: usize, n: usize) { match i { 0 => self.colours = n, 1 => self.signs = n, 2 => { self.tables = n; if n < 2 { self.on = n } } 3 => self.bar = n, 4 => self.names = n, 5 => self.mouse = n == 0, 6 => self.left = n, 7 => self.begins = n, 8 => self.keeps = n, 9 => self.remember = n, _ => self.vim = n } }
    /// The next choice, or the one before
    pub fn turn(&mut self, i: usize, by: i64) { if i < ALL.len() { let m = ALL[i].4.len() as i64; self.put(i, (self.get(i) as i64 + by).rem_euclid(m) as usize) } }
    /// Where the settings are kept, and what goes with them
    pub fn folder(&self) -> Option<PathBuf> { self.file.as_ref().and_then(|f| f.parent()).map(|p| p.to_path_buf()) }
    pub fn defaults(&mut self) { let was = self.was; *self = Settings::first(); self.was = was }
    /// None: old values are not kept. 0: for ever
    pub fn days(&self) -> Option<u32> { [Some(30), Some(7), Some(90), Some(0), None][self.keeps] }
    pub fn keeps(&self) -> &'static str { name(8, self.keeps) }
    /// The lines in tables: "on", "off", "columns", or the other way round. What was on comes back
    pub fn lines(&mut self, w: &str) -> &'static str { let n = match w { "on" => 0, "off" => 2, "columns" => 1, _ => if self.tables == 2 { self.on } else { 2 } }; self.put(2, n); name(2, n) }
    pub fn mode(&self) -> Mode { if self.begins == 1 { Mode::Ask } else { Mode::Look } }
    pub fn look(&self, ground: Option<u32>) -> Look {
        let e = |n: &str| std::env::var(n).unwrap_or_default(); let full = matches!(e("COLORTERM").as_str(), "truecolor" | "24bit") || !e("WT_SESSION").is_empty() || cfg!(windows) || e("TERM").contains("direct"); let g = ground.unwrap_or(0); let light = (g >> 16) * 3 + (g >> 8 & 255) * 6 + (g & 255) > 1280;
        Look { dark: match self.colours { 1 => true, 2 => false, _ => !light }, blind: self.colours == 3, depth: if self.none || self.colours == 4 { Depth::None } else if full { Depth::Full } else { Depth::C256 }, ascii: self.signs == 1, rows: self.tables == 0, columns: self.tables < 2 }
    }
    pub fn page(&self) -> Page {
        let mut p = Page { facts: format!("{} settings", ALL.len()), ..Default::default() }; let mut before = "";
        let rows = ALL.iter().enumerate().map(|(i, x)| { let g = if x.0 == before { "" } else { x.0 }; before = x.0; let n = self.get(i); Row { cells: vec![s(g, C::Table), s(x.2, C::Ink), s(name(i, n), C::Text)], data: J::Obj(vec![("set".into(), J::Num(i.to_string())), ("now".into(), J::Num(n.to_string())), ("name".into(), J::Str(x.2.into()))]) } }).collect();
        p.left.push(B::T(Tbl { title: String::new(), heads: ["", "Setting", "Now"].iter().map(|x| (x.to_string(), false)).collect(), rows, none: String::new() })); p.left.push(B::L(vec![]));
        if self.none { p.left.push(B::L(vec![s("NO_COLOR is set: there are no colours, whatever stands above.", C::Warn)])) }
        p.left.push(B::L(vec![s("Kept in settings.json, with all other settings of Vcol: vcol settings. Passwords are never kept.", C::Dim)])); p
    }
}
/// The right side: what the setting is for, and all its choices
pub fn right(_: &View, j: &J, _: &Out) -> Vec<B> {
    let Some(x) = ALL.get(j.get("set").int() as usize) else { return vec![] }; let now = j.get("now").int() as usize; let mut o = vec![B::H(x.2.into()), B::L(vec![]), B::L(vec![s(x.3, C::Mid)]), B::L(vec![])];
    for (i, (n, t)) in x.4.iter().enumerate() { o.push(B::L(vec![s(if i == now { "(•) " } else { "( ) " }, C::Command), s(*n, if i == now { C::Text } else { C::Ink })])); if !t.is_empty() { o.push(B::L(vec![s(format!("    {t}"), C::Dim)])) } }
    if x.1 != "begins" { return o } o.push(B::L(vec![])); o.push(B::L(vec![s("It counts from the next start on.", C::Dim)])); o
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test] fn the_same_choices_in_settings_json() {
        for i in 1..ALL.len() { assert_eq!(KEPT[i].1.len(), ALL[i].4.len(), "{}", KEPT[i].0) }
        let t = r#"{"settings":[{"key":"appearance.theme","value":"dark","changed":true},{"key":"terminal.mouse","value":false,"changed":true},{"key":"terminal.keyBar","value":"all","changed":false},{"key":"terminal.oldValues","value":"7 days","changed":true}],"wrong":[]}"#;
        assert_eq!(said(t), [(0, 1), (5, 1), (8, 1)]); assert!(said("").is_empty());
    }
    #[test] fn every_choice() { let mut a = Settings::first(); for i in 0..ALL.len() { for n in 1..=ALL[i].4.len() { a.turn(i, 1); assert_eq!(a.get(i), n % ALL[i].4.len()) } a.turn(i, -1); assert_eq!(a.get(i), ALL[i].4.len() - 1) } assert_eq!(ALL[LEFT].1, "left side"); a.turn(8, 1); a.turn(8, -1); assert_eq!(a.days(), None) }
}
