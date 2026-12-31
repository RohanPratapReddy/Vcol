//! The bar of keys at the bottom, as nano has it: always the keys that count just now. And the pages that explain them all.
use crate::app::{App, Focus};
use crate::grid::{width, Grid, C};
use crate::help;
use crate::json::J;
use crate::keys::{key, Code, Key};
use crate::run::Out;
use crate::view::{s, tabs, Act, Kind, Look, Page, Row, Tab, Tbl, View, B, W};

/// Keys that work on every screen; the most needed ones stand first, for terminals with little room
pub const ALWAYS: [(&str, &str, &str); 21] = [
    ("F1", "Help", "What the keys of this screen do, all keys, all commands, how to do things, settings. Also ?"),
    ("Ctrl+P", "All commands", "Every command of vcol: type a few letters of it, or of what it does. Enter shows its form with all options. Also /"),
    ("Esc", "Back, stop", "Stops what is being read, closes a window, takes a filter away, or goes back to the screen before"),
    ("Ctrl+Q", "Quit", "Ends the program. While something runs you are asked first"),
    ("F9", "Settings", "Colours, lines, this bar of keys, how long old values are kept .."),
    ("Ctrl+O", "Go to ..", "Files, other computers, jobs, add-ons, help, settings"),
    ("Ctrl+F", "Find here", "A text on this screen, or in the whole table; F3 goes to the next place, Shift+F3 to the one before"),
    ("Tab", "Next part", "From the rows to the line for commands, to the left side, and round again"),
    ("Shift+Tab", "Mode", "Look only: nothing can be changed. Ask first: every change is shown before it is done. Change: at once"),
    ("Ctrl+Z", "Undo", "Takes the last change back, as long as its old values were kept"),
    (":", "Type a command", "Goes to the line at the bottom, for commands as you would type them in a terminal"),
    ("Ctrl+E", "Recent files", "Files that were open before, also from the last time. Letters shorten the list"),
    ("Ctrl+G", "Grid lines", "The lines in tables on, off"),
    ("Ctrl+B", "Left side", "The list on the left side on, off"),
    ("Alt+1", "A tab by number", "Alt+1 to Alt+9: the tabs above have numbers. [ and ] go to the tab before and the next one; Up from the first line goes up to the tabs, there Left and Right"),
    ("F3", "Find next", "The next place with the text of Ctrl+F; Shift+F3 the one before"),
    ("Ctrl+R", "Search earlier ones", "All commands typed before, or in the tab Query all queries, also from the last time. Letters shorten the list, Enter takes one to change or run it"),
    ("Alt+Left", "Screen before", "As Esc, but it never stops anything"),
    ("Alt+Right", "Forward again", "To the screen that you came back from"),
    ("Ctrl+D", "Half a page down", "Ctrl+U goes half a page up"),
    ("Ctrl+L", "Read again", "Everything on the screen is read anew, also what other programs have changed"),
];
const MOVING: [(&str, &str, &str); 5] = [("Up Down", "Move", "Also PgUp, PgDn, Home, End, and the wheel of the mouse"), ("Left Right", "Columns", "The column before or after; on other pages sideways through long lines"), ("Enter", "Open", "Opens what is chosen"), ("Space", "Choose", "Marks a line, for something that is done with several"), ("y", "Copy", "Copies the chosen line")];
const LINE: [(&str, &str, &str); 7] = [("Enter", "Run it", "Runs the command. A command alone, without anything behind it, opens its form"), TEXT, ("Up", "Earlier one", "Goes through the commands typed before; Down goes forward"), ("Tab", "Complete", "Finishes a command, an option after -, a table after -t, a column after -c, or a file; several: a list. Grey text behind the cursor is how you went on last time, Right takes it; on an empty line it goes to the next part"), ("Ctrl+R", "Search earlier", "All commands typed before; letters shorten the list"), ("!", "!! !$ earlier one", "!! is the last command, !$ its last word, !wc the last one that began with wc. Enter shows what it becomes, and Enter once more runs it. Alt+. puts the last word in at once"), ("Esc", "Leave the line", "Back to the screen above")];
const SIDE: [(&str, &str, &str); 3] = [("Up", "Move", "Up and Down"), ("Enter", "Open it", "Opens the table, branch, folder or state that is chosen"), ("Tab", "To the right", "Into the tab on the right side")];
const TEXT: (&str, &str, &str) = ("Left", "Right: in the text", "Left and Right move the cursor in what you type, or click where it shall be; Ctrl+Left and Ctrl+Right by words, Home and End. Backspace and Del delete there; Ctrl+U all before it, Ctrl+K all behind it, Ctrl+W the word before it. Ctrl+Y puts back what was deleted so, also somewhere else. Ctrl+Z takes typing back, Alt+E does it again");
const TABS: [(&str, &str, &str); 4] = [("Left", "Tab before", "The tab on the left; it opens at once"), ("Right", "Next tab", "The tab on the right"), ("Down", "Into this tab", "Down or Enter: into what the tab shows"), ("1", "A tab by number", "1 to 9")];
const QUERY: [(&str, &str, &str); 7] = [TEXT, ("F5", "Run it", "Runs what is written. Only reading runs at once; changes are asked for as the mode says"), ("F4", "SQL, documents ..", "The next language: SQL, documents, keys, formulas"), ("F6", "Show the plan", "How SQL would be done, without doing it"), ("F7", "All or nothing", "Several commands of SQL as one: when one fails, none of them is done"), ("Ctrl+R", "Earlier ones", "What was run before, in this session"), ("Tab", "To the answer", "First to the values for $1, $2 .., then to the answer")];
const ANSWER: [(&str, &str, &str); 5] = [("e", "Edit the text", "Back into the text"), ("Enter", "One row", "The whole row, one value below the other"), ("y", "Copy the row", "As JSON"), ("F5", "Run it again", "The same once more"), ("Tab", "Next part", "To the line for commands")];

type Line = (String, String);
/// "Ctrl+P" as a key; None: more than one key
pub fn press(t: &str) -> Option<Key> {
    let k = |c| Some(key(c)); if let Some(c) = t.strip_prefix("Ctrl+") { return c.chars().next().map(|c| Key { ctrl: true, ..key(Code::Char(c.to_ascii_lowercase())) }) } if let Some(c) = t.strip_prefix("Alt+") { if c.len() > 1 && !c.contains("..") { return press(c).map(|k| Key { alt: true, ..k }) } return c.chars().next().map(|c| Key { alt: true, ..key(Code::Char(c)) }) }
    match t { "Enter" => k(Code::Enter), "Esc" => k(Code::Esc), "Space" => k(Code::Char(' ')), "Tab" => k(Code::Tab), "Shift+Tab" => Some(Key { shift: true, ..key(Code::Tab) }), "Back" => k(Code::Back), "Up" => k(Code::Up), "Down" => k(Code::Down), "Left" => k(Code::Left), "Right" => k(Code::Right), _ => if let Some(n) = t.strip_prefix('F').and_then(|n| n.parse().ok()) { k(Code::F(n)) } else { let mut c = t.chars(); match (c.next(), c.next()) { (Some(c), None) => k(Code::Char(c)), _ => None } } }
}
fn upper(t: &str) -> String { let mut c = t.chars(); c.next().map(|x| x.to_uppercase().collect::<String>() + c.as_str()).unwrap_or_default() }
/// What a command of a key looks like: {q:table} becomes TABLE
fn runs(w: &W) -> String {
    let t = match w { W::Do(t) => t.to_string(), W::With(_, _, t) => t.to_string(), W::Form(c, t) => format!("{c} {t}"), W::Fn(_) => return String::new() }; let mut o = String::from("vcol "); let mut it = t.chars();
    while let Some(c) = it.next() { if c != '{' { o.push(c); continue } let n: String = it.by_ref().take_while(|c| *c != '}').collect(); if n.starts_with('?') { continue } let n = n.rsplit([':', '.']).next().unwrap_or("").to_string(); o += &match n.as_str() { "T" => "-t TABLE".to_string(), "path" | "file" | "at" => "FILE".into(), x => x.to_uppercase() } } o.trim_end().into()
}
/// What a key does that belongs to this program and is no single command
fn about(f: &str, name: &str) -> String {
    match f {
        "open" => "Opens it: a folder, a table, a database, a dataset, an archive .. What it is, is found out from its bytes.", "new" => "A new database, table, dataset, set of partitions, archive, file system, or a pair of keys: a list to choose from.", "import" => "CSV, JSON lines, Excel, dumps of other databases, trees and graphs become a .vcol file. A form with all options opens.", "safety" => "Opens the page for this file with: is it whole, mending it, what may be done with it, signing, sealing, encrypting, keys.",
        "choose" => "Marks this line and goes to the next one. What is marked can be joined with j, or compared with d.", "join" => "The chosen files as one table, as one file with several tables, or as a set of partitions.", "diff" => "What is different between two files: mark two of them first, or type their names.",
        "repeat" => "Gives this cell the value that you typed last with e: for the same change in several places.",
        "edit" => "Another value for this cell. The change is shown, and the old value is kept as the settings say.", "add" => "A new row: a line for each column. What stays empty becomes null.", "append" => "Adds the rows of a CSV, JSON lines or .vcol file.", "drop" => "Deletes this row, or all that are marked. They come back with Ctrl+Z, or in the tab Versions, while old values are kept.", "mark" => "Marks this row and goes to the next one, to delete, copy or export several.", "value" => "The whole value, however long it is; JSON one member below the other.",
        "filter" => "Only the rows with certain values: a list of the values of this column to choose from. w writes a condition by hand, like price > 10 and city = Oslo.", "sort" => "By one column or several, smallest or largest first.", "goto" => "Jumps to a row by its number.", "copy" => "This value, or the marked rows.", "export" => "These rows as CSV, JSON lines, Excel, a dump for another database, or .vcol.", "scope" => "Gives the marked rows and this column a name, for versions of their own.", "whose" => "Who changed this cell last, in files with branches.", "undo" => "Takes the last change back, as long as its old values were kept.",
        "branches" => "Versions with branches, like dev and main, beside the file. A file without them gets version 1 first.", "version" => "The table as it was in that version. It can be looked at, filtered and exported, not changed.", "work" => "The table of this branch, to look at and to change.", "compare" => "Two versions or branches side by side, cell by cell.", "before" => "The table as it was before that change.", "delete" => "Deletes it. Is it a version that others are built on, vcol says so and leaves it.",
        "rules" => "Keys, checks, defaults and links of the table, as JSON.", "note" => "Text that is kept beside the file about the table.", "program" => "A new trigger, function, procedure or script.", "write" => "Commands of SQL that are kept in the file beside this one, to be run later.", "history" => "Only what somebody did, only one kind of change, or only some days.",
        "inside" => "A folder opens, a file is shown.", "up" => "The folder above.", "hunt" => "A text in the files, or names like *.txt.", "pack" => "A folder becomes one small file. It is proved before the file is there.", "who" => "Whose rights are explained.", "as" => "The files as another user sees them.", "ids" => "In which files rows with these ids are.", "now" => "Back from an earlier state to the newest one.",
        "seal" => "Closes the file with your key or a password: everybody can read it, every change is found.", "hide" => "A new file that only certain people can open.", "host" => "Its address, your key, and its public key.", "job" => "All that the job has said.", "stop" => "Stops the job. An unfinished change leaves nothing behind.",
        "setting" => "The next choice. It counts at once and is kept.", "settings back" => "The choice before.", "defaults" => "All settings as they were in the beginning.", "help press" => "Closes this page and presses that key for you.", "help form" => "Closes this page and opens the form of the command: every option with a place for its value.", "help find" => "Only the lines with a word.", "help text" => "The whole text on the whole screen.",
        _ => return upper(name) + ".",
    }.into()
}
fn act(a: &Act) -> (String, String, String, String) { let r = runs(&a.what); let say = match &a.what { W::Fn(f) => about(f, a.name), W::With(t, f, _) => format!("{t}. You are asked for: {}.", if f.is_empty() { "nothing".into() } else { f.iter().map(|x| x.1.to_lowercase()).collect::<Vec<_>>().join(", ") }), W::Form(..) => "Opens the form of this command: every option with a place for its value.".into(), W::Do(_) => upper(a.name) + "." }; (a.key.into(), upper(a.name), r, say) }
fn acts_of(t: &Tab) -> Vec<(String, String, String, String)> { let k = |a: &[(&str, &str, &str)]| a.iter().map(|x| (x.0.to_string(), x.1.to_string(), String::new(), x.2.to_string())).collect::<Vec<_>>(); if t.look == Look::Query { let mut o = k(&QUERY); for mut x in k(&ANSWER) { if x.0.len() == 1 || x.0 == "Enter" { x.1 = format!("{} (in the answer)", x.1); o.push(x) } } o } else { t.acts.iter().map(act).collect() } }
pub fn kind_name(k: Kind) -> &'static str { match k { Kind::Folder => "List of files", Kind::Table => "Table", Kind::Db => "Database", Kind::Ver => "Branches", Kind::Dataset => "Dataset", Kind::Parts => "Partitions", Kind::Archive => "Archive", Kind::Fs => "File system", Kind::Safety => "Safety of a file", Kind::Network => "Network", Kind::Jobs => "Jobs", Kind::Addons => "Add-ons", Kind::Keys => "Help and settings" } }
const KINDS: [Kind; 13] = [Kind::Folder, Kind::Table, Kind::Db, Kind::Ver, Kind::Dataset, Kind::Parts, Kind::Archive, Kind::Fs, Kind::Safety, Kind::Network, Kind::Jobs, Kind::Addons, Kind::Keys];

impl App {
    /// As it is written on the screen: ^Q, as nano does, or Ctrl+Q
    pub fn key_name(&self, k: &str) -> String { if self.set.names == 0 { if let Some(c) = k.strip_prefix("Ctrl+") { return format!("^{c}") } } k.into() }
    /// The keys that count just now: those of the screen, and those that work everywhere
    fn now(&self) -> (Vec<Line>, Vec<Line>) {
        let p = |a: &[(&str, &str, &str)]| a.iter().map(|x| (x.0.to_string(), x.1.to_string())).collect::<Vec<Line>>();
        if !self.over.is_empty() { return (self.foot.clone(), vec![("Ctrl+Q".into(), "Quit".into())]) }
        if self.asked.is_some() { let mut o: Vec<Line> = self.buttons().iter().map(|b| (b.1.to_string(), b.0.to_string())).collect(); o.push(("Enter".into(), "Take the chosen".into())); o.push(("Right".into(), "Choose".into())); o.push(("Esc".into(), "No".into())); return (o, vec![("Ctrl+Q".into(), "Quit".into())]) }
        let mut g: Vec<Line> = p(&ALWAYS[..14]); let t = self.tab(); let q = &self.v().query;
        let undo = |g: &mut Vec<Line>| for x in g.iter_mut() { if x.0 == "Ctrl+Z" { x.1 = "Undo typing".into() } };
        let own = match self.focus {
            Focus::Line => { g.retain(|x| !matches!(x.0.as_str(), "Esc" | "Tab" | ":" | "Ctrl+E")); undo(&mut g); p(&LINE) }
            Focus::Tabs => { g.retain(|x| x.0 != "Tab"); p(&TABS) }
            Focus::Side => { g.retain(|x| x.0 != "Tab"); p(&SIDE) }
            Focus::Main if t.look == Look::Query => { g.retain(|x| x.0 != "Tab" && (q.on > 2000 || x.0 != ":" && x.0 != "Ctrl+E")); if q.on <= 2000 { undo(&mut g) } if q.on > 2000 { p(&ANSWER) } else { let mut o = p(&QUERY); if q.kind != 0 { o.retain(|x| !matches!(x.0.as_str(), "F6" | "F7")) } else if q.all { for x in &mut o { if x.0 == "F7" { x.1 = "All or nothing: on".into() } } } if q.text[q.kind].t.is_empty() { o.push(("Right".into(), "Take the example".into())) } o } }
            Focus::Main => { let mut o: Vec<Line> = t.acts.iter().map(|a| (a.key.to_string(), upper(a.name))).collect(); if !o.iter().any(|x| x.0 == "y") && t.look == Look::Page { o.push(("y".into(), "Copy the line".into())) } if self.set.vim == 1 { for x in &mut o { if matches!(x.0.as_str(), "h" | "j" | "k" | "l" | "G") { x.0 = format!("Alt+{}", x.0) } } } o }
        }; let mut own = own; let n = tabs(self.v().kind).len();
        // how to get to the other tabs stands first
        if n > 1 && self.focus == Focus::Main { let mut o = vec![(format!("Alt+1..{n}"), "Choose a tab".to_string())]; if t.look != Look::Query || q.on > 2000 { o.push(("[".into(), "Tab before".into())); o.push(("]".into(), "Next tab".into())) } o.append(&mut own); own = o } (own, g)
    }
    fn cells(&self, w: usize) -> (usize, usize) { let (a, b) = self.now(); let m = a.iter().chain(&b).map(|x| width(&self.key_name(&x.0)) + width(&x.1) + 4).max().unwrap_or(16).clamp(16, 25); let n = (w / m).max(1); (n, w / n) }
    /// How many lines the bar takes
    pub fn bar_lines(&self, w: usize, h: usize) -> usize { let most = match self.set.bar { 0 => (h / 5).clamp(2, 7), 1 => 2, _ => 1 }; let most = if h < 14 { 1 } else { most }; let (a, b) = self.now(); let (n, _) = self.cells(w); (a.len().div_ceil(n) + b.len().div_ceil(n)).clamp(1, most) }
    pub fn bar(&self, g: &mut Grid, r: usize, w: usize, lines: usize) -> Vec<(usize, usize, usize, Key)> {
        let (mut own, mut all) = self.now(); let (n, cell) = self.cells(w); let mut hits = vec![];
        if own.len().div_ceil(n) + all.len().div_ceil(n) > lines {
            // no room for all: one line of those that work everywhere, and help says the rest
            if lines == 1 { let quit = all.iter().position(|x| x.0 == "Ctrl+Q").map(|i| all.remove(i)); if !all.is_empty() && all[0].0 == "F1" { own.insert(0, all[0].clone()) } own.truncate(n.saturating_sub(1).max(1)); if n > 1 { own.extend(quit) } all.clear() }
            else { all.truncate(n); let room = (lines - 1) * n; if own.len() > room { let more = own.len() + 1 - room; own.truncate(room - 1); own.push(("F1".into(), format!("{more} more keys"))) } else { let left = lines - own.len().div_ceil(n); let (_, a) = self.now(); all = a; all.truncate(left * n) } }
        }
        let first = own.len().div_ceil(n);
        for (from, l) in [(0, &own), (first, &all)] { for (i, (k, t)) in l.iter().enumerate() { let y = r + from + i / n; if y >= r + lines { break } let x = i % n * cell; let end = (x + cell).min(w); let z = g.tag(y, x + 1, end, &self.key_name(k), C::OnMain, C::Main, true); g.put(y, z + 1, end, &crate::grid::cut(t, end.saturating_sub(z + 1)), C::Ink, false); if let Some(k) = press(k) { hits.push((y, x, end, k)) } } }
        hits
    }

    // -------------------------------------------------------------- the pages of help
    pub fn help_page(&self) -> Page {
        let v = self.v(); let find = v.var("find").to_lowercase(); let mut p = Page::default(); let fits = |x: &[&str]| find.is_empty() || x.iter().any(|t| t.to_lowercase().contains(&find));
        let row = |cells: Vec<(String, C)>, d: Vec<(&str, String)>| Row { cells, data: J::Obj(d.into_iter().map(|(k, v)| (k.to_string(), J::Str(v))).collect()) }; let heads = |h: &[&str]| h.iter().map(|x| (x.to_string(), false)).collect::<Vec<_>>();
        let line = |g: Option<&str>, a: &(String, String, String, String)| { let mut c = vec![]; if let Some(g) = g { c.push(s(g, C::Table)) } c.push(s(self.key_name(&a.0), C::Command)); c.push(s(&a.1, C::Ink)); if g.is_none() { c.push(s(crate::grid::cut(&a.3, 90), C::Dim)) } row(c, vec![("key", a.0.clone()), ("name", a.1.clone()), ("runs", a.2.clone()), ("say", a.3.clone()), ("at", g.unwrap_or("").into())]) };
        let k3 = |a: &[(&str, &str, &str)]| a.iter().map(|x| (x.0.to_string(), x.1.to_string(), String::new(), x.2.to_string())).collect::<Vec<_>>();
        match v.tab {
            0 => {
                let under = self.views.len().checked_sub(2).map(|i| &self.views[i]); let (title, own) = match under { Some(u) => { let t = &tabs(u.kind)[u.tab]; (format!("{}, tab {}", kind_name(u.kind), t.name), acts_of(t)) } None => ("This screen".into(), vec![]) };
                p.facts = title.clone(); p.left.push(B::T(Tbl { title: title.clone(), heads: heads(&["Key", "What it does", "In more words"]), rows: own.iter().map(|a| line(None, a)).collect(), none: "This screen has no keys of its own.".into() }));
                p.left.push(B::T(Tbl { title: "On every screen".into(), heads: heads(&["Key", "What it does", "In more words"]), rows: k3(&ALWAYS).iter().map(|a| line(None, a)).collect(), none: String::new() }));
            }
            1 => {
                let mut r = vec![]; for (g, a) in [("On every screen", k3(&ALWAYS)), ("In a list", k3(&MOVING)), ("The tabs above", k3(&TABS)), ("Line for commands", k3(&LINE)), ("Left side", k3(&SIDE))] { for x in &a { if fits(&[g, &x.0, &x.1, &x.3]) { r.push(line(Some(g), x)) } } }
                for k in KINDS { let mut seen = 0; for t in tabs(k) { if k == Kind::Folder && seen > 0 { break } seen += 1; let g = if k == Kind::Folder { "List of files".to_string() } else { format!("{}, {}", kind_name(k), t.name) }; for x in acts_of(t) { if fits(&[&g, &x.0, &x.1, &x.2, &x.3]) { r.push(line(Some(&g), &x)) } } } }
                p.facts = format!("{} keys", r.len()); p.left.push(B::T(Tbl { title: String::new(), heads: heads(&["Where", "Key", "What it does"]), rows: r, none: "No key says that. f looks for something else.".into() }));
            }
            2 => {
                let mut c: Vec<(String, String, String)> = self.commands.iter().map(|c| (c.group.clone(), c.name.clone(), c.text.clone())).collect(); let mut g: Vec<String> = vec![]; for x in &c { if !g.contains(&x.0) { g.push(x.0.clone()) } } c.sort_by_key(|x| g.iter().position(|y| *y == x.0)); c.extend(help::VER.iter().map(|x| ("Branches".to_string(), format!("ver {}", x.0), x.1.to_string())));
                let r: Vec<Row> = c.iter().filter(|x| fits(&[&x.0, &x.1, &x.2])).map(|x| row(vec![s(&x.0, C::Table), s(&x.1, C::Command), s(&x.2, C::Ink)], vec![("cmd", x.1.clone())])).collect(); p.facts = format!("{} commands", r.len());
                p.left.push(B::T(Tbl { title: String::new(), heads: heads(&["For", "Command", "What it does"]), rows: r, none: if self.commands.is_empty() { "reading .." } else { "No command says that. f looks for something else." }.into() }));
            }
            3 => {
                let r: Vec<Row> = HOW.iter().filter(|x| fits(&[x.0, x.1, x.2])).map(|x| row(vec![s(x.0, C::Table), s(x.1, C::Ink)], vec![("name", x.1.into()), ("steps", x.2.into())])).collect(); p.facts = format!("{} things to do", r.len());
                p.left.push(B::T(Tbl { title: String::new(), heads: heads(&["About", "I want to .."]), rows: r, none: "Nothing about that. f looks for something else.".into() }));
            }
            _ => return self.set.page(),
        }
        if !find.is_empty() && v.tab > 0 { p.left.insert(0, B::L(vec![s("only with ", C::Dim), s(v.var("find"), C::Text), s("   f, then an empty word: all again", C::Dim)])) } p
    }
    pub fn help_named(&mut self, n: &str, find: Option<String>) {
        let d = self.v().row().map(|r| r.data.clone()).unwrap_or(J::Null);
        match n {
            "help press" => { let k = d.get("key").show(); let moves = self.set.vim == 1 && matches!(k.as_str(), "h" | "j" | "k" | "l" | "G"); if let Some(k) = press(&k) { self.back(); self.key(Key { alt: k.alt || moves, ..k }) } }
            "help form" => { let c = d.get("cmd").show(); if !c.is_empty() { self.back(); let w = self.known(&c); self.form(&c, w) } }
            "help text" => { let l = self.v().state().map(|x| x.detail.clone()).unwrap_or_default(); if !l.is_empty() { let title = [d.get("cmd").show(), d.get("name").show()].into_iter().find(|x| !x.is_empty()).unwrap_or_default(); self.over.push(crate::app::Over::Show { title, left: l, cur: 0, top: 0, right: 0 }) } }
            "help find" => if let Some(t) = find { self.vm().set("find", t.trim()); if let Some(st) = self.vm().state_mut() { st.cur.clear(); st.of.clear() } self.refill() }
            _ => {}
        }
    }
}
pub fn key_right(_: &View, j: &J, _: &Out) -> Vec<B> {
    let l = |t: &str, c: C| B::L(vec![s(t, c)]); let mut o = vec![B::H(j.get("name").show()), l("", C::Dim)]; if !j.get("at").show().is_empty() { o.push(B::L(vec![s("Where    ", C::Dim), s(j.get("at").show(), C::Table)])) }
    o.push(B::L(vec![s("Key      ", C::Dim), s(j.get("key").show(), C::Command)])); o.push(l("", C::Dim)); o.push(l(&j.get("say").show(), C::Ink)); let r = j.get("runs").show(); if !r.is_empty() { o.push(l("", C::Dim)); o.push(l("The command it runs", C::Dim)); o.push(l(&r, C::Command)) } o
}
pub fn command_detail(_: &View, j: &J) -> Option<Vec<String>> { let c = j.get("cmd").show(); if c.is_empty() { return None } Some(if let Some(w) = c.strip_prefix("ver ") { vec!["ver".into(), "x".into(), w.into(), "--help".into()] } else { vec!["help".into(), c] }) }
pub fn command_right(_: &View, _: &J, o: &Out) -> Vec<B> {
    let mut r = vec![];
    for l in if o.out.is_empty() { &o.err } else { &o.out }.lines() {
        let t = l.trim_start(); let deep = l.len() - t.len(); let one = |t: &str, c: C| B::L(vec![s(t, c)]);
        // an option, and below it what it does: side by side they need more room than there is
        if t.starts_with('-') && deep >= 2 { let (a, b) = t.split_once("  ").unwrap_or((t, "")); r.push(one(&format!("  {a}"), C::Command)); if !b.trim().is_empty() { r.push(one(&format!("      {}", b.trim()), C::Mid)) } }
        else if deep > 20 { r.push(one(&format!("      {t}"), C::Mid)) } else { r.push(one(l, if t.starts_with("vcol ") { C::Command } else if l == "Options" || l == "For every command" { C::Table } else { C::Ink })) }
    } r
}
pub fn how_right(_: &View, j: &J, _: &Out) -> Vec<B> { let mut o = vec![B::H(j.get("name").show()), B::L(vec![])]; for (i, x) in j.get("steps").show().split('|').enumerate() { let x = x.trim(); if let Some(c) = x.strip_prefix("or: ") { o.push(B::L(vec![s("or type  ", C::Dim), s(c, C::Command)])) } else { o.push(B::L(vec![s(format!("{}  ", i + 1), C::Dim), s(x, C::Ink)])) } o.push(B::L(vec![])) } o }

/// About, what somebody wants, and the steps with | between them
const HOW: [(&str, &str, &str); 55] = [
    ("Begin", "change something, not only look", "Press Shift+Tab: the line above the keys goes from Look only to Ask first.|Every change is now shown before it is done: y does it, n does not.|or: mode ask"),
    ("Begin", "find a command", "Press Ctrl+P and type a word, like excel or delete.|Up and Down choose, Enter opens the form of the command with all its options."),
    ("Begin", "see the options of a command", "F1, tab Commands: the text for the chosen command is on the right side. v shows it on the whole screen.|Enter opens its form."),
    ("Begin", "type a command myself", "Press : and type it as in a terminal; vcol in front may be left out.|Tab completes commands and names of files, Up brings earlier ones back."),
    ("Begin", "go to another tab, like Databases or Query", "Press Alt and its number, or [ and ] for the one before and the next.|Or go Up from the first line: Left and Right choose a tab, Down goes into it.|Or click it."),
    ("Begin", "correct something in the middle of what I typed", "Click where the cursor shall be, or go there with Left and Right; Ctrl with them goes by words, Home and End to the ends.|Then type, or delete with Backspace and Del."),
    ("Begin", "find a text on the screen or in a table", "Press Ctrl+F and type it: in the tab Rows the whole table is searched, elsewhere what is shown.|F3 goes to the next place, Shift+F3 to the one before."),
    ("Begin", "use a command from before again", "Press Ctrl+R and type some letters of it; Enter puts it into the line.|Or in the line: Up, or begin to type and press Right when it stands there in grey.|In the line !! is the last command, and !$ its last word."),
    ("Begin", "open a file from last time", "Press Ctrl+E, type some letters of its name, Enter.|or: recent"),
    ("Begin", "give a long command a short name", "Press : and type alias, a name, = and the command.|or: alias big = cat orders.vcol -w \"total > 100\"|From now on: big. What you write behind it is added. alias shows all, unalias big takes it away."),
    ("Begin", "undo what I typed", "Ctrl+Z in a text takes typing back, Alt+E does it again. Ctrl+Y puts in what Ctrl+U, Ctrl+K or Ctrl+W deleted.|Outside of a text Ctrl+Z takes back the last change to the file."),
    ("Begin", "go back", "Esc goes back one step, everywhere."),
    ("Files", "open a file", "Choose it in the list of files, then Enter.|or: open shop.vcol"),
    ("Files", "make a new file", "In the list of files press n and choose what it shall be: database, table, dataset, partitions, archive, file system, keys."),
    ("Files", "bring CSV, JSON or Excel in", "In the list of files choose the file and press i.|The form asks for the name of the new file; -t puts it as a table into a database.|or: import orders.csv orders.vcol"),
    ("Files", "get CSV, JSON or Excel out", "Open the table, press o.|or: export orders.vcol orders.xlsx"),
    ("Files", "join several files", "In the list of files mark them with Space, then j."),
    ("Files", "see what is different between two files", "Mark both with Space, then d.|or: diff a.vcol b.vcol"),
    ("Rows", "change a value", "Tab Rows: go to the cell with the arrows, press e, type the new value, Enter."),
    ("Rows", "give several cells the same value", "Change the first one with e. Then go to the next cell and press . for the same value."),
    ("Rows", "add a row", "Tab Rows: a. A line for each column; what stays empty becomes null."),
    ("Rows", "delete rows", "Tab Rows: mark them with Space, then x. Without a mark it is the row where you are."),
    ("Rows", "see only some rows", "Tab Rows: go to a column, press f and choose values with Space. w writes a condition, like price > 10 and city = Oslo.|Esc takes the filter away."),
    ("Rows", "sort", "Tab Rows: s. Space: smallest first, largest first, not at all. Enter."),
    ("Rows", "read one long value", "Go to the cell and press Enter."),
    ("Undo", "take the last change back", "Ctrl+Z.|or: undo"),
    ("Undo", "get rows back that were deleted earlier", "Open the table, tab Versions: choose the change, g goes back to before it.|This works as long as old values are kept: F9 says how long."),
    ("Undo", "delete something for good", "When a change is asked for, press g instead of y: nothing of it is kept."),
    ("Queries", "ask with SQL", "Open a file, tab Query, write SQL, F5 runs it.|or: sql shop.vcol \"SELECT * FROM orders\""),
    ("Queries", "use commands for documents or keys", "Tab Query: F4 goes from SQL to documents, keys and formulas."),
    ("Queries", "give values without quoting them", "Write $1, $2 .. in the text; places for the values appear below it."),
    ("Queries", "run several commands, all or none", "Tab Query: separate them with ; and switch F7 on before F5."),
    ("Columns", "add, rename or drop a column", "Tab Columns: a adds, r renames, t gives another type, x drops."),
    ("Database", "make a table", "Open the database, tab Query: CREATE TABLE people (id BIGINT, name TEXT), then F5."),
    ("Database", "make triggers and procedures", "Open the database, tab Programs: n. Programs from others run only after y allows them on this computer."),
    ("Database", "give other people rights", "Open the database, tab Users: n makes a user, g gives a right."),
    ("Database", "back up while others work", "In the list of files: b. Or in the database, tab Copies: b."),
    ("Database", "give free space back", "Open the database, tab Care: v."),
    ("Branches", "work on a branch, like dev", "Open the table and press B: the file gets versions. Then b makes a branch.|t opens the table of the branch; change it.|Tab Changes: c commits."),
    ("Branches", "bring dev into main", "On the page of the branches, tab Merge: m begins.|Is a cell changed in both, 1 takes ours, 2 theirs, 3 another value. f finishes."),
    ("Branches", "see who changed a cell", "Tab Rows, go to the cell: w."),
    ("Dataset", "use a folder of files as one table", "In the list of files: n, dataset. Then a adds files. The tab Rows shows all of them as one table."),
    ("Partitions", "cut a large table into many files", "In the list of files: n, partitions. Only the files that are needed are read."),
    ("Archive", "pack a folder into one file", "In the list of files: n, archive.|or: archive photos.vcol pack photos"),
    ("Archive", "take something out of an archive", "Open it, choose the file, u unpacks it; U unpacks all."),
    ("File system", "keep folders and files with rights in one file", "In the list of files: n, file system. In it p puts files in, g gets them out; the tabs Rights and People say who may do what."),
    ("Safety", "check that a file is whole", "In the list of files: v. Is it damaged, k opens the page where f mends it."),
    ("Safety", "encrypt a file", "In the list of files: k, tab Seal, h.|A forgotten password or a lost key: nobody can open it any more."),
    ("Safety", "make a pair of keys", "In the list of files: k, tab Keys, n. NAME.key stays with you, NAME.pub is for everybody."),
    ("Network", "get a file from another computer", "Ctrl+O, network: c connects, g gets the file."),
    ("Network", "let others in", "Ctrl+O, network, tab Serve: s."),
    ("Jobs", "see what runs, or stop it", "Ctrl+O, jobs: Enter shows what it says, x stops it."),
    ("This program", "change colours, lines or this bar of keys", "F9: Space goes to the next choice."),
    ("This program", "move with h j k l as in vim", "F9, Keys for moving. The letters that had another meaning need Alt then; the bar of keys says which."),
    ("This program", "use it with a screen reader", "Start it with: vcol tui --plain"),
];
#[cfg(test)]
mod tests {
    use super::*;
    #[test] fn every_key_can_be_pressed() { for k in KINDS { for t in tabs(k) { for a in t.acts { assert!(press(a.key).is_some(), "{}", a.key); assert!(!act(a).3.is_empty()) } } } for l in [&ALWAYS[..], &TABS, &LINE, &SIDE, &QUERY, &ANSWER] { for x in l { assert!(press(x.0).is_some(), "{}", x.0) } } }
    #[test] fn what_a_key_runs() { assert_eq!(runs(&W::Do("verify {.path}")), "vcol verify FILE"); assert_eq!(runs(&W::With("", &[], "mv {file} {.name} {new} {T}")), "vcol mv FILE NAME NEW -t TABLE") }
}
