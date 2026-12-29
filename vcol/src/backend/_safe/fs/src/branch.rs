//! One branch of the tree of folders. Ids are looked for in a set, not by sorting as in C.
use crate::image::{next_id, Reader};
use crate::limits::{DEEP_MOST, FIRST, NAME_MOST, NODES_MOST, ROOT, SIZE_MOST, SMALL_MOST, TARGET_MOST};
use crate::masks::{Kind, Perm};
use crate::{names, need, no, Refusal, Result};
use std::collections::HashSet;

const OWN_GRANTS: u32 = 1;
const RAW_NAME: u32 = 2;
/// The file has several names: link is the id of its shared row, which has all but the name.
const SHARED: u32 = 4;
const ATTRS: u32 = 8;
const VERSIONS: u32 = 16;
const NODE: usize = 104;

struct Before<'a> { parent: i32, name: &'a [u8] }
/// What later nodes ask about an earlier one: how deep it lies, and whether entries may stand below it.
struct Above { deep: usize, holds: bool }

struct Ids { seen: HashSet<u64>, next: u64 }
impl Ids {
    fn given(&self, id: u64) -> Result<()> { need(id >= FIRST && id < self.next, "an id that was never given") }
    /// Every id has one place in the whole file, so it can come only once in a branch.
    fn once(&mut self, id: u64) -> Result<()> { self.given(id)?; if self.seen.insert(id) { Ok(()) } else { no(format!("id {id} is there twice")) } }
}
fn slice<'a>(bytes: &'a [u8], at: &mut usize, start: u32, len: u32, most: usize) -> Result<&'a [u8]> {
    let (start, len) = (usize::try_from(start), usize::try_from(len));
    let (Ok(start), Ok(len)) = (start, len) else { return no("a text is not where it should be") };
    need(start == *at && len <= most, "a text is not where it should be, or too long")?;      // one behind the other, so nothing is read twice and nothing is left over
    let end = start.checked_add(len).ok_or_else(|| Refusal("a text is too long".into()))?;
    *at = end;
    bytes.get(start..end).ok_or_else(|| Refusal("a text ends behind the copy".into()))
}

pub fn check(p: &[u8]) -> Result<()> {
    let mut r = Reader::new(p, b"VFSB")?;
    let id = r.u64()?;
    let mut ids = Ids { seen: HashSet::new(), next: next_id(r.u64()?, FIRST)? };
    let (form, npath, nnode, nbytes, nlow, nhigh) = (r.u32()?, r.u32()?, r.u32()?, r.u32()?, r.u32()?, r.u32()?);
    need(form <= 1, "neither the entries of a folder nor a range of them")?;
    let npath = r.count(npath, DEEP_MOST, 8)?;
    if id == ROOT { need(form == 0 && npath == 0, "the top branch says that it is somewhere else")?; } else { ids.once(id)?; need(form == 1 || npath > 0, "a second top branch")?; }
    for _ in 0..npath { let x = r.u64()?; ids.once(x)?; }
    let nnode = r.count(nnode, NODES_MOST, NODE)?;
    let mut nodes = r.part(nnode * NODE)?;
    let nbytes = r.count(nbytes, usize::MAX, 1)?;
    let bytes = r.take(nbytes)?;
    let (nlow, nhigh) = (r.count(nlow, NAME_MOST, 1)?, r.count(nhigh, NAME_MOST, 1)?);
    let (low, high) = (r.take(nlow)?, r.take(nhigh)?);
    r.end()?;
    need(form == 1 || (low.is_empty() && high.is_empty()), "only a range lies between two names")?;

    let mut above: Vec<Above> = Vec::with_capacity(nnode);
    let mut before: Option<Before> = None;
    let (mut at, mut index) = (0usize, None);
    for k in 0..nnode {
        let one = node(&mut nodes, bytes, &mut at, &mut ids, &above, before.as_ref(), npath, (low, high), &mut index).map_err(|e| Refusal(format!("node {k}: {e}")))?;
        above.push(one.0);
        before = Some(one.1);
    }
    nodes.end()?;
    need(at == bytes.len(), "there are texts that belong to no node")
}

#[allow(clippy::too_many_arguments)]
fn node<'a>(r: &mut Reader<'_>, bytes: &'a [u8], at: &mut usize, ids: &mut Ids, above: &[Above], before: Option<&Before<'_>>, npath: usize, range: (&[u8], &[u8]), index: &mut Option<bool>) -> Result<(Above, Before<'a>)> {
    let (kind, parent, name_at, name_len, target_at, target_len, mode, marks) = (r.u32()?, r.i32()?, r.u32()?, r.u32()?, r.u32()?, r.u32()?, r.u32()?, r.u32()?);
    let (key, ext, link, size, mtime) = (r.u64()?, r.u64()?, r.u64()?, r.u64()?, r.i64()?);
    let (perm, owner, group, policy) = (r.u64()?, r.u64()?, r.u64()?, r.u64()?);
    let name = slice(bytes, at, name_at, name_len, NAME_MOST)?;
    let target = slice(bytes, at, target_at, target_len, TARGET_MOST)?;
    names::name(name)?;

    // Its place: below a folder that came before and has its entries here, and behind all nodes of earlier folders.
    let deep = if parent == -1 { 1 } else {
        let up = usize::try_from(parent).ok().and_then(|p| above.get(p)).ok_or_else(|| Refusal("the folder above it does not come before it".into()))?;
        need(up.holds, "it lies below something that has no entries here")?;
        up.deep + 1
    };
    need(npath + deep <= DEEP_MOST, "too many folders in each other")?;
    if let Some(b) = before {
        need(parent >= b.parent, "the nodes are not in their order")?;
        need(parent > b.parent || name > b.name, "the names do not rise")?;
    }
    if parent == -1 {
        need(range.0.is_empty() || name >= range.0, "a name before the range")?;
        need(range.1.is_empty() || name < range.1, "a name behind the range")?;
    }
    ids.once(key)?;

    let branch = kind == 4;
    need(*index.get_or_insert(branch) == branch, "an index with entries, or entries with an index")?;
    if branch {
        need(link == key && parent == -1, "a range that is not named as it should be")?;
        need(ext == 0 && size == 0 && mtime == 0 && mode == 0 && marks == 0 && perm == 0 && owner == 0 && group == 0 && policy == 0 && target.is_empty(), "a range says more than it may")?;
        return Ok((Above { deep, holds: false }, Before { parent, name }));
    }
    let kind = match kind { 1 => Kind::Folder, 2 => Kind::File, 3 => Kind::Link, _ => return no("unknown kind") };
    need(marks & !(OWN_GRANTS | RAW_NAME | SHARED | ATTRS | VERSIONS) == 0, "unknown marks")?;
    names::marked(name, marks & RAW_NAME != 0)?;
    if marks & SHARED != 0 {
        need(kind == Kind::File && marks & !(SHARED | RAW_NAME) == 0, "a name of something that cannot have several")?;
        need(size == 0 && mtime == 0 && mode == 0 && perm == 0 && owner == 0 && group == 0 && policy == 0 && target.is_empty() && ext < ids.next, "a name of a shared file says more than it may")?;
        ids.given(link)?;      // not once: two of its names may be in one branch
        return Ok((Above { deep, holds: false }, Before { parent, name }));
    }
    need(marks & VERSIONS == 0 || kind == Kind::File, "versions of something that is no file")?;
    Perm::new(mode, perm, kind)?;
    need(owner != 0 && owner < ids.next && group < ids.next && policy < ids.next && ext < ids.next, "owner, group, policy or extension has an id that was never given")?;
    if link != 0 { ids.once(link)?; }
    match kind {
        Kind::Folder => need(size == 0 && ext == 0 && target.is_empty(), "a folder says more than it may")?,
        Kind::File if !target.is_empty() => need(link == 0 && target.len() <= SMALL_MOST && u64::try_from(target.len()) == Ok(size), "bytes in the tree that cannot be")?,      // a small file
        Kind::File => need(size <= SIZE_MOST && (link != 0) == (size != 0), "the size of a file cannot be")?,
        Kind::Link => { names::target(target)?; need(link == 0 && size == 0 && ext == 0, "a link says more than it may")?; }
    }
    Ok((Above { deep, holds: kind == Kind::Folder && link == 0 }, Before { parent, name }))
}
