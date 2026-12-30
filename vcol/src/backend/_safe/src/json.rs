//! JSON as it stands in databases and changes: read strictly, once, before a parser in C sees it. No repeated names, no depth or size without a limit.
use crate::error::{bad, need, Error, Result};

const DEEPEST: u32 = 64;
const MOST: usize = 1 << 20;

#[derive(Debug, Clone, PartialEq)]
pub(crate) enum Json {
    Null,
    Bool(bool),
    Int(i64),
    /// Any other number; one that is too large is infinite.
    Number(f64),
    Text(String),
    List(Vec<Json>),
    Object(Vec<(String, Json)>),
}
fn odd() -> Error {
    bad("JSON", "a text that is not JSON")
}
impl Json {
    pub fn parse(b: &[u8]) -> Result<Json> {
        let text = std::str::from_utf8(b).map_err(|_| odd())?;
        let mut p = Parser { b: text.as_bytes(), text, at: 0, made: 0 };
        let v = p.value(0)?;
        p.space();
        need!(p.at == b.len(), odd());
        Ok(v)
    }
    pub fn get(&self, name: &str) -> Option<&Json> {
        match self {
            Json::Object(m) => m.iter().find(|x| x.0 == name).map(|x| &x.1),
            _ => None,
        }
    }
    pub fn text(&self) -> Option<&str> {
        match self {
            Json::Text(s) => Some(s),
            _ => None,
        }
    }
    /// The texts of a list that has nothing else.
    pub fn texts(&self) -> Option<Vec<&str>> {
        match self {
            Json::List(l) => l.iter().map(Json::text).collect(),
            _ => None,
        }
    }
}
struct Parser<'a> {
    b: &'a [u8],
    text: &'a str,
    at: usize,
    made: usize,
}
impl Parser<'_> {
    fn space(&mut self) {
        while matches!(self.b.get(self.at), Some(b' ' | b'\t' | b'\n' | b'\r')) {
            self.at += 1;
        }
    }
    fn next(&mut self) -> Result<u8> {
        let c = *self.b.get(self.at).ok_or_else(odd)?;
        self.at += 1;
        Ok(c)
    }
    fn word(&mut self, w: &str, v: Json) -> Result<Json> {
        need!(self.b[self.at..].starts_with(w.as_bytes()), odd());
        self.at += w.len();
        Ok(v)
    }
    fn value(&mut self, deep: u32) -> Result<Json> {
        self.made += 1;
        need!(deep < DEEPEST && self.made <= MOST, bad("JSON", "too deep or too long"));
        self.space();
        match self.b.get(self.at).ok_or_else(odd)? {
            b'n' => self.word("null", Json::Null),
            b't' => self.word("true", Json::Bool(true)),
            b'f' => self.word("false", Json::Bool(false)),
            b'"' => self.string().map(Json::Text),
            b'[' => {
                self.at += 1;
                let mut l = Vec::new();
                while self.more(b']', l.is_empty())? {
                    l.push(self.value(deep + 1)?);
                }
                Ok(Json::List(l))
            }
            b'{' => {
                self.at += 1;
                let mut m = Vec::new();
                let mut names = std::collections::HashSet::new();
                while self.more(b'}', m.is_empty())? {
                    self.space();
                    let name = self.string()?;
                    need!(names.insert(name.clone()), bad("JSON", "a name that is there twice"));
                    self.space();
                    need!(self.next()? == b':', odd());
                    m.push((name, self.value(deep + 1)?));
                }
                Ok(Json::Object(m))
            }
            _ => self.number(),
        }
    }
    /// Whether another member follows; takes the comma or the end.
    fn more(&mut self, close: u8, first: bool) -> Result<bool> {
        self.space();
        match self.b.get(self.at) {
            Some(&c) if c == close => {
                self.at += 1;
                Ok(false)
            }
            Some(b',') if !first => {
                self.at += 1;
                Ok(true)
            }
            Some(_) if first => Ok(true),
            _ => Err(odd()),
        }
    }
    fn digits(&mut self) -> Result<()> {
        let from = self.at;
        while matches!(self.b.get(self.at), Some(b'0'..=b'9')) {
            self.at += 1;
        }
        need!(self.at > from, odd());
        Ok(())
    }
    fn number(&mut self) -> Result<Json> {
        let from = self.at;
        self.at += usize::from(self.b.get(self.at) == Some(&b'-'));
        let zero = self.b.get(self.at) == Some(&b'0');
        let first = self.at;
        self.digits()?;
        need!(!zero || self.at == first + 1, odd());
        let mut whole = true;
        if self.b.get(self.at) == Some(&b'.') {
            self.at += 1;
            whole = false;
            self.digits()?;
        }
        if matches!(self.b.get(self.at), Some(b'e' | b'E')) {
            self.at += 1;
            whole = false;
            self.at += usize::from(matches!(self.b.get(self.at), Some(b'+' | b'-')));
            self.digits()?;
        }
        let t = &self.text[from..self.at];
        match t.parse().ok().filter(|_| whole) {
            Some(n) => Ok(Json::Int(n)),
            None => t.parse().map(Json::Number).map_err(|_| odd()),
        }
    }
    fn hex(&mut self) -> Result<u32> {
        let s = self.b.get(self.at..self.at + 4).filter(|s| s.iter().all(u8::is_ascii_hexdigit)).ok_or_else(odd)?;
        self.at += 4;
        Ok(s.iter().fold(0, |v, &c| v << 4 | char::from(c).to_digit(16).unwrap_or(0)))
    }
    fn string(&mut self) -> Result<String> {
        need!(self.next()? == b'"', odd());
        let mut out = String::new();
        loop {
            let from = self.at;
            while !matches!(self.b.get(self.at), None | Some(b'"' | b'\\' | 0..=0x1F)) {
                self.at += 1;
            }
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
                                need!(self.next()? == b'\\' && self.next()? == b'u', odd());
                                let low = self.hex()?;
                                need!((0xDC00..0xE000).contains(&low), odd());
                                v = 0x10000 + ((v - 0xD800) << 10) + (low - 0xDC00);
                            }
                            char::from_u32(v).ok_or_else(odd)?
                        }
                        _ => return Err(odd()),
                    };
                    out.push(c);
                }
                _ => return Err(odd()),
            }
        }
    }
}
