//! A helper for add-ons that are written in Rust: it makes the wrapper with its three commands. The port trusts what comes from it as little as anything else.
//!
//! ```no_run
//! use vcol_addons::author::{Addon, Out, Worker};
//! # struct MyDecoder;
//! # impl Worker for MyDecoder {}
//! let mut a = Addon::new("my-decoder", "1.0", "name of the licence")?;
//! a.serve("frames", vcol_addons::words::Operation::VideoFrames, &["raw"], "", || Box::new(MyDecoder))?;
//! std::process::exit(a.main());
//! # Ok::<(), vcol_addons::Refusal>(())
//! ```
#![forbid(unsafe_code)]
use crate::conditions::Conditions;
use crate::description::{Description, Helper, Utility};
use crate::message::{self, kind, Answer, Open, Packet};
use crate::picture::{Found, Picture, Samples, Tags};
use crate::table::{word, Call, Input, Meaning, Output, Row};
use crate::wire;
use crate::words::{Limits, Operation, ShortName, Text, Version};
use crate::{invalid, Refusal, Result};
use std::io::{BufWriter, Read, Write};

/// Where answers go. They leave at once, so a film never lies in memory as a whole.
pub struct Out<'a> { to: &'a mut dyn Write }
impl Out<'_> {
    fn answer(&mut self, a: &Answer) -> Result<()> {
        let (k, head, tail) = a.write();
        wire::send(&mut self.to, k, &[&head, tail]).map_err(|e| Refusal::Io(e.to_string()))
    }
    pub fn picture(&mut self, p: Picture) -> Result<()> { self.answer(&Answer::Picture(p)) }
    pub fn samples(&mut self, s: Samples) -> Result<()> { self.answer(&Answer::Samples(s)) }
    pub fn tags(&mut self, t: Tags) -> Result<()> { self.answer(&Answer::Tags(t)) }
    pub fn found(&mut self, f: Vec<Found>) -> Result<()> { self.answer(&Answer::Found(f)) }
}
/// What a utility does. Only what belongs to its use has to be written.
pub trait Worker {
    fn open(&mut self, _what: &Open) -> Result<()> { Ok(()) }
    /// Films and sounds. Of a sound: every sample that the decoder makes, also the lead-in; Vcol cuts off what the container says.
    fn packet(&mut self, _p: &Packet<'_>, _out: &mut Out<'_>) -> Result<()> { cannot() }
    /// Pictures and tags: the whole file.
    fn file(&mut self, _b: &[u8], _out: &mut Out<'_>) -> Result<()> { cannot() }
    /// Detection: first the network, then the picture.
    fn model(&mut self, _b: &[u8]) -> Result<()> { cannot() }
    fn look(&mut self, _p: &Picture, _out: &mut Out<'_>) -> Result<()> { cannot() }
    /// Nothing more comes: pictures that were held back go now.
    fn finish(&mut self, _out: &mut Out<'_>) -> Result<()> { Ok(()) }
}
fn cannot() -> Result<()> { Err(Refusal::Unsupported("this utility does not do that".into())) }

type Make = Box<dyn Fn() -> Box<dyn Worker>>;
type Run = Box<dyn Fn(&[String]) -> i32>;
/// A function for formulas: gets the input columns of a block and their number of rows, gives the result columns (one, or a table for kind list), and the rows it could not work out.
pub type Body = Box<dyn Fn(&[crate::columns::Column], u32) -> Result<(Vec<crate::columns::Column>, Vec<(u32, String)>)>>;
pub struct Addon { about: Description, serve: Vec<(ShortName, Make)>, commands: Vec<(String, Run)>, check: Vec<Box<dyn Fn() -> Result<()>>>, bodies: Vec<Body> }

impl Addon {
    pub fn new(name: &str, version: &str, licence: &str) -> Result<Self> {
        let about = Description { name: ShortName::new(name)?, version: Version::new(version)?, licence: Text::new(licence)?, utilities: vec![], rows: vec![], helpers: vec![], conditions: Conditions::default(), functions: vec![] };
        Ok(Self { about, serve: vec![], commands: vec![], check: vec![], bodies: vec![] })
    }
    /// Conditions for the whole add-on. They can only make it narrower than what the owner allows.
    pub fn conditions(&mut self, c: &str) -> Result<&mut Self> { self.about.conditions = Conditions::parse(c, false)?; Ok(self) }
    /// A test of its own for `check`.
    pub fn check(&mut self, f: impl Fn() -> Result<()> + 'static) -> &mut Self { self.check.push(Box::new(f)); self }
    /// A program in the folder of the add-on that this wrapper starts.
    pub fn helper(&mut self, path: &str, sha256: [u8; 32]) -> Result<&mut Self> { self.about.helpers.push(Helper::new(path, sha256)?); Ok(self) }

    fn row(&mut self, name: &str, operation: Operation, codecs: &[&str], call: Call, conditions: &str) -> Result<ShortName> {
        let utility = ShortName::new(name)?;
        if !self.about.utilities.iter().any(|u| u.name == utility) { self.about.utilities.push(Utility { name: utility.clone(), does: operation.serves(), about: Text::default() }); }
        self.about.rows.push(Row { operation, utility: utility.clone(), codecs: codecs.iter().map(|c| ShortName::new(c)).collect::<Result<_>>()?, call, conditions: Conditions::parse(conditions, false)? });
        Ok(utility)
    }
    /// The fast way: one process for a whole film, with messages.
    pub fn serve(&mut self, utility: &str, operation: Operation, codecs: &[&str], conditions: &str, make: impl Fn() -> Box<dyn Worker> + 'static) -> Result<&mut Self> {
        let u = self.row(utility, operation, codecs, Call::Serve, conditions)?;
        self.serve.push((u, Box::new(make)));
        Ok(self)
    }
    /// The simple way: a command for each request. `run` gets the words behind the first one, writes to the standard output, and gives the exit code.
    #[allow(clippy::too_many_arguments)]
    pub fn command(&mut self, utility: &str, operation: Operation, codecs: &[&str], conditions: &str, words: &[&str], input: Input, output: Output, exits: &[(u8, Meaning)], run: impl Fn(&[String]) -> i32 + 'static) -> Result<&mut Self> {
        let Some(first) = words.first() else { return invalid("a command without words") };
        let call = Call::Command { words: words.iter().map(|w| word(w)).collect::<Result<_>>()?, input, output, exits: exits.to_vec() };
        self.row(utility, operation, codecs, call, conditions)?;
        self.commands.push(((*first).to_owned(), Box::new(run)));
        Ok(self)
    }

    /// A function for formulas (protocol 2): `inputs` as "name type", "name type = default", "name type ...", like "net number", "rate number = 0.2"; `result` a type such as "number".
    /// Pieces of kind all and list are gathered here, so `body` sees the whole columns once.
    #[allow(clippy::too_many_arguments)]
    pub fn function(&mut self, name: &str, inputs: &[&str], result: &str, kind: &str, same: bool, about: &str, body: impl Fn(&[crate::columns::Column], u32) -> Result<(Vec<crate::columns::Column>, Vec<(u32, String)>)> + 'static) -> Result<&mut Self> {
        use crate::functions::{FnKind, Function, Input};
        let mut ins = Vec::new();
        for i in inputs {
            let (head, default) = match i.split_once('=') { Some((h, d)) => (h.trim(), Some(d.trim().to_owned())), None => (i.trim(), None) };
            let (head, repeated) = match head.strip_suffix("...") { Some(h) => (h.trim(), true), None => (head, false) };
            let (n, t) = head.split_once(' ').ok_or_else(|| Refusal::Invalid(format!("'{i}': name and type")))?;
            ins.push(Input { name: n.into(), ty: crate::columns::Type::parse(t)?, default, repeated, blank_pass: false, about: Text::default() });
        }
        let f = Function { name: name.to_ascii_uppercase(), inputs: ins, result: crate::columns::Type::parse(result)?, result_blank: true, kind: FnKind::from_word(kind)?, same, about: Text::new(about)? };
        f.check()?;
        self.about.functions.push(f);
        self.bodies.push(Box::new(body));
        crate::functions::check_all(self.about.name.as_str(), &self.about.functions)?;
        Ok(self)
    }

    /// The wrapper. -> the exit code: 0 good, 1 `check` or the messages failed, 2 it was called wrongly
    pub fn main(&self) -> i32 {
        let words: Vec<String> = std::env::args().skip(1).collect();
        let r = match words.first().map(String::as_str) {
            Some("describe") if words.len() == 1 => self.about.check().and_then(|()| {
                let mut o = std::io::stdout().lock();
                let (k, head, tail) = (kind::DESCRIPTION, self.about.bytes(), [0u8; 0]);
                wire::send(&mut o, k, &[&head, &tail]).map_err(|e| Refusal::Io(e.to_string()))
            }),
            Some("check") if words.len() == 1 => self.about.check().and_then(|()| self.check.iter().try_for_each(|f| f())),
            Some("serve") if words.len() == 1 => self.talk(&mut std::io::stdin().lock(), &mut BufWriter::with_capacity(1 << 16, std::io::stdout().lock())),
            Some(w) => match self.commands.iter().find(|(n, _)| n == w) {
                Some((_, f)) => return f(&words[1..]),
                None => { eprintln!("there is no command '{w}'"); return 2; }
            },
            None => { eprintln!("this is an add-on for Vcol: vcol addon add PATH"); return 2; }
        };
        match r { Ok(()) => 0, Err(e) => { eprintln!("{e}"); 1 } }
    }
    /// Reads requests until the input ends. A refusal ends only the request, not the process.
    pub fn talk(&self, from: &mut dyn Read, to: &mut dyn Write) -> Result<()> {
        let mut from = from;
        let mut limits = Limits::default();
        let mut now: Option<Box<dyn Worker>> = None;
        let mut pieces: Vec<crate::columns::Column> = Vec::new();
        while let Some((k, b)) = wire::receive(&mut from, 1 << 32)? {
            let mut out = Out { to: &mut *to };
            if k == kind::CALL {
                let mut d = crate::wire::Dec::new(&b);
                let (f, rows, n, more) = (d.u32()? as usize, d.u32()?, usize::from(d.u16()?), d.flag()?);
                d.u8()?;
                let cols = crate::columns::read_all(d.rest(), n, 1 << 32)?;
                let body = self.bodies.get(f).ok_or_else(|| Refusal::Invalid("a call of a function that is not there".into()))?;
                let whole = self.about.functions[f].kind != crate::functions::FnKind::Row;
                let (cols, rows) = if whole {
                    if pieces.is_empty() { pieces = cols; } else { pieces = join(&pieces, &cols)?; }
                    if more { continue; }
                    let all = std::mem::take(&mut pieces);
                    let r = all.first().map_or(0, |c| c.rows);
                    (all, r)
                } else { (cols, rows) };
                match body(&cols, rows) {
                    Ok((res, failed)) => {
                        for (row, t) in failed { out.answer(&Answer::Failed(row, t))?; }
                        let n = u16::try_from(res.len()).map_err(|_| Refusal::Invalid("too many columns".into()))?;
                        out.answer(&Answer::Columns(n, crate::columns::write_all(&res)))?;
                    }
                    Err(e) => out.answer(&Answer::Failed(u32::MAX, e.to_string()))?,
                }
                continue;
            }
            match k {
                kind::HELLO => {
                    limits = message::read_hello(&b)?.1;
                    out.answer(&Answer::Is(Box::new(self.about.clone())))?;
                    continue;
                }
                kind::OPEN => {
                    let o = Open::read(&b)?;
                    let make = self.serve.iter().find(|(n, _)| *n == o.utility).ok_or_else(|| Refusal::Unsupported("there is no such utility".into()));
                    let r = make.and_then(|(_, f)| { let mut w = f(); w.open(&o)?; Ok(w) });
                    match r { Ok(w) => { now = Some(w); out.answer(&Answer::Ready)?; } Err(e) => { now = None; out.answer(&Answer::Refused(e))?; } }
                    continue;
                }
                _ => {}
            }
            let Some(w) = now.as_mut() else { return invalid("a request before it was opened") };
            let r = match k {
                kind::PACKET => Packet::read(&b).and_then(|p| w.packet(&p, &mut out)),
                kind::FILE => w.file(&b, &mut out),
                kind::MODEL => w.model(&b),
                kind::LOOK => message::read_picture(b, &limits).and_then(|p| w.look(&p, &mut out)),
                kind::FINISH => { let r = w.finish(&mut out); now = None; r }
                _ => return invalid(format!("a message of the unknown kind {k}")),
            };
            out.answer(&r.map_or_else(Answer::Refused, |()| Answer::Done))?;
        }
        Ok(())
    }
}

/// Pieces of whole columns, one behind the other.
fn join(a: &[crate::columns::Column], b: &[crate::columns::Column]) -> Result<Vec<crate::columns::Column>> {
    use crate::columns::Column;
    if a.len() != b.len() { return invalid("pieces with different numbers of columns"); }
    a.iter().zip(b).map(|(x, y)| {
        if x.ty != y.ty { return invalid("pieces of different types"); }
        let rows = x.rows + y.rows;
        let blank = |c: &Column, k: u32| c.is_blank(k);
        let blanks = (x.blanks.is_some() || y.blanks.is_some()).then(|| {
            let mut v = vec![0u8; (rows as usize).div_ceil(8)];
            for k in 0..rows { let s = if k < x.rows { blank(x, k) } else { blank(y, k - x.rows) }; if s { v[(k / 8) as usize] |= 1 << (k % 8); } }
            v
        });
        let data = match x.ty.kind.size() {
            Some(_) => [x.data.as_slice(), y.data.as_slice()].concat(),
            None => {
                let (xn, yn) = (x.rows as usize + 1, y.rows as usize + 1);
                let off = |c: &Column, k: usize| u32::from_le_bytes(c.data[4 * k..4 * k + 4].try_into().unwrap_or_default());
                let xl = off(x, xn - 1);
                let mut v = Vec::new();
                for k in 0..xn { v.extend_from_slice(&off(x, k).to_le_bytes()); }
                for k in 1..yn { v.extend_from_slice(&(xl + off(y, k)).to_le_bytes()); }
                v.extend_from_slice(&x.data[4 * xn..]);
                v.extend_from_slice(&y.data[4 * yn..]);
                v
            }
        };
        Ok(Column { ty: x.ty, rows, blanks, data })
    }).collect()
}
