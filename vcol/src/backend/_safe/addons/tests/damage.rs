//! Whatever bytes come out of an add-on: a checked answer or an error, never a panic, and never more memory than what came.
use std::time::{Duration, Instant};
use vcol_addons::conditions::Conditions;
use vcol_addons::description::Description;
use vcol_addons::message::{self, kind, Answer, Open, Packet};
use vcol_addons::picture::{Found, Picture, Samples, Tags};
use vcol_addons::wire::{self, Dec, Enc};
use vcol_addons::words::{Limits, Matrix, PixelLayout, Range, SampleKind, ShortName, Time};

struct Rnd(u64);
impl Rnd {
    fn next(&mut self) -> u64 { self.0 ^= self.0 << 13; self.0 ^= self.0 >> 7; self.0 ^= self.0 << 17; self.0 }
    fn below(&mut self, n: usize) -> usize { if n == 0 { 0 } else { (self.next() % n as u64) as usize } }
    fn hurt(&mut self, b: &[u8]) -> Vec<u8> {
        let mut v = b.to_vec();
        for _ in 0..=self.below(4) {
            let at = self.below(v.len());
            match self.below(6) {
                0 if !v.is_empty() => v[at] ^= 1 << self.below(8),
                1 if !v.is_empty() => v[at] = [0, 1, 127, 128, 255][self.below(5)],
                2 => v.truncate(at),
                3 if v.len() > 4 => { let at = self.below(v.len() - 4); let n = [0u32, 1, 0x7FFF_FFFF, 0xFFFF_FFFF, 0x0001_0000][self.below(5)]; v[at..at + 4].copy_from_slice(&n.to_le_bytes()); }
                4 => { let b = self.next() as u8; v.insert(at, b); }
                _ => { let e = v[at.min(v.len())..].to_vec(); v.extend(e); }
            }
        }
        v
    }
}
fn description() -> Vec<u8> {
    let text = |e: &mut Enc, s: &str| { e.text(s); };
    let mut e = Enc::default();
    let _ = &text;
    let d = { let mut a = vcol_addons::author::Addon::new("name", "1.2", "MIT").unwrap(); a.conditions("threads=2").unwrap(); a };
    let mut out = Vec::new();
    d.talk(&mut { let mut v = Vec::new(); wire::send(&mut v, kind::HELLO, &[&message::hello(&Limits::default())]).unwrap(); std::io::Cursor::new(v) }, &mut out).unwrap();
    e.0.extend(wire::receive(&mut out.as_slice(), 1 << 20).unwrap().unwrap().1);
    e.0
}
#[test]
fn answers() {
    let l = Limits { width: 64, height: 64, bytes: 1 << 20, ..Limits::default() };
    let t = Time::new(1, 25).unwrap();
    let seeds: Vec<(u8, Vec<u8>)> = [
        Answer::Picture(Picture::new(t, 5, 3, PixelLayout::Yuv420, Matrix::Bt709, Range::Limited, vec![9; PixelLayout::Yuv420.bytes(5, 3).unwrap() as usize], &l).unwrap()),
        Answer::Samples(Samples::new(t, 48000, 2, SampleKind::I16, vec![1; 40]).unwrap()),
        Answer::Tags(Tags::new(vec![("a".into(), "b".into()), ("title".into(), "x y".into())]).unwrap()),
        Answer::Found(vec![Found::new(1.0, 1.0, 2.0, 2.0, 0.5, "cat".into(), (10, 10)).unwrap()]),
        Answer::Ready, Answer::Done,
    ].iter().map(|a| { let (k, mut h, tail) = a.write(); h.extend_from_slice(tail); assert!(Answer::read(k, h.clone(), &l, (10, 10)).is_ok(), "{k}"); (k, h) })
        .chain([(kind::IS, description()), (kind::DESCRIPTION, description()), (kind::REFUSED, { let mut e = Enc::default(); e.u8(2).text("no"); e.0 })]).collect();
    let (mut r, end, mut good, mut bad) = (Rnd(0x9E37_79B9_7F4A_7C15), Instant::now() + Duration::from_secs(8), 0u64, 0u64);
    while Instant::now() < end {
        for _ in 0..500 {
            let (k, b) = &seeds[r.below(seeds.len())];
            let v = r.hurt(b);
            let k = if r.below(20) == 0 { r.next() as u8 } else { *k };
            match Answer::read(k, v.clone(), &l, (10, 10)) {
                Ok(Answer::Picture(p)) => { assert!(p.width() <= 64 && p.height() <= 64 && p.layout().bytes(p.width(), p.height()) == Some(p.data().len() as u64)); good += 1; }
                Ok(Answer::Found(f)) => { for x in &f { let (n, _) = x.parts(); assert!(n.iter().all(|v| v.is_finite())); } good += 1; }
                Ok(_) => good += 1,
                Err(e) => { assert!(!e.to_string().contains(|c: char| c.is_control()), "{e:?}"); bad += 1; }
            }
            let mut w = Vec::new();
            wire::send(&mut w, k & 127, &[&v]).unwrap();
            let w = if r.below(2) == 0 { r.hurt(&w) } else { w };
            let mut from = w.as_slice();
            while let Ok(Some((_, b))) = wire::receive(&mut from, 1 << 20) { assert!(b.len() <= w.len()); }
            let (_, _, _) = (Open::read(&v).is_ok(), Packet::read(&v).is_ok(), Description::read(&mut Dec::new(&v)).is_ok());
        }
    }
    assert!(good > 1000 && bad > 1000, "{good} {bad}");
}
#[test]
fn conditions() {
    let words = ["until=2027-06-30", "hours=22-06", "days=mon-fri", "where=cli,program", "use=video", "threads=4", "devices=gpu,npu", "in=/a/b", "most-pixels=3840x2160", "memory=512", "per-hour=3", "locks=all-but-network", "ask=yes", "=", " ", "threads=", "\u{e9}=x", "seconds=99999999999999999999"];
    let (mut r, end) = (Rnd(77), Instant::now() + Duration::from_secs(4));
    while Instant::now() < end {
        let n = r.below(5);
        let s = (0..n).map(|_| words[r.below(words.len())]).collect::<Vec<_>>().join(" ");
        let s = if r.below(2) == 0 { String::from_utf8_lossy(&r.hurt(s.as_bytes())).into_owned() } else { s };
        for owner in [false, true] {
            if let Ok(c) = Conditions::parse(&s, owner) {
                let again = Conditions::parse(&c.to_string(), owner);      // what is shown means the same
                assert_eq!(again.as_ref(), Ok(&c), "{s:?} became {c}");
                assert!(owner || (c.devices == 0 && c.without == 0 && c.keep.is_none()), "{s:?}");
            }
        }
    }
}
#[test]
fn names() {
    let mut r = Rnd(5);
    for _ in 0..200_000 {
        let n = r.below(40);
        let s: String = (0..n).map(|_| char::from_u32(r.next() as u32 % 300).unwrap_or('/')).collect();
        if let Ok(x) = ShortName::new(&s) { assert!(!x.as_str().is_empty() && x.as_str().len() <= 32 && x.as_str().bytes().all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b"-_.".contains(&b)), "{s:?}"); }
    }
}
