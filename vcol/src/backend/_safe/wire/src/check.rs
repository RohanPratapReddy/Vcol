//! Walks over the bytes of one message and compares them with `table`. Time and depth are bounded: every byte is looked at once or twice, and the table is no deeper than six messages.
use crate::table::{Field, Is, Message, ASK, KIND_MOST, SAY};

/// Why a message goes no further. Only names of the table and fixed words, never what stood in it.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Refusal {
    pub message: &'static str,
    /// "" when it is about the message itself.
    pub field: &'static str,
    pub why: &'static str,
}
impl std::fmt::Display for Refusal {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "{}{}{}: {}", self.message, if self.field.is_empty() { "" } else { "." }, self.field, self.why)
    }
}
impl std::error::Error for Refusal {}
type Result<T> = std::result::Result<T, Refusal>;

/// Who has sent it.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum From {
    /// A page that has not yet shown its code: only Hello.
    Stranger,
    /// A page that has.
    Page,
    /// Another computer, over the network of Vcol, which has checked its key.
    Computer,
}

/// What became of a question.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Asked {
    /// Good: question `id` of this kind.
    Good { id: u64, kind: u32 },
    /// It has a number, so it can be answered, but it is refused.
    Refused { id: u64, why: Refusal },
    /// It has a number, but nobody here knows this kind of question: a newer page or computer.
    Unknown { id: u64 },
    /// Not even that: whoever sends this does not speak this language, and the connection ends.
    Noise(Refusal),
}

#[derive(Clone, Copy)]
struct Raw<'a> {
    no: u32,
    form: u8,
    /// The number, or the bits of a double.
    v: u64,
    /// Of form 2.
    b: &'a [u8],
}
/// Reads one field after the other. An error says why.
struct Walk<'a>(&'a [u8]);
impl<'a> Walk<'a> {
    fn number(&mut self) -> std::result::Result<u64, &'static str> {
        let mut v = 0u64;
        for k in 0..10 {
            let (&b, rest) = self.0.split_first().ok_or("it ends in the middle")?;
            self.0 = rest;
            if k == 9 && b > 1 { return Err("a number of more than 64 bits"); }
            v |= u64::from(b & 127) << (7 * k);
            if b < 128 { return Ok(v); }
        }
        Err("a number of more than 64 bits")
    }
    fn bytes(&mut self, n: u64) -> std::result::Result<&'a [u8], &'static str> {
        let n = usize::try_from(n).ok().filter(|&n| n <= self.0.len()).ok_or("it is longer than what holds it")?;
        let (b, rest) = self.0.split_at(n);
        self.0 = rest;
        Ok(b)
    }
    fn next(&mut self) -> std::result::Result<Option<Raw<'a>>, &'static str> {
        if self.0.is_empty() { return Ok(None); }
        let t = u32::try_from(self.number()?).map_err(|_| "a field with a number that is too high")?;
        let (no, form) = (t >> 3, (t & 7) as u8);
        if no == 0 { return Err("a field without a number"); }
        let (mut v, mut b) = (0, &[][..]);
        match form {
            0 => v = self.number()?,
            1 => v = u64::from_le_bytes(self.bytes(8)?.try_into().map_err(|_| "it ends in the middle")?),
            2 => { let n = self.number()?; b = self.bytes(n)?; }
            _ => return Err("a form that is not used here"),
        }
        Ok(Some(Raw { no, form, v, b }))
    }
}

fn number(is: &Is, v: u64) -> std::result::Result<(), &'static str> {
    match is {
        Is::Bool if v > 1 => Err("neither yes nor no"),
        Is::U32 if v > u64::from(u32::MAX) => Err("a number that is too high"),
        Is::Type if v > 9 => Err("a type that does not exist"),
        _ => Ok(()),
    }
}
fn text(b: &[u8], most: u64, zero: bool) -> std::result::Result<(), &'static str> {
    if b.len() as u64 > most { return Err("too long"); }
    if std::str::from_utf8(b).is_err() { return Err("no UTF-8"); }
    if !zero && b.contains(&0) { return Err("a zero in a text"); }
    Ok(())
}
/// The value of a field. `packed`: it may be a row of numbers in one piece.
fn value(field: &Field, r: &Raw, net: bool) -> std::result::Result<Result<()>, &'static str> {
    let form = match field.is { Is::Bool | Is::U32 | Is::U64 | Is::S64 | Is::Type => 0, Is::F64 => 1, _ => 2 };
    if r.form == 2 && form != 2 && field.many > 0 {
        if form == 1 { return if r.b.len() % 8 == 0 { Ok(Ok(())) } else { Err("it ends in the middle") }; }
        let mut w = Walk(r.b);
        while !w.0.is_empty() { number(&field.is, w.number()?)?; }
        return Ok(Ok(()));
    }
    if r.form != form { return Err("another form than it has to have"); }
    match field.is {
        Is::Text(most) => text(r.b, most, false)?,
        Is::Value(most) => text(r.b, most, true)?,
        Is::Bytes(most) => if r.b.len() as u64 > most { return Err("too long"); },
        Is::Exact(n) => if !r.b.is_empty() && r.b.len() as u64 != n { return Err("another length than it has to have"); },
        Is::In(m) => return Ok(message(m, r.b, net)),
        _ => number(&field.is, r.v)?,
    }
    Ok(Ok(()))
}

fn message(m: &'static Message, b: &[u8], net: bool) -> Result<()> { fields(m, b, net, |_| ()) }
/// Every rule of one message; `seen` hears of every field that is good.
fn fields(m: &'static Message, b: &[u8], net: bool, mut seen: impl FnMut(&Raw)) -> Result<()> {
    let no = |field, why| Refusal { message: m.name, field, why };
    // one bit for each field that was there, by its place in the table, and how often for those that may come again: the table has two at most of them in a message
    let (mut had, mut one, mut often) = (0u64, false, [0u32; 2]);
    let mut w = Walk(b);
    while let Some(r) = w.next().map_err(|why| no("", why))? {
        let at = m.fields.iter().position(|f| f.no == r.no).ok_or_else(|| no("", "a field that it does not have"))?;
        let f = &m.fields[at];
        if f.net && !net { return Err(no(f.name, "only another computer says that")); }
        if f.many == 0 {
            if had >> at & 1 == 1 { return Err(no(f.name, "it is there twice")); }
            if f.one_of { if one { return Err(no(f.name, "only one of these may be there")); } one = true; }
        } else {
            let k = m.fields[..at].iter().filter(|f| f.many > 0).count();
            often[k] = often[k].saturating_add(1);
            if often[k] > f.many { return Err(no(f.name, "too many")); }
        }
        had |= 1 << at;
        value(f, &r, net).map_err(|why| no(f.name, why))??;
        seen(&r);
    }
    Ok(())
}

/// One Ask.
pub fn ask(b: &[u8], from: From) -> Asked {
    // first only: whose question, and which kind. What cannot be read that far is noise
    let (mut id, mut kind, mut w) = (0, 0, Walk(b));
    let noise = |why| Asked::Noise(Refusal { message: ASK.name, field: "", why });
    loop {
        match w.next() {
            Err(why) => return noise(why),
            Ok(None) => break,
            Ok(Some(r)) if r.no == 1 && r.form == 0 => if id != 0 { return noise("two numbers of a question"); } else { id = r.v },
            Ok(Some(r)) if r.no != 1 && r.form == 2 => if kind != 0 { return noise("two questions in one"); } else { kind = r.no },
            Ok(Some(r)) if r.no == 30 => (),
            Ok(Some(_)) => return noise("a field that it does not have"),
        }
    }
    if id == 0 { return noise("a question without a number"); }
    if kind == 0 { return noise("a number without a question"); }
    if from == From::Stranger && kind != 2 { return noise("something else before Hello"); }
    let why = |field, why| Refusal { message: ASK.name, field, why };
    if from != From::Stranger && kind == 2 { return Asked::Refused { id, why: why("hello", "it was said already") }; }
    if kind <= KIND_MOST && !ASK.fields.iter().any(|f| f.no == kind) { return Asked::Unknown { id }; }
    match message(&ASK, b, from == From::Computer) {
        Ok(()) => Asked::Good { id, kind },
        Err(why) if from == From::Stranger => Asked::Noise(why),
        Err(why) => Asked::Refused { id, why },
    }
}
/// One Say, from another computer. The number of its question.
pub fn say(b: &[u8]) -> Result<u64> {
    let mut id = 0;
    fields(&SAY, b, true, |r| if r.no == 1 { id = r.v })?;
    Ok(id)
}
