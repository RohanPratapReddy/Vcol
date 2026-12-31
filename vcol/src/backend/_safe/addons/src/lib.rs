//! The port: the only way from Vcol to an add-on (.dmp/design/addons.md).
//!
//! An add-on is a program of its own, in any language, behind one wrapper with a command line. This crate registers it, builds the table that translates operations of Vcol into its commands,
//! tests the conditions, starts it (through a launcher that sets the locks, utils/addons/launch.c) and turns every byte that comes back into a checked type or into an error.
//!
//!   words        short names, operations, codecs, layouts, versions: types that cannot hold anything else
//!   wire         reading and writing bytes; every length has a limit
//!   message      what goes to a wrapper and what comes back
//!   picture      pictures, samples, tags, found things, and their colours
//!   conditions   when, where and how
//!   description  what a wrapper says about itself
//!   table        from an operation to a command
//!   registry     which add-ons are there; the file that keeps them
//!   wishes       addon.json: what the owner wants linked, readable and changeable by people
//!   json         strict JSON for it
//!   secrets      addon.dat: the random number of each add-on and the hash made with it, encrypted
//!   keystore     the key store of the system for its key, where Vcol uses one
//!   process      starting, talking, ending
//!   author       a helper for add-ons that are written in Rust; the port trusts it as little as any other
//!   ffi          the functions for C, and with keystore the only place with `unsafe`
#![deny(unsafe_code)]

pub mod author;
pub mod columns;
pub mod commands;
pub mod conditions;
pub mod description;
#[allow(unsafe_code)]
pub mod ffi;
pub mod functions;
pub mod message;
pub mod json;
#[cfg_attr(windows, allow(unsafe_code))]
pub mod keystore;
pub mod libraries;
pub mod lists;
pub mod secrets;
pub mod settings;
pub mod picture;
pub mod process;
pub mod programs;
pub mod registry;
pub mod table;
pub mod wire;
pub mod wishes;
pub mod words;

use std::fmt;

/// Why something was not done.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Refusal {
    /// No add-on that is switched on does this.
    Nobody(String),
    /// There is one, and a condition forbids it here and now.
    NotAllowed(String),
    /// The add-on cannot do it.
    Unsupported(String),
    /// The data are damaged, says the add-on.
    Damaged(String),
    TooLarge(String),
    /// The add-on itself did something wrong: it ended, was silent, or answered what cannot be right.
    Broken(String),
    /// What the owner or the author wrote is wrong.
    Invalid(String),
    /// The computer: files, processes.
    Io(String),
}
pub type Result<T> = std::result::Result<T, Refusal>;

impl fmt::Display for Refusal {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        use Refusal::*;
        match self {
            Nobody(t) | NotAllowed(t) | Unsupported(t) | Damaged(t) | TooLarge(t) | Broken(t) | Invalid(t) | Io(t) => f.write_str(t),
        }
    }
}
impl std::error::Error for Refusal {}

pub(crate) fn invalid<T>(text: impl Into<String>) -> Result<T> {
    Err(Refusal::Invalid(text.into()))
}
pub(crate) fn io(what: &std::path::Path, e: std::io::Error) -> Refusal {
    Refusal::Io(format!("{}: {e}", what.display()))
}
