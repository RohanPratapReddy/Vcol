//! addon.dat: for every add-on and program of addon.json a random number of 256 bits, and the hash made with it (.dmp/design/install-folder.md 4b, 4c).
//!
//!   hash = SHA-256( "vcol addon 1" + random number + length of the file, 8 bytes + the file )
//!
//! The hash stands in addon.json too; the random number stands only here. So whoever swaps the file behind a link, or the link, or the entry, cannot make a hash that fits. Each yes draws a new number.
//!
//! The file lies beside the registry, in the folder that only this account can open (0600): that is what keeps other accounts out. Inside, the records are one blob, AES-256-GCM where the processor
//! has instructions for it, else ChaCha20-Poly1305, under a key that is wrapped with ML-KEM-768 as in the seal. The seed of the ML-KEM key (option (c) of the design, decided by the user):
//!   where the system has a key store (keystore.rs: DPAPI of Windows, Keychain of macOS, Secret Service of Linux through libsecret) and it answers: kept there, for this account
//!   elsewhere    hidden in the program, bound to this computer and this account. This is a speed bump, not a wall: the owner of the computer can recover it with tools such as Ghidra.
//! The header says which of the two a file was written with, and it is read with that one; the next write takes the store again when it answers.
//!
//! Header, 256 bytes: "VCOLADT1", version 1 (u32), cipher (1 AES-256-GCM, 2 ChaCha20-Poly1305), where the seed is (1 program, 2 system), 2 zero bytes, number of records (u64), salt 32, zeros.
//! Then the ML-KEM-768 ciphertext (1088), the nonce (12) and the sealed records; header and ciphertext are authenticated too. A file that is changed or cut is refused whole, never half read.
//! Record: length of the name (u8), name, random number 32, hash 32, size of the file (u64), time of its last change (i64, seconds), time of the yes (i64, seconds).
#![forbid(unsafe_code)]
use crate::{invalid, io, Refusal, Result};
use aes_gcm::Aes256Gcm;
use chacha20poly1305::aead::rand_core::RngCore;
use chacha20poly1305::aead::{Aead, KeyInit, OsRng, Payload};
use chacha20poly1305::ChaCha20Poly1305;
use hkdf::Hkdf;
use ml_kem::Decapsulate;
use sha2::{Digest, Sha256};
use std::fs;
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::sync::Mutex;
use std::time::{SystemTime, UNIX_EPOCH};
use zeroize::Zeroizing;

pub const FILE: &str = "addon.dat";
const MAGIC: &[u8; 8] = b"VCOLADT1";
const HEAD: usize = 256;
const KEM: usize = 1088;
const NONCE: usize = 12;
const TAG: usize = 16;
const MOST: u64 = 1 << 20;
const RECORDS_MOST: usize = 4096;
const SALT: &[u8] = b"vcol addon.dat 1";

/// What addon.dat knows of one add-on.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Record { pub name: String, pub random: [u8; 32], pub hash: [u8; 32], pub size: u64, pub changed: i64, pub when: i64 }

fn random<const N: usize>() -> [u8; N] { let mut b = [0u8; N]; OsRng.fill_bytes(&mut b); b }
fn secs(t: SystemTime) -> i64 { t.duration_since(UNIX_EPOCH).map_or(0, |d| i64::try_from(d.as_secs()).unwrap_or(i64::MAX)) }
fn now() -> i64 { secs(SystemTime::now()) }
pub fn hex(b: &[u8]) -> String { b.iter().map(|x| format!("{x:02x}")).collect() }
/// 64 hexadecimal digits, as they stand in addon.json.
pub fn unhex(s: &str) -> Option<[u8; 32]> {
    if s.len() != 64 || !s.bytes().all(|c| c.is_ascii_hexdigit()) { return None; }
    let mut o = [0u8; 32];
    for (k, x) in o.iter_mut().enumerate() { *x = u8::from_str_radix(&s[2 * k..2 * k + 2], 16).ok()?; }
    Some(o)
}

/* ---------------------------------------------------------------- the hash */

/// Opens the file once and hashes what was opened. -> hash, size, time of its last change.
pub fn hash_file(path: &Path, random: &[u8; 32]) -> Result<([u8; 32], u64, i64)> {
    let mut f = fs::File::open(path).map_err(|e| io(path, e))?;
    let m = f.metadata().map_err(|e| io(path, e))?;
    if !m.is_file() { return invalid(format!("{}: no file", path.display())); }
    let n = m.len();
    let mut h = Sha256::new();
    h.update(b"vcol addon 1");
    h.update(random);
    h.update(n.to_le_bytes());
    let mut buf = vec![0u8; 1 << 16];
    let mut seen = 0u64;
    loop {
        let k = f.read(&mut buf).map_err(|e| io(path, e))?;
        if k == 0 { break; }
        seen += k as u64;
        if seen > n { return invalid(format!("{}: it grows while it is read", path.display())); }
        h.update(&buf[..k]);
    }
    if seen != n { return invalid(format!("{}: it changed while it was read", path.display())); }
    Ok((h.finalize().into(), n, m.modified().map_or(0, secs)))
}

/* ---------------------------------------------------------------- the key */

/// Where the seed of the key is, for `vcol setup --where`.
pub fn key_where() -> &'static str {
    const HIDDEN: &str = "hidden in the program, bound to this computer and this account (there is no key store of the system here that answers)";
    if !crate::keystore::there() { return HIDDEN; }
    // what the last file was written with; without one, what the next one would be
    let from = crate::registry::folder().ok().and_then(|d| fs::read(d.join(FILE)).ok()).and_then(|b| b.get(13).copied());
    if from == Some(1) { HIDDEN } else { crate::keystore::name() }
}
/// The 64 bytes from which the ML-KEM-768 key is made. from: 1 hidden in the program, 2 the key store of the system.
fn seed(dir: &Path, from: u8, make: bool) -> Result<Zeroizing<[u8; 64]>> {
    match from {
        1 => Ok(hidden(dir)),
        2 => crate::keystore::seed(dir, make),
        _ => invalid("addon.dat: an unknown place of the key"),
    }
}
/// For a new file: the key store when there is one and it answers, else the program.
fn seed_new(dir: &Path) -> (Zeroizing<[u8; 64]>, u8) {
    // the unit tests never touch the keyring of whoever runs them
    if !cfg!(test) && crate::keystore::there() { if let Ok(s) = crate::keystore::seed(dir, true) { return (s, 2); } }
    (hidden(dir), 1)
}
/// The key hidden in the program: two halves that are only joined here, mixed with what this computer and this account are. It keeps out casual looks and copies to other computers, not the
/// owner of this computer with a debugger.
fn hidden(dir: &Path) -> Zeroizing<[u8; 64]> {
    const A: [u8; 32] = [0x3d, 0x91, 0x5e, 0xc2, 0x07, 0x6b, 0xf4, 0x28, 0xa9, 0x13, 0x8e, 0x5d, 0xb0, 0x44, 0x7a, 0xe1, 0x62, 0xcf, 0x19, 0x85, 0x3b, 0xd6, 0x70, 0x0e, 0x97, 0x2c, 0xe8, 0x51, 0xab, 0x36, 0xfd, 0x4a];
    const B: [u8; 32] = [0x8a, 0x27, 0xd3, 0x6e, 0xf9, 0x14, 0x40, 0xb7, 0x5c, 0xe2, 0x0b, 0x99, 0x31, 0xc6, 0x7d, 0x08, 0xee, 0x53, 0xa4, 0x1f, 0x6a, 0xbd, 0x02, 0xc8, 0x45, 0x90, 0x3e, 0xf7, 0x16, 0x8b, 0x61, 0xd4];
    let mut ikm = Zeroizing::new(Vec::with_capacity(160));
    for k in 0..32 { ikm.push(A[k].rotate_left((k % 7) as u32) ^ B[31 - k]); }
    ikm.extend_from_slice(&machine());
    #[cfg(unix)]
    {
        use std::os::unix::fs::MetadataExt;
        let uid = fs::metadata(dir).map_or(u32::MAX, |m| m.uid());
        ikm.extend_from_slice(&uid.to_le_bytes());
    }
    #[cfg(not(unix))]
    let _ = dir;
    let mut out = Zeroizing::new([0u8; 64]);
    let _ = Hkdf::<Sha256>::new(Some(b"vcol addon.dat seed 1"), &ikm).expand(b"ml-kem-768 seed", &mut out[..]);
    out
}
/// What this computer is: the machine id of Linux, else nothing (then only the account counts).
fn machine() -> Vec<u8> {
    for p in ["/etc/machine-id", "/var/lib/dbus/machine-id"] {
        if let Ok(b) = fs::read(p) { if !b.is_empty() && b.len() <= 256 { return b; } }
    }
    Vec::new()
}
fn aes_here() -> bool {
    #[cfg(any(target_arch = "x86", target_arch = "x86_64"))]
    { std::arch::is_x86_feature_detected!("aes") && std::arch::is_x86_feature_detected!("pclmulqdq") }
    #[cfg(target_arch = "aarch64")]
    { std::arch::is_aarch64_feature_detected!("aes") }
    #[cfg(not(any(target_arch = "x86", target_arch = "x86_64", target_arch = "aarch64")))]
    { false }
}
fn data_key(shared: &[u8], salt: &[u8], cipher: u8) -> Result<Zeroizing<[u8; 32]>> {
    let mut k = Zeroizing::new([0u8; 32]);
    Hkdf::<Sha256>::new(Some(salt), shared).expand(&[SALT, &b" key"[..], &[cipher][..]].concat(), &mut k[..]).map_err(|_| Refusal::Invalid("addon.dat: no key".into()))?;
    Ok(k)
}
fn seal(cipher: u8, key: &[u8; 32], nonce: &[u8; NONCE], aad: &[u8], msg: &[u8]) -> Result<Vec<u8>> {
    let p = Payload { msg, aad };
    let bad = |_| Refusal::Invalid("addon.dat could not be sealed".into());
    let r = if cipher == 1 { Aes256Gcm::new_from_slice(&key[..]).map_err(bad)?.encrypt(aes_gcm::Nonce::from_slice(&nonce[..]), p) } else { ChaCha20Poly1305::new_from_slice(&key[..]).map_err(bad)?.encrypt(chacha20poly1305::Nonce::from_slice(&nonce[..]), p) };
    r.map_err(|_| Refusal::Invalid("addon.dat could not be sealed".into()))
}
fn open(cipher: u8, key: &[u8; 32], nonce: &[u8], aad: &[u8], msg: &[u8]) -> Option<Zeroizing<Vec<u8>>> {
    let p = Payload { msg, aad };
    if nonce.len() != NONCE { return None; }
    let r = match cipher {
        1 => Aes256Gcm::new_from_slice(&key[..]).ok()?.decrypt(aes_gcm::Nonce::from_slice(nonce), p),
        2 => ChaCha20Poly1305::new_from_slice(&key[..]).ok()?.decrypt(chacha20poly1305::Nonce::from_slice(nonce), p),
        _ => return None,
    };
    r.ok().map(Zeroizing::new)
}

/* ---------------------------------------------------------------- the file */

fn refused(p: &Path, why: &str) -> Refusal {
    Refusal::NotAllowed(format!("{} {why}, so no add-on with a hash starts. vcol addon sync asks for each of them again; nothing else is lost", p.display()))
}
fn decode(p: &Path, dir: &Path, b: &[u8]) -> Result<Vec<Record>> {
    if b.len() < HEAD + KEM + NONCE + TAG || &b[..8] != MAGIC { return Err(refused(p, "is no addon.dat")); }
    let version = u32::from_le_bytes(b[8..12].try_into().unwrap_or_default());
    if version != 1 { return Err(refused(p, &format!("has version {version}, which this Vcol does not know"))); }
    let (cipher, from) = (b[12], b[13]);
    if from == 2 && !crate::keystore::there() { return Err(refused(p, "was written with the key store of the system, which does not answer here (no desktop session?)")); }
    let seed = seed(dir, from, false).map_err(|e| refused(p, &format!("has no key: {e}")))?;
    let dk = ml_kem::DecapsulationKey::<ml_kem::MlKem768>::from_seed(ml_kem::Seed::try_from(&seed[..]).map_err(|_| refused(p, "has no key"))?);
    let ct = ml_kem::ml_kem_768::Ciphertext::try_from(&b[HEAD..HEAD + KEM]).map_err(|_| refused(p, "is damaged"))?;
    let mut shared = Zeroizing::new([0u8; 32]);
    shared.copy_from_slice(&dk.decapsulate(&ct)[..]);
    let key = data_key(&shared[..], &b[24..56], cipher)?;
    let n = HEAD + KEM;
    let plain = open(cipher, &key, &b[n..n + NONCE], &b[..n], &b[n + NONCE..]).ok_or_else(|| refused(p, "was changed, damaged, or comes from another computer or account"))?;
    let count = u64::from_le_bytes(b[16..24].try_into().unwrap_or_default());
    let mut at = 0usize;
    let mut take = |k: usize| -> Result<&[u8]> { let s = plain.get(at..at + k).ok_or_else(|| refused(p, "is cut"))?; at += k; Ok(s) };
    let mut out = Vec::new();
    for _ in 0..count.min(RECORDS_MOST as u64) {
        let l = take(1)?[0] as usize;
        let name = std::str::from_utf8(take(l)?).map_err(|_| refused(p, "is damaged"))?.to_owned();
        let random = take(32)?.try_into().unwrap_or_default();
        let hash = take(32)?.try_into().unwrap_or_default();
        let size = u64::from_le_bytes(take(8)?.try_into().unwrap_or_default());
        let changed = i64::from_le_bytes(take(8)?.try_into().unwrap_or_default());
        let when = i64::from_le_bytes(take(8)?.try_into().unwrap_or_default());
        out.push(Record { name, random, hash, size, changed, when });
    }
    if at != plain.len() || count as usize != out.len() { return Err(refused(p, "is damaged")); }
    Ok(out)
}
fn encode(dir: &Path, records: &[Record]) -> Result<Vec<u8>> {
    let (seed, from) = seed_new(dir);
    let cipher = if aes_here() { 1 } else { 2 };
    let mut head = vec![0u8; HEAD];
    head[..8].copy_from_slice(MAGIC);
    head[8..12].copy_from_slice(&1u32.to_le_bytes());
    head[12] = cipher;
    head[13] = from;
    head[16..24].copy_from_slice(&(records.len() as u64).to_le_bytes());
    head[24..56].copy_from_slice(&random::<32>());
    let dk = ml_kem::DecapsulationKey::<ml_kem::MlKem768>::from_seed(ml_kem::Seed::try_from(&seed[..]).map_err(|_| Refusal::Invalid("addon.dat: no key".into()))?);
    let m = Zeroizing::new(random::<32>());
    let (ct, k) = dk.encapsulation_key().encapsulate_deterministic(&ml_kem::B32::from(*m));
    let mut shared = Zeroizing::new([0u8; 32]);
    shared.copy_from_slice(&k[..]);
    let key = data_key(&shared[..], &head[24..56], cipher)?;
    let mut plain = Zeroizing::new(Vec::with_capacity(records.len() * 128));
    for r in records {
        let n = r.name.as_bytes();
        if n.is_empty() || n.len() > 255 { return invalid("a name for addon.dat of a wrong length"); }
        plain.push(n.len() as u8);
        plain.extend_from_slice(n);
        plain.extend_from_slice(&r.random);
        plain.extend_from_slice(&r.hash);
        plain.extend_from_slice(&r.size.to_le_bytes());
        plain.extend_from_slice(&r.changed.to_le_bytes());
        plain.extend_from_slice(&r.when.to_le_bytes());
    }
    let mut out = head;
    out.extend_from_slice(&ct[..]);
    let nonce = random::<NONCE>();
    let sealed = seal(cipher, &key, &nonce, &out, &plain)?;
    out.extend_from_slice(&nonce);
    out.extend_from_slice(&sealed);
    Ok(out)
}

type Seen = Option<(PathBuf, (u64, i64, u64), Vec<Record>)>;
static CACHE: Mutex<Seen> = Mutex::new(None);
fn stamp(m: &fs::Metadata) -> (u64, i64, u64) {
    #[cfg(unix)]
    let ino = { use std::os::unix::fs::MetadataExt; m.ino() };
    #[cfg(not(unix))]
    let ino = 0;
    (m.len(), m.modified().map_or(0, |t| t.duration_since(UNIX_EPOCH).map_or(0, |d| i64::try_from(d.as_nanos()).unwrap_or(i64::MAX))), ino)
}
/// All records. No file: none.
pub fn read(dir: &Path) -> Result<Vec<Record>> {
    let p = dir.join(FILE);
    let m = match fs::metadata(&p) { Ok(m) => m, Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(Vec::new()), Err(e) => return Err(io(&p, e)) };
    #[cfg(unix)]
    { use std::os::unix::fs::PermissionsExt; if m.permissions().mode() & 0o077 != 0 { return Err(refused(&p, "can be read by other accounts")); } }
    if m.len() > MOST { return Err(refused(&p, "is too large")); }
    let s = stamp(&m);
    if let Some((d, t, r)) = &*crate::process::lock(&CACHE) { if d == dir && *t == s { return Ok(r.clone()); } }
    let b = fs::read(&p).map_err(|e| io(&p, e))?;
    let r = decode(&p, dir, &b)?;
    *crate::process::lock(&CACHE) = Some((dir.to_path_buf(), s, r.clone()));
    Ok(r)
}
/// Changes the records under a lock; the file is written whole, through a temporary one.
fn change<T>(dir: &Path, f: impl FnOnce(&mut Vec<Record>) -> T) -> Result<T> {
    if !dir.is_dir() {
        fs::create_dir_all(dir).map_err(|e| io(dir, e))?;
        #[cfg(unix)]
        { use std::os::unix::fs::PermissionsExt; fs::set_permissions(dir, fs::Permissions::from_mode(0o700)).map_err(|e| io(dir, e))?; }
    }
    let p = dir.join(FILE);
    let lp = dir.join("addon.dat.lock");
    let mut o = fs::OpenOptions::new();
    o.create(true).truncate(false).write(true);
    #[cfg(unix)]
    { use std::os::unix::fs::OpenOptionsExt; o.mode(0o600); }
    let l = o.open(&lp).map_err(|e| io(&lp, e))?;
    l.lock().map_err(|e| io(&lp, e))?;
    // a file that cannot be read is replaced: what it held is lost anyway, and every add-on is asked again
    let mut r = read(dir).unwrap_or_default();
    let out = f(&mut r);
    let b = encode(dir, &r)?;
    let t = dir.join(format!("{FILE}.{}-{}", std::process::id(), crate::registry::nanos()));
    let mut o = fs::OpenOptions::new();
    o.write(true).create_new(true);
    #[cfg(unix)]
    { use std::os::unix::fs::OpenOptionsExt; o.mode(0o600); }
    let w = o.open(&t).and_then(|mut f| { f.write_all(&b)?; f.sync_all() }).and_then(|()| fs::rename(&t, &p));
    w.map_err(|e| { let _ = fs::remove_file(&t); io(&p, e) })?;
    *crate::process::lock(&CACHE) = None;
    Ok(out)
}
/// A yes: a new random number for `name`, and the hash of the file behind `path` with it. -> the hash, for addon.json.
pub fn stamp_new(dir: &Path, name: &str, path: &Path) -> Result<[u8; 32]> {
    let random = random::<32>();
    let (hash, size, changed) = hash_file(path, &random)?;
    let rec = Record { name: name.to_owned(), random, hash, size, changed, when: now() };
    change(dir, |r| { r.retain(|x| x.name != name); r.push(rec); })?;
    Ok(hash)
}
pub fn forget(dir: &Path, name: &str) -> Result<()> {
    if !dir.join(FILE).exists() { return Ok(()); }
    if read(dir).is_ok_and(|r| !r.iter().any(|x| x.name == name)) { return Ok(()); }
    change(dir, |r| r.retain(|x| x.name != name))
}
/// Every record whose name is not in `keep` goes.
pub fn keep_only(dir: &Path, keep: &[&str]) -> Result<()> {
    if read(dir).is_ok_and(|r| r.iter().all(|x| keep.contains(&x.name.as_str()))) { return Ok(()); }
    change(dir, |r| r.retain(|x| keep.contains(&x.name.as_str())))
}

/* ---------------------------------------------------------------- the check */

/// Files already checked in this process, and their size, time and inode then.
static CHECKED: Mutex<Vec<([u8; 32], PathBuf, (u64, i64, u64))>> = Mutex::new(Vec::new());
fn when_text(t: i64) -> String {
    // days since 1970 -> year, month, day (H. Hinnant's civil_from_days)
    let z = t.div_euclid(86400) + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z - era * 146_097;
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let y = yoe + era * 400 + i64::from(m <= 2);
    format!("{y:04}-{m:02}-{d:02}")
}
/// Is the file behind `path` the one of the last yes, and does `hash` in addon.json say the same? Err: what differs, in words for people; the add-on does not start.
pub fn check(dir: &Path, name: &str, path: &Path, json_hash: Option<[u8; 32]>) -> Result<()> {
    let sync = format!("vcol addon sync {name}");
    let Some(want) = json_hash else { return Err(Refusal::NotAllowed(format!("{name} has no hash in addon.json: it was written there by hand. {sync} checks it and asks"))) };
    let all = read(dir)?;
    let Some(r) = all.iter().find(|x| x.name == name) else { return Err(Refusal::NotAllowed(format!("{name}: addon.dat knows no number for it, so its hash cannot be checked. {sync} asks again"))) };
    if r.hash != want { return Err(Refusal::NotAllowed(format!("the hash of {name} in addon.json is not the one Vcol wrote: somebody changed the entry. {sync} asks again"))); }
    let m = fs::metadata(path).map_err(|e| io(path, e))?;
    let s = stamp(&m);
    if crate::process::lock(&CHECKED).iter().any(|(h, p, t)| *h == r.hash && p == path && *t == s) { return Ok(()); }
    let (now, size, changed) = hash_file(path, &r.random)?;
    if now != r.hash {
        return Err(Refusal::NotAllowed(format!("the file behind {name} is another one than on {}: {} ({} bytes, changed {}), then {} bytes, changed {}. {sync} asks again",
            when_text(r.when), path.display(), size, when_text(changed), r.size, when_text(r.changed))));
    }
    let mut c = crate::process::lock(&CHECKED);
    c.retain(|(h, _, _)| *h != r.hash);
    c.push((r.hash, path.to_path_buf(), s));
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[cfg(unix)]
    fn dir(n: &str) -> PathBuf {
        use std::os::unix::fs::PermissionsExt;
        let d = std::env::temp_dir().join(format!("vcol-secrets-{n}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        fs::create_dir_all(&d).unwrap();
        fs::set_permissions(&d, fs::Permissions::from_mode(0o700)).unwrap();
        d
    }
    #[test]
    fn hex_both_ways() {
        let h = [0xabu8; 32];
        assert_eq!(unhex(&hex(&h)), Some(h));
        assert_eq!(unhex("ab"), None);
        assert_eq!(unhex(&"g".repeat(64)), None);
        assert_eq!(when_text(0), "1970-01-01");
        assert_eq!(when_text(1_798_675_200), "2026-12-31");
    }
    #[test]
    fn same_file_other_number_other_hash() {
        let d = std::env::temp_dir().join(format!("vcol-secrets-h-{}", std::process::id()));
        fs::write(&d, b"the same").unwrap();
        let (a, n, _) = hash_file(&d, &[1; 32]).unwrap();
        let (b, _, _) = hash_file(&d, &[2; 32]).unwrap();
        assert_ne!(a, b);
        assert_eq!(n, 8);
        let mut h = Sha256::new();
        h.update(b"vcol addon 1");
        h.update([1u8; 32]);
        h.update(8u64.to_le_bytes());
        h.update(b"the same");
        assert_eq!(a, <[u8; 32]>::from(h.finalize()));
        let _ = fs::remove_file(&d);
    }
    #[cfg(unix)]
    #[test]
    fn the_file() {
        use std::os::unix::fs::PermissionsExt;
        let d = dir("file");
        let f = d.join("prog");
        fs::write(&f, b"one").unwrap();
        let h = stamp_new(&d, "one", &f).unwrap();
        stamp_new(&d, "two", &f).unwrap();
        check(&d, "one", &f, Some(h)).unwrap();
        let r = read(&d).unwrap();
        assert_eq!(r.len(), 2);
        assert_ne!(r[0].random, r[1].random);
        // nothing of it can be read in the file
        let b = fs::read(d.join(FILE)).unwrap();
        assert!(!b.windows(3).any(|w| w == b"one" || w == b"two"));
        assert_eq!(fs::metadata(d.join(FILE)).unwrap().permissions().mode() & 0o777, 0o600);
        // one byte changed anywhere: refused whole
        let fresh = || *crate::process::lock(&CACHE) = None;            // a rewrite within one tick of the clock keeps size, time and inode
        for at in [20, HEAD + 5, HEAD + KEM + 3, b.len() - 1] {
            let mut c = b.clone();
            c[at] ^= 1;
            fs::write(d.join(FILE), &c).unwrap();
            fs::set_permissions(d.join(FILE), fs::Permissions::from_mode(0o600)).unwrap();
            fresh();
            assert!(read(&d).is_err(), "changed at {at}");
        }
        fs::write(d.join(FILE), &b[..b.len() - 1]).unwrap();
        fresh();
        assert!(read(&d).is_err(), "cut");
        fs::write(d.join(FILE), &b).unwrap();
        fresh();
        fs::set_permissions(d.join(FILE), fs::Permissions::from_mode(0o644)).unwrap();
        assert!(read(&d).unwrap_err().to_string().contains("other accounts"));
        fs::set_permissions(d.join(FILE), fs::Permissions::from_mode(0o600)).unwrap();
        assert_eq!(read(&d).unwrap().len(), 2);
        forget(&d, "two").unwrap();
        assert_eq!(read(&d).unwrap().len(), 1);
        keep_only(&d, &[]).unwrap();
        assert!(read(&d).unwrap().is_empty());
        let _ = fs::remove_dir_all(&d);
    }
}
