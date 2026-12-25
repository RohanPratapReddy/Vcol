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
/// A function that computes SHA-256.
pub type Sha256Fn = fn(&[u8]) -> Hash;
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
    parts: Vec<(usize, u8)>,
    all: Vec<Hash>,
}

impl Hashes {
    pub fn parse(b: &[u8], parts: &[Part]) -> Result<Hashes> {
        let no = |d: &str| bad("vcol.hashes", d);
        need!(slice(b, 0, 8)? == b"HSH5\x01\x01\0\0" && u64::from(u32_at(b, 8)?) == parts.len() as u64 && u32_at(b, 12)? == 0, no("bad head"));
        let start = 48 + 16 * parts.len() as u64;
        let mut list = Vec::with_capacity(parts.len());
        let mut next = 0u64;
        for (i, p) in parts.iter().enumerate() {
            let r = slice(b, 48 + 16 * i as u64, 16)?;
            let shift = r[12];
            need!(shift <= 16, no("bad group size"));
            zero(&r[13..], "vcol.hashes")?;
            let count = 1 + p.chunks.div_ceil(1 << shift);
            need!(u64_at(r, 0)? == next && num(r, 8, 4)? == count, no("bad number of hashes"));
            list.push((next as usize, shift));
            next += count;
        }
        need!(b.len() as u64 == start + 32 * next, no("bad length"));
        let all = (0..next).map(|k| hash_at(b, start + 32 * k)).collect::<Result<_>>()?;
        Ok(Hashes { programs: hash_at(b, 16)?, parts: list, all })
    }
    pub fn shift(&self, part: usize) -> u8 {
        self.parts[part].1
    }
    /// Hash `k` of a partition: 0 its tables, `1 + g` group `g`.
    pub fn get(&self, part: usize, k: u64) -> &Hash {
        &self.all[self.parts[part].0 + k as usize]
    }
    pub fn check(&self, part: usize, k: u64, data: &[u8], sha: Sha256Fn) -> Result<()> {
        need!(sha(data) == *self.get(part, k), Error::DigestMismatch { region: "vcol.hashes" });
        Ok(())
    }
    /// All hashes of one block that is in memory whole.
    pub fn check_block(&self, i: usize, p: &Part, block: &[u8], sha: Sha256Fn) -> Result<()> {
        self.check(i, 0, slice(block, 0, p.blobs)?, sha)?;
        for g in 0..p.chunks.div_ceil(1 << self.shift(i)) {
            let (a, e) = p.group(g, self.shift(i));
            self.check(i, 1 + g, slice(block, a, e - a)?, sha)?;
        }
        Ok(())
    }

    /// The record for blocks that are in memory. `None`: it would be larger than 16 MiB.
    pub fn build(layout_parts: &[(u64, u64, u64)], programs: &[u8], blocks: &[&[u8]]) -> Option<Vec<u8>> {
        // per partition: chunks, where they start, length of a chunk
        let size = |s: u32| 48 + layout_parts.iter().map(|p| 16 + 32 * (1 + p.0.div_ceil(1 << s))).sum::<u64>();
        let shift = (0..=16).find(|&s| size(s) <= 16 << 20)?;
        let mut out = b"HSH5\x01\x01\0\0".to_vec();
        out.extend((layout_parts.len() as u32).to_le_bytes());
        out.extend([0; 4]);
        out.extend(sha256(programs));
        let mut hashes = Vec::new();
        for (&(chunks, blobs, len), b) in layout_parts.iter().zip(blocks) {
            let first = hashes.len() as u64;
            hashes.push(sha256(&b[..blobs as usize]));
            let groups = chunks.div_ceil(1 << shift);
            for g in 0..groups {
                let at = |k: u64| (blobs + (k << shift) * len) as usize;
                let end = if g + 1 == groups { b.len() } else { at(g + 1) };
                hashes.push(sha256(&b[at(g)..end]));
            }
            out.extend(first.to_le_bytes());
            out.extend((hashes.len() as u32 - first as u32).to_le_bytes());
            out.extend([shift as u8, 0, 0, 0]);
        }
        out.extend(hashes.iter().flatten());
        Some(out)
    }
}

/// The record in part 6 of the metadata (S8), if there is one.
pub fn record(layout: &Layout) -> Result<Option<&[u8]>> {
    let Some(x) = layout.extensions.as_deref() else { return Ok(None) };
    let heap = u64::from(u32_at(x, 8)?);
    need!(slice(x, 0, 4)? == b"XTN5" && u32_at(x, 4)? == 1 && u32_at(x, 12)? == 0 && x.len() as u64 == 40 + heap, bad("S8", "bad extension records"));
    let (col, flags, name_at, name_len) = (u32_at(x, 16)?, u32_at(x, 20)?, u32_at(x, 24)?, u32_at(x, 28)?);
    let (at, len) = (u32_at(x, 32)?, u64::from(u32_at(x, 36)?));
    let fits = col == u32::MAX && flags == 2 && name_at == 0 && name_len == 11 && at == 11 && slice(x, 40, 11)? == b"vcol.hashes";
    need!(fits, crate::error::unsupported("S8: an extension that is not allowed"));
    need!(heap == 11 + len, bad("S8", "bad extension records"));
    slice(x, 51, len).map(Some)
}

/// Zeros up to a multiple of 8 bytes.
#[cfg(feature = "writer")]
pub(crate) fn pad8(b: &mut Vec<u8>) {
    let n = b.len().next_multiple_of(8);
    b.resize(n, 0);
}
