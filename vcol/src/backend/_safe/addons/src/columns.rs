//! Columns of values, the way functions of add-ons get their inputs and give their results (.dmp/design/addon-functions.md section 6). Our own layout, little endian; no Apache Arrow.
//!
//! One column: type u8, flags u8 (1: a bit per row for blanks follows), places u8 (decimal) or the type of the items (list), a zero, rows u32; then the bits for blanks, one per row, 1 = blank,
//! the last byte filled with zeros; then the values:
//!   number   f64        whole   i64        date   i64 days since 1970-01-01        time   i64 microseconds since 1970-01-01, UTC
//!   decimal  i128, the number times 10^places                                       yesno  u8, 0 or 1
//!   text, bytes, list: rows + 1 offsets (u32, rising, the first 0), then the contents. Text is UTF-8; a list holds items of one fixed-size type back to back.
//! A blank row has a value too (0, or an empty piece), which nobody reads.
#![forbid(unsafe_code)]
use crate::wire::{Dec, Enc};
use crate::{Refusal, Result};

/// Dates and times inside the years 1 to 9999, as everywhere in Vcol.
pub const DAY_FIRST: i64 = -719_162;
pub const DAY_LAST: i64 = 2_932_896;
pub const ROWS_MOST: u32 = 1 << 20;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Kind { Number, Whole, Decimal, Text, YesNo, Date, Time, Bytes, List }
impl Kind {
    pub fn number(self) -> u8 { match self { Kind::Number => 1, Kind::Whole => 2, Kind::Decimal => 3, Kind::Text => 4, Kind::YesNo => 5, Kind::Date => 6, Kind::Time => 7, Kind::Bytes => 8, Kind::List => 9 } }
    pub fn from_number(n: u8) -> Result<Self> {
        Ok(match n { 1 => Kind::Number, 2 => Kind::Whole, 3 => Kind::Decimal, 4 => Kind::Text, 5 => Kind::YesNo, 6 => Kind::Date, 7 => Kind::Time, 8 => Kind::Bytes, 9 => Kind::List, _ => return Err(Refusal::Broken(format!("{n} is no type of a column"))) })
    }
    pub fn word(self) -> &'static str {
        match self { Kind::Number => "number", Kind::Whole => "whole", Kind::Decimal => "decimal", Kind::Text => "text", Kind::YesNo => "yesno", Kind::Date => "date", Kind::Time => "time", Kind::Bytes => "bytes", Kind::List => "list" }
    }
    pub fn from_word(w: &str) -> Result<Self> {
        [Kind::Number, Kind::Whole, Kind::Decimal, Kind::Text, Kind::YesNo, Kind::Date, Kind::Time, Kind::Bytes, Kind::List].into_iter().find(|k| k.word() == w)
            .ok_or_else(|| Refusal::Invalid(format!("'{}' is no type; known are: number, whole, decimal, text, yesno, date, time, bytes, list of ..", crate::words::printable(w, 30))))
    }
    /// Bytes of one value of a fixed size; None: text, bytes, list.
    pub fn size(self) -> Option<usize> { match self { Kind::Number | Kind::Whole | Kind::Date | Kind::Time => Some(8), Kind::Decimal => Some(16), Kind::YesNo => Some(1), _ => None } }
}

/// The type of a value as a function describes it: a kind, and for a list the kind of its items, for a decimal its places.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Type { pub kind: Kind, pub inner: u8 }
impl Type {
    pub const fn of(kind: Kind) -> Self { Self { kind, inner: 0 } }
    pub fn item(self) -> Result<Kind> { Kind::from_number(self.inner) }
    /// "number", "decimal(2)", "list of whole"
    pub fn parse(s: &str) -> Result<Self> {
        let s = s.trim();
        if let Some(i) = s.strip_prefix("list of ") {
            let k = Kind::from_word(i.trim())?;
            if !matches!(k, Kind::Number | Kind::Whole | Kind::YesNo | Kind::Date | Kind::Time) { return Err(Refusal::Invalid(format!("a list of {} is not possible yet: only of number, whole, yesno, date, time", k.word()))); }
            return Ok(Self { kind: Kind::List, inner: k.number() });
        }
        if let Some(p) = s.strip_prefix("decimal(").and_then(|r| r.strip_suffix(')')) {
            let n: u8 = p.trim().parse().map_err(|_| Refusal::Invalid("decimal(PLACES), with 0 to 18 places".into()))?;
            if n > 18 { return Err(Refusal::Invalid("a decimal has at most 18 places".into())); }
            return Ok(Self { kind: Kind::Decimal, inner: n });
        }
        if s == "object" { return Err(Refusal::Invalid("objects are not possible yet".into())); }
        let k = Kind::from_word(s)?;
        if k == Kind::List { return Err(Refusal::Invalid("a list needs the type of its items: list of number ..".into())); }
        Ok(Self { kind: k, inner: if k == Kind::Decimal { 2 } else { 0 } })
    }
    pub fn word(self) -> String {
        match self.kind {
            Kind::List => format!("list of {}", Kind::from_number(self.inner).map_or("?", Kind::word)),
            Kind::Decimal => format!("decimal({})", self.inner),
            k => k.word().into(),
        }
    }
    pub fn write(self, e: &mut Enc) { e.u8(self.kind.number()).u8(self.inner); }
    pub fn read(d: &mut Dec<'_>) -> Result<Self> {
        let kind = Kind::from_number(d.u8()?)?;
        let inner = d.u8()?;
        let t = Self { kind, inner };
        match kind {
            Kind::List => { let i = Kind::from_number(inner)?; if i.size().is_none() || i == Kind::Decimal { return Err(Refusal::Broken("a list of a type that is not possible".into())); } }
            Kind::Decimal => if inner > 18 { return Err(Refusal::Broken("a decimal with more than 18 places".into())); },
            _ => if inner != 0 { return Err(Refusal::Broken("a type with a second byte that is not 0".into())); },
        }
        Ok(t)
    }
}

/// One column, checked. `data` is as on the wire after the head and the bits for blanks.
#[derive(Debug, Clone, PartialEq)]
pub struct Column { pub ty: Type, pub rows: u32, pub blanks: Option<Vec<u8>>, pub data: Vec<u8> }
impl Column {
    pub fn is_blank(&self, row: u32) -> bool { self.blanks.as_ref().is_some_and(|b| b[(row / 8) as usize] >> (row % 8) & 1 == 1) }
    pub fn any_blank(&self) -> bool { self.blanks.as_ref().is_some_and(|b| b.iter().any(|x| *x != 0)) }
    /// Bytes of it on the wire.
    pub fn write(&self, e: &mut Enc) {
        e.u8(self.ty.kind.number()).u8(u8::from(self.blanks.is_some())).u8(self.ty.inner).u8(0).u32(self.rows);
        if let Some(b) = &self.blanks { e.0.extend_from_slice(b); }
        e.0.extend_from_slice(&self.data);
    }
    /// Reads and checks one column. Everything that is wrong is the fault of whoever wrote it.
    pub fn read(d: &mut Dec<'_>, most: u64) -> Result<Self> {
        let bad = |t: &str| Refusal::Broken(format!("a column: {t}"));
        let kind = Kind::from_number(d.u8()?)?;
        let flags = d.u8()?;
        let inner = d.u8()?;
        if d.u8()? != 0 || flags > 1 { return Err(bad("bytes that have to be 0 are not")); }
        let ty = { let mut e = Enc::default(); e.u8(kind.number()).u8(inner); Type::read(&mut Dec::new(&e.0))? };
        let rows = d.u32()?;
        if rows > ROWS_MOST { return Err(bad("too many rows")); }
        let n = rows as usize;
        let blanks = if flags & 1 == 1 {
            let b = d.take(n.div_ceil(8))?.to_vec();
            if n % 8 != 0 && b[n / 8] >> (n % 8) != 0 { return Err(bad("bits for blanks behind the last row")); }
            Some(b)
        } else { None };
        let data = match ty.kind.size() {
            Some(s) => d.take(n.checked_mul(s).ok_or_else(|| bad("too large"))?)?.to_vec(),
            None => {
                let offs = d.take((n + 1) * 4)?;
                let at = |k: usize| u32::from_le_bytes([offs[4 * k], offs[4 * k + 1], offs[4 * k + 2], offs[4 * k + 3]]) as usize;
                if at(0) != 0 { return Err(bad("the first offset is not 0")); }
                for k in 0..n { if at(k + 1) < at(k) { return Err(bad("offsets that do not rise")); } }
                let len = at(n);
                if len as u64 > most { return Err(Refusal::TooLarge("a column larger than allowed".into())); }
                let body = d.take(len)?;
                match ty.kind {
                    Kind::Text => for k in 0..n { std::str::from_utf8(&body[at(k)..at(k + 1)]).map_err(|_| bad("a text that is not UTF-8"))?; },
                    Kind::List => { let s = ty.item()?.size().unwrap_or(1); for k in 0..n { if (at(k + 1) - at(k)) % s != 0 { return Err(bad("a list that ends inside an item")); } } }
                    _ => {}
                }
                let mut v = offs.to_vec();
                v.extend_from_slice(body);
                v
            }
        };
        let c = Self { ty, rows, blanks, data };
        c.check_values()?;
        Ok(c)
    }
    fn check_values(&self) -> Result<()> {
        let bad = |t: &str| Refusal::Broken(format!("a column: {t}"));
        let n = self.rows as usize;
        let i64_at = |b: &[u8], k: usize| i64::from_le_bytes(b[8 * k..8 * k + 8].try_into().unwrap_or_default());
        let fixed = |k: Kind, b: &[u8], m: usize| -> Result<()> {
            for j in 0..m {
                match k {
                    Kind::YesNo => if b[j] > 1 { return Err(bad("a yes or no that is neither 0 nor 1")); },
                    Kind::Date => if !(DAY_FIRST..=DAY_LAST).contains(&i64_at(b, j)) { return Err(bad("a date outside the years 1 to 9999")); },
                    Kind::Time => if !(DAY_FIRST * 86_400_000_000..(DAY_LAST + 1) * 86_400_000_000).contains(&i64_at(b, j)) { return Err(bad("a time outside the years 1 to 9999")); },
                    _ => {}
                }
            }
            Ok(())
        };
        match self.ty.kind {
            Kind::YesNo | Kind::Date | Kind::Time => fixed(self.ty.kind, &self.data, n),
            Kind::List => { let i = self.ty.item()?; let body = &self.data[(n + 1) * 4..]; fixed(i, body, body.len() / i.size().unwrap_or(1)) }
            _ => Ok(()),
        }
    }

    /* ---- for authors and tests: making and reading columns */

    pub fn numbers(v: &[Option<f64>]) -> Self { Self::fixed(Type::of(Kind::Number), v.iter().map(|x| x.map(f64::to_le_bytes)).collect::<Vec<_>>()) }
    pub fn wholes(v: &[Option<i64>]) -> Self { Self::fixed(Type::of(Kind::Whole), v.iter().map(|x| x.map(i64::to_le_bytes)).collect::<Vec<_>>()) }
    pub fn texts(v: &[Option<&str>]) -> Self { Self::var(Type::of(Kind::Text), &v.iter().map(|x| x.map(str::as_bytes)).collect::<Vec<_>>()) }
    fn fixed<const N: usize>(ty: Type, v: Vec<Option<[u8; N]>>) -> Self {
        let blanks = blanks_of(v.iter().map(Option::is_none));
        let mut data = Vec::with_capacity(v.len() * N);
        for x in &v { data.extend_from_slice(&x.unwrap_or([0; N])); }
        Self { ty, rows: v.len() as u32, blanks, data }
    }
    fn var(ty: Type, v: &[Option<&[u8]>]) -> Self {
        let blanks = blanks_of(v.iter().map(Option::is_none));
        let mut offs = Vec::with_capacity((v.len() + 1) * 4);
        let mut body = Vec::new();
        offs.extend_from_slice(&0u32.to_le_bytes());
        for x in v { body.extend_from_slice(x.unwrap_or(&[])); offs.extend_from_slice(&(body.len() as u32).to_le_bytes()); }
        offs.extend_from_slice(&body);
        Self { ty, rows: v.len() as u32, blanks, data: offs }
    }
    pub fn number_at(&self, k: u32) -> Option<f64> { (self.ty.kind == Kind::Number && !self.is_blank(k)).then(|| f64::from_le_bytes(self.data[8 * k as usize..8 * k as usize + 8].try_into().unwrap_or_default())) }
    pub fn whole_at(&self, k: u32) -> Option<i64> { (matches!(self.ty.kind, Kind::Whole | Kind::Date | Kind::Time) && !self.is_blank(k)).then(|| i64::from_le_bytes(self.data[8 * k as usize..8 * k as usize + 8].try_into().unwrap_or_default())) }
    pub fn piece_at(&self, k: u32) -> Option<&[u8]> {
        if self.ty.kind.size().is_some() || self.is_blank(k) { return None; }
        let at = |j: usize| u32::from_le_bytes(self.data[4 * j..4 * j + 4].try_into().unwrap_or_default()) as usize;
        let base = (self.rows as usize + 1) * 4;
        Some(&self.data[base + at(k as usize)..base + at(k as usize + 1)])
    }
    pub fn text_at(&self, k: u32) -> Option<&str> { if self.ty.kind == Kind::Text { self.piece_at(k).and_then(|b| std::str::from_utf8(b).ok()) } else { None } }
}
fn blanks_of(b: impl Iterator<Item = bool>) -> Option<Vec<u8>> {
    let mut v = Vec::new();
    let mut any = false;
    for (k, x) in b.enumerate() {
        if k % 8 == 0 { v.push(0); }
        if x { v[k / 8] |= 1 << (k % 8); any = true; }
    }
    any.then_some(v)
}
/// Several columns one behind the other, as in a message.
pub fn write_all(c: &[Column]) -> Vec<u8> { let mut e = Enc::default(); for x in c { x.write(&mut e); } e.0 }
pub fn read_all(b: &[u8], count: usize, most: u64) -> Result<Vec<Column>> {
    let mut d = Dec::new(b);
    let mut v = Vec::with_capacity(count.min(64));
    for _ in 0..count { v.push(Column::read(&mut d, most)?); }
    d.end()?;
    Ok(v)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn both_ways() {
        let c = [Column::numbers(&[Some(1.5), None, Some(-2.0)]), Column::texts(&[Some("ä"), Some(""), None]), Column::wholes(&[Some(7), Some(8), Some(9)])];
        let b = write_all(&c);
        let r = read_all(&b, 3, 1 << 20).unwrap();
        assert_eq!(r, c);
        assert_eq!(r[0].number_at(1), None);
        assert_eq!(r[1].text_at(0), Some("ä"));
        assert_eq!(r[2].whole_at(2), Some(9));
        assert!(r[2].blanks.is_none());
    }
    #[test]
    fn wrong_ones() {
        let good = write_all(&[Column::texts(&[Some("ab"), Some("c")])]);
        // every cut is refused
        for n in 0..good.len() { assert!(read_all(&good[..n], 1, 1 << 20).is_err(), "cut at {n}"); }
        // offsets that fall, text that is not UTF-8, bits behind the last row, a yesno of 2, a date in the year 10000
        let mut x = good.clone(); x[12] = 3; x[16] = 2; assert!(read_all(&x, 1, 1 << 20).is_err());
        let mut x = good.clone(); let l = x.len(); x[l - 1] = 0xff; assert!(read_all(&x, 1, 1 << 20).is_err());
        let mut b = Column::numbers(&[None, Some(1.0)]); b.blanks = Some(vec![0b101]); assert!(read_all(&write_all(&[b]), 1, 1 << 20).is_err());
        let y = Column { ty: Type::of(Kind::YesNo), rows: 1, blanks: None, data: vec![2] }; assert!(read_all(&write_all(&[y]), 1, 1 << 20).is_err());
        let d = Column { ty: Type::of(Kind::Date), rows: 1, blanks: None, data: (DAY_LAST + 1).to_le_bytes().to_vec() }; assert!(read_all(&write_all(&[d]), 1, 1 << 20).is_err());
        // a column larger than allowed, and bytes too many
        assert!(read_all(&good, 1, 2).is_err());
        let mut x = good.clone(); x.push(0); assert!(read_all(&x, 1, 1 << 20).is_err());
    }
    #[test]
    fn types() {
        assert_eq!(Type::parse("list of whole").unwrap().word(), "list of whole");
        assert_eq!(Type::parse("decimal(4)").unwrap().inner, 4);
        assert!(Type::parse("list of text").is_err());
        assert!(Type::parse("object").is_err());
        assert!(Type::parse("decimal(19)").is_err());
    }
}
