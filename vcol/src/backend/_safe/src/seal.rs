//! The seal behind a file (.dmp/.seal/seal-design.md 4 to 10): who closed it, and what it was then. The index of a seal names every byte of the content, whatever the content is: a table, a
//! table with changes, a database, an archive. Of a set of partition files the proof stands in the lookup file, [`SetSeal`]. `through` reads a content piece by piece and compares it.
use crate::aead::{open_lookup, version};
use crate::error::{need, Error, Result};
use crate::format::{hash_at, slice, u16_at, u32_at, u64_at, up, zero, FOOTER_LEN};
use crate::prefix;
use crate::integrity::{crc32, sha256, Hash};
use crate::keys::{hkdf, no, Password, SealKey, Secret, Slots};
use crate::limits::Limits;
use crate::sign::{attributes, block_len, hex, BLOCK_TAIL};
use hmac::{Hmac, Mac};
use sha2::{Digest, Sha256};

pub const TAIL: &[u8; 8] = b"5LES5LES";
const START: &[u8; 16] = b"vcol-seal-v1\0\0\0\0";
const STATEMENT: u64 = 256;
const FIXED: u64 = 280;
const TAIL_LEN: u64 = 24;
const MAX_ATTRIBUTES: u64 = 4096;
const PAGE: u64 = 8;
const ENTRY: u64 = 64;
const MAX_ENTRIES: u64 = 64;

/// Reads bytes `off .. off + len`.
pub(crate) type Read<'a> = dyn FnMut(u64, u64) -> Result<Vec<u8>> + 'a;

/// What the seal of a file says.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Seal {
    /// 1, 2, ..: one more with every new seal of the same file.
    pub number: u64,
    /// Milliseconds since 1970, by the clock of the one who sealed it.
    pub time: i64,
    /// The same for all seals of one file.
    pub id: [u8; 16],
    /// The fingerprint of the key that is trusted and has sealed it, or `password`. Empty: no key was given, so nothing here is proven.
    pub proven_by: String,
    /// Others that say to have sealed it. Their proofs were not checked and mean nothing.
    pub unknown: Vec<String>,
    /// `file`, `note`, `to`.
    pub attributes: Vec<(String, String)>,
}
impl Seal {
    pub fn attribute(&self, name: &str) -> Option<&str> {
        self.attributes.iter().find(|a| a.0 == name).map(|a| a.1.as_str())
    }
}

/// Whom the caller trusts.
pub(crate) struct Asked<'a> {
    pub keys: &'a [SealKey],
    pub password: Option<&'a Password>,
    pub least: u64,
    pub limits: &'a Limits,
}

/// The secret of a set, which no message shows.
#[derive(Clone)]
struct Shared(Secret);
impl std::fmt::Debug for Shared {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str("..")
    }
}
/// The files of a set of partitions, as the seal of its lookup file `*.ptn.lku` names them.
#[derive(Debug, Clone)]
pub struct SetSeal {
    /// The seal of the set.
    pub seal: Seal,
    /// Its structure is hidden: this opens every one of its files.
    secret: Option<Shared>,
    /// SHA-256 of the statement of every file.
    files: Vec<Hash>,
}
impl SetSeal {
    pub(crate) fn secret(&self) -> Result<Secret> {
        self.secret.as_ref().map(|s| s.0.clone()).ok_or_else(|| no("its structure is hidden, but that of its set is not"))
    }
    /// `file`: the lookup file, encrypted when the structure of the set is hidden. Its last record has to be a seal, and one of the keys, or the password, has to have made it.
    pub fn open(file: &[u8], keys: &[SealKey], password: Option<&Password>, least: u64, limits: &Limits) -> Result<Self> {
        let odd = || no("a damaged lookup file");
        let changed = |what: &str| no(format!("{what} changed since it was sealed"));
        need!(!keys.is_empty() || password.is_some(), no("the seal of a set means nothing without a key that is trusted"));
        let shut = if version(file) == 2 { Some(open_lookup(file, keys, password, limits)?) } else { None };
        let file = shut.as_ref().map_or(file, |s| &s.plain[..]);
        let Lookup { state, base, level, set, sha } = Lookup::read(file)?;
        let mut at = base.checked_add(repair_len(base, level)?).filter(|&a| a <= file.len() as u64).ok_or_else(odd)?;
        // the log: every record has one state more than the one before it, and a CRC that goes on from that one's. The seal is alone in the last of them
        let (mut now, mut crc, mut chain, mut last) = (state, u32_at(&sha, 0)?, [0; 32], None);
        while let Ok(h) = slice(file, at, RECORD_HEAD) {
            let full = RECORD_HEAD.checked_add(u64_at(h, 24)?).ok_or_else(odd)?;
            let Ok(r) = slice(file, at, full) else { break };
            if &h[..4] != b"PLOG" || full % 8 != 0 || crc32(crc, &r[8..]) != u32_at(h, 4)? {
                break;
            }
            let behind = at.checked_add(full).and_then(|a| a.checked_add(repair_len(full, level).ok()?)).filter(|&a| a <= file.len() as u64);
            let Some(behind) = behind else { break };
            now = now.checked_add(1).ok_or_else(odd)?;
            need!(u64_at(h, 8)? == now, odd());
            crc = u32_at(h, 4)?;
            last = Some((at, chain, &r[RECORD_HEAD as usize..]));
            chain = Sha256::new().chain_update(chain).chain_update(r).finalize().into();
            at = behind;
        }
        need!(at == file.len() as u64, no("something stands behind the last record of the lookup file"));
        let none = || no("the set has no seal, or it was changed after it was sealed");
        let (at, before, item) = last.ok_or_else(none)?;
        need!(slice(item, 0, 16).ok() == Some(&[0, 0, 0, 0, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0][..]), none());
        let n = u64_at(item, 16)?;
        need!(item.len() as u64 == ITEM_HEAD + up(n, 8)?, odd());
        zero(slice(item, ITEM_HEAD + n, up(n, 8)? - n)?, "PLOG")?;
        let b = Block::parts(slice(item, ITEM_HEAD, n)?.to_vec(), at, at, u64::MAX)?;
        let (proven_by, unknown) = b.prove(&Asked { keys, password, least, limits })?;
        let (st, list) = (b.statement()?, b.part(b.root)?);
        need!(st[16] == 4 && st[17] < 2 && st[18..24].iter().all(|&x| x == 0), no("made by a later version, or for something else"));
        need!((st[17] == 1) == shut.is_some(), no("the lookup file is not in the form in which it was sealed"));
        if let Some(s) = &shut {
            need!(b.slots()? == (&s.slots[..], s.count), no("the slots outside are not those that were sealed"));
            b.meant(s.receiver.as_deref())?;
        }
        b.own_parts()?;
        need!(sha256(list)[..] == st[128..160] && list.len() % LIST == 0, changed("the list of files was"));
        need!(sha[..] == st[96..128], changed("the lookup file was"));
        need!(before[..] == st[64..96] && u64_at(st, 40)? == at && set[..] == st[224..240] && u64_at(st, 240)?.checked_add(1) == Some(now) && u64_at(st, 248)? == 0, changed("the log of the lookup file was"));
        let seal = b.says(proven_by, unknown)?;
        need!(seal.number >= least, older(seal.number, least));
        Ok(SetSeal { seal, secret: shut.map(|s| Shared(s.secret)), files: list.chunks_exact(LIST).map(|x| hash_at(x, 8)).collect::<Result<_>>()? })
    }
}
/// What the first bytes of a lookup file `*.ptn.lku` say. `sha` stands for the whole base.
struct Lookup {
    state: u64,
    base: u64,
    level: u64,
    set: [u8; 16],
    sha: Hash,
}
impl Lookup {
    fn read(file: &[u8]) -> Result<Self> {
        let odd = || no("a damaged lookup file");
        let id = |at: u64| -> Result<[u8; 16]> { Ok(slice(file, at, 16)?.try_into().unwrap_or_default()) };
        if slice(file, 0, 16)? == b"vcol.ptn.lku\0\0\0\0" {
            need!(slice(file, 16, 5)? == b"v0001", no("a lookup file of a later version"));
            let base = u64_at(file, 64)?;
            need!(base >= LOOKUP_HEAD && base % 8 == 0, odd());
            let whole = slice(file, 0, base)?;
            let sha: Hash = Sha256::new().chain_update(&whole[..96]).chain_update([0; 32]).chain_update(&whole[128..]).finalize().into();
            need!(sha[..] == whole[96..128], odd());
            return Ok(Lookup { state: u64_at(file, 48)?, base, level: u64::from(u32_at(file, 140)?), set: id(32)?, sha });
        }
        let first = slice(file, 0, LOOKUP_DIR)?;
        need!(crate::prefix::lookup(first).is_ok(), no("not a lookup file, or of a later version"));
        let (dir, long, at, len) = (u64_at(file, 464)?, u64_at(file, 472)?, u64_at(file, 480)?, u64_at(file, 488)?);
        need!(dir == LOOKUP_DIR && long == u64::from(u32_at(file, 552)?) * 32 && at == dir + long, odd());
        let base = at.checked_add(len).filter(|b| b % 8 == 0).ok_or_else(odd)?;
        need!(sha256(slice(file, 512, at - 512)?)[..] == first[144..176] && sha256(slice(file, at, len)?)[..] == first[176..208], odd());
        Ok(Lookup { state: u64_at(file, 448)?, base, level: u64::from(u32_at(file, 564)?), set: id(512)?, sha: hash_at(file, 112)? })
    }
}
/// The header of a lookup file from before 2026-12-31.
const LOOKUP_HEAD: u64 = 144;
/// Where the directory begins in one of today.
const LOOKUP_DIR: u64 = 576;
const RECORD_HEAD: u64 = 32;
const ITEM_HEAD: u64 = 24;
const LIST: usize = 40;
/// Bytes of error correction behind a piece of `n` bytes of a lookup file (utils/partitions/lookups/parser.c, `plk_grid`).
fn repair_len(n: u64, level: u64) -> Result<u64> {
    // k2, m2, k3, n3
    let (small, t): (u64, [[u64; 4]; 2]) = match level {
        0 => return Ok(0),
        20 => (256 << 10, [[40, 24, 10, 32], [180, 75, 96, 255]]),
        50 => (64 << 10, [[21, 43, 6, 32], [110, 145, 72, 255]]),
        80 => (16 << 10, [[7, 57, 2, 32], [36, 219, 16, 255]]),
        _ => return Err(no("a lookup file with a level of error correction that is not known")),
    };
    need!(n > 0 && n <= 1 << 50, no("a damaged lookup file"));
    let [k2, m2, k3, n3] = t[usize::from(n > small)];
    let mut s = 64;
    while s < 256 && n.div_ceil(s * k2) > 224 {
        s *= 2;
    }
    let g = n.div_ceil(s * k2 * 224);
    let k1 = n.div_ceil(s * k2 * g);
    let m1 = (k1 * 6).div_ceil(100).max(2);
    let guide = 4 * k1 * k2 * g;
    let parts = guide.div_ceil(k3 * 448);
    need!(parts <= 65535, no("a damaged lookup file"));
    let content = up(guide.div_ceil(parts).div_ceil(k3), 8)?;
    Ok((g * k2 * m1 + g * m2 * (k1 + m1)) * (s + 8) + parts * n3 * (64 + content))
}
fn older(is: u64, least: u64) -> Error {
    no(format!("an older state: number {is}, wanted is {least} or higher"))
}

/// A block of the right form. Nothing in it is proven yet.
pub(crate) struct Block {
    /// Where the content ends, and the area of the seal begins.
    pub content: u64,
    /// Where the block begins.
    at: u64,
    bytes: Vec<u8>,
    slots: (u64, u64),
    proofs: (u64, u64),
    nproofs: u64,
    root: (u64, u64),
    attributes: Vec<(String, String)>,
    raw_attributes: (u64, u64),
}
/// A seal that was found right, and what the content of the file has to be.
pub(crate) struct Proven {
    pub seal: Seal,
    /// 1 a table, 2 a table with changes, 3 a database.
    pub kind: u8,
    /// Where the content ends, without a signature.
    pub last: u64,
    pub signature: Vec<u8>,
    /// SHA-256 of every piece of the content.
    pub pieces: Vec<Hash>,
    /// The list `HID5`, when the structure is hidden.
    pub hidden: Option<Vec<u8>>,
    /// The partition that was sealed, or zeros.
    part: Hash,
}
impl Proven {
    /// `header`: the first bytes of the content, as they are read.
    pub fn fits(&self, header: &[u8]) -> Result<()> {
        let right = self.part == [0; 32] || prefix::id(header) == Some(&self.part[..]);
        need!(right, no("it was sealed as another partition"));
        Ok(())
    }
}
/// Every byte of a content is in one of these pieces.
pub(crate) const PIECE: u64 = 1 << 20;
/// The hash of piece `k`: the first one without what changes in a header without a new seal (size, places of the repair bytes, salt), also when the structure is hidden.
pub(crate) fn piece_hash(k: usize, piece: &[u8]) -> Hash {
    if k > 0 { sha256(piece) } else { prefix::digest(piece) }
}
impl Block {
    fn part(&self, p: (u64, u64)) -> Result<&[u8]> {
        slice(&self.bytes, p.0, p.1)
    }
    pub fn statement(&self) -> Result<&[u8]> {
        slice(&self.bytes, 8, STATEMENT)
    }
    pub fn slots(&self) -> Result<(&[u8], u64)> {
        Ok((self.part(self.slots)?, self.bytes[7].into()))
    }
    /// Whether it says that the structure is encrypted.
    pub fn hides(&self) -> bool {
        self.bytes[25] & 1 != 0
    }
    /// The seal that ends a file of `end` bytes. `None`: it has none.
    pub fn find(end: u64, l: &Limits, read: &mut Read) -> Result<Option<Block>> {
        let odd = || no("the seal block is damaged or was changed");
        if end < TAIL_LEN {
            return Ok(None);
        }
        let t = read(end - TAIL_LEN, TAIL_LEN)?;
        if !t.ends_with(TAIL) {
            return Ok(None);
        }
        let (area, len) = (u64_at(&t, 0)?, u64::from(u32_at(&t, 12)?));
        need!(area % 8 == 0 && len % 8 == 0 && len >= FIXED + TAIL_LEN && len <= area && area < end, odd());
        Limits::check("the seal block", len, l.max_seal_bytes)?;
        let (content, at) = (end - area, end - len);
        let mut b = read(at, len)?;
        need!(b[len as usize - 24..] == t[..] && crc32(0, &b[..b.len() - 16]) == u32_at(&b, len - 16)?, odd());
        b.truncate((len - TAIL_LEN) as usize);
        need!(u64_at(&b, 48)? == content, odd());
        Self::parts(b, content, at, PAGE + ENTRY * MAX_ENTRIES).map(Some)
    }
    /// `b`: a block without its last 24 bytes.
    fn parts(b: Vec<u8>, content: u64, at: u64, most_root: u64) -> Result<Block> {
        let odd = || no("the seal block is damaged or was changed");
        need!(b.len() as u64 >= FIXED && slice(&b, 0, 6)? == b"SEL5\x01\0" && slice(&b, 8, 16)? == START, odd());
        need!(b[6] <= 8 && b[7] <= 8 && b[26..32].iter().all(|&x| x == 0), odd());
        let mut next = FIXED;
        let mut parts = [(0, 0); 4];
        for (k, most) in [MAX_ATTRIBUTES, 65536, 65536, most_root].into_iter().enumerate() {
            let n = u64::from(u32_at(&b, 264 + 4 * k as u64)?);
            need!(n <= most, odd());
            let full = up(n, 8)?;
            zero(slice(&b, next + n, full - n)?, "SEL5")?;
            parts[k] = (next, n);
            next += full;
        }
        need!(next == b.len() as u64, odd());
        let [raw_attributes, slots, proofs, root] = parts;
        let attributes = attributes(slice(&b, raw_attributes.0, raw_attributes.1)?).map_err(|_| odd())?;
        Slots::parse(slice(&b, slots.0, slots.1)?, b[7].into())?;
        Ok(Block { content, at, nproofs: b[6].into(), slots, proofs, root, attributes, raw_attributes, bytes: b })
    }
    /// Who has made it: at least one of those who are asked for, and every one of them who says so must be right. Empty: nobody was asked for.
    fn prove(&self, asked: &Asked) -> Result<(String, Vec<String>)> {
        let st = self.statement()?;
        let slots = Slots::parse(self.part(self.slots)?, self.bytes[7].into())?;
        let secret: Option<Secret> = if slots.for_keys() { None } else { slots.open(&[], asked.password, asked.limits)?.map(|s| s.0) };
        let (mut by, mut unknown, mut at) = (String::new(), Vec::new(), self.proofs.0);
        let odd = || no("a proof that makes no sense");
        for _ in 0..self.nproofs {
            let h = slice(&self.bytes, at, 40)?;
            let (kind, n) = (u16_at(h, 0)?, u64::from(u32_at(h, 4)?));
            let want = match kind { 1 => 32, 2 => 3309, 3 => 4627, _ => n };
            need!(u16_at(h, 2)? == 0 && n > 0 && n == want && at + 40 + n <= self.proofs.0 + self.proofs.1, odd());
            let sig = slice(&self.bytes, at + 40, n)?;
            zero(slice(&self.bytes, at + 40 + n, up(n, 8)? - n)?, "SEL5")?;
            at += 40 + up(n, 8)?;
            let id = &h[8..40];
            let (who, good) = match (&secret, asked.keys.iter().find(|k| k.is(kind, id))) {
                (Some(s), _) if kind == 1 => {
                    let key = hkdf(slice(st, 48, 16)?, s, &[b"vcol-seal-v1 mac"])?;
                    let mac = <Hmac<Sha256> as Mac>::new_from_slice(&key).map_err(|_| odd())?.chain_update(st);
                    ("password".to_string(), id.iter().all(|&x| x == 0) && mac.verify_slice(sig).is_ok())
                }
                (_, Some(k)) => (k.fingerprint(), k.verify(st, sig)),
                _ => {
                    unknown.push(if kind == 1 { "password".into() } else { hex(id) });
                    continue;
                }
            };
            need!(good, no(format!("the proof of {who} is wrong: the seal was changed")));
            if by.is_empty() {
                by = who;
            }
        }
        need!(at == self.proofs.0 + up(self.proofs.1, 8)?, odd());
        need!(!by.is_empty() || (asked.keys.is_empty() && asked.password.is_none()), no("none of the keys has sealed it"));
        Ok((by, unknown))
    }
    /// Names and slots are those of the statement.
    fn own_parts(&self) -> Result<()> {
        let st = self.statement()?;
        need!(or_zero(self.part(self.slots)?)[..] == st[160..192], no("a slot was changed since it was sealed"));
        need!(sha256(self.part(self.raw_attributes)?)[..] == st[192..224], no("the names in the seal were changed since it was sealed"));
        Ok(())
    }
    fn says(&self, proven_by: String, unknown: Vec<String>) -> Result<Seal> {
        let st = self.statement()?;
        let id = st[48..64].try_into().map_err(|_| no("the seal block is damaged or was changed"))?;
        Ok(Seal { number: u64_at(st, 24)?, time: u64_at(st, 32)? as i64, id, proven_by, unknown, attributes: self.attributes.clone() })
    }
    /// Everything but the content: the proof, what it is about, and the index, which names every byte of the content. `set`: the file belongs to it, and its seal is the proof.
    pub fn open(&self, asked: &Asked, set: Option<&SetSeal>, read: &mut Read) -> Result<Proven> {
        let changed = |what: &str| no(format!("{what} changed since it was sealed"));
        let st = self.statement()?;
        let seal = match set {
            Some(s) => {
                need!(s.files.contains(&sha256(st)), changed("this file is not one of those that were sealed with the set, or it was"));
                s.seal.clone()
            }
            None => {
                need!(st[17] & 2 == 0, no("its proof is in the lookup file of its set (*.ptn.lku), which has to be named too"));
                let (by, unknown) = self.prove(asked)?;
                self.says(by, unknown)?
            }
        };
        let hidden = st[17] & 1 != 0;
        need!(matches!(st[16], 1..=3) && st[17] < 4, no("made by a later version"));
        need!(set.map_or(true, |s| s.secret.is_some() == hidden), no("it is hidden and its set is not, or the other way round"));
        self.own_parts()?;
        need!(sha256(self.part(self.root)?)[..] == st[96..128], changed("the index was"));
        // a signature that stands behind the content
        let mut last = self.content;
        let tail = read(last.saturating_sub(24), last.min(24))?;
        let mut signature = Vec::new();
        if tail.ends_with(BLOCK_TAIL) {
            last -= block_len(&tail, last)?;
            signature = read(last, self.content - last)?;
        }
        need!(or_zero(&signature)[..] == st[128..160], changed("the signature was"));
        need!(last >= FOOTER_LEN && sha256(&read(last - FOOTER_LEN, FOOTER_LEN)?)[..] == st[64..96], changed("the end was"));
        need!(seal.number >= asked.least, older(seal.number, asked.least));

        let mut entries = self.index(asked.limits, read)?;
        let list = if hidden { entries.pop() } else { None };
        let mut at = 0;
        for e in &entries {
            need!(e.kind == 2 && e.off == at && e.more == 0 && e.len == PIECE.min(last - at), changed("the index was"));
            at += e.len;
        }
        need!(at == last, changed("the index was"));
        let hidden = match (hidden, list) {
            (false, _) => None,
            (true, Some(e)) if e.kind == 4 && e.more == 0 && self.holds(&e) => {
                Limits::check("the list of hidden pieces", e.len, asked.limits.max_section_bytes)?;
                let b = read(e.off, e.len)?;
                need!(sha256(&b) == e.hash, changed("the list of hidden pieces was"));
                Some(b)
            }
            _ => return Err(changed("the index was")),
        };
        Ok(Proven { seal, kind: st[16], last, signature, pieces: entries.into_iter().map(|e| e.hash).collect(), hidden, part: hash_at(st, 224)? })
    }
    /// The secret that opens a hidden structure.
    pub fn secret(&self, asked: &Asked) -> Result<Secret> {
        let slots = Slots::parse(self.part(self.slots)?, self.bytes[7].into())?;
        let (secret, receiver) = slots.open(asked.keys, asked.password, asked.limits)?.ok_or_else(|| no("its structure is hidden, and neither the password nor one of the keys opens it"))?;
        self.meant(receiver.as_deref())?;
        Ok(secret)
    }
    /// The owner of the private key that opened a slot is one of those for whom it was sealed.
    fn meant(&self, receiver: Option<&str>) -> Result<()> {
        if let Some(me) = receiver {
            let to = self.attributes.iter().find(|a| a.0 == "to").map_or("", |a| a.1.as_str());
            need!(to.split(',').any(|k| k == me), no("it was sealed for somebody else, who has passed it on"));
        }
        Ok(())
    }
    fn holds(&self, e: &Entry) -> bool {
        e.off >= self.content && e.off.checked_add(e.len).is_some_and(|z| z <= self.at)
    }
    /// The entries of the lowest pages, from the root down.
    fn index(&self, l: &Limits, read: &mut Read) -> Result<Vec<Entry>> {
        let odd = || no("a page of its index was changed");
        let mut now = Vec::new();
        page(self.part(self.root)?, &mut now)?;
        for _ in 1..LEVELS {
            if now[0].kind != 0 {
                return Ok(now);
            }
            let mut below = Vec::new();
            for e in &now {
                need!(e.kind == 0 && self.holds(e) && e.len <= PAGE + ENTRY * MAX_ENTRIES, odd());
                let b = read(e.off, e.len)?;
                need!(sha256(&b) == e.hash, odd());
                let first = below.len();
                page(&b, &mut below)?;
                let f: &Entry = &below[first];
                need!(if f.kind == 0 { f.more } else { f.off } == e.more, odd());
                Limits::check("the index", 32 * below.len() as u64, l.max_section_bytes)?;
            }
            now = below;
        }
        need!(now[0].kind != 0, odd());
        Ok(now)
    }
}
const LEVELS: usize = 6;
/// Appends the entries of a page.
fn page(b: &[u8], out: &mut Vec<Entry>) -> Result<()> {
    let odd = || no("a page of its index was changed");
    need!(b.len() as u64 >= PAGE + ENTRY && slice(b, 0, 6)? == b"SPG5\x01\0", odd());
    let n = u16_at(b, 6)?;
    need!((1..=MAX_ENTRIES).contains(&n) && b.len() as u64 == PAGE + ENTRY * n, odd());
    for k in 0..n {
        let x = slice(b, PAGE + ENTRY * k, ENTRY)?;
        let e = Entry { off: u64_at(x, 0)?, len: u64_at(x, 8)?, kind: u32_at(x, 16)?, more: u64_at(x, 24)?, hash: hash_at(x, 32)? };
        need!(u32_at(x, 20)? == 0 && e.len > 0 && out.last().map_or(true, |l| l.off < e.off), odd());
        out.push(e);
    }
    Ok(())
}
fn or_zero(b: &[u8]) -> Hash {
    if b.is_empty() { [0; 32] } else { sha256(b) }
}
struct Entry {
    off: u64,
    len: u64,
    kind: u32,
    more: u64,
    hash: Hash,
}

/// Whether the seal inside an encrypted file goes with its slots: the same ones, and the owner of the private key that opened it is one of those for whom it was sealed.
pub(crate) fn belongs(size: u64, slots: &[u8], count: u64, receiver: Option<&str>, l: &Limits, read: &mut Read) -> Result<()> {
    let b = Block::find(size, l, read)?.ok_or_else(|| no("there is no seal in it"))?;
    need!(b.slots()? == (slots, count), no("the slots outside are not those that were sealed"));
    b.meant(receiver)
}
