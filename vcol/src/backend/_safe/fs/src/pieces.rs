//! One row of the pieces of a file.
use crate::image::{next_id, Reader};
use crate::limits::{BLOB_MOST, FIRST, LEVELS_MOST, NODES_MOST, SIZE_MOST};
use crate::{need, no, Refusal, Result};
use std::collections::HashSet;

pub fn check(p: &[u8]) -> Result<()> {
    let mut r = Reader::new(p, b"VFSP")?;
    let (file, row, level, n, length) = (r.u64()?, r.u64()?, r.u32()?, r.u32()?, r.u64()?);
    let (next, blobs) = (next_id(r.u64()?, FIRST)?, next_id(r.u64()?, 1)?);
    let given = |id: u64| id >= FIRST && id < next;
    need(given(file) && given(row), "an id that was never given")?;
    need(level <= LEVELS_MOST && length <= SIZE_MOST, "too many levels, or too long")?;
    let n = r.count(n, NODES_MOST, 32)?;
    need(level == 0 || n > 0, "a row above others names none")?;
    let mut rows = HashSet::new();
    let mut sum = 0u64;
    for k in 0..n {
        let (kind, raw, place, off, len) = (r.u32()?, r.u32()?, r.u64()?, r.u64()?, r.u64()?);
        let bad = |why: &str| Refusal(format!("piece {k}: {why}"));
        if len == 0 { return Err(bad("it is empty")); }
        sum = sum.checked_add(len).ok_or_else(|| bad("too long"))?;
        match (kind, level) {
            (1, 0) => {
                if place == 0 || place >= blobs || raw == 0 || raw > BLOB_MOST { return Err(bad("a blob that cannot be")); }
                if off.checked_add(len).is_none_or(|end| end > u64::from(raw)) { return Err(bad("it is not inside its blob")); }
            }
            (2, 0) => if raw != 0 || place != 0 || off != 0 { return Err(bad("zeros say more than they may")); },
            (3, 1..) => {
                if raw != 0 || off != 0 { return Err(bad("a row says more than it may")); }
                if !given(place) || place == file || place == row { return Err(bad("a row that cannot be")); }
                if !rows.insert(place) { return Err(bad("a row is named twice")); }
            }
            _ => return Err(bad("a kind that does not belong here")),
        }
    }
    r.end()?;
    if sum != length { return no(format!("the pieces have {sum} bytes together, not {length}")); }
    Ok(())
}
