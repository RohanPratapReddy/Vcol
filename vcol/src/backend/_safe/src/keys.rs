//! Keys and passwords of seals (.dmp/.seal/seal-design.md 5, 6): files `vcol-key 1` with ML-DSA and ML-KEM, and slots that hold a secret for whoever has the key.
use crate::error::{need, Error, Result};
use crate::format::{slice, u16_at, u32_at};
use crate::limits::Limits;
use crate::sign::{base64, hex};
use argon2::{Algorithm, Argon2, Block, Params, Version};
use chacha20poly1305::aead::{Aead, KeyInit, Payload};
use chacha20poly1305::{ChaCha20Poly1305, Key, Nonce};
use hkdf::Hkdf;
use ml_dsa::{EncodedVerifyingKey, Keypair, MlDsa65, MlDsa87, MlDsaParams};
use ml_kem::{Decapsulate, KeyExport};
use sha2::{Digest, Sha256};
use zeroize::Zeroizing;

/// 32 secret bytes, or the seeds of a key. They are wiped when they go.
pub type Secret = Zeroizing<Vec<u8>>;

const DSA_SEED: usize = 32;
const SEEDS: usize = 96;
/// Head of a slot, and of a wrapped secret behind it.
pub(crate) const SLOT_HEAD: u64 = 40;
const WRAPPED: u64 = 48;
pub(crate) const MAX_SLOTS: u64 = 8;
const MAX_PASSWORDS: u64 = 4;
const CONTEXT: &[u8] = b"vcol-seal-v1";
/// The longest key file.
pub const MAX_KEY_FILE: u64 = 32768;

pub(crate) fn no(detail: impl Into<String>) -> Error {
    Error::BadSeal { detail: detail.into() }
}
pub(crate) fn hkdf(salt: &[u8], secret: &[u8], what: &[&[u8]]) -> Result<Secret> {
    let mut k = Zeroizing::new(vec![0; 32]);
    Hkdf::<Sha256>::new(Some(salt), secret).expand_multi_info(what, &mut k).map_err(|_| no("no key"))?;
    Ok(k)
}
/// Opens what was wrapped under a key that is used once, so with the nonce zero. `None`: the key does not fit.
fn unwrap(kek: &[u8], aad: &[u8], msg: &[u8]) -> Option<Secret> {
    ChaCha20Poly1305::new(Key::from_slice(kek)).decrypt(&Nonce::default(), Payload { msg, aad }).ok().map(Zeroizing::new)
}

/// A password as it was typed. Never shown.
#[derive(Clone)]
pub struct Password(Secret);
impl Password {
    pub fn new(bytes: &[u8]) -> Self {
        Password(Zeroizing::new(bytes.to_vec()))
    }
    /// `h`: the 40 bytes that say how. The numbers in them come from the file: nothing is taken from memory before they passed the limits. `None`: another password.
    fn open(&self, h: &[u8], wrapped: &[u8], l: &Limits) -> Result<Option<Secret>> {
        let (m, t, lanes) = (u32_at(h, 8)?, u32_at(h, 12)?, u32_at(h, 16)?);
        let kind = match h[2] { 1 => Algorithm::Argon2d, 2 => Algorithm::Argon2id, _ => return Err(no("a password slot that makes no sense")) };
        need!(u16_at(h, 0)? == 1 && h[3] == 0x13 && u32_at(h, 4)? == 0 && u32_at(h, 20)? == 0 && t > 0 && lanes > 0 && u64::from(m) >= 8 * u64::from(lanes), no("a password slot that makes no sense"));
        Limits::check("passes of Argon2", t.into(), 10)?;
        Limits::check("lanes of Argon2", lanes.into(), 16)?;
        Limits::check("KiB for Argon2", m.into(), l.max_argon_kib)?;
        Limits::check("KiB for Argon2, all passes", u64::from(m) * u64::from(t), l.max_argon_work)?;
        let params = Params::new(m, t, lanes, Some(32)).map_err(|_| no("a password slot that makes no sense"))?;
        let (n, mut blocks, mut kek) = (params.block_count(), Vec::new(), Zeroizing::new([0u8; 32]));
        blocks.try_reserve_exact(n).map_err(|_| Error::LimitExceeded { limit: "memory", value: u64::from(m) << 10, max: 0 })?;
        blocks.resize(n, Block::default());
        Argon2::new(kind, Version::V0x13, params).hash_password_into_with_memory(&self.0, slice(h, 24, 16)?, &mut kek[..], &mut blocks[..]).map_err(|_| no("Argon2 failed"))?;
        Ok(unwrap(&kek[..], h, wrapped))
    }
}
impl std::fmt::Debug for Password {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str("Password(..)")
    }
}

/// A public key of somebody who seals, or a private one that also opens what was hidden for its owner.
#[derive(Clone)]
pub struct SealKey {
    /// ML-DSA-87 and ML-KEM-1024, not ML-DSA-65 and ML-KEM-768.
    strong: bool,
    dsa: Vec<u8>,
    id: [u8; 32],
    seeds: Option<Secret>,
}
impl std::fmt::Debug for SealKey {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "SealKey({}{})", hex(&self.id), if self.seeds.is_some() { ", private" } else { "" })
    }
}
impl SealKey {
    /// The text of a file `NAME.pub` or `NAME.key`, as `vcol keygen --pq` writes them. A private one may need its password.
    pub fn from_text(text: &[u8], password: Option<&Password>, limits: &Limits) -> Result<Self> {
        let odd = || no("a damaged key file");
        need!(text.len() as u64 <= MAX_KEY_FILE, odd());
        let body = std::str::from_utf8(text).ok().and_then(|t| t.strip_prefix("vcol-key 1\n")).ok_or_else(|| no("not a key for seals"))?;
        let mut lines = body.strip_suffix('\n').ok_or_else(odd)?.split('\n').map(|l| l.split_once(": "));
        let mut next = || lines.next().flatten().ok_or_else(odd);
        let strong = match (next()?, next()?) {
            (("sign", "ml-dsa-65"), ("kem", "ml-kem-768")) => false,
            (("sign", "ml-dsa-87"), ("kem", "ml-kem-1024")) => true,
            _ => return Err(odd()),
        };
        let raw = |s: &str| base64(s.as_bytes()).map(Zeroizing::new).ok_or_else(odd);
        let (dsa, kem, seeds) = match next()? {
            ("seeds", v) => {
                let b = raw(v)?;
                let seeds = if b.len() == SEEDS {
                    b
                } else {
                    need!(b.len() == SLOT_HEAD as usize + SEEDS + 16, odd());
                    let (h, w) = b.split_at(SLOT_HEAD as usize);
                    let pw = password.ok_or_else(|| no("this key has a password"))?;
                    pw.open(h, w, limits)?.ok_or_else(|| no("another password for the key"))?
                };
                let (dsa, kem) = public(strong, &seeds)?;
                (dsa, kem, Some(seeds))
            }
            ("sign-key", v) => {
                let ("kem-key", k) = next()? else { return Err(odd()) };
                (raw(v)?.to_vec(), raw(k)?.to_vec(), None)
            }
            _ => return Err(odd()),
        };
        need!(dsa.len() == if strong { 2592 } else { 1952 } && kem.len() == if strong { 1568 } else { 1184 }, odd());
        let mut h = Sha256::new();
        h.update(if strong { &b"vcol-key-v1\0ml-dsa-87\0ml-kem-1024\0"[..] } else { &b"vcol-key-v1\0ml-dsa-65\0ml-kem-768\0"[..] });
        h.update(&dsa);
        h.update(&kem);
        let id: [u8; 32] = h.finalize().into();
        need!(next()? == ("fingerprint", hex(&id).as_str()) && next().is_err(), odd());      // also when a line of another key was put in
        Ok(SealKey { strong, dsa, id, seeds })
    }
    /// 64 hex digits.
    pub fn fingerprint(&self) -> String {
        hex(&self.id)
    }
    /// It has the secret half, so it opens what was hidden for its owner.
    pub fn is_private(&self) -> bool {
        self.seeds.is_some()
    }
    pub(crate) fn is(&self, algorithm: u64, id: &[u8]) -> bool {
        algorithm == if self.strong { 3 } else { 2 } && self.id[..] == *id
    }
    pub(crate) fn verify(&self, statement: &[u8], sig: &[u8]) -> bool {
        fn right<P: MlDsaParams>(key: &[u8], statement: &[u8], sig: &[u8]) -> bool {
            let (Ok(k), Ok(s)) = (EncodedVerifyingKey::<P>::try_from(key), ml_dsa::Signature::<P>::try_from(sig)) else { return false };
            ml_dsa::VerifyingKey::<P>::decode(&k).verify_with_context(statement, CONTEXT, &s)
        }
        if self.strong { right::<MlDsa87>(&self.dsa, statement, sig) } else { right::<MlDsa65>(&self.dsa, statement, sig) }
    }
    /// The secret in a slot that was made for this key.
    fn open(&self, slot: &[u8]) -> Result<Secret> {
        let odd = || no(format!("the slot of {} was changed", self.fingerprint()));
        let seeds = self.seeds.as_ref().ok_or_else(odd)?;
        let (head, rest) = slot.split_at(SLOT_HEAD as usize);
        let (ct, wrapped) = rest.split_at(rest.len() - WRAPPED as usize);
        let seed = ml_kem::Seed::try_from(&seeds[DSA_SEED..]).map_err(|_| odd())?;
        let shared = Zeroizing::new(if self.strong {
            ml_kem::DecapsulationKey::<ml_kem::MlKem1024>::from_seed(seed).decapsulate(&ml_kem::ml_kem_1024::Ciphertext::try_from(ct).map_err(|_| odd())?).to_vec()
        } else {
            ml_kem::DecapsulationKey::<ml_kem::MlKem768>::from_seed(seed).decapsulate(&ml_kem::ml_kem_768::Ciphertext::try_from(ct).map_err(|_| odd())?).to_vec()
        });
        let kek = hkdf(&crate::integrity::sha256(ct), &shared, &[b"vcol-seal-v1 kem", &self.id])?;
        unwrap(&kek, head, wrapped).ok_or_else(odd)
    }
}
/// Both public keys that belong to the seeds.
fn public(strong: bool, seeds: &[u8]) -> Result<(Vec<u8>, Vec<u8>)> {
    let odd = || no("a damaged key file");
    let sign = ml_dsa::Seed::try_from(&seeds[..DSA_SEED]).map_err(|_| odd())?;
    let kem = ml_kem::Seed::try_from(&seeds[DSA_SEED..]).map_err(|_| odd())?;
    Ok(if strong {
        (ml_dsa::SigningKey::<MlDsa87>::from_seed(&sign).verifying_key().encode().to_vec(), ml_kem::DecapsulationKey::<ml_kem::MlKem1024>::from_seed(kem).encapsulation_key().to_bytes().to_vec())
    } else {
        (ml_dsa::SigningKey::<MlDsa65>::from_seed(&sign).verifying_key().encode().to_vec(), ml_kem::DecapsulationKey::<ml_kem::MlKem768>::from_seed(kem).encapsulation_key().to_bytes().to_vec())
    })
}

/// The slots of a seal or of an encrypted file, one after the other.
#[derive(Debug, Clone)]
pub(crate) struct Slots {
    list: Vec<(u64, Vec<u8>)>,
}
impl Slots {
    pub fn parse(b: &[u8], count: u64) -> Result<Self> {
        let odd = || no("a slot that makes no sense");
        need!(count <= MAX_SLOTS, odd());
        let (mut at, mut list) = (0, Vec::new());
        for _ in 0..count {
            let kind = u16_at(b, at)?;
            let ct = match kind { 1 => 0, 2 => 1088, 3 => 1568, _ => return Err(odd()) };
            let s = slice(b, at, SLOT_HEAD + ct + WRAPPED)?;
            need!(kind == 1 || (u16_at(s, 2)? == 0 && u32_at(s, 4)? == 0), odd());
            at += s.len() as u64;
            list.push((kind, s.to_vec()));
        }
        need!(at == b.len() as u64 && list.iter().filter(|s| s.0 == 1).count() as u64 <= MAX_PASSWORDS, odd());
        Ok(Slots { list })
    }
    /// Somebody can open it with a key that is public to all, so what the secret inside proves is nothing.
    pub fn for_keys(&self) -> bool {
        self.list.iter().any(|s| s.0 != 1)
    }
    /// The secret, and the fingerprint of the private key that opened it. `None`: nothing here fits.
    pub fn open(&self, keys: &[SealKey], password: Option<&Password>, l: &Limits) -> Result<Option<(Secret, Option<String>)>> {
        for k in keys.iter().filter(|k| k.seeds.is_some()) {
            if let Some((_, s)) = self.list.iter().find(|(kind, s)| k.is(*kind, &s[8..40])) {
                return Ok(Some((k.open(s)?, Some(k.fingerprint()))));
            }
        }
        for (_, s) in self.list.iter().filter(|s| s.0 == 1) {
            let Some(p) = password else { break };
            let (h, w) = s.split_at(SLOT_HEAD as usize);
            if let Some(secret) = p.open(h, w, l)? {
                return Ok(Some((secret, None)));
            }
        }
        Ok(None)
    }
}
