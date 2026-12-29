//! The examples of the design, and copies that are wrong in one place each.
use vcol_safe_fs::masks::{narrow, widen, Class, Kind, Perm};
use vcol_safe_fs::rights::{Ask, Rights, Step};
use vcol_safe_fs::{branch, pieces, side};

fn put(o: &mut Vec<u8>, small: &[u32]) { for x in small { o.extend(x.to_le_bytes()); } }
fn long(o: &mut Vec<u8>, large: &[u64]) { for x in large { o.extend(x.to_le_bytes()); } }

#[test]
fn masks_never_gain() {
    assert_eq!([0, 1, 2, 3, 4, 5, 6, 7].map(|k| widen(1 << k)), [0x1101, 0x0602, 0x0004, 0x0808, 0x0010, 0x0020, 0xE040, 0x0080]);
    for m in 0..=u8::MAX { assert_eq!(narrow(widen(m)), m); }
    for m in 0..=u16::MAX { assert_eq!(widen(narrow(m)) & !m, 0); }
}
#[test]
fn three_modes_say_the_same() {
    let (l, a, b) = (Perm::new(0, 0x41ED, Kind::Folder).unwrap(), Perm::new(1, 0x3F_3131, Kind::Folder).unwrap(), Perm::new(2, 0x1F3F_1131_1131, Kind::Folder).unwrap());
    for who in [Class::Owner, Class::Group, Class::Others] {
        assert_eq!(a.class(Kind::Folder, who), b.class(Kind::Folder, who));
        let more = if who == Class::Owner { 0x5340 } else { 0 };
        assert_eq!(l.class(Kind::Folder, who), a.class(Kind::Folder, who) | more);
    }
    assert!(Perm::new(0, 0x81A4, Kind::Folder).is_err());
    assert!(Perm::new(1, 1 << 24, Kind::File).is_err());
    assert!(Perm::new(3, 0, Kind::File).is_err());
}

struct Node<'a> { kind: u32, parent: i32, name: &'a [u8], key: u64, link: u64, size: u64, marks: u32 }
fn copy(nodes: &[Node], next: u64) -> Vec<u8> {
    let (mut o, mut text) = (b"VFSB".to_vec(), Vec::<u8>::new());
    put(&mut o, &[1]);
    long(&mut o, &[1, next]);
    put(&mut o, &[0, 0, nodes.len() as u32, nodes.iter().map(|n| n.name.len() as u32).sum(), 0, 0]);
    for n in nodes {
        put(&mut o, &[n.kind, n.parent as u32, text.len() as u32, n.name.len() as u32]);
        text.extend(n.name);
        let one = n.marks & 4 == 0;
        put(&mut o, &[text.len() as u32, 0, 0, n.marks]);
        long(&mut o, &[n.key, 0, n.link, n.size, 0, if !one { 0 } else if n.kind == 1 { 0x41ED } else { 0x81A4 }, u64::from(one), 0, 0]);
    }
    o.extend(text);
    o
}
fn good() -> Vec<Node<'static>> {
    vec![Node { kind: 1, parent: -1, name: b"a", key: 16, link: 0, size: 0, marks: 0 }, Node { kind: 2, parent: -1, name: b"b", key: 17, link: 18, size: 5, marks: 0 }, Node { kind: 2, parent: 0, name: b"a", key: 19, link: 0, size: 0, marks: 0 }]
}
#[test]
fn branches() {
    assert_eq!(branch::check(&copy(&good(), 20)), Ok(()));
    let wrong: [fn(&mut Vec<Node<'static>>); 9] = [
        |n| n[1].name = b"a", |n| n[1].name = b"..", |n| n[1].name = b"x/y", |n| n[2].key = 16, |n| n[2].key = 20, |n| n[2].parent = 1, |n| n[2].parent = 2, |n| n[1].link = 0, |n| n[0].kind = 4,
    ];
    for (k, f) in wrong.iter().enumerate() { let mut n = good(); f(&mut n); assert!(branch::check(&copy(&n, 20)).is_err(), "wrong copy {k} was accepted"); }
    let whole = copy(&good(), 20);
    for k in 0..whole.len() { assert!(branch::check(&whole[..k]).is_err(), "{k} bytes of it were accepted"); }
    assert!(branch::check(&[whole, vec![0]].concat()).is_err());
}
#[test]
fn small_files_in_the_tree() {
    let make = |link: u64, size: u64, bytes: &[u8]| {
        let mut o = b"VFSB".to_vec();
        put(&mut o, &[1]); long(&mut o, &[1, 20]); put(&mut o, &[0, 0, 1, 1 + bytes.len() as u32, 0, 0]);
        put(&mut o, &[2, u32::MAX, 0, 1, 1, bytes.len() as u32, 0, 0]); long(&mut o, &[16, 0, link, size, 0, 0x81A4, 1, 0, 0]);
        o.push(b'a'); o.extend(bytes);
        branch::check(&o)
    };
    assert_eq!(make(0, 3, b"a\0b"), Ok(()));
    assert_eq!(make(0, 256, &[7; 256]), Ok(()));
    for bad in [make(17, 3, b"abc"), make(0, 2, b"abc"), make(0, 0, b"abc"), make(0, 257, &[7; 257]), make(0, 3, b"")] { assert!(bad.is_err()); }
}
#[test]
fn names_of_shared_files() {
    let shared = |key, name| Node { kind: 2, parent: -1, name, key, link: 18, size: 0, marks: 4 };
    let two = || vec![shared(16, b"a"), shared(17, b"b")];
    assert_eq!(branch::check(&copy(&two(), 20)), Ok(()));                          // two names of one file in one branch
    let wrong: [fn(&mut Vec<Node<'static>>); 6] = [|n| n[1].key = 16, |n| n[0].link = 0, |n| n[0].link = 20, |n| n[0].size = 1, |n| n[0].kind = 1, |n| n[0].marks = 4 | 8];
    for (k, f) in wrong.iter().enumerate() { let mut n = two(); f(&mut n); assert!(branch::check(&copy(&n, 20)).is_err(), "wrong copy {k} was accepted"); }
    let mut n = good(); n[0].marks = 16;
    assert!(branch::check(&copy(&n, 20)).is_err());                                // versions of a folder
    n[0].marks = 8; n[1].marks = 8 | 16;
    assert_eq!(branch::check(&copy(&n, 20)), Ok(()));
}
#[test]
fn shared_rows() {
    let make = |id: u64, names: u64, marks: u32, link: u64, size: u64, perm: u64| {
        let mut o = b"VFSH".to_vec();
        put(&mut o, &[1]); long(&mut o, &[20, id, names, 0]); put(&mut o, &[0, marks]); long(&mut o, &[link, size, 0, perm, 1, 0, 0]);
        side::shared(&o)
    };
    assert_eq!(make(16, 2, 0, 17, 5, 0x81A4), Ok(()));
    assert_eq!(make(16, 1, 8 | 16 | 1, 0, 0, 0x81A4), Ok(()));
    for bad in [make(20, 2, 0, 17, 5, 0x81A4), make(16, 0, 0, 17, 5, 0x81A4), make(16, 2, 4, 17, 5, 0x81A4), make(16, 2, 0, 16, 5, 0x81A4), make(16, 2, 0, 0, 5, 0x81A4), make(16, 2, 0, 17, 0, 0x81A4), make(16, 2, 0, 17, 5, 0x41ED)] { assert!(bad.is_err()); }
}
#[test]
fn lists_beside_the_tree() {
    let attrs = |l: &[(&[u8], &[u8])]| {
        let mut o = b"VFSA".to_vec();
        put(&mut o, &[1]); long(&mut o, &[1, 20]); put(&mut o, &[l.len() as u32]);
        for (a, b) in l { put(&mut o, &[a.len() as u32, b.len() as u32]); o.extend(*a); o.extend(*b); }
        o
    };
    let whole = attrs(&[(b"a", b""), (b"b", b"xy")]);
    assert_eq!(side::attributes(&whole), Ok(()));
    for k in 0..whole.len() { assert!(side::attributes(&whole[..k]).is_err()); }
    for bad in [attrs(&[]), attrs(&[(b"", b"x")]), attrs(&[(b"b", b""), (b"a", b"")]), attrs(&[(b"a", b""), (b"a", b"")]), attrs(&[(b"a\0", b"")]), attrs(&[(&[b'a'; 256], b"")]), attrs(&[(b"a", &[0; 65_537])])] { assert!(side::attributes(&bad).is_err()); }
    let versions = |l: &[[u64; 6]]| { let mut o = b"VFSV".to_vec(); put(&mut o, &[1]); long(&mut o, &[16, 20]); put(&mut o, &[l.len() as u32]); for x in l { long(&mut o, x); } side::versions(&o) };
    assert_eq!(versions(&[[1, 17, 5, 0, 1, 0], [3, 18, 6, 0, 1, 0]]), Ok(()));
    for bad in [versions(&[]), versions(&[[0, 17, 5, 0, 1, 0]]), versions(&[[2, 17, 5, 0, 1, 0], [2, 18, 5, 0, 1, 0]]), versions(&[[1, 17, 5, 0, 1, 0], [2, 17, 5, 0, 1, 0]]), versions(&[[1, 0, 5, 0, 1, 0]]), versions(&[[1, 17, 0, 0, 1, 0]]), versions(&[[1, 17, 5, 0, 0, 0]])] { assert!(bad.is_err()); }
}
#[test]
fn rows_of_pieces() {
    let make = |level: u32, length: u64, p: &[(u32, u32, u64, u64, u64)]| {
        let mut o = b"VFSP".to_vec();
        put(&mut o, &[1]); long(&mut o, &[16, 16]); put(&mut o, &[level, p.len() as u32]); long(&mut o, &[length, 30, 3]);
        for x in p { put(&mut o, &[x.0, x.1]); long(&mut o, &[x.2, x.3, x.4]); }
        pieces::check(&o)
    };
    assert_eq!(make(0, 15, &[(1, 100, 2, 95, 5), (2, 0, 0, 0, 10)]), Ok(()));
    assert_eq!(make(1, 9, &[(3, 0, 17, 0, 4), (3, 0, 18, 0, 5)]), Ok(()));
    assert!(make(0, 14, &[(1, 100, 2, 95, 5), (2, 0, 0, 0, 10)]).is_err());
    assert!(make(0, 6, &[(1, 100, 2, 95, 6)]).is_err());
    assert!(make(0, 5, &[(1, 100, 3, 0, 5)]).is_err());
    assert!(make(0, 5, &[(1, 100, 2, u64::MAX, 5)]).is_err());
    assert!(make(1, 8, &[(3, 0, 17, 0, 4), (3, 0, 17, 0, 4)]).is_err());
    assert!(make(1, 4, &[(3, 0, 16, 0, 4)]).is_err());
    assert!(make(1, 0, &[]).is_err());
}

const EVER: (u64, u64) = (i64::MIN as u64, i64::MAX as u64);
const ANNA: u64 = 20;
const BEN: u64 = 21;
const DEV: u64 = 22;
const GUESTS: u64 = 23;
/// tenants: id, folder, suspended. Dora (24) belongs to the first one.
fn tenants(list: &[(u64, u64, u32)], dora: u64) -> vcol_safe_fs::Result<Rights> {
    let mut o = b"VFSR".to_vec();
    put(&mut o, &[1, 4, 0, 0, 0, list.len() as u32]);
    for t in list { long(&mut o, &[t.0, t.1]); put(&mut o, &[t.2, 0]); }
    for (id, tenant, kind) in [(1, 0, 1), (2, 0, 4), (ANNA, 0, 1), (24, dora, 1)] { long(&mut o, &[id, tenant]); put(&mut o, &[kind, 0]); }
    Rights::open(&o)
}
#[test]
fn tenants_stay_apart() {
    let may = |suspended, user, tenant| tenants(&[(50, 51, suspended), (52, 53, 0)], 50).unwrap().right(&Ask { user, now: 0, tenant, mode: 0, perm: 0o040777, kind: 1, owner: 1, group: 0 }, &[Step { policy: 0, own_grants: false, here: true }]).unwrap().right;
    assert_ne!(may(0, 24, 50), 0);
    assert_eq!([may(0, 24, 0), may(0, 24, 52), may(1, 24, 50), may(0, ANNA, 50)], [0; 4]);
    assert_ne!(may(0, ANNA, 0), 0);
    assert_ne!(may(1, 1, 50), 0);                                                  // the administrator
    assert!(tenants(&[(50, 51, 0)], 52).is_err());
    assert!(tenants(&[(50, 51, 0), (50, 52, 0)], 50).is_err());
    assert!(tenants(&[(50, 51, 0), (52, 51, 0)], 50).is_err());
    assert!(tenants(&[(50, 51, 2)], 50).is_err());
}
fn people(members: &[(u64, u64)], rules: &[(u64, u64, u32, u32, u32)]) -> vcol_safe_fs::Result<Rights> {
    let mut o = b"VFSR".to_vec();
    put(&mut o, &[1, 6, members.len() as u32, 2, rules.len() as u32, 0]);
    for (id, kind) in [(1, 1), (2, 4), (ANNA, 1), (BEN, 1), (DEV, 3), (GUESTS, 2)] { long(&mut o, &[id, 0]); put(&mut o, &[kind, 0]); }
    for m in members { long(&mut o, &[m.0, m.1, EVER.0, EVER.1]); }
    for id in [30, 31] { long(&mut o, &[id, 0]); put(&mut o, &[1, 0]); }
    for (k, r) in rules.iter().enumerate() { long(&mut o, &[40 + k as u64, r.0, r.1, 1, EVER.0, EVER.1]); put(&mut o, &[r.2, r.3, r.4, 0]); }
    Rights::open(&o)
}
#[test]
fn anna_and_ben() {
    let mut r = people(&[(BEN, DEV), (ANNA, GUESTS)], &[(30, ANNA, 1, 0x1111, 3), (30, DEV, 1, 0x1717, 3), (31, DEV, 2, 0x1111, 3), (31, GUESTS, 3, 0xFFFF, 3)]).unwrap();
    let ask = |user| Ask { user, now: 0, tenant: 0, mode: 0, perm: 0o040750, kind: 1, owner: 1, group: 0 };
    let step = |policy, own_grants, here| Step { policy, own_grants, here };
    let mut may = |user, steps: &[Step]| r.right(&ask(user), steps).unwrap().right;
    assert_eq!(may(ANNA, &[step(30, false, true)]), 0x1111);
    assert_eq!(may(BEN, &[step(30, false, true)]), 0x1717);
    assert_eq!(may(ANNA, &[step(30, false, false), step(31, false, true)]), 0);
    assert_eq!(may(BEN, &[step(30, false, false), step(31, false, true)]), 0x1111);
    assert_eq!(may(BEN, &[step(30, false, false), step(0, true, true)]), 0);        // GRANTs from above end here,
    assert_eq!(may(ANNA, &[step(31, false, false), step(0, true, true)]), 0);       // a DENY does not
    assert!(r.right(&ask(BEN), &[step(99, false, true)]).is_err());                 // a missing policy is not "no rule"
    assert!(r.right(&ask(BEN), &[]).is_err());
}
#[test]
fn damaged_people() {
    assert!(people(&[], &[]).is_ok());
    assert!(people(&[(DEV, GUESTS), (GUESTS, DEV)], &[]).is_err());
    assert!(people(&[(DEV, DEV)], &[]).is_err());
    assert!(people(&[(ANNA, BEN)], &[]).is_err());
    assert!(people(&[(ANNA, DEV), (ANNA, DEV)], &[]).is_err());
    for bad in [(30, 99, 1, 1, 1), (99, ANNA, 1, 1, 1), (30, ANNA, 4, 1, 1), (30, ANNA, 1, 0, 1), (30, ANNA, 1, 0x10000, 1), (30, ANNA, 1, 1, 0)] { assert!(people(&[], &[bad]).is_err()); }
}
