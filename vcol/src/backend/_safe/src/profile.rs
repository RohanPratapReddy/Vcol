//! What makes a file safe (SPEC-SAFE 2 and 3): the only program there is, the types that are allowed, and how a column is made of its hidden parts.
use crate::error::{bad, need, unsupported, Error, Result};
use crate::format::*;
use crate::header::Layout;
use crate::integrity::crc32;
use crate::json::Json;
use crate::limits::Limits;
use std::collections::HashSet;
use std::fmt;

/// The type of a column that a program sees.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Type {
    Bool,
    /// Signed, bytes.
    Int(u8),
    Uint(u8),
    Float(u8),
    /// Code points of 1, 2 or 4 bytes.
    Char(u8),
    /// i64 with this many places.
    Decimal(u8),
    /// i64 since 1970 in the unit `UNITS[n]`; the smallest number is a null.
    Datetime(u8),
    Text,
    /// Files: 0xE1 images, 0xE2 videos, 0xE3 sound, 0xF3 Vcol files.
    File(u8),
    /// Arrays of one shape, 0xE1 .. 0xE6, with this element type.
    Array(u8, u32),
    /// As many bytes in every row, `width` of them.
    Byte,
    Bytes,
    /// Places in the list `names`, 1, 2 or 4 bytes each.
    Enum(u8),
    /// Two fields, `re` and `im`, with this element type.
    Complex(u32),
    /// Three fields: `neg`, `num` and `den`, the last two so many bytes.
    Fraction(u8),
    /// Its fields are in `fields`.
    Struct,
}
impl Type {
    /// Its values are those of its fields.
    pub fn has_fields(self) -> bool {
        matches!(self, Type::Struct | Type::Complex(_) | Type::Fraction(_))
    }
}
fn number_name(e: u32) -> String {
    format!("{}{}", ["i", "u", "f"][(e as usize >> 4).saturating_sub(4).min(2)], width_of(e).unwrap_or(0))
}
fn array_name(k: u8) -> &'static str {
    match k {
        0xE1 => "image",
        0xE2 => "video",
        0xE3 => "audio",
        0xE4 => "vector",
        0xE5 => "matrix",
        0xF3 => "Vcol",
        _ => "tensor",
    }
}
impl fmt::Display for Type {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match *self {
            Type::Bool => write!(f, "bool"),
            Type::Int(w) => write!(f, "i{w}"),
            Type::Uint(w) => write!(f, "u{w}"),
            Type::Float(w) => write!(f, "f{w}"),
            Type::Char(_) => write!(f, "char"),
            Type::Decimal(p) => write!(f, "decimal({p})"),
            Type::Datetime(u) => write!(f, "datetime[{}]", UNITS[usize::from(u)]),
            Type::Text => write!(f, "text"),
            Type::File(k) => write!(f, "{} files", array_name(k)),
            Type::Array(k, e) => write!(f, "{} of {}", array_name(k), number_name(e)),
            Type::Byte | Type::Bytes => write!(f, "bytes"),
            Type::Enum(_) => write!(f, "enum"),
            Type::Complex(e) => write!(f, "complex({})", number_name(e)),
            Type::Fraction(w) => write!(f, "fraction(u{w})"),
            Type::Struct => write!(f, "struct"),
        }
    }
}

/// A name in the list of an enum. A withdrawn one stands in old rows only.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct EnumName {
    pub name: String,
    pub number: Option<i64>,
    pub withdrawn: bool,
}

/// A visible column, or a field of one, and the stored ones it is made of.
#[derive(Debug, Clone)]
pub struct Visible {
    pub name: String,
    pub ty: Type,
    pub shape: Vec<u32>,
    pub rows: u64,
    pub nulls: u64,
    /// Bytes of one value; 0 for text, files, bytes of any length and what has fields.
    pub width: u64,
    /// The columns that it is made of; each can be read like any other.
    pub fields: Vec<Visible>,
    /// The list of an enum, in the order of its places.
    pub names: Vec<EnumName>,
    /// What the type of a struct is called; often nothing.
    pub called: String,
    /// The validity of everything that this is a field of: a null there is one here.
    pub(crate) outer: Vec<u32>,
    pub(crate) id: u32,
    pub(crate) valid: Option<u32>,
    pub(crate) ends: Option<u32>,
    pub(crate) bytes: Option<u32>,
}
impl Visible {
    pub fn nullable(&self) -> bool {
        self.valid.is_some() || !self.outer.is_empty() || matches!(self.ty, Type::Datetime(_))
    }
    /// The same type, fields and names included. Of two lists of an enum one may go on where the other ends.
    pub fn like(&self, o: &Visible) -> bool {
        let same = self.ty == o.ty || matches!((self.ty, o.ty), (Type::Char(_), Type::Char(_)) | (Type::Enum(_), Type::Enum(_)));
        same && self.shape == o.shape
            && self.called == o.called
            && self.fields.len() == o.fields.len()
            && self.fields.iter().zip(&o.fields).all(|(a, b)| a.name == b.name && a.like(b))
            && self.names.iter().zip(&o.names).all(|(a, b)| a.name == b.name && a.number == b.number)
    }
    /// It and all fields in it.
    pub(crate) fn all<'a>(&'a self, out: &mut Vec<&'a Visible>) {
        out.push(self);
        self.fields.iter().for_each(|f| f.all(out));
    }
}

fn type_of(i: usize, l: &Layout) -> Result<Type> {
    let c = &l.cols[i];
    let no = |d: &str| unsupported(format!("3: column {i}: {d}"));
    let (rank, plain) = (c.shape.len(), c.shape.is_empty() && c.tail.is_empty());
    let w = width_of(c.elem).unwrap_or(0) as u8;
    match c.dtype {
        TEXT | BYTES | VCOL | 0xE1..=0xE3 if c.elem == 0 => {
            need!(plain && c.parts.is_empty(), no("a text with something of its own"));
            Ok(match c.dtype { TEXT => Type::Text, BYTES => Type::Bytes, k => Type::File(k as u8) })
        }
        BYTE => {
            need!(c.elem == 0x50 && rank <= 1 && c.tail.is_empty() && (1..=1 << 24).contains(&c.width), no("not a plain column of bytes"));
            Ok(Type::Byte)
        }
        ENUM => {
            need!(matches!(c.elem, 0x50..=0x52) && rank == 0, no("not a plain enum"));
            Ok(Type::Enum(w))
        }
        t if has_fields(t) => {
            need!(c.elem == 0 && rank == 0 && c.parts.is_empty() && (t == STRUCT || c.tail.is_empty()), no("a struct with values of its own"));
            Ok(match complex_part(t) {
                Some(e) => Type::Complex(e),
                None if t == STRUCT => Type::Struct,
                None => Type::Fraction(1 << (t - 0xB0)),
            })
        }
        0xE1..=0xE6 => {
            let ranks = [2..=3, 4..=4, 1..=2, 1..=1, 2..=2, 1..=8];
            need!(is_number(c.elem) && c.tail.is_empty() && c.width > 0, no("arrays of another kind"));
            need!(ranks[c.dtype as usize - 0xE1].contains(&rank), no("wrong number of dimensions"));
            Ok(Type::Array(c.dtype as u8, c.elem))
        }
        t if is_decimal(t) => {
            need!(c.elem == 0x43 && plain, no("not a plain decimal"));
            Ok(Type::Decimal((t - DECIMAL) as u8))
        }
        0x43 if !c.tail.is_empty() => {
            need!(c.elem == 0x43 && rank == 0, no("a type that is not allowed"));
            let u = UNITS.iter().position(|u| c.tail == format!("{{\"datetime\": \"{u}\"}}").as_bytes());
            u.map(|u| Type::Datetime(u as u8)).ok_or_else(|| no("a description that is not allowed"))
        }
        t => {
            need!(c.elem == t && plain, no("a type that is not allowed"));
            match t {
                0x30 => Ok(Type::Bool),
                0x40..=0x43 => Ok(Type::Int(w)),
                0x50..=0x53 => Ok(Type::Uint(w)),
                0x61..=0x63 => Ok(Type::Float(w)),
                0x70..=0x72 => Ok(Type::Char(w)),
                _ => Err(no("a type that is not allowed")),
            }
        }
    }
}

/// The list of an enum: "ENM5", with numbers or not, bytes of a length, two zeros, how many; for each name its state, its number, its length and itself; "enm5".
fn enum_names(b: &[u8]) -> Option<Vec<EnumName>> {
    let body = b.strip_prefix(b"ENM5")?.strip_suffix(b"enm5")?;
    let (&[numbers @ 0..=1, lw @ 1..=2, 0, 0], rest) = body.split_first_chunk::<4>()? else { return None };
    let (n, mut rest) = rest.split_first_chunk::<4>()?;
    let n = u32::from_le_bytes(*n) as usize;
    if n == 0 || n > rest.len() / (2 + 8 * usize::from(numbers) + usize::from(lw)) {
        return None;
    }
    let mut out = Vec::with_capacity(n);
    for _ in 0..n {
        let (&state, r) = rest.split_first()?;
        let (number, r) = if numbers == 1 { r.split_first_chunk::<8>().map(|(x, r)| (Some(i64::from_le_bytes(*x)), r))? } else { (None, r) };
        let (len, r) = (r.get(..lw.into())?, &r[lw.into()..]);
        let len = len.iter().rev().fold(0, |v, &x| v << 8 | usize::from(x));
        let name = std::str::from_utf8(r.get(..len)?).ok()?;
        if state > 1 || len == 0 {
            return None;
        }
        out.push(EnumName { name: name.into(), number, withdrawn: state == 1 });
        rest = &r[len..];
    }
    let once = out.iter().map(|x| &x.name[..]).collect::<HashSet<_>>().len() == n && (numbers == 0 || out.iter().map(|x| x.number).collect::<HashSet<_>>().len() == n);
    (rest.is_empty() && once).then_some(out)
}
/// `{"struct": 1}` or `{"struct": 1, "name": "Point"}` -> the name.
fn struct_name(b: &[u8]) -> Option<String> {
    let rest = b.strip_prefix(b"{\"struct\": 1")?;
    if rest == b"}" {
        return Some(String::new());
    }
    rest.strip_prefix(b", \"name\": \"")?;
    match Json::parse(b).ok()? {
        Json::Object(m) if m.len() == 2 => m[1].1.text().filter(|n| !n.is_empty() && !n.contains('\0')).map(String::from),
        _ => None,
    }
}

/// The columns while their visible forms are made: the parts of each by role, and its fields.
struct Making<'a> {
    l: &'a Layout,
    kids: &'a [[Option<u32>; 4]],
    fields: &'a [Vec<u32>],
}
impl Making<'_> {
    fn visible(&self, i: usize, outer: &[u32], depth: usize) -> Result<Visible> {
        let (l, c) = (self.l, &self.l.cols[i]);
        let no = |d: &str| unsupported(format!("3: column {i}: {d}"));
        let ty = type_of(i, l)?;
        let [_, valid, ends, bytes] = self.kids[i];
        if matches!(ty, Type::Datetime(_)) {
            need!(valid.is_none(), no("a time with a validity column"));
        } else {
            need!((c.nulls == 0) == valid.is_none(), no("the number of nulls does not fit"));
        }
        if matches!(ty, Type::Text | Type::Bytes | Type::File(_)) {
            let (Some(e), Some(b)) = (ends, bytes) else { return Err(no("a text without ends or bytes")) };
            let s = &l.spaces[l.cols[b as usize].space as usize];
            need!(s.parent == 0 && s.ends == e, no("its bytes are not those of its ends"));
        }
        // the name of a field stands behind the last zero of its stored name
        let own = if c.parent == NONE { &c.name[..] } else { c.name.rsplit(|&x| x == 0).next().unwrap_or(&[]) };
        let mut v = Visible {
            name: String::from_utf8_lossy(own).into_owned(), ty, shape: c.shape.clone(), rows: c.rows, nulls: c.nulls, width: if ty.has_fields() { 0 } else { c.width },
            fields: Vec::new(), names: Vec::new(), called: String::new(), outer: outer.to_vec(), id: i as u32, valid, ends, bytes,
        };
        if let Type::Enum(_) = ty {
            v.names = enum_names(&c.tail).ok_or_else(|| no("a bad list of names"))?;
        }
        if !ty.has_fields() {
            return Ok(v);
        }
        need!(depth < MAX_DEPTH, no("structs nested too deep"));
        if ty == Type::Struct {
            v.called = struct_name(&c.tail).ok_or_else(|| no("a description that is not allowed"))?;
        }
        let mut around = outer.to_vec();
        around.extend(valid);
        let mut seen = HashSet::new();
        for &k in &self.fields[i] {
            let own = l.cols[k as usize].name.rsplit(|&x| x == 0).next().unwrap_or(&[]);
            need!(!own.is_empty() && std::str::from_utf8(own).is_ok() && seen.insert(own), bad("S15", format!("the name of column {k}")));
            v.fields.push(self.visible(k as usize, &around, depth + 1)?);
        }
        let f = &v.fields;
        let right = match ty {
            Type::Complex(e) => {
                let part = |x: &Visible| l.cols[x.id as usize].elem == e && (matches!(x.ty, Type::Array(0xE4..=0xE6, _)) || l.cols[x.id as usize].dtype == e);
                matches!(&f[..], [a, b] if a.name == "re" && b.name == "im" && part(a) && a.ty == b.ty && a.shape == b.shape && a.valid.is_none() && b.valid.is_none())
            }
            Type::Fraction(w) => {
                matches!(&f[..], [a, b, c] if a.name == "neg" && b.name == "num" && c.name == "den" && a.ty == Type::Bool && b.ty == Type::Uint(w) && c.ty == Type::Uint(w) && f.iter().all(|x| x.valid.is_none()))
            }
            _ => !f.is_empty() && f.len() < 65_536,
        };
        need!(right, no("not the parts that its type has"));
        Ok(v)
    }
}

/// The programs: each partition has the one that loads every column and gives it out as it is (2.1). Fills in `lw`.
fn programs(l: &mut Layout, area: &[u8]) -> Result<()> {
    need!(area.len() as u64 == l.area_len && crc32(0, area) == l.area_crc, Error::CrcMismatch { region: "S5: programs" });
    let mut used = 0;
    for (i, p) in l.parts.iter_mut().enumerate() {
        let no = || unsupported(format!("S14: the program of partition {i}"));
        need!(p.list % 8 == 0 && p.list <= used, bad("programs", "a program out of place"));
        let len = u16_at(area, p.list)?;
        zero(slice(area, p.list + 2, 6)?, "S16: programs")?;
        let g = slice(area, p.list + 8, len)?;
        let n = p.cols.len();
        need!(g.len() >= 4, no());
        p.lw = u64::from(g[3]);
        need!(matches!(p.lw, 1 | 2 | 4), no());
        let mut want = vec![2 * n as u8, n as u8, n as u8, g[3]];
        want.extend(0..n as u8);
        want.resize(want.len().next_multiple_of(8), 0);
        for (k, c) in p.cols.iter().enumerate() {
            want.extend([0x00, k as u8, 0, 0, 0, 0, 0, 0, 0xFF, 0, k as u8, 0]);
            want.extend(c.to_le_bytes());
        }
        need!(g == want, no());
        let end = p.list + 8 + len;
        need!(p.list == used || end <= used, bad("programs", "a program out of place"));
        used = used.max(end);
        // the chunks must fill the block, but for zeros up to the next 64 bytes
        need!(up(p.chunk_at(p.chunks), 64)? == p.len, crate::error::extent(format!("2.1: the chunks of partition {i}")));
    }
    need!(used == l.area_len, bad("programs", "bytes behind the last program"));
    Ok(())
}

/// All rules about the structure. Afterwards only bytes and values are left to be checked.
pub fn check(l: &mut Layout, area: &[u8], lim: &Limits) -> Result<Vec<Visible>> {
    need!(l.content == 0, unsupported("S7: a collection of documents"));
    need!(!l.odd_parts, unsupported("S7: a metadata part that is not allowed"));
    let mut decoded = 0u64;
    let mut names = HashSet::new();
    let mut kids = vec![[None::<u32>; 4]; l.cols.len()];
    let mut fields = vec![Vec::<u32>::new(); l.cols.len()];
    let mut taken = vec![false; l.spaces.len()];
    for (i, c) in l.cols.iter().enumerate() {
        let no = |d: &str| unsupported(format!("3: column {i}: {d}"));
        need!(c.stages == 1, unsupported(format!("S12: column {i} is compressed")));
        need!(c.quality == 0 && c.order == 0 && c.target == 0, no("an order or a loss"));
        need!(c.width == 0 || c.rows == 0 || !c.parts.is_empty(), no("its rows are not stored"));
        decoded = decoded.saturating_add(c.rows.saturating_mul(c.width));
        if c.role == 0 && c.parent != NONE {
            let p = &l.cols[c.parent as usize];
            need!(p.role == 0 && has_fields(p.dtype) && c.space == 0 && c.name[0] == 0, no("part of another column"));
            fields[c.parent as usize].push(i as u32);
            continue;
        }
        if c.role == 0 {
            need!(c.space == 0, no("part of another column"));
            let bad_name = || bad("S15", format!("the name of column {i}"));
            need!(!c.name.contains(&0) && std::str::from_utf8(&c.name).is_ok() && names.insert(&c.name[..]), bad_name());
            continue;
        }
        need!(c.parent != NONE && c.name[0] == 0, bad("S15", format!("column {i} has a role, but is not hidden")));
        let p = &l.cols[c.parent as usize];
        need!(c.role <= 3 && p.role == 0, no("a role that is not allowed"));
        need!(c.elem == c.dtype && c.dtype == if c.role == 2 { 0x53 } else { 0x50 } && c.shape.is_empty() && c.tail.is_empty() && c.nulls == 0, no("not a plain part of a column"));
        let slot = &mut kids[c.parent as usize][usize::from(c.role)];
        need!(slot.is_none(), no("a second part of one kind"));
        *slot = Some(i as u32);
        need!(c.role == 1 || (p.elem == 0 && matches!(p.dtype, TEXT | BYTES | VCOL | 0xE1..=0xE3)), no("ends or bytes of a column that has none"));
        if c.role == 3 {
            need!(c.space != 0 && !std::mem::replace(&mut taken[c.space as usize], true), no("bytes in a row space of others"));
        } else {
            need!(c.space == 0, no("a wrong row space"));
        }
    }
    need!(taken.iter().skip(1).all(|&t| t), unsupported("3: a row space without a use"));
    Limits::check("bytes of values", decoded, lim.max_decoded)?;
    let making = Making { l: &*l, kids: &kids, fields: &fields };
    let out = (0..l.cols.len()).filter(|&i| l.cols[i].role == 0 && l.cols[i].parent == NONE).map(|i| making.visible(i, &[], 0)).collect::<Result<Vec<_>>>()?;
    let keyed = kids.iter().any(|k| k[1].is_some());
    need!(l.special[2] == u8::from(keyed) && is_zero(&l.special[3..]), bad("S11", "special values that are not allowed"));
    programs(l, area)?;
    Ok(out)
}
