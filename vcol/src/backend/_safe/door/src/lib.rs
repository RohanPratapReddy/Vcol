//! The door of the local service of Vcol (vcol/src/backend/utils/app): it has the port, reads the requests of a browser, speaks WebSocket (RFC 6455) and keeps the times. The C library gets whole messages
//! from here and gives whole answers back; it never sees the socket. What is in a message is for `vcol-safe-wire`, which looks at it before anything else does; who may ask for what is for the C code.
//!
//! One thread waits for all connections (tokio). A page has a thread of its own besides, for the C code: that may take its time, and answers come from other threads of it as well.
//!
//! No unsafe code but in `ffi`. Everything here comes from outside: the head of a request has at most 8 KiB, a length is compared before memory is taken, only binary frames count, those of a browser have to
//! be masked, and there are no extensions.
#![deny(unsafe_code)]
#[allow(unsafe_code)]
pub mod ffi;
pub mod frame;
pub mod head;
pub mod sha1;
pub mod serve;
