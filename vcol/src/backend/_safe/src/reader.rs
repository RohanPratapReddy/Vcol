//! Opening and reading. [`SafeFile`] holds the whole file in memory of its own and has checked every byte and value of it before anybody sees one.
//! [`PartsFile`] reads groups of chunks when they are asked for and compares each with its hash first. Neither maps a file.
use crate::error::{bad, extent, need, printable, unsupported, Error, Result};
use crate::format::*;
use crate::header::{self, Footer, Layout, Part};
use crate::integrity::{self, crc32, data_digest, hash, partition_digest, Hash, Hashes, Sha256Fn, LEAF};
#[cfg(feature = "aead")]
use crate::keys::{Password, SealKey};
use crate::limits::Limits;
use crate::profile::{self, Type, Visible};
use crate::prefix::{self, Bare};
use crate::repair;
#[cfg(feature = "aead")]
use crate::seal::{self, piece_hash, Asked, Proven, Seal, SetSeal};
#[cfg(feature = "aead")]
use crate::through::{reveal, Checked};
use crate::sign::{self, PublicKey, Signed};
use std::collections::{BTreeMap, HashMap};
use std::fs::File;
use std::io::{Read, Seek, SeekFrom};
use std::path::Path;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Mutex, OnceLock};

/// How a file is opened.
#[derive(Debug, Clone, Default)]
pub struct OpenOptions {
    pub limits: Limits,
    /// Keys that are trusted. Not empty: the file must be signed by one of them, or it is refused.
    pub keys: Vec<PublicKey>,
    /// The text of a detached signature. Without it one inside the file (`SIG5`) is taken. Only with keys: without them it would prove nothing.
    pub signature: Option<Vec<u8>>,
    /// Another SHA-256 for the large digests, those of the data and the partitions: a program that has a faster one can hand it over.
    /// It only computes; what is compared with what is decided here. `None`: the one of this crate.
    pub sha256: Option<Sha256Fn>,
    /// Keys and a password that are trusted for seals. Any of them given: the file must have a seal, one of them must have made it, and what the others say to have made must be right.
    #[cfg(feature = "aead")]
    pub seal_keys: Vec<SealKey>,
    #[cfg(feature = "aead")]
    pub seal_password: Option<Password>,
    /// Refuses a file without a seal, also when nobody is asked for. Then the seal finds damage, but says nothing about who made it.
    #[cfg(feature = "aead")]
    pub need_seal: bool,
    /// The lowest number of a seal that is taken. Only with keys or a password.
    #[cfg(feature = "aead")]
    pub min_seal: u64,
    /// The file belongs to a set of partitions: the seal of its lookup file, which was opened with the keys, is the proof, and the file has to be one of those that it names.
    #[cfg(feature = "aead")]
    pub seal_set: Option<std::sync::Arc<SetSeal>>,
}

/// Why a file with more than one image is no [`SafeFile`]; it may be a [`crate::SafeBox`].
pub(crate) const BOX: &str = "S1: a table with changes or a database";
const SEAL_TAIL: &[u8; 8] = b"5LES5LES";
/// What was found behind the image.
#[derive(Debug, Default)]
struct Behind {
    signed: Option<Signed>,
    #[cfg(feature = "aead")]
    seal: Option<Seal>,
}

impl OpenOptions {
    pub(crate) fn sane(&self) -> Result<()> {
        need!(self.signature.is_none() || !self.keys.is_empty(), Error::BadSignature { detail: "it means nothing without a key that is trusted".into() });
        #[cfg(feature = "aead")]
        need!(self.min_seal == 0 || self.asks() || self.seal_set.is_some(), Error::BadSeal { detail: "its number means nothing without a key that is trusted".into() });
        Ok(())
    }
    #[cfg(feature = "aead")]
    pub(crate) fn asks(&self) -> bool {
        !self.seal_keys.is_empty() || self.seal_password.is_some()
    }
    /// The seal of a file of `end` bytes, which `read` reads. Without support for seals a file that has one is refused.
    #[cfg(feature = "aead")]
    pub(crate) fn sealed(&self, end: u64, read: &mut seal::Read) -> Result<Option<seal::Block>> {
        let b = seal::Block::find(end, &self.limits, read)?;
        need!(b.is_some() || !(self.asks() || self.need_seal || self.seal_set.is_some()), Error::NotSealed);
        Ok(b)
    }
    #[cfg(feature = "aead")]
    pub(crate) fn asked(&self) -> Asked<'_> {
        Asked { keys: &self.seal_keys, password: self.seal_password.as_ref(), least: self.min_seal, limits: &self.limits }
    }
}

/// Rows of one column. Nulls have the value 0 or no bytes.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Rows {
    /// Fixed types: the values one after the other, little endian. Text and files: their bytes.
    pub data: Vec<u8>,
    /// Text and files: where each row ends in `data`.
    pub ends: Option<Vec<u64>>,
    /// 1: a value, 0: a null. `None`: no nulls (times: they are the smallest number). Structs, complex numbers and fractions always have it, and no bytes: read their fields.
    pub valid: Option<Vec<u8>>,
    pub width: u64,
}
impl Rows {
    pub fn len(&self) -> usize {
        match (&self.ends, &self.valid) {
            (Some(e), _) => e.len(),
            (None, Some(v)) => v.len(),
            _ => self.data.len().checked_div(self.width as usize).unwrap_or(0),
        }
    }
    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }
    /// The bytes of a row; `None`: a null, or no such row.
    pub fn get(&self, r: usize) -> Option<&[u8]> {
        if r >= self.len() || self.valid.as_ref().is_some_and(|v| v[r] == 0) {
            return None;
        }
        let (a, e) = match &self.ends {
            Some(ends) => (if r > 0 { ends[r - 1] } else { 0 }, ends[r]),
            None => (r as u64 * self.width, (r as u64 + 1) * self.width),
        };
        self.data.get(a as usize..e as usize)
    }
    pub fn text(&self, r: usize) -> Option<&str> {
        std::str::from_utf8(self.get(r)?).ok()
    }
}

/// Something that gives checked chunks.
trait Chunks {
    fn layout(&self) -> &Layout;
    fn chunk(&self, part: usize, q: u64, take: &mut dyn FnMut(&[u8]) -> Result<()>) -> Result<()>;
}
/// `count` rows from `start` of a stored column.
fn gather<C: Chunks + ?Sized>(src: &C, col: u32, start: u64, count: u64) -> Result<Vec<u8>> {
    let c = &src.layout().cols[col as usize];
    let end = start.checked_add(count).filter(|&e| e <= c.rows).ok_or_else(|| extent("rows outside of the column"))?;
    let size = usize::try_from(count.saturating_mul(c.width)).map_err(|_| extent("too many rows"))?;
    let mut out = Vec::new();
    out.try_reserve_exact(size).map_err(|_| Error::LimitExceeded { limit: "memory", value: size as u64, max: 0 })?;
    let mut k = c.parts.partition_point(|&(i, _)| { let p = &src.layout().parts[i as usize]; p.first + p.rows <= start });
    let mut row = start;
    while row < end {
        let (i, j) = c.parts[k];
        let p = &src.layout().parts[i as usize];
        while row < end && row < p.first + p.rows {
            let q = (row - p.first) >> p.shift;
            let from = p.first + (q << p.shift);
            let rows = p.chunk_rows(q);
            let to = end.min(from + rows);
            src.chunk(i as usize, q, &mut |b| {
                let at = p.chunk_head() + rows * p.before[j as usize] + (row - from) * c.width;
                out.extend_from_slice(slice(b, at, (to - row) * c.width)?);
                Ok(())
            })?;
            row = to;
        }
        k += 1;
    }
    Ok(out)
}
/// Rows of a visible column. `prove`: also check what section 3 asks of these values.
fn read_rows<C: Chunks + ?Sized>(src: &C, v: &Visible, start: u64, count: u64, prove: Option<&Limits>) -> Result<Rows> {
    need!(start <= v.rows && count <= v.rows - start, extent("rows outside of the column"));
    let mut valid = v.valid.map(|c| gather(src, c, start, count)).transpose()?;
    need!(valid.as_ref().map_or(true, |m| m.iter().all(|&x| x <= 1)), hygiene(v, "a validity byte is not 0 or 1"));
    for &c in &v.outer {                                               // a field is null where the struct around it is
        let m = gather(src, c, start, count)?;
        need!(m.iter().all(|&x| x <= 1), hygiene(v, "a validity byte is not 0 or 1"));
        match &mut valid {
            Some(x) => x.iter_mut().zip(&m).for_each(|(x, y)| *x &= y),
            None => valid = Some(m),
        }
    }
    if v.ty.has_fields() {
        let all = match valid {
            Some(m) => m,
            None => vec![1; usize::try_from(count).map_err(|_| extent("too many rows"))?],
        };
        if let (Type::Fraction(_), Some(_), [neg, num, den]) = (v.ty, prove, &v.fields[..]) {
            let part = |x: &Visible| gather(src, x.id, start, count);
            fractions(v, &part(neg)?, &part(num)?, &part(den)?, den.width as usize, |r| all[r] == 0)?;
        }
        return Ok(Rows { data: Vec::new(), ends: None, valid: Some(all), width: 0 });
    }
    let out = if let (Some(e), Some(b)) = (v.ends, v.bytes) {
        let before = u64::from(start > 0);
        let raw = gather(src, e, start - before, count + before)?;
        let mut ends: Vec<u64> = raw.chunks_exact(8).map(|x| u64::from_le_bytes([x[0], x[1], x[2], x[3], x[4], x[5], x[6], x[7]])).collect();
        let base = if before == 1 { ends.remove(0) } else { 0 };
        let last = ends.last().copied().unwrap_or(base);
        let total = src.layout().cols[b as usize].rows;
        need!(base <= last && last <= total && ends.first().map_or(true, |&e| base <= e) && ends.windows(2).all(|w| w[0] <= w[1]), hygiene(v, "ends that fall"));
        need!(start + count < v.rows || last == total, hygiene(v, "the last end is not the number of bytes"));
        ends.iter_mut().for_each(|x| *x -= base);
        Rows { data: gather(src, b, base, last - base)?, ends: Some(ends), valid, width: 0 }
    } else {
        Rows { data: gather(src, v.id, start, count)?, ends: None, valid, width: v.width }
    };
    if let Some(l) = prove {
        let mut prev = 0;
        for r in 0..count as usize {
            let null = match &out.valid {
                Some(m) => {
                    need!(m[r] <= 1, hygiene(v, "a validity byte is not 0 or 1"));
                    m[r] == 0
                }
                None => false,
            };
            let one = match &out.ends {
                Some(e) => {
                    let one = slice(&out.data, prev, e[r] - prev)?;
                    prev = e[r];
                    need!(!null || one.is_empty(), hygiene(v, "a value under a null"));
                    Limits::check("a row", one.len() as u64, l.max_row_bytes)?;
                    need!(v.ty != Type::Text || std::str::from_utf8(one).is_ok(), hygiene(v, "text that is not UTF-8"));
                    continue;
                }
                None => slice(&out.data, r as u64 * v.width, v.width)?,
            };
            need!(!null || is_zero(one), hygiene(v, "a value under a null"));
        }
        if out.ends.is_none() {
            fixed_values(v, &out.data, l)?;
        }
    }
    Ok(out)
}
fn hygiene(v: &Visible, what: &str) -> Error {
    Error::DataHygiene { detail: format!("3: column '{}': {what}", printable(&v.name.chars().take(100).collect::<String>())) }
}
/// In lowest terms, 0 as 0/1, and never 0 below the line. A null has zeros.
fn fractions(v: &Visible, neg: &[u8], num: &[u8], den: &[u8], w: usize, null: impl Fn(usize) -> bool) -> Result<()> {
    let one = |x: &[u8]| x.iter().rev().fold(0u64, |s, &y| s << 8 | u64::from(y));
    for (r, ((&s, a), b)) in neg.iter().zip(num.chunks_exact(w)).zip(den.chunks_exact(w)).enumerate() {
        let (a, b) = (one(a), one(b));
        if null(r) {
            need!(s == 0 && a == 0 && b == 0, hygiene(v, "a value under a null"));
            continue;
        }
        let (mut x, mut y) = (a, b);
        while y > 0 {
            (x, y) = (y, x % y);
        }
        need!(b > 0 && x == 1 && (a > 0 || s == 0), hygiene(v, "a fraction that is not in lowest terms"));
    }
    Ok(())
}
/// Bools, characters, places of an enum and, on request, floats. -> the number of times that are nulls
fn fixed_values(v: &Visible, b: &[u8], l: &Limits) -> Result<u64> {
    let mut nulls = 0;
    match v.ty {
        Type::Bool => need!(b.iter().all(|&x| x <= 1), hygiene(v, "a bool that is not 0 or 1")),
        Type::Char(1) => need!(b.is_ascii(), hygiene(v, "not a character")),
        Type::Char(w) => {
            let good = |x: &[u8]| char::from_u32(x.iter().rev().fold(0, |s, &y| s << 8 | u32::from(y))).is_some();
            need!(b.chunks_exact(w.into()).all(good), hygiene(v, "not a character"));
        }
        Type::Enum(w) => need!(b.chunks_exact(w.into()).all(|x| x.iter().rev().fold(0, |s, &y| s << 8 | usize::from(y)) < v.names.len()), hygiene(v, "a place that is not in the list of the enum")),
        Type::Datetime(_) => nulls = b.chunks_exact(8).filter(|x| *x == i64::MIN.to_le_bytes()).count() as u64,
        Type::Float(_) | Type::Array(_, 0x61..=0x63) if l.no_nan => {
            let w = match v.ty { Type::Float(w) => usize::from(w), Type::Array(_, e) => width_of(e).unwrap_or(1) as usize, _ => 1 };
            // the exponent lies in the two highest bytes
            let mask = [0x7C00, 0x7F80, 0x7FF0][w.trailing_zeros() as usize - 1];
            need!(b.chunks_exact(w).all(|x| u16::from_le_bytes([x[w - 2], x[w - 1]]) & mask != mask), hygiene(v, "NaN or an infinity"));
        }
        _ => {}
    }
    Ok(nulls)
}

/// Runs `f(0 .. n)` on up to `most` threads, this one among them; the error with the lowest number is the one that is returned.
pub(crate) fn each<F: Fn(usize) -> Result<()> + Sync>(n: usize, most: usize, f: F) -> Result<()> {
    let threads = if most > 1 { std::thread::available_parallelism().map_or(1, usize::from).min(most).min(n) } else { 1 };
    if threads < 2 {
        return (0..n).try_for_each(f);
    }
    let (next, first) = (AtomicUsize::new(0), Mutex::new(None::<(usize, Error)>));
    let work = || loop {
        let k = next.fetch_add(1, Ordering::Relaxed);
        if k >= n {
            break;
        }
        if let Err(e) = f(k) {
            next.store(n, Ordering::Relaxed);
            let mut m = first.lock().unwrap_or_else(|p| p.into_inner());
            if m.as_ref().map_or(true, |x| k < x.0) {
                *m = Some((k, e));
            }
        }
    };
    std::thread::scope(|s| {
        for _ in 1..threads {                                           // the system may refuse one: then there are fewer
            if std::thread::Builder::new().spawn_scoped(s, work).is_err() {
                break;
            }
        }
        work();                                                        // this thread, too
    });
    first.into_inner().unwrap_or_else(|p| p.into_inner()).map_or(Ok(()), |(_, e)| Err(e))
}

/// What says that the programs are right: the list of hashes, and in version 6 the digest of all data, which is made of theirs and that of the master table.
fn check_programs(l: &Layout, area: &[u8], hashes: Option<&Hashes>, sha: Sha256Fn) -> Result<()> {
    if l.tree() {
        need!(data_digest(area, &l.master_sha, sha) == l.data_sha, Error::DigestMismatch { region: "S5: data" });
    }
    hashes.map_or(Ok(()), |h| h.check_programs(area, sha))
}

// ---- one block

/// `b`: the block up to its first chunk, or more of it. The tables before the chunks: the level tables' own form, the chunk table (it must say what follows from the rows), zeros between them.
fn check_tables(l: &Layout, p: &Part, b: &[u8]) -> Result<()> {
    let odd = |d: &str| bad("chunk table", d);
    let node = 8 + 256 * p.ow;
    for q in 0..p.chunks {
        let (n, j) = (p.table + (q >> 8) * node, q & 255);
        let base = u64_at(b, n)?;
        need!(j > 0 || base == p.chunk_at(q) - p.blobs, odd("a wrong start"));
        need!(base.checked_add(num(b, n + 8 + j * p.ow, p.ow)?) == Some(p.chunk_at(q) + p.chunk_len(q) - p.blobs), extent("2.1: a chunk does not hold its rows"));
    }
    zero(slice(b, p.table_end, p.blobs - p.table_end)?, "S16: a block")?;
    if !p.level_table {
        return Ok(());
    }
    let n = p.cols.len() as u64;
    let odd = |d: &str| bad("level table", d);
    need!(u64::from(b[0]) == n, odd("bad head"));
    zero(&b[1..8], "S16: a level table")?;
    for (k, &c) in p.cols.iter().enumerate() {
        let c = &l.cols[c as usize];
        need!(u32_at(b, 8 + 4 * k as u64)? == p.cols[k] && c.elem != 0x61 && c.shape.is_empty(), odd("a column that has none"));
    }
    let mut at = 8 + up(4 * n, 8)?;
    zero(slice(b, 8 + 4 * n, at - 8 - 4 * n)?, "S16: a level table")?;
    for lv in (1..u32::from(p.levels) - 1).rev() {                      // each level against the one below it
        let (m, below) = (header::nodes(p.chunks, lv), header::nodes(p.chunks, lv - 1));
        let next = at + 16 * m * n;
        for (k, &c) in p.cols.iter().enumerate() {
            let e = l.cols[c as usize].elem;
            for i in 0..below {
                let (a, z) = (at + 16 * (m * k as u64 + (i >> 8)), next + 16 * (below * k as u64 + i));
                let fits = Bound::read(e, b, a)?.le(&Bound::read(e, b, z)?) && Bound::read(e, b, z + 8)?.le(&Bound::read(e, b, a + 8)?);
                need!(fits, odd("it does not hold what is below it"));
            }
        }
        at = next;
    }
    Ok(())
}
#[derive(Clone, Copy)]
enum Bound {
    I(i64),
    U(u64),
    F(f64),
}
impl Bound {
    fn read(elem: u32, b: &[u8], at: u64) -> Result<Bound> {
        let v = u64_at(b, at)?;
        Ok(match elem >> 4 { 4 => Bound::I(v as i64), 6 => Bound::F(f64::from_bits(v)), _ => Bound::U(v) })
    }
    fn value(elem: u32, x: &[u8]) -> Bound {
        let v = x.iter().rev().fold(0u64, |s, &y| s << 8 | u64::from(y));
        let s = 64 - 8 * x.len() as u32;
        match elem {
            0x62 => Bound::F(f32::from_bits(v as u32).into()),
            0x63 => Bound::F(f64::from_bits(v)),
            0x40..=0x43 => Bound::I((v << s) as i64 >> s),
            _ => Bound::U(v),
        }
    }
    fn le(&self, o: &Bound) -> bool {
        match (self, o) {
            (Bound::I(a), Bound::I(b)) => a <= b,
            (Bound::U(a), Bound::U(b)) => a <= b,
            (Bound::F(a), Bound::F(b)) => a <= b,
            _ => false,
        }
    }
    fn is_nan(&self) -> bool {
        matches!(self, Bound::F(x) if x.is_nan())
    }
}
/// Whether each value is NaN or lies in `lo ..= hi`. The type is looked at once, not for each value, and a run of values is judged without a branch in between.
fn inside(elem: u32, width: usize, values: &[u8], lo: Bound, hi: Bound) -> bool {
    fn all<const N: usize>(b: &[u8], good: impl Fn([u8; N]) -> bool) -> bool {
        b.chunks(1024 * N).all(|run| {
            run.chunks_exact(N).fold(true, |ok, x| {
                let mut v = [0; N];
                v.copy_from_slice(x);
                ok & good(v)
            })
        })
    }
    match (elem, width, lo, hi) {
        (0x40, 1, Bound::I(a), Bound::I(z)) => all(values, |x| (a <= i8::from_le_bytes(x).into()) & (i64::from(i8::from_le_bytes(x)) <= z)),
        (0x41, 2, Bound::I(a), Bound::I(z)) => all(values, |x| (a <= i16::from_le_bytes(x).into()) & (i64::from(i16::from_le_bytes(x)) <= z)),
        (0x42, 4, Bound::I(a), Bound::I(z)) => all(values, |x| (a <= i32::from_le_bytes(x).into()) & (i64::from(i32::from_le_bytes(x)) <= z)),
        (0x43, 8, Bound::I(a), Bound::I(z)) => all(values, |x| (a <= i64::from_le_bytes(x)) & (i64::from_le_bytes(x) <= z)),
        (0x62, 4, Bound::F(a), Bound::F(z)) => all(values, |x| {
            let v = f64::from(f32::from_le_bytes(x));
            v.is_nan() | ((a <= v) & (v <= z))
        }),
        (0x63, 8, Bound::F(a), Bound::F(z)) => all(values, |x| {
            let v = f64::from_le_bytes(x);
            v.is_nan() | ((a <= v) & (v <= z))
        }),
        _ => values.chunks_exact(width).map(|x| Bound::value(elem, x)).all(|v| v.is_nan() || (lo.le(&v) && v.le(&hi))),
    }
}
/// One chunk: the lengths are those that follow from the rows, the checksums are right.
fn check_chunk(p: &Part, q: u64, c: &[u8]) -> Result<()> {
    let (n, rows) = (p.cols.len() as u64, p.chunk_rows(q));
    need!(c.len() as u64 == p.chunk_len(q), extent("2.1: a chunk does not hold its rows"));
    let start = crc32(0, slice(c, 4 * n, p.lw * n)?);
    for k in 0..n {
        let (from, to) = (p.before[k as usize], p.before[k as usize + 1]);
        let len = rows * (to - from);
        need!(num(c, 4 * n + p.lw * k, p.lw)? == len, extent("2.1: a chunk does not hold its rows"));
        need!(crc32(start, slice(c, p.chunk_head() + rows * from, len)?) == u32_at(c, 4 * k)?, Error::CrcMismatch { region: "S5: a chunk" });
    }
    Ok(())
}
/// Chunk `q`: lengths, checksums, and values that lie inside of the bounds of the level table. `b`: the block up to its first chunk, or more of it.
fn check_one(l: &Layout, p: &Part, b: &[u8], q: u64, c: &[u8]) -> Result<()> {
    check_chunk(p, q, c)?;
    if !p.level_table {
        return Ok(());
    }
    let leaves = p.blobs.min(8 + up(4 * p.cols.len() as u64, 8)? + (1..u32::from(p.levels) - 1).map(|k| 16 * p.cols.len() as u64 * header::nodes(p.chunks, k)).sum::<u64>());
    let rows = p.chunk_rows(q);
    for (k, &col) in p.cols.iter().enumerate() {
        let col = &l.cols[col as usize];
        let at = leaves + 16 * (p.chunks * k as u64 + q);
        let (lo, hi) = (Bound::read(col.elem, b, at)?, Bound::read(col.elem, b, at + 8)?);
        let values = slice(c, p.chunk_head() + rows * p.before[k], rows * col.width)?;
        need!(inside(col.elem, col.width as usize, values, lo, hi), bad("level table", "a value is outside of it"));
    }
    Ok(())
}
/// What follows the last chunk; `b` starts at byte `from` of the block.
fn check_end(p: &Part, b: &[u8], from: u64) -> Result<()> {
    let end = p.chunk_at(p.chunks);
    zero(slice(b, end - from, p.len - end)?, "S16: a block")
}

// ---- whole files

/// A file that was checked whole. It holds its own bytes, so what was checked is what is read, whatever happens to the file afterwards.
#[derive(Debug)]
pub struct SafeFile<B = Vec<u8>> {
    /// Its first `size` bytes are the image; a signature block may follow.
    bytes: B,
    size: usize,
    layout: Layout,
    columns: Vec<Visible>,
    limits: Limits,
    behind: Behind,
}

impl<B: AsRef<[u8]> + Sync> Chunks for SafeFile<B> {
    fn layout(&self) -> &Layout {
        &self.layout
    }
    fn chunk(&self, part: usize, q: u64, take: &mut dyn FnMut(&[u8]) -> Result<()>) -> Result<()> {
        take(self.stored(part, q)?)
    }
}

/// Reads a regular file, no more than `max` bytes of it.
pub fn load(path: &Path, max: u64) -> Result<Vec<u8>> {
    let regular = |m: &std::fs::Metadata| m.is_file().then_some(m.len()).ok_or_else(|| Error::Io(std::io::Error::new(std::io::ErrorKind::InvalidInput, "not a regular file")));
    regular(&std::fs::metadata(path)?)?;                               // before opening: a pipe would hold us up
    let f = File::open(path)?;
    let len = regular(&f.metadata()?)?;
    Limits::check("the file", len, max)?;
    let mut b = Vec::new();
    b.try_reserve_exact(usize::try_from(len).unwrap_or(usize::MAX)).map_err(|_| Error::LimitExceeded { limit: "memory", value: len, max })?;
    f.take(len).read_to_end(&mut b)?;
    need!(b.len() as u64 == len, Error::Truncated { needed: len, available: b.len() as u64 });
    Ok(b)
}

impl<'a> SafeFile<&'a [u8]> {
    fn check(all: &'a [u8], options: &OpenOptions) -> Result<Self> {
        let l = options.limits;
        options.sane()?;
        Limits::check("the file", all.len() as u64, l.max_file_bytes)?;
        let end = repair::whole(all.len() as u64, &mut repair::from(all))?;
        let bare = slice(all, 0, end)?;
        #[cfg(feature = "aead")]
        let (whole, seal) = {
            let mut read = repair::from(bare);
            match options.sealed(bare.len() as u64, &mut read)? {
                None => (bare, None),
                Some(b) => {
                    let p = b.open(&options.asked(), options.seal_set.as_deref(), &mut read)?;
                    need!(!b.hides(), unsupported("its structure is hidden: it has to be opened with memory of its own"));
                    let image = slice(bare, 0, p.last)?;
                    p.fits(image)?;
                    each(p.pieces.len(), 8, |k| {
                        let at = k as u64 * seal::PIECE;
                        let one = slice(image, at, seal::PIECE.min(p.last - at))?;
                        need!(piece_hash(k, one) == p.pieces[k], Error::BadSeal { detail: format!("something between byte {at} and byte {} was changed since it was sealed", at + one.len() as u64) });
                        Ok(())
                    })?;
                    (slice(bare, 0, b.content)?, Some(p.seal))
                }
            }
        };
        #[cfg(not(feature = "aead"))]
        let whole = {
            need!(!bare.ends_with(SEAL_TAIL), unsupported("sealed: this build cannot check it"));
            bare
        };
        for (tail, what) in [(CONTAINER_TAIL, BOX), (FEC_TAIL, "S1: an error correction block behind another one"), (SEAL_TAIL, "a seal behind a seal")] {
            need!(!whole.ends_with(tail), unsupported(what));
        }
        let mut signed = None;
        if let Some(text) = &options.signature {
            signed = Some(sign::check_detached(text, all, &options.keys, options.sha256.unwrap_or(hash))?);
        }
        let (image, block) = whole.split_at(sign::split(whole)?.unwrap_or(whole.len()));
        if !block.is_empty() {
            let hlen = Footer::parse(slice(image, (image.len() as u64).saturating_sub(FOOTER_LEN), FOOTER_LEN)?, image.len() as u64, &l)?.hlen;
            let s = sign::check_block(block, slice(image, 0, hlen)?, &image[image.len() - 72..], image.len() as u64, &options.keys)?;
            signed = signed.or(s);
        }
        need!(options.keys.is_empty() || signed.is_some(), Error::BadSignature { detail: "the file is not signed by a key that is trusted".into() });
        let behind = Behind {
            signed,
            #[cfg(feature = "aead")]
            seal,
        };
        Self::judge(all, image, options, behind, false)
    }
    /// One image out of a file with many. `change`: one of a change, else one with rows of a table.
    pub(crate) fn segment(image: &'a [u8], options: &OpenOptions, change: bool) -> Result<Self> {
        Self::judge(image, image, options, Behind::default(), change)
    }
    fn judge(all: &'a [u8], image: &'a [u8], options: &OpenOptions, behind: Behind, change: bool) -> Result<Self> {
        let (l, size) = (options.limits, image.len() as u64);
        let footer = slice(image, size.saturating_sub(FOOTER_LEN), FOOTER_LEN)?;
        let ft = Footer::parse(footer, size, &l)?;
        let head = slice(image, 0, ft.dstart)?;
        let sha = options.sha256.unwrap_or(hash);
        let most = match size { 0..=0x7FFF => 1, 0x8000..=0xF_FFFF => 2, _ => 8 };       // a thread costs as much as hashing some 10 KB
        let data = slice(image, ft.dstart, (size - FOOTER_LEN).saturating_sub(ft.dstart))?;
        if ft.version > 5 {
            return Self::check_parts(all, image, head, &ft, options, behind, most, change);
        }
        // version 5: the digest of all data is the longest job and cannot be divided, so it starts first, beside the look at the header
        std::thread::scope(|s| {
            let digest = (most > 1).then(|| std::thread::Builder::new().spawn_scoped(s, move || sha(None, data)).ok()).flatten();
            let out = Self::check_parts(all, image, head, &ft, options, behind, if most > 2 { most - 1 } else { 1 }, change)?;
            let digest = match digest {
                Some(t) => t.join().map_err(|_| bad("data", "its digest could not be computed"))?,
                None => sha(None, data),
            };
            need!(digest == out.layout.data_sha, Error::DigestMismatch { region: "S5: data" });
            Ok(out)
        })
    }
    /// All but the signature and, in version 5, the digest of the data.
    #[allow(clippy::too_many_arguments)]
    fn check_parts(all: &'a [u8], image: &'a [u8], head: &[u8], ft: &Footer, options: &OpenOptions, behind: Behind, most: usize, change: bool) -> Result<Self> {
        let (l, size) = (options.limits, image.len() as u64);
        let footer = slice(image, size - FOOTER_LEN, FOOTER_LEN)?;
        let sha = options.sha256.unwrap_or(hash);
        let mut layout = header::parse(head, slice(image, ft.master, ft.master_len)?, footer, ft, size, &l, sha)?;
        let area = slice(image, layout.area, layout.area_len)?;
        let columns = profile::check(&mut layout, area, &l)?;
        let records = integrity::record(&layout)?;
        need!(records.change.is_some() == change, unsupported("S8: an image of a change, or one that is none, in the place of the other"));
        let hashes = records.hashes.map(|r| Hashes::parse(r, &layout, sha)).transpose()?;
        check_programs(&layout, area, hashes.as_ref(), sha)?;
        let out = SafeFile { size: size as usize, bytes: all, layout, columns, limits: l, behind };
        let image = out.image();
        // Everything side by side, the long jobs (one digest is one job) first: nothing leaves this function before all of it is right.
        enum Job {
            Digest(usize),
            Record(usize),
            Leaves(usize, u64, u64),
            Tables(usize),
            Chunks(usize, u64, u64),
            Values(usize),
        }
        const PIECE: u64 = 4 << 20;                                      // bytes of chunks in one job, about
        let parts = &out.layout.parts;
        let mut jobs: Vec<Job> = Vec::new();
        if out.layout.tree() {
            for (i, p) in parts.iter().enumerate() {
                let (n, step) = (p.leaves(p.group), (PIECE / p.chunk_len(0).max(1).saturating_mul(1 << p.group)).max(1));
                jobs.extend((0..n).step_by(step as usize).map(|k| Job::Leaves(i, k, (k + step).min(n))));
            }
        } else {
            jobs.extend((0..parts.len()).map(Job::Digest));
            if hashes.is_some() {
                jobs.extend((0..parts.len()).map(Job::Record));
            }
        }
        let leaves: Vec<OnceLock<Vec<Hash>>> = jobs.iter().map(|_| OnceLock::new()).collect();
        jobs.extend((0..out.columns.len()).map(Job::Values));
        for (i, p) in parts.iter().enumerate() {
            jobs.push(Job::Tables(i));
            let step = if p.chunks == 0 { 1 } else { (PIECE / p.chunk_len(0).max(1)).max(1) };
            let mut q = 0;
            while q < p.chunks {
                let to = q.saturating_add(step).min(p.chunks);
                jobs.push(Job::Chunks(i, q, to));
                q = to;
            }
        }
        let block = |i: usize| slice(image, parts[i].off, parts[i].len);
        each(jobs.len(), most, |k| match jobs[k] {
            Job::Digest(i) => {
                need!(sha(None, block(i)?) == parts[i].sha, Error::DigestMismatch { region: "S5: a partition" });
                Ok(())
            }
            Job::Record(i) => hashes.as_ref().map_or(Ok(()), |h| h.check_block(i, &parts[i], block(i)?, sha)),
            Job::Leaves(i, from, to) => {
                let (p, b) = (&parts[i], block(i)?);
                let leaf = |n| { let (a, e) = p.leaf(n, p.group); slice(b, a, e - a).map(|x| sha(LEAF, x)) };
                leaves[k].set((from..to).map(leaf).collect::<Result<_>>()?).map_err(|_| bad("data", "a digest was made twice"))
            }
            Job::Tables(i) => {
                check_tables(&out.layout, &parts[i], block(i)?)?;
                check_end(&parts[i], block(i)?, 0)
            }
            Job::Chunks(i, from, to) => (from..to).try_for_each(|q| {
                let (p, b) = (&parts[i], block(i)?);
                check_one(&out.layout, p, b, q, slice(b, p.chunk_at(q), p.chunk_len(q))?)
            }),
            Job::Values(k) => out.check_values(&out.columns[k]),
        })?;
        // the leaves are those of a partition, in the order of the jobs; with vcol.hashes this also compares every one of them with the list, whose digest is the same
        let mut found: Vec<Vec<Hash>> = vec![Vec::new(); if out.layout.tree() { parts.len() } else { 0 }];
        for (job, l) in jobs.iter().zip(&leaves) {
            if let (Job::Leaves(i, ..), Some(l)) = (job, l.get()) {
                found[*i].extend(l);
            }
        }
        for (p, l) in parts.iter().zip(&found) {
            need!(l.len() as u64 == p.leaves(p.group) && partition_digest(l, sha) == p.sha, Error::DigestMismatch { region: "S5: a partition" });
        }
        Ok(out)
    }
}
impl SafeFile {
    pub fn open(path: impl AsRef<Path>, options: &OpenOptions) -> Result<Self> {
        Self::open_owned(load(path.as_ref(), options.limits.max_file_bytes)?, options)
    }
    /// The same as `open_buf`, and also for files whose structure is hidden: what is held then is the readable form.
    pub fn open_owned(bytes: Vec<u8>, options: &OpenOptions) -> Result<Self> {
        #[cfg(feature = "aead")]
        {
            options.sane()?;
            Limits::check("the file", bytes.len() as u64, options.limits.max_file_bytes)?;
            if let Some((plain, seal)) = reveal(&bytes, options)? {
                let signed = options.signature.as_ref().map(|t| sign::check_detached(t, &bytes, &options.keys, options.sha256.unwrap_or(hash))).transpose()?;
                let inner = OpenOptions { limits: options.limits, keys: if signed.is_some() { Vec::new() } else { options.keys.clone() }, sha256: options.sha256, ..Default::default() };
                let mut f = Self::open_buf(plain, &inner)?;
                f.behind.signed = signed.or(f.behind.signed);
                f.behind.seal = Some(seal);
                return Ok(f);
            }
        }
        Self::open_buf(bytes, options)
    }
    /// Opens a file that must be signed by one of `keys`, with the signature inside of it or the one in `signature`.
    pub fn open_verified(path: impl AsRef<Path>, keys: &[PublicKey], signature: Option<&Path>) -> Result<Self> {
        need!(!keys.is_empty(), Error::BadSignature { detail: "no key is trusted".into() });
        let signature = signature.map(|p| load(p, sign::MAX_DETACHED)).transpose()?;
        Self::open(path, &OpenOptions { keys: keys.to_vec(), signature, ..Default::default() })
    }
    /// The checked bytes themselves, without a signature block, a seal and repair bytes.
    pub fn into_bytes(mut self) -> Vec<u8> {
        self.bytes.truncate(self.size);
        prefix::resize(&mut self.bytes, self.size as u64);
        self.bytes
    }
}
impl<B: AsRef<[u8]> + Sync> SafeFile<B> {
    /// Checks everything there is to check; an error means that nothing about the file is known to be true.
    pub fn open_buf(bytes: B, options: &OpenOptions) -> Result<Self> {
        let SafeFile { size, layout, columns, limits, behind, .. } = SafeFile::<&[u8]>::check(bytes.as_ref(), options)?;
        Ok(SafeFile { bytes, size, layout, columns, limits, behind })
    }

    /// Length of the image: the file without a signature block behind it.
    pub fn size(&self) -> u64 {
        self.size as u64
    }
    fn image(&self) -> &[u8] {
        &self.bytes.as_ref()[..self.size]
    }
    /// The record of an image of a change.
    pub(crate) fn change(&self) -> Result<Option<&[u8]>> {
        Ok(integrity::record(&self.layout)?.change)
    }
    pub fn rows(&self) -> u64 {
        self.layout.rows
    }
    pub fn columns(&self) -> &[Visible] {
        &self.columns
    }
    pub fn column(&self, name: &str) -> Option<&Visible> {
        self.columns.iter().find(|c| c.name == name)
    }
    /// Who signed it; `None` unless keys were given to the open call.
    pub fn signed(&self) -> Option<&Signed> {
        self.behind.signed.as_ref()
    }
    /// The seal, if the file has one. Look at `proven_by`: without keys nobody has proven it.
    #[cfg(feature = "aead")]
    pub fn seal(&self) -> Option<&Seal> {
        self.behind.seal.as_ref()
    }
    pub fn read(&self, c: &Visible, start: u64, count: u64) -> Result<Rows> {
        read_rows(self, c, start, count, None)
    }
    pub fn read_all(&self, name: &str) -> Result<Rows> {
        let c = self.column(name).ok_or_else(|| extent(format!("no column '{name}'")))?;
        self.read(c, 0, c.rows)
    }
    /// SHA-256 over the rows of all stored columns, hidden ones too: the same for every reader that reads the same.
    pub fn digest(&self) -> Result<[u8; 32]> {
        use sha2::Digest;
        let mut h = sha2::Sha256::new();
        for (i, c) in self.layout.cols.iter().enumerate().filter(|(_, c)| c.width > 0) {
            let mut row = 0;
            while row < c.rows {
                let (b, n) = self.run(i as u32, row)?;
                h.update(b);
                row += n;
            }
        }
        Ok(h.finalize().into())
    }

    fn stored(&self, part: usize, q: u64) -> Result<&[u8]> {
        let p = &self.layout.parts[part];
        slice(self.image(), p.off + p.chunk_at(q), p.chunk_len(q))
    }
    /// The rows of a stored column from `row` to the end of its chunk, and how many they are.
    fn run(&self, col: u32, row: u64) -> Result<(&[u8], u64)> {
        let c = &self.layout.cols[col as usize];
        let k = c.parts.partition_point(|&(i, _)| { let p = &self.layout.parts[i as usize]; p.first + p.rows <= row });
        let &(i, j) = c.parts.get(k).ok_or_else(|| extent("rows outside of the column"))?;
        let p = &self.layout.parts[i as usize];
        let q = (row - p.first) >> p.shift;
        let (rows, skip) = (p.chunk_rows(q), row - p.first - (q << p.shift));
        let b = slice(self.stored(i as usize, q)?, p.chunk_head() + rows * p.before[j as usize] + skip * c.width, (rows - skip) * c.width)?;
        Ok((b, rows - skip))
    }
    /// What section 3 asks of the values of one column, without a copy.
    fn check_values(&self, v: &Visible) -> Result<()> {
        v.fields.iter().try_for_each(|f| self.check_values(f))?;
        let (main, w) = (v.ends.unwrap_or(v.id), if v.ends.is_some() { 8 } else { v.width });
        let own = !v.ty.has_fields();                                    // else there are only its nulls, and its fields were looked at
        let (mut row, mut nulls, mut prev) = (0, 0, 0u64);
        while row < v.rows {
            let (x, mut n) = if own { self.run(main, row)? } else { (&[][..], v.rows - row) };
            let mut masks = Vec::with_capacity(v.outer.len());           // those around it
            for &m in &v.outer {
                let (b, k) = self.run(m, row)?;
                n = n.min(k);
                masks.push(b);
            }
            let mine = v.valid.map(|m| self.run(m, row)).transpose()?;
            n = mine.map_or(n, |(_, k)| n.min(k));
            let x = &x[..if own { (n * w) as usize } else { 0 }];
            let out = |k: usize| masks.iter().any(|m| m[k] == 0);
            let mask = mine.map(|(b, _)| &b[..n as usize]);
            if let Some(b) = mask {
                need!(b.iter().all(|&y| y <= 1), hygiene(v, "a validity byte is not 0 or 1"));
                need!(masks.is_empty() || b.iter().enumerate().all(|(k, &y)| y == 0 || !out(k)), hygiene(v, "a value under a null"));
                nulls += b.iter().filter(|&&y| y == 0).count() as u64;
            }
            let null = |k: usize| mask.is_some_and(|m| m[k] == 0) || out(k);
            if let (Type::Fraction(_), [neg, num, den]) = (v.ty, &v.fields[..]) {
                let parts = [self.run(neg.id, row)?, self.run(num.id, row)?, self.run(den.id, row)?];
                n = parts.iter().fold(n, |n, p| n.min(p.1));
                let w = den.width as usize;
                fractions(v, &parts[0].0[..n as usize], &parts[1].0[..n as usize * w], &parts[2].0[..n as usize * w], w, null)?;
                row += n;
                nulls -= mask.map_or(0, |b| b[n as usize..].iter().filter(|&&y| y == 0).count() as u64);      // they come again
                continue;
            }
            if !own {
                row += n;
                continue;
            }
            if v.ends.is_some() {
                for (k, e) in x.chunks_exact(8).enumerate() {
                    let e = u64_at(e, 0)?;
                    need!(e >= prev, hygiene(v, "ends that fall"));
                    need!(e == prev || !null(k), hygiene(v, "a value under a null"));
                    Limits::check("a row", e - prev, self.limits.max_row_bytes)?;
                    prev = e;
                }
            } else {
                need!((mask.is_none() && masks.is_empty()) || x.chunks_exact(w as usize).enumerate().all(|(k, y)| !null(k) || is_zero(y)), hygiene(v, "a value under a null"));
                nulls += fixed_values(v, x, &self.limits)?;
            }
            row += n;
        }
        need!(nulls == v.nulls, hygiene(v, "another number of nulls than its description says"));
        let (Some(e), Some(b)) = (v.ends, v.bytes) else { return Ok(()) };
        let total = self.layout.cols[b as usize].rows;
        need!(prev == total, hygiene(v, "the last end is not the number of bytes"));
        if v.ty == Type::Text { self.check_text(v, e, b, total) } else { Ok(()) }
    }
    /// The text is UTF-8 as a whole, and no row starts inside of a character.
    fn check_text(&self, v: &Visible, ends: u32, bytes: u32, total: u64) -> Result<()> {
        let no = || hygiene(v, "text that is not UTF-8");
        let mut keep: Vec<u8> = Vec::with_capacity(4);                   // a character that goes on in the next chunk
        let (mut at, mut row) = (0, 0);
        let mut left: &[u8] = &[];
        while at < total {
            let (p, n) = self.run(bytes, at)?;
            let mut rest = p;
            while !keep.is_empty() && !rest.is_empty() {
                keep.push(rest[0]);
                rest = &rest[1..];
                match std::str::from_utf8(&keep) {
                    Ok(_) => keep.clear(),
                    Err(e) => need!(e.error_len().is_none(), no()),
                }
            }
            if let Err(e) = std::str::from_utf8(rest) {
                need!(e.error_len().is_none(), no());
                keep.extend_from_slice(&rest[e.valid_up_to()..]);
            }
            loop {
                if left.is_empty() {
                    if row == v.rows {
                        break;
                    }
                    let (x, k) = self.run(ends, row)?;
                    left = x;
                    row += k;
                }
                let z = u64_at(left, 0)?;
                if z >= at + n {
                    break;
                }
                need!(p[(z - at) as usize] & 0xC0 != 0x80, no());
                left = &left[8..];
            }
            at += n;
        }
        need!(keep.is_empty(), no());
        Ok(())
    }
}

// ---- files in parts

/// What a stored column is for the one that it belongs to.
#[derive(Debug, Clone, Copy)]
enum Use {
    Values(usize),
    Valid,
    /// Of this column, whose bytes are so many.
    Ends(usize, u64),
    Bytes(bool),
}
/// A piece of a block whose hash was right: 0 what comes before the chunks, `1 + g` a group of chunks.
struct Piece {
    used: u64,
    bytes: Vec<u8>,
}
/// A file as it is, or read through its seal.
enum Through<R> {
    Plain(Bare<R>),
    #[cfg(feature = "aead")]
    Sealed(Box<Checked<R>>),
}
impl<R: Read + Seek> Read for Through<R> {
    fn read(&mut self, out: &mut [u8]) -> std::io::Result<usize> {
        match self {
            Through::Plain(r) => r.read(out),
            #[cfg(feature = "aead")]
            Through::Sealed(r) => r.read(out),
        }
    }
}
impl<R: Read + Seek> Seek for Through<R> {
    fn seek(&mut self, to: SeekFrom) -> std::io::Result<u64> {
        match self {
            Through::Plain(r) => r.seek(to),
            #[cfg(feature = "aead")]
            Through::Sealed(r) => r.seek(to),
        }
    }
}
struct Source<R> {
    from: Through<R>,
    clock: u64,
    /// By partition and piece, and the bytes of all.
    held: HashMap<(usize, u64), Piece>,
    bytes: u64,
    /// The pieces by the time of their last use.
    order: BTreeMap<u64, (usize, u64)>,
}
/// How many bytes of pieces are kept, with what each costs beside them; the newest is always kept.
const PIECE_COST: u64 = 256;
const HELD_BYTES: u64 = 64 << 20;

/// A file with `vcol.hashes`: its description is checked when it is opened, its values group by group, when they are read from the file.
pub struct PartsFile<R> {
    from: Mutex<Source<R>>,
    size: u64,
    /// Bytes `0 .. dstart`, and those from the programs to the end of the image.
    front: Vec<u8>,
    back: Vec<u8>,
    layout: Layout,
    uses: Vec<Use>,
    columns: Vec<Visible>,
    /// The columns and all their fields, for `uses`.
    flat: Vec<Visible>,
    hashes: Hashes,
    limits: Limits,
    sha: Sha256Fn,
    behind: Behind,
}

pub(crate) fn pread<R: Read + Seek>(r: &mut R, off: u64, len: u64) -> Result<Vec<u8>> {
    r.seek(SeekFrom::Start(off))?;
    let mut b = Vec::new();
    b.try_reserve_exact(usize::try_from(len).unwrap_or(usize::MAX)).map_err(|_| Error::LimitExceeded { limit: "memory", value: len, max: 0 })?;
    r.take(len).read_to_end(&mut b)?;
    need!(b.len() as u64 == len, Error::Truncated { needed: len, available: b.len() as u64 });
    Ok(b)
}

impl PartsFile<File> {
    pub fn open(path: impl AsRef<Path>, options: &OpenOptions) -> Result<Self> {
        need!(std::fs::metadata(path.as_ref())?.is_file(), Error::Io(std::io::Error::new(std::io::ErrorKind::InvalidInput, "not a regular file")));
        Self::open_from(File::open(path)?, options)
    }
}
impl<R: Read + Seek> PartsFile<R> {
    pub fn open_from(mut r: R, options: &OpenOptions) -> Result<Self> {
        let l = options.limits;
        options.sane()?;
        need!(options.signature.is_none(), Error::BadSignature { detail: "a detached signature is over the whole file: open it whole".into() });
        let all = r.seek(SeekFrom::End(0))?;
        let mut size = repair::whole(all, &mut |off, len| pread(&mut r, off, len))?;
        let mut block = None;
        #[cfg(feature = "aead")]
        let (mut r, seal): (Through<R>, Option<Proven>) = {
            let mut read = |off: u64, len: u64| pread(&mut r, off, len);
            match options.sealed(size, &mut read)? {
                None => (Through::Plain(Bare::new(r, size)?), None),
                Some(b) => {
                    let mut p = b.open(&options.asked(), options.seal_set.as_deref(), &mut read)?;
                    size = p.last;
                    if !p.signature.is_empty() {
                        block = Some(std::mem::take(&mut p.signature));
                    }
                    (Through::Sealed(Box::new(Checked::new(r, &b, &mut p, options)?)), Some(p))
                }
            }
        };
        #[cfg(feature = "aead")]
        let proven = seal.as_ref().is_some_and(|p| !p.seal.proven_by.is_empty());
        #[cfg(not(feature = "aead"))]
        let (mut r, proven) = (Through::Plain(Bare::new(r, size)?), false);
        let tail = pread(&mut r, size.saturating_sub(24), size.min(24))?;
        need!(!tail.ends_with(SEAL_TAIL), unsupported(if cfg!(feature = "aead") { "a seal behind a seal" } else { "sealed: this build cannot check it" }));
        for (t, what) in [(CONTAINER_TAIL, BOX), (FEC_TAIL, "S1: an error correction block behind another one")] {
            need!(!tail.ends_with(t), unsupported(what));
        }
        if tail.ends_with(sign::BLOCK_TAIL) {
            need!(block.is_none(), unsupported("a signature behind a signature"));
            let len = sign::block_len(&tail, size)?;
            size -= len;
            block = Some(pread(&mut r, size, len)?);
        }
        let footer = pread(&mut r, size.saturating_sub(FOOTER_LEN), FOOTER_LEN)?;
        let ft = Footer::parse(&footer, size, &l)?;
        let head = pread(&mut r, 0, ft.dstart)?;
        let signed = match &block {
            Some(b) => sign::check_block(b, slice(&head, 0, ft.hlen)?, &footer, size, &options.keys)?,
            None => None,
        };
        need!(options.keys.is_empty() || signed.is_some(), Error::BadSignature { detail: "the file is not signed by a key that is trusted".into() });
        #[cfg(feature = "aead")]
        if let Some(p) = &seal {
            p.fits(&head)?;
        }
        let behind = Behind {
            signed,
            #[cfg(feature = "aead")]
            seal: seal.map(|p| p.seal),
        };
        let sha = options.sha256.unwrap_or(hash);
        let master = pread(&mut r, ft.master, ft.master_len)?;
        let mut layout = header::parse(&head, &master, &footer, &ft, size, &l, sha)?;
        let area = pread(&mut r, layout.area, layout.area_len)?;
        let columns = profile::check(&mut layout, &area, &l)?;
        let records = integrity::record(&layout)?;
        need!(records.change.is_none(), unsupported("S8: an image of a change without its table"));
        let hashes = match records.hashes {
            Some(r) => Hashes::parse(r, &layout, sha)?,
            None => {
                need!(proven, unsupported("it has no vcol.hashes: open it whole"));
                Hashes::of_seal(&layout)
            }
        };
        check_programs(&layout, &area, Some(&hashes), sha)?;
        let mut uses = vec![Use::Bytes(false); layout.cols.len()];
        let mut every = Vec::new();
        columns.iter().for_each(|c| c.all(&mut every));
        let flat: Vec<Visible> = every.into_iter().map(|v| Visible { fields: Vec::new(), outer: Vec::new(), name: v.name.clone(), shape: v.shape.clone(), names: v.names.clone(), called: String::new(), ..*v }).collect();
        for (i, v) in flat.iter().enumerate() {
            uses[v.id as usize] = Use::Values(i);
            if let Some(c) = v.valid {
                uses[c as usize] = Use::Valid;
            }
            if let (Some(e), Some(b)) = (v.ends, v.bytes) {
                uses[e as usize] = Use::Ends(i, layout.cols[b as usize].rows);
                uses[b as usize] = Use::Bytes(v.ty == Type::Text);
            }
        }
        let mut back = area;
        back.extend(master);
        back.extend(footer);
        need!(layout.area + back.len() as u64 == size, extent("the end of the image"));
        let from = Mutex::new(Source { from: r, clock: 0, held: HashMap::new(), bytes: 0, order: BTreeMap::new() });
        Ok(PartsFile { from, size, front: head, back, layout, uses, columns, flat, hashes, limits: l, sha, behind })
    }
    pub fn rows(&self) -> u64 {
        self.layout.rows
    }
    pub fn columns(&self) -> &[Visible] {
        &self.columns
    }
    pub fn column(&self, name: &str) -> Option<&Visible> {
        self.columns.iter().find(|c| c.name == name)
    }
    pub fn signed(&self) -> Option<&Signed> {
        self.behind.signed.as_ref()
    }
    /// The seal, if the file has one. Look at `proven_by`: without keys nobody has proven it.
    #[cfg(feature = "aead")]
    pub fn seal(&self) -> Option<&Seal> {
        self.behind.seal.as_ref()
    }
    pub fn read(&self, c: &Visible, start: u64, count: u64) -> Result<Rows> {
        read_rows(self, c, start, count, Some(&self.limits))
    }
    /// Length of the image: the file without a signature block behind it.
    pub fn size(&self) -> u64 {
        self.size
    }
    /// Bytes of the image as they are stored, for a reader of another kind. Each of them was checked: the description when the file was opened, a block
    /// piece by piece: its hash, the lengths and checksums of its chunks, and the values as far as they can be judged without other pieces.
    pub fn read_image(&self, mut off: u64, mut out: &mut [u8]) -> Result<()> {
        need!(off.checked_add(out.len() as u64).is_some_and(|e| e <= self.size), extent("outside of the image"));
        let parts = &self.layout.parts;
        while !out.is_empty() {
            let mut n = 0;
            let mut put = |b: &[u8]| {
                n = b.len().min(out.len());
                out[..n].copy_from_slice(&b[..n]);
                Ok(())
            };
            if let Some(b) = usize::try_from(off).ok().and_then(|a| self.front.get(a..)).filter(|b| !b.is_empty()) {
                put(b)?;
            } else if off >= self.layout.area {
                put(slice(&self.back, off - self.layout.area, self.size - off)?)?;
            } else {
                let i = parts.partition_point(|p| p.off + p.len <= off);
                let p = parts.get(i).filter(|p| p.off <= off).ok_or_else(|| extent("between two blocks"))?;
                let at = off - p.off;
                let k = if at < p.blobs { 0 } else { 1 + (((at - p.blobs) / p.chunk_len(0).max(1)).min(p.chunks.saturating_sub(1)) >> self.hashes.shift(i)) };
                self.piece(i, k, &mut |b, a| put(slice(b, at - a, b.len() as u64 - (at - a))?))?;
            }
            need!(n > 0, extent("bytes that belong to nothing"));
            off += n as u64;
            out = &mut out[n..];
        }
        Ok(())
    }
    /// Hands over a checked piece and where it starts in its block.
    fn piece(&self, part: usize, k: u64, take: &mut dyn FnMut(&[u8], u64) -> Result<()>) -> Result<()> {
        let mut m = self.from.lock().unwrap_or_else(|x| x.into_inner());
        if k > 0 && self.layout.parts[part].level_table {
            self.bring(&mut m, part, 0)?;
        }
        self.bring(&mut m, part, k)?;
        take(m.held.get(&(part, k)).map_or(&[], |h| &h.bytes), self.span(part, k).0)
    }
    fn span(&self, part: usize, k: u64) -> (u64, u64) {
        self.layout.parts[part].leaf(k, self.hashes.shift(part))
    }
    fn bring(&self, m: &mut Source<R>, part: usize, k: u64) -> Result<()> {
        m.clock += 1;
        let clock = m.clock;
        if let Some(h) = m.held.get_mut(&(part, k)) {
            m.order.remove(&h.used);
            h.used = clock;
            m.order.insert(clock, (part, k));
            return Ok(());
        }
        let p = &self.layout.parts[part];
        let (a, e) = self.span(part, k);
        Limits::check("a group of chunks", e - a, self.limits.max_group_bytes)?;
        while m.bytes + (e - a) > HELD_BYTES {
            // the tables of the same block are needed below; they were used last, so at most one is passed over
            let Some((&used, &old)) = m.order.iter().find(|(_, &at)| at != (part, 0)) else { break };
            m.order.remove(&used);
            m.bytes -= m.held.remove(&old).map_or(0, |h| h.bytes.len() as u64 + PIECE_COST);
        }
        let b = pread(&mut m.from, p.off + a, e - a)?;
        self.hashes.check(part, k, &b, self.sha)?;
        if k == 0 {
            check_tables(&self.layout, p, &b)?;
        } else {
            let tables = m.held.get(&(part, 0)).map_or(&[][..], |h| &h.bytes);
            let s = self.hashes.shift(part);
            let to = (k << s).min(p.chunks);
            for q in (k - 1) << s..to {
                let c = slice(&b, p.chunk_at(q) - a, p.chunk_len(q))?;
                check_one(&self.layout, p, tables, q, c)?;
                self.check_stored(p, q, c)?;
            }
            if to == p.chunks {
                check_end(p, &b, a)?;
            }
        }
        m.bytes += b.len() as u64 + PIECE_COST;
        let used = m.clock;
        m.order.insert(used, (part, k));
        m.held.insert((part, k), Piece { used, bytes: b });
        Ok(())
    }
    /// The values of one chunk, as far as they say something alone.
    fn check_stored(&self, p: &Part, q: u64, c: &[u8]) -> Result<()> {
        let rows = p.chunk_rows(q);
        let first = p.first + (q << p.shift);
        for (j, &id) in p.cols.iter().enumerate() {
            let col = &self.layout.cols[id as usize];
            let b = slice(c, p.chunk_head() + rows * p.before[j], rows * col.width)?;
            let (starts, ends) = (first == 0, first + rows == col.rows);
            match self.uses[id as usize] {
                Use::Values(v) => {
                    fixed_values(&self.flat[v], b, &self.limits)?;
                }
                Use::Valid => need!(b.iter().all(|&x| x <= 1), bad("3", "a validity byte is not 0 or 1")),
                Use::Ends(v, total) => {
                    let v = &self.flat[v];
                    let mut prev = starts.then_some(0);
                    for x in b.chunks_exact(8) {
                        let e = u64_at(x, 0)?;
                        need!(e <= total && prev.map_or(true, |p| p <= e), hygiene(v, "ends that fall"));
                        Limits::check("a row", prev.map_or(0, |p| e - p), self.limits.max_row_bytes)?;
                        prev = Some(e);
                    }
                    need!(!ends || prev.unwrap_or(0) == total, hygiene(v, "the last end is not the number of bytes"));
                }
                Use::Bytes(false) => {}
                Use::Bytes(true) => {                                  // a character may go on in the next chunk
                    let skip = if starts { 0 } else { b.iter().take(3).take_while(|&&x| x & 0xC0 == 0x80).count() };
                    let good = std::str::from_utf8(&b[skip..]).map_or_else(|e| e.error_len().is_none() && !ends, |_| true);
                    need!(good, bad("3", "text that is not UTF-8"));
                }
            }
        }
        Ok(())
    }
}
impl<R: Read + Seek> Chunks for PartsFile<R> {
    fn layout(&self) -> &Layout {
        &self.layout
    }
    fn chunk(&self, part: usize, q: u64, take: &mut dyn FnMut(&[u8]) -> Result<()>) -> Result<()> {
        let p = &self.layout.parts[part];
        self.piece(part, 1 + (q >> self.hashes.shift(part)), &mut |b, a| take(slice(b, p.chunk_at(q) - a, p.chunk_len(q))?))
    }
}

#[cfg(test)]
mod tests {
    use super::{inside, Bound};
    /// The quick ways against the plain rule, with bounds at, below and above the values.
    #[test]
    fn values_inside_of_bounds() {
        let mut s = 7u64;
        let mut next = || {
            s = s.wrapping_mul(0x5851_F42D_4C95_7F2D).wrapping_add(0x1405_7B7E_F767_814F);
            s ^ s >> 29
        };
        for (elem, width) in [(0x40, 1), (0x41, 2), (0x42, 4), (0x43, 8), (0x62, 4), (0x63, 8), (0x50, 1), (0x53, 8)] {
            for turn in 0..3000usize {
                let mut b: Vec<u8> = (0..(turn % 40) * width).map(|_| next() as u8).collect();
                if turn % 3 == 0 {
                    b.chunks_exact_mut(width).for_each(|x| x[width - 1] = if elem >> 4 == 6 { 0x40 } else { 0 });
                }
                let some = |r: u64, b: &[u8]| {
                    let v = if b.is_empty() { Bound::value(elem, &r.to_le_bytes()[..width]) } else { Bound::value(elem, &b[r as usize % (b.len() / width) * width..][..width]) };
                    match (v, r >> 60) {
                        (Bound::I(x), 0) => Bound::I(x.saturating_add(1)),
                        (Bound::I(_), 1..=5) => Bound::I(i64::MIN),
                        (Bound::I(_), 6..=10) => Bound::I(i64::MAX),
                        (Bound::F(_), 1..=5) => Bound::F(f64::NEG_INFINITY),
                        (Bound::F(_), 6..=10) => Bound::F(f64::INFINITY),
                        (v, _) => v,
                    }
                };
                let (lo, hi) = (some(next(), &b), some(next(), &b));
                let plain = b.chunks_exact(width).map(|x| Bound::value(elem, x)).all(|v| v.is_nan() || (lo.le(&v) && v.le(&hi)));
                assert_eq!(inside(elem, width, &b, lo, hi), plain, "{elem:x} {turn}");
            }
        }
    }
}
