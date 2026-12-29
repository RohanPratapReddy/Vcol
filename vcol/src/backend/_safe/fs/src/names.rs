//! Names of entries.
use crate::limits::{NAME_MOST, TARGET_MOST};
use crate::{need, Result};

pub fn name(p: &[u8]) -> Result<()> {
    need(!p.is_empty() && p.len() <= NAME_MOST, "a name is empty or too long")?;
    need(p != b"." && p != b"..", "a name is '.' or '..'")?;
    need(!p.iter().any(|&c| c == 0 || c == b'/'), "a name has a '/' or a zero in it")
}
/// The mark for names that are no UTF-8 has to be right.
pub fn marked(p: &[u8], raw: bool) -> Result<()> { need(std::str::from_utf8(p).is_err() == raw, "a name is marked wrongly as UTF-8 or as other bytes") }
pub fn target(p: &[u8]) -> Result<()> { need(!p.is_empty() && p.len() <= TARGET_MOST && !p.contains(&0), "the target of a link is empty, too long or has a zero in it") }
