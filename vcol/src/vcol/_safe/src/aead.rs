//! Encrypted files, `.vcolx` (SPEC-SAFE 7): a wrapper of ChaCha20-Poly1305 frames around a finished file.
use crate::error::{need, Error, Result};
use crate::integrity::Hash;
use chacha20poly1305::aead::rand_core::RngCore;
use chacha20poly1305::aead::{Aead, KeyInit, OsRng, Payload};
use chacha20poly1305::{ChaCha20Poly1305, Key, Nonce};
use hkdf::Hkdf;
use sha2::Sha256;
use std::io::{Read, Seek, SeekFrom};

const HEAD: usize = 80;
const FRAME: usize = 1 << 16;
const TAG: usize = 16;
const START: &[u8; 16] = b"VCOLSEAL\x01\0\x01\x10\0\0\0\0";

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

/// The encrypted form of a file, with a new random salt.
pub fn seal(file: &[u8], secret: &[u8; 32]) -> Result<Vec<u8>> {
    need!(!file.is_empty(), no("an empty file"));
    let mut head = START.to_vec();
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
    cipher: ChaCha20Poly1305,
    head: Vec<u8>,
    frames: u64,
    size: u64,
    at: u64,
    now: Option<(u64, Vec<u8>)>,
}
impl<R: Read + Seek> Sealed<R> {
    pub fn open(mut from: R, secret: &[u8; 32]) -> Result<Self> {
        let len = from.seek(SeekFrom::End(0))?;
        let full = (FRAME + TAG) as u64;
        need!(len > (HEAD + TAG) as u64, no("too short"));
        let (body, mut head) = (len - HEAD as u64, vec![0; HEAD]);
        need!((body - 1) % full >= TAG as u64, no("a wrong length"));
        from.seek(SeekFrom::Start(0))?;
        from.read_exact(&mut head)?;
        need!(head.starts_with(START), no("not an encrypted vcol file, or of a version that is not known"));
        // both sides are derived from secrets of the caller: how long the comparison takes tells nothing that can be used
        need!(derive(secret, &head[16..48], b"vcol-seal-v1 check")?[..] == head[48..80], no("another key"));
        let frames = body.div_ceil(full);
        let cipher = cipher(secret, &head[16..48])?;
        let mut s = Sealed { from, cipher, head, frames, size: body - TAG as u64 * frames, at: 0, now: None };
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
            self.from.seek(SeekFrom::Start(HEAD as u64 + k * (FRAME + TAG) as u64))?;
            (&mut self.from).take((FRAME + TAG) as u64).read_to_end(&mut b)?;
            let plain = self.cipher.decrypt(&nonce(k, k + 1 == self.frames), Payload { msg: &b, aad: &self.head }).map_err(|_| no("a frame was changed"))?;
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
