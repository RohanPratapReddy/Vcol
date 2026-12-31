//! JSON for addon.json: read strictly (the rules of _safe/src/json.rs: no repeated names, depth and size with a limit, UTF-8 only), and written back in the same order, so that what a person
//! wrote stays where it was. Nothing else in this crate reads JSON.
use crate::{Refusal, Result};
use std::fmt::Write;

const DEEPEST: u32 = 32;
const VALUES: usize = 1 << 18;
/// addon.json is written by people. Larger is a mistake.
pub const MOST: usize = 4 << 20;

#[derive(Debug, Clone, PartialEq)]
pub enum Json {
    Null,
    Bool(bool),
    Int(i64),
    /// Any other number.
    Number(f64),
    Text(String),
    List(Vec<Json>),
    /// In the order of the file.
    Object(Vec<(String, Json)>),
}
fn odd(at: usize, b: &[u8]) -> Refusal { Refusal::Invalid(format!("this is no JSON, line {}", line(b, at))) }
/// The line of a byte, from 1.
pub fn line(b: &[u8], at: usize) -> usize { b[..at.min(b.len())].iter().filter(|&&c| c == b'\n').count() + 1 }

/// A text read, with where each value two levels down begins: the entries of {"addons": [..]}.
#[derive(Debug)]
pub struct Read { pub value: Json, pub starts: Vec<usize> }

impl Json {
    pub fn parse(b: &[u8]) -> Result<Read> {
        if b.len() > MOST { return Err(Refusal::TooLarge(format!("more than {} MiB", MOST >> 20))); }
        let text = std::str::from_utf8(b).map_err(|e| Refusal::Invalid(format!("this is not UTF-8, line {}", line(b, e.valid_up_to()))))?;
        let b = text.strip_prefix('\u{feff}').unwrap_or(text).as_bytes();      // editors of Windows put this first
        let skip = text.len() - b.len();
        let mut p = Parser { b, text: &text[skip..], at: 0, made: 0, starts: Vec::new() };
        let value = p.value(0)?;
        p.space();
        if p.at != b.len() { return Err(odd(p.at, b)); }
        Ok(Read { value, starts: p.starts.into_iter().map(|s| s + skip).collect() })
    }
    pub fn get(&self, name: &str) -> Option<&Json> {
        match self { Json::Object(m) => m.iter().find(|x| x.0 == name).map(|x| &x.1), _ => None }
    }
    pub fn text(&self) -> Option<&str> { if let Json::Text(s) = self { Some(s) } else { None } }
    /// Sets a member, in its place if it is there, else at the end. Not an object: nothing.
    pub fn set(&mut self, name: &str, v: Json) {
        if let Json::Object(m) = self {
            match m.iter_mut().find(|x| x.0 == name) { Some(x) => x.1 = v, None => m.push((name.into(), v)) }
        }
    }
    pub fn remove(&mut self, name: &str) { if let Json::Object(m) = self { m.retain(|x| x.0 != name); } }
    /// As people read it: objects and lists on lines of their own down to two levels below the top, deeper ones on one line.
    pub fn write(&self, out: &mut String, deep: usize) {
        let pad = |out: &mut String, n: usize| { out.push('\n'); for _ in 0..n { out.push_str("  "); } };
        match self {
            Json::Null => out.push_str("null"),
            Json::Bool(b) => out.push_str(if *b { "true" } else { "false" }),
            Json::Int(i) => { let _ = write!(out, "{i}"); }
            Json::Number(f) if f.is_finite() => { let _ = write!(out, "{f:?}"); }
            Json::Number(_) => out.push_str("null"),
            Json::Text(s) => crate::picture::quote(out, s),
            Json::List(l) if l.is_empty() => out.push_str("[]"),
            Json::Object(m) if m.is_empty() => out.push_str("{}"),
            Json::List(l) => {
                out.push('[');
                for (k, v) in l.iter().enumerate() {
                    if k > 0 { out.push(','); if deep >= 2 { out.push(' '); } }
                    if deep < 2 { pad(out, deep + 1); }
                    v.write(out, deep + 1);
                }
                if deep < 2 { pad(out, deep); }
                out.push(']');
            }
            Json::Object(m) => {
                out.push('{');
                for (k, (n, v)) in m.iter().enumerate() {
                    if k > 0 { out.push(','); if deep >= 2 { out.push(' '); } }
                    if deep < 2 { pad(out, deep + 1); }
                    crate::picture::quote(out, n);
                    out.push_str(": ");
                    v.write(out, deep + 1);
                }
                if deep < 2 { pad(out, deep); }
                out.push('}');
            }
        }
    }
}
struct Parser<'a> { b: &'a [u8], text: &'a str, at: usize, made: usize, starts: Vec<usize> }
impl Parser<'_> {
    fn bad(&self) -> Refusal { odd(self.at, self.b) }
    fn space(&mut self) { while matches!(self.b.get(self.at), Some(b' ' | b'\t' | b'\n' | b'\r')) { self.at += 1; } }
    fn next(&mut self) -> Result<u8> { let c = *self.b.get(self.at).ok_or_else(|| self.bad())?; self.at += 1; Ok(c) }
    fn word(&mut self, w: &str, v: Json) -> Result<Json> {
        if !self.b[self.at..].starts_with(w.as_bytes()) { return Err(self.bad()); }
        self.at += w.len();
        Ok(v)
    }
    fn value(&mut self, deep: u32) -> Result<Json> {
        self.made += 1;
        if deep >= DEEPEST || self.made > VALUES { return Err(Refusal::Invalid(format!("too deep or too many values, line {}", line(self.b, self.at)))); }
        self.space();
        if deep == 2 { self.starts.push(self.at); }
        match *self.b.get(self.at).ok_or_else(|| self.bad())? {
            b'n' => self.word("null", Json::Null),
            b't' => self.word("true", Json::Bool(true)),
            b'f' => self.word("false", Json::Bool(false)),
            b'"' => self.string().map(Json::Text),
            b'[' => {
                self.at += 1;
                let mut l = Vec::new();
                while self.more(b']', l.is_empty())? { l.push(self.value(deep + 1)?); }
                Ok(Json::List(l))
            }
            b'{' => {
                self.at += 1;
                let mut m: Vec<(String, Json)> = Vec::new();
                while self.more(b'}', m.is_empty())? {
                    self.space();
                    let at = self.at;
                    let name = self.string()?;
                    if m.iter().any(|x| x.0 == name) { return Err(Refusal::Invalid(format!("\"{}\" is there twice, line {}", crate::words::printable(&name, 40), line(self.b, at)))); }
                    self.space();
                    if self.next()? != b':' { return Err(self.bad()); }
                    let v = self.value(deep + 1)?;
                    m.push((name, v));
                }
                Ok(Json::Object(m))
            }
            _ => self.number(),
        }
    }
    fn more(&mut self, close: u8, first: bool) -> Result<bool> {
        self.space();
        match self.b.get(self.at) {
            Some(&c) if c == close => { self.at += 1; Ok(false) }
            Some(b',') if !first => { self.at += 1; Ok(true) }
            Some(_) if first => Ok(true),
            _ => Err(self.bad()),
        }
    }
    fn digits(&mut self) -> Result<()> {
        let from = self.at;
        while matches!(self.b.get(self.at), Some(b'0'..=b'9')) { self.at += 1; }
        if self.at == from { Err(self.bad()) } else { Ok(()) }
    }
    fn number(&mut self) -> Result<Json> {
        let from = self.at;
        self.at += usize::from(self.b.get(self.at) == Some(&b'-'));
        let zero = self.b.get(self.at) == Some(&b'0');
        let first = self.at;
        self.digits()?;
        if zero && self.at != first + 1 { return Err(self.bad()); }
        let mut whole = true;
        if self.b.get(self.at) == Some(&b'.') { self.at += 1; whole = false; self.digits()?; }
        if matches!(self.b.get(self.at), Some(b'e' | b'E')) {
            self.at += 1;
            whole = false;
            self.at += usize::from(matches!(self.b.get(self.at), Some(b'+' | b'-')));
            self.digits()?;
        }
        let t = &self.text[from..self.at];
        match t.parse().ok().filter(|_| whole) {
            Some(n) => Ok(Json::Int(n)),
            None => t.parse::<f64>().ok().filter(|f| f.is_finite()).map(Json::Number).ok_or_else(|| self.bad()),
        }
    }
    fn hex(&mut self) -> Result<u32> {
        let s = self.b.get(self.at..self.at + 4).filter(|s| s.iter().all(u8::is_ascii_hexdigit)).ok_or_else(|| self.bad())?;
        self.at += 4;
        Ok(s.iter().fold(0, |v, &c| v << 4 | char::from(c).to_digit(16).unwrap_or(0)))
    }
    fn string(&mut self) -> Result<String> {
        if self.next()? != b'"' { return Err(self.bad()); }
        let mut out = String::new();
        loop {
            let from = self.at;
            while !matches!(self.b.get(self.at), None | Some(b'"' | b'\\' | 0..=0x1F)) { self.at += 1; }
            out.push_str(&self.text[from..self.at]);                   // it stops at ASCII, so never inside of a character
            match self.next()? {
                b'"' => return Ok(out),
                b'\\' => {
                    let c = match self.next()? {
                        c @ (b'"' | b'\\' | b'/') => char::from(c),
                        b'b' => '\u{8}',
                        b'f' => '\u{C}',
                        b'n' => '\n',
                        b'r' => '\r',
                        b't' => '\t',
                        b'u' => {
                            let mut v = self.hex()?;
                            if (0xD800..0xDC00).contains(&v) {
                                if self.next()? != b'\\' || self.next()? != b'u' { return Err(self.bad()); }
                                let low = self.hex()?;
                                if !(0xDC00..0xE000).contains(&low) { return Err(self.bad()); }
                                v = 0x10000 + ((v - 0xD800) << 10) + (low - 0xDC00);
                            }
                            char::from_u32(v).ok_or_else(|| self.bad())?
                        }
                        _ => return Err(self.bad()),
                    };
                    out.push(c);
                }
                _ => return Err(self.bad()),
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn strict_and_in_order() {
        let r = Json::parse(b"{\"version\": 1, \"addons\": [{\"name\": \"a\"},\n  {\"name\": \"b\", \"x\": [1, 2.5, \"\\u00e9\\ud83d\\ude00\"]}]}").unwrap();
        assert_eq!(r.starts.len(), 2);
        assert_eq!(r.value.get("version"), Some(&Json::Int(1)));
        let mut s = String::new();
        r.value.write(&mut s, 0);
        let again = Json::parse(s.as_bytes()).unwrap();
        assert_eq!(again.value, r.value);
        for bad in [&b"{\"a\":1,\"a\":2}"[..], b"{\"a\":01}", b"[1,]", b"{\"a\":1} x", b"\"\\ud800\"", b"[1e999]", b"\xff"] { assert!(Json::parse(bad).is_err(), "{bad:?}"); }
        let deep = "[".repeat(40) + &"]".repeat(40);
        assert!(Json::parse(deep.as_bytes()).is_err());
        assert!(Json::parse("\u{feff}{}".as_bytes()).is_ok());
    }
    #[test]
    fn lines() {
        let e = Json::parse(b"{\n\"a\": 1,\n\"a\": 2}").unwrap_err().to_string();
        assert!(e.contains("line 3"), "{e}");
    }
}
