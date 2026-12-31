//! `NAME.pkg.vcol`: data to be sent or kept, with everything that belongs to them, and its parts `NAME-1-of-n.pkg.vcol` (SPEC-CONFIG 6 and 7). Never changed once it is written.
//!
//! Here the frame is looked at. The contents of the files, and the pieces, are read once anyway by whoever unpacks them, who compares their digests on the way.
use crate::config::{head, list, Form, Read, ENTRY, MAX_FILES, START};
use crate::error::{bad, extent, need, Error, Result};
use crate::format::{is_zero, u32_at, u64_at, zero};
use crate::integrity::{sha256, Hash};
use crate::{prefix, repair};

const PACKAGE: u8 = 5;
const PART: u8 = 6;
pub const MAX_PARTS: u32 = 10_000;

/// A package whose list is right.
#[derive(Debug, Clone)]
pub struct Package {
    pub id: [u8; 16],
    /// Of its header: it stands for all of it.
    pub digest: Hash,
    pub files: u64,
    /// The size of the list, which stands at 320, and its digest.
    pub size: u64,
    pub list: Hash,
    /// Where it ends without its repair bytes.
    pub end: u64,
}
/// The first bytes of a part.
#[derive(Debug, Clone)]
pub struct Part {
    pub id: [u8; 16],
    /// The digest of the header of the whole package.
    pub whole: Hash,
    /// The digest of its own bytes.
    pub piece: Hash,
    /// From 1.
    pub number: u32,
    pub parts: u32,
    /// Which bytes of the package it has. They stand at 320.
    pub at: u64,
    pub length: u64,
    /// Of the whole package.
    pub size: u64,
}
fn hash_of(h: &[u8], at: usize) -> Hash {
    let mut d = [0; 32];
    d.copy_from_slice(&h[at..at + 32]);
    d
}
fn id_of(h: &[u8]) -> [u8; 16] {
    let mut id = [0; 16];
    id.copy_from_slice(&h[256..272]);
    id
}
/// The digest that stands for all contents: that of the byte 2 and the digests in the list.
fn contents(l: &[u8]) -> Hash {
    let mut all = vec![2];
    for e in l.chunks_exact(ENTRY as usize) {
        all.extend_from_slice(&e[64..96]);
    }
    sha256(&all)
}
impl Package {
    pub fn open(size: u64, read: Read<'_>) -> Result<Package> {
        need!(size >= START, Error::Truncated { needed: START, available: size });
        let h = read(0, START)?;
        let digest = head(&h, PACKAGE, 1, "it does not say that this is a package")?;
        let end = repair::whole_with(prefix::places, size, read)?;
        let (files, at, bytes) = (u64_at(&h, 96)?, u64_at(&h, 272)?, u64_at(&h, 280)?);
        zero(&h[104..112], "header")?;
        zero(&h[288..320], "header")?;
        need!(files <= MAX_FILES, Error::LimitExceeded { limit: "files", value: files, max: MAX_FILES });
        need!(at == START && bytes <= files * (ENTRY + 1000) && START + bytes <= end, extent("the list is not where it has to be"));
        let l = read(START, bytes)?;
        need!(sha256(&l)[..] == h[144..176], Error::DigestMismatch { region: "list" });
        let places = list(&l, files, START + bytes, end, Form::Package)?;
        need!(contents(&l[..(files * ENTRY) as usize])[..] == h[176..208], Error::DigestMismatch { region: "contents" });
        // nothing stands between the files
        let mut from = START + bytes;
        for (a, z) in places.into_iter().chain([(end, end)]) {
            need!(a - from < 4096, extent("something stands between the files"));
            need!(is_zero(&read(from, a - from)?), Error::NonZeroPadding { region: "package" });
            from = z;
        }
        Ok(Package { id: id_of(&h), digest, files, size: bytes, list: hash_of(&h, 144), end })
    }
}
impl Part {
    pub fn open(size: u64, read: Read<'_>) -> Result<Part> {
        need!(size >= START, Error::Truncated { needed: START, available: size });
        let h = read(0, START)?;
        head(&h, PART, 1, "it does not say that this is a part of a package")?;
        let end = repair::whole_with(prefix::places, size, read)?;
        zero(&h[96..112], "header")?;
        zero(&h[304..320], "header")?;
        let p = Part { id: id_of(&h), whole: hash_of(&h, 144), piece: hash_of(&h, 176), number: u32_at(&h, 272)?, parts: u32_at(&h, 276)?, at: u64_at(&h, 280)?, length: u64_at(&h, 288)?, size: u64_at(&h, 296)? };
        need!((1..=MAX_PARTS).contains(&p.parts) && (1..=p.parts).contains(&p.number), bad("part", "its number, or how many there are"));
        let right = p.length == end - START && p.length > 0 && if p.number == p.parts { p.at.checked_add(p.length) == Some(p.size) } else { u64::from(p.number - 1).checked_mul(p.length) == Some(p.at) };
        need!(right, extent("which bytes of the package it has"));
        Ok(p)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::format::{slice, HDR_MAGIC, HDR_VERSION};

    fn header(sort: u8, size: u64) -> Vec<u8> {
        let mut b = [&HDR_MAGIC[..], &HDR_VERSION[..], &[0, 1, 0xFF, sort, 0, 0]].concat();
        b.resize(START as usize, 0);
        b[88..96].copy_from_slice(&size.to_le_bytes());
        b[240..248].copy_from_slice(&size.to_le_bytes());
        b[256..272].fill(9);
        b
    }
    fn signed(mut b: Vec<u8>) -> Vec<u8> {
        let mut own = b[..START as usize].to_vec();
        for r in [88..96, 112..144, 208..256] {
            own[r].fill(0);
        }
        b[112..144].copy_from_slice(&sha256(&own));
        b
    }
    fn package(files: &[(&str, u8)]) -> Vec<u8> {
        let (mut l, mut text, mut data) = (Vec::new(), String::new(), Vec::new());
        let n = files.len() * ENTRY as usize;
        for (k, (name, kind)) in files.iter().enumerate() {
            l.extend([*kind, 1, 0, 0]);
            for x in [k as u32 + 1, (n + text.len()) as u32, name.len() as u32] {
                l.extend(x.to_le_bytes());
            }
            for x in [4096 * (k as u64 + 1), 5, 5, 0, 0, 0] {
                l.extend(x.to_le_bytes());
            }
            l.extend(sha256(b"hello"));
            text += name;
            data.resize(4096 * k, 0);
            data.extend(b"hello");
        }
        let all = contents(&l);
        l.extend(text.as_bytes());
        let mut b = header(PACKAGE, 4096 + data.len() as u64);
        b[96..104].copy_from_slice(&(files.len() as u64).to_le_bytes());
        b[144..176].copy_from_slice(&sha256(&l));
        b[176..208].copy_from_slice(&all);
        b[272..280].copy_from_slice(&START.to_le_bytes());
        b[280..288].copy_from_slice(&(l.len() as u64).to_le_bytes());
        b.extend(l);
        b.resize(4096, 0);
        b.extend(data);
        signed(b)
    }
    fn open(b: &[u8]) -> Result<Package> {
        Package::open(b.len() as u64, &mut |at, n| Ok(slice(b, at, n)?.to_vec()))
    }
    #[test]
    fn packages() {
        let good = package(&[("Config.vcol", 32), ("sales.vcol", 33), ("sales.versions/2.vcol", 34), ("logs/audit.jsonl", 35), ("state.json", 36)]);
        assert_eq!(open(&good).unwrap().files, 5);
        // all but the contents of the files, whose digests are compared when they are read
        for k in (0..4096).chain(4101..8192) {
            let mut b = good.clone();
            b[k] ^= 1 << (k % 8);
            assert!(open(&b).is_err(), "byte {k}");
        }
        for (name, kind) in [("Config.vcol", 33), ("sales.vcol", 32), ("a/state.json", 36), ("sales.vcol", 3), ("audit.jsonl", 35), ("../a.vcol", 33), ("x.pkg.vcol", 33), ("a.key", 33), ("logs/x", 33)] {
            assert!(open(&package(&[(name, kind)])).is_err(), "{name}");
        }
        assert!(open(&package(&[("a.vcol", 33), ("a.vcol/b.vcol", 33)])).is_err());
    }
    #[test]
    fn parts() {
        let part = |k: u32, n: u32, at: u64, whole: u64| {
            let mut b = header(PART, START + 100);
            b[272..276].copy_from_slice(&k.to_le_bytes());
            b[276..280].copy_from_slice(&n.to_le_bytes());
            for (to, x) in [(280, at), (288, 100), (296, whole)] {
                b[to..to + 8].copy_from_slice(&x.to_le_bytes());
            }
            b.extend([1; 100]);
            signed(b)
        };
        let is = |b: Vec<u8>| Part::open(b.len() as u64, &mut |at, n| Ok(slice(&b, at, n)?.to_vec())).is_ok();
        assert!(is(part(1, 3, 0, 250)) && is(part(2, 3, 100, 250)) && is(part(3, 3, 200, 300)));
        assert!(!is(part(0, 3, 0, 250)) && !is(part(4, 3, 300, 400)) && !is(part(2, 3, 90, 250)) && !is(part(3, 3, 200, 250)) && !is(part(1, 10_001, 0, 250)));
    }
}
