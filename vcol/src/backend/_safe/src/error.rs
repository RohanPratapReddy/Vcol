//! One error type. The variants are the names in SPEC-SAFE.md.
use std::fmt;

#[derive(Debug)]
pub enum Error {
    Io(std::io::Error),
    BadMagic { expected: &'static str },
    BadVersion { found: String },
    Truncated { needed: u64, available: u64 },
    DigestMismatch { region: &'static str },
    CrcMismatch { region: &'static str },
    NonZeroPadding { region: &'static str },
    BadExtent { detail: String },
    FooterMismatch,
    MalformedStructure { section: &'static str, detail: String },
    UnsupportedProfile { reason: String },
    LimitExceeded { limit: &'static str, value: u64, max: u64 },
    BadSignature { detail: String },
    DataHygiene { detail: String },
    AeadError { detail: String },
    /// A seal that is wrong, or none of those who are trusted has made it.
    BadSeal { detail: String },
    /// A seal was asked for, and there is none.
    NotSealed,
}

pub type Result<T> = std::result::Result<T, Error>;

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Error::Io(e) => write!(f, "{e}"),
            Error::BadMagic { expected } => write!(f, "not a vcol file: expected {expected}"),
            Error::BadVersion { found } => write!(f, "S2: unknown format version {found}"),
            Error::Truncated { needed, available } => write!(f, "truncated: needs {needed} bytes, has {available}"),
            Error::DigestMismatch { region } => write!(f, "{region}: wrong SHA-256"),
            Error::CrcMismatch { region } => write!(f, "{region}: wrong CRC-32"),
            Error::NonZeroPadding { region } => write!(f, "{region}: padding that is not zero"),
            Error::BadExtent { detail } => write!(f, "bad extent: {detail}"),
            Error::FooterMismatch => write!(f, "S4: the footers do not fit the file"),
            Error::MalformedStructure { section, detail } => write!(f, "{section}: {detail}"),
            Error::UnsupportedProfile { reason } => write!(f, "not a safe file: {reason}"),
            Error::LimitExceeded { limit, value, max } => write!(f, "limit: {limit} is {value}, allowed are {max}"),
            Error::BadSignature { detail } => write!(f, "signature: {detail}"),
            Error::DataHygiene { detail } => write!(f, "{detail}"),
            Error::AeadError { detail } => write!(f, "encryption: {detail}"),
            Error::BadSeal { detail } => write!(f, "seal: {detail}"),
            Error::NotSealed => write!(f, "seal: the file has none"),
        }
    }
}

impl std::error::Error for Error {
    fn source(&self) -> Option<&(dyn std::error::Error + 'static)> {
        match self {
            Error::Io(e) => Some(e),
            _ => None,
        }
    }
}

impl From<std::io::Error> for Error {
    fn from(e: std::io::Error) -> Self {
        Error::Io(e)
    }
}

/// Text from a file for a message, a log or a terminal: nothing in it that is not seen (line ends, escape codes, marks that turn the direction of writing).
pub fn printable(s: &str) -> String {
    s.escape_debug().to_string()
}

pub(crate) fn bad(section: &'static str, detail: impl Into<String>) -> Error {
    Error::MalformedStructure { section, detail: detail.into() }
}
pub(crate) fn extent(detail: impl Into<String>) -> Error {
    Error::BadExtent { detail: detail.into() }
}
pub(crate) fn unsupported(reason: impl Into<String>) -> Error {
    Error::UnsupportedProfile { reason: reason.into() }
}

/// `need!(condition, error)`: returns the error unless the condition holds.
macro_rules! need {
    ($ok:expr, $err:expr) => {
        if !$ok {
            return Err($err);
        }
    };
}
pub(crate) use need;
