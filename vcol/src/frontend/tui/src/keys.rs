//! What the terminal sends, as keys.
#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Code { Char(char), Enter, Esc, Tab, Back, Del, Ins, Up, Down, Left, Right, Home, End, PgUp, PgDn, F(u8) }
#[derive(Clone, Copy, PartialEq, Debug)]
pub struct Key { pub code: Code, pub ctrl: bool, pub alt: bool, pub shift: bool }
#[derive(Clone, PartialEq, Debug)]
pub enum Input { Key(Key), Paste(String), Click(usize, usize), Wheel(bool, usize, usize), Ground(u32) }
pub fn key(code: Code) -> Key { Key { code, ctrl: false, alt: false, shift: false } }

#[derive(Default)]
pub struct Keys { b: Vec<u8> }
impl Keys {
    pub fn feed(&mut self, b: &[u8]) { self.b.extend_from_slice(b) }
    pub fn waits(&self) -> bool { !self.b.is_empty() }
    /// The next key. `last`: nothing more came for a moment, so a lonely ESC is the key Esc
    pub fn next(&mut self, last: bool) -> Option<Input> {
        while !self.b.is_empty() {
            let (n, k) = read(&self.b, last)?; self.b.drain(..n);
            if k.is_some() { return k }
        }
        None
    }
}
fn plain(code: Code) -> Option<Input> { Some(Input::Key(key(code))) }
fn find(b: &[u8], w: &[u8]) -> Option<usize> { b.windows(w.len()).position(|x| x == w) }
/// How many bytes belong together, and what they mean; None: more has to come
fn read(b: &[u8], last: bool) -> Option<(usize, Option<Input>)> {
    match b[0] {
        0x1b if b.len() == 1 => if last { Some((1, plain(Code::Esc))) } else { None },
        0x1b => match b[1] {
            b'[' => csi(b, last),
            b'O' => match b.get(2) { None => if last { Some((2, None)) } else { None }, Some(c) => Some((3, letter(*c, 1))) },
            b']' | b'P' | b'_' | b'^' => { let e = find(b, b"\x07").map(|i| (i, 1)).into_iter().chain(find(b, b"\x1b\\").map(|i| (i, 2))).min(); match e { Some((i, n)) => Some((i + n, ground(&b[2..i]))), None => if last && b.len() > 4096 { Some((b.len(), None)) } else { None } } }
            0x1b => Some((1, plain(Code::Esc))),
            _ => { let (n, k) = read(&b[1..], last)?; Some((n + 1, k.map(|k| if let Input::Key(mut k) = k { k.alt = true; Input::Key(k) } else { k }))) }
        },
        b'\r' => Some((1, plain(Code::Enter))),
        b'\n' => Some((1, Some(Input::Key(Key { ctrl: true, ..key(Code::Enter) })))),
        b'\t' => Some((1, plain(Code::Tab))),
        0x7f | 8 => Some((1, plain(Code::Back))),
        0 => Some((1, Some(Input::Key(Key { ctrl: true, ..key(Code::Char(' ')) })))),
        c @ 1..=26 => Some((1, Some(Input::Key(Key { ctrl: true, ..key(Code::Char((c - 1 + b'a') as char)) })))),
        0x1c..=0x1f => Some((1, None)),
        c => {
            let n = match c { 0..=0x7f => 1, 0xc0..=0xdf => 2, 0xe0..=0xef => 3, 0xf0..=0xf7 => 4, _ => return Some((1, None)) };
            if b.len() < n { return if last { Some((b.len(), None)) } else { None } }
            Some((n, std::str::from_utf8(&b[..n]).ok().and_then(|s| s.chars().next()).and_then(|c| plain(Code::Char(c)))))
        }
    }
}
/// The colour of the ground, as the terminal answers it: 11;rgb:1515/1818/1b1b
fn ground(b: &[u8]) -> Option<Input> {
    let t = std::str::from_utf8(b).ok()?.strip_prefix("11;rgb:")?; let mut v = 0;
    for p in t.split('/').take(3) { v = v << 8 | u32::from_str_radix(p.get(..2)?, 16).ok()? }
    Some(Input::Ground(v))
}
fn with(code: Code, m: u32) -> Option<Input> { let m = m.saturating_sub(1); Some(Input::Key(Key { code, shift: m & 1 > 0, alt: m & 2 > 0, ctrl: m & 4 > 0 })) }
fn letter(c: u8, m: u32) -> Option<Input> { let k = match c { b'A' => Code::Up, b'B' => Code::Down, b'C' => Code::Right, b'D' => Code::Left, b'H' => Code::Home, b'F' => Code::End, b'P'..=b'S' => Code::F(c - b'P' + 1), b'Z' => return Some(Input::Key(Key { shift: true, ..key(Code::Tab) })), b'M' => Code::Enter, _ => return None }; with(k, m) }
fn csi(b: &[u8], last: bool) -> Option<(usize, Option<Input>)> {
    if b.starts_with(b"\x1b[200~") { return match find(b, b"\x1b[201~") { Some(e) => Some((e + 6, Some(Input::Paste(String::from_utf8_lossy(&b[6..e]).replace("\r\n", "\n").replace('\r', "\n"))))), None => None } }
    let Some(e) = b[2..].iter().position(|c| (0x40..=0x7e).contains(c)) else { return if last && b.len() > 64 { Some((b.len(), None)) } else if last && b.len() == 2 { Some((2, Some(Input::Key(Key { alt: true, ..key(Code::Char('[')) })))) } else { None } };
    let (end, n) = (b[2 + e], e + 3); let t = std::str::from_utf8(&b[2..2 + e]).unwrap_or("");
    if let Some(t) = t.strip_prefix('<') {
        let v: Vec<usize> = t.split(';').map(|x| x.parse().unwrap_or(0)).collect(); if v.len() < 3 { return Some((n, None)) }
        let (x, y) = (v[1].saturating_sub(1), v[2].saturating_sub(1));
        return Some((n, match v[0] { 0 if end == b'M' => Some(Input::Click(x, y)), 64 => Some(Input::Wheel(false, x, y)), 65 => Some(Input::Wheel(true, x, y)), _ => None }));
    }
    let v: Vec<u32> = t.split(';').map(|x| x.split(':').next().unwrap_or("").parse().unwrap_or(0)).collect(); let m = v.get(1).copied().unwrap_or(1).max(1);
    Some((n, match end {
        b'~' => match v[0] { 1 | 7 => with(Code::Home, m), 2 => with(Code::Ins, m), 3 => with(Code::Del, m), 4 | 8 => with(Code::End, m), 5 => with(Code::PgUp, m), 6 => with(Code::PgDn, m), 11..=15 => with(Code::F(v[0] as u8 - 10), m), 17..=21 => with(Code::F(v[0] as u8 - 11), m), 23 | 24 => with(Code::F(v[0] as u8 - 12), m), 27 => v.get(2).and_then(|&c| point(c, m)), _ => None },
        b'u' => point(v[0], m), c => letter(c, m),
    }))
}
fn point(c: u32, m: u32) -> Option<Input> { with(match c { 13 => Code::Enter, 27 => Code::Esc, 9 => Code::Tab, 127 => Code::Back, c => Code::Char(char::from_u32(c)?) }, m) }
#[cfg(test)]
mod tests {
    use super::*;
    fn all(b: &[u8]) -> Vec<Input> { let mut k = Keys::default(); k.feed(b); let mut o = vec![]; while let Some(x) = k.next(true) { o.push(x) } o }
    #[test]
    fn known() {
        assert_eq!(all(b"\x1b"), [Input::Key(key(Code::Esc))]); assert_eq!(all(b"\x1b[A\x1b[1;2B"), [Input::Key(key(Code::Up)), Input::Key(Key { shift: true, ..key(Code::Down) })]);
        assert_eq!(all(b"\x1b1"), [Input::Key(Key { alt: true, ..key(Code::Char('1')) })]); assert_eq!(all(b"\x1b[200~a\rb\x1b[201~x"), [Input::Paste("a\nb".into()), Input::Key(key(Code::Char('x')))]);
        assert_eq!(all(b"\x1b[<0;5;7M\x1b[<0;5;7m"), [Input::Click(4, 6)]); assert_eq!(all(b"\x1b]11;rgb:1515/1818/1b1b\x1b\\"), [Input::Ground(0x15181B)]); assert_eq!(all("é".as_bytes()), [Input::Key(key(Code::Char('é')))]);
        assert_eq!(all(b"\x1b[15~\x1bOP"), [Input::Key(key(Code::F(5))), Input::Key(key(Code::F(1)))]);
    }
    #[test]
    fn pieces() { let mut k = Keys::default(); k.feed(b"\x1b["); assert_eq!(k.next(false), None); k.feed(b"5~"); assert_eq!(k.next(false), Some(Input::Key(key(Code::PgUp)))) }
    #[test]
    fn any_bytes_end() { let mut x = 7u32; for _ in 0..20000 { let b: Vec<u8> = (0..12).map(|_| { x = x.wrapping_mul(1664525).wrapping_add(1013904223); let c = (x >> 24) as u8; if c < 60 { 0x1b } else if c < 100 { b'[' } else { c } }).collect(); let mut k = Keys::default(); k.feed(&b); for _ in 0..40 { k.next(true); } } }
}
