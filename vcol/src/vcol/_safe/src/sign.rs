//! Ed25519 signatures: detached files (`vcol-signature 1`, as `w5_sign` writes them) and the block `SIG5` behind an image (SPEC-SAFE 6).
//! Both name a key by the SHA-256 of its 32 bytes only, so the caller must have the key itself.
use crate::error::{need, Error, Result};
use crate::format::{slice, u16_at, u32_at, u64_at, up, zero, SALT_AT, STAMP_LEN};
use crate::integrity::{crc32, sha256, Sha256Fn};
use ed25519_dalek::{Signature, VerifyingKey};

pub const BLOCK_TAIL: &[u8; 8] = b"5GIS5GIS";
pub const MAX_DETACHED: u64 = 4096;
const MAX_ATTRIBUTES: u64 = 4096;
const MAX_SIGNATURES: u64 = 8;

fn no(detail: impl Into<String>) -> Error {
    Error::BadSignature { detail: detail.into() }
}
pub fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}
fn unhex(s: &[u8]) -> Option<Vec<u8>> {
    let d = |c: u8| (c as char).to_digit(16);
    (s.len() % 2 == 0).then(|| s.chunks_exact(2).map(|p| Some((d(p[0])? << 4 | d(p[1])?) as u8)).collect())?
}
/// Base64 with its padding and nothing else: one text for each value.
fn base64(s: &[u8]) -> Option<Vec<u8>> {
    if s.len() % 4 != 0 {
        return None;
    }
    let pad = s.iter().rev().take(2).take_while(|&&c| c == b'=').count();
    let (mut out, mut v, mut bits) = (Vec::new(), 0u32, 0);
    for &c in &s[..s.len() - pad] {
        let x = match c {
            b'A'..=b'Z' => c - b'A',
            b'a'..=b'z' => c - b'a' + 26,
            b'0'..=b'9' => c - b'0' + 52,
            b'+' => 62,
            b'/' => 63,
            _ => return None,
        };
        v = v << 6 | u32::from(x);
        bits += 6;
        if bits >= 8 {
            bits -= 8;
            out.push((v >> bits) as u8);
            v &= (1 << bits) - 1;
        }
    }
    (v == 0).then_some(out)
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PublicKey(VerifyingKey);
impl PublicKey {
    pub fn from_bytes(raw: &[u8; 32]) -> Result<Self> {
        let k = VerifyingKey::from_bytes(raw).map_err(|_| no("not a public key"))?;
        need!(!k.is_weak(), no("a weak public key"));
        Ok(PublicKey(k))
    }
    /// A public key file as `w5_keygen` and OpenSSL write it.
    pub fn from_pem(text: &str) -> Result<Self> {
        let body = text.trim().strip_prefix("-----BEGIN PUBLIC KEY-----").and_then(|t| t.strip_suffix("-----END PUBLIC KEY-----")).ok_or_else(|| no("not a public key file"))?;
        let der = base64(&body.bytes().filter(|c| !c.is_ascii_whitespace()).collect::<Vec<_>>()).ok_or_else(|| no("not a public key file"))?;
        let raw = der.strip_prefix(&[0x30, 0x2A, 0x30, 0x05, 0x06, 0x03, 0x2B, 0x65, 0x70, 0x03, 0x21, 0x00]).and_then(|r| <&[u8; 32]>::try_from(r).ok());
        Self::from_bytes(raw.ok_or_else(|| no("not an Ed25519 key"))?)
    }
    pub fn identity(&self) -> [u8; 32] {
        sha256(self.0.as_bytes())
    }
    fn verify(&self, message: &[u8], sig: &[u8]) -> Result<()> {
        let sig = Signature::from_slice(sig).map_err(|_| no("malformed"))?;
        self.0.verify_strict(message, &sig).map_err(|_| no("it does not verify"))
    }
}

/// Who signed a file, and what they said about it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Signed {
    /// SHA-256 of the key, 64 hex digits.
    pub key: String,
    /// Signed names and values: `file`, `time`, `version`. Only in a `SIG5` block.
    pub attributes: Vec<(String, String)>,
    /// Keys in the block that the caller did not name. Their signatures were not checked and mean nothing.
    pub unknown: Vec<String>,
}
impl Signed {
    pub fn attribute(&self, name: &str) -> Option<&str> {
        self.attributes.iter().find(|a| a.0 == name).map(|a| a.1.as_str())
    }
    /// Demands a signed file name, and a version of at least `lowest`.
    pub fn demand(&self, file: Option<&str>, lowest: Option<u64>) -> Result<()> {
        if let Some(f) = file {
            need!(self.attribute("file") == Some(f), no("it was signed under another file name"));
        }
        if let Some(low) = lowest {
            let v = self.attribute("version").filter(|v| *v == "0" || !v.starts_with('0')).filter(|v| v.bytes().all(|c| c.is_ascii_digit())).and_then(|v| v.parse::<u64>().ok());
            need!(v.ok_or_else(|| no("no signed version"))? >= low, no("an older version than demanded"));
        }
        Ok(())
    }
}

/// A detached signature over the whole file.
pub fn check_detached(text: &[u8], file: &[u8], keys: &[PublicKey], hasher: Sha256Fn) -> Result<Signed> {
    let odd = || no("malformed signature file");
    need!(text.len() as u64 <= MAX_DETACHED && text.is_ascii() && text.ends_with(b"\n"), odd());
    let body = std::str::from_utf8(text).ok().and_then(|t| t.strip_prefix("vcol-signature 1\n")).ok_or_else(odd)?;
    let mut val: [Option<&str>; 5] = [None; 5];
    for line in body.trim_end_matches('\n').split('\n') {
        let (name, v) = line.split_once(": ").ok_or_else(odd)?;
        let k = ["algorithm", "size", "sha256", "key", "signature"].iter().position(|n| *n == name).ok_or_else(odd)?;
        need!(val[k].replace(v).is_none(), odd());
    }
    let [Some(alg), Some(size), Some(sha), Some(key), Some(sig)] = val else { return Err(odd()) };
    need!(alg == "ed25519" && !size.is_empty() && size.bytes().all(|c| c.is_ascii_digit()) && [sha, key].iter().all(|h| h.len() == 64 && h.bytes().all(|c| c.is_ascii_hexdigit())) && sig.len() == 88, odd());
    let k = keys.iter().find(|k| hex(&k.identity()) == key).ok_or_else(|| no(format!("made with another key ({key})")))?;
    let sum = hasher(None, file);
    need!(size.parse() == Ok(file.len() as u64) && unhex(sha.as_bytes()).as_deref() == Some(&sum[..]), no("the file is not the one that was signed"));
    let mut m = b"vcol-sig-v1\0".to_vec();
    m.extend(sum);
    m.extend((file.len() as u64).to_le_bytes());
    k.verify(&m, &base64(sig.as_bytes()).filter(|s| s.len() == 64).ok_or_else(odd)?)?;
    Ok(Signed { key: key.into(), attributes: Vec::new(), unknown: Vec::new() })
}

/// Length of the block that ends a file of `size` bytes, from its last 24.
pub(crate) fn block_len(tail: &[u8], size: u64) -> Result<u64> {
    let len = u64_at(tail, 0)?;
    let most = 24 + MAX_ATTRIBUTES + 104 * MAX_SIGNATURES + 24;
    need!(len >= 24 + 104 + 24 && len <= most && len % 8 == 0 && len < size, no("a block of a wrong length"));
    Ok(len)
}
/// Where the block starts, if the file has one.
pub(crate) fn split(file: &[u8]) -> Result<Option<usize>> {
    if !file.ends_with(BLOCK_TAIL) || file.len() < 24 {
        return Ok(None);
    }
    Ok(Some(file.len() - block_len(&file[file.len() - 24..], file.len() as u64)? as usize))
}
/// What is signed: the header without its pointers to error correction and without the salt of a partition file, the length, the attributes, the key, the footer.
pub fn message(header: &[u8], footer: &[u8], size: u64, attributes: &[u8], identity: &[u8; 32]) -> Result<Vec<u8>> {
    let mut h = header.to_vec();
    let more = if h.get(50) == Some(&1) { STAMP_LEN } else { 0 };
    if more > 0 {
        h.get_mut(SALT_AT..SALT_AT + 32).ok_or_else(|| no("no header"))?.fill(0);
    }
    for at in [more + 88, more + 128, more + 168] {
        h.get_mut(at..at + 8).ok_or_else(|| no("no header"))?.fill(0);
    }
    let mut m = b"vcol-sig-v2\0\x01\0\0\0".to_vec();
    m.extend(size.to_le_bytes());
    for d in [sha256(&h), sha256(attributes), *identity, sha256(footer)] {
        m.extend(d);
    }
    Ok(m)
}
fn attributes(b: &[u8]) -> Result<Vec<(String, String)>> {
    let odd = || no("malformed attributes");
    if b.is_empty() {
        return Ok(Vec::new());
    }
    let t = std::str::from_utf8(b).ok().and_then(|t| t.strip_suffix('\n')).ok_or_else(odd)?;
    let mut out: Vec<(String, String)> = Vec::new();
    for line in t.split('\n') {
        let (n, v) = line.split_once('=').ok_or_else(odd)?;
        need!(!n.is_empty() && !line.chars().any(char::is_control) && out.last().map_or(true, |l| l.0.as_str() < n), odd());
        out.push((n.into(), v.into()));
    }
    Ok(out)
}
/// Checks the form of a block, and the signatures of every key in `keys`. `None`: none of them signed.
pub fn check_block(b: &[u8], header: &[u8], footer: &[u8], size: u64, keys: &[PublicKey]) -> Result<Option<Signed>> {
    let odd = || no("a malformed block");
    let len = b.len() as u64;
    let (n, a) = (u16_at(b, 6)?, u64::from(u32_at(b, 16)?));
    need!(slice(b, 0, 6)? == b"SIG5\x01\0" && (1..=MAX_SIGNATURES).contains(&n) && u64_at(b, 8)? == size && a <= MAX_ATTRIBUTES && u32_at(b, 20)? == 0, odd());
    let list = 24 + up(a, 8)?;
    need!(len == list + 104 * n + 24 && u64_at(b, len - 24)? == len && u32_at(b, len - 12)? == 0 && b.ends_with(BLOCK_TAIL), odd());
    need!(crc32(0, &b[..b.len() - 16]) == u32_at(b, len - 16)?, Error::CrcMismatch { region: "SIG5" });
    let raw = slice(b, 24, a)?;
    zero(slice(b, 24 + a, list - 24 - a)?, "SIG5")?;
    let attributes = attributes(raw)?;
    let (mut found, mut unknown, mut last) = (None, Vec::new(), None::<&[u8]>);
    for k in 0..n {
        let s = slice(b, list + 104 * k, 104)?;
        let id = &s[..32];
        need!(s[96..] == [1, 0, 0, 0, 0, 0, 0, 0] && last.map_or(true, |l| l < id), odd());
        last = Some(id);
        match keys.iter().find(|k| k.identity() == *id) {
            Some(k) => {
                k.verify(&message(header, footer, size, raw, &k.identity())?, &s[32..96])?;
                found.get_or_insert_with(|| hex(id));
            }
            None => unknown.push(hex(id)),
        }
    }
    Ok(found.map(|key| Signed { key, attributes, unknown }))
}
