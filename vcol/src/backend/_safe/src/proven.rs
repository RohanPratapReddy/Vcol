//! A file of any kind whose maker is known: decrypted, and its signature and its seal compared with every byte, in memory. That is all. Nobody has judged what is in it, for this reader does not
//! know what is packed: whoever unpacks it has to be locked in (`safe/box.c`).
use crate::error::{bad, need, unsupported, Error, Result};
use crate::format::*;
use crate::header::Footer;
use crate::integrity::{data_digest, hash, partition_digest, Hash, Sha256Fn, LEAF};
use crate::limits::Limits;
use crate::prefix;
use crate::reader::{each, OpenOptions};
use crate::repair;
use crate::seal::{Seal, PIECE, TAIL};
use crate::sign::{self, Signed};
use crate::through::{reveal, Checked};
use std::io::Cursor;

pub struct ProvenFile {
    bytes: Vec<u8>,
    signed: Option<Signed>,
    seal: Option<Seal>,
}
impl ProvenFile {
    /// `file`: all of it, decrypted if it was encrypted. With keys in the options one of them must have signed it, and with keys or a password for seals it must have a seal by one of them.
    pub fn open(file: Vec<u8>, options: &OpenOptions) -> Result<Self> {
        options.sane()?;
        Limits::check("the file", file.len() as u64, options.limits.max_file_bytes)?;
        let sha = options.sha256.unwrap_or(hash);
        let mut signed = match &options.signature {
            Some(text) => Some(sign::check_detached(text, &file, &options.keys, sha)?),
            None => None,
        };
        let (mut bytes, seal) = unsealed(file, options)?;
        if let Some(at) = sign::split(&bytes)? {
            let inside = signed_image(&bytes, at, options, sha)?;
            signed = signed.or(inside);
            bytes.truncate(at);
            prefix::resize(&mut bytes, at as u64);
        }
        need!(options.keys.is_empty() || signed.is_some(), Error::BadSignature { detail: "the file is not signed by a key that is trusted".into() });
        for (tail, what) in [(&FEC_TAIL[..], "an error correction block behind another one"), (&TAIL[..], "a seal behind a seal")] {
            need!(!bytes.ends_with(tail), unsupported(what));
        }
        Ok(ProvenFile { bytes, signed, seal })
    }
    /// The content, without repair bytes, signature and seal.
    pub fn bytes(&self) -> &[u8] {
        &self.bytes
    }
    pub fn signed(&self) -> Option<&Signed> {
        self.signed.as_ref()
    }
    pub fn seal(&self) -> Option<&Seal> {
        self.seal.as_ref()
    }
    /// 1 a table, 2 a file with many images.
    pub fn kind(&self) -> u8 {
        if self.bytes.ends_with(CONTAINER_TAIL) { 2 } else { 1 }
    }
}

/// Without repair bytes and seal; a signature block that stood before them is still there.
fn unsealed(mut file: Vec<u8>, options: &OpenOptions) -> Result<(Vec<u8>, Option<Seal>)> {
    if let Some((out, seal)) = reveal(&file, options)? {
        return Ok((out, Some(seal)));
    }
    let end = repair::whole(file.len() as u64, &mut repair::from(&file))?;
    file.truncate(end as usize);                                       // `end` is not more than its length
    let Some(b) = options.sealed(end, &mut repair::from(&file))? else {
        prefix::resize(&mut file, end);
        return Ok((file, None));
    };
    let mut p = b.open(&options.asked(), options.seal_set.as_deref(), &mut repair::from(&file))?;
    let mut c = Checked::new(Cursor::new(&file[..]), &b, &mut p, options)?;
    p.fits(c.piece(0)?)?;
    for k in 0..c.size().div_ceil(PIECE) {
        c.piece(k)?;
    }
    drop(c);
    file.truncate(slice(&file, 0, b.content)?.len());
    prefix::resize(&mut file, b.content);
    Ok((file, Some(p.seal)))
}

/// The signature block of `whole` begins at `at`. `None`: nobody who is trusted has signed it.
fn signed_image(whole: &[u8], at: usize, options: &OpenOptions, sha: Sha256Fn) -> Result<Option<Signed>> {
    let (image, block) = whole.split_at(at);
    let size = at as u64;
    let footer = slice(image, size.saturating_sub(FOOTER_LEN), FOOTER_LEN)?;
    let ft = Footer::parse(footer, size, &options.limits)?;
    let s = sign::check_block(block, slice(image, 0, ft.hlen)?, footer, size, &options.keys)?;
    if s.is_some() {
        covered(image, &ft, sha)?;
    }
    Ok(s)
}
/// The signature speaks for the header and the footer. Here: the digests in them are those of all the rest (SPEC 19.2.1), of an image with packed parts as well.
fn covered(image: &[u8], ft: &Footer, sha: Sha256Fn) -> Result<()> {
    let end = image.len() as u64 - FOOTER_LEN;
    let head = slice(image, 0, ft.hlen)?;
    let h = slice(head, prefix::image(head)? as u64, FIXED_HEADER_LEN)?;
    need!(slice(image, ft.hlen, FOOTER_LEN)? == slice(image, end, FOOTER_LEN)?, Error::FooterMismatch);
    let metadata = slice(image, ft.hlen + FOOTER_LEN, ft.dstart - ft.hlen - FOOTER_LEN)?;
    need!(sha(None, metadata)[..] == h[136..168], Error::DigestMismatch { region: "S5: metadata" });
    let master = slice(image, ft.master, ft.master_len)?;
    let master_sha = sha(None, master);
    need!(master_sha[..] == h[168..200], Error::DigestMismatch { region: "S5: master table" });
    let wrong = || Error::DigestMismatch { region: "S5: data" };
    if ft.version < 6 {
        need!(sha(None, slice(image, ft.dstart, end - ft.dstart)?)[..] == h[16..48], wrong());
        return Ok(());
    }
    let odd = || bad("master table", "it makes no sense");
    let (np, nm) = (u64::from(u32_at(master, 4)?), u64::from(u32_at(master, 8)?));
    need!(slice(master, 0, 4)? == b"MST5" && 36 + 80 * np + 64 * nm <= master.len() as u64, odd());
    let (area, area_len) = (u64_at(master, 16)?, u64_at(master, 24)?);
    need!(data_digest(slice(image, area, area_len)?, &master_sha, sha)[..] == h[16..48], wrong());
    // blocks and models have digests of their own, and what lies between them is zero
    let record = |k: u64| if k < np { slice(master, 32 + 80 * k, 80) } else { slice(master, 32 + 80 * np + 64 * (k - np), 64) };
    let mut spans = vec![(area, area_len)];
    for k in 0..np + nm {
        let r = record(k)?;
        spans.push((u64_at(r, 0)?, u64_at(r, 8)?));
    }
    spans.sort_unstable();
    let mut pos = ft.dstart;
    for (off, len) in spans.into_iter().chain([(ft.master, 0)]) {
        need!(off >= pos, odd());
        zero(slice(image, pos, off - pos)?, "the space between two parts")?;
        pos = off.checked_add(len).ok_or_else(odd)?;
    }
    each((np + nm) as usize, 8, |k| {
        let r = record(k as u64)?;
        let b = slice(image, u64_at(r, 0)?, u64_at(r, 8)?)?;
        let right = if (k as u64) < np { partition(b, r, sha)? == hash_at(r, 48)? } else { sha(LEAF, b) == hash_at(r, 32)? };
        need!(right, wrong());
        Ok(())
    })
}
/// The digest of a block, `r` being its record.
fn partition(b: &[u8], r: &[u8], sha: Sha256Fn) -> Result<Hash> {
    let odd = || bad("chunk table", "it makes no sense");
    let (chunks, ow, su, table, blobs) = (u64::from(u32_at(r, 16)?), u64::from(r[20] & 15), r[20] >> 4, u64::from(u32_at(r, 36)?), u64_at(r, 40)?);
    let (group, node) = (r[21] >> 3, 8 + 256 * (ow + u64::from(r[21] & 1)));
    need!(chunks > 0 && (1..=8).contains(&ow) && su <= 6 && (group == 0 || chunks > 1 << (group - 1)), odd());
    let start = |q: u64| -> Result<u64> {
        let (n, j) = (table + (q >> 8) * node, q & 255);
        let more = if j > 0 { num(b, n + 8 + (j - 1) * ow, ow)?.checked_mul(1 << su) } else { Some(0) };
        more.and_then(|m| u64_at(b, n).ok()?.checked_add(m)?.checked_add(blobs)).ok_or_else(odd)
    };
    need!(start(0)? == blobs, odd());
    let mut all = vec![sha(LEAF, slice(b, 0, blobs)?)];
    let (groups, mut from) = (chunks.div_ceil(1 << group), blobs);
    for g in 1..=groups {
        let to = if g < groups { start(g << group)? } else { b.len() as u64 };
        need!(to >= from, odd());
        all.push(sha(LEAF, slice(b, from, to - from)?));
        from = to;
    }
    Ok(partition_digest(&all, sha))
}
