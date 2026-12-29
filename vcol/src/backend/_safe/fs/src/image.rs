//! Reading the flat copies (fs/check.h): numbers with the lowest byte first, nothing between them.
use crate::limits::{COPY_MOST, ID_MOST};
use crate::{need, no, Refusal, Result};

pub struct Reader<'a> { rest: &'a [u8] }
impl<'a> Reader<'a> {
    /// Checks the four letters and the version 1.
    pub fn new(p: &'a [u8], magic: &[u8; 4]) -> Result<Self> {
        need(p.len() <= COPY_MOST, "the copy is too large")?;
        let mut r = Reader { rest: p };
        need(r.take(4)? == magic, "this is another kind of copy")?;
        need(r.u32()? == 1, "a copy of another version")?;
        Ok(r)
    }
    pub fn take(&mut self, n: usize) -> Result<&'a [u8]> {
        let (a, b) = self.rest.split_at_checked(n).ok_or_else(|| Refusal("the copy is too short".into()))?;
        self.rest = b;
        Ok(a)
    }
    fn array<const N: usize>(&mut self) -> Result<[u8; N]> { self.take(N)?.try_into().map_err(|_| Refusal("the copy is too short".into())) }
    pub fn u32(&mut self) -> Result<u32> { Ok(u32::from_le_bytes(self.array()?)) }
    pub fn i32(&mut self) -> Result<i32> { Ok(i32::from_le_bytes(self.array()?)) }
    pub fn u64(&mut self) -> Result<u64> { Ok(u64::from_le_bytes(self.array()?)) }
    pub fn i64(&mut self) -> Result<i64> { Ok(i64::from_le_bytes(self.array()?)) }
    /// A number of things with `each` bytes that still have to come: no more than `most`, and they have to be there. So a wrong number never takes memory.
    pub fn count(&self, n: u32, most: usize, each: usize) -> Result<usize> {
        let n = usize::try_from(n).map_err(|_| Refusal("too many".into()))?;
        need(n <= most, "more than there may be")?;
        match n.checked_mul(each) {
            Some(b) if b <= self.rest.len() => Ok(n),
            _ => no("the copy is too short"),
        }
    }
    /// The next `n` bytes as a reader of their own.
    pub fn part(&mut self, n: usize) -> Result<Reader<'a>> { Ok(Reader { rest: self.take(n)? }) }
    /// Nothing may be left.
    pub fn end(self) -> Result<()> { need(self.rest.is_empty(), "something stands behind the end of the copy") }
}
/// The next free id or blob: every one that was given is smaller.
pub fn next_id(x: u64, least: u64) -> Result<u64> { need(x >= least && x <= ID_MOST, "the next free number cannot be")?; Ok(x) }
