//! The tab Query: SQL, documents, keys and formulas.
use crate::edit::Edit;
use crate::view::{Page, View};
pub const KINDS: [&str; 4] = ["SQL", "Documents", "Keys", "Formulas"];
pub struct Query { pub kind: usize, pub text: [Edit; 4], pub values: Vec<Edit>, pub on: usize, pub page: Page, pub cur: usize, pub top: usize, pub right: usize, pub said: String, pub wait: Option<u64>, pub all: bool }
impl Default for Query { fn default() -> Self { Query { kind: 0, text: [""; 4].map(Edit::lines), values: vec![], on: 0, page: Page::default(), cur: 0, top: 0, right: 0, said: String::new(), wait: None, all: false } } }
impl Query {
    /// What F5 runs while nothing is written yet
    pub fn first(&self, v: &View) -> String { match self.kind { 0 => { let n = if v.var("table").is_empty() { &v.rows.name } else { v.var("table") }; if n.is_empty() || n == "\0" { "SHOW TABLES".into() } else { format!("SELECT * FROM {} LIMIT 100", if n.chars().all(|c| c.is_ascii_alphanumeric() || c == '_') { n.to_string() } else { format!("\"{}\"", n.replace('"', "\"\"")) }) } } 1 => "show collections".into(), 2 => "KEYS *".into(), _ => String::new() } }
    /// How many values $1, $2 .. the SQL wants; what stands in quotes is no place for one
    pub fn places(&self) -> usize { if self.kind != 0 { return 0 } let (mut n, mut q, mut it) = (0, None, self.text[0].t.iter().peekable()); while let Some(c) = it.next() { match q { Some(x) => if *c == x { q = None }, None => if *c == '\'' || *c == '"' { q = Some(*c) } else if *c == '$' { let mut v = 0usize; while let Some(d) = it.peek().and_then(|d| d.to_digit(10)) { v = (v * 10 + d as usize).min(99); it.next(); } n = n.max(v) } } } n.min(20) }
    pub fn command(&self, v: &View, plan: bool) -> Vec<String> {
        let t = self.text[self.kind].text(); let t = t.trim(); let mut o: Vec<String> = vec![["sql", "doc", "key", "blocks"][self.kind].into(), v.var("at").into()]; if t.is_empty() { return vec![] }
        if self.kind < 3 { if !v.var("db").is_empty() && self.kind != 2 { o.push("--db".into()); o.push(v.var("db").into()) } if self.kind != 2 { o.push("--json".into()) } if self.all && self.kind < 2 { o.push("--tx".into()) } }
        if self.kind == 0 { for x in self.values.iter().take(self.places()) { o.push("-p".into()); o.push(x.text()) } }
        o.push(if plan { format!("EXPLAIN {t}") } else if t.starts_with('-') { format!(" {t}") } else { t.into() }); o
    }
}
