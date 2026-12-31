//! JSON as vcol writes it. Numbers stay the text that they were, so none loses a digit.
#[derive(Clone, Debug, PartialEq)]
pub enum J { Null, Bool(bool), Num(String), Str(String), Arr(Vec<J>), Obj(Vec<(String, J)>) }
impl J {
    pub fn get(&self, k: &str) -> &J { if let J::Obj(o) = self { if let Some(x) = o.iter().find(|x| x.0 == k) { return &x.1 } } &J::Null }
    pub fn arr(&self) -> &[J] { if let J::Arr(a) = self { a } else { &[] } }
    pub fn obj(&self) -> &[(String, J)] { if let J::Obj(a) = self { a } else { &[] } }
    pub fn num(&self) -> Option<f64> { if let J::Num(n) = self { n.parse().ok() } else { None } }
    pub fn int(&self) -> i64 { if let J::Num(n) = self { n.parse().unwrap_or_else(|_| n.parse::<f64>().unwrap_or(0.0) as i64) } else { 0 } }
    pub fn yes(&self) -> bool { *self == J::Bool(true) }
    pub fn null(&self) -> bool { *self == J::Null }
    /// As a person reads it: a text without quotes, an empty place for null
    pub fn show(&self) -> String { match self { J::Null => String::new(), J::Str(s) => s.clone(), x => x.text() } }
    pub fn text(&self) -> String { let mut o = String::new(); self.write(&mut o, None, 0); o }
    pub fn pretty(&self) -> String { let mut o = String::new(); self.write(&mut o, Some(2), 0); o }
    fn write(&self, o: &mut String, step: Option<usize>, deep: usize) {
        let line = |o: &mut String, d: usize| if let Some(s) = step { o.push('\n'); o.extend(std::iter::repeat_n(' ', s * d)) };
        match self {
            J::Null => o.push_str("null"), J::Bool(b) => o.push_str(if *b { "true" } else { "false" }), J::Num(n) => o.push_str(n), J::Str(s) => quote(s, o),
            J::Arr(a) => { o.push('['); for (i, x) in a.iter().enumerate() { if i > 0 { o.push(',') } line(o, deep + 1); x.write(o, step, deep + 1) } if !a.is_empty() { line(o, deep) } o.push(']') }
            J::Obj(a) => { o.push('{'); for (i, (k, x)) in a.iter().enumerate() { if i > 0 { o.push(',') } line(o, deep + 1); quote(k, o); o.push(':'); if step.is_some() { o.push(' ') } x.write(o, step, deep + 1) } if !a.is_empty() { line(o, deep) } o.push('}') }
        }
    }
}
fn quote(s: &str, o: &mut String) {
    o.push('"');
    for c in s.chars() { match c { '"' => o.push_str("\\\""), '\\' => o.push_str("\\\\"), '\n' => o.push_str("\\n"), '\r' => o.push_str("\\r"), '\t' => o.push_str("\\t"), c if (c as u32) < 32 => o.push_str(&format!("\\u{:04x}", c as u32)), c => o.push(c) } }
    o.push('"')
}
struct P<'a> { b: &'a [u8], i: usize }
pub fn parse(t: &str) -> Option<J> { let mut p = P { b: t.as_bytes(), i: 0 }; let v = p.value(0)?; p.space(); if p.i == p.b.len() { Some(v) } else { None } }
/// Every line that is JSON; the others are left out
pub fn lines(t: &str) -> Vec<J> { t.lines().filter_map(|l| if l.starts_with(['{', '[']) { parse(l) } else { None }).collect() }
impl P<'_> {
    fn space(&mut self) { while self.i < self.b.len() && matches!(self.b[self.i], b' ' | b'\n' | b'\r' | b'\t') { self.i += 1 } }
    fn eat(&mut self, c: u8) -> bool { self.space(); if self.b.get(self.i) == Some(&c) { self.i += 1; true } else { false } }
    fn word(&mut self, w: &str, v: J) -> Option<J> { if self.b[self.i..].starts_with(w.as_bytes()) { self.i += w.len(); Some(v) } else { None } }
    fn value(&mut self, deep: usize) -> Option<J> {
        self.space(); if deep > 200 { return None }
        match *self.b.get(self.i)? {
            b'n' => self.word("null", J::Null), b't' => self.word("true", J::Bool(true)), b'f' => self.word("false", J::Bool(false)), b'"' => self.string().map(J::Str),
            b'[' => { self.i += 1; let mut a = vec![]; if self.eat(b']') { return Some(J::Arr(a)) } loop { a.push(self.value(deep + 1)?); if self.eat(b']') { return Some(J::Arr(a)) } if !self.eat(b',') { return None } } }
            b'{' => { self.i += 1; let mut a = vec![]; if self.eat(b'}') { return Some(J::Obj(a)) } loop { self.space(); let k = self.string()?; if !self.eat(b':') { return None } a.push((k, self.value(deep + 1)?)); if self.eat(b'}') { return Some(J::Obj(a)) } if !self.eat(b',') { return None } } }
            b'-' | b'0'..=b'9' => { let s = self.i; while self.i < self.b.len() && matches!(self.b[self.i], b'-' | b'+' | b'.' | b'e' | b'E' | b'0'..=b'9') { self.i += 1 } Some(J::Num(String::from_utf8_lossy(&self.b[s..self.i]).into())) }
            b'N' => self.word("NaN", J::Num("NaN".into())), b'I' => self.word("Infinity", J::Num("Infinity".into())), _ => None,
        }
    }
    fn hex(&mut self) -> Option<u32> { let s = std::str::from_utf8(self.b.get(self.i..self.i + 4)?).ok()?; self.i += 4; u32::from_str_radix(s, 16).ok() }
    fn string(&mut self) -> Option<String> {
        if self.b.get(self.i) != Some(&b'"') { return None }
        self.i += 1; let mut o: Vec<u8> = vec![];
        loop {
            let c = *self.b.get(self.i)?; self.i += 1;
            match c {
                b'"' => return Some(String::from_utf8_lossy(&o).into()),
                b'\\' => { let e = *self.b.get(self.i)?; self.i += 1; let ch = match e { b'n' => '\n', b'r' => '\r', b't' => '\t', b'b' => '\u{8}', b'f' => '\u{c}', b'u' => { let mut u = self.hex()?; if (0xD800..0xDC00).contains(&u) && self.b[self.i..].starts_with(b"\\u") { self.i += 2; let l = self.hex()?; u = if (0xDC00..0xE000).contains(&l) { 0x10000 + ((u - 0xD800) << 10) + (l - 0xDC00) } else { 0xFFFD } } char::from_u32(u).unwrap_or('\u{FFFD}') } e => e as char }; o.extend(ch.encode_utf8(&mut [0; 4]).as_bytes()) }
                c => o.push(c),
            }
        }
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn round() { let t = r#"{"a":[1,2.50,-3e9,null,true],"b":"x\n\"é😀","c":{}}"#; let j = parse(t).unwrap(); assert_eq!(parse(&j.text()).unwrap(), j); assert_eq!(parse(&j.pretty()).unwrap(), j); assert_eq!(j.get("a").arr()[1].text(), "2.50"); assert_eq!(j.get("a").arr()[2].int(), -3_000_000_000) }
    #[test]
    fn broken() { for t in ["", "{", "[1,]", "{\"a\"}", "\"\\ud800", "nul", "[1] x", "\"\\u12"] { assert!(parse(t).is_none(), "{t}") } assert!(parse(&"[".repeat(100_000)).is_none()); assert_eq!(parse("\"\\ud83d\\ude00\"").unwrap().show(), "😀") }
}
