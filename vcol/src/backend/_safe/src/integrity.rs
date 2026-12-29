//! SHA-256, CRC-32 and the list of hashes `vcol.hashes` (SPEC-SAFE 4.1).
use crate::error::{bad, need, Error, Result};
use crate::format::{hash_at, num, slice, u32_at, u64_at, zero};
use crate::header::{Layout, Part};
use sha2::{Digest, Sha256};
use std::sync::OnceLock;

pub type Hash = [u8; 32];

pub fn sha256(data: &[u8]) -> Hash {
    Sha256::digest(data).into()
}
/// What stands before the bytes of a digest in the tree of a version 6 file (SPEC 19.2.1), so that none can pass for one of another kind: bytes of the file,
/// the leaves of a partition, what all data is.
pub const LEAF: Option<u8> = Some(0);
pub const PARTITION: Option<u8> = Some(1);
pub const DATA: Option<u8> = Some(2);
/// SHA-256 of the byte `tag`, if there is one, and `data` behind it.
pub fn hash(tag: Option<u8>, data: &[u8]) -> Hash {
    let mut h = Sha256::new();
    if let Some(t) = tag {
        h.update([t]);
    }
    h.update(data);
    h.finalize().into()
}
/// A function that computes [`hash`].
pub type Sha256Fn = fn(Option<u8>, &[u8]) -> Hash;
/// The digest of all data in version 6: `area` are the programs, `master` is the digest of the master table, which has those of the partitions.
pub fn data_digest(area: &[u8], master: &Hash, sha: Sha256Fn) -> Hash {
    sha(DATA, &[sha(LEAF, area), *master].concat())
}
/// The digest of a partition in version 6.
pub fn partition_digest(leaves: &[Hash], sha: Sha256Fn) -> Hash {
    sha(PARTITION, &leaves.concat())
}
/// Bytes of chunks in one leaf, about, where nothing asks for smaller ones.
#[cfg(feature = "writer")]
pub const LEAF_BYTES: u64 = 256 << 10;
pub fn check_sha256(data: &[u8], want: &[u8], region: &'static str) -> Result<()> {
    need!(sha256(data)[..] == *want, Error::DigestMismatch { region });
    Ok(())
}

const fn tables() -> [[u32; 256]; 8] {
    let mut t = [[0u32; 256]; 8];
    let mut i = 0;
    while i < 256 {
        let mut c = i as u32;
        let mut k = 0;
        while k < 8 {
            c = if c & 1 != 0 { c >> 1 ^ 0xEDB8_8320 } else { c >> 1 };
            k += 1;
        }
        t[0][i] = c;
        i += 1;
    }
    let mut k = 1;
    while k < 8 {
        let mut i = 0;
        while i < 256 {
            t[k][i] = t[k - 1][i] >> 8 ^ t[0][(t[k - 1][i] & 255) as usize];
            i += 1;
        }
        k += 1;
    }
    t
}
static CRC: [[u32; 256]; 8] = tables();

/// A function that computes [`crc32`].
pub type Crc32Fn = fn(u32, &[u8]) -> u32;
static FASTER: OnceLock<Option<Crc32Fn>> = OnceLock::new();
/// Another function for the longer pieces, for the whole process. It is taken only when it says the same as the one here for pieces of many lengths; the first call decides.
pub fn faster_crc32(f: Crc32Fn) -> bool {
    FASTER
        .get_or_init(|| {
            let b: Vec<u8> = (0..5000u32).map(|k| (k.wrapping_mul(0x9E37_79B1) >> 21) as u8).collect();
            let same = |from: usize, len: usize| f(len as u32, &b[from..from + len]) == plain(len as u32, &b[from..from + len]);
            ((0..700).all(|n| same(n % 17, n)) && [1023, 1024, 1025, 2047, 4096, 4983].iter().all(|&n| same(3, n))).then_some(f)
        })
        .is_some()
}
/// CRC-32 (IEEE) that goes on from `start`; 0 for a new one.
pub fn crc32(start: u32, data: &[u8]) -> u32 {
    match FASTER.get() {
        Some(Some(f)) if data.len() >= 64 => f(start, data),
        _ => plain(start, data),
    }
}
fn plain(start: u32, data: &[u8]) -> u32 {
    let mut c = !start;
    let mut words = data.chunks_exact(8);
    for w in &mut words {
        let v = u64::from(c) ^ u64::from_le_bytes([w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]]);
        c = 0;
        for (k, t) in CRC.iter().rev().enumerate() {
            c ^= t[(v >> (8 * k) & 255) as usize];
        }
    }
    for &b in words.remainder() {
        c = c >> 8 ^ CRC[0][((c ^ u32::from(b)) & 255) as usize];
    }
    !c
}

/// The hashes of all partitions: number 0 of each is that of its tables, the others are those of `2^shift` chunks each.
#[derive(Debug, Clone)]
pub struct Hashes {
    pub programs: Hash,
    /// Version 6: the hashes are the leaves of the partitions.
    tag: Option<u8>,
    parts: Vec<(usize, u8)>,
    all: Vec<Hash>,
    /// There are none: a seal has compared every byte already.
    sealed: bool,
}

impl Hashes {
    pub fn parse(b: &[u8], layout: &Layout, sha: Sha256Fn) -> Result<Hashes> {
        let no = |d: &str| bad("vcol.hashes", d);
        let (parts, tree) = (&layout.parts, layout.tree());
        need!(slice(b, 0, 8)? == [b'H', b'S', b'H', b'5', 1 + u8::from(tree), 1, 0, 0] && u64::from(u32_at(b, 8)?) == parts.len() as u64 && u32_at(b, 12)? == 0, no("bad head"));
        let start = 48 + 16 * parts.len() as u64;
        let mut list = Vec::with_capacity(parts.len());
        let mut next = 0u64;
        for (i, p) in parts.iter().enumerate() {
            let r = slice(b, 48 + 16 * i as u64, 16)?;
            let shift = r[12];
            need!(shift <= 16 && (!tree || shift == p.group), no("bad group size"));
            zero(&r[13..], "vcol.hashes")?;
            let count = 1 + p.chunks.div_ceil(1 << shift);
            need!(u64_at(r, 0)? == next && num(r, 8, 4)? == count, no("bad number of hashes"));
            list.push((next as usize, shift));
            next += count;
        }
        need!(b.len() as u64 == start + 32 * next, no("bad length"));
        let all: Vec<Hash> = (0..next).map(|k| hash_at(b, start + 32 * k)).collect::<Result<_>>()?;
        let out = Hashes { programs: hash_at(b, 16)?, tag: if tree { LEAF } else { None }, parts: list, all, sealed: false };
        for (i, p) in parts.iter().enumerate().filter(|_| tree) {
            let from = out.parts[i].0;
            let to = out.parts.get(i + 1).map_or(out.all.len(), |n| n.0);
            need!(partition_digest(&out.all[from..to], sha) == p.sha, Error::DigestMismatch { region: "vcol.hashes" });
        }
        Ok(out)
    }
    /// For a file without the record that is read through a seal somebody trusted has made: every byte has been compared with the seal before it gets here, so there is no digest to compare
    /// again, only groups to read at once.
    pub fn of_seal(layout: &Layout) -> Hashes {
        let shift = |p: &Part| if layout.tree() { p.group } else { (0..16).find(|&s| p.chunk_len(0).max(1) << s >= 256 << 10).unwrap_or(16) };
        Hashes { programs: [0; 32], tag: None, parts: layout.parts.iter().map(|p| (0, shift(p))).collect(), all: Vec::new(), sealed: true }
    }
    /// The digest of the programs is the one in the list.
    pub fn check_programs(&self, area: &[u8], sha: Sha256Fn) -> Result<()> {
        need!(self.sealed || sha(self.tag, area) == self.programs, Error::DigestMismatch { region: "vcol.hashes" });
        Ok(())
    }
    pub fn shift(&self, part: usize) -> u8 {
        self.parts[part].1
    }
    /// Hash `k` of a partition: 0 its tables, `1 + g` group `g`.
    pub fn get(&self, part: usize, k: u64) -> &Hash {
        &self.all[self.parts[part].0 + k as usize]
    }
    pub fn check(&self, part: usize, k: u64, data: &[u8], sha: Sha256Fn) -> Result<()> {
        need!(self.sealed || sha(self.tag, data) == *self.get(part, k), Error::DigestMismatch { region: "vcol.hashes" });
        Ok(())
    }
    /// All hashes of one block that is in memory whole.
    pub fn check_block(&self, i: usize, p: &Part, block: &[u8], sha: Sha256Fn) -> Result<()> {
        (0..p.leaves(self.shift(i))).try_for_each(|k| {
            let (a, e) = p.leaf(k, self.shift(i));
            self.check(i, k, slice(block, a, e - a)?, sha)
        })
    }
}

/// A block and what its leaves follow from: chunks, where they start, length of a chunk but the last.
#[cfg(feature = "writer")]
pub struct Block<'a> {
    pub chunks: u64,
    pub blobs: u64,
    pub chunk: u64,
    pub bytes: &'a [u8],
}
/// Of each partition: a leaf is `2^shift` chunks, and the leaves.
#[cfg(feature = "writer")]
pub type Leaves = Vec<(u8, Vec<Hash>)>;
/// The leaves of all blocks, and with `record` also `vcol.hashes`, which is none when it would be larger than 16 MiB.
#[cfg(feature = "writer")]
pub fn leaves(blocks: &[Block], programs: &[u8], record: bool) -> (Leaves, Option<Vec<u8>>) {
    let size = |s: u32| 48 + blocks.iter().map(|b| 16 + 32 * (1 + b.chunks.div_ceil(1 << s))).sum::<u64>();
    let small = if record { (0..=16).find(|&s| size(s) <= 16 << 20) } else { None };
    let all: Leaves = blocks
        .iter()
        .map(|b| {
            let want = (b.bytes.len() as u64 - b.blobs).div_ceil(LEAF_BYTES).max(1);
            let most = |n: u64| (0..32u32).find(|&s| b.chunks.div_ceil(1 << s) <= n).unwrap_or(31);
            let shift = small.map_or_else(|| most(want), |s| s.min(most(1)));
            let groups = b.chunks.div_ceil(1 << shift);
            let at = |k: u64| (b.blobs + (k << shift) * b.chunk) as usize;
            let mut out = vec![hash(LEAF, &b.bytes[..b.blobs as usize])];
            out.extend((0..groups).map(|g| hash(LEAF, &b.bytes[at(g)..if g + 1 == groups { b.bytes.len() } else { at(g + 1) }])));
            (shift as u8, out)
        })
        .collect();
    let rec = small.map(|_| {
        let mut out = b"HSH5\x02\x01\0\0".to_vec();
        out.extend((blocks.len() as u32).to_le_bytes());
        out.extend([0; 4]);
        out.extend(hash(LEAF, programs));
        let mut first = 0u64;
        for (shift, l) in &all {
            out.extend(first.to_le_bytes());
            out.extend((l.len() as u32).to_le_bytes());
            out.extend([*shift, 0, 0, 0]);
            first += l.len() as u64;
        }
        out.extend(all.iter().flat_map(|(_, l)| l.concat()));
        out
    });
    (all, rec)
}

/// Whether `d` is a well formed `vcol.part`, what a partition file says about itself: version 1, table, columns, tiles, the column ids and zeros up to 8 bytes,
/// then 72 bytes for every tile, or 136 with its group.
fn is_part(d: &[u8]) -> Result<bool> {
    if d.len() < 16 || u32_at(d, 0)? != 1 {
        return Ok(false);
    }
    let (ids, tiles) = (4 * u64::from(u32_at(d, 8)?), u64::from(u32_at(d, 12)?));
    let head = 16 + ids.next_multiple_of(8);
    let Some(left) = (d.len() as u64).checked_sub(head) else { return Ok(false) };
    Ok((left == 72 * tiles || left == 136 * tiles) && slice(d, 16 + ids, head - 16 - ids)?.iter().all(|&x| x == 0))
}
/// The same for `vcol.part.table`: version 1, how the table is cut, the lengths of its name and its rule, and these two.
fn is_part_table(d: &[u8]) -> Result<bool> {
    Ok(d.len() >= 16 && u32_at(d, 0)? == 1 && d.len() as u64 == 16 + u64::from(u32_at(d, 8)?) + u64::from(u32_at(d, 12)?))
}
/// The bytes of `vcol.hashes`, if part 6 of the metadata has it. It comes first; behind it only the two records of a partition file are allowed, each once (S8).
pub fn record(layout: &Layout) -> Result<Records<'_>> {
    let mut out = Records::default();
    let Some(x) = layout.extensions.as_deref() else { return Ok(out) };
    let (n, heap) = (u64::from(u32_at(x, 4)?), u64::from(u32_at(x, 8)?));
    let start = 16 + 24 * n;
    need!(slice(x, 0, 4)? == b"XTN5" && n > 0 && u32_at(x, 12)? == 0 && x.len() as u64 == start + heap, bad("S8", "bad extension records"));
    let no = || crate::error::unsupported("S8: an extension that is not allowed");
    need!(n <= 4, no());
    let (mut part, mut table, mut ids, mut next) = (false, false, false, 0u64);
    for k in 0..n {
        let r = slice(x, 16 + 24 * k, 24)?;
        let (col, flags) = (u32_at(r, 0)?, u32_at(r, 4)?);
        let (name_at, name_len) = (u64::from(u32_at(r, 8)?), u64::from(u32_at(r, 12)?));
        let (at, len) = (u64::from(u32_at(r, 16)?), u64::from(u32_at(r, 20)?));
        need!(name_at == next && at == next + name_len && at + len <= heap, bad("S8", "bad extension records"));
        next = at + len;
        let (name, data) = (slice(x, start + name_at, name_len)?, slice(x, start + at, len)?);
        need!(col == u32::MAX, no());
        if name == b"vcol.hashes" {
            need!(k == 0 && flags == 2, no());
            out.hashes = Some(data);
        } else if name == b"vcol.change" {
            need!(flags == 0 && out.change.is_none(), no());
            out.change = Some(data);
        } else if name == b"vcol.rowids.raw" {
            need!(flags == 2 && !ids && is_ids(data, layout.rows)?, no());
            ids = true;
        } else if name == b"vcol.part" {
            need!(flags == 0 && !part && is_part(data)?, no());
            part = true;
        } else {
            need!(name == b"vcol.part.table" && flags == 0 && !table && is_part_table(data)?, no());
            table = true;
        }
    }
    need!(next == heap, bad("S8", "bad extension records"));
    Ok(out)
}
/// The ids of the rows: the next one that is free, then runs of a first id and how many follow it.
fn is_ids(d: &[u8], rows: u64) -> Result<bool> {
    let n = d.len() as u64;
    if n < 24 || n % 16 != 8 {
        return Ok(false);
    }
    let (next, mut sum) = (u64_at(d, 0)?, 0u64);
    for at in (8..n).step_by(16) {
        let (first, count) = (u64_at(d, at)?, u64_at(d, at + 8)?);
        if count == 0 || count > rows - sum || first.checked_add(count).map_or(true, |e| e > next) {
            return Ok(false);
        }
        sum += count;
    }
    Ok(sum == rows)
}
/// The records that change what is read.
#[derive(Default)]
pub struct Records<'a> {
    pub hashes: Option<&'a [u8]>,
    /// The image is one of a change, which only a table with changes can hold.
    pub change: Option<&'a [u8]>,
}

/// Zeros up to a multiple of 8 bytes.
#[cfg(feature = "writer")]
pub(crate) fn pad8(b: &mut Vec<u8>) {
    let n = b.len().next_multiple_of(8);
    b.resize(n, 0);
}
