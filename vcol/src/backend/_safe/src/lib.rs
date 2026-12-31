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

pub mod boxes;
pub mod config;
pub mod dataset;
pub mod error;
pub mod filelog;
pub mod format;
pub mod header;
pub mod integrity;
mod json;
pub mod limits;
pub mod package;
mod prefix;
pub mod profile;
pub mod programs;
pub mod reader;
mod repair;
pub mod sign;

#[cfg(feature = "aead")]
pub mod aead;
#[cfg(feature = "aead")]
pub mod keys;
#[cfg(feature = "aead")]
pub mod proven;
#[cfg(feature = "aead")]
pub mod seal;
#[cfg(feature = "aead")]
pub mod through;
#[cfg(feature = "writer")]
pub mod writer;

pub use boxes::{SafeBox, SafeTable};
pub use config::Config;
pub use dataset::Dataset;
pub use error::{Error, Result};
#[cfg(feature = "aead")]
pub use keys::{Password, SealKey};
pub use limits::Limits;
pub use package::{Package, Part};
#[cfg(feature = "aead")]
pub use proven::ProvenFile;
pub use programs::Programs;
pub use profile::{EnumName, Type, Visible};
pub use reader::{OpenOptions, PartsFile, Rows, SafeFile};
#[cfg(feature = "aead")]
pub use seal::{Seal, SetSeal};
pub use sign::{PublicKey, Signed};
#[cfg(feature = "aead")]
pub use through::SealedFile;
