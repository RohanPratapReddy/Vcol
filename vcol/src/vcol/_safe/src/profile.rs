//! What makes a file safe (SPEC-SAFE 2 and 3): the only program there is, the types that are allowed, and how a column is made of its hidden parts.
use crate::error::{bad, need, unsupported, Error, Result};
use crate::format::*;
use crate::header::Layout;
use crate::integrity::crc32;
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
    /// Files: 0xE1 images, 0xE2 videos, 0xE3 sound.
    File(u8),
    /// Arrays of one shape, 0xE1 .. 0xE6, with this element type.
    Array(u8, u32),
}
fn array_name(k: u8) -> &'static str {
    match k {
        0xE1 => "image",
        0xE2 => "video",
        0xE3 => "audio",
        0xE4 => "vector",
        0xE5 => "matrix",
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
            Type::Array(k, e) => write!(f, "{} of {}{}", array_name(k), ["i", "u", "f"][(e as usize >> 4).saturating_sub(4).min(2)], width_of(e).unwrap_or(0)),
        }
    }
}

/// A visible column and the stored ones it is made of.
#[derive(Debug, Clone)]
pub struct Visible {
    pub name: String,
    pub ty: Type,
    pub shape: Vec<u32>,
    pub rows: u64,
    pub nulls: u64,
    /// Bytes of one value; 0 for text and files.
    pub width: u64,
    pub(crate) id: u32,
    pub(crate) valid: Option<u32>,
    pub(crate) ends: Option<u32>,
    pub(crate) bytes: Option<u32>,
}
impl Visible {
    pub fn nullable(&self) -> bool {
        self.valid.is_some() || matches!(self.ty, Type::Datetime(_))
    }
}

fn type_of(i: usize, l: &Layout) -> Result<Type> {
    let c = &l.cols[i];
    let no = |d: &str| unsupported(format!("3: column {i}: {d}"));
    let (rank, plain) = (c.shape.len(), c.shape.is_empty() && c.tail.is_empty());
    let w = width_of(c.elem).unwrap_or(0) as u8;
    match c.dtype {
        TEXT | 0xE1..=0xE3 if c.elem == 0 => {
            need!(plain && c.parts.is_empty(), no("a text with something of its own"));
            Ok(if c.dtype == TEXT { Type::Text } else { Type::File(c.dtype as u8) })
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
    let mut run = 40 * l.cols.len() as u64;
    let mut decoded = 0u64;
    let mut names = HashSet::new();
    let mut kids = vec![[None::<u32>; 4]; l.cols.len()];
    let mut taken = vec![false; l.spaces.len()];
    for (i, c) in l.cols.iter().enumerate() {
        let no = |d: &str| unsupported(format!("3: column {i}: {d}"));
        need!(u64::from(c.extras_at) == if c.extras_len > 0 { run } else { 0 }, crate::error::extent(format!("S9: the extras of column {i}")));
        run += u64::from(c.extras_len);
        need!(c.stages == 1, unsupported(format!("S12: column {i} is compressed")));
        need!(c.quality == 0 && c.order == 0 && c.target == 0, no("an order or a loss"));
        need!(c.width == 0 || c.rows == 0 || !c.parts.is_empty(), no("its rows are not stored"));
        decoded = decoded.saturating_add(c.rows.saturating_mul(c.width));
        if c.role == 0 {
            need!(c.parent == NONE && c.space == 0, no("part of another column"));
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
        need!(c.role == 1 || (p.elem == 0 && matches!(p.dtype, TEXT | 0xE1..=0xE3)), no("ends or bytes of a column that has none"));
        if c.role == 3 {
            need!(c.space != 0 && !std::mem::replace(&mut taken[c.space as usize], true), no("bytes in a row space of others"));
        } else {
            need!(c.space == 0, no("a wrong row space"));
        }
    }
    let cm_len = run;
    need!(taken.iter().skip(1).all(|&t| t), unsupported("3: a row space without a use"));
    Limits::check("bytes of values", decoded, lim.max_decoded)?;
    let mut out = Vec::new();
    for (i, c) in l.cols.iter().enumerate().filter(|(_, c)| c.role == 0) {
        let no = |d: &str| unsupported(format!("3: column {i}: {d}"));
        let ty = type_of(i, l)?;
        let [_, valid, ends, bytes] = kids[i];
        if matches!(ty, Type::Datetime(_)) {
            need!(valid.is_none(), no("a time with a validity column"));
        } else {
            need!((c.nulls == 0) == valid.is_none(), no("the number of nulls does not fit"));
        }
        if matches!(ty, Type::Text | Type::File(_)) {
            let (Some(e), Some(b)) = (ends, bytes) else { return Err(no("a text without ends or bytes")) };
            let s = &l.spaces[l.cols[b as usize].space as usize];
            need!(s.parent == 0 && s.ends == e, no("its bytes are not those of its ends"));
        }
        let name = String::from_utf8_lossy(&c.name).into_owned();
        out.push(Visible { name, ty, shape: c.shape.clone(), rows: c.rows, nulls: c.nulls, width: c.width, id: i as u32, valid, ends, bytes });
    }
    let keyed = kids.iter().any(|k| k[1].is_some());
    need!(l.special[2] == u8::from(keyed) && is_zero(&l.special[3..]), bad("S11", "special values that are not allowed"));
    need!(cm_len == l.meta_columns, crate::error::extent("S9: bytes behind the extras"));
    programs(l, area)?;
    Ok(out)
}
