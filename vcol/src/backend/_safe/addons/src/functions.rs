//! Functions of add-ons in formulas, SQL and the SDKs: the sixth use, `functions` (.dmp/design/addon-functions.md).
//!
//!   =SHOP.PRICE([amount], [rate])            SELECT shop.price(amount, rate) FROM sales
//!
//! An add-on says in `describe` (protocol 2) which functions it has; Vcol calls them with whole blocks of rows (columns.rs), never a call per row. All rules of the port stay: a process of its own
//! behind the locks of the launcher, everything that comes back checked here, only the owner switches on, conditions only narrow.
//!
//! Three rules come from patents (section 11) and must not be given up without new advice: no function takes source code as an input (no PY..., nothing like =PY("...")); everything a function
//! depends on stands in the formula; nothing is monitored and nothing answers in place of a missing add-on: a formula with a function that is not there is not accepted.
#![forbid(unsafe_code)]
use crate::columns::{self, Column, Kind, Type};
use crate::conditions::{Asker, Conditions, Now, Place};
use crate::message::{kind, Answer};
use crate::process::Talk;
use crate::registry::{self, Entry};
use crate::wire::{Dec, Enc};
use crate::words::{printable, Text, Use};
use crate::{invalid, Refusal, Result};
use std::sync::Arc;

/// Prefixes that an add-on with functions may not have.
const NEVER: &[&str] = &["PY", "PYTHON", "EXEC", "EVAL", "CODE", "SCRIPT"];
pub const BLOCK_FIRST: u32 = 256;
pub const BLOCK_MOST: u32 = 8192;
pub const BLOCK_BYTES: u64 = 4 << 20;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FnKind { Row, All, List }
impl FnKind {
    pub fn number(self) -> u8 { match self { FnKind::Row => 1, FnKind::All => 2, FnKind::List => 3 } }
    pub fn word(self) -> &'static str { match self { FnKind::Row => "row", FnKind::All => "all", FnKind::List => "list" } }
    fn from_number(n: u8) -> Result<Self> { Ok(match n { 1 => FnKind::Row, 2 => FnKind::All, 3 => FnKind::List, _ => return invalid(format!("{n} is no kind of function")) }) }
    pub fn from_word(w: &str) -> Result<Self> { Ok(match w { "row" => FnKind::Row, "all" => FnKind::All, "list" => FnKind::List, _ => return invalid("a kind is row, all or list") }) }
}

/// One input. `default` is the value of an optional one, as it would stand in a formula (a number, "text", TRUE); None: required.
#[derive(Debug, Clone, PartialEq)]
pub struct Input { pub name: String, pub ty: Type, pub default: Option<String>, pub repeated: bool, pub blank_pass: bool, pub about: Text }

#[derive(Debug, Clone, PartialEq)]
pub struct Function {
    /// Without the prefix: PRICE, TILL.ADD. Upper case.
    pub name: String,
    pub inputs: Vec<Input>,
    pub result: Type,
    pub result_blank: bool,
    pub kind: FnKind,
    /// The same inputs always give the same result.
    pub same: bool,
    pub about: Text,
}
fn name_ok(s: &str, most: usize) -> bool {
    (1..=most).contains(&s.len()) && s.split('.').all(|p| !p.is_empty() && p.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_')) && s.as_bytes()[0].is_ascii_alphabetic()
}
impl Function {
    pub fn write(&self, e: &mut Enc) {
        e.text(&self.name);
        e.list(&self.inputs, |e, i| {
            e.text(&i.name);
            i.ty.write(e);
            e.u8(u8::from(i.default.is_some())).text(i.default.as_deref().unwrap_or("")).u8(u8::from(i.repeated)).u8(u8::from(i.blank_pass)).text(i.about.as_str());
        });
        self.result.write(e);
        e.u8(u8::from(self.result_blank)).u8(self.kind.number()).u8(u8::from(self.same)).text(self.about.as_str());
    }
    pub fn read(d: &mut Dec<'_>) -> Result<Self> {
        let name = d.text(200)?.to_owned();
        let inputs = d.list(64, |d| {
            let name = d.text(40)?.to_owned();
            let ty = Type::read(d)?;
            let has = d.flag()?;
            let def = d.text(200)?.to_owned();
            Ok(Input { name, ty, default: has.then_some(def), repeated: d.flag()?, blank_pass: d.flag()?, about: Text::new(d.text(800)?)? })
        })?;
        let result = Type::read(d)?;
        let f = Self { name, inputs, result, result_blank: d.flag()?, kind: FnKind::from_number(d.u8()?)?, same: d.flag()?, about: Text::new(d.text(800)?)? };
        f.check()?;
        Ok(f)
    }
    pub fn check(&self) -> Result<()> {
        if !name_ok(&self.name, 160) || self.name.bytes().any(|b| b.is_ascii_lowercase()) { return invalid(format!("'{}' is no name of a function: capital letters, digits, _ and dots", printable(&self.name, 40))); }
        let mut optional = false;
        for (k, i) in self.inputs.iter().enumerate() {
            if !name_ok(&i.name, 40) || i.name.contains('.') { return invalid(format!("{}: '{}' is no name of an input", self.name, printable(&i.name, 40))); }
            if self.inputs[..k].iter().any(|o| o.name.eq_ignore_ascii_case(&i.name)) { return invalid(format!("{}: the input {} stands there twice", self.name, i.name)); }
            if i.repeated && k + 1 != self.inputs.len() { return invalid(format!("{}: only the last input can be repeated", self.name)); }
            if i.default.is_some() { optional = true; } else if optional && !i.repeated { return invalid(format!("{}: a required input after an optional one", self.name)); }
            if self.kind == FnKind::Row && i.ty.kind == Kind::List { return invalid(format!("{}: a function of kind row takes values, not lists", self.name)); }
        }
        Ok(())
    }
    /// How many inputs a call may have.
    pub fn arity(&self) -> (usize, Option<usize>) {
        let need = self.inputs.iter().filter(|i| i.default.is_none() && !i.repeated).count();
        let most = if self.inputs.last().is_some_and(|i| i.repeated) { None } else { Some(self.inputs.len()) };
        (need, most)
    }
    /// The input that stands at place k of a call (the last one repeats).
    pub fn input_at(&self, k: usize) -> Option<&Input> {
        self.inputs.get(k).or_else(|| self.inputs.last().filter(|i| i.repeated))
    }
}
/// What a description with functions has to fulfil besides.
pub fn check_all(addon: &str, f: &[Function]) -> Result<()> {
    if f.is_empty() { return Ok(()); }
    let prefix = prefix_of(addon);
    if prefix.is_empty() || !prefix.bytes().all(|c| c.is_ascii_alphanumeric()) || addon[prefix.len()..].contains('.') || prefix.as_bytes()[0].is_ascii_digit() { return invalid(format!("an add-on named {addon} cannot have functions: its name begins them in formulas (SHOP.PRICE), so it has letters and digits only and begins with a letter; a library in another language may follow a '-' (shop-java)")); }
    let up = prefix.to_ascii_uppercase();
    if NEVER.iter().any(|n| up == *n || up.starts_with(&format!("{n}_"))) { return invalid(format!("an add-on named {addon} may not have functions: no function of Vcol takes program code, and its name must not look as if it did")); }
    if f.len() > 2000 { return invalid("more than 2000 functions"); }
    for (k, x) in f.iter().enumerate() {
        if f[..k].iter().any(|o| o.name == x.name) { return invalid(format!("the function {} stands there twice", x.name)); }
        if up.len() + 1 + x.name.len() > 200 { return invalid(format!("{up}.{} is longer than 200 bytes", x.name)); }
    }
    Ok(())
}

/// The beginning of its functions in formulas: the name up to a '-'. shop, shop-python and shop-java all give SHOP.. (addon-libraries.md: one process per language).
pub fn prefix_of(addon: &str) -> &str { addon.split('-').next().unwrap_or(addon) }

/* ---------------------------------------------------------------- finding */

/// A function that may be called here and now, with the conditions that hold for it.
pub struct Found { pub entry: Arc<Entry>, pub index: usize, pub permit: registry::Permit }
impl Found {
    pub fn function(&self) -> &Function { &self.entry.description.functions[self.index] }
    pub fn addon(&self) -> &str { self.entry.description.name.as_str() }
}
/// `SHOP.PRICE` (any case) -> the add-on shop and its function PRICE. Err with words for people; the formula is then not accepted.
pub fn find(full: &str, place: &Place, now: &Now) -> Result<Found> {
    let up = full.to_ascii_uppercase();
    let Some((prefix, name)) = up.split_once('.') else { return Err(Refusal::Nobody(format!("{full} is no function of an add-on: those begin with the name of the add-on and a dot"))) };
    let r = registry::current()?;
    let all: Vec<&Arc<Entry>> = r.entries.iter().filter(|e| prefix_of(e.description.name.as_str()).eq_ignore_ascii_case(prefix) && !e.description.functions.is_empty()).collect();
    if !all.iter().any(|e| e.on) { return Err(Refusal::Nobody(format!("{up} needs the add-on \"{}\", which is not switched on here", prefix.to_ascii_lowercase()))); }
    let having: Vec<(&Arc<Entry>, usize)> = all.iter().filter(|e| e.on).filter_map(|e| e.description.functions.iter().position(|f| f.name == name).map(|i| (*e, i))).collect();
    let (e, index) = match having.as_slice() {
        [] => return Err(Refusal::Nobody(format!("the add-on \"{}\" has no function {name}", prefix.to_ascii_lowercase()))),
        [one] => *one,
        many => return Err(Refusal::Invalid(format!("{up} stands in {}: say which by switching the others off", many.iter().map(|(e, _)| e.description.name.as_str()).collect::<Vec<_>>().join(" and ")))),
    };
    let extra = registry::wished(e)?;
    let permit = registry::permit_function(e, place, now, extra.as_ref())?;
    Ok(Found { entry: Arc::clone(e), index, permit })
}
/// For the menus of the pages and `vcol addon functions`: every function of every add-on that is switched on, as JSON. `here`: also whether it may be used here and now.
pub fn catalog(only: Option<&str>) -> Result<String> {
    let r = registry::current()?;
    let q = |s: &str| { let mut o = String::new(); crate::picture::quote(&mut o, s); o };
    let mut groups = Vec::new();
    for e in r.entries.iter().filter(|e| !e.description.functions.is_empty() && only.is_none_or(|o| e.description.name.as_str().eq_ignore_ascii_case(o) || prefix_of(e.description.name.as_str()).eq_ignore_ascii_case(o))) {
        let prefix = prefix_of(e.description.name.as_str()).to_ascii_uppercase();
        let usable = e.on && registry::wished(e).is_ok();
        let mut fs = Vec::new();
        for f in &e.description.functions {
            let inputs: Vec<String> = f.inputs.iter().map(|i| format!("{{\"name\":{},\"type\":{},\"optional\":{},\"default\":{},\"repeated\":{},\"blank\":{},\"about\":{}}}",
                q(&i.name), q(&i.ty.word()), i.default.is_some(), i.default.as_deref().map_or("null".into(), q), i.repeated, q(if i.blank_pass { "pass" } else { "skip" }), q(i.about.as_str()))).collect();
            fs.push(format!("{{\"name\":{},\"kind\":{},\"result\":{},\"blank\":{},\"same\":{},\"about\":{},\"inputs\":[{}]}}",
                q(&format!("{prefix}.{}", f.name)), q(f.kind.word()), q(&f.result.word()), f.result_blank, f.same, q(f.about.as_str()), inputs.join(",")));
        }
        groups.push(format!("{{\"addon\":{},\"version\":{},\"on\":{},\"usable\":{},\"functions\":[{}]}}", q(e.description.name.as_str()), q(e.description.version.as_str()), e.on, usable, fs.join(",")));
    }
    Ok(format!("[{}]", groups.join(",")))
}

/// For `vcol addon functions`: one row per function, its inputs as one text ("net number, rate number = 0.2").
pub fn rows(only: Option<&str>) -> Result<String> {
    let r = registry::current()?;
    let q = |s: &str| { let mut o = String::new(); crate::picture::quote(&mut o, s); o };
    let mut v = Vec::new();
    for e in r.entries.iter().filter(|e| !e.description.functions.is_empty() && only.is_none_or(|o| e.description.name.as_str().eq_ignore_ascii_case(o) || prefix_of(e.description.name.as_str()).eq_ignore_ascii_case(o))) {
        let prefix = prefix_of(e.description.name.as_str()).to_ascii_uppercase();
        for f in &e.description.functions {
            let ins: Vec<String> = f.inputs.iter().map(|i| format!("{} {}{}{}", i.name, i.ty.word(), i.default.as_ref().map_or(String::new(), |d| format!(" = {d}")), if i.repeated { " ..." } else { "" })).collect();
            v.push(format!("{{\"name\":{},\"kind\":{},\"inputs\":{},\"result\":{},\"state\":{},\"about\":{}}}", q(&format!("{prefix}.{}", f.name)), q(f.kind.word()), q(&ins.join(", ")), q(&f.result.word()), q(if e.on { "on" } else { "off" }), q(f.about.as_str())));
        }
    }
    Ok(format!("[{}]", v.join(",")))
}

/* ---------------------------------------------------------------- calling */

/// What came back for one block: the results, and the rows that the library said were wrong (row, text).
#[derive(Debug, Clone, PartialEq)]
pub struct Results { pub columns: Vec<Column>, pub failed: Vec<(u32, String)> }

/// One call of one function with one block of rows (kind row), or with the whole columns (kind all and list; `more` false on the last piece). The process stays for the next block of the same query.
pub struct Caller { found: Found, talk: Option<Talk>, sent: u64 }
impl Caller {
    pub fn new(found: Found) -> Self { Self { found, talk: None, sent: 0 } }
    pub fn found(&self) -> &Found { &self.found }
    fn talk(&mut self) -> Result<&mut Talk> {
        if self.talk.is_none() { self.talk = Some(Talk::open(&self.found.permit, 2)?); }
        self.talk.as_mut().ok_or_else(|| Refusal::Io("no process".into()))
    }
    /// The inputs are checked against the description before they go: a wrong call is our fault, not the add-on's.
    pub fn call(&mut self, inputs: &[Column], rows: u32, more: bool) -> Result<Option<Results>> {
        let f = self.found.function().clone();
        let (need, most) = f.arity();
        if inputs.len() < need || most.is_some_and(|m| inputs.len() > m) { return invalid(format!("{} takes {need}{} inputs, not {}", f.name, most.map_or(" or more".into(), |m| if m == need { String::new() } else { format!(" to {m}") }), inputs.len())); }
        for (k, c) in inputs.iter().enumerate() {
            let i = f.input_at(k).ok_or_else(|| Refusal::Invalid("an input too many".into()))?;
            if c.ty.kind != i.ty.kind || (i.ty.kind == Kind::List && c.ty.inner != i.ty.inner) { return invalid(format!("{}: the input {} is {}, not {}", f.name, i.name, i.ty.word(), c.ty.word())); }
            if c.rows != rows { return invalid("columns of different lengths"); }
        }
        if rows > columns::ROWS_MOST { return invalid("too many rows in one block"); }
        let mut e = Enc::default();
        e.u32(self.found.index as u32).u32(rows).u16(inputs.len() as u16).u8(u8::from(more)).u8(0);
        let body = columns::write_all(inputs);
        self.sent += 1;
        let limit = self.found.permit.limits().bytes;
        let addon = self.found.entry.description.name.to_string();
        let talk = self.talk()?;
        talk.send(kind::CALL, e.0, body)?;
        if more && f.kind != FnKind::Row { return Ok(None); }         // the answer comes after the last piece
        let want = if f.kind == FnKind::Row { rows } else { 0 };
        let mut failed = Vec::new();
        loop {
            match talk.answer()? {
                Answer::Failed(row, text) => {
                    if failed.len() > 10_000 { return Err(talk.broken("it reports more errors than there are rows")); }
                    if row != u32::MAX && (f.kind != FnKind::Row || row >= rows) { return Err(talk.broken("it reports an error for a row that was not sent")); }
                    if row == u32::MAX { return Err(Refusal::Unsupported(format!("the add-on {addon}: {}", printable(&text, 200)))); }
                    failed.push((row, printable(&text, 200)));
                }
                Answer::Columns(count, body) => {
                    let n = usize::from(count);
                    if f.kind != FnKind::List && n != 1 { return Err(talk.broken("it gave more than one column for a function with one result")); }
                    if n == 0 || n > 256 { return Err(talk.broken("a table of results without columns, or with too many")); }
                    let cols = columns::read_all(&body, n, limit).map_err(|e| talk.broken(&format!("its results: {e}")))?;
                    let r0 = cols[0].rows;
                    for c in &cols {
                        if f.kind == FnKind::Row && c.rows != want { return Err(talk.broken(&format!("{} rows came back, {want} were sent", c.rows))); }
                        if f.kind == FnKind::All && c.rows != 1 { return Err(talk.broken("a function of kind all gives one value")); }
                        if c.rows != r0 { return Err(talk.broken("columns of different lengths came back")); }
                        if f.kind != FnKind::List && c.ty != f.result && !(c.ty.kind == f.result.kind && f.result.kind != Kind::Decimal && f.result.kind != Kind::List) { return Err(talk.broken(&format!("it gave {}, its description says {}", c.ty.word(), f.result.word()))); }
                        if !f.result_blank && f.kind != FnKind::List && c.any_blank() { return Err(talk.broken("a blank result, where its description says there is none")); }
                    }
                    return Ok(Some(Results { columns: cols, failed }));
                }
                _ => return Err(talk.broken("it gave an answer that nobody asked for")),
            }
        }
    }
}
/// The block sizes of section 5: 256 first, then doubling up to 8,192 rows, and never more than 4 MiB of inputs.
pub fn next_block(previous: u32, bytes_per_row: u64) -> u32 {
    let n = if previous == 0 { BLOCK_FIRST } else { (previous * 2).min(BLOCK_MOST) };
    let by_bytes = (BLOCK_BYTES / bytes_per_row.max(1)).clamp(1, u64::from(BLOCK_MOST)) as u32;
    n.min(by_bytes)
}
/// The place of a call that comes from C: who asks, and as whom.
pub fn place_of(asker: Asker, account: Option<&str>) -> Place { Place { asker, background: false, account: account.map(str::to_owned), path: None } }
/// Conditions that name uses allow functions only when `functions` is among them.
pub fn allowed_use(c: &Conditions) -> bool { c.uses.is_empty() || c.uses.contains(&Use::Functions) }

#[cfg(test)]
mod tests {
    use super::*;
    fn price() -> Function {
        Function {
            name: "PRICE".into(),
            inputs: vec![
                Input { name: "net".into(), ty: Type::of(Kind::Number), default: None, repeated: false, blank_pass: false, about: Text::new("").unwrap() },
                Input { name: "rate".into(), ty: Type::of(Kind::Number), default: Some("0.2".into()), repeated: false, blank_pass: false, about: Text::new("").unwrap() },
            ],
            result: Type::of(Kind::Number), result_blank: false, kind: FnKind::Row, same: true, about: Text::new("price with tax").unwrap(),
        }
    }
    #[test]
    fn describe_both_ways() {
        let f = price();
        let mut e = Enc::default();
        f.write(&mut e);
        assert_eq!(Function::read(&mut Dec::new(&e.0)).unwrap(), f);
        assert_eq!(f.arity(), (1, Some(2)));
    }
    #[test]
    fn refused() {
        let mut f = price();
        f.name = "price".into();
        assert!(f.check().is_err());
        let mut f = price();
        f.inputs.swap(0, 1);
        assert!(f.check().is_err(), "required after optional");
        assert!(check_all("py", &[price()]).is_err());
        assert!(check_all("Python", &[price()]).is_err());
        assert!(check_all("shop", &[price(), price()]).is_err());
        assert!(check_all("shop", &[price()]).is_ok());
    }
    #[test]
    fn blocks() {
        assert_eq!(next_block(0, 8), 256);
        assert_eq!(next_block(256, 8), 512);
        assert_eq!(next_block(8192, 8), 8192);
        assert_eq!(next_block(0, 1 << 20), 4);
    }
}
