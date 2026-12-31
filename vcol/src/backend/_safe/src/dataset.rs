//! `NAME.dvcol`: what people say about the data beside it: descriptions of tables, links, summaries, inputs, sheets and pages (SPEC-DVCOL). Nothing in there runs. A reader still refuses it when one
//! bit is odd: a formula that was changed by damage would give wrong numbers without a sign.
//!
//! Here the bytes and the form of the texts are looked at, not what they mean: whether a page names a summary that is there is said by whoever shows it.
use crate::error::{bad, extent, need, Error, Result};
use crate::format::{slice, u16_at, u32_at, u64_at, up, zero};
use crate::integrity::{hash, sha256, Hash};
use crate::json::Json;
use crate::programs::contents;
use crate::{prefix, repair};
use std::collections::HashSet;

/// All of it, without repair bytes.
pub const MAX_BYTES: u64 = 16 << 20;
pub const MAX_OBJECTS: u64 = 10_000;
/// Of the text of one object.
pub const MAX_TEXT: u64 = 1 << 20;
/// Objects and lists within each other.
pub const MAX_DEPTH: u32 = 32;
const ENTRY: u64 = 64;
/// A number of a table that is none.
const NONE: u32 = u32::MAX;
/// The object that there is once at most, and that has a fixed name.
const ONE: u8 = 1;
const SUMMARY: u8 = 4;
const INPUT: u8 = 5;

/// The files with this form: byte 53, the name of the object that there is once, the last kind that is known here. `.dvcol`, `.avcol`, `.vvcol`, `.fvcol`.
const SORTS: [(u8, &str, u8); 4] = [(prefix::DATASET, "dataset", 7), (9, "archive", 5), (10, "versions", 6), (11, "files", 5)];

/// One object. Its texts are those of the file, which was checked.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Object<'a> {
    /// 1 dataset, 2 table, 3 link, 4 summary, 5 input, 6 sheet, 7 page. Others come from a newer release.
    pub kind: u8,
    /// Of the text. 1 is known here.
    pub form: u8,
    pub number: u32,
    pub table: Option<u32>,
    pub name: &'a str,
    /// A JSON object.
    pub text: &'a str,
}
/// A whole file that is right.
#[derive(Debug, Clone)]
pub struct Dataset<'a> {
    /// Byte 53: 3 `.dvcol`, 9 `.avcol`, 10 `.vvcol`, 11 `.fvcol`.
    pub sort: u8,
    /// The uid of the data file it belongs to. In the older form the id of the database and zeros behind it; all zeros: not said.
    pub of: [u8; 64],
    pub revision: u64,
    /// Milliseconds since 1970.
    pub time: u64,
    /// The next number that was never given.
    pub next: u64,
    /// The digest that stands for all of it.
    pub digest: Hash,
    /// It has objects that this release does not know: it can be read, and must not be written.
    pub newer: bool,
    pub objects: Vec<Object<'a>>,
}

/// Whether a formula can name it.
fn formula_name(s: &str) -> bool {
    let first = |c: char| c == '_' || c.is_ascii_alphabetic() || !c.is_ascii();
    s.len() <= 100 && s.starts_with(first) && s.chars().all(|c| first(c) || c.is_ascii_digit() || c == '.') && !s.eq_ignore_ascii_case("true") && !s.eq_ignore_ascii_case("false")
}
/// Not too deep, and no number that is infinite. `deep`: how many lists and objects are around it.
fn plain(v: &Json, deep: u32) -> bool {
    match v {
        Json::Number(x) => x.is_finite(),
        Json::List(l) => deep < MAX_DEPTH && l.iter().all(|x| plain(x, deep + 1)),
        Json::Object(m) => deep < MAX_DEPTH && m.iter().all(|x| plain(&x.1, deep + 1)),
        _ => true,
    }
}
impl<'a> Dataset<'a> {
    /// `b`: the file as it lies on the disk.
    pub fn open(b: &'a [u8]) -> Result<Dataset<'a>> {
        let (sort, one, most) = *SORTS.iter().find(|s| b.get(53) == Some(&s.0)).unwrap_or(&SORTS[0]);
        prefix::objects(b, sort)?;
        let pages = sort == prefix::DATASET;
        let end = repair::whole_objects(b)?;
        need!(end <= MAX_BYTES, Error::LimitExceeded { limit: "bytes of summaries and pages", value: end, max: MAX_BYTES });
        let file = slice(b, 0, end)?;
        // the header: everything below is read from what this digest covers
        let head = prefix::beside(file)?;
        let digest = prefix::digest(slice(file, 0, head.first)?);
        let odd = |d: &str| bad("dataset", d);
        let (n, next, revision) = (u64_at(file, 96)?, u64_at(file, 104)?, head.revision);
        let [list_at, list_len, data_at, data_len] = head.places;
        need!(n <= MAX_OBJECTS, Error::LimitExceeded { limit: "objects", value: n, max: MAX_OBJECTS });
        need!(list_at == head.first && list_len == n * ENTRY && data_at == head.first + list_len && data_at.checked_add(data_len) == Some(end), extent("the parts do not touch"));
        need!(next >= 1 && revision >= 1, odd("without a revision or a next number"));
        let list = slice(file, list_at, list_len)?;
        need!(sha256(list)[..] == file[144..176], Error::DigestMismatch { region: "list" });
        need!(contents(list)[..] == file[176..208], Error::DigestMismatch { region: "contents" });
        let mut objects = Vec::new();
        let (mut at, mut last, mut newer, mut kinds, mut names) = (data_at, 0, false, [0u8; 32], HashSet::new());
        for e in list.chunks_exact(ENTRY as usize) {
            let (kind, form, number, table) = (e[0], e[1], u32_at(e, 4)?, u32_at(e, 8)?);
            let (a, t) = (u64::from(u32_at(e, 12)?), u64::from(u32_at(e, 16)?));
            need!(kind >= 1 && form >= 1 && u16_at(e, 2)? == 0 && u32_at(e, 20)? == 0, odd("an entry of the list"));
            need!(number > last && number != NONE && u64::from(number) < next, odd("the numbers of the objects do not rise, or one is not given yet"));
            need!((1..=1000).contains(&a), odd("a name has 1 to 1000 bytes"));
            need!((2..=MAX_TEXT).contains(&t), odd("a text has 2 bytes to 1 MiB"));
            need!(u64_at(e, 24)? == at, extent("an object is not where the one before it ends"));
            let all = slice(file, at, up(a + t, 8)?)?;
            let (own, rest) = all.split_at((a + t) as usize);
            zero(rest, "dataset")?;
            need!(hash(Some(0), own)[..] == e[32..64], Error::DigestMismatch { region: "object" });
            need!(!own.contains(&0), odd("a zero byte in a text"));
            let part = |from: u64, n: u64| std::str::from_utf8(slice(own, from, n)?).map_err(|_| odd("a text that is not UTF-8"));
            let (name, text) = (part(0, a)?, part(a, t)?);
            let v = Json::parse(text.as_bytes())?;
            need!(matches!(v, Json::Object(_)), odd("the text of an object is not a JSON object"));
            need!(plain(&v, 0), odd("a text that is too deep, or with a number that is too large"));
            let known = kind <= most && form == 1;
            need!(pages || table == NONE, odd("an object that names a table"));
            newer |= !known;
            // summaries and inputs are named by formulas, which do not look at capitals: they share one set of names
            let named = pages && (kind == SUMMARY || kind == INPUT);
            let same = if named { (SUMMARY, name.to_ascii_lowercase()) } else { (kind, name.to_owned()) };
            need!(names.insert(same), odd("two objects with the same name"));
            need!(!known || kind != ONE || name == one, odd("the object that there is once has another name"));
            need!(!known || !named || formula_name(name), odd("a summary or an input with a name that no formula can have"));
            kinds[usize::from(kind) / 8] |= 1 << (kind % 8);
            last = number;
            at += all.len() as u64;
            objects.push(Object { kind, form, number, table: (table != NONE).then_some(table), name, text });
        }
        need!(at == end, extent("something stands behind the last object"));
        need!(file[56..88] == kinds, odd("the header names other kinds of objects than there are"));
        Ok(Dataset { sort, of: head.of, revision, time: head.time, next, digest, newer, objects })
    }
}

/// The bytes of such a file, for tests: nothing is looked at. `next` 0: the one behind the largest.
#[cfg(any(test, feature = "writer"))]
pub fn write(of: [u8; 64], revision: u64, time: u64, next: u64, objects: &[Object<'_>]) -> Vec<u8> {
    write_as(prefix::DATASET, of, revision, time, next, objects)
}
/// The same for one of the other sorts.
#[cfg(any(test, feature = "writer"))]
pub fn write_as(sort: u8, of: [u8; 64], revision: u64, time: u64, next: u64, objects: &[Object<'_>]) -> Vec<u8> {
    let (mut list, mut data, mut kinds) = (Vec::new(), Vec::new(), [0u8; 32]);
    let at = if crate::format::is_zero(&of[16..]) { 320 } else { 512 } + ENTRY * objects.len() as u64;
    for o in objects {
        let own = [o.name, o.text].concat();
        list.extend([o.kind, o.form, 0, 0]);
        for n in [o.number, o.table.unwrap_or(NONE), o.name.len() as u32, o.text.len() as u32, 0] {
            list.extend(n.to_le_bytes());
        }
        list.extend((at + data.len() as u64).to_le_bytes());
        list.extend(hash(Some(0), own.as_bytes()));
        data.extend(own.as_bytes());
        crate::integrity::pad8(&mut data);
        kinds[usize::from(o.kind) / 8] |= 1 << (o.kind % 8);
    }
    let mut h = prefix::new_objects(sort, objects.len() as u64, &kinds, &sha256(&list), &contents(&list));
    let next = if next > 0 { next } else { objects.iter().map(|o| u64::from(o.number)).max().unwrap_or(0) + 1 };
    h[104..112].copy_from_slice(&next.to_le_bytes());
    let h = prefix::new_beside(h, &of, revision, time, list.len() as u64, data.len() as u64);
    [h, list, data].concat()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn o<'a>(number: u32, kind: u8, name: &'a str, text: &'a str) -> Object<'a> {
        Object { kind, form: 1, number, table: (kind == 2).then_some(number), name, text }
    }
    fn some() -> Vec<Object<'static>> {
        vec![
            o(1, 1, "dataset", "{\"title\":\"Tea shops\",\"first\":7}"),
            o(2, 2, "sales", "{\"columns\":[[\"price\",\"number\"]]}"),
            o(4, 3, "shop of the sale", "{\"from\":[\"sales\",\"shop\"],\"to\":[\"shops\",\"shop\"]}"),
            o(5, 4, "revenue", "{\"table\":\"sales\",\"formula\":\"=SUM([price]*[amount])\"}"),
            o(6, 5, "größe.2", "{\"value\":0.5}"),
            o(7, 7, "Overview", "{\"rows\":[]}"),
            o(9, 6, "overview", "{}"),
        ]
    }
    fn file(o: &[Object<'_>]) -> Vec<u8> {
        write([7; 64], 5, 6, 0, o)
    }
    fn why(o: &[Object<'_>]) -> Option<String> {
        Dataset::open(&file(o)).err().map(|e| e.to_string())
    }
    #[test]
    fn whole() {
        let b = file(&some());
        let d = Dataset::open(&b).unwrap();
        assert_eq!((d.of, d.revision, d.time, d.next, d.newer, &d.objects), ([7; 64], 5, 6, 10, false, &some()));
        assert_eq!(d.digest[..], b[112..144]);
        assert!(Dataset::open(&file(&[])).unwrap().objects.is_empty());
        assert!(Dataset::open(&write([0; 64], 1, 0, 0, &some())).is_ok(), "a plain file has no id");
    }
    /// The files about archives, versions and file systems have the same form, with other kinds.
    #[test]
    fn other_sorts() {
        for (sort, one, last) in [(9, "archive", 5), (10, "versions", 6), (11, "files", 5)] {
            let make = |v: &[Object<'_>]| write_as(sort, [7; 64], 1, 0, 0, v);
            let good = make(&[o(1, 1, one, "{}"), o(2, 3, "3", "{\"title\":\"x\"}"), o(3, last, "2 x", "{}")]);
            let d = Dataset::open(&good).unwrap();
            assert_eq!((d.sort, d.newer, d.objects.len()), (sort, false, 3));
            assert!(crate::SafeFile::open_buf(&good[..], &Default::default()).is_err());
            for k in 0..good.len() {
                let mut b = good.clone();
                b[k] ^= 1;
                assert!(Dataset::open(&b).is_err(), "sort {sort}, byte {k}");
            }
            assert!(Dataset::open(&make(&[o(1, last + 1, "x", "{}")])).unwrap().newer);
            assert!(Dataset::open(&make(&[o(1, 1, "dataset", "{}")])).is_err());
            assert!(Dataset::open(&make(&[Object { table: Some(1), ..o(1, 3, "x", "{}") }])).is_err());
        }
    }
    /// Every single bit of the file counts.
    #[test]
    fn every_bit() {
        let good = file(&some());
        for k in 0..good.len() * 8 {
            let mut b = good.clone();
            b[k / 8] ^= 1 << (k % 8);
            assert!(Dataset::open(&b).is_err(), "bit {k}");
        }
    }
    #[test]
    fn every_length() {
        let good = file(&some());
        for n in 0..good.len() {
            assert!(Dataset::open(&good[..n]).is_err(), "{n} bytes");
        }
        for more in [1, 8, 64] {
            assert!(Dataset::open(&[&good[..], &vec![0; more]].concat()).is_err());
        }
    }
    /// Files whose digests are right, as somebody would make them who means harm.
    #[test]
    fn made_on_purpose() {
        let deep = |n: usize| format!("{{\"a\":{}{}}}", "[".repeat(n), "]".repeat(n));
        let (long, name100, name101, ok, over) = ("n".repeat(1001), "n".repeat(100), "n".repeat(101), deep(31), deep(32));
        for wrong in [
            vec![o(1, 6, "x", "{}"), o(1, 6, "y", "{}")],
            vec![o(2, 6, "x", "{}"), o(1, 6, "y", "{}")],
            vec![o(0, 6, "x", "{}")],
            vec![o(NONE, 6, "x", "{}")],
            vec![o(1, 6, "x", "{}"), o(2, 6, "x", "{}")],
            vec![o(1, 4, "a", "{}"), o(2, 5, "A", "{}")],
            vec![o(1, 1, "dataset", "{}"), o(2, 1, "other", "{}")],
            vec![o(1, 1, "Dataset", "{}")],
            vec![o(1, 4, "per piece", "{}")],
            vec![o(1, 5, "2x", "{}")],
            vec![o(1, 5, ".x", "{}")],
            vec![o(1, 5, "true", "{}")],
            vec![o(1, 4, "False", "{}")],
            vec![o(1, 4, &name101, "{}")],
            vec![o(1, 6, &long, "{}")],
            vec![o(1, 6, "", "{}")],
            vec![o(1, 6, "x", "{\"a\":1,\"a\":2}")],
            vec![o(1, 6, "x", "[1]")],
            vec![o(1, 6, "x", "{\"a\":NaN}")],
            vec![o(1, 6, "x", "{\"a\":1e999}")],
            vec![o(1, 6, "x", "{\"a\":-Infinity}")],
            vec![o(1, 6, "x", "{\"a\":")],
            vec![o(1, 6, "x", "{} {}")],
            vec![o(1, 6, "x", "{\"a\":\"\0\"}")],
            vec![o(1, 6, "x\0", "{}")],
            vec![o(1, 6, "x", &over)],
            vec![o(1, 0, "x", "{}")],
            vec![Object { form: 0, ..o(1, 6, "x", "{}") }],
        ] {
            assert!(why(&wrong).is_some(), "{wrong:?}");
        }
        for right in [vec![o(1, 6, "x", &ok)], vec![o(1, 4, &name100, "{}")], vec![o(1, 6, "x", "{}"), o(2, 7, "x", "{}"), o(3, 4, "x", "{}")], vec![o(1, 6, "x", "{}"), o(2, 6, "X", "{}")], vec![o(NONE - 1, 6, "x", "{}")]] {
            assert_eq!(why(&right), None, "{right:?}");
        }
        assert!(Dataset::open(&write([0; 64], 1, 1, 9, &some())).is_err(), "the next number is one that is there");
        assert!(Dataset::open(&write([0; 64], 1, 1, 99, &some())).is_ok(), "objects behind the last one are gone");
        assert!(Dataset::open(&write([0; 64], 0, 1, 0, &some())).is_err(), "no revision");
    }
    /// Kinds, forms and members of a later release.
    #[test]
    fn newer() {
        let b = file(&[o(1, 8, "x", "{}")]);
        assert!(Dataset::open(&b).unwrap().newer);
        assert!(Dataset::open(&file(&[Object { form: 2, ..o(1, 4, "per piece", "{}") }])).unwrap().newer);
        assert!(!Dataset::open(&file(&[o(1, 6, "x", "{\"what is this\":1}")])).unwrap().newer);
        assert!(why(&[o(1, 200, "x", "{}"), o(2, 200, "x", "{}")]).is_some());
    }
    #[test]
    fn limits() {
        let n = MAX_OBJECTS as u32;
        let names: Vec<String> = (0..=n).map(|k| k.to_string()).collect();
        let many: Vec<_> = (0..=n).map(|k| o(k + 1, 6, &names[k as usize], "{}")).collect();
        assert!(why(&many).unwrap().contains("objects"));
        assert_eq!(why(&many[1..]), None);
        let text = |n: usize| format!("{{\"a\":\"{}\"}}", "x".repeat(n - 8));
        let (most, over) = (text(1 << 20), text((1 << 20) + 1));
        assert_eq!(why(&[o(1, 6, "x", &most)]), None);
        assert!(why(&[o(1, 6, "x", &over)]).is_some());
        let full: Vec<_> = (0..16).map(|k| o(k + 1, 6, &names[k as usize], &most)).collect();
        assert!(why(&full).unwrap().contains("bytes of summaries"));
        assert_eq!(why(&full[1..]), None);
    }
    /// Each of the three is refused as one of the others.
    #[test]
    fn not_the_others() {
        let b = file(&some());
        assert!(!prefix::is(&b));
        for sort in [0, 1, 2, 4, 5, 6, 255] {
            let mut c = b.clone();
            c[53] = sort;
            assert!(Dataset::open(&c).is_err() && crate::Programs::open(&c).is_err());
        }
        assert!(crate::Programs::open(&b).is_err());
        assert!(crate::SafeFile::open_buf(&b[..], &Default::default()).unwrap_err().to_string().contains(".dvcol"));
    }

    /// The older form: 320 first bytes, and the id of the database instead of a uid.
    #[test]
    fn older() {
        let mut of = [0; 64];
        of[..16].fill(9);
        let good = write(of, 5, 6, 0, &some());
        let p = Dataset::open(&good).unwrap();
        assert_eq!((p.of, p.revision, p.time, p.objects), (of, 5, 6, some()));
        assert!(good[51] == 1 && file(&some())[51] == 33);
        let mut b = good.clone();
        for k in 0..b.len() * 8 {
            b[k / 8] ^= 1 << (k % 8);
            assert!(Dataset::open(&b).is_err(), "bit {k}");
            b[k / 8] ^= 1 << (k % 8);
        }
    }
}
