//! Bytes in and out, the lower byte first. A message is: kind (u8), three zeros, length (u32), body. A body above 1 MiB comes in pieces: all but the last one have 128 added to their kind.
#![forbid(unsafe_code)]
use crate::{Refusal, Result};
use std::io::{ErrorKind, Read, Write};

pub const PIECE: usize = 1 << 20;
const MORE: u8 = 128;

#[derive(Debug, Default)]
pub struct Enc(pub Vec<u8>);
impl Enc {
    pub fn u8(&mut self, v: u8) -> &mut Self { self.0.push(v); self }
    pub fn u16(&mut self, v: u16) -> &mut Self { self.0.extend(v.to_le_bytes()); self }
    pub fn u32(&mut self, v: u32) -> &mut Self { self.0.extend(v.to_le_bytes()); self }
    pub fn u64(&mut self, v: u64) -> &mut Self { self.0.extend(v.to_le_bytes()); self }
    pub fn i64(&mut self, v: i64) -> &mut Self { self.0.extend(v.to_le_bytes()); self }
    pub fn f64(&mut self, v: f64) -> &mut Self { self.0.extend(v.to_le_bytes()); self }
    /// With its length. Nothing in this crate writes 4 GiB; what is longer would be cut and refused by the reader.
    pub fn bytes(&mut self, b: &[u8]) -> &mut Self {
        self.u32(u32::try_from(b.len()).unwrap_or(u32::MAX));
        self.0.extend_from_slice(b);
        self
    }
    pub fn text(&mut self, s: &str) -> &mut Self { self.bytes(s.as_bytes()) }
    pub fn list<T>(&mut self, v: &[T], mut each: impl FnMut(&mut Self, &T)) -> &mut Self {
        self.u32(v.len() as u32);
        for x in v {
            each(self, x);
        }
        self
    }
}

pub struct Dec<'a>(&'a [u8]);
impl<'a> Dec<'a> {
    pub fn new(b: &'a [u8]) -> Self { Self(b) }
    pub fn take(&mut self, n: usize) -> Result<&'a [u8]> {
        let (a, b) = self.0.split_at_checked(n).ok_or_else(short)?;
        self.0 = b;
        Ok(a)
    }
    fn some<const N: usize>(&mut self) -> Result<[u8; N]> { self.take(N)?.try_into().map_err(|_| short()) }
    pub fn u8(&mut self) -> Result<u8> { Ok(self.some::<1>()?[0]) }
    pub fn u16(&mut self) -> Result<u16> { Ok(u16::from_le_bytes(self.some()?)) }
    pub fn u32(&mut self) -> Result<u32> { Ok(u32::from_le_bytes(self.some()?)) }
    pub fn u64(&mut self) -> Result<u64> { Ok(u64::from_le_bytes(self.some()?)) }
    pub fn i64(&mut self) -> Result<i64> { Ok(i64::from_le_bytes(self.some()?)) }
    pub fn f64(&mut self) -> Result<f64> {
        let v = f64::from_le_bytes(self.some()?);
        if v.is_finite() { Ok(v) } else { Err(Refusal::Broken("a number that is not finite".into())) }
    }
    pub fn flag(&mut self) -> Result<bool> {
        match self.u8()? { 0 => Ok(false), 1 => Ok(true), _ => Err(Refusal::Broken("a yes or no that is neither".into())) }
    }
    pub fn bytes(&mut self, most: usize) -> Result<&'a [u8]> {
        let n = self.u32()? as usize;
        if n > most { return Err(Refusal::Broken(format!("{n} bytes where at most {most} may stand"))); }
        self.take(n)
    }
    pub fn text(&mut self, most: usize) -> Result<&'a str> { Ok(std::str::from_utf8(self.bytes(most)?)?) }
    /// The number is tested before room for the list is taken; the list grows with what is really there.
    pub fn list<T>(&mut self, most: usize, mut each: impl FnMut(&mut Self) -> Result<T>) -> Result<Vec<T>> {
        let n = self.u32()? as usize;
        if n > most { return Err(Refusal::Broken(format!("a list of {n} where at most {most} may stand"))); }
        let mut v = Vec::new();
        for _ in 0..n { v.push(each(self)?); }
        Ok(v)
    }
    pub fn rest(&mut self) -> &'a [u8] { std::mem::take(&mut self.0) }
    pub fn end(self) -> Result<()> {
        if self.0.is_empty() { Ok(()) } else { Err(Refusal::Broken(format!("{} bytes too many", self.0.len()))) }
    }
}
fn short() -> Refusal { Refusal::Broken("a message that ends too early".into()) }

/// `body` in as many parts as are at hand: a picture need not be copied behind its head first.
pub fn send(w: &mut impl Write, kind: u8, parts: &[&[u8]]) -> std::io::Result<()> {
    let mut left: usize = parts.iter().map(|p| p.len()).sum();
    let (mut k, mut at) = (0, 0);
    loop {
        let n = left.min(PIECE);
        left -= n;
        let mut head = [0u8; 8];
        head[0] = if left > 0 { kind | MORE } else { kind };
        head[4..].copy_from_slice(&(n as u32).to_le_bytes());
        w.write_all(&head)?;
        let mut need = n;
        while need > 0 {
            let part = &parts[k][at..];
            let m = part.len().min(need);
            w.write_all(&part[..m])?;
            (need, at) = (need - m, at + m);
            if at == parts[k].len() { (k, at) = (k + 1, 0); }
        }
        if left == 0 { return w.flush(); }
    }
}
/// One message; None: the other side has ended between two messages. `most`: bytes of its body. Room is taken as the bytes come, never because a length says so.
pub fn receive(r: &mut impl Read, most: u64) -> Result<Option<(u8, Vec<u8>)>> {
    let mut body = Vec::new();
    let mut kind = None;
    loop {
        let mut head = [0u8; 8];
        let mut have = 0;
        while have < 8 {
            match r.read(&mut head[have..]) {
                Ok(0) if have == 0 && kind.is_none() => return Ok(None),
                Ok(0) => return Err(short()),
                Ok(n) => have += n,
                Err(e) if e.kind() == ErrorKind::Interrupted => {}
                Err(e) => return Err(Refusal::Broken(format!("its answers cannot be read: {e}"))),
            }
        }
        if head[1..4] != [0; 3] { return Err(Refusal::Broken("bytes that are no message".into())); }
        let (this, more) = (head[0] & !MORE, head[0] & MORE != 0);
        if *kind.get_or_insert(this) != this { return Err(Refusal::Broken("a piece of another message in between".into())); }
        let n = u64::from(u32::from_le_bytes([head[4], head[5], head[6], head[7]]));
        if n > PIECE as u64 || (more && n == 0) { return Err(Refusal::Broken("a piece of a wrong length".into())); }
        if body.len() as u64 + n > most { return Err(Refusal::TooLarge("the answer is larger than allowed".into())); }
        let got = r.by_ref().take(n).read_to_end(&mut body).map_err(|e| Refusal::Broken(format!("its answers cannot be read: {e}")))?;
        if got as u64 != n { return Err(short()); }
        if !more { return Ok(Some((this, body))); }
    }
}
