#![no_main]
//! Any bytes: an error or a file that can be read, never a panic. The digests stay on, so give it a corpus of good files and use long runs.
use libfuzzer_sys::fuzz_target;
use vcol_safe::{Dataset, OpenOptions, PartsFile, Programs, SafeFile};

fuzz_target!(|data: &[u8]| {
    let _ = Programs::open(data);
    let _ = Dataset::open(data);
    if let Ok(f) = SafeFile::open_buf(data.to_vec(), &OpenOptions::default()) {
        for c in f.columns() {
            f.read(c, 0, c.rows).unwrap();
        }
    }
    if let Ok(f) = PartsFile::open_from(std::io::Cursor::new(data), &OpenOptions::default()) {
        for c in f.columns() {
            let _ = f.read(c, 0, c.rows);
        }
    }
});
