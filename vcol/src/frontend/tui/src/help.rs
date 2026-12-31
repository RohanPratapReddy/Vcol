//! The commands of vcol and their options, read from its own help texts: a new option is here as soon as vcol knows it.
use crate::edit::Edit;
#[derive(Clone)]
pub struct Field { pub short: String, pub long: String, pub meta: String, pub text: String, pub val: Edit, pub on: bool, pub needed: bool, pub many: bool, pub every: bool, pub words: Vec<String> }
#[derive(Clone, Default)]
pub struct Form { pub cmd: String, pub usage: String, pub say: String, pub body: Vec<String>, pub fields: Vec<Field>, pub cur: usize, pub top: usize, pub every: bool }
#[derive(Clone)]
pub struct Cmd { pub group: String, pub name: String, pub text: String }

/// `vcol help`: the groups with their commands
pub fn list(t: &str) -> Vec<Cmd> {
    let mut o: Vec<Cmd> = vec![]; let mut g = String::new();
    for l in t.lines().skip(1) {
        if let Some(x) = l.strip_prefix("  ") { if let Some((n, t)) = x.split_once("  ") { if !g.is_empty() && !n.is_empty() && n.chars().all(|c| c.is_ascii_lowercase()) { o.push(Cmd { group: g.clone(), name: n.into(), text: t.trim().into() }) } } }
        else if !l.is_empty() { g = if l.chars().all(|c| c.is_ascii_alphabetic()) { l.into() } else { String::new() } }
    }
    o
}
/// The words of `vcol ver`, with a sentence for each
pub const VER: [(&str, &str); 31] = [("init", "begin versions of a file"), ("status", "what is not committed"), ("log", "the versions of a branch"), ("show", "one version"), ("tables", "the tables of a version"), ("compare", "what is different between two"), ("who", "who changed a cell last"), ("verify", "is every version whole?"), ("commit", "make a version of the changes"), ("branch", "list, make, change branches"), ("switch", "the branch that is meant when none is named"), ("path", "where the file of a version is"), ("stash", "put changes aside"), ("discard", "forget the changes"), ("merge", "bring a branch into another one"), ("conflicts", "what is to be decided"), ("resolve", "decide a conflict"), ("finish", "end a merge"), ("stop", "give a merge up"), ("rebase", "put a branch on top of another one"), ("pick", "one version only"), ("revert", "a new version that takes one back"), ("squash", "several versions into one"), ("reset", "the branch points to another version"), ("label", "names for versions"), ("export", "a version as a file"), ("complete", "a complete file, no diff"), ("keep", "a version stays for good"), ("clean", "remove versions, or rows from all"), ("limits", "when a version becomes complete"), ("rebuild", "make the list of versions anew")];

fn option(l: &str) -> Option<Field> {
    let t = l.strip_prefix("  ")?; let (short, r) = if let Some(r) = t.strip_prefix("    ") { ("", r) } else { let r = t.get(2..)?.strip_prefix(", ")?; (t.get(..2)?, r) };
    if !r.starts_with("--") || !(short.is_empty() || short.starts_with('-')) { return None }
    let (head, text) = r.split_once("  ").unwrap_or((r, "")); let (long, meta) = head.split_once(' ').unwrap_or((head, ""));
    Some(Field { short: short.into(), long: long.into(), meta: meta.trim().into(), text: text.trim().into(), val: Edit::default(), on: false, needed: false, many: text.contains("again for"), every: false, words: vec![] })
}
/// What stands between "vcol COMMAND" and the options: FILE, COLUMN=VALUE...
fn places(usage: &str, cmd: &str) -> Vec<Field> {
    let mut o: Vec<Field> = vec![]; let u = usage.strip_prefix("vcol ").unwrap_or(usage).split(" | ").next().unwrap_or(""); let skip = cmd.split(' ').next().unwrap_or(""); let u = u.strip_prefix(skip).unwrap_or(u);
    let mut deep = 0usize; let mut after = false;                                                // after an option its value is no place of its own
    for w in u.split_whitespace() {
        let open = w.matches('[').count(); let name = w.trim_matches(|c| "[]|()".contains(c)); let shut = w.matches(']').count(); deep += open; let free = deep > 0;
        let bare = name.trim_end_matches("..."); let is = bare.chars().any(|c| c.is_ascii_uppercase()) && !bare.chars().any(|c| c.is_ascii_lowercase()) || bare.starts_with("NEW.") || bare.contains(".ptn") || bare.contains("ours|");
        if name.starts_with('-') { after = !w.contains(']') } else if after { after = false } else if is && !bare.is_empty() { let many = w.contains("...") || u.contains(&format!("{w} ...")) || bare == "WHAT"; o.push(Field { short: String::new(), long: bare.into(), meta: String::new(), text: String::new(), val: Edit::default(), on: false, needed: !free, many, every: false, words: vec![] }) }
        deep = deep.saturating_sub(shut);
    }
    o
}
/// The words that a text begins with: "unpack, list: replace what is there"
fn meant(t: &str, before: &[String]) -> Vec<String> {
    let Some((h, _)) = t.split_once(": ") else { return vec![] }; if h == "the same" { return before.to_vec() }
    let w: Vec<String> = h.split(", ").map(|x| x.to_string()).collect(); if w.iter().all(|x| !x.is_empty() && !x.contains(' ') && x.chars().all(|c| c.is_ascii_lowercase() || c == '-')) { w } else { vec![] }
}
pub fn form(cmd: &str, t: &str) -> Form {
    let mut f = Form { cmd: cmd.into(), ..Form::default() }; let mut it = t.lines(); f.usage = it.next().unwrap_or("").trim().into(); let (mut every, mut options) = (false, false); let mut before = vec![]; f.fields = places(&f.usage, cmd);
    for l in it {
        if l == "For every command" { every = true; continue } if l == "Options" { options = true; continue }
        if let Some(mut o) = option(l) { options = true; o.every = every || (cmd.starts_with("ver ") && matches!(o.long.as_str(), "--json" | "--quiet" | "--yes" | "--help")); o.words = if every { vec![] } else { meant(&o.text, &before) }; if !o.words.is_empty() { before = o.words.clone() } f.fields.push(o) }
        else if options { if !l.trim().is_empty() { if let Some(x) = f.fields.last_mut() { x.text += " "; x.text += l.trim() } } }
        else if f.say.is_empty() { f.say = l.trim().into() } else { f.body.push(l.into()) }
    }
    while f.body.first().is_some_and(|x| x.trim().is_empty()) { f.body.remove(0); } while f.body.last().is_some_and(|x| x.trim().is_empty()) { f.body.pop(); }
    if cmd.starts_with("ver ") { for x in &mut f.fields { x.words.clear() } }
    f
}
impl Form {
    /// Commands with words of their own, like `archive FILE unpack`: which one is meant
    pub fn word(&self) -> String { if !matches!(self.cmd.as_str(), "archive" | "fs" | "dataset" | "partitions" | "net" | "addon" | "replica" | "db") { return String::new() } self.fields.iter().find(|f| f.long == "WHAT").map(|f| f.val.text().split_whitespace().next().unwrap_or("").to_string()).unwrap_or_default() }
    /// The fields that count now: those of the other words are left out
    pub fn seen(&self) -> Vec<usize> { let w = self.word(); self.fields.iter().enumerate().filter(|(_, f)| f.every == self.every && (w.is_empty() || f.words.is_empty() || f.words.contains(&w))).map(|(i, _)| i).collect() }
    /// Fills in what is known: `words` as they would stand behind the command
    pub fn fill(&mut self, words: &[String]) {
        let mut i = 0; let mut place = 0;
        while i < words.len() {
            let w = &words[i]; i += 1;
            if let Some(f) = self.fields.iter_mut().find(|f| w.starts_with('-') && (&f.long == w || &f.short == w)) { if f.meta.is_empty() { f.on = true } else if i < words.len() { f.val = Edit::new(&words[i]); i += 1 } continue }
            let n: Vec<usize> = (0..self.fields.len()).filter(|&k| !self.fields[k].long.starts_with('-')).collect(); let Some(&k) = n.get(place).or(n.last()) else { continue };
            let last = place + 1 >= n.len(); let f = &mut self.fields[k]; let q = if f.many { crate::run::shown(std::slice::from_ref(w)) } else { w.clone() }; let old = f.val.text(); f.val = Edit::new(&if old.is_empty() || !last { q } else { format!("{old} {q}") }); if !(last || f.many && f.long != "WHAT") { place += 1 }
        }
        self.cur = self.seen().iter().position(|&k| self.fields[k].needed && self.fields[k].val.t.is_empty()).unwrap_or(0);
    }
    pub fn args(&self) -> Result<Vec<String>, String> {
        let mut o: Vec<String> = vec![]; let mut c = self.cmd.split(' '); o.push(c.next().unwrap_or("").into()); let word = c.next(); let w = self.word();
        for f in self.fields.iter().filter(|f| !f.long.starts_with('-')) {
            let v = f.val.text(); if v.is_empty() { if f.needed { return Err(format!("{} is needed", f.long)) } } else if f.many || f.long == "WHAT" || f.long.contains("SET.ptn") { o.extend(crate::run::words(&v)?) } else { o.push(v) }
            if let (Some(x), true) = (word, o.len() == 2) { o.push(x.into()) }
        }
        if let (Some(x), true) = (word, o.len() < 2) { o.push(x.into()) }
        for f in self.fields.iter().filter(|f| f.long.starts_with('-') && (w.is_empty() || f.words.is_empty() || f.words.contains(&w))) {
            if f.meta.is_empty() { if f.on { o.push(f.long.clone()) } } else { let v = f.val.text(); if !v.is_empty() { if f.many { for x in crate::run::words(&v)? { o.push(f.long.clone()); o.push(x) } } else { o.push(f.long.clone()); o.push(v) } } }
        }
        Ok(o)
    }
}
/// Values that an option can have, where its help lists them
pub fn choices(cmd: &str, f: &Field) -> Vec<&'static str> {
    match (cmd, f.long.as_str()) {
        ("export", "--to") => vec!["csv", "jsonl", "xlsx", "vcol", "postgres", "mysql", "sqlite", "mongo", "redis", "graphml", "node-link", "mtx"], ("import" | "append", "--from") => vec!["csv", "jsonl", "xlsx", "postgres", "mysql", "sqlite", "mongo", "redis", "pickle", "marshal", "java", "v8", "gob"], ("partitions", "--by") => vec!["rows", "sizes", "shuffle", "value", "hash"], ("partitions", "--unit") => vec!["year", "month", "day"],
        ("fs", "--mode") => vec!["linux", "mask8", "mask16"], ("fs", "--kind") => vec!["user", "group", "role"], ("fs", "--below") => vec!["this", "below", "both"], ("seal", "--cipher") => vec!["auto", "aes", "chacha"], ("perms", "--set") => vec!["all", "readonly", "append-only", "no-delete", "inbox", "locked"], (_, "--color") => vec!["auto", "always", "never"], (_, "--protect" | "--close" | "--internal") if f.meta == "on|off" => vec!["on", "off"],
        ("archive", "WHAT") => vec!["list", "pack", "unpack", "find", "grep", "cat", "put", "rm", "mv", "info", "test", "clean", "repack"], ("dataset", "WHAT") => vec!["list", "add", "remove", "compact", "vacuum"], ("partitions", "WHAT") => vec!["list", "create", "add", "pack", "append", "update", "delete", "read", "export", "where", "limits", "clean", "rotate", "rebuild"], ("net", "WHAT") => vec!["serve", "ls", "get", "put", "sql", "work", "follow", "ping"], ("addon", "WHAT") => vec!["add", "list", "table", "set", "on", "off", "remove", "test", "run"], ("replica", "WHAT") => vec!["status", "init", "serve", "follow", "promote", "leave", "wait"], ("db", "WHAT") => vec!["list", "create", "drop", "rename", "detach", "wal", "to-plain"],
        ("fs", "WHAT") => vec!["make", "put", "get", "ls", "stat", "cat", "mkdir", "mv", "ln", "rm", "chmod", "chown", "attr", "keep", "save", "versions", "old", "restore", "forget", "user-add", "member", "users", "why", "rule", "rules", "rule-rm", "tenant", "tenants", "data-files", "log", "check", "alike", "join", "clean"],
        _ => vec![],
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn a_form() {
        let t = "vcol set FILE COLUMN=VALUE...\n\nchange values\n\nvcol set shop.vcol\n\nOptions\n  -t, --table [DB.]TABLE         which table\n      --all                      all rows\n\nFor every command\n  -q, --quiet                    only errors\n";
        let mut f = form("set", t); assert_eq!(f.fields.len(), 5); assert_eq!(f.say, "change values"); assert!(f.args().is_err());
        f.fill(&["a b.vcol".into(), "x=1".into(), "y=2 3".into(), "-t".into(), "o".into(), "--all".into()]); assert_eq!(f.args().unwrap(), ["set", "a b.vcol", "x=1", "y=2 3", "--table", "o", "--all"]);
    }
    #[test]
    fn a_word_of_ver() { let t = "vcol ver FILE branch [NAME [--from VERSION] [--rename NEW]]\n  lists\n      --json                   the answer as JSON\n      --from VERSION           branch: begins there\n"; let mut f = form("ver branch", t); f.fill(&["s.vcol".into(), "dev".into(), "--from".into(), "3".into()]); assert_eq!(f.args().unwrap(), ["ver", "s.vcol", "branch", "dev", "--from", "3"]) }
    #[test]
    fn words_leave_options_out() { let t = "vcol archive FILE [WHAT ...]\n\na folder\n\nOptions\n      --depth N                  list: only N deep\n      --owners                   pack, put: keep owner\n      --xattr                    the same: attributes\n"; let mut f = form("archive", t); assert_eq!(f.seen().len(), 5); f.fill(&["d.vcol".into(), "pack".into(), "a b".into(), "--xattr".into()]); assert_eq!(f.seen().len(), 4); assert_eq!(f.args().unwrap(), ["archive", "d.vcol", "pack", "a b", "--xattr"]) }
}
