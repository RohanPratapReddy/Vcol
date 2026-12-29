//! The same verdict and the same bytes as `vcol.c` and `utils/checks/check.c`, on the files that `src/tests/safe.c` leaves in a directory with `verdicts.txt`.
//! Skipped when that program has not been run (`make -f vcol/Makefile check`). Another directory: VCOL_SAFE_FILES.
use std::path::PathBuf;
use vcol_safe::{sign::hex, OpenOptions, SafeFile};

#[test]
fn same_verdict_as_c() {
    let dir = std::env::var_os("VCOL_SAFE_FILES").map_or_else(|| PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../../../../.dmp/build/safe_files"), PathBuf::from);
    let Ok(list) = std::fs::read_to_string(dir.join("verdicts.txt")) else {
        eprintln!("skipped: no files in {}", dir.display());
        return;
    };
    let (mut n, mut wrong) = (0, Vec::new());
    for line in list.lines() {
        let (name, want) = line.split_once(' ').unwrap();
        let got = SafeFile::open(dir.join(name), &OpenOptions::default()).and_then(|f| f.digest()).map(|d| hex(&d));
        n += 1;
        if got.as_deref().unwrap_or("bad") != want {
            wrong.push(format!("{name}: C says {want}, Rust {got:?}"));
        }
    }
    assert!(wrong.is_empty(), "{} of {n} differ:\n{}", wrong.len(), wrong[..wrong.len().min(20)].join("\n"));
    println!("{n} files, no difference");
}
