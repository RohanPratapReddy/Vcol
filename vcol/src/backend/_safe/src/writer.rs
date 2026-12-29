//! Writes safe files: the same bytes for the same input. The file is opened with the reader before it is given out.
use crate::error::{need, unsupported, Result};
use crate::format::*;
use crate::header::levels_for;
use crate::integrity::{crc32, data_digest, hash, leaves, pad8, partition_digest, sha256, Block};
use crate::prefix;
use crate::profile::Type;
use crate::reader::{OpenOptions, SafeFile};

/// A column to write. `data`: the values one after the other, little endian, or the bytes of text and files; `valid`: 1 for each value, 0 for each null.
#[derive(Debug, Clone)]
pub struct NewColumn<'a> {
    pub name: &'a str,
    pub ty: Type,
    pub shape: &'a [u32],
    pub data: &'a [u8],
    pub ends: Option<&'a [u64]>,
    pub valid: Option<&'a [u8]>,
}

struct Stored {
    name: Vec<u8>,
    dtype: u32,
    elem: u32,
    parent: u32,
    space: u32,
    role: u8,
    nulls: u64,
    shape: Vec<u32>,
    tail: String,
    data: Vec<u8>,
    rows: u64,
    width: u64,
}
const CHUNK: u64 = 256 << 10;
const PART: u64 = 1 << 30;

fn codes(ty: Type) -> (u32, u32) {
    let log = |w: u8| u32::from(w).trailing_zeros();
    match ty {
        Type::Bool => (0x30, 0x30),
        Type::Int(w) => (0x40 + log(w), 0x40 + log(w)),
        Type::Uint(w) => (0x50 + log(w), 0x50 + log(w)),
        Type::Float(w) => (0x60 + log(w), 0x60 + log(w)),
        Type::Char(w) => (0x70 + log(w), 0x70 + log(w)),
        Type::Decimal(p) => (DECIMAL + u32::from(p), 0x43),
        Type::Datetime(_) => (0x43, 0x43),
        Type::Text => (TEXT, 0),
        Type::File(k) => (k.into(), 0),
        Type::Array(k, e) => (k.into(), e),
        Type::Byte => (BYTE, 0x50),
        Type::Bytes => (BYTES, 0),
        // refused by `store`
        Type::Enum(_) | Type::Complex(_) | Type::Fraction(_) | Type::Struct => (0, 0),
    }
}
fn put(b: &mut Vec<u8>, v: &[u32]) {
    v.iter().for_each(|x| b.extend(x.to_le_bytes()));
}
fn put64(b: &mut Vec<u8>, v: &[u64]) {
    v.iter().for_each(|x| b.extend(x.to_le_bytes()));
}

/// The stored columns: the visible one, then its validity, ends and bytes. Values under nulls are left out.
fn store(cols: &[NewColumn], rows: u64) -> Result<Vec<Stored>> {
    let mut out: Vec<Stored> = Vec::new();
    let mut space = 0;
    for c in cols {
        let no = |d: &str| unsupported(format!("column '{}': {d}", c.name));
        let id = out.len() as u32;
        need!(!c.ty.has_fields() && !matches!(c.ty, Type::Enum(_)), no("structs, complex numbers, fractions and enums are written by the C library only"));
        let (dtype, elem) = codes(c.ty);
        let width = c.shape.iter().fold(width_of(elem).unwrap_or(0), |w, &d| w.saturating_mul(d.into()));
        need!(c.valid.map_or(true, |v| v.len() as u64 == rows && v.iter().all(|&x| x <= 1)), no("a bad list of nulls"));
        let when = matches!(c.ty, Type::Datetime(_));
        need!(!(when && c.valid.is_some()), no("the null of a time is its smallest number"));
        let nulls = match c.valid {
            Some(v) => v.iter().filter(|&&x| x == 0).count() as u64,
            None if when => c.data.chunks_exact(8).filter(|x| *x == i64::MIN.to_le_bytes()).count() as u64,
            None => 0,
        };
        let valid = c.valid.filter(|_| nulls > 0);
        let text = matches!(c.ty, Type::Text | Type::Bytes | Type::File(_));
        let (mut data, mut ends) = (Vec::new(), Vec::new());
        if text {
            let e = c.ends.filter(|e| e.len() as u64 == rows).ok_or_else(|| no("no ends"))?;
            let mut from = 0;
            for (r, &to) in e.iter().enumerate() {
                let one = to.checked_sub(from).ok_or_else(|| no("ends that fall")).and_then(|n| slice(c.data, from, n))?;
                if valid.map_or(true, |v| v[r] == 1) {
                    data.extend_from_slice(one);
                }
                ends.push(data.len() as u64);
                from = to;
            }
        } else {
            need!(width > 0 && c.data.len() as u64 == rows.saturating_mul(width), no("another number of bytes than its rows have"));
            data.extend_from_slice(c.data);
            for (x, _) in data.chunks_exact_mut(width as usize).zip(valid.unwrap_or(&[])).filter(|(_, &v)| v == 0) {
                x.fill(0);
            }
        }
        let tail = if let Type::Datetime(u) = c.ty { format!("{{\"datetime\": \"{}\"}}", UNITS.get(usize::from(u)).ok_or_else(|| no("no such unit"))?) } else { String::new() };
        let kid = |role: u8, t: u32, space, data: Vec<u8>, w: u64| Stored {
            name: format!("\0{id}.{role}").into_bytes(), dtype: t, elem: t, parent: id, space, role, nulls: 0, shape: vec![], tail: String::new(), rows: data.len() as u64 / w, width: w, data,
        };
        let bytes = if text { std::mem::take(&mut data) } else { Vec::new() };
        out.push(Stored { name: c.name.as_bytes().to_vec(), dtype, elem, parent: NONE, space: 0, role: 0, nulls, shape: c.shape.to_vec(), tail, data, rows, width });
        if let Some(v) = valid {
            out.push(kid(1, 0x50, 0, v.to_vec(), 1));
        }
        if text {
            space += 1;
            let mut raw = Vec::with_capacity(8 * ends.len());
            put64(&mut raw, &ends);
            out.push(kid(2, 0x53, 0, raw, 8));
            out.push(kid(3, 0x50, space, bytes, 1));
        }
    }
    Ok(out)
}

/// The image of a safe file. `hashes`: with `vcol.hashes`, so that it can be read in parts.
pub fn write(cols: &[NewColumn], rows: u64, hashes: bool) -> Result<Vec<u8>> {
    let st = store(cols, rows)?;
    need!(!st.is_empty() && st.len() <= 65_536, unsupported("no columns, or too many"));
    // blocks, one column in each partition
    let (mut pt, mut records, mut area, mut blocks, mut shape) = (b"PTB5".to_vec(), Vec::new(), Vec::new(), Vec::<u8>::new(), Vec::new());
    let (mut np, mut most, mut cuts) = (0u32, 1u8, Vec::new());
    for (i, c) in st.iter().enumerate().filter(|(_, c)| c.width > 0 && c.rows > 0) {
        need!(c.width <= 16 << 20, unsupported("a value is larger than 16 MiB"));
        let shift = (0..20).rev().find(|s| c.width << s <= CHUNK).unwrap_or(0);
        let per = ((PART / c.width) >> shift << shift).max(1 << shift).min(u64::from(u32::MAX) >> shift << shift);
        let list = area.len() as u64;
        let mut g = vec![16 + 8u8, 0, 0, 0, 0, 0, 0, 0, 2, 1, 1, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0, 0, 0];
        put(&mut g, &[i as u32]);
        area.extend(g);
        for first in (0..c.rows).step_by(per as usize) {
            let n = per.min(c.rows - first);
            let chunks = ((n - 1) >> shift) + 1;
            let full = 8 + (c.width << shift);
            let ow: u64 = if full * 256 < 1 << 32 { 4 } else { return Err(unsupported("chunks that are too large")) };
            let blobs = up(chunks.div_ceil(256) * 8 + chunks * ow, 64)?;
            let mut b = Vec::with_capacity((blobs + chunks * 8 + n * c.width + 64) as usize);
            let end = |q: u64| 8 * q + (q << shift).min(n) * c.width;
            for q in 0..chunks {
                let base = end(q >> 8 << 8);
                if q & 255 == 0 {
                    put64(&mut b, &[base]);
                }
                put(&mut b, &[(end(q + 1) - base) as u32]);
            }
            b.resize(blobs as usize, 0);
            let data = slice(&c.data, first * c.width, n * c.width)?;
            for v in data.chunks((c.width << shift) as usize) {
                let len = (v.len() as u32).to_le_bytes();
                put(&mut b, &[crc32(crc32(0, &len), v)]);
                b.extend(len);
                b.extend_from_slice(v);
            }
            b.resize(b.len().next_multiple_of(64), 0);
            let levels = levels_for(chunks);
            most = most.max(levels);
            put(&mut pt, &[np]);
            put64(&mut pt, &[first, n]);
            pt.extend([shift as u8, 0, levels]);
            put(&mut pt, &[1, i as u32]);
            records.push((blocks.len() as u64, b.len() as u64, chunks as u32, ow as u8, list as u32, blobs));
            shape.push((chunks, blobs, full));
            cuts.push(blocks.len()..blocks.len() + b.len());
            blocks.extend(b);
            np += 1;
        }
    }
    pt.extend(b"ptb5");

    // metadata
    let n = st.len() as u32;
    let (mut names, mut cm, mut extras) = (b"CNM5".to_vec(), Vec::new(), Vec::new());
    let mut ct = b"CTB5".to_vec();
    let mut spaces = Vec::new();
    put(&mut spaces, &[0, NONE]);
    put64(&mut spaces, &[rows]);
    put(&mut spaces, &[NONE, 0]);
    for (i, c) in st.iter().enumerate() {
        let i = i as u32;
        need!((1..65_536).contains(&c.name.len()), unsupported("a name that is empty or too long"));
        put(&mut names, &[i]);
        names.extend(&c.name);
        put(&mut ct, &[i]);
        ct.extend((c.name.len() as u16).to_le_bytes());
        put(&mut ct, &[if is_decimal(c.dtype) { c.dtype } else { c.dtype >> 4 << 28 | c.dtype & 15 }]);
        let len = 4 * c.shape.len() + c.tail.len();
        put(&mut cm, &[i, c.parent, c.space, c.elem]);
        cm.extend([c.role, c.shape.len() as u8, 0, 0, 0, 0, 0, 0]);
        put64(&mut cm, &[c.nulls]);
        put(&mut cm, &[if len > 0 { 40 * n + extras.len() as u32 } else { 0 }, len as u32]);
        put(&mut extras, &c.shape);
        extras.extend(c.tail.as_bytes());
        if c.role == 3 {
            put(&mut spaces, &[c.space, 0]);
            put64(&mut spaces, &[c.rows]);
            put(&mut spaces, &[i - 1, 0]);
        }
    }
    names.extend(b"cnm5");
    ct.extend(b"ctb5");
    cm.extend(extras);
    let mut parts = vec![(1u32, names), (2, cm), (3, spaces)];
    let list: Vec<Block> = shape.iter().zip(&cuts).map(|(&(chunks, blobs, chunk), r)| Block { chunks, blobs, chunk, bytes: &blocks[r.clone()] }).collect();
    let (tree, record) = leaves(&list, &area, hashes);
    if let Some(rec) = record {
        let mut x = b"XTN5".to_vec();
        put(&mut x, &[1, 11 + rec.len() as u32, 0, NONE, 2, 0, 11, 11, rec.len() as u32]);
        x.extend(b"vcol.hashes");
        x.extend(rec);
        parts.push((6, x));
    }
    let mut md = Vec::new();
    let mut heap = Vec::new();
    for (id, p) in &parts {
        put(&mut md, &[*id, 0]);
        put64(&mut md, &[(16 + 32 * parts.len() + heap.len()) as u64, p.len() as u64]);
        put(&mut md, &[crc32(0, p), 0]);
        heap.extend(p);
        pad8(&mut heap);
    }
    let mut meta = b"META\x02\0".to_vec();
    meta.extend((parts.len() as u16).to_le_bytes());
    let sum = crc32(crc32(0, &meta), &md);
    put(&mut meta, &[sum, 0]);
    meta.extend(md);
    meta.extend(heap);

    // header, and where everything lies
    let hlen = up(prefix::LEN as u64 + FIXED_HEADER_LEN + (ct.len() + st.len() + pt.len()) as u64, 8)?;
    let dstart = up(hlen + FOOTER_LEN + meta.len() as u64, 64)?;
    meta.resize((dstart - hlen - FOOTER_LEN) as usize, 0);
    let area_at = dstart + blocks.len() as u64;
    let master_at = area_at + area.len() as u64;
    let mut m = b"MST5".to_vec();
    put(&mut m, &[np, 0, crc32(0, &area)]);
    put64(&mut m, &[area_at, area.len() as u64]);
    for ((off, len, chunks, ow, list, blobs), (group, l)) in records.into_iter().zip(&tree) {
        put64(&mut m, &[dstart + off, len]);
        put(&mut m, &[chunks]);
        m.extend([ow, group << 3, 1, 0]);
        put(&mut m, &[list, 0, 0, 0]);
        put64(&mut m, &[blobs]);
        m.extend(partition_digest(l, hash));
    }
    m.extend(b"mst5");
    pad8(&mut m);
    let total = master_at + m.len() as u64 + FOOTER_LEN;
    let mut f = b"VCLF\x06\0\0\0".to_vec();
    put64(&mut f, &[total, hlen, dstart, master_at, master_at, m.len() as u64]);
    put(&mut f, &[crc32(0, &m)]);
    let sum = crc32(0, &f);
    put(&mut f, &[sum]);
    f.extend(FOOTER_TAIL);

    let digest = data_digest(&area, &sha256(&m), hash);
    let columns = st.iter().filter(|c| c.role == 0);
    let mut out = prefix::new(rows, columns.clone().count() as u64, &sha256(&meta), &digest, columns.map(|c| (c.dtype, !c.tail.is_empty())));
    put64(&mut out, &[hlen, total]);
    out.extend(digest);
    let mut body = Vec::new();                                           // the header from byte 304 on
    put64(&mut body, &[n.into(), rows]);
    body.extend([2 | 2 << 2 | 1 << 4 | 2 << 6, 2, 0, most]);
    put(&mut body, &[ct.len() as u32, pt.len() as u32, np]);
    let keyed = st.iter().any(|c| c.role == 1);
    body.extend([0, 0x5C, keyed.into()]);
    body.resize(68, 0);
    body.extend([1, 0, 0, 0]);
    put64(&mut body, &[hlen, meta.len() as u64]);
    body.extend(sha256(&meta));
    body.extend(sha256(&m));
    body.extend(ct);
    body.resize(body.len() + st.len(), 1);
    body.extend(pt);
    body.resize(hlen as usize - out.len(), 0);
    let mut data = blocks;
    data.extend(area);
    data.extend(m);
    out.extend(body);
    prefix::finish(&mut out, total);
    out.extend(&f);
    out.extend(meta);
    out.extend(data);
    out.extend(&f);
    let checked = SafeFile::open_buf(out, &OpenOptions::default())?;
    Ok(checked.into_bytes())
}
