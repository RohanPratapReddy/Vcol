//! Encrypted files, `.vcolx`: a wrapper of frames around a finished file. Version 1 (SPEC-SAFE 7) has a secret of 32 bytes; version 2 (.dmp/.seal/seal-design.md 13) slots for passwords
//! and keys, ChaCha20-Poly1305 or AES-256-GCM, and a seal inside.
use crate::error::{need, Error, Result};
use crate::format::{is_zero, slice, u32_at};
use crate::integrity::{sha256, Hash};
use crate::keys::{hkdf as derive_2, Password, SealKey, Secret, Slots, MAX_SLOTS};
use crate::limits::Limits;
use crate::prefix;
use crate::seal::belongs;
use aes_gcm::Aes256Gcm;
use chacha20poly1305::aead::rand_core::RngCore;
use chacha20poly1305::aead::{Aead, KeyInit, OsRng, Payload};
use chacha20poly1305::{ChaCha20Poly1305, Key, Nonce};
use hkdf::Hkdf;
use sha2::Sha256;
use std::io::{Read, Seek, SeekFrom};

const AT: usize = prefix::LEN;                                         // the first bytes of every Vcol file stand before it
const HEAD: usize = AT + 80;
const FRAME: usize = 1 << 16;
const TAG: usize = 16;
const START: &[u8; 16] = b"VCOLSEAL\x01\0\x01\x10\0\0\0\0";
/// Version 2: the head without its slots, the longest one with them, and how many frames one key is used for.
const HEAD_2: usize = 88;
const MAX_HEAD_2: u64 = 65536 + 88;
const START_2: &[u8; 10] = b"VCOLSEAL\x02\0";
const FRAMES_OF_KEY: u64 = 1 << 20;

fn no(detail: &str) -> Error {
    Error::AeadError { detail: detail.into() }
}
fn derive(secret: &[u8; 32], salt: &[u8], what: &[u8]) -> Result<Hash> {
    let mut k = [0; 32];
    Hkdf::<Sha256>::new(Some(salt), secret).expand(what, &mut k).map_err(|_| no("no key"))?;
    Ok(k)
}
fn cipher(secret: &[u8; 32], salt: &[u8]) -> Result<ChaCha20Poly1305> {
    Ok(ChaCha20Poly1305::new(Key::from_slice(&derive(secret, salt, b"vcol-seal-v1 data")?)))
}
fn nonce(frame: u64, last: bool) -> Nonce {
    let mut n = [0; 12];
    n[..8].copy_from_slice(&frame.to_le_bytes());
    n[8] = last.into();
    n.into()
}

/// The first bytes of an encrypted file of `len` bytes: that it is one, its size and their digest.
fn outside(first: &[u8], len: u64) -> Result<()> {
    need!(prefix::is(first) && prefix::encrypted(first) == 3, no("not an encrypted vcol file, or of a version that is not known"));
    prefix::alone(first)?;
    prefix::fits(first, len, None)
}

/// The encrypted form of a file, with a new random salt.
pub fn seal(file: &[u8], secret: &[u8; 32]) -> Result<Vec<u8>> {
    need!(!file.is_empty(), no("an empty file"));
    let frames = file.len().div_ceil(FRAME);
    let mut head = prefix::sealed(file, (HEAD + file.len() + TAG * frames) as u64);
    head.extend(START);
    let mut salt = [0; 32];
    OsRng.fill_bytes(&mut salt);
    head.extend(salt);
    head.extend(derive(secret, &salt, b"vcol-seal-v1 check")?);
    let c = cipher(secret, &salt)?;
    let mut out = head.clone();
    let last = (file.len() - 1) / FRAME;
    for (k, msg) in file.chunks(FRAME).enumerate() {
        out.extend(c.encrypt(&nonce(k as u64, k == last), Payload { msg, aad: &head }).map_err(|_| no("cannot encrypt"))?);
    }
    Ok(out)
}

/// An encrypted file as a readable one: frames are decrypted when they are read, and nothing comes out of a frame whose tag is wrong.
/// Give it to `PartsFile::open_from`, or read it whole for `SafeFile::open_buf`.
pub struct Sealed<R> {
    from: R,
    keys: Keys,
    /// Where the frames begin, and what every one of them is bound to.
    start: u64,
    aad: Vec<u8>,
    frames: u64,
    size: u64,
    at: u64,
    now: Option<(u64, Vec<u8>)>,
}
enum Keys {
    One(ChaCha20Poly1305),
    Many { aes: bool, secret: Secret, salt: [u8; 32], now: Option<(u64, Cipher2)> },
}
enum Cipher2 {
    ChaCha(ChaCha20Poly1305),
    Aes(Box<Aes256Gcm>),
}
impl Keys {
    fn decrypt(&mut self, k: u64, last: bool, msg: &[u8], aad: &[u8]) -> Result<Vec<u8>> {
        let (n, p) = (nonce(k, last), Payload { msg, aad });
        let bad = |_| no("a frame was changed");
        match self {
            Keys::One(c) => c.decrypt(&n, p).map_err(bad),
            Keys::Many { aes, secret, salt, now } => {
                let j = k / FRAMES_OF_KEY;
                if !matches!(now, Some((at, _)) if *at == j) {
                    let key = derive_2(&salt[..], secret, &[b"vcol-seal-v2 data", &[if *aes { 2 } else { 1 }], &j.to_le_bytes()])?;
                    let key = Key::from_slice(&key);                   // 32 bytes for both ciphers
                    *now = Some((j, if *aes { Cipher2::Aes(Box::new(Aes256Gcm::new(key))) } else { Cipher2::ChaCha(ChaCha20Poly1305::new(key)) }));
                }
                match now {
                    Some((_, Cipher2::ChaCha(c))) => c.decrypt(&n, p).map_err(bad),
                    Some((_, Cipher2::Aes(c))) => c.decrypt(&n, p).map_err(bad),
                    None => Err(no("no key")),
                }
            }
        }
    }
}
/// The lookup file of a set whose structure is hidden, and what opened it.
pub(crate) struct Lookup {
    pub plain: Vec<u8>,
    pub secret: Secret,
    pub slots: Vec<u8>,
    pub count: u64,
    /// The fingerprint of the private key that opened it.
    pub receiver: Option<String>,
}
/// Nothing about it is proven yet: its seal stands inside, and whether that goes with these slots is for the caller to look at.
pub(crate) fn open_lookup(file: &[u8], keys: &[SealKey], password: Option<&Password>, limits: &Limits) -> Result<Lookup> {
    let (mut s, slots, count, receiver) = Sealed::start(std::io::Cursor::new(file), keys, password, limits)?;
    let Keys::Many { secret, .. } = &s.keys else { return Err(no("no key")) };
    let secret = secret.clone();
    let mut plain = Vec::new();
    s.read_to_end(&mut plain)?;
    need!(plain.len() as u64 == s.size, no("a wrong length"));
    Ok(Lookup { plain, secret, slots, count, receiver })
}
/// How many bytes [`version`] has to see.
pub const START_LEN: usize = AT + 16;
/// Which kind of encrypted file it is: 1, 2, or 0 for none.
pub fn version(start: &[u8]) -> u8 {
    let Some(x) = start.get(AT..).filter(|_| prefix::is(start) && prefix::encrypted(start) == 3) else { return 0 };
    if x.starts_with(START_2) { 2 } else { u8::from(x.starts_with(START)) }
}
impl<R: Read + Seek> Sealed<R> {
    /// Version 2: with a private key that has a slot, or a password. The seal inside must go with it: the same slots, sealed for this key. Who made the seal is what
    /// `PartsFile::open_from` or `SafeFile::open_buf` finds out afterwards, with the same or other keys.
    pub fn open_with(from: R, keys: &[SealKey], password: Option<&Password>, limits: &Limits) -> Result<Self> {
        let (mut s, slots, count, receiver) = Self::start(from, keys, password, limits)?;
        let size = s.size;
        belongs(size, &slots, count, receiver.as_deref(), limits, &mut |off, n| {
            need!(off.checked_add(n).is_some_and(|e| e <= size) && n <= limits.max_seal_bytes, no("a wrong length"));
            let mut b = vec![0; n as usize];
            s.seek(SeekFrom::Start(off))?;
            s.read_exact(&mut b)?;
            Ok(b)
        })?;
        s.at = 0;
        Ok(s)
    }
    /// Its slots, how many they are, and the fingerprint of the private key that opened one of them.
    fn start(mut from: R, keys: &[SealKey], password: Option<&Password>, limits: &Limits) -> Result<(Self, Vec<u8>, u64, Option<String>)> {
        let len = from.seek(SeekFrom::End(0))?;
        let full = (FRAME + TAG) as u64;
        need!(len > (AT + HEAD_2 + TAG) as u64, no("too short"));
        from.seek(SeekFrom::Start(0))?;
        let mut first = vec![0; AT];
        from.read_exact(&mut first)?;
        outside(&first, len)?;
        let mut head = vec![0; HEAD_2];
        from.read_exact(&mut head)?;
        need!(head.starts_with(START_2), no("not an encrypted vcol file of version 2"));
        let (start, count) = (u64::from(u32_at(&head, 12)?), u64::from(u32_at(&head, 80)?));
        need!(matches!(head[10], 1 | 2) && head[11] == 16 && start % 8 == 0 && start > HEAD_2 as u64 && start <= MAX_HEAD_2 && (1..=MAX_SLOTS).contains(&count) && is_zero(&head[84..88]), no("a head that makes no sense"));
        let start = start + AT as u64;
        need!(len > start + TAG as u64 && (len - start - 1) % full >= TAG as u64, no("a wrong length"));
        head.resize(start as usize - AT, 0);
        from.read_exact(&mut head[HEAD_2..])?;
        let slots = Slots::parse(&head[HEAD_2..], count)?;
        let (secret, receiver) = slots.open(keys, password, limits)?.ok_or_else(|| no("neither the password nor one of the keys opens it"))?;
        let mut salt = [0; 32];
        salt.copy_from_slice(slice(&head, 16, 32)?);
        need!(derive_2(&salt, &secret, &[b"vcol-seal-v1 check"])?[..] == head[48..80], no("it was changed"));
        let body = len - start;
        let frames = body.div_ceil(full);
        let keys = Keys::Many { aes: head[10] == 2, secret, salt, now: None };
        let mut s = Sealed { from, keys, start, aad: sha256(&[&first[..], &head[..]].concat()).to_vec(), frames, size: body - TAG as u64 * frames, at: 0, now: None };
        s.frame(frames - 1)?;                                          // proves the length
        Ok((s, head.split_off(HEAD_2), count, receiver))
    }
    /// Version 1.
    pub fn open(mut from: R, secret: &[u8; 32]) -> Result<Self> {
        let len = from.seek(SeekFrom::End(0))?;
        let full = (FRAME + TAG) as u64;
        need!(len > (HEAD + TAG) as u64, no("too short"));
        let (body, mut head) = (len - HEAD as u64, vec![0; HEAD]);
        need!((body - 1) % full >= TAG as u64, no("a wrong length"));
        from.seek(SeekFrom::Start(0))?;
        from.read_exact(&mut head)?;
        outside(&head, len)?;
        need!(head[AT..].starts_with(START), no("not an encrypted vcol file, or of a version that is not known"));
        // both sides are derived from secrets of the caller: how long the comparison takes tells nothing that can be used
        need!(derive(secret, &head[AT + 16..AT + 48], b"vcol-seal-v1 check")?[..] == head[AT + 48..HEAD], no("another key"));
        let frames = body.div_ceil(full);
        let cipher = cipher(secret, &head[AT + 16..AT + 48])?;
        let mut s = Sealed { from, keys: Keys::One(cipher), start: HEAD as u64, aad: head, frames, size: body - TAG as u64 * frames, at: 0, now: None };
        s.frame(frames - 1)?;                                          // proves the length
        Ok(s)
    }
    /// Bytes of the file inside.
    pub fn size(&self) -> u64 {
        self.size
    }
    fn frame(&mut self, k: u64) -> Result<&[u8]> {
        if !matches!(&self.now, Some((n, _)) if *n == k) {
            self.now = None;
            let mut b = Vec::with_capacity(FRAME + TAG);
            self.from.seek(SeekFrom::Start(self.start + k * (FRAME + TAG) as u64))?;
            (&mut self.from).take((FRAME + TAG) as u64).read_to_end(&mut b)?;
            let plain = self.keys.decrypt(k, k + 1 == self.frames, &b, &self.aad)?;
            self.now = Some((k, plain));
        }
        Ok(self.now.as_ref().map_or(&[], |n| &n.1))
    }
}
impl<R: Read + Seek> Read for Sealed<R> {
    fn read(&mut self, out: &mut [u8]) -> std::io::Result<usize> {
        if self.at >= self.size || out.is_empty() {
            return Ok(0);
        }
        let (k, skip) = (self.at / FRAME as u64, (self.at % FRAME as u64) as usize);
        let b = self.frame(k).map_err(|e| std::io::Error::new(std::io::ErrorKind::InvalidData, e.to_string()))?;
        let b = b.get(skip..).unwrap_or(&[]);
        let n = b.len().min(out.len());
        out[..n].copy_from_slice(&b[..n]);
        self.at += n as u64;
        Ok(n)
    }
}
impl<R: Read + Seek> Seek for Sealed<R> {
    fn seek(&mut self, to: SeekFrom) -> std::io::Result<u64> {
        let at = match to {
            SeekFrom::Start(n) => Some(n),
            SeekFrom::End(d) => self.size.checked_add_signed(d),
            SeekFrom::Current(d) => self.at.checked_add_signed(d),
        };
        self.at = at.ok_or_else(|| std::io::Error::new(std::io::ErrorKind::InvalidInput, "a place before the start"))?;
        Ok(self.at)
    }
}
