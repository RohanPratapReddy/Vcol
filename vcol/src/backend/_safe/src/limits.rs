//! Limits of a reader (SPEC-SAFE 5). Beyond one of them a file is refused before memory is taken for it.
use crate::error::{Error, Result};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Limits {
    /// The file, when it is read whole (4 GiB).
    pub max_file_bytes: u64,
    /// Header, metadata, master table and programs, each (64 MiB).
    pub max_section_bytes: u64,
    /// Columns, hidden ones too (65,536).
    pub max_columns: u64,
    pub max_partitions: u64,
    /// Images in a table with changes or in a database, and tables in a database, each (65,536).
    pub max_segments: u64,
    /// Chunks of all partitions (2^24).
    pub max_chunks: u64,
    /// One column in one chunk (16 MiB).
    pub max_chunk_bytes: u64,
    /// One group that is read and hashed at once, in parts mode (64 MiB).
    pub max_group_bytes: u64,
    /// The description of a column (4 KiB); the names of an enum and that of a struct may take 256 times as much.
    pub max_tail_bytes: u64,
    /// One row of a text or file (16 MiB).
    pub max_row_bytes: u64,
    pub max_rows: u64,
    /// The values of all columns.
    pub max_decoded: u64,
    /// Memory that a password slot in a file may ask for, in KiB (1 GiB), and the same times its passes (4 GiB).
    pub max_argon_kib: u64,
    pub max_argon_work: u64,
    /// The block of a seal (256 KiB).
    pub max_seal_bytes: u64,
    /// Refuses NaN and infinities in columns of floats.
    pub no_nan: bool,
}

impl Default for Limits {
    fn default() -> Self {
        const MIB: u64 = 1 << 20;
        Limits {
            max_file_bytes: 4096 * MIB,
            max_section_bytes: 64 * MIB,
            max_columns: 65_536,
            max_partitions: 65_536,
            max_segments: 65_536,
            max_chunks: 1 << 24,
            max_chunk_bytes: 16 * MIB,
            max_group_bytes: 64 * MIB,
            max_tail_bytes: 4096,
            max_row_bytes: 16 * MIB,
            max_rows: u64::MAX,
            max_decoded: u64::MAX,
            max_argon_kib: 1 << 20,
            max_argon_work: 4 << 20,
            max_seal_bytes: 256 << 10,
            no_nan: false,
        }
    }
}

impl Limits {
    pub fn check(limit: &'static str, value: u64, max: u64) -> Result<()> {
        if value > max {
            return Err(Error::LimitExceeded { limit, value, max });
        }
        Ok(())
    }
}
