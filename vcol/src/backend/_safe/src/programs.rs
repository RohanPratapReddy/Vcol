//! `NAME.qvcol`: the code and the instructions that belong to a database file: triggers, functions, procedures, scripts, users, roles, rights, settings, the map of a cluster, sheets, and texts of
//! commands that wait to be run (SPEC 20.12). What is in there runs, or says who may do what, so nothing in it is guessed, skipped or repaired here: one odd bit, and the file is refused.
//!
//! Its first 256 bytes are those of every Vcol file, with 1 in byte 53. 256 bytes stand behind them: its own uid, that of the data file, revision, time, places of the list and of the contents. (In the
//! older form 64: id of the database, revision, time, places.) Then the list, 64 bytes for each object, and the contents. Repair bytes may follow.
use crate::error::{bad, extent, need, unsupported, Error, Result};
use crate::format::{is_zero, slice, u16_at, u32_at, u64_at, up, zero};
use crate::integrity::{hash, sha256, Hash};
use crate::json::Json;
use crate::{prefix, repair};
use std::collections::HashSet;

/// All of it, without repair bytes.
pub const MAX_BYTES: u64 = 64 << 20;
const ENTRY: u64 = 64;
/// A number of a database or of a table that is none.
const NONE: u32 = u32::MAX;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
#[repr(u8)]
pub enum Kind {
    Trigger = 1,
    Function,
    Procedure,
    Script,
    User,
    Role,
    Grant,
    Setting,
    Slots,
    Search,
    Sheet,
    Text,
}
impl Kind {
    const ALL: [Kind; 12] = [
        Kind::Trigger, Kind::Function, Kind::Procedure, Kind::Script, Kind::User, Kind::Role, Kind::Grant, Kind::Setting, Kind::Slots, Kind::Search, Kind::Sheet, Kind::Text,
    ];
    fn of(b: u8) -> Option<Kind> {
        Kind::ALL.get(usize::from(b).checked_sub(1)?).copied()
    }
}

/// One object. Its texts are those of the file, which was checked.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Object<'a> {
    pub kind: Kind,
    /// A trigger that is switched off.
    pub off: bool,
    pub database: Option<u32>,
    pub table: Option<u32>,
    pub name: &'a str,
    /// A JSON object.
    pub head: &'a str,
    pub text: &'a str,
}
/// A whole file that is right.
#[derive(Debug, Clone)]
pub struct Programs<'a> {
    /// The uid of the data file they belong to. In the older form the id of the database, and zeros behind it.
    pub of: [u8; 64],
    pub revision: u64,
    /// Milliseconds since 1970.
    pub time: u64,
    /// The digest that stands for all of it: who approves it approves these objects of this file, and nothing else.
    pub digest: Hash,
    pub objects: Vec<Object<'a>>,
}

/// Digest of all contents: of the digests of the objects, in the order of the list.
pub(crate) fn contents(list: &[u8]) -> Hash {
    let leaves: Vec<u8> = list.chunks_exact(ENTRY as usize).flat_map(|e| e[32..64].iter().copied()).collect();
    hash(Some(2), &leaves)
}
fn number(n: u32) -> Option<u32> {
    (n != NONE).then_some(n)
}
impl<'a> Programs<'a> {
    /// `b`: the file as it lies on the disk.
    pub fn open(b: &'a [u8]) -> Result<Programs<'a>> {
        prefix::objects(b, prefix::PROGRAMS)?;
        let end = repair::whole_objects(b)?;
        need!(end <= MAX_BYTES, Error::LimitExceeded { limit: "bytes of programs", value: end, max: MAX_BYTES });
        let file = slice(b, 0, end)?;
        // the header: everything below is read from what this digest covers
        let head = prefix::beside(file)?;
        let digest = prefix::digest(slice(file, 0, head.first)?);
        let odd = |d: &str| bad("programs", d);
        let [list_at, list_len, data_at, data_len] = head.places;
        let n = u64_at(file, 96)?;
        need!(list_at == head.first && n.checked_mul(ENTRY) == Some(list_len) && list_at.checked_add(list_len) == Some(data_at) && data_at.checked_add(data_len) == Some(end), extent("the parts do not touch"));
        need!(u64_at(file, 104)? == 0, odd("it gives a number of columns"));
        let list = slice(file, list_at, list_len)?;
        need!(sha256(list)[..] == file[144..176], Error::DigestMismatch { region: "list" });
        need!(contents(list)[..] == file[176..208], Error::DigestMismatch { region: "contents" });
        need!(!is_zero(&head.of), odd("without the id of a data file"));
        let mut objects = Vec::new();
        let (mut at, mut kinds, mut names) = (data_at, [0u8; 32], HashSet::new());
        for e in list.chunks_exact(ENTRY as usize) {
            let kind = Kind::of(e[0]).ok_or_else(|| unsupported(format!("an object of kind {} is not known here: a newer release has written it", e[0])))?;
            let flags = u16_at(e, 2)?;
            let (database, table) = (number(u32_at(e, 4)?), number(u32_at(e, 8)?));
            let (a, h, t) = (u64::from(u32_at(e, 12)?), u64::from(u32_at(e, 16)?), u64::from(u32_at(e, 20)?));
            need!(e[1] <= 1 && (flags == 0 || (flags == 1 && kind == Kind::Trigger)), odd("a language or a flag that is not known here"));
            need!(database.is_some() || table.is_none(), odd("a table without a database"));
            need!(kind != Kind::Trigger || table.is_some(), odd("a trigger without a table"));
            need!((1..=1000).contains(&a), odd("a name has 1 to 1000 bytes"));
            need!(u64_at(e, 24)? == at, extent("an object is not where the one before it ends"));
            let len = a + h + t;                                       // three numbers of 32 bits
            let all = slice(file, at, up(len, 8)?)?;
            let (own, rest) = all.split_at(len as usize);
            zero(rest, "programs")?;
            need!(hash(Some(0), own)[..] == e[32..64], Error::DigestMismatch { region: "object" });
            need!(!own.contains(&0), odd("a zero byte in a text"));
            let part = |from: u64, n: u64| std::str::from_utf8(slice(own, from, n)?).map_err(|_| odd("a text that is not UTF-8"));
            let (name, head, text) = (part(0, a)?, part(a, h)?, part(a + h, t)?);
            need!(matches!(Json::parse(head.as_bytes())?, Json::Object(_)), odd("the head of an object is not a JSON object"));
            if kind == Kind::Sheet {
                need!(matches!(Json::parse(text.as_bytes())?, Json::Object(_)), odd("a sheet is not a JSON object"));
            }
            // two of one name: which one runs would depend on who looks. Names of sheets and texts keep their case, all others do not
            let same = if matches!(kind, Kind::Sheet | Kind::Text) { name.to_owned() } else { name.to_ascii_lowercase() };
            need!(names.insert((kind, database, same)), odd("two objects of the same kind with the same name"));
            kinds[usize::from(e[0]) / 8] |= 1 << (e[0] % 8);
            at += all.len() as u64;
            objects.push(Object { kind, off: flags & 1 != 0, database, table, name, head, text });
        }
        need!(at == end, extent("something stands behind the last object"));
        need!(file[56..88] == kinds, odd("the header names other kinds of objects than there are"));
        Ok(Programs { of: head.of, revision: head.revision, time: head.time, digest, objects })
    }
}

/// The bytes of such a file, for tests: nothing is looked at.
#[cfg(any(test, feature = "writer"))]
pub fn write(of: [u8; 64], revision: u64, time: u64, objects: &[Object<'_>]) -> Vec<u8> {
    let (mut list, mut data, mut kinds) = (Vec::new(), Vec::new(), [0u8; 32]);
    let at = if is_zero(&of[16..]) { 320 } else { 512 } + ENTRY * objects.len() as u64;
    for o in objects {
        let own = [o.name, o.head, o.text].concat();
        list.extend([o.kind as u8, 1, u8::from(o.off), 0]);
        for n in [o.database.unwrap_or(NONE), o.table.unwrap_or(NONE), o.name.len() as u32, o.head.len() as u32, o.text.len() as u32] {
            list.extend(n.to_le_bytes());
        }
        list.extend((at + data.len() as u64).to_le_bytes());
        list.extend(hash(Some(0), own.as_bytes()));
        data.extend(own.as_bytes());
        crate::integrity::pad8(&mut data);
        kinds[o.kind as usize / 8] |= 1 << (o.kind as u8 % 8);
    }
    let h = prefix::new_objects(prefix::PROGRAMS, objects.len() as u64, &kinds, &sha256(&list), &contents(&list));
    let h = prefix::new_beside(h, &of, revision, time, list.len() as u64, data.len() as u64);
    [h, list, data].concat()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn some() -> Vec<Object<'static>> {
        let o = |kind, database, table, name, text| Object { kind, off: false, database, table, name, head: "{}", text };
        vec![
            o(Kind::Trigger, Some(0), Some(3), "late", "CREATE TRIGGER late ..."),
            o(Kind::Sheet, Some(0), Some(3), "North", "{\"steps\":[]}"),
            o(Kind::Sheet, Some(0), Some(3), "north", "{}"),
            o(Kind::Text, None, None, "main", "INSERT INTO t VALUES (1);\nKEY set a 1;"),
        ]
    }
    fn file(o: &[Object<'_>]) -> Vec<u8> {
        write([7; 64], 5, 6, o)
    }
    #[test]
    fn whole() {
        let b = file(&some());
        let p = Programs::open(&b).unwrap();
        assert_eq!((p.of, p.revision, p.time, &p.objects), ([7; 64], 5, 6, &some()));
        assert_eq!(p.digest[..], b[112..144]);
        assert!(Programs::open(&file(&[])).unwrap().objects.is_empty());
    }
    /// Every single bit of the file counts.
    #[test]
    fn every_bit() {
        let good = file(&some());
        for k in 0..good.len() * 8 {
            let mut b = good.clone();
            b[k / 8] ^= 1 << (k % 8);
            assert!(Programs::open(&b).is_err(), "bit {k}");
        }
    }
    #[test]
    fn every_length() {
        let good = file(&some());
        for n in 0..good.len() {
            assert!(Programs::open(&good[..n]).is_err(), "{n} bytes");
        }
        assert!(Programs::open(&[&good[..], &[0; 8]].concat()).is_err());
    }
    /// Files whose digests are right, as somebody would make them who means harm.
    #[test]
    fn made_on_purpose() {
        let with = |f: fn(&mut Object<'static>)| {
            let mut o = some();
            f(&mut o[0]);
            Programs::open(&file(&o)).err().map(|e| e.to_string())
        };
        assert_eq!(with(|_| ()), None);
        assert!(with(|o| o.name = "").unwrap().contains("a name has"));
        assert!(with(|o| o.head = "[]").unwrap().contains("the head"));
        assert!(with(|o| o.head = "{\"a\":1,\"a\":2}").is_some());
        assert!(with(|o| o.text = "a\0b").unwrap().contains("zero byte"));
        assert!(with(|o| o.table = None).unwrap().contains("a trigger without"));
        assert!(with(|o| o.database = None).unwrap().contains("without a database"));
        assert_eq!(with(|o| o.off = true), None);
        let twice = |a: &'static str, kind| {
            let mut o = some();
            o.truncate(1);
            o[0].kind = kind;
            o.push(Object { name: a, ..o[0].clone() });
            Programs::open(&file(&o)).is_err()
        };
        assert!(twice("late", Kind::Trigger) && twice("LATE", Kind::Trigger) && !twice("later", Kind::Trigger) && !twice("LATE", Kind::Text) && twice("late", Kind::Text));
        let mut o = some();
        o[1].off = true;
        assert!(Programs::open(&file(&o)).is_err(), "a sheet that is off");
        o[1] = Object { text: "[]", off: false, ..o[1].clone() };
        assert!(Programs::open(&file(&o)).is_err(), "a sheet that is a list");
        assert!(Programs::open(&write([0; 64], 1, 1, &some())).is_err(), "no id");
    }
    /// A `.vcol` is no `.qvcol`, and the other way round.
    #[test]
    fn not_the_other() {
        let mut b = file(&some());
        assert!(!prefix::is(&b));
        b[53] = 0;
        assert!(Programs::open(&b).is_err());
        assert!(crate::SafeFile::open_buf(&file(&some())[..], &Default::default()).unwrap_err().to_string().contains(".qvcol"));
    }

    /// The older form: 320 first bytes, and the id of the database instead of a uid.
    #[test]
    fn older() {
        let mut of = [0; 64];
        of[..16].fill(9);
        let good = write(of, 5, 6, &some());
        let p = Programs::open(&good).unwrap();
        assert_eq!((p.of, p.revision, p.time, p.objects), (of, 5, 6, some()));
        assert!(good[51] == 1 && file(&some())[51] == 33);
        let mut b = good.clone();
        for k in 0..b.len() * 8 {
            b[k / 8] ^= 1 << (k % 8);
            assert!(Programs::open(&b).is_err(), "bit {k}");
            b[k / 8] ^= 1 << (k % 8);
        }
    }
}
