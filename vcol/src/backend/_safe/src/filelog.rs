//! `NAME.vcol.log`: what was done with the file beside it, and what went wrong (SPEC 20.16). A header of 512 bytes, then blocks. Every block names the digest of the one before it, so damage, and a block
//! that is missing in the middle, are seen. This is no protection against somebody who writes such a file on purpose.
//!
//! The form of all blocks is looked at here. The records stay packed: whoever unpacks one gives it no more room than its head says, which is 1 MiB at most.
use crate::error::{bad, need, Error, Result};
use crate::format::{slice, u32_at, u64_at, zero};
use crate::integrity::{sha256, Hash};
use crate::prefix;

/// The whole file.
pub const MAX_BYTES: u64 = 32 << 20;
/// The records of one block, unpacked.
pub const MAX_BLOCK: u32 = 1 << 20;
const FIRST: u64 = 512;
const HEAD: u64 = 80;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Log {
    /// The uid of the data file it speaks about; zeros: the file has none.
    pub of: [u8; 64],
    pub off: bool,
    pub blocks: u64,
    pub records: u64,
    /// Number of the next record.
    pub next: u64,
    /// Where the last good block ends.
    pub end: u64,
    /// What the next block has to begin with.
    pub last: Hash,
    /// Everything behind the header is right.
    pub whole: bool,
}

/// `b`: the file as it lies on the disk. An error: its header is wrong, so nothing in it can be used. Else the good blocks at its beginning.
pub fn open(b: &[u8]) -> Result<Log> {
    need!(b.len() as u64 <= MAX_BYTES, Error::LimitExceeded { limit: "bytes of a log", value: b.len() as u64, max: MAX_BYTES });
    let h = slice(b, 0, FIRST)?;
    prefix::log(h)?;
    let mut log = Log { of: [0; 64], off: h[464] == 1, blocks: 0, records: 0, next: 0, end: FIRST, last: [0; 32], whole: true };
    log.of.copy_from_slice(&h[384..448]);
    log.last.copy_from_slice(&h[112..144]);
    while log.end < b.len() as u64 {
        if block(b, &mut log).is_err() {
            log.whole = false;
            break;
        }
    }
    Ok(log)
}
fn block(b: &[u8], log: &mut Log) -> Result<()> {
    let odd = || bad("log", "a block");
    let h = slice(b, log.end, HEAD)?;
    let (n, first) = (u64::from(u32_at(h, 4)?), u64_at(h, 8)?);
    let (from, to, raw, long) = (u64_at(h, 16)?, u64_at(h, 24)?, u32_at(h, 32)?, u32_at(h, 36)?);
    need!(&h[..4] == b"VLG1" && n >= 1 && from <= to && raw <= MAX_BLOCK && long >= 1 && long <= raw && n <= u64::from(raw) / 16, odd());
    // numbers rise, and none is given twice; the oldest blocks may be gone
    need!(first >= log.next && first.checked_add(n).is_some(), odd());
    zero(&h[41..48], "log")?;
    let own = slice(b, log.end + HEAD, u64::from(long))?;
    let end = (log.end + HEAD + u64::from(long)).next_multiple_of(8);
    zero(slice(b, log.end + HEAD + u64::from(long), end - (log.end + HEAD + u64::from(long)))?, "log")?;
    need!(sha256(&[&log.last[..], &h[..48], own].concat())[..] == h[48..80], Error::DigestMismatch { region: "log" });
    log.last.copy_from_slice(&h[48..80]);
    log.blocks += 1;
    log.records += n;
    log.next = first + n;
    log.end = end;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn file(blocks: &[(u32, u64, &[u8])]) -> Vec<u8> {
        let mut b = prefix::new_log(&[7; 64], &[9; 64]);
        let mut last: Hash = b[112..144].try_into().unwrap();
        for (n, first, own) in blocks {
            let mut h = b"VLG1".to_vec();
            h.extend(n.to_le_bytes());
            h.extend(first.to_le_bytes());
            h.extend(5u64.to_le_bytes());
            h.extend(6u64.to_le_bytes());
            h.extend([own.len() as u32; 2].iter().flat_map(|x| x.to_le_bytes()));
            h.extend([2, 0, 0, 0, 0, 0, 0, 0]);
            last = sha256(&[&last[..], &h[..], own].concat());
            h.extend(last);
            h.extend(*own);
            crate::integrity::pad8(&mut h);
            b.extend(h);
        }
        b
    }
    #[test]
    fn whole_and_damaged() {
        let good = file(&[(1, 0, &[1; 21]), (2, 1, &[2; 40]), (1, 9, &[3; 16])]);
        let l = open(&good).unwrap();
        assert_eq!((l.of, l.blocks, l.records, l.next, l.end, l.whole, l.off), ([9; 64], 3, 4, 10, good.len() as u64, true, false));
        assert!(open(&file(&[])).unwrap().whole);
        for k in 0..good.len() {
            let mut b = good.clone();
            b[k] ^= 1;
            let r = open(&b);
            assert!(if k < 512 { r.is_err() } else { !r.unwrap().whole }, "byte {k}");
        }
        for n in 0..good.len() {
            match open(&good[..n]) {
                Ok(l) => assert!(n >= 512 && l.end <= n as u64 && (l.whole == (l.end == n as u64))),
                Err(_) => assert!(n < 512),
            }
        }
        // a block that is missing in the middle, numbers that fall, more than 1 MiB
        let (a, c) = (file(&[(1, 0, &[1; 24])]).len(), file(&[(1, 0, &[1; 24]), (1, 1, &[2; 24])]).len());
        let three = file(&[(1, 0, &[1; 24]), (1, 1, &[2; 24]), (1, 2, &[3; 24])]);
        assert_eq!(open(&[&three[..a], &three[c..]].concat()).unwrap().blocks, 1);
        assert_eq!(open(&file(&[(1, 5, &[1; 24]), (1, 4, &[2; 24])])).unwrap().blocks, 1);
        assert_eq!(open(&file(&[(1, 0, &vec![0; (1 << 20) + 8])])).unwrap().blocks, 0);
    }
}
