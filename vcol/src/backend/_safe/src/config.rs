//! `Config.vcol`: the one file of a folder that holds everything that belongs to its data and is no data: programs, pages, histories, lookup files, signatures, notes (SPEC-CONFIG 3 to 5). It grows, and
//! is changed in place: of two roots the one with the higher number counts, if it and its list are right.
//!
//! Here the frame is looked at: header, roots, lists, names, and that no two files overlap. What is in it has the checks of its own kind.
use crate::error::{bad, extent, need, Error, Result};
use crate::format::{is_zero, slice, u32_at, u64_at, zero, HDR_MAGIC, HDR_VERSION};
use crate::integrity::{sha256, Hash};
use std::collections::HashSet;

/// Reads `off .. off + len`.
pub type Read<'a> = &'a mut dyn FnMut(u64, u64) -> Result<Vec<u8>>;
/// Byte 53.
pub(crate) const CONFIG: u8 = 4;
pub(crate) const START: u64 = 320;
pub(crate) const PAGE: u64 = 4096;
/// Where files and lists begin.
pub(crate) const FIRST: u64 = 3 * PAGE;
pub const ENTRY: u64 = 96;
const ROOT: u64 = 160;
pub const MAX_FILES: u64 = 100_000;
const MAX_NAME: u64 = 1000;
/// The kinds of files that only packages have.
pub(crate) const CONF: u8 = 32;
pub(crate) const LOG: u8 = 35;
pub(crate) const STATE: u8 = 36;
/// A name with an ending that is not known here.
const OTHER: u8 = 255;
const KINDS: [(&str, u8); 7] = [(".ptn.lku", 1), (".ver.lku", 2), (".qvcol", 3), (".dvcol", 4), (".vcol.hist", 5), (".vcol.sig", 6), (".vcol.db", 7)];
/// Of a running program, of this computer, or secret.
const NEVER: [&str; 13] = [".wal", ".lock", ".readers", ".rows", ".run", ".undo", ".ckpt", ".lease", ".new", ".next", ".part", ".key", ".repl"];

/// The kind that a file of this name has in a `Config.vcol`.
pub fn kind_of(name: &str) -> u8 {
    KINDS.iter().find(|k| name.ends_with(k.0)).map_or(OTHER, |k| k.1)
}
/// One root that is right, with its list.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct State {
    pub generation: u64,
    /// Place and size of its list, and its digest: whoever reads the list again compares it.
    pub at: u64,
    pub size: u64,
    pub digest: Hash,
    pub files: u64,
    /// The next number that was never given.
    pub next: u64,
    /// Nothing that counts lies behind it.
    pub end: u64,
}
/// A `Config.vcol` that can be read.
#[derive(Debug, Clone)]
pub struct Config {
    pub id: [u8; 16],
    /// One or two, the newest first. That is the one that counts.
    pub states: Vec<State>,
}

/// The first 320 bytes of a file of this frame: its form, its digest, and the fields that the digest does not cover, one by one, but for size and places of the repair bytes.
pub(crate) fn head(h: &[u8], sort: u8, state: u8, what: &'static str) -> Result<Hash> {
    let h = slice(h, 0, START)?;
    need!(&h[..34] == HDR_MAGIC, Error::BadMagic { expected: "the first line of a vcol file" });
    need!(&h[34..50] == HDR_VERSION, Error::BadVersion { found: crate::error::printable(&String::from_utf8_lossy(&h[34..50])) });
    need!(h[50..56] == [0, state, 0xFF, sort, 0, 0], bad("header", what));
    zero(&h[56..88], "header")?;
    let mut own = h.to_vec();
    for r in [88..96, 112..144, 208..256] {
        own[r].fill(0);
    }
    let digest = sha256(&own);
    need!(digest[..] == h[112..144], Error::DigestMismatch { region: "header" });
    Ok(digest)
}
/// A name that leads nowhere else. `folders`: it may have some.
pub(crate) fn name_right(name: &str, folders: bool) -> bool {
    !name.contains(['\0', '\\', ':']) && name.split('/').all(|p| !matches!(p, "" | "." | "..")) && (folders || !name.contains('/'))
}
/// Files of a running program, and secrets.
pub(crate) fn never(name: &str) -> bool {
    let own = name.rsplit('/').next().unwrap_or(name).to_lowercase();
    NEVER.iter().any(|e| own.ends_with(e)) || own == "ucred.vcol" || own.starts_with("ucred.vcol.")
}
/// A list of `files` entries and their names. `low` and `end`: between them the files have to be. `package`: it is that of a package, else that of a `Config.vcol`. -> where the files are, by place.
pub fn list(b: &[u8], files: u64, low: u64, end: u64, package: bool) -> Result<Vec<(u64, u64)>> {
    let odd = |d: &str| bad("list", d);
    need!(files <= MAX_FILES, Error::LimitExceeded { limit: "files", value: files, max: MAX_FILES });
    let (mut at, mut last) = (files * ENTRY, 0);
    need!(at <= b.len() as u64, Error::Truncated { needed: at, available: b.len() as u64 });
    let (mut places, mut names, mut folders) = (Vec::new(), HashSet::new(), HashSet::new());
    for e in slice(b, 0, at)?.chunks_exact(ENTRY as usize) {
        let (kind, form, own) = (e[0], e[1], u32::from(e[2]) | u32::from(e[3]) << 8);
        let (number, name_at, name_len) = (u32_at(e, 4)?, u64::from(u32_at(e, 8)?), u64::from(u32_at(e, 12)?));
        let (place, length, room) = (u64_at(e, 16)?, u64_at(e, 24)?, u64_at(e, 32)?);
        need!(form == 1 && own <= 1 && (own == 0 || !package) && u64_at(e, 56)? == 0, odd("an entry of a kind that this release does not know"));
        need!(number > last, odd("the numbers of the files do not rise"));
        need!(name_at == at && (1..=MAX_NAME).contains(&name_len), odd("a name has 1 to 1000 bytes, and stands behind the one before it"));
        need!(place >= low && place % PAGE == 0 && length <= room && place.checked_add(room).is_some_and(|x| x <= end), extent("a file is not where files can be"));
        need!(!package || length == room, extent("room behind a file of a package"));
        need!(own == 0 || is_zero(&e[64..96]), odd("a digest where there is none"));
        let name = std::str::from_utf8(slice(b, at, name_len)?).map_err(|_| odd("a name that is not UTF-8"))?;
        need!(name_right(name, package) && !never(name), odd("a name that no file here can have"));
        let small = name.to_lowercase();
        if package {
            let last = name.rsplit('/').next().unwrap_or(name);
            need!((CONF..=STATE).contains(&kind) && (kind == CONF) == (last == "Config.vcol") && (kind == LOG) == name.starts_with("logs/") && (kind == STATE) == (name == "state.json"), odd("a file whose kind does not fit its name"));
            need!(!last.ends_with(".pkg.vcol"), odd("a package in a package that is no value"));
            for (k, _) in small.match_indices('/') {
                folders.insert(small[..k].to_owned());
            }
        } else {
            need!(kind == kind_of(name), odd("a file whose kind does not fit its name"));
        }
        need!(names.insert(small), odd("a name twice, also when capitals do not count"));
        places.push((place, place + room));
        last = number;
        at += name_len;
    }
    need!(at == b.len() as u64, odd("something stands behind the names"));
    need!(folders.is_disjoint(&names), odd("a file and a folder of the same name"));
    places.sort_unstable();
    need!(places.windows(2).all(|w| w[0].1 <= w[1].0), extent("two files overlap"));
    Ok(places)
}
/// One root. `None`: it does not count.
fn root(r: &[u8], which: u64, id: &[u8], size: u64) -> Option<State> {
    if sha256(slice(r, 0, 128).ok()?)[..] != *slice(r, 128, 32).ok()? || &r[..4] != b"VBR1" || !is_zero(&r[4..8]) || !is_zero(&r[56..64]) || r[96..112] != *id || !is_zero(&r[112..128]) {
        return None;
    }
    let n = |at| u64_at(r, at).ok();
    let mut digest = [0; 32];
    digest.copy_from_slice(&r[64..96]);
    let s = State { generation: n(8)?, at: n(16)?, size: n(24)?, files: n(32)?, next: n(40)?, end: n(48)?, digest };
    let right = s.generation >= 1 && s.generation % 2 == which && s.files <= MAX_FILES && s.size <= s.files * (ENTRY + MAX_NAME) && s.at >= FIRST && s.at % PAGE == 0 && s.end >= FIRST;
    (right && s.at.checked_add(s.size)? <= size).then_some(s)
}
impl Config {
    /// `size`: of the file.
    pub fn open(size: u64, read: Read<'_>) -> Result<Config> {
        need!(size >= FIRST, Error::Truncated { needed: FIRST, available: size });
        let first = read(0, FIRST)?;
        let h = slice(&first, 0, START)?;
        head(h, CONFIG, 3, "it does not say that this is a file of settings")?;
        for r in [88..112, 144..256, 272..320] {
            zero(&h[r], "header")?;
        }
        let mut id = [0; 16];
        id.copy_from_slice(&h[256..272]);
        let (mut states, mut cut) = (Vec::new(), 0);
        for which in 0..2 {
            let Some(s) = root(slice(&first, PAGE * (1 + which), ROOT)?, which, &id, size) else { continue };
            let b = read(s.at, s.size)?;
            if sha256(&b) != s.digest || Self::fits(&s, &b).is_err() {
                continue;
            }
            // room may lie behind the end of the file, contents may not: they were on the disk before their root was
            if b.chunks_exact(ENTRY as usize).take(s.files as usize).any(|e| u64_at(e, 16).unwrap_or(u64::MAX).saturating_add(u64_at(e, 24).unwrap_or(u64::MAX)) > size) {
                cut = cut.max(s.generation);
                continue;
            }
            states.push(s);
        }
        states.sort_by(|a, b| b.generation.cmp(&a.generation));
        need!(cut == 0 || states.iter().any(|s| s.generation > cut), extent("the file is shorter than its contents"));
        need!(!states.is_empty(), bad("config", "neither of its two states is right"));
        Ok(Config { id, states })
    }
    /// The list `b` goes with the root `s`.
    pub fn fits(s: &State, b: &[u8]) -> Result<()> {
        let places = list(b, s.files, FIRST, s.end, false)?;
        for e in b.chunks_exact(ENTRY as usize).take(s.files as usize) {
            need!(u64::from(u32_at(e, 4)?) < s.next, bad("list", "a number that was not given yet"));
        }
        need!(places.iter().all(|p| p.1 <= s.at || p.0 >= s.at + s.size), extent("a file overlaps the list"));
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::error::Result;

    fn entry(number: u32, name: &str, name_at: usize, place: u64, c: &[u8]) -> Vec<u8> {
        let mut e = vec![kind_of(name), 1, 0, 0];
        for n in [number, name_at as u32, name.len() as u32] {
            e.extend(n.to_le_bytes());
        }
        for n in [place, c.len() as u64, PAGE, 0, 1, 0] {
            e.extend(n.to_le_bytes());
        }
        e.extend(sha256(c));
        e
    }
    fn file(names: &[&str]) -> Vec<u8> {
        let mut b = [&HDR_MAGIC[..], &HDR_VERSION[..], &[0, 3, 0xFF, CONFIG, 0, 0]].concat();
        b.resize(START as usize, 0);
        b[256..272].fill(7);
        let d = sha256(&b);
        b[112..144].copy_from_slice(&d);
        b.resize(FIRST as usize, 0);
        let (mut l, mut text) = (Vec::new(), String::new());
        for (k, n) in names.iter().enumerate() {
            l.extend(entry(k as u32 + 1, n, names.len() * ENTRY as usize + text.len(), FIRST + PAGE * k as u64, n.as_bytes()));
            text += n;
            let at = b.len();
            b.extend(n.as_bytes());
            b.resize(at + PAGE as usize, 0);
        }
        l.extend(text.as_bytes());
        let mut r = b"VBR1\0\0\0\0".to_vec();
        for n in [1, b.len() as u64, l.len() as u64, names.len() as u64, names.len() as u64 + 1, b.len() as u64 + l.len() as u64, 0] {
            r.extend(n.to_le_bytes());
        }
        r.extend(sha256(&l));
        r.extend([7; 16]);
        r.resize(128, 0);
        r.extend(sha256(&r));
        b[2 * PAGE as usize..][..r.len()].copy_from_slice(&r);
        b.extend(l);
        b
    }
    fn open(b: &[u8]) -> Result<Config> {
        Config::open(b.len() as u64, &mut |at, n| Ok(slice(b, at, n)?.to_vec()))
    }
    #[test]
    fn settings() {
        let good = file(&["sales.qvcol", "sales.vcol.hist", "new.format9"]);
        let c = open(&good).unwrap();
        assert_eq!((c.states.len(), c.states[0].files), (1, 3));
        assert!(open(&file(&[])).is_ok());
        for n in ["../x.qvcol", "/x.qvcol", "a/b.qvcol", "..", "a\0.qvcol", "C:x.qvcol", "sales.vcol.lock", "sales.vcol.wal", "me.key", "ucred.vcol", "ucred.vcol.hist", ""] {
            assert!(open(&file(&[n])).is_err(), "{n}");
        }
        assert!(open(&file(&["a.dvcol", "A.dvcol"])).is_err());
        // header, root and list: every byte in them counts
        let list_at = c.states[0].at as usize;
        for k in (0..START as usize).chain(2 * PAGE as usize..2 * PAGE as usize + ROOT as usize).chain(list_at..good.len()) {
            let mut b = good.clone();
            b[k] ^= 1 << (k % 8);
            assert!(open(&b).is_err(), "byte {k}");
        }
        for n in [0, 319, 4096, good.len() - 1] {
            assert!(open(&good[..n]).is_err(), "{n} bytes");
        }
    }
}
