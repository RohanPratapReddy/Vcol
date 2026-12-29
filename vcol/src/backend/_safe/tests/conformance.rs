//! Files made here: good ones read back, changed ones are refused, in whole, in parts and encrypted. No C is needed.
#![cfg(feature = "writer")]
use std::io::Cursor;
use vcol_safe::writer::{write, NewColumn};
use vcol_safe::{Error, Limits, OpenOptions, PartsFile, SafeFile, Type};

fn sample(rows: u64, hashes: bool) -> Vec<u8> {
    let ints: Vec<u8> = (0..rows as i32).flat_map(i32::to_le_bytes).collect();
    let valid: Vec<u8> = (0..rows).map(|r| u8::from(r % 3 != 0)).collect();
    let (mut text, mut ends) = (Vec::new(), Vec::new());
    for r in 0..rows {
        text.extend(format!("é{r}").bytes());
        ends.push(text.len() as u64);
    }
    let col = |name, ty, data| NewColumn { name, ty, shape: &[], data, ends: None, valid: None };
    let cols = [
        col("i", Type::Int(4), &ints),
        NewColumn { valid: Some(&valid), ..col("n", Type::Float(4), &ints) },
        NewColumn { ends: Some(&ends), valid: Some(&valid), ..col("s", Type::Text, &text) },
        NewColumn { shape: &[2, 2], ..col("a", Type::Array(0xE5, 0x50), &ints) },
    ];
    write(&cols, rows, hashes).unwrap()
}

#[test]
fn bytes_that_are_no_file_are_refused() {
    for b in [&b""[..], b"VCLF", &[0u8; 4096]] {
        assert!(SafeFile::open_buf(b.to_vec(), &OpenOptions::default()).is_err());
        assert!(PartsFile::open_from(Cursor::new(b), &OpenOptions::default()).is_err());
    }
}
#[test]
fn whole_and_in_parts_give_the_same() {
    for rows in [0, 1, 5, 200_000] {
        let b = sample(rows, true);
        assert_eq!(b, sample(rows, true));
        let f = SafeFile::open_buf(b.clone(), &OpenOptions::default()).unwrap();
        let p = PartsFile::open_from(Cursor::new(&b), &OpenOptions::default()).unwrap();
        for (c, d) in f.columns().iter().zip(p.columns()) {
            for (from, n) in [(0, rows), (rows / 3, rows / 2), (rows, 0)] {
                assert_eq!(f.read(c, from, n).unwrap(), p.read(d, from, n).unwrap());
            }
            assert!(f.read(c, rows, 1).is_err() && f.read(c, 1, u64::MAX).is_err());
        }
        let s = f.read_all("s").unwrap();
        for r in 0..rows as usize {
            assert_eq!(s.text(r).map(str::to_owned), (r % 3 != 0).then(|| format!("é{r}")));
        }
    }
}
#[test]
fn every_byte_counts() {
    for hashes in [false, true] {
        let good = sample(3, hashes);
        for at in 0..good.len() {
            let mut b = good.clone();
            b[at] ^= 1;
            assert!(SafeFile::open_buf(b, &OpenOptions::default()).is_err(), "byte {at} of {}", good.len());
        }
        for len in 0..good.len() {
            assert!(SafeFile::open_buf(good[..len].to_vec(), &OpenOptions::default()).is_err());
        }
    }
}
#[test]
fn a_changed_group_is_not_read() {
    let good = sample(200_000, true);
    let mut b = good.clone();
    let at = b.len() / 2;
    b[at] ^= 1;
    let p = PartsFile::open_from(Cursor::new(&b), &OpenOptions::default()).unwrap();
    let bad = p.columns().iter().filter(|c| matches!(p.read(c, 0, c.rows), Err(Error::DigestMismatch { .. }))).count();
    assert_eq!(bad, 1);
}
/// The bytes that a reader of another kind asks for are those of the file, in any order and size, and none from a group that was changed.
#[test]
fn the_image_in_pieces() {
    for rows in [0, 5, 200_000] {
        let good = sample(rows, true);
        let p = PartsFile::open_from(Cursor::new(&good), &OpenOptions::default()).unwrap();
        assert_eq!(p.size(), good.len() as u64);
        let mut all = vec![0; good.len()];
        p.read_image(0, &mut all).unwrap();
        assert!(all == good);
        let (mut at, mut step) = (good.len() as u64, 1u64);
        while at > step {
            at -= step;
            let mut b = vec![0; step as usize];
            p.read_image(at, &mut b).unwrap();
            assert!(b == good[at as usize..(at + step) as usize]);
            step = step * 7 % 90_001;
        }
        assert!(p.read_image(1, &mut all).is_err() && p.read_image(u64::MAX, &mut [0; 2]).is_err());
    }
    let mut b = sample(200_000, true);
    let at = b.len() / 2;
    b[at] ^= 1;
    let p = PartsFile::open_from(Cursor::new(&b), &OpenOptions::default()).unwrap();
    assert!(p.read_image(at as u64, &mut [0]).is_err() && p.read_image(0, &mut [0; 4096]).is_ok());
}
#[test]
fn limits_hold() {
    let b = sample(5, false);
    let size = b.len() as u64;
    let open = |limits| SafeFile::open_buf(b.clone(), &OpenOptions { limits, ..Default::default() });
    let d = Limits::default();
    assert!(open(Limits { max_file_bytes: size, max_rows: 5, ..d }).is_ok());
    for l in [Limits { max_file_bytes: size - 1, ..d }, Limits { max_rows: 4, ..d }, Limits { max_columns: 3, ..d }, Limits { max_decoded: 50, ..d }, Limits { max_row_bytes: 2, ..d }] {
        assert!(matches!(open(l), Err(Error::LimitExceeded { .. })), "{l:?}");
    }
}
#[cfg(feature = "aead")]
#[test]
fn encrypted_files() {
    use vcol_safe::aead::{seal, Sealed};
    let (good, key) = (sample(50_000, true), [7; 32]);
    let x = seal(&good, &key).unwrap();
    assert_ne!(x, seal(&good, &key).unwrap());
    let p = PartsFile::open_from(Sealed::open(Cursor::new(&x), &key).unwrap(), &OpenOptions::default()).unwrap();
    assert_eq!(p.read(p.column("i").unwrap(), 49_999, 1).unwrap().data, 49_999i32.to_le_bytes());
    assert!(Sealed::open(Cursor::new(&x), &[8; 32]).is_err());
    for cut in [1, 16, 65_552] {
        assert!(Sealed::open(Cursor::new(&x[..x.len() - cut]), &key).is_err());
    }
    for at in [0, 9, 20, 50, 60, 120, 265, 276, 310, x.len() - 1] {
        let mut b = x.clone();
        b[at] ^= 1;
        assert!(Sealed::open(Cursor::new(b), &key).is_err(), "byte {at}");
    }
}
/// What a file says about itself reaches messages only with everything visible: no line ends, no escape codes, no marks that turn the writing.
#[test]
fn messages_cannot_be_forged() {
    let mut b = sample(5, false);
    b[36..42].copy_from_slice(b"\x1b[2J\nx");
    let e = SafeFile::open_buf(b, &OpenOptions::default()).unwrap_err().to_string();
    assert!(!e.contains(char::is_control), "{e:?}");
    let nan = f32::NAN.to_le_bytes();
    let col = NewColumn { name: "a\x1b[2J\n\u{202e}b", ty: Type::Float(4), shape: &[], data: &nan, ends: None, valid: None };
    let o = OpenOptions { limits: Limits { no_nan: true, ..Default::default() }, ..Default::default() };
    let e = SafeFile::open_buf(write(&[col], 1, false).unwrap(), &o).unwrap_err().to_string();
    assert!(e.contains("NaN") && !e.contains(|c: char| c.is_control() || c == '\u{202e}'), "{e:?}");
}
#[test]
fn a_signature_without_a_key_is_an_error() {
    let o = OpenOptions { signature: Some(b"vcol-signature 1\n".to_vec()), ..Default::default() };
    let b = sample(5, true);
    assert!(matches!(SafeFile::open_buf(b.clone(), &o), Err(Error::BadSignature { .. })));
    assert!(matches!(PartsFile::open_from(Cursor::new(b), &o), Err(Error::BadSignature { .. })));
}
/// Trees (0xED), graphs (0xEE), state machines (0xEF) and code are not in the safe class; a new type or role is refused until someone decides otherwise here.
#[test]
fn types_that_are_not_known_are_refused() {
    use vcol_safe::format::is_type;
    // bytes, complex numbers, fractions, the labels, structs, enums (SPEC-SAFE 4, SPEC 19.24)
    let known = |t: u32| matches!(t, 0x99 | 0xA1..=0xA3 | 0xA8..=0xAF | 0xB0..=0xB3 | 0xE1..=0xEC | 0xF1 | 0xF2);
    for t in 0x91..=0xFF {
        assert_eq!(is_type(t), known(t), "{t:#x}");
    }
}
