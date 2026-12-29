//! What stands beside the tree: files with several names, extended attributes, older versions.
use crate::image::{next_id, Reader};
use crate::limits::{ATTRS_COUNT, ATTRS_MOST, ATTR_MOST, ATTR_NAME_MOST, FIRST, ID_MOST, NAMES_MOST, SIZE_MOST, VERSIONS_MOST};
use crate::masks::{Kind, Perm};
use crate::{need, no, Refusal, Result};
use std::collections::HashSet;

/// The marks of a node that a shared row may have: own GRANTs, attributes, versions.
const MARKS: u32 = 1 | 8 | 16;

/// A file with several names: all of it but the names.
pub fn shared(p: &[u8]) -> Result<()> {
    let mut r = Reader::new(p, b"VFSH")?;
    let next = next_id(r.u64()?, FIRST)?;
    let (id, names, tenant, mode, marks) = (r.u64()?, r.u64()?, r.u64()?, r.u32()?, r.u32()?);
    let (link, size, _mtime) = (r.u64()?, r.u64()?, r.i64()?);
    let (perm, owner, group, policy) = (r.u64()?, r.u64()?, r.u64()?, r.u64()?);
    r.end()?;
    let given = |x: u64| x >= FIRST && x < next;
    need(given(id) && (tenant == 0 || given(tenant)), "an id that was never given")?;
    need((1..=NAMES_MOST).contains(&names), "a file with no name, or with too many")?;
    need(marks & !MARKS == 0, "unknown marks")?;
    need((link == 0) == (size == 0) && size <= SIZE_MOST && (link == 0 || (given(link) && link != id)), "the size of a file cannot be")?;
    Perm::new(mode, perm, Kind::File)?;
    need(owner != 0 && owner < next && group < next && policy < next, "owner, group or policy has an id that was never given")
}

/// The attributes of an entry. Their names rise, so none is there twice.
pub fn attributes(p: &[u8]) -> Result<()> {
    let mut r = Reader::new(p, b"VFSA")?;
    let id = r.u64()?;
    let next = next_id(r.u64()?, FIRST)?;
    need(id == crate::limits::ROOT || (id >= FIRST && id < next), "attributes of an id that was never given")?;
    let n = r.u32()?;
    let n = r.count(n, ATTRS_COUNT, 8)?;
    need(n > 0, "an empty list")?;
    let mut last: Option<&[u8]> = None;
    let mut sum = 4usize;
    for k in 0..n {
        let bad = |why: &str| Refusal(format!("attribute {k}: {why}"));
        let (name, value) = (r.u32()?, r.u32()?);
        let (name, value) = (r.count(name, ATTR_NAME_MOST, 1)?, r.count(value, ATTR_MOST, 1)?);
        let name = r.take(name)?;
        if name.is_empty() || name.contains(&0) { return Err(bad("a name that cannot be")); }
        if last.is_some_and(|l| l >= name) { return Err(bad("the names do not rise")); }
        r.take(value)?;
        sum = sum.checked_add(8 + name.len() + value).ok_or_else(|| bad("too long"))?;
        last = Some(name);
    }
    need(sum <= ATTRS_MOST, "too many bytes")?;
    r.end()
}

/// The older versions of a file. Each is a file of its own.
pub fn versions(p: &[u8]) -> Result<()> {
    let mut r = Reader::new(p, b"VFSV")?;
    let id = r.u64()?;
    let next = next_id(r.u64()?, FIRST)?;
    let given = |x: u64| x >= FIRST && x < next;
    need(given(id), "versions of an id that was never given")?;
    let n = r.u32()?;
    let n = r.count(n, VERSIONS_MOST, 48)?;
    need(n > 0, "an empty list")?;
    let (mut last, mut files) = (0u64, HashSet::new());
    for _ in 0..n {
        let (number, file, size, _mtime, by, _saved) = (r.u64()?, r.u64()?, r.u64()?, r.i64()?, r.u64()?, r.i64()?);
        need(number > last && number <= ID_MOST, "the numbers do not rise")?;
        need(given(file) && file != id && files.insert(file), "a version whose bytes are not its own")?;
        need(size > 0 && size <= SIZE_MOST, "the size of a version cannot be")?;
        if by == 0 || by >= next { return no(format!("version {number} is by somebody who was never there")); }
        last = number;
    }
    r.end()
}
