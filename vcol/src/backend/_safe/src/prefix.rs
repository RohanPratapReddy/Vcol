//! The first 256 bytes of every Vcol file (SPEC 19.2): what it is, what may be done with it, its size, types and digests, and where its repair bytes are. A partition file and a version have 64 bytes
//! more behind them, a salt and an id. Then the header of the image begins.
use crate::error::{bad, extent, need, printable, unsupported, Error, Result};
use crate::format::*;
use crate::integrity::{sha256, Hash};
use std::io::{Read, Seek, SeekFrom};

pub(crate) const LEN: usize = 256;
const KIND: usize = 50;
const STATE: usize = 51;
const SORT: usize = 53;
const TYPES: usize = 56;
pub(crate) const SIZE: usize = 88;
const DIGEST: usize = 112;
const PLACES: usize = 208;
/// Byte 50.
const ENCRYPTED: u8 = 3;
const PARTITION: u8 = 4;
const ARCHIVE: u8 = 8;
const FILES: u8 = 16;
const DATABASE: u8 = 32;
const LOG: u8 = 64;
/// Byte 53: 0 is a file of data.
pub(crate) const PROGRAMS: u8 = 1;
/// NAME.dvcol: descriptions, summaries and pages.
pub(crate) const DATASET: u8 = 3;
/// A database file inside: NAME.vcol.hist. What stands from 54 on is about the history.
const HISTORY: u8 = 2;
const HIST_WIDTH: usize = 54;
const HIST_USE: usize = 55;
const HIST_MOST: usize = 56;
const HIST_HELD: usize = 96;
const HIST_EVER: usize = 104;
const HIST_OFF: usize = 186;
const HIST_END: usize = 187;
/// Byte 51.
const ALWAYS: u8 = 1;
const GROWS: u8 = 2;
const VERSION: u8 = 4;
const DIFF: u8 = 8;
const IDENT: u8 = 32;
/// How many bytes stand between the prefix and the list, or the first block, of a file beside the data (.qvcol, .dvcol, .vcol.hist): its own uid, the uid of the data, revision, time and places.
pub(crate) const SIDE_LEN: usize = 256;
const OF: usize = 384;
const SIDE: usize = 448;

/// Its form, and that its bits go together.
pub(crate) fn check(h: &[u8]) -> Result<()> {
    let p = slice(h, 0, LEN as u64)?;
    need!(&p[..34] == HDR_MAGIC, Error::BadMagic { expected: "the first line of a vcol file" });
    need!(&p[34..50] == HDR_VERSION, Error::BadVersion { found: printable(&String::from_utf8_lossy(&p[34..50])) });
    let (f, s) = (p[KIND], p[STATE]);
    need!(s != 0, unsupported("written before the 256-byte header: export it with the program that wrote it"));
    need!(s & ALWAYS != 0 && s < 64, bad("header", "byte 51"));
    need!(p[SORT] != PROGRAMS, unsupported("a file of programs and rights (.qvcol), not one of data"));
    need!(p[SORT] != DATASET, unsupported("a file of summaries and pages (.dvcol), not one of data"));
    need!(p[SORT] != 4, unsupported("a file of settings (Config.vcol), not one of data"));
    need!(p[SORT] != 5 && p[SORT] != 6, unsupported("a package or a part of one (.pkg.vcol), not a file of data"));
    need!(!(9..=11).contains(&p[SORT]), unsupported("a file of descriptions (.avcol, .vvcol, .fvcol), not one of data"));
    need!(p[SORT] != 12, unsupported("the log of a file (.vcol.log), not a file of data"));
    need!(p[SORT] != 7 && p[SORT] != 8, unsupported("a lookup table (.ptn.lku, .ver.lku), not a file of data"));
    if p[SORT] == HISTORY {
        need!(f == DATABASE && s & !IDENT == ALWAYS | GROWS, bad("header", "a history is a database file that grows, and nothing else"));
        return history(p);
    }
    zero(&p[53..56], "S16: header")?;
    need!(f & ENCRYPTED != 2, unsupported("the file is of a kind that this release does not know"));
    let odd = (f & (ARCHIVE | FILES) != 0 && f & DATABASE == 0) || f & (ARCHIVE | FILES) == ARCHIVE | FILES || (s & DIFF != 0 && s & VERSION == 0) || (f & PARTITION != 0 && s & VERSION != 0) || (f & LOG != 0 && f & (DATABASE | PARTITION) != 0);
    need!(!odd, bad("header", "bits that do not go together"));
    Ok(())
}
/// What the first bytes of a history say about it. `p` has all of them.
fn history(p: &[u8]) -> Result<()> {
    let (most, held, ever) = (u64_at(p, HIST_MOST as u64)?, u64_at(p, HIST_HELD as u64)?, u64_at(p, HIST_EVER as u64)?);
    let width = match most {
        0 => 8,
        1..=0x100 => 1,
        0x101..=0x1_0000 => 2,
        0x1_0001..=0x1_0000_0000 => 4,
        _ => 8,
    };
    need!(p[HIST_WIDTH] == width, bad("header", "the index of the history does not fit its most entries"));
    need!(p[HIST_USE] < 6 && p[HIST_OFF] < 2, bad("header", "a history of a kind that this release does not know"));
    need!(held <= ever && (most == 0 || held <= most), bad("header", "the history holds more than it can"));
    zero(&p[SIZE..SIZE + 8], "S3: a file that grows gives no size")?;
    zero(&p[HIST_END..PLACES], "S16: header")
}
/// The form of the first bytes of a file with a list of objects, `sort` in byte 53: nothing of what a file of data may be, and all is allowed.
pub(crate) fn objects(h: &[u8], sort: u8) -> Result<()> {
    let p = slice(h, 0, LEN as u64)?;
    need!(&p[..34] == HDR_MAGIC, Error::BadMagic { expected: "the first line of a vcol file" });
    need!(&p[34..50] == HDR_VERSION, Error::BadVersion { found: printable(&String::from_utf8_lossy(&p[34..50])) });
    let what = match sort {
        PROGRAMS => "it does not say that this is a file of programs",
        DATASET => "it does not say that this is a file of summaries and pages",
        _ => "it does not say that this is a file of descriptions",
    };
    need!(p[KIND] == 0 && p[STATE] & !IDENT == ALWAYS && p[52..56] == [0xFF, sort, 0, 0], bad("header", what));
    Ok(())
}
/// What the first bytes of a .qvcol or a .dvcol say behind the prefix.
pub(crate) struct Beside {
    /// The uid of the data it is about; in the older form the id of the database, and zeros behind it.
    pub(crate) of: [u8; 64],
    /// How many first bytes there are.
    pub(crate) first: u64,
    pub(crate) revision: u64,
    pub(crate) time: u64,
    /// Place and size of the list, then of the contents.
    pub(crate) places: [u64; 4],
}
/// `h` is what `objects` has taken: is there enough of it, does its digest fit, and is nothing in it that has no meaning?
pub(crate) fn beside(h: &[u8]) -> Result<Beside> {
    let old = h[STATE] & IDENT == 0;
    let (first, at) = if old { (LEN + STAMP_LEN, LEN + 16) } else { (LEN + SIDE_LEN, SIDE) };
    need!(h.len() >= first, Error::Truncated { needed: first as u64, available: h.len() as u64 });
    let own = &h[..first];
    need!(digest(own)[..] == own[DIGEST..DIGEST + 32], Error::DigestMismatch { region: "header" });
    let mut of = [0; 64];
    if old {
        of[..16].copy_from_slice(&own[LEN..LEN + 16]);
    } else {
        of.copy_from_slice(&own[OF..SIDE]);
        need!(!is_zero(&own[LEN..LEN + 64]), bad("header", "a file with an identity that has no uid"));
        need!(!is_zero(&of), bad("header", "it does not say which data it is about"));
        zero(&own[LEN + 64..OF], "header")?;
        zero(&own[at + 48..], "header")?;
    }
    let n = |k: usize| u64_at(own, (at + 8 * k) as u64);
    Ok(Beside { of, first: first as u64, revision: n(0)?, time: n(1)?, places: [n(2)?, n(3)?, n(4)?, n(5)?] })
}
/// The first 512 bytes of a lookup table of partitions: form, uid and digest. The digest covers those of all that stands behind them.
#[cfg_attr(not(feature = "aead"), allow(dead_code))]
pub(crate) fn lookup(h: &[u8]) -> Result<()> {
    let own = slice(h, 0, (LEN + SIDE_LEN) as u64)?;
    need!(&own[..34] == HDR_MAGIC && &own[34..50] == HDR_VERSION, Error::BadMagic { expected: "the first line of a vcol file" });
    need!(own[KIND..56] == [0, ALWAYS | GROWS | IDENT, 0xFF, 7, 0, 0], bad("header", "it does not say that this is a lookup table"));
    let mut blank = own.to_vec();
    for r in [SIZE..SIZE + 8, DIGEST..DIGEST + 32, PLACES..PLACES + 48] {
        blank[r].fill(0);
    }
    need!(sha256(&blank)[..] == own[DIGEST..DIGEST + 32], Error::DigestMismatch { region: "header" });
    need!(!is_zero(&own[LEN..LEN + 64]), bad("header", "a file with an identity that has no uid"));
    zero(&own[56..DIGEST], "header")?;
    zero(&own[PLACES..LEN], "header")?;
    zero(&own[LEN + 64..SIDE], "header")?;
    zero(&own[SIDE + 48..], "header")
}
/// The first 512 bytes of the log of a file: form, uid and digest. Byte 464: it is switched off.
pub(crate) fn log(h: &[u8]) -> Result<()> {
    let own = slice(h, 0, (LEN + SIDE_LEN) as u64)?;
    need!(&own[..34] == HDR_MAGIC && &own[34..50] == HDR_VERSION, Error::BadMagic { expected: "the first line of a vcol file" });
    need!(own[KIND..56] == [LOG, ALWAYS | GROWS | IDENT, 0xFF, 12, 0, 0], bad("header", "it does not say that this is the log of a file"));
    need!(digest(own)[..] == own[DIGEST..DIGEST + 32], Error::DigestMismatch { region: "header" });
    need!(!is_zero(&own[LEN..LEN + 64]) && own[SIDE + 16] < 2, bad("header", "a log without a uid"));
    zero(&own[56..DIGEST], "header")?;
    zero(&own[DIGEST + 32..LEN], "header")?;
    zero(&own[LEN + 64..OF], "header")?;
    zero(&own[SIDE + 17..], "header")
}
#[cfg(test)]
pub(crate) fn new_log(uid: &[u8; 64], of: &[u8; 64]) -> Vec<u8> {
    let mut h = vec![0; LEN + SIDE_LEN];
    h[..34].copy_from_slice(HDR_MAGIC);
    h[34..50].copy_from_slice(HDR_VERSION);
    h[KIND..54].copy_from_slice(&[LOG, ALWAYS | GROWS | IDENT, 0xFF, 12]);
    h[LEN..LEN + 64].copy_from_slice(uid);
    h[OF..SIDE].copy_from_slice(of);
    let d = digest(&h);
    h[DIGEST..DIGEST + 32].copy_from_slice(&d);
    h
}
/// Whether these are the first bytes of a Vcol file.
pub(crate) fn is(h: &[u8]) -> bool {
    check(h).is_ok()
}
/// `h` is a prefix: 128 when an identity stands behind it, 256 in a file beside the data, 64 when salt and id do, else 0.
pub(crate) fn more(h: &[u8]) -> usize {
    if h[STATE] & IDENT != 0 { if (PROGRAMS..=DATASET).contains(&h[SORT]) || (7..=12).contains(&h[SORT]) { SIDE_LEN } else { IDENT_LEN } } else if stamped(h) { STAMP_LEN } else { 0 }
}
/// The older form of a file of a set, or of a version: salt and id behind the prefix.
fn stamped(h: &[u8]) -> bool {
    h[STATE] & IDENT == 0 && placed(h)
}
/// A file of a set of partitions, or a version: it has an id.
fn placed(h: &[u8]) -> bool {
    h[SORT] == 0 && (h[KIND] & PARTITION != 0 || h[STATE] & VERSION != 0)
}
fn id_at(h: &[u8]) -> usize {
    LEN + if h[STATE] & IDENT != 0 { 64 } else { 32 }
}
pub(crate) fn grows(h: &[u8]) -> bool {
    h[STATE] & GROWS != 0
}
/// 0: nothing, 1: only the structure, 3: everything.
pub(crate) fn encrypted(h: &[u8]) -> u8 {
    h[KIND] & ENCRYPTED
}
/// What stands outside of the digest, of signatures and of seals: size, digest, places of the repair bytes and salt. `h` may be longer or shorter than a prefix.
pub(crate) fn blank(h: &mut [u8]) {
    let data = is(h);
    let beside = h.len() > SORT && h.starts_with(HDR_MAGIC) && (h[SORT] == PROGRAMS || h[SORT] == DATASET || (9..=12).contains(&h[SORT]));
    if !data && !beside {
        return;
    }
    let salt = if data && stamped(h) { LEN..LEN + 32 } else { 0..0 };
    for r in [SIZE..SIZE + 8, DIGEST..DIGEST + 32, PLACES..PLACES + 48, salt] {
        if let Some(x) = h.get_mut(r) {
            x.fill(0);
        }
    }
}
/// The digest of a header, or of the prefix (and salt and id) alone.
pub(crate) fn digest(h: &[u8]) -> Hash {
    let mut own = h.to_vec();
    blank(&mut own);
    sha256(&own)
}
/// The prefix of a file that has no header of an image behind it that everybody may read: its digest covers only itself. -> its length.
pub(crate) fn alone(h: &[u8]) -> Result<usize> {
    check(h)?;
    let n = LEN + more(h);
    let own = slice(h, 0, n as u64)?;
    need!(digest(own)[..] == own[DIGEST..DIGEST + 32], Error::DigestMismatch { region: "S5: header" });
    Ok(n)
}
/// The prefix of a database file: it always grows, so it says nothing about rows and sizes.
pub(crate) fn database(h: &[u8]) -> Result<usize> {
    let n = alone(h)?;
    need!(h[KIND] & DATABASE != 0 && grows(h) && encrypted(h) == 0, bad("header", "it does not say that this is a database file"));
    vague(h)?;
    behind(h, 2)?;
    Ok(n)
}
fn vague(h: &[u8]) -> Result<()> {
    if h[SORT] == HISTORY {
        return zero(&h[PLACES..LEN], "S3: a file that grows gives no size");
    }
    zero(&h[SIZE..DIGEST], "S3: a file that grows gives no size")?;
    zero(&h[DIGEST + 32..LEN], "S3: a file that grows gives no size")
}
/// What stands between the prefix and the rest: nothing, salt and id of a file of the kind `kind`, or an identity, whose uid is never all zeros.
fn behind(h: &[u8], kind: u8) -> Result<()> {
    if h[STATE] & IDENT != 0 {
        let b = slice(h, LEN as u64, more(h) as u64)?;
        need!(!is_zero(&b[..64]), bad("header", "a file with an identity that has no uid"));
        if b.len() == SIDE_LEN {
            need!(!is_zero(&b[128..192]), bad("header", "it does not say which data it is about"));
            zero(&b[192..], "S16: header")?;
        }
        let set = placed(h);
        if set {
            stamp(h, kind)?;
        }
        return zero(&b[if set { 96 } else { 64 }..128], "S16: header");
    }
    if placed(h) { stamp(h, kind) } else { Ok(()) }
}
/// The id behind a prefix that has one.
fn stamp(h: &[u8], kind: u8) -> Result<()> {
    let id = slice(h, id_at(h) as u64, 32)?;
    need!(id[24..26] == [kind, 1], bad("header", "bad partition id"));
    need!(crate::integrity::crc32(0, &id[..28]) == u32_at(id, 28)?, Error::CrcMismatch { region: "S5: partition id" });
    Ok(())
}
/// The prefix of an image, whose header is `h` (all of it). Its digest, and salt and id. Not yet: what it says about the content. -> where the header of the image begins.
pub(crate) fn image(h: &[u8]) -> Result<usize> {
    check(h)?;
    need!(encrypted(h) == 0, unsupported("the file is encrypted"));
    need!(h[KIND] & (DATABASE | LOG) == 0, bad("header", "a database file or a log has no image at its start"));
    let n = more(h);
    behind(h, 1)?;
    need!(digest(h)[..] == h[DIGEST..DIGEST + 32], Error::DigestMismatch { region: "S5: header" });
    Ok(LEN + n)
}
/// What the prefix `h` says about the image: rows, columns, digests of metadata and data, and types (type, whether the column has settings).
pub(crate) fn agrees(h: &[u8], rows: u64, columns: u64, metadata: &[u8], data: &[u8], types: impl Iterator<Item = (u32, bool)>) -> Result<()> {
    let odd = |d: &str| bad("header", d);
    if grows(h) {
        vague(h)?;
    } else {
        need!(u64_at(h, 96)? == rows && u64_at(h, 104)? == columns, odd("another number of rows or columns than the table has"));
        need!(h[144..176] == *metadata && h[176..208] == *data, Error::DigestMismatch { region: "S6: header" });
    }
    for (t, set) in types {
        let named = type_bit(t, set).map_or(true, |k| h[TYPES + k / 8] >> (k % 8) & 1 != 0);
        need!(named, odd("a type is in the file that its header does not name"));
    }
    Ok(())
}
/// The place of a type in bytes 56 .. 88.
fn type_bit(t: u32, set: bool) -> Option<usize> {
    const NAMED: [u8; 18] = [13, 14, 15, 17, 18, 19, 16, 11, 12, 23, 24, 27, 21, 20, 22, 28, 6, 7];
    if is_decimal(t) {
        return Some(26);
    }
    if (0xE1..=0xF2).contains(&t) {
        return Some(NAMED[(t - 0xE1) as usize].into());
    }
    match (t, t >> 4) {
        (0xF3, _) => Some(32),
        (0x99, _) => Some(8),
        (0x43, _) if set => Some(25),
        (_, 3) => Some(3),
        (_, 4) => Some(1),
        (_, 5) => Some(0),
        (_, 6) => Some(2),
        (_, 7) => Some(4),
        (_, 8) => Some(8),
        (_, 9) => Some(10),
        (_, 10) => Some(5),
        (_, 11) => Some(9),
        _ => None,
    }
}
/// The prefix of a new image, without its digest: its types, rows and columns.
#[cfg(feature = "writer")]
pub(crate) fn new(rows: u64, columns: u64, metadata: &[u8], data: &[u8], types: impl Iterator<Item = (u32, bool)>) -> Vec<u8> {
    let mut h = [&HDR_MAGIC[..], &HDR_VERSION[..]].concat();
    h.resize(LEN, 0);
    h[STATE] = ALWAYS;
    h[52] = 0xFF;                                                      // all is allowed
    for k in types.filter_map(|(t, set)| type_bit(t, set)) {
        h[TYPES + k / 8] |= 1 << (k % 8);
    }
    h[96..104].copy_from_slice(&rows.to_le_bytes());
    h[104..112].copy_from_slice(&columns.to_le_bytes());
    h[144..176].copy_from_slice(metadata);
    h[176..208].copy_from_slice(data);
    h
}
/// Puts size and digest into the header `h` of a file of `size` bytes.
#[cfg(feature = "writer")]
pub(crate) fn finish(h: &mut [u8], size: u64) {
    let d = digest(h);
    h[DIGEST..DIGEST + 32].copy_from_slice(&d);
    resize(h, size);
}
/// The first bytes of the encrypted form of `file`, which will have `size` bytes: what may be done with it stays, everything else is hidden.
#[cfg(feature = "aead")]
pub(crate) fn sealed(file: &[u8], size: u64) -> Vec<u8> {
    let mut h = [&HDR_MAGIC[..], &HDR_VERSION[..]].concat();
    h.resize(LEN, 0);
    h[KIND] = ENCRYPTED;
    h[STATE] = ALWAYS;
    h[52] = if is(file) { file[52] } else { 0xFF };
    let d = digest(&h);
    h[DIGEST..DIGEST + 32].copy_from_slice(&d);
    resize(&mut h, size);
    h
}
/// The prefix of a new file with a list of objects, without its digest and size.
#[cfg(any(test, feature = "writer"))]
pub(crate) fn new_objects(sort: u8, objects: u64, kinds: &[u8; 32], list: &[u8], contents: &[u8]) -> Vec<u8> {
    let mut h = [&HDR_MAGIC[..], &HDR_VERSION[..], &[0, ALWAYS, 0xFF, sort, 0, 0], kinds].concat();
    h.resize(LEN, 0);
    h[96..104].copy_from_slice(&objects.to_le_bytes());
    h[144..176].copy_from_slice(list);
    h[176..208].copy_from_slice(contents);
    h
}
/// The first bytes of a new file beside the data, all of them: `h` is what [`new_objects`] gave. `of` zeros behind its first 16 bytes: the older form. `size`: of the whole file.
#[cfg(any(test, feature = "writer"))]
pub(crate) fn new_beside(mut h: Vec<u8>, of: &[u8; 64], revision: u64, time: u64, list: u64, contents: u64) -> Vec<u8> {
    let old = is_zero(&of[16..]);
    if old {
        h.extend(&of[..16]);
    } else {
        h[STATE] |= IDENT;
        h.extend(sha256(&h));
        h.extend([0u8; 31]);
        h.push(1);                                                     // a uid as good as any other
        h.extend([0u8; 64]);
        h.extend(of);
    }
    let first = if old { LEN + STAMP_LEN } else { LEN + SIDE_LEN } as u64;
    for n in [revision, time, first, list, first + list, contents] {
        h.extend(n.to_le_bytes());
    }
    h.resize(first as usize, 0);
    let d = digest(&h);
    h[DIGEST..DIGEST + 32].copy_from_slice(&d);
    size_of(&mut h, first + list + contents);
    h
}
/// What a file of `size` bytes without repair bytes says: for one whose repair bytes, seal or signature were taken off. Nothing changes in one that grows.
pub(crate) fn resize(h: &mut [u8], size: u64) {
    if h.len() < LEN || !is(h) || grows(h) {
        return;
    }
    size_of(h, size);
}
/// The same, for bytes that are known to be a prefix.
pub(crate) fn size_of(h: &mut [u8], size: u64) {
    h[SIZE..SIZE + 8].copy_from_slice(&size.to_le_bytes());
    h[PLACES..PLACES + 48].fill(0);
    h[PLACES + 32..PLACES + 40].copy_from_slice(&size.to_le_bytes());
}
/// S3, for a whole file of `all` bytes as it lies on the disk, whose repair bytes begin at `block`: its first bytes give its size, and where the repair bytes are. So nothing was cut off or put behind it.
pub(crate) fn fits(h: &[u8], all: u64, block: Option<u64>) -> Result<()> {
    check(h)?;
    if grows(h) {
        zero(&h[SIZE..SIZE + 8], "S3: a file that grows gives no size")?;
        return zero(&h[PLACES..PLACES + 48], "S3: a file that grows gives no size");
    }
    places(h, all, block)
}
/// Size and places of the repair bytes in a prefix that gives them.
pub(crate) fn places(h: &[u8], all: u64, block: Option<u64>) -> Result<()> {
    let size = u64_at(h, SIZE as u64)?;
    need!(size == all, extent(if size > all { "S3: the file was cut off" } else { "S3: something was put behind the file, or its last change did not end" }));
    let mut e = [0; 6];
    for (k, x) in e.iter_mut().enumerate() {
        *x = u64_at(h, (PLACES + 8 * k) as u64)?;
    }
    let right = match block {
        None => e == [0, 0, 0, 0, all, 0],
        Some(b) => e[0] == b && e.iter().step_by(2).all(|x| x % 8 == 0) && e[0].checked_add(e[1]) == Some(e[2]) && e[2].checked_add(e[3]) == Some(e[4]) && e[4].checked_add(e[5]) == Some(all),
    };
    need!(right, bad("header", "S3: the places of the repair bytes"));
    Ok(())
}
/// Salt and id of a partition file or a version, `None`: it is neither.
#[cfg(feature = "aead")]
pub(crate) fn id(h: &[u8]) -> Option<&[u8]> {
    if is(h) && placed(h) { h.get(id_at(h)..id_at(h) + 32) } else { None }
}

/// The first `size` bytes of a file, as if nothing stood behind them.
pub(crate) struct Bare<R> {
    from: R,
    size: u64,
    at: u64,
    /// Its first bytes, with that size.
    first: Vec<u8>,
}
impl<R: Read + Seek> Bare<R> {
    pub fn new(mut from: R, size: u64) -> Result<Self> {
        let mut first = Vec::new();
        from.seek(SeekFrom::Start(0))?;
        (&mut from).take(size.min(LEN as u64)).read_to_end(&mut first)?;
        resize(&mut first, size);
        Ok(Bare { from, size, at: 0, first })
    }
}
impl<R: Read + Seek> Read for Bare<R> {
    fn read(&mut self, out: &mut [u8]) -> std::io::Result<usize> {
        let left = usize::try_from(self.size.saturating_sub(self.at)).unwrap_or(usize::MAX).min(out.len());
        if left == 0 {
            return Ok(0);
        }
        let n = match usize::try_from(self.at).ok().and_then(|at| self.first.get(at..)).filter(|x| !x.is_empty()) {
            Some(x) => {
                let n = x.len().min(left);
                out[..n].copy_from_slice(&x[..n]);
                n
            }
            None => {
                self.from.seek(SeekFrom::Start(self.at))?;
                self.from.read(&mut out[..left])?
            }
        };
        self.at += n as u64;
        Ok(n)
    }
}
impl<R: Read + Seek> Seek for Bare<R> {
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

#[cfg(test)]
mod tests {
    use super::*;

    fn history(most: u64, width: u8) -> Vec<u8> {
        let mut h = vec![0u8; LEN];
        h[..34].copy_from_slice(HDR_MAGIC);
        h[34..50].copy_from_slice(HDR_VERSION);
        h[KIND] = DATABASE;
        h[STATE] = ALWAYS | GROWS;
        h[52] = 0xFF;
        h[SORT] = HISTORY;
        h[HIST_WIDTH] = width;
        h[HIST_USE] = 1;
        h[HIST_MOST..HIST_MOST + 8].copy_from_slice(&most.to_le_bytes());
        signed(h)
    }
    fn signed(mut h: Vec<u8>) -> Vec<u8> {
        let d = digest(&h);
        h[DIGEST..DIGEST + 32].copy_from_slice(&d);
        h
    }
    #[test]
    fn histories() {
        for (most, width) in [(1, 1), (256, 1), (257, 2), (65536, 2), (65537, 4), (1 << 32, 4), ((1 << 32) + 1, 8), (0, 8)] {
            assert_eq!(database(&history(most, width)).ok(), Some(LEN), "{most}");
            for other in [0u8, 1, 2, 3, 4, 8, 255] {
                assert_eq!(database(&history(most, other)).is_ok(), other == width, "{most} {other}");
            }
        }
        // every byte that must be zero, a use and a switch that do not exist, counts that cannot be, other bits, and a byte without its digest
        for (at, x) in (HIST_END..LEN).chain(SIZE..SIZE + 8).map(|k| (k, 1u8)).chain([(HIST_USE, 6), (HIST_OFF, 2), (HIST_HELD, 1), (KIND, DATABASE | 1), (KIND, 0), (STATE, ALWAYS), (SORT, 3)]) {
            let mut h = history(300, 2);
            h[at] = x;
            assert!(database(&signed(h)).is_err(), "byte {at}");
        }
        let mut h = history(300, 2);
        h[HIST_EVER] = 9;
        assert!(database(&h).is_err());
        assert!(database(&signed(h)).is_ok());
    }

    /// A history with an identity: 256 bytes more, with the uid of the data; everything else in them is zero.
    #[test]
    fn histories_of_data() {
        let full = |edit: &dyn Fn(&mut Vec<u8>)| {
            let mut h = history(300, 2);
            h[STATE] |= IDENT;
            h.resize(LEN + SIDE_LEN, 0);
            h[LEN..LEN + 64].fill(7);
            h[OF..SIDE].fill(9);
            edit(&mut h);
            database(&signed(h)).ok()
        };
        assert_eq!(full(&|_| ()), Some(LEN + SIDE_LEN));
        assert!(full(&|h| h[LEN..LEN + 64].fill(0)).is_none(), "no uid");
        assert!(full(&|h| h[OF..SIDE].fill(0)).is_none(), "of what?");
        assert!(full(&|h| h.truncate(LEN + 128)).is_none(), "cut off");
        for at in (LEN + 64..OF).chain(SIDE..LEN + SIDE_LEN) {
            assert!(full(&|h| h[at] = 1).is_none(), "byte {at}");
        }
    }
}
