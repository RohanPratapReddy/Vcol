//! `vcol-safe`: opens `.vcol` files from anyone, without `unsafe` code and without decoders. It reads only safe files (SPEC-SAFE.md; `safe=True` when they
//! are written), in which every value is stored as it is, and refuses all others.
//!
//! ```no_run
//! let f = vcol_safe::SafeFile::open("weights.vcol", &Default::default())?;
//! let ids = f.read_all("id")?;
//! # Ok::<(), vcol_safe::Error>(())
//! ```
//! Without a key a file is only known to agree with itself. To know who made it, put keys into [`OpenOptions`].
#![forbid(unsafe_code)]

pub mod error;
pub mod format;
pub mod header;
pub mod integrity;
pub mod limits;
pub mod profile;
pub mod reader;
pub mod sign;

#[cfg(feature = "aead")]
pub mod aead;
#[cfg(feature = "writer")]
pub mod writer;

pub use error::{Error, Result};
pub use limits::Limits;
pub use profile::{Type, Visible};
pub use reader::{OpenOptions, PartsFile, Rows, SafeFile};
pub use sign::{PublicKey, Signed};
