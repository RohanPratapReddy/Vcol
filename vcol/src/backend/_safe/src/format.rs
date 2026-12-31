//! Constants of versions 5 and 6, type codes, and reading numbers from bytes without ever leaving them.
use crate::error::{need, Error, Result};

pub const HDR_MAGIC: &[u8; 34] = b"volumetric columnar storage format";
pub const HDR_VERSION: &[u8; 16] = b"v0000.0000.00000";
/// From where the header of an image begins (256, or 320 with salt and id) to its tables.
pub const FIXED_HEADER_LEN: u64 = 200;
pub const MIN_HLEN: u64 = 480;
/// A partition file and a version have a salt and an id behind the first 256 bytes, 32 bytes each.
pub const STAMP_LEN: usize = 64;
/// A file with an identity has 128 bytes there: its uid (64), then zeros.
pub const IDENT_LEN: usize = 128;
pub const FOOTER_LEN: u64 = 72;
pub const FOOTER_TAIL: &[u8; 8] = b"FLCVFCLV";
pub const CONTAINER_TAIL: &[u8; 8] = b"TRLCVCLV";
pub const FEC_TAIL: &[u8; 8] = b"CEFVCEFV";
pub const NONE: u32 = u32::MAX;
/// The most bytes that the shape of a row can stand for, also of a column without rows.
pub const MAX_ROW: u64 = 1 << 40;
/// The largest number of columns in the format.
pub const FORMAT_COLUMNS: u64 = 1 << 20;
/// Columns that fit into one safe program.
pub const PROGRAM_COLUMNS: u64 = 127;

pub const TEXT: u32 = 0x90;
/// As many bytes in every row, or any number; structs and enums (SPEC 19.24).
pub const BYTE: u32 = 0x80;
pub const BYTES: u32 = 0x99;
pub const STRUCT: u32 = 0xF1;
pub const ENUM: u32 = 0xF2;
/// Whole Vcol files, one in each row.
pub const VCOL: u32 = 0xF3;
pub const DECIMAL: u32 = 0xC000_4000;

/// The bytes `off .. off + len`.
#[inline]
pub fn slice(b: &[u8], off: u64, len: u64) -> Result<&[u8]> {
    let end = off.checked_add(len).unwrap_or(u64::MAX);
    let out = usize::try_from(off).ok().zip(usize::try_from(end).ok()).and_then(|(a, e)| b.get(a..e));
    out.ok_or_else(|| Error::Truncated { needed: end, available: b.len() as u64 })
}
/// An unsigned number of `width` bytes (1 .. 8), little endian.
#[inline]
pub fn num(b: &[u8], off: u64, width: u64) -> Result<u64> {
    debug_assert!(width <= 8);
    Ok(slice(b, off, width)?.iter().rev().fold(0, |v, &x| v << 8 | u64::from(x)))
}
pub fn u16_at(b: &[u8], off: u64) -> Result<u64> {
    num(b, off, 2)
}
#[inline]
pub fn u32_at(b: &[u8], off: u64) -> Result<u32> {
    Ok(num(b, off, 4)? as u32)
}
#[inline]
pub fn u64_at(b: &[u8], off: u64) -> Result<u64> {
    num(b, off, 8)
}
pub fn hash_at(b: &[u8], off: u64) -> Result<[u8; 32]> {
    let mut h = [0; 32];
    h.copy_from_slice(slice(b, off, 32)?);
    Ok(h)
}
/// `v` rounded up to a multiple of `a`.
pub fn up(v: u64, a: u64) -> Result<u64> {
    v.checked_next_multiple_of(a).ok_or_else(|| Error::BadExtent { detail: "a length that is too large".into() })
}
pub fn is_zero(b: &[u8]) -> bool {
    b.iter().all(|&x| x == 0)
}
pub fn zero(b: &[u8], region: &'static str) -> Result<()> {
    need!(is_zero(b), Error::NonZeroPadding { region });
    Ok(())
}

/// Bytes of one element, `None` for types without a fixed one.
pub fn width_of(t: u32) -> Option<u64> {
    match t {
        0x30 | 0x40 | 0x50 | 0x70 => Some(1),
        0x41 | 0x51 | 0x61 | 0x71 => Some(2),
        0x42 | 0x52 | 0x62 | 0x72 => Some(4),
        0x43 | 0x53 | 0x63 => Some(8),
        _ => None,
    }
}
pub fn is_decimal(t: u32) -> bool {
    (DECIMAL..=DECIMAL + 18).contains(&t)
}
pub fn is_type(t: u32) -> bool {
    width_of(t).is_some() || matches!(t, TEXT | BYTE | BYTES | ENUM | VCOL) || (0xE1..=0xEC).contains(&t) || is_decimal(t) || has_fields(t)
}
/// The type of the parts of a complex number.
pub fn complex_part(t: u32) -> Option<u32> {
    match t {
        0xA1..=0xA3 => Some(t - 0xA1 + 0x61),
        0xA8..=0xAB => Some(t - 0xA8 + 0x40),
        0xAC..=0xAF => Some(t - 0xAC + 0x50),
        _ => None,
    }
}
/// Structs, complex numbers and fractions: made of columns of their own, with no bytes themselves.
pub fn has_fields(t: u32) -> bool {
    t == STRUCT || complex_part(t).is_some() || (0xB0..=0xB3).contains(&t)
}
/// Structs inside of each other.
pub const MAX_DEPTH: usize = 64;
/// Integers and floats, the elements of arrays.
pub fn is_number(t: u32) -> bool {
    matches!(t, 0x40..=0x43 | 0x50..=0x53 | 0x61..=0x63)
}
/// A stored type code of `w` bytes: the high half of the code lies in the highest four bits (SPEC 18.2).
pub fn widen(v: u64, w: u64) -> Option<u32> {
    if w == 1 || (u64::from(DECIMAL)..=u64::from(DECIMAL) + 18).contains(&v) {
        return u32::try_from(v).ok();
    }
    let low = 8 * w - 4;
    if w < 8 && v & ((1 << low) - 16) == 0 {
        return Some(((v >> low) << 4 | (v & 15)) as u32);
    }
    None
}
pub const UNITS: [&str; 10] = ["Y", "M", "W", "D", "h", "m", "s", "ms", "us", "ns"];
