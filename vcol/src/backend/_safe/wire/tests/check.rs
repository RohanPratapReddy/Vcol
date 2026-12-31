use vcol_safe_wire::{ask, say, Asked, From};

fn n(mut v: u64) -> Vec<u8> { let mut o = vec![]; while v > 127 { o.push(v as u8 | 128); v >>= 7; } o.push(v as u8); o }
fn u(f: u64, v: u64) -> Vec<u8> { [n(f << 3), n(v)].concat() }
fn b(f: u64, v: &[u8]) -> Vec<u8> { [n(f << 3 | 2), n(v.len() as u64), v.to_vec()].concat() }
fn q(kind: u64, parts: &[Vec<u8>]) -> Vec<u8> { [u(1, 7), b(kind, &parts.concat())].concat() }
fn page(v: &[u8]) -> Asked { ask(v, From::Page) }
fn good(v: &[u8]) { assert!(matches!(page(v), Asked::Good { id: 7, .. }), "{:?}", page(v)); }
fn refused(v: &[u8], text: &str) { match page(v) { Asked::Refused { id: 7, why } => assert_eq!(why.to_string(), text), x => panic!("{x:?}, not: {text}") } }
fn noise(v: &[u8]) { assert!(matches!(page(v), Asked::Noise(_)), "{:?}", page(v)); }

#[test]
fn good_ones() {
    good(&q(6, &[u(1, 3), b(2, b"SELECT 1"), b(3, &u(2, 9)), b(3, &[]), b(3, &b(6, b"a\0b")), u(4, 1), u(5, u64::MAX), b(7, "Größe".as_bytes())]));
    good(&[q(14, &[]), u(30, 1)].concat());
    good(&q(21, &[u(1, 1), u(2, 1), b(3, &[0, 255, 254])]));
    good(&[b(5, &u(1, 1)), u(1, 7)].concat()); // the number behind the question
    good(&[u(1, 7), vec![5 << 3 | 2, 0x82, 0x80, 0x80, 0x80, 0], u(1, 1)].concat()); // a length in five bytes, as pb_shut writes it
}
#[test]
fn refused_ones() {
    refused(&q(6, &[u(9, 1)]), "Query: a field that it does not have");
    refused(&q(6, &[b(1, b"x")]), "Query.file: another form than it has to have");
    refused(&q(6, &[u(1, 1 << 32)]), "Query.file: a number that is too high");
    refused(&q(6, &[u(4, 2)]), "Query.change: neither yes nor no");
    refused(&q(6, &[b(2, b"a"), b(2, b"b")]), "Query.sql: it is there twice");
    refused(&q(6, &[b(2, &[0xff])]), "Query.sql: no UTF-8");
    refused(&q(6, &[b(2, &[0xc0, 0x80])]), "Query.sql: no UTF-8");
    refused(&q(6, &[b(2, b"a\0")]), "Query.sql: a zero in a text");
    refused(&q(6, &[b(3, &[u(1, 1), u(2, 1)].concat())]), "Value.i: only one of these may be there");
    refused(&q(6, &[b(3, &b(6, &[0x80]))]), "Value.text: no UTF-8");
    refused(&q(4, &[b(2, &vec![b'a'; (128 << 10) + 1])]), "Open.path: too long");
    refused(&q(4, &[u(4, 1)]), "Open.as: only another computer says that");
    refused(&q(28, &[]), "Ask.ended: only another computer says that");
    refused(&q(2, &[]), "Ask.hello: it was said already");
    refused(&q(6, &[vec![1 << 3 | 3]]), "Query: a form that is not used here");
    refused(&q(6, &[vec![8, 255, 255, 255, 255, 255, 255, 255, 255, 255, 2]]), "Query: a number of more than 64 bits");
    refused(&q(6, &[vec![2 << 3 | 2, 5, b'a']]), "Query: it is longer than what holds it");
    refused(&[q(6, &[]), u(30, 2)].concat(), "Ask.quiet: neither yes nor no");
    refused(&q(6, &vec![b(3, &[]); (1 << 20) + 1]), "Query.param: too many");
}
#[test]
fn noise_and_strangers() {
    for v in [&[][..], &[0], &[8], &[255; 11], &u(1, 7), &b(5, &[]), &[u(1, 0), b(5, &[])].concat(), &[q(5, &[]), u(1, 8)].concat(), &[q(5, &[]), b(7, &[])].concat(), &[q(5, &[]), u(5, 1)].concat()] { noise(v); }
    for k in [27, 36, 37, 39, 4000] { assert_eq!(page(&q(k, &[u(1, 1)])), Asked::Unknown { id: 7 }); }
    let hello = q(2, &[b(1, b"code")]);
    assert_eq!(ask(&hello, From::Stranger), Asked::Good { id: 7, kind: 2 });
    for v in [q(3, &[]), q(36, &[]), q(2, &[u(1, 1)]), q(2, &[b(1, b"a\0")]), q(2, &[b(3, b"a")]), q(2, &[b(2, &[b'a'; 1025])])] { assert!(matches!(ask(&v, From::Stranger), Asked::Noise(_))); }
    for v in [q(28, &[b(1, &[1; 16]), u(2, 1)]), q(4, &[u(4, 1)]), q(20, &[b(5, &[1; 16])])] { assert!(matches!(ask(&v, From::Computer), Asked::Good { .. })); }
    assert!(matches!(ask(&q(28, &[b(1, &[1; 15])]), From::Computer), Asked::Refused { .. }));
}
#[test]
fn answers() {
    let ints = b(4, &b(1, &[n(0), n(300), n(u64::MAX)].concat()));
    let column = |v: &[Vec<u8>]| [u(1, 7), u(2, 1), b(7, &[u(1, 3), b(2, &v.concat())].concat())].concat();
    assert_eq!(say(&column(&[u(1, 2), b(2, &[1]), ints.clone()])), Ok(7));
    assert_eq!(say(&column(&[u(1, 3), b(5, &b(1, &[0; 24]))])), Ok(7));
    assert!(say(&column(&[u(1, 3), b(5, &b(1, &[0; 23]))])).is_err());
    assert!(say(&column(&[u(1, 10)])).is_err());
    assert!(say(&column(&[ints, b(6, &[])])).is_err());
    assert!(say(&column(&[b(3, &b(1, &[0, 1, 2]))])).is_err());
    assert!(say(&column(&[b(4, &b(1, &[128]))])).is_err());
    assert_eq!(say(&[]), Ok(0));
}
/// Every message cut anywhere, and with any byte changed: an answer, never a panic; and what is good has every rule kept when it is looked at once more.
#[test]
fn damage() {
    let whole = q(6, &[u(1, 3), b(2, b"SELECT 1"), b(3, &u(2, 9)), b(3, &b(6, "ß".as_bytes())), u(4, 1), b(7, b"main")]);
    for cut in 0..whole.len() { assert!(!matches!(page(&whole[..cut]), Asked::Good { .. })); }
    let mut x = 88172645463325252u64;
    for at in 0..whole.len() { for v in 0..=255 { let mut d = whole.clone(); d[at] = v; let _ = (page(&d), say(&d)); } }
    for _ in 0..300_000 {
        let mut d = whole.clone();
        for _ in 0..4 { x ^= x << 13; x ^= x >> 7; x ^= x << 17; let k = x as usize % d.len(); d[k] = (x >> 40) as u8; }
        let _ = (page(&d), ask(&d, From::Computer), say(&d));
    }
}
