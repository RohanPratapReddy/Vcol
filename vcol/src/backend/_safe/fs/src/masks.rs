//! Masks of rights and the three ways to keep them. The same sums as fs/permissions/permissions.c, written from the table in the design and not from that code.
use crate::{need, Result};

pub const READ: u16 = 1 << 0;
pub const WRITE: u16 = 1 << 1;
pub const APPEND: u16 = 1 << 2;
pub const DELETE: u16 = 1 << 3;
pub const EXECUTE: u16 = 1 << 4;
pub const EXPORT: u16 = 1 << 5;
pub const WRITE_ACL: u16 = 1 << 6;
pub const AUDIT: u16 = 1 << 7;
pub const READ_META: u16 = 1 << 8;
pub const WRITE_META: u16 = 1 << 9;
pub const LOCK: u16 = 1 << 10;
pub const RENAME: u16 = 1 << 11;
pub const DISCOVER: u16 = 1 << 12;
pub const DELEGATE: u16 = 1 << 13;
pub const READ_ACL: u16 = 1 << 14;
pub const OWN: u16 = 1 << 15;

/// Each right of 16 bits, and the bit of the mask of 8 bits that it belongs to.
const GROUP: [(u16, u8); 16] = [
    (READ, 0), (READ_META, 0), (DISCOVER, 0), (WRITE, 1), (WRITE_META, 1), (LOCK, 1), (APPEND, 2), (DELETE, 3), (RENAME, 3), (EXECUTE, 4), (EXPORT, 5), (WRITE_ACL, 6), (DELEGATE, 6), (READ_ACL, 6), (OWN, 6), (AUDIT, 7),
];
pub fn widen(m: u8) -> u16 { GROUP.iter().filter(|g| m >> g.1 & 1 == 1).fold(0, |a, g| a | g.0) }
/// A group only when all of its rights are there: every missing right takes its group away.
pub fn narrow(m: u16) -> u8 { GROUP.iter().filter(|g| m & g.0 == 0).fold(0xFF, |a, g| a & !(1 << g.1)) }

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind { Folder, File, Link }
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Class { Owner = 0, Group = 1, Others = 2 }
/// The rights of owner, group and others, in one of the three modes.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Perm { Linux(u16), Mask8([u8; 3]), Mask16([u16; 3]) }

impl Perm {
    /// Checked for an entry of this kind.
    pub fn new(mode: u32, perm: u64, kind: Kind) -> Result<Perm> {
        let b = perm.to_be_bytes();
        let [zero, one, o0, o1, g0, g1, r0, r1] = b;
        match mode {
            0 => {
                let m = u16::from_be_bytes([r0, r1]);
                let format = match kind { Kind::Folder => 0o04, Kind::File => 0o10, Kind::Link => 0o12 };
                need(perm == u64::from(m) && m >> 12 == format, "the letters of Linux do not fit the kind of the entry")?;
                Ok(Perm::Linux(m))
            }
            1 => { need(perm >> 24 == 0, "a mask of 8 bits is too large")?; Ok(Perm::Mask8([g1, r0, r1])) }
            2 => { need(zero == 0 && one == 0, "a mask of 16 bits is too large")?; Ok(Perm::Mask16([u16::from_be_bytes([o0, o1]), u16::from_be_bytes([g0, g1]), u16::from_be_bytes([r0, r1])])) }
            _ => crate::no("an unknown way to keep rights"),
        }
    }
    /// What one class has. With Linux the owner always sees and changes rights and time.
    pub fn class(&self, kind: Kind, who: Class) -> u16 {
        let k = who as usize;
        match *self {
            Perm::Mask16([a, b, c]) => match who { Class::Owner => a, Class::Group => b, Class::Others => c },
            Perm::Mask8([a, b, c]) => widen(match who { Class::Owner => a, Class::Group => b, Class::Others => c }),
            Perm::Linux(m) => {
                let bits = m >> (6 - 3 * k);
                let mut r = 0;
                if bits & 4 != 0 { r |= READ | READ_META | DISCOVER | EXPORT; }
                if bits & 2 != 0 { r |= WRITE | WRITE_META | LOCK | APPEND; if kind == Kind::Folder { r |= DELETE | RENAME; } }
                if bits & 1 != 0 { r |= EXECUTE; }
                if who == Class::Owner { r |= READ_META | WRITE_META | READ_ACL | WRITE_ACL | DISCOVER; }
                r
            }
        }
    }
}
