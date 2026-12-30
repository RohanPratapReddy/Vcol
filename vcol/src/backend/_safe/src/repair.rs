//! Repair bytes (block `FEC5`, SPEC 19.10) stand behind everything else in a file, and nobody protects them: whoever changes them changes only what a repair would do. This reader takes them off
//! and never repairs. The first bytes of the file say where they are and how large the file is, outside of every digest: that has to fit, and what comes out of here says it of itself.
use crate::error::{bad, need, Error, Result};
use crate::format::{slice, u64_at, FEC_TAIL};
use crate::prefix;

const FOOTER: u64 = 72;
/// The head of the block, 32 bytes, and the footer.
const LEAST: u64 = 32 + FOOTER;

/// Where a file of `size` bytes ends without its repair bytes. `None`: it has none.
pub(crate) fn end(size: u64, read: &mut dyn FnMut(u64, u64) -> Result<Vec<u8>>) -> Result<Option<u64>> {
    if size < FOOTER {
        return Ok(None);
    }
    let f = read(size - FOOTER, FOOTER)?;
    if !f.ends_with(FEC_TAIL) {
        return Ok(None);
    }
    let odd = || bad("FEC5", "a footer that does not fit the file");
    let (start, data, len) = (u64_at(&f, 8)?, u64_at(&f, 16)?, u64_at(&f, 24)?);
    need!(slice(&f, 0, 8)? == b"FEC5\x01\0\0\0" && start % 8 == 0 && start < size && len == size - start && len >= LEAST, odd());
    need!(data > 0 && data <= start && start - data < 8, odd());
    let pad = read(data, start - data)?;
    need!(pad.iter().all(|&x| x == 0), odd());
    Ok(Some(data))
}
/// Where a whole file ends without its repair bytes, with rule S3: its first bytes give its size and say where the repair bytes are, so nothing was cut off or put behind it.
pub(crate) fn whole(size: u64, read: &mut dyn FnMut(u64, u64) -> Result<Vec<u8>>) -> Result<u64> {
    whole_with(prefix::fits, size, read)
}
/// The same for a file with a list of objects, whose prefix has been looked at.
pub(crate) fn whole_objects(b: &[u8]) -> Result<u64> {
    whole_with(prefix::places, b.len() as u64, &mut from(b))
}
/// The same for a file that is read piece by piece. `fits` compares its first bytes, its size and the place of its repair bytes.
pub(crate) fn whole_with(fits: fn(&[u8], u64, Option<u64>) -> Result<()>, size: u64, read: &mut dyn FnMut(u64, u64) -> Result<Vec<u8>>) -> Result<u64> {
    let end = end(size, read)?;
    let block = match end {
        Some(_) => Some(u64_at(&read(size - FOOTER, FOOTER)?, 8)?),
        None => None,
    };
    fits(&read(0, size.min(prefix::LEN as u64))?, size, block)?;
    Ok(end.unwrap_or(size))
}
/// The bytes `off .. off + len` of a file in memory, for [`end`].
pub(crate) fn from(b: &[u8]) -> impl FnMut(u64, u64) -> Result<Vec<u8>> + '_ {
    move |off, len| slice(b, off, len).map(<[u8]>::to_vec).map_err(|_| Error::Truncated { needed: off.saturating_add(len), available: b.len() as u64 })
}
