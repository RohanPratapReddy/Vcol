// host.rs: what glue for a library in Rust needs to be an add-on of Vcol (.dmp/design/addon-libraries.md). `vcol addon attach NAME --rust LIB.rs` writes main.rs, which includes this file
// and the user's source as a module, from the words of the user, and builds it with the user's rustc behind the locks of utils/versioning/external/code. Generic functions need a word that
// says for which type. A panic makes that one row an error; the process stays. It speaks the messages of addon-functions.md section 6.
#[allow(dead_code)]
pub mod vh {
    use std::io::{Read, Write};
    pub const NUMBER: u8 = 1; pub const WHOLE: u8 = 2; pub const TEXT: u8 = 4; pub const YESNO: u8 = 5; pub const BYTES: u8 = 8; pub const LIST: u8 = 9;
    pub struct In { pub name: &'static str, pub kind: u8, pub inner: u8, pub default: Option<&'static str>, pub repeated: bool }
    pub struct Fn { pub name: &'static str, pub inputs: Vec<In>, pub out: u8, pub out_inner: u8, pub call: fn(&Args, &mut Out) -> Result<(), String> }
    pub struct Col { kind: u8, inner: u8, rows: u32, blank: Option<Vec<u8>>, data: Vec<u8>, offs: Vec<u32> }
    pub struct Args<'a> { cols: &'a [Col], row: u32 }
    pub struct Out { kind: u8, inner: u8, rows: u32, blank: Vec<u8>, any: bool, data: Vec<u8>, offs: Vec<u32> }
    fn size(k: u8) -> usize { match k { YESNO => 1, 3 => 16, NUMBER | WHOLE | 6 | 7 => 8, _ => 0 } }

    impl Col { fn none(&self, r: u32) -> bool { self.blank.as_ref().is_some_and(|b| b[r as usize / 8] >> (r % 8) & 1 == 1) }
               fn piece(&self, r: u32) -> &[u8] { &self.data[self.offs[r as usize] as usize..self.offs[r as usize + 1] as usize] } }
    pub trait Get: Sized { fn get(c: &Col, r: u32) -> Result<Self, String>; }
    impl Get for f64 { fn get(c: &Col, r: u32) -> Result<Self, String> { if c.kind != NUMBER { return Err("not a number".into()) } Ok(f64::from_le_bytes(c.data[8 * r as usize..][..8].try_into().unwrap())) } }
    impl Get for i64 { fn get(c: &Col, r: u32) -> Result<Self, String> { if c.kind != WHOLE { return Err("not a whole number".into()) } Ok(i64::from_le_bytes(c.data[8 * r as usize..][..8].try_into().unwrap())) } }
    impl Get for i32 { fn get(c: &Col, r: u32) -> Result<Self, String> { i32::try_from(i64::get(c, r)?).map_err(|_| "too large for an i32".into()) } }
    impl Get for u32 { fn get(c: &Col, r: u32) -> Result<Self, String> { u32::try_from(i64::get(c, r)?).map_err(|_| "out of the range of a u32".into()) } }
    impl Get for bool { fn get(c: &Col, r: u32) -> Result<Self, String> { if c.kind != YESNO { return Err("not yes or no".into()) } Ok(c.data[r as usize] != 0) } }
    impl Get for String { fn get(c: &Col, r: u32) -> Result<Self, String> { if c.kind != TEXT { return Err("not a text".into()) } String::from_utf8(c.piece(r).to_vec()).map_err(|_| "no UTF-8".into()) } }
    impl Get for Vec<u8> { fn get(c: &Col, r: u32) -> Result<Self, String> { Ok(c.piece(r).to_vec()) } }
    impl Get for Vec<f64> { fn get(c: &Col, r: u32) -> Result<Self, String> { if c.kind != LIST || c.inner != NUMBER { return Err("not a list of numbers".into()) } Ok(c.piece(r).chunks_exact(8).map(|x| f64::from_le_bytes(x.try_into().unwrap())).collect()) } }
    impl Get for Vec<i64> { fn get(c: &Col, r: u32) -> Result<Self, String> { if c.kind != LIST || c.inner != WHOLE { return Err("not a list of whole numbers".into()) } Ok(c.piece(r).chunks_exact(8).map(|x| i64::from_le_bytes(x.try_into().unwrap())).collect()) } }
    impl<'a> Args<'a> {
        pub fn get<T: Get>(&self, k: usize) -> Result<T, String> { let c = self.cols.get(k).ok_or("an input is missing")?; if c.none(self.row) { return Err("blank".into()) } T::get(c, self.row) }
        pub fn opt<T: Get>(&self, k: usize) -> Result<Option<T>, String> { match self.cols.get(k) { Some(c) if !c.none(self.row) => T::get(c, self.row).map(Some), _ => Ok(None) } }
    }
    pub trait Put { fn put(self, o: &mut Out) -> Result<(), String>; }
    impl Out {
        fn mark(&mut self, none: bool) { if self.blank.len() * 8 <= self.rows as usize { self.blank.push(0) } if none { self.blank[self.rows as usize / 8] |= 1 << (self.rows % 8); self.any = true } }
        fn fixed(&mut self, b: &[u8]) { self.mark(false); self.data.extend_from_slice(b); self.rows += 1 }
        fn piece(&mut self, b: &[u8]) { self.mark(false); self.data.extend_from_slice(b); self.offs.push(self.data.len() as u32); self.rows += 1 }
        pub fn hole(&mut self) { self.mark(true); let s = size(self.kind); if s > 0 { self.data.extend(std::iter::repeat_n(0, s)) } else { self.offs.push(self.data.len() as u32) } self.rows += 1 }
        pub fn put<T: Put>(&mut self, v: T) -> Result<(), String> { v.put(self) }
    }
    impl Put for f64 { fn put(self, o: &mut Out) -> Result<(), String> { if o.kind != NUMBER { return Err("a number where another type was described".into()) } o.fixed(&self.to_le_bytes()); Ok(()) } }
    impl Put for f32 { fn put(self, o: &mut Out) -> Result<(), String> { f64::from(self).put(o) } }
    impl Put for i64 { fn put(self, o: &mut Out) -> Result<(), String> { match o.kind { WHOLE => o.fixed(&self.to_le_bytes()), NUMBER if self.unsigned_abs() <= 1 << 53 => o.fixed(&(self as f64).to_le_bytes()), NUMBER => return Err(format!("{self} is too large to be an exact number")), _ => return Err("a whole number where another type was described".into()) } Ok(()) } }
    impl Put for i32 { fn put(self, o: &mut Out) -> Result<(), String> { i64::from(self).put(o) } }
    impl Put for u32 { fn put(self, o: &mut Out) -> Result<(), String> { i64::from(self).put(o) } }
    impl Put for usize { fn put(self, o: &mut Out) -> Result<(), String> { i64::try_from(self).map_err(|_| "too large".to_string())?.put(o) } }
    impl Put for bool { fn put(self, o: &mut Out) -> Result<(), String> { if o.kind != YESNO { return Err("yes or no where another type was described".into()) } o.fixed(&[self as u8]); Ok(()) } }
    impl Put for String { fn put(self, o: &mut Out) -> Result<(), String> { self.as_str().put(o) } }
    impl Put for &str { fn put(self, o: &mut Out) -> Result<(), String> { if o.kind != TEXT { return Err("a text where another type was described".into()) } o.piece(self.as_bytes()); Ok(()) } }
    impl Put for Vec<f64> { fn put(self, o: &mut Out) -> Result<(), String> { if o.kind != LIST || o.inner != NUMBER { return Err("a list of numbers where another type was described".into()) } let b: Vec<u8> = self.iter().flat_map(|x| x.to_le_bytes()).collect(); o.piece(&b); Ok(()) } }
    impl Put for Vec<i64> { fn put(self, o: &mut Out) -> Result<(), String> { if o.kind != LIST || o.inner != WHOLE { return Err("a list of whole numbers where another type was described".into()) } let b: Vec<u8> = self.iter().flat_map(|x| x.to_le_bytes()).collect(); o.piece(&b); Ok(()) } }
    impl Put for u64 { fn put(self, o: &mut Out) -> Result<(), String> { i64::try_from(self).map_err(|_| "too large for a whole number of 64 bits".to_string())?.put(o) } }
    impl Put for Vec<u8> { fn put(self, o: &mut Out) -> Result<(), String> { if o.kind != BYTES { return Err("bytes where another type was described".into()) } o.piece(&self); Ok(()) } }
    impl<T: Put> Put for Option<T> { fn put(self, o: &mut Out) -> Result<(), String> { match self { Some(v) => v.put(o), None => { o.hole(); Ok(()) } } } }
    impl<T: Put, E: std::fmt::Display> Put for Result<T, E> { fn put(self, o: &mut Out) -> Result<(), String> { match self { Ok(v) => v.put(o), Err(e) => Err(e.to_string()) } } }

    // the messages keep the standard input and output for themselves: what a library prints goes to the standard error, which Vcol notes, and what it reads is empty
    extern "C" { fn dup(fd: i32) -> i32; fn dup2(from: i32, to: i32) -> i32; }
    static PIPE: std::sync::OnceLock<(std::fs::File, std::fs::File)> = std::sync::OnceLock::new();
    fn pipe() -> &'static (std::fs::File, std::fs::File) {
        use std::os::fd::{AsRawFd, FromRawFd};
        PIPE.get_or_init(|| {
            let (r, w) = std::io::pipe().unwrap_or_else(|_| std::process::exit(1)); drop(w);
            // SAFETY: 0, 1 and 2 are open: Vcol started this process with them; the new numbers belong to nobody else
            unsafe { let (i, o) = (dup(0), dup(1)); if i < 0 || o < 0 || dup2(2, 1) < 0 || dup2(r.as_raw_fd(), 0) < 0 { std::process::exit(1) } (std::fs::File::from_raw_fd(i), std::fs::File::from_raw_fd(o)) }
        })
    }
    fn w32(o: &mut Vec<u8>, v: u32) { o.extend_from_slice(&v.to_le_bytes()) }
    fn text(o: &mut Vec<u8>, t: &str) { w32(o, t.len() as u32); o.extend_from_slice(t.as_bytes()) }
    fn send(kind: u8, body: &[u8]) {
        let mut s = &pipe().1; let mut at = 0; let mut all = Vec::with_capacity(body.len() + 8);
        loop { let n = (body.len() - at).min(1 << 20); let more = at + n < body.len(); all.extend_from_slice(&[kind | if more { 128 } else { 0 }, 0, 0, 0]); all.extend_from_slice(&(n as u32).to_le_bytes()); all.extend_from_slice(&body[at..at + n]); at += n; if !more { break } }
        if s.write_all(&all).is_err() { std::process::exit(1) }
    }
    fn receive() -> Option<(u8, Vec<u8>)> {
        let mut i = &pipe().0; let mut body = Vec::new();
        loop { let mut h = [0u8; 8]; i.read_exact(&mut h).ok()?; let n = u32::from_le_bytes(h[4..].try_into().unwrap()) as usize; let at = body.len(); body.resize(at + n, 0); i.read_exact(&mut body[at..]).ok()?; if h[0] & 128 == 0 { return Some((h[0] & 127, body)) } }
    }
    fn describe(name: &str, version: &str, licence: &str, f: &[Fn]) -> Vec<u8> {
        let mut o = Vec::new(); w32(&mut o, 2); text(&mut o, name); text(&mut o, version); text(&mut o, licence); w32(&mut o, 0); w32(&mut o, 0); w32(&mut o, 0); text(&mut o, ""); w32(&mut o, f.len() as u32);
        for x in f {
            text(&mut o, x.name); w32(&mut o, x.inputs.len() as u32);
            for i in &x.inputs { text(&mut o, i.name); o.extend_from_slice(&[i.kind, i.inner, i.default.is_some() as u8]); text(&mut o, i.default.unwrap_or("")); o.extend_from_slice(&[i.repeated as u8, 0]); text(&mut o, "") }
            o.extend_from_slice(&[x.out, x.out_inner, 1, 1, 0]); text(&mut o, "");
        }
        o
    }
    fn columns(b: &[u8], count: u16) -> Vec<Col> {           // the port in Rust has checked every length already; this only finds the parts
        let mut at = 0; let mut out = Vec::new(); let r32 = |p: &[u8]| u32::from_le_bytes(p[..4].try_into().unwrap());
        for _ in 0..count {
            let (kind, flags, inner, rows) = (b[at], b[at + 1], b[at + 2], r32(&b[at + 4..])); at += 8;
            let blank = if flags & 1 == 1 { let n = (rows as usize).div_ceil(8); at += n; Some(b[at - n..at].to_vec()) } else { None };
            let s = size(kind);
            if s > 0 { let n = s * rows as usize; out.push(Col { kind, inner, rows, blank, data: b[at..at + n].to_vec(), offs: vec![] }); at += n; }
            else { let offs: Vec<u32> = (0..=rows as usize).map(|k| r32(&b[at + 4 * k..])).collect(); at += 4 * (rows as usize + 1); let n = *offs.last().unwrap() as usize; out.push(Col { kind, inner, rows, blank, data: b[at..at + n].to_vec(), offs }); at += n; }
        }
        out
    }
    pub fn main(name: &str, version: &str, licence: &str, f: &[Fn]) {
        let about = describe(name, version, licence, f);
        match std::env::args().nth(1).as_deref() {
            Some("describe") => return send(64, &about),
            Some("check") => return,
            Some("look") => { let r: Vec<String> = f.iter().map(|x| format!("{{\"call\":\"{0}\",\"name\":\"{0}\",\"from\":\"word\"}}", x.name)).collect(); print!("{{\"ready\":[{}],\"word\":[],\"not\":[]}}", r.join(",")); return }
            Some("serve") => { pipe(); }
            _ => { eprintln!("this is glue of Vcol for a library in Rust"); std::process::exit(2) }
        }
        std::panic::set_hook(Box::new(|_| {}));                     // a panic is reported as the error of its row, not on the standard error
        while let Some((kind, b)) = receive() {
            if kind == 1 { send(65, &about); continue }
            if kind != 8 || b.len() < 12 { let mut e = vec![1]; text(&mut e, "this add-on has only functions"); send(67, &e); continue }
            let index = u32::from_le_bytes(b[..4].try_into().unwrap()) as usize; let rows = u32::from_le_bytes(b[4..8].try_into().unwrap()); let count = u16::from_le_bytes(b[8..10].try_into().unwrap());
            let Some(x) = f.get(index) else { std::process::exit(1) };
            let cols = columns(&b[12..], count);
            let mut o = Out { kind: x.out, inner: x.out_inner, rows: 0, blank: vec![], any: false, data: vec![], offs: vec![0] };
            for r in 0..rows {
                let before = o.rows;
                let got = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| (x.call)(&Args { cols: &cols, row: r }, &mut o)));
                let why = match got { Ok(Ok(())) => None, Ok(Err(e)) => Some(e), Err(p) => Some(p.downcast_ref::<&str>().map(|s| s.to_string()).or_else(|| p.downcast_ref::<String>().cloned()).unwrap_or_else(|| "it panicked".into())) };
                if let Some(w) = why { if o.rows == before { o.hole() } let mut m = Vec::new(); w32(&mut m, r); text(&mut m, &w.chars().take(200).collect::<String>()); send(74, &m) }
            }
            let mut c = vec![1, 0, o.kind, o.any as u8, o.inner, 0]; w32(&mut c, o.rows);
            if o.any { o.blank.resize((o.rows as usize).div_ceil(8), 0); c.extend_from_slice(&o.blank) }
            if size(o.kind) == 0 { for v in &o.offs { w32(&mut c, *v) } }
            c.extend_from_slice(&o.data); send(73, &c);
        }
    }
}
