//! The structure of an image (SPEC 19.2, 19.3, 19.6): header, both footers, metadata, master table. Every number is checked before it is used, every extent
//! lies in the file and none over another one. What else a safe file must fulfil is in `profile`.
use crate::error::{bad, extent, need, printable, unsupported, Error, Result};
use crate::format::*;
use crate::integrity::{Sha256Fn, crc32};
use crate::limits::Limits;

/// Where the parts of an image lie, from its last 72 bytes.
#[derive(Debug, Clone, Copy)]
pub struct Footer {
    /// 5 or 6.
    pub version: u8,
    pub hlen: u64,
    pub dstart: u64,
    pub master: u64,
    pub master_len: u64,
    pub master_crc: u32,
}
impl Footer {
    /// `f`: the last 72 bytes of an image of `size` bytes.
    pub fn parse(f: &[u8], size: u64, l: &Limits) -> Result<Footer> {
        need!(f.len() as u64 == FOOTER_LEN && size >= FOOTER_LEN, Error::Truncated { needed: FOOTER_LEN, available: size });
        need!(&f[64..] == FOOTER_TAIL && &f[..4] == b"VCLF", Error::BadMagic { expected: "a footer" });
        need!(crc32(0, &f[..60]) == u32_at(f, 60)?, Error::CrcMismatch { region: "footer" });
        need!(matches!(f[4..8], [5 | 6, 0, 0, 0]), Error::BadVersion { found: format!("{}", u16_at(f, 4)?) });
        let r = Footer { version: f[4], hlen: u64_at(f, 16)?, dstart: u64_at(f, 24)?, master: u64_at(f, 40)?, master_len: u64_at(f, 48)?, master_crc: u32_at(f, 56)? };
        let end = size - FOOTER_LEN;
        need!(u64_at(f, 8)? == size && u64_at(f, 32)? == r.master, Error::FooterMismatch);
        need!(r.hlen >= MIN_HLEN && r.hlen % 8 == 0 && r.dstart % 64 == 0 && r.master % 8 == 0 && r.master_len >= 40 && r.master_len % 8 == 0, Error::FooterMismatch);
        need!(r.dstart <= r.master && r.master <= end && r.master_len == end - r.master, Error::FooterMismatch);
        Limits::check("the header", r.hlen, l.max_section_bytes.min(64 << 20))?;
        need!(r.hlen + FOOTER_LEN <= r.dstart, Error::FooterMismatch);
        Limits::check("the metadata", r.dstart - r.hlen - FOOTER_LEN, l.max_section_bytes)?;
        Limits::check("the master table", r.master_len, l.max_section_bytes)?;
        Ok(r)
    }
}

/// One stored column, hidden ones too.
#[derive(Debug, Clone)]
pub struct Column {
    pub name: Vec<u8>,
    pub dtype: u32,
    pub elem: u32,
    pub parent: u32,
    pub space: u32,
    pub role: u8,
    pub quality: u8,
    pub order: u8,
    pub target: u32,
    pub stages: u8,
    pub nulls: u64,
    pub shape: Vec<u32>,
    pub tail: Vec<u8>,
    pub rows: u64,
    /// Bytes of one row; 0: none of its own.
    pub width: u64,
    /// The partitions that hold it, in the order of the rows, and its place in each.
    pub parts: Vec<(u32, u32)>,
}
#[derive(Debug, Clone, Copy)]
pub struct Space {
    pub parent: u32,
    pub rows: u64,
    pub ends: u32,
}
#[derive(Debug, Clone)]
pub struct Part {
    pub first: u64,
    pub rows: u64,
    /// A chunk has `2^shift` rows, the last one those that are left.
    pub shift: u8,
    pub levels: u8,
    pub cols: Vec<u32>,
    pub off: u64,
    pub len: u64,
    pub chunks: u64,
    pub ow: u64,
    pub level_table: bool,
    pub list: u64,
    pub table: u64,
    pub table_end: u64,
    pub blobs: u64,
    pub sha: [u8; 32],
    /// Version 6: a leaf of the digest is `2^group` chunks.
    pub group: u8,
    /// From the program: bytes of a stream length.
    pub lw: u64,
    /// Bytes of a row before each column, and of all at the end.
    pub before: Vec<u64>,
}
impl Part {
    pub fn chunk_rows(&self, q: u64) -> u64 {
        (self.rows - (q << self.shift)).min(1 << self.shift)
    }
    /// What comes before the values of a chunk: a CRC and a length for each column.
    pub fn chunk_head(&self) -> u64 {
        (4 + self.lw) * self.cols.len() as u64
    }
    pub fn row_bytes(&self) -> u64 {
        self.before[self.cols.len()]
    }
    pub fn chunk_len(&self, q: u64) -> u64 {
        self.chunk_head() + self.chunk_rows(q) * self.row_bytes()
    }
    /// Where chunk `q` starts in the block. In a safe file this follows from the rows; the stored table must say the same.
    pub fn chunk_at(&self, q: u64) -> u64 {
        self.blobs + q * self.chunk_head() + (q << self.shift).min(self.rows) * self.row_bytes()
    }
    pub fn leaves(&self, s: u8) -> u64 {
        1 + self.chunks.div_ceil(1 << s)
    }
    /// The bytes of a leaf in the block: 0 is what lies before the chunks, `1 + g` group `g`.
    pub fn leaf(&self, k: u64, s: u8) -> (u64, u64) {
        if k == 0 { (0, self.blobs) } else { self.group(k - 1, s) }
    }
    /// The bytes of group `g` of `2^s` chunks in the block; the last one goes on to its end.
    pub fn group(&self, g: u64, s: u8) -> (u64, u64) {
        let next = (g + 1) << s;
        (self.chunk_at(g << s), if next >= self.chunks { self.len } else { self.chunk_at(next) })
    }
}

/// Everything that is known about a file before its values.
#[derive(Debug, Clone)]
pub struct Layout {
    /// That of the footer: 5 or 6.
    pub version: u8,
    pub rows: u64,
    pub content: u8,
    pub cols: Vec<Column>,
    pub spaces: Vec<Space>,
    pub parts: Vec<Part>,
    /// Bytes 224 .. 260 of the header.
    pub special: [u8; 36],
    /// Metadata parts 4 and 5, which no safe file has.
    pub odd_parts: bool,
    pub extensions: Option<Vec<u8>>,
    pub data_sha: [u8; 32],
    pub master_sha: [u8; 32],
    pub dstart: u64,
    pub area: u64,
    pub area_len: u64,
    pub area_crc: u32,
}

impl Layout {
    /// The digests are a tree (SPEC 19.2.1).
    pub fn tree(&self) -> bool {
        self.version > 5
    }
}

/// The number of level tables that `chunks` need.
pub fn levels_for(chunks: u64) -> u8 {
    let mut n = 2;
    while chunks > 1 << (8 * (n - 1)) {
        n += 1;
    }
    n as u8
}
/// Nodes of a level table, `k` levels above the chunks.
pub fn nodes(chunks: u64, k: u32) -> u64 {
    (0..k).fold(chunks, |n, _| n.div_ceil(256))
}

/// `head`: bytes 0 .. `dstart`; `master`: the master table.
pub fn parse(head: &[u8], master: &[u8], footer: &[u8], ft: &Footer, size: u64, l: &Limits, sha: Sha256Fn) -> Result<Layout> {
    let hlen = ft.hlen;
    let h = slice(head, 0, hlen)?;
    need!(slice(head, hlen, FOOTER_LEN)? == footer, Error::FooterMismatch);
    need!(&h[..34] == HDR_MAGIC, Error::BadMagic { expected: "the first line of a vcol file" });
    need!(&h[34..50] == HDR_VERSION, Error::BadVersion { found: printable(&String::from_utf8_lossy(&h[34..50])) });
    zero(&h[51..56], "S16: header")?;
    let more = match h[50] {
        0 => 0,
        1 => STAMP_LEN,
        _ => return Err(bad("header", "byte 50")),
    };
    need!(hlen >= MIN_HLEN + more as u64, extent("the header has another length"));
    if more > 0 {
        let id = &h[88..120];
        need!(id[24..26] == [1, 1], bad("header", "bad partition id"));
        need!(crc32(0, &id[..28]) == u32_at(id, 28)?, Error::CrcMismatch { region: "S5: partition id" });
    }
    // from here on every field is where it is in other files; `hlen` counts from the start of the file
    let h = &h[more..];
    need!(u64_at(h, 176)? == size && u64_at(h, 184)? == hlen, extent("the header has another length"));
    need!(sha(None, &h[192..])[..] == h[56..88], Error::DigestMismatch { region: "S5: header" });
    for at in [88, 128, 168] {
        zero(slice(h, at, 8)?, "S3: pointers to error correction")?;
    }
    need!(sha(None, master)[..] == h[312..344], Error::DigestMismatch { region: "S5: master table" });
    need!(crc32(0, master) == ft.master_crc, Error::CrcMismatch { region: "S5: master table" });

    // ---- the fixed part of the header
    let (nc, rows, widths, pw) = (u64_at(h, 192)?, u64_at(h, 200)?, h[208], h[209]);
    let (cb, pb, np) = (u64::from(u32_at(h, 212)?), u64::from(u32_at(h, 216)?), u64::from(u32_at(h, 220)?));
    let odd = |d: &str| bad("header", d);
    need!((1..=FORMAT_COLUMNS).contains(&nc) && widths & 3 == 2 && pw < 4 && h[210] < 4 && (1..=9).contains(&h[211]), odd("a field out of range"));
    zero(&h[261..264], "S16: header")?;
    need!(h[224..226] == [0, 0x5C] && u64_at(h, 264)? == hlen && u64_at(h, 272)? == ft.dstart - hlen - FOOTER_LEN, odd("a field out of range"));
    Limits::check("columns", nc, l.max_columns)?;
    Limits::check("partitions", np, l.max_partitions)?;
    Limits::check("rows", rows, l.max_rows)?;
    let (iw, nw, dw, pw) = (1u64 << (widths >> 2 & 3), 1u64 << (widths >> 4 & 3), 1u64 << (widths >> 6), 1u64 << pw);
    let entry = iw + nw + dw;
    need!(cb == nc * entry + 8 && pb >= 8, odd("bad tables"));
    let ct = slice(h, FIXED_HEADER_LEN, cb)?;
    let stages = slice(h, FIXED_HEADER_LEN + cb, nc)?;
    let pt = slice(h, FIXED_HEADER_LEN + cb + nc, pb)?;
    let framed = |b: &[u8], open: &[u8; 4], close: &[u8; 4]| b.len() >= 8 && b.starts_with(open) && b.ends_with(close);
    need!(framed(ct, b"CTB5", b"ctb5") && framed(pt, b"PTB5", b"ptb5"), odd("bad tables"));
    let used = FIXED_HEADER_LEN + cb + nc + pb;
    need!(h.len() as u64 == up(used, 8)?, odd("bad length"));
    zero(&h[used as usize..], "S16: header")?;

    // ---- metadata
    let md = slice(head, hlen + FOOTER_LEN, ft.dstart - hlen - FOOTER_LEN)?;
    need!(sha(None, md)[..] == h[280..312], Error::DigestMismatch { region: "S5: metadata" });
    need!(h[96..128] == h[280..312], Error::DigestMismatch { region: "S6: metadata" });
    let odd = |d: &str| bad("metadata", d);
    need!(slice(md, 0, 4)? == b"META" && u16_at(md, 4)? == 2 && u32_at(md, 12)? == 0, odd("bad head"));
    let k = u16_at(md, 6)?;
    need!((3..=6).contains(&k), odd("bad number of parts"));
    let mut pos = 16 + 32 * k;
    need!(crc32(crc32(0, &md[..8]), slice(md, 16, 32 * k)?) == u32_at(md, 8)?, Error::CrcMismatch { region: "S5: metadata" });
    let mut part: [Option<&[u8]>; 7] = [None; 7];
    let mut last = 0;
    for j in 0..k {
        let d = slice(md, 16 + 32 * j, 32)?;
        let (id, off, len) = (u32_at(d, 0)? as usize, u64_at(d, 8)?, u64_at(d, 16)?);
        need!(last < id && id <= 6 && u32_at(d, 4)? == 0 && u32_at(d, 28)? == 0 && off == pos, odd("bad directory"));
        let b = slice(md, off, len)?;
        need!(crc32(0, b) == u32_at(d, 24)?, Error::CrcMismatch { region: "S5: metadata" });
        part[id] = Some(b);
        last = id;
        pos = up(off + len, 8)?;
        let end = pos.min(md.len() as u64);
        zero(slice(md, off + len, end - (off + len))?, "S16: metadata")?;
    }
    let (Some(names), Some(cm), Some(sp)) = (part[1], part[2], part[3]) else { return Err(unsupported("S7: a metadata part is missing")) };
    if pos < md.len() as u64 {
        need!(md.len() as u64 - pos < 64, odd("bytes behind the last part"));
        zero(&md[pos as usize..], "S16: metadata")?;
    }

    // ---- row spaces
    let odd = |d: &str| bad("row spaces", d);
    let ns = sp.len() as u64 / 24;
    need!(ns > 0 && sp.len() % 24 == 0, odd("bad length"));
    let mut spaces = Vec::with_capacity(ns as usize);
    for (s, x) in sp.chunks_exact(24).enumerate() {
        let v = Space { parent: u32_at(x, 4)?, rows: u64_at(x, 8)?, ends: u32_at(x, 16)? };
        need!(u32_at(x, 0)? as usize == s && u32_at(x, 20)? == 0 && (v.ends == NONE || u64::from(v.ends) < nc), odd("bad entry"));
        need!(if s == 0 { v.parent == NONE && v.rows == rows && v.ends == NONE } else { (v.parent as usize) < s }, odd("bad entry"));
        spaces.push(v);
    }

    // ---- columns
    let odd = |i: u64, d: &str| bad("columns", format!("column {i}: {d}"));
    need!(framed(names, b"CNM5", b"cnm5"), bad("columns", "bad names"));
    let mut cols: Vec<Column> = Vec::with_capacity(nc as usize);
    let (mut at, mut any) = (4u64, 0u8);
    let mut run = 40 * nc;
    for i in 0..nc {
        let o = 4 + i * entry;
        let len = num(ct, o + iw, nw)?;
        let dtype = widen(num(ct, o + iw + nw, dw)?, dw).filter(|&t| is_type(t)).ok_or_else(|| odd(i, "unknown type"))?;
        need!(num(ct, o, iw)? == i && num(names, at, iw)? == i && (1..65_536).contains(&len), odd(i, "bad entry"));
        let name = slice(names, at + iw, len)?.to_vec();
        at += iw + len;
        let x = slice(cm, 40 * i, 40)?;
        let (parent, space, elem, nulls) = (u32_at(x, 4)?, u32_at(x, 8)?, u32_at(x, 12)?, u64_at(x, 24)?);
        let (extras_at, extras_len, rank) = (u32_at(x, 32)?, u32_at(x, 36)?, x[17]);
        need!(u64::from(u32_at(x, 0)?) == i && (parent == NONE || u64::from(parent) < i) && u64::from(space) < ns, odd(i, "bad metadata"));
        need!((elem == 0 || width_of(elem).is_some()) && x[16] <= 14 && rank <= 8 && x[18] <= 5 && x[19] <= 2, odd(i, "bad metadata"));
        // each its own, before they are copied: many columns that share one long description would take far more memory than the file has bytes
        need!(u64::from(extras_at) == if extras_len > 0 { run } else { 0 }, extent(format!("S9: the extras of column {i}")));
        run += u64::from(extras_len);
        need!(extras_len >= 4 * u32::from(rank), odd(i, "bad extras"));
        let extras = slice(cm, extras_at.into(), extras_len.into())?;
        let (shape, tail) = extras.split_at(4 * usize::from(rank));
        Limits::check("the description of a column", tail.len() as u64, l.max_tail_bytes)?;
        let shape: Vec<u32> = shape.chunks_exact(4).map(|d| u32::from_le_bytes([d[0], d[1], d[2], d[3]])).collect();
        let width = shape.iter().try_fold(width_of(elem).unwrap_or(0), |w, &d| w.checked_mul(d.into()).filter(|&w| w <= MAX_ROW));
        let width = width.ok_or_else(|| extent(format!("a row of column {i} is too large")))?;
        let rows = spaces[space as usize].rows;
        need!(nulls <= rows, odd(i, "more nulls than rows"));
        any |= stages[i as usize];
        cols.push(Column {
            name, dtype, elem, parent, space, nulls, shape, rows, width,
            role: x[16], quality: x[18], order: x[19], target: u32_at(x, 20)?, stages: stages[i as usize], tail: tail.to_vec(), parts: Vec::new(),
        });
    }
    need!(at == names.len() as u64 - 4, bad("columns", "bad names"));
    need!(run == cm.len() as u64, extent("S9: bytes behind the extras"));
    need!(any == h[260], bad("columns", "bad stage flags"));

    // ---- master table and partitions
    let odd = |d: &str| bad("master table", d);
    let nm = u32_at(master, 8)?;
    let tail = 32 + 80 * np + 64 * u64::from(nm);
    need!(slice(master, 0, 4)? == b"MST5" && u64::from(u32_at(master, 4)?) == np && master.len() as u64 == up(tail + 4, 8)?, odd("bad length"));
    need!(slice(master, tail, 4)? == b"mst5", odd("bad end"));
    zero(&master[tail as usize + 4..], "S16: master table")?;
    need!(nm == 0, unsupported("S10: models"));
    let (area, area_len) = (u64_at(master, 16)?, u64_at(master, 24)?);
    let mut parts: Vec<Part> = Vec::with_capacity(np as usize);
    let mut ends = vec![0u64; nc as usize];
    let (mut o, mut pos, mut deepest, mut all) = (4u64, ft.dstart, 1u8, 0u64);
    for i in 0..np {
        let odd = |d: &str| bad("partitions", format!("partition {i}: {d}"));
        need!(num(pt, o, pw)? == i, odd("bad entry"));
        let x = slice(pt, o + pw, 19)?;
        let (first, prows, shift, grain, levels) = (u64_at(x, 0)?, u64_at(x, 8)?, x[16], x[17], x[18]);
        o += pw + 19;
        let n = num(pt, o, iw)?;
        o += iw;
        let list = if n > 0 {
            need!(n <= PROGRAM_COLUMNS, unsupported(format!("S14: partition {i} has more than 127 columns")));
            let ids = slice(pt, o, n * iw)?;
            o += n * iw;
            let ids: Vec<u32> = (0..n).map(|j| num(ids, j * iw, iw)).collect::<Result<Vec<_>>>()?.into_iter().map(|c| u32::try_from(c).unwrap_or(NONE)).collect();
            need!(ids.windows(2).all(|w| w[0] < w[1]) && ids.iter().all(|&c| u64::from(c) < nc), odd("bad columns"));
            need!(ids.iter().all(|&c| cols[c as usize].space == cols[ids[0] as usize].space), odd("columns of different row spaces"));
            ids
        } else {
            let same = num(pt, o, pw)?;
            o += pw;
            need!(same < i, odd("bad reference"));
            parts[same as usize].cols.clone()
        };
        let r = slice(master, 32 + 80 * i, 80)?;
        let (off, len, chunks) = (u64_at(r, 0)?, u64_at(r, 8)?, u64::from(u32_at(r, 16)?));
        let (ow, su, flags, nprog) = (u64::from(r[20] & 15), r[20] >> 4, r[21], u16_at(r, 22)?);
        let (group, flags) = if ft.version > 5 { (flags >> 3, flags & 7) } else { (0, flags) };
        need!(group == 0 || chunks > 1 << (group - 1), odd("leaves of more chunks than there are"));
        need!(prows > 0 && prows < 1 << 32 && shift < 32 && (1..=4).contains(&ow), odd("a field out of range"));
        need!(grain == 0 && flags & !4 == 0 && nprog == 1 && su == 0, unsupported(format!("S13: partition {i} is not plain")));
        need!(off == pos && len % 64 == 0 && len <= ft.master.saturating_sub(pos), extent(format!("partition {i}")));
        need!(chunks == ((prows - 1) >> shift) + 1 && levels == levels_for(chunks) && u32_at(r, 28)? == 0, odd("bad number of chunks"));
        all += chunks;
        Limits::check("chunks", all, l.max_chunks)?;
        deepest = deepest.max(levels);
        pos += len;
        let n = list.len() as u64;
        let mut table = 0;
        if flags & 4 != 0 {
            table = 8 + up(4 * n, 8)? + (0..u32::from(levels) - 1).map(|k| 16 * n * nodes(chunks, k)).sum::<u64>();
        }
        let table_end = table + chunks.div_ceil(256) * 8 + chunks * ow;
        let blobs = up(table_end, 64)?;
        need!(u64::from(u32_at(r, 32)?) == table && u64::from(u32_at(r, 36)?) == table && u64_at(r, 40)? == blobs && blobs <= len, extent(format!("the tables of partition {i}")));
        let mut before = vec![0u64];
        for (j, &c) in list.iter().enumerate() {
            let (q, end) = (&mut cols[c as usize], &mut ends[c as usize]);
            need!(q.width > 0 && first == *end, odd("the partitions of a column leave a gap or overlap"));
            *end = first.checked_add(prows).ok_or_else(|| odd("too many rows"))?;
            let chunk = q.width.saturating_mul(prows.min(1 << shift));
            Limits::check("a column in a chunk", chunk, l.max_chunk_bytes.min(16 << 20))?;
            q.parts.push((i as u32, j as u32));
            before.push(before[j] + q.width);
        }
        parts.push(Part {
            first, rows: prows, shift, levels, cols: list, off, len, chunks, ow, level_table: flags & 4 != 0, list: u32_at(r, 24)?.into(),
            table, table_end, blobs, sha: hash_at(r, 48)?, group, lw: 0, before,
        });
    }
    need!(o == pt.len() as u64 - 4 && deepest == h[211], bad("partitions", "bad table"));
    need!(cols.iter().zip(&ends).all(|(c, &e)| c.parts.is_empty() || e == c.rows), bad("partitions", "a column is not covered"));
    need!(area == pos && area <= ft.master && area_len == ft.master - area, extent("the programs"));
    Limits::check("the programs", area_len, l.max_section_bytes)?;
    let mut special = [0; 36];
    special.copy_from_slice(&h[224..260]);
    Ok(Layout {
        version: ft.version, rows, content: h[210], cols, spaces, parts, special, odd_parts: part[4].is_some() || part[5].is_some(), extensions: part[6].map(<[u8]>::to_vec),
        data_sha: hash_at(h, 136)?, master_sha: hash_at(h, 312)?, dstart: ft.dstart, area, area_len, area_crc: u32_at(master, 12)?,
    })
}
