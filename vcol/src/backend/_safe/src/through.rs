//! Reading a file through its seal: no byte of a piece of 1 MiB comes out before the whole piece was compared with the index, and what is hidden in it is decrypted after that, in memory.
use crate::error::{need, unsupported, Error, Result};
use crate::format::{is_zero, slice, u32_at, u64_at, IDENT_LEN};
use crate::integrity::Hash;
use crate::keys::{hkdf, no, Secret};
use crate::reader::OpenOptions;
use crate::prefix;
use crate::repair;
use crate::seal::{piece_hash, Block, Proven, Seal, PIECE};
use chacha20poly1305::aead::{Aead, KeyInit, Payload};
use chacha20poly1305::{ChaCha20Poly1305, Key, Nonce};
use std::io::{Read, Seek, SeekFrom};
use std::sync::Mutex;
use zeroize::Zeroizing;

/// Pieces that are kept.
const HELD: usize = 32;
const HID_HEAD: u64 = 56;
const HID_ONE: u64 = 32;
/// The first 256 bytes as they were, encrypted, and their tag.
/// The tag behind the first bytes of the file as they were.
const HID_TAG: u64 = 16;

/// What opens the hidden regions.
struct Hidden {
    cipher: ChaCha20Poly1305,
    /// The digest of the first bytes that everybody can read, which every region is bound to, and those bytes as they were.
    first: Hash,
    own: Vec<u8>,
    /// Offset, length and where the tag stands in `list`; by offset, each of them in one piece.
    regions: Vec<(u64, u64, u64)>,
    list: Vec<u8>,
}
impl Hidden {
    fn new(list: Vec<u8>, secret: &Secret, shown: &[u8], last: u64) -> Result<Self> {
        let odd = || no("the list of hidden pieces makes no sense");
        // form 2: the file has an identity, and outside stands another uid
        let first = match slice(&list, 0, 8)? {
            b"HID5\x01\0\0\0" => prefix::LEN as u64,
            b"HID5\x02\0\0\0" => (prefix::LEN + IDENT_LEN) as u64,
            _ => return Err(odd()),
        };
        need!(is_zero(slice(&list, 12, 12)?), odd());
        let n = u64::from(u32_at(&list, 8)?);
        need!(n > 0 && list.len() as u64 == HID_HEAD + HID_ONE * n + first + HID_TAG, odd());
        let (mut regions, mut at) = (Vec::with_capacity(n as usize), first);
        for k in 0..n {
            let x = HID_HEAD + HID_ONE * k;
            let (off, len) = (u64_at(&list, x)?, u64_at(&list, x + 8)?);
            need!(off >= at && off <= last && len > 0 && len <= last - off && off / PIECE == (off + len - 1) / PIECE, odd());
            regions.push((off, len, x + 16));
            at = off + len;
        }
        let key = hkdf(slice(&list, 24, 32)?, secret, &[b"vcol-seal-v1 structure"])?;
        let mut h = Hidden { cipher: ChaCha20Poly1305::new(Key::from_slice(&key)), first: prefix::digest(slice(shown, 0, prefix::alone(shown)? as u64)?), own: Vec::new(), regions, list };
        need!(prefix::encrypted(shown) == 1, odd());
        let own = h.region(n, 0, first, slice(&h.list, HID_HEAD + HID_ONE * n, first + HID_TAG)?)?.to_vec();
        need!(prefix::is(&own) && prefix::encrypted(&own) == 0 && prefix::more(&own) == prefix::more(shown) && (first > prefix::LEN as u64) == (prefix::more(&own) == IDENT_LEN), odd());
        h.own = own;
        Ok(h)
    }
    /// `msg`: region `k`, encrypted, and its tag.
    fn region(&self, k: u64, off: u64, len: u64, msg: &[u8]) -> Result<Zeroizing<Vec<u8>>> {
        let mut aad = [k.to_le_bytes(), off.to_le_bytes(), len.to_le_bytes()].concat();
        aad.extend(self.first);
        let mut nonce = [0; 12];
        nonce[..8].copy_from_slice(&k.to_le_bytes());
        let plain = self.cipher.decrypt(&Nonce::from(nonce), Payload { msg, aad: &aad }).map_err(|_| no("a hidden piece was changed since it was sealed"))?;
        need!(plain.len() as u64 == len, no("a hidden piece was changed since it was sealed"));
        Ok(Zeroizing::new(plain))
    }
    /// Decrypts what is hidden in the piece that begins at `at`.
    fn open(&self, at: u64, piece: &mut [u8]) -> Result<()> {
        let changed = || no("a hidden piece was changed since it was sealed");
        let from = self.regions.partition_point(|r| r.0 < at);
        for (k, &(off, len, tag)) in self.regions.iter().enumerate().skip(from).take_while(|(_, r)| r.0 < at + PIECE) {
            let place = piece.get_mut((off - at) as usize..(off - at + len) as usize).ok_or_else(changed)?;
            let msg = [&place[..], slice(&self.list, tag, 16)?].concat();
            place.copy_from_slice(&self.region(k as u64, off, len, &msg)?);
        }
        if at == 0 {
            piece.get_mut(..self.own.len()).ok_or_else(changed)?.copy_from_slice(&self.own);
        }
        Ok(())
    }
}

struct Held {
    piece: u64,
    used: u64,
    bytes: Zeroizing<Vec<u8>>,
}
/// The content of a sealed file, without a signature behind it.
pub(crate) struct Checked<R> {
    from: R,
    size: u64,
    pieces: Vec<Hash>,
    hidden: Option<Hidden>,
    held: Vec<Held>,
    clock: u64,
    at: u64,
}
impl<R: Read + Seek> Checked<R> {
    /// `p`: what `b` was found to say, whose pieces and list of hidden regions go over.
    pub fn new(mut from: R, b: &Block, p: &mut Proven, options: &OpenOptions) -> Result<Self> {
        let hidden = match p.hidden.take() {
            None => None,
            Some(list) => {
                let secret = match options.seal_set.as_ref() {
                    Some(s) => s.secret()?,
                    None => b.secret(&options.asked())?,
                };
                let first = bytes(&mut from, 0, p.last.min((prefix::LEN + IDENT_LEN) as u64))?;
                Some(Hidden::new(list, &secret, &first, p.last)?)
            }
        };
        Ok(Checked { from, size: p.last, pieces: std::mem::take(&mut p.pieces), hidden, held: Vec::new(), clock: 0, at: 0 })
    }
    pub fn size(&self) -> u64 {
        self.size
    }
    /// Piece `k`, compared and readable.
    pub fn piece(&mut self, k: u64) -> Result<&[u8]> {
        self.clock += 1;
        let clock = self.clock;
        let place = match self.held.iter().position(|h| h.piece == k) {
            Some(i) => i,
            None => {
                let at = k * PIECE;
                need!(at < self.size, no("outside of the content"));
                let mut b = Zeroizing::new(bytes(&mut self.from, at, PIECE.min(self.size - at))?);
                let want = usize::try_from(k).ok().and_then(|k| self.pieces.get(k)).ok_or_else(|| no("outside of the index"))?;
                need!(piece_hash(k as usize, &b) == *want, no(format!("something between byte {at} and byte {} was changed since it was sealed", at + b.len() as u64)));
                if let Some(h) = &self.hidden {
                    h.open(at, &mut b)?;
                }
                if k == 0 {
                    prefix::resize(&mut b, self.size);                 // without what stood behind it
                }
                let h = Held { piece: k, used: clock, bytes: b };
                if self.held.len() < HELD {
                    self.held.push(h);
                    self.held.len() - 1
                } else {
                    let i = self.held.iter().enumerate().min_by_key(|(_, h)| h.used).map_or(0, |(i, _)| i);
                    self.held[i] = h;
                    i
                }
            }
        };
        self.held[place].used = clock;
        Ok(&self.held[place].bytes)
    }
}
fn bytes<R: Read + Seek>(r: &mut R, off: u64, len: u64) -> Result<Vec<u8>> {
    r.seek(SeekFrom::Start(off))?;
    let mut b = Vec::with_capacity(len.min(PIECE) as usize);
    r.take(len).read_to_end(&mut b)?;
    need!(b.len() as u64 == len, Error::Truncated { needed: len, available: b.len() as u64 });
    Ok(b)
}
impl<R: Read + Seek> Read for Checked<R> {
    fn read(&mut self, out: &mut [u8]) -> std::io::Result<usize> {
        if self.at >= self.size || out.is_empty() {
            return Ok(0);
        }
        let (k, skip) = (self.at / PIECE, (self.at % PIECE) as usize);
        let b = self.piece(k).map_err(|e| std::io::Error::new(std::io::ErrorKind::InvalidData, e.to_string()))?;
        let b = b.get(skip..).unwrap_or(&[]);
        let n = b.len().min(out.len());
        out[..n].copy_from_slice(&b[..n]);
        self.at += n as u64;
        Ok(n)
    }
}
impl<R: Read + Seek> Seek for Checked<R> {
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

/// The readable content of a file in memory whose structure is hidden, with a signature that stands behind it, and its seal. `None`: nothing in it is hidden.
pub(crate) fn reveal(file: &[u8], options: &OpenOptions) -> Result<Option<(Vec<u8>, Seal)>> {
    let end = repair::whole(file.len() as u64, &mut repair::from(file))?;
    let file = slice(file, 0, end)?;
    let mut read = repair::from(file);
    let Some(b) = options.sealed(file.len() as u64, &mut read)?.filter(Block::hides) else { return Ok(None) };
    let mut p = b.open(&options.asked(), options.seal_set.as_deref(), &mut read)?;
    let mut c = Checked::new(std::io::Cursor::new(file), &b, &mut p, options)?;
    let mut out = Vec::new();
    out.try_reserve_exact(usize::try_from(b.content).unwrap_or(usize::MAX)).map_err(|_| Error::LimitExceeded { limit: "memory", value: b.content, max: 0 })?;
    for k in 0..c.size().div_ceil(PIECE) {
        out.extend_from_slice(c.piece(k)?);
    }
    p.fits(&out)?;
    out.extend_from_slice(&p.signature);
    let size = out.len() as u64;
    prefix::resize(&mut out, size);
    Ok(Some((out, p.seal)))
}

/// Any file that somebody who is trusted has sealed: a table of any kind, one with changes, a database, an archive. Every byte that comes out of it is the one that was sealed.
///
/// That is all that is known. Only a [`crate::SafeFile`], [`crate::PartsFile`] or [`crate::SafeBox`] says that a file is also harmless for whoever reads it: here the one who sealed it is trusted with that. So a key or
/// a password has to be given.
pub struct SealedFile<R> {
    from: Mutex<Checked<R>>,
    size: u64,
    kind: u8,
    seal: Seal,
}
impl<R: Read + Seek> SealedFile<R> {
    pub fn open_from(mut from: R, options: &OpenOptions) -> Result<Self> {
        need!(options.asks() || options.seal_set.is_some(), no("whom shall it be sealed by? A key or a password is needed"));
        need!(options.keys.is_empty() && options.signature.is_none(), unsupported("signatures are looked at in safe files only"));
        let all = from.seek(SeekFrom::End(0))?;
        let mut read = |off: u64, len: u64| bytes(&mut from, off, len);
        let end = repair::whole(all, &mut read)?;
        let b = options.sealed(end, &mut read)?.ok_or(Error::NotSealed)?;
        let mut p = b.open(&options.asked(), options.seal_set.as_deref(), &mut read)?;
        need!(!p.seal.proven_by.is_empty(), no("nobody who is trusted has sealed it"));
        let mut c = Checked::new(from, &b, &mut p, options)?;
        p.fits(c.piece(0)?)?;
        Ok(SealedFile { size: c.size(), from: Mutex::new(c), kind: p.kind, seal: p.seal })
    }
    /// Bytes of the content.
    pub fn size(&self) -> u64 {
        self.size
    }
    /// 1 a table, 2 a table with changes, 3 a database or an archive.
    pub fn kind(&self) -> u8 {
        self.kind
    }
    pub fn seal(&self) -> &Seal {
        &self.seal
    }
    /// Bytes from `off` on, compared before they come out.
    pub fn read_at(&self, off: u64, mut out: &mut [u8]) -> Result<()> {
        need!(off.checked_add(out.len() as u64).is_some_and(|e| e <= self.size), no("outside of the content"));
        let (mut c, mut at) = (self.from.lock().unwrap_or_else(|x| x.into_inner()), off);
        while !out.is_empty() {
            let b = c.piece(at / PIECE)?.get((at % PIECE) as usize..).unwrap_or(&[]);
            let n = b.len().min(out.len());
            need!(n > 0, no("outside of the content"));
            out[..n].copy_from_slice(&b[..n]);
            out = &mut out[n..];
            at += n as u64;
        }
        Ok(())
    }
    /// Compares all of it.
    pub fn check_all(&self) -> Result<()> {
        let mut c = self.from.lock().unwrap_or_else(|x| x.into_inner());
        (0..self.size.div_ceil(PIECE)).try_for_each(|k| c.piece(k).map(|_| ()))
    }
}
