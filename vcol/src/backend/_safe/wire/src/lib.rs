//! The first look at a message (vcol/src/backend/utils/app/app.proto) that comes from outside: a page, or another computer. The C code only sees what has passed here.
//!
//! `table` says what the messages look like, `check` walks over the bytes. Refused are: fields that are not in the table, fields that are there twice, another form than the declared one, numbers that do
//! not fit, texts that are not UTF-8 or have a zero in them, things that are too long or too many, and what only another computer may say when a page says it. What a message asks for, and whether that
//! person may, is for the C code: it knows the files and the users.
//!
//! No unsafe code but in `ffi`, no dependencies, no files, no network, no memory taken for what is read: nothing is copied, so no password stays behind here. A panic becomes a refusal, and no refusal says
//! what stood in a message, only where.
#![deny(unsafe_code)]
pub mod check;
#[allow(unsafe_code)]
pub mod ffi;
pub mod table;

pub use check::{ask, say, Asked, From, Refusal};
