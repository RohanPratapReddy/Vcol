//! What may happen without asking: whether a command only looks, and how commands are filled in from what is chosen.
#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Effect {
    /// changes nothing, whatever its words say
    Look,
    /// commands of a language: vcol is asked first with --read-only, and refuses when they change something
    Ask,
    /// changes, writes or starts something, or is not known here
    Change,
}
/// Every option that is written in short form at once, like -qo, is looked through too
fn has(a: &[String], short: char, long: &str) -> bool { a.iter().any(|w| w == long || (w.starts_with(long) && w[long.len()..].starts_with('=')) || (short != ' ' && w.starts_with('-') && !w.starts_with("--") && w[1..].contains(short))) }
/// The words that are no options. Options with a value of their own leave it here, so more words than expected mean: not known
fn bare(a: &[String]) -> Vec<&str> { a.iter().filter(|w| !w.starts_with('-') || *w == "-").map(|w| w.as_str()).collect() }
const TABLE: [&str; 6] = ["-t", "--table", "--db", "--user", "--key", "--seal-key"];
fn without(a: &[String], opts: &[&str]) -> Vec<String> { let mut o = vec![]; let mut i = 0; while i < a.len() { if opts.contains(&a[i].as_str()) { i += 2 } else { o.push(a[i].clone()); i += 1 } } o }

pub fn effect(a: &[String]) -> Effect {
    use Effect::*;
    let Some(c) = a.first().map(|x| x.as_str()) else { return Look }; let r = &a[1..];
    if has(r, 'h', "--help") && r.iter().any(|w| w == "--help" || w == "-h") { return Look }
    // any command can write its answer into a file, or change a sealed one
    if has(r, 'o', "--output") || has(r, ' ', "--seal-change") { return Change }
    let short = without(r, &TABLE); let b = bare(&short); let word = b.get(1).copied().unwrap_or(""); let dry = has(r, ' ', "--dry-run");
    let look = match c {
        "ls" | "cat" | "head" | "tail" | "wc" | "stat" | "du" | "file" | "schema" | "code" | "diff" | "grep" | "find" | "cut" | "get" | "step" | "log" | "verify" | "sum" | "audit" | "mounts" | "tables" | "help" | "version" => true,
        "sql" | "query" | "doc" | "key" => return Ask,
        "blocks" => { let t = r.join(" ").to_lowercase(); !t.contains("excel") && !t.contains("\\u") && !r.iter().any(|w| w.starts_with("-f") || w.starts_with("--file")) }
        "programs" => !has(r, ' ', "--approve"),
        "text" => !has(r, ' ', "--clear") && !has(r, ' ', "--drop"),
        "set" | "rm" => dry,
        "db" => matches!(word, "" | "list") && b.len() <= 2,
        "rules" | "note" => !has(r, 'f', "--file") && !has(r, ' ', "--remove") && b.len() <= 1,
        "dataset" => matches!(word, "" | "list") || (word == "vacuum" && dry),
        "versions" => !has(r, ' ', "--drop-before") && !has(r, ' ', "--pack"),
        "scope" => b.len() <= 1,
        "repair" => !["--fix", "--backup", "--protect", "--rescue", "--add"].iter().any(|w| has(r, ' ', w)),
        "check" => !has(r, ' ', "--remember") && !has(r, ' ', "--forget"),
        "perms" => r.iter().all(|w| !w.starts_with("--") || matches!(w.as_str(), "--json" | "--quiet")),
        "history" => { let x = without(&short, &["--limit", "--skip", "--who", "--kind", "--from", "--to"]); let b = bare(&x); (b.len() <= 1 || b[1..] == ["state"]) && !has(r, ' ', "--most") }
        "config" => matches!(b.first().copied().unwrap_or(""), "" | "list" | "check"),
        "id" => b.len() == 1,
        "filelog" => matches!(word, "" | "state" | "list") && !has(r, ' ', "--most"),
        "describe" => matches!(word, "" | "list" | "get"),
        "work" => r.iter().any(|w| w == "--state"),
        "icon" => b == ["state"],
        "addon" => matches!(b.first().copied().unwrap_or(""), "list" | "table"),
        "replica" => matches!(word, "" | "status"),
        "partitions" => matches!(b.first().copied().unwrap_or(""), "list" | "read" | "where") || (b.first() == Some(&"limits") && !r.iter().any(|w| w.starts_with("--limit"))),
        "archive" => matches!(word, "" | "list" | "find" | "grep" | "cat" | "info" | "test"),
        "fs" => matches!(word, "ls" | "stat" | "cat" | "versions" | "old" | "users" | "tenants" | "rules" | "why" | "check"),
        "net" => matches!(b.first().copied().unwrap_or(""), "ls" | "ping" | "stat"),
        "ver" => { let n = b.len(); match word { "" | "status" | "log" | "show" | "tables" | "compare" | "who" | "conflicts" | "path" | "verify" => true, "branch" | "label" => n <= 2 && !r.iter().any(|w| matches!(w.as_str(), "--delete" | "-d" | "--rename" | "--protect" | "--close")), "stash" => b.get(2) == Some(&"list"), "merge" | "clean" | "rebase" => dry && !has(r, ' ', "--purge") && !has(r, ' ', "--finish") && !has(r, ' ', "--stop"), _ => false } }
        _ => false,
    };
    if look { Look } else { Change }
}
/// Languages: the words with which vcol refuses every change by itself
pub fn read_only(a: &[String]) -> Vec<String> { let mut o = a.to_vec(); if !o.iter().any(|w| w == "--read-only") { o.insert(1, "--read-only".into()) } o }
/// Can it keep the old values, and does not do so yet?
pub fn keeps(a: &[String]) -> bool { matches!(a.first().map(|x| x.as_str()), Some("set" | "rm" | "append" | "key" | "restore" | "sql" | "doc")) && !a.iter().any(|w| matches!(w.as_str(), "--keep" | "--keep-days" | "--dry-run" | "--undo" | "--drop" | "--read-only" | "--help" | "-h") || w.starts_with("--keep-days=")) }
/// The same change, with the old values kept for so many days; 0: for ever. SQL and documents know only days: there it is said by hand
pub fn kept(a: &[String], days: u32) -> Vec<String> {
    let lang = matches!(a.first().map(|x| x.as_str()), Some("sql" | "doc")); let w: Vec<String> = if days == 0 && !lang { vec!["--keep".into()] } else { vec!["--keep-days".into(), if days == 0 { 36500 } else { days }.to_string()] };
    // behind the first word of a key command everything belongs to that command: options stand right behind the file
    let mut o = a.to_vec(); let i = if a.first().is_some_and(|x| x == "key") { let f = file(a); o.iter().position(|x| *x == f).map_or(1, |i| i + 1) } else { o.iter().position(|x| x == "--").unwrap_or(o.len()) }; o.splice(i..i, w); o
}
/// The same change without keeping anything
pub fn let_go(a: &[String]) -> Vec<String> { let mut o = vec![]; let mut skip = false; for (i, w) in a.iter().enumerate() { if skip { skip = false; continue } if a[..i].iter().any(|x| x == "--") { o.push(w.clone()); continue } match w.as_str() { "--keep" => {} "--keep-days" => skip = true, _ => o.push(w.clone()) } } o }
/// Was it refused only because the old values could not be kept?
pub fn cannot(err: &str) -> bool { ["cannot keep them", "has triggers", "holds no old values", "cannot be kept, neither", "versions belong to its partitions"].iter().any(|w| err.contains(w)) }
/// Of several commands the one that failed, as vcol says it: "command 3 failed. .."
pub fn failed(err: &str) -> Option<u32> { err.lines().find_map(|l| l.strip_prefix("command ")?.split_once(" failed").and_then(|x| x.0.parse().ok())) }
/// Where vcol goes on: ".. --from 3 goes on there"
fn from(err: &str) -> Option<u32> { err.lines().filter(|l| l.starts_with("command ")).find_map(|l| l.split_once("--from ")?.1.split(' ').next()?.parse().ok()) }
fn said(a: &[String], w: &str) -> Option<u32> { a.iter().position(|x| x == w).and_then(|i| a.get(i + 1)).and_then(|x| x.parse().ok()) }
/// The first of the commands that is still to be done
pub fn begin(a: &[String], err: &str) -> u32 { from(err).or(said(a, "--from")).unwrap_or(1).max(1) }
/// What is still to be done, with the one command that failed keeping nothing. None: nobody knows what was done
pub fn rest(a: &[String], err: &str) -> Option<Vec<String>> {
    if a.iter().any(|w| w == "--keep-going") { return None }
    let Some(n) = failed(err) else { return if a.iter().any(|w| w == "--from") { None } else { Some(let_go(a)) } };
    // answered once already, and it failed again: no second question about the same command
    if said(a, "--for-good") == Some(n) { return None }
    let mut o = vec![]; let mut skip = false; for w in a { if skip { skip = false; continue } if w == "--from" || w == "--for-good" { skip = true; continue } o.push(w.clone()) }
    let begin = begin(a, err); let mut w: Vec<String> = vec!["--for-good".into(), n.to_string()]; if begin > 1 { w.extend(["--from".into(), begin.to_string()]) }
    let i = o.iter().position(|x| x == "--").unwrap_or(o.len()); o.splice(i..i, w); Some(o)
}
/// Those that ask by themselves before they delete something for good
pub fn dry(a: &[String]) -> Option<Vec<String>> {
    let c = a.first()?; let word = a.get(2).map(|x| x.as_str()).unwrap_or("");
    if (c == "rm" && !a.iter().any(|w| w == "--drop" || w == "-c")) || c == "set" || (c == "ver" && matches!(word, "clean" | "merge") && !a.iter().any(|w| matches!(w.as_str(), "--finish" | "--stop"))) || (c == "dataset" && word == "vacuum") { let mut o = let_go(a); o.push("--dry-run".into()); Some(o) } else { None }
}
/// Work that goes on until it is stopped
pub fn endless(a: &[String]) -> bool { let w = |i: usize| a.get(i).map(|x| x.as_str()).unwrap_or(""); match w(0) { "app" | "mount" => true, "net" => a.iter().any(|x| x == "serve" || x == "follow"), "replica" => a.iter().skip(2).any(|x| x == "serve" || x == "follow"), _ => false } }
/// Nothing for this program: it would need a terminal of its own
pub fn needs_terminal(a: &[String]) -> bool { a.first().is_some_and(|c| c == "shell" || c == "tui") }
/// Words that must not be shown again: values for -p, and passwords in files are never in them anyway
pub fn quiet(a: &[String]) -> bool { a.iter().any(|w| w == "-p" || w.starts_with("--param")) }
/// The file that a command changes: two changes of one file go one after the other
pub fn file(a: &[String]) -> String { let i = if matches!(a.first().map(|x| x.as_str()), Some("partitions" | "net" | "addon")) { 2 } else { 1 }; let n = if a.first().is_some_and(|c| c == "import") { 2 } else { i }; a.iter().filter(|w| !w.starts_with('-')).nth(n).or_else(|| a.get(i)).map(|w| w.split('@').next().unwrap_or("").to_string()).unwrap_or_default() }

/// Fills `t` in. `{name}` is a value, `[..]` is left out when a value in it is empty, `".."` is one word, `{q:name}` a name and `{s:name}` a text of SQL,
/// `{w:name}` several words, `{?name}` nothing: only whether it is set, `{T}` the table that is meant, `<{name}` goes to the standard input
pub fn fill(t: &str, get: &dyn Fn(&str) -> Option<String>) -> Result<(Vec<String>, Option<String>), String> {
    let (mut o, mut input) = (vec![], None); let mut part: Vec<String> = vec![]; let (mut deep, mut empty) = (false, false);
    let mut it = t.chars().peekable();
    while let Some(c) = it.next() {
        let out = |o: &mut Vec<String>, part: &mut Vec<String>, deep: bool, w: Vec<String>| if deep { part.extend(w) } else { o.extend(w) };
        match c {
            ' ' => {}
            '[' => { deep = true; empty = false; part.clear() }
            ']' => { if !empty { o.append(&mut part) } deep = false }
            _ => {
                let q = c == '"'; let mut w = String::new(); let mut many = None; let mut p = if q { it.next() } else { Some(c) };
                while let Some(c) = p {
                    if (q && c == '"') || (!q && c == ' ') { break }
                    if c == '{' {
                        let mut n = String::new(); for c in it.by_ref() { if c == '}' { break } n.push(c) }
                        let (kind, name) = n.split_once(':').unwrap_or(if let Some(x) = n.strip_prefix('?') { ("?", x) } else { ("", &n) });
                        let v = if name == "T" { let (d, t) = (get("db").unwrap_or_default(), get("table").unwrap_or_default()); let mut a = vec![]; if !t.is_empty() { if !d.is_empty() { a.extend(["--db".to_string(), d]) } a.extend(["-t".to_string(), t]) } many = Some(a); String::new() } else { get(name).unwrap_or_default() };
                        if v.is_empty() && many.is_none() { if deep { empty = true } else { return Err(name.trim_start_matches('.').to_string()) } }
                        match kind { "?" => {} "q" => w += &format!("\"{}\"", v.replace('"', "\"\"")), "s" => w += &format!("'{}'", v.replace('\'', "''")), "w" => many = Some(crate::run::words(&v)?), _ => w += &v }
                    } else { w.push(c) }
                    if !q && it.peek() == Some(&']') { break }
                    p = it.next();
                }
                if let Some(m) = many { out(&mut o, &mut part, deep, m) } else if !q && w.starts_with('<') { if !empty { input = Some(w[1..].to_string()) } } else { out(&mut o, &mut part, deep, vec![w]) }
            }
        }
    }
    Ok((o, input))
}
/// A name of a file that looks like an option is none
pub fn path(p: &str) -> String { if p.starts_with('-') { format!("./{p}") } else { p.into() } }

#[cfg(test)]
mod tests {
    use super::*;
    fn e(t: &str) -> Effect { effect(&crate::run::words(t).unwrap()) }
    #[test]
    fn looks() {
        for t in ["ls .", "config list x --json", "config check", "id a.vcol", "filelog a.vcol", "filelog a.vcol state", "describe a.vcol get 1", "cat a.vcol -t x -w 'id = 1'", "ver a.vcol log main --json", "ver a.vcol branch", "ver a.vcol label --json", "ver a.vcol stash list", "archive a.vcol list notes", "fs a.vcol why /x anna", "partitions list s.ptn.lku", "partitions limits s.ptn.lku", "set a.vcol x=1 --row 1 --dry-run", "dataset d list --at 2", "history a.vcol state --json", "history a.vcol --json --limit 5", "perms a.vcol --json", "versions a.vcol -t x", "scope a.vcol -t x --json", "rules a.vcol -t x --db main", "repair a.vcol", "work --state", "replica a.vcol status", "db a.vcol list", "rm --help"] { assert_eq!(e(t), Effect::Look, "{t}") }
        for t in ["sql a.vcol 'select 1'", "key a.vcol 'get a'"] { assert_eq!(e(t), Effect::Ask) }
    }
    #[test]
    fn changes() {
        for t in ["cat a.vcol -o b", "config tidy", "config drop a.dvcol", "config out a.dvcol b", "id new a.vcol", "filelog a.vcol on", "filelog a.vcol discard", "describe a.vcol drop 1", "cat a.vcol -qo b", "ls --output=b", "ls a --seal-change", "set a.vcol x=1 --row 1", "rm a.vcol --all", "ver a.vcol branch dev", "ver a.vcol branch dev --delete", "ver a.vcol label big 3", "ver a.vcol stash", "ver a.vcol stash save", "ver a.vcol merge dev", "ver a.vcol clean --purge -w 'a = 1' --dry-run --purge", "archive a.vcol rm x", "archive a.vcol pack x", "fs a.vcol rm /x", "fs a.vcol log off", "partitions add s t f", "partitions limits s --limit-rows 5", "history a.vcol on", "history a.vcol off", "perms a.vcol --deny d", "versions a.vcol --pack", "scope a.vcol north -w 'a = 1'", "rules a.vcol -t x -f r.json", "note a.vcol --remove", "repair a.vcol --fix", "check a.vcol --remember", "blocks a.vcol '{\"do\":\"excel\"}'", "blocks a.vcol -f x.json", "programs a.vcol --approve", "text a.qvcol --clear", "app .", "net serve d", "net put h f", "mount a b", "work x", "nothing", "icon on", "addon on x", "db a.vcol drop b", "vacuum a.vcol", "import a b"] { assert_eq!(e(t), Effect::Change, "{t}") }
    }
    #[test]
    fn keeping() {
        let w = |t: &str| crate::run::words(t).unwrap(); let k = |t: &str, d| kept(&w(t), d).join(" ");
        assert_eq!(k("rm a.vcol --row 1", 30), "rm a.vcol --row 1 --keep-days 30"); assert_eq!(k("rm a.vcol --row 1", 0), "rm a.vcol --row 1 --keep"); assert_eq!(k("sql a.vcol x", 0), "sql a.vcol x --keep-days 36500"); assert_eq!(k("set --row 1 -- -a.vcol x=1", 7), "set --row 1 --keep-days 7 -- -a.vcol x=1");
        for t in ["rm a.vcol --row 1", "sql a.vcol x", "set --row 1 -- -a.vcol --keep=1"] { assert_eq!(let_go(&kept(&w(t), 30)), w(t)) }
        for t in ["rm a.vcol -t x --drop", "restore a.vcol --undo", "rm a.vcol --row 1 --keep", "set a.vcol x=1 --keep-days 3", "import a b", "sql a.vcol --read-only x"] { assert!(!keeps(&w(t)), "{t}") } assert!(keeps(&w("sql a.vcol --keep-going x")));
let r = |c: &str, e: &str| rest(&w(c), e).map(|x| x.join(" "));
        assert_eq!(r("rm a.vcol --all --keep-days 30", "vcol rm: it cannot keep them").unwrap(), "rm a.vcol --all");
        assert_eq!(r("sql a.vcol x --keep-days 30", "vcol sql: no\ncommand 3 failed. Those up to number 2 are done: --from 3 goes on there").unwrap(), "sql a.vcol x --keep-days 30 --for-good 3 --from 3");
        assert_eq!(r("sql a.vcol x --keep-days 30", "command 4 failed. Number 1 is done: --from 2 goes on there").unwrap(), "sql a.vcol x --keep-days 30 --for-good 4 --from 2");
        assert_eq!(r("sql a.vcol x --keep-days 30", "command 1 failed, nothing of the others was done").unwrap(), "sql a.vcol x --keep-days 30 --for-good 1");
        assert_eq!(r("sql a.vcol x --keep-days 30 --for-good 3 --from 3", "command 5 failed. Those up to number 4 are done: --from 5 goes on there").unwrap(), "sql a.vcol x --keep-days 30 --for-good 5 --from 5");
        assert_eq!(r("sql a.vcol x --keep-days 30 --for-good 3 --from 3", "command 4 failed, nothing of the others was done now"), None.or(Some("sql a.vcol x --keep-days 30 --for-good 4 --from 3".to_string())));
        assert_eq!(r("sql a.vcol x --keep-days 30 --for-good 3 --from 3", "command 3 failed, nothing of the others was done now"), None); assert_eq!(r("sql a.vcol x --keep-going --keep-days 30", "no"), None);
    }
    #[test]
    fn filled() {
        let g = |n: &str| match n { "file" => Some("a b.vcol".into()), "note" => Some("it's".into()), "table" => Some("o".into()), "db" => Some("main".into()), "files" => Some("x 'y z'".into()), "no" => Some(String::new()), _ => None };
        assert_eq!(fill("ver {file} commit [-m {note}] [--author {no}] {T}", &g).unwrap().0, ["ver", "a b.vcol", "commit", "-m", "it's", "--db", "main", "-t", "o"]);
        assert_eq!(fill("sql {file} \"grant x to {q:table} {s:note}\" {w:files} <{note}", &g).unwrap(), (vec!["sql".into(), "a b.vcol".into(), "grant x to \"o\" 'it''s'".into(), "x".into(), "y z".into()], Some("it's".into())));
        assert_eq!(fill("rm {gone}", &g).unwrap_err(), "gone"); assert_eq!(fill("x --a={note}", &g).unwrap().0, ["x", "--a=it's"]);
    }
}
