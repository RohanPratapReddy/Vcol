//! The second look at the file system of Vcol (vcol/src/backend/fs). The C code hands over a flat copy of what it has read, or is about to write, and this crate finds out by itself
//! whether every rule holds. It takes nothing for granted that C has checked, and where it can it goes another way than C, so that one mistake is not made twice.
//!
//! No unsafe code but in `ffi`, no dependencies, no files, no network. Every length is checked before memory is taken, every sum for overflow. A panic becomes a refusal.
#![deny(unsafe_code)]
pub mod branch;
#[allow(unsafe_code)]
pub mod ffi;
pub mod image;
pub mod limits;
pub mod masks;
pub mod names;
pub mod pieces;
pub mod rights;
pub mod side;

/// Why something was refused.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Refusal(pub String);
impl std::fmt::Display for Refusal {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result { f.write_str(&self.0) }
}
impl std::error::Error for Refusal {}
pub type Result<T> = std::result::Result<T, Refusal>;
/// A refusal with this reason.
pub fn no<T>(why: impl Into<String>) -> Result<T> { Err(Refusal(why.into())) }
/// `ok`, or a refusal with this reason.
pub fn need(ok: bool, why: &str) -> Result<()> { if ok { Ok(()) } else { no(why) } }
