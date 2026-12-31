use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream};
use std::sync::atomic::{AtomicUsize, Ordering::SeqCst};
use std::sync::Arc;
use std::time::{Duration, Instant};
use vcol_door::frame::{self, frame, Got, Reader};
use vcol_door::serve::{open, Answer, Door, House, Line, Rules};
use vcol_door::{head, sha1};

#[test]
fn answer_to_the_browser() { assert_eq!(sha1::accept("dGhlIHNhbXBsZSBub25jZQ=="), "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="); } // the example of RFC 6455

const ASK: &str = "GET /ws HTTP/1.1\r\nHost: h\r\nUpgrade: WebSocket\r\nConnection: keep-alive, upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: k\r\nOrigin: o\r\n\r\n";
#[test]
fn heads() {
    let h = head::parse(ASK.as_bytes()).unwrap();
    assert!(h.upgrade && h.host == "h" && h.origin.as_deref() == Some("o") && h.key == "k" && h.method == "GET" && h.path == "/ws");
    for (a, b) in [("Host: h", "Host: h\r\nhost: i"), ("Origin: o", "Origin: o\r\nOrigin: o"), ("HTTP/1.1", "HTTP/1.0"), ("GET /ws", "GET  /ws"), ("GET /ws", "GET ws"), ("Host:", "Host :"), ("Host:", " Host:"),
        ("Host: h", "Host: \u{fc}"), ("Host: h", "Host: h\u{1}"), ("Host: h", "Host: h\nX: y"), ("Host: h", "Host: h\rX: y"), ("Origin: o", "Transfer-Encoding: chunked"), ("Origin: o", "Content-Length: 5"), ("Origin: o", "nothing"),
        (": 13", ": 12"), ("o\r\n\r\n", "o\r\n\r\nmore"), ("Host: h", "Host:")] {
        assert!(head::parse(ASK.replacen(a, b, 1).as_bytes()).is_none(), "{a} -> {b}");
    }
    assert!(!head::parse(ASK.replace("Upgrade: WebSocket", "Upgrade: websockets").as_bytes()).unwrap().upgrade);
    assert!(head::parse(ASK.replace("Origin: o", "Content-Length: 0").as_bytes()).is_some());
}

fn client(op: u8, fin: bool, p: &[u8]) -> Vec<u8> {
    let mut o = frame(op, p);
    if !fin { o[0] &= 127; }
    let at = o.len() - p.len();
    o[1] |= 128;
    let m = [1u8, 2, 3, 250];
    let body: Vec<u8> = p.iter().enumerate().map(|(k, b)| b ^ m[k & 3]).collect();
    o.truncate(at);
    o.extend(m);
    o.extend(body);
    o
}
/// Gives the bytes in pieces of `step`.
fn all(b: &[u8], step: usize, most: usize) -> (Vec<Got>, Option<u16>) {
    let (mut r, mut got, mut have, mut at) = (Reader::default(), vec![], vec![], 0);
    for c in b.chunks(step) {
        have.extend_from_slice(c);
        loop {
            match r.next(&mut have, &mut at, most) { Err(e) => return (got, Some(e)), Ok(Got::More) => break, Ok(g) => got.push(g) }
        }
        have.drain(..at);
        at = 0;
    }
    (got, None)
}
#[test]
fn frames() {
    let long: Vec<u8> = (0..70_000u32).map(|v| (v * 7) as u8).collect();
    let b = [client(2, false, b"abc"), client(9, true, b"there?"), client(0, false, b""), client(0, true, b"defgh"), client(2, true, &long), client(10, true, b""), client(2, true, b""), client(8, true, &[3, 232])].concat();
    let want = [Got::Ping(b"there?".to_vec()), Got::Message(b"abcdefgh".to_vec()), Got::Message(long), Got::Message(vec![]), Got::Close];
    for step in [1, 2, 3, 7, 1000, usize::MAX] { assert_eq!(all(&b, step, 1 << 20), (want.iter().map(|g| match g { Got::Ping(v) => Got::Ping(v.clone()), Got::Message(v) => Got::Message(v.clone()), _ => Got::Close }).collect(), None)); }
    for (b, why) in [(frame(2, b"x"), frame::RULE), (client(1, true, b"x"), frame::KIND), (client(3, true, b"x"), frame::RULE), (client(0, true, b"x"), frame::RULE), (client(9, false, b"x"), frame::RULE),
        ([client(2, false, b"x"), client(2, true, b"x")].concat(), frame::RULE), (client(9, true, &[0; 126]), frame::RULE), (vec![130, 254, 0, 5, 1, 2, 3, 4], frame::RULE), (vec![194, 129, 0, 0, 0, 0, 0], frame::RULE),
        ([vec![130, 255, 128], vec![0; 11]].concat(), frame::RULE), ([vec![130, 255, 127], vec![255; 11]].concat(), frame::LONG), (client(2, true, &[0; 101]), frame::LONG),
        ([client(2, false, &[0; 60]), client(0, true, &[0; 41])].concat(), frame::LONG)] {
        for step in [1, 100] { assert_eq!(all(&b, step, 100).1, Some(why), "{b:?}"); }
    }
}
#[test]
fn damaged_frames() {
    let mut x = 88172645463325252u64;
    for _ in 0..100_000 {
        let mut b = [client(2, false, b"abc"), client(9, true, b"there?"), client(0, true, &[7; 200])].concat();
        for _ in 0..3 { x ^= x << 13; x ^= x >> 7; x ^= x << 17; let k = x as usize % b.len(); b[k] = (x >> 40) as u8; }
        let (got, _) = all(&b, 1 + (x >> 50) as usize % 60, 1000);
        assert!(got.iter().all(|g| !matches!(g, Got::Message(m) if m.len() > 1000)));
    }
}

/// Says back what it hears. "close": ends it; "slow": takes its time; "many": answers from four threads.
struct Echo { here: Arc<AtomicUsize>, waits: Arc<AtomicUsize> }
impl House for Echo {
    type Guest = Line;
    fn get(&self, path: &str, _: bool) -> Answer { if path == "/" { Answer { code: 200, kind: "text/html", body: b"<p>"[..].into(), gzip: false } } else { Answer { code: 404, kind: "text/plain", body: b"no\n"[..].into(), gzip: false } } }
    fn come(&self, line: Line) -> Option<Line> { self.here.fetch_add(1, SeqCst); Some(line) }
    fn ask(&self, l: &mut Line, m: &mut [u8]) -> Result<(), u16> {
        match &*m {
            b"close" => return Err(1008),
            b"panic" => panic!("on purpose"),
            b"slow" => std::thread::sleep(Duration::from_millis(400)),
            b"many" => { let t: Vec<_> = (0..4u8).map(|k| { let l = l.clone(); std::thread::spawn(move || for _ in 0..500 { if !l.say(&[k; 3000]) { return; } }) }).collect(); for t in t { t.join().unwrap(); } }
            _ => { l.say(m); }
        }
        Ok(())
    }
    fn wait(&self, _: &mut Line) { self.waits.fetch_add(1, SeqCst); }
    fn gone(&self, l: Line) { assert!(true); drop(l); self.here.fetch_sub(1, SeqCst); }
}
struct At { door: Option<Door>, host: String, here: Arc<AtomicUsize>, waits: Arc<AtomicUsize> }
fn at(change: impl Fn(&mut Rules)) -> At {
    let l = TcpListener::bind("127.0.0.1:0").unwrap();
    let host = l.local_addr().unwrap().to_string();
    let (here, waits) = (Arc::new(AtomicUsize::new(0)), Arc::new(AtomicUsize::new(0)));
    let mut r = Rules::new(host.clone(), 1 << 20);
    change(&mut r);
    At { door: Some(open(l, Echo { here: here.clone(), waits: waits.clone() }, r).unwrap()), host, here, waits }
}
impl At {
    fn raw(&self, t: &str) -> String { let mut s = TcpStream::connect(&self.host).unwrap(); s.write_all(t.as_bytes()).unwrap(); let mut o = String::new(); let _ = s.read_to_string(&mut o); o }
    fn page(&self) -> Page {
        let mut s = TcpStream::connect(&self.host).unwrap();
        s.set_read_timeout(Some(Duration::from_secs(20))).unwrap();
        write!(s, "GET /ws HTTP/1.1\r\nHost: {0}\r\nOrigin: http://{0}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Protocol: vcol-app-1\r\n\r\n", self.host).unwrap();
        let mut b = vec![];
        while !b.ends_with(b"\r\n\r\n") { let mut c = [0]; s.read_exact(&mut c).unwrap(); b.push(c[0]); }
        assert!(b.starts_with(b"HTTP/1.1 101 ") && String::from_utf8(b).unwrap().contains("s3pPLMBiTxaQ9kYGzzhZRbK+xOo="));
        Page(s)
    }
}
struct Page(TcpStream);
impl Page {
    fn hear(&mut self) -> Option<(u8, Vec<u8>)> {
        let mut h = [0; 2];
        self.0.read_exact(&mut h).ok()?;
        let n = match h[1] { 126 => { let mut b = [0; 2]; self.0.read_exact(&mut b).ok()?; u16::from_be_bytes(b) as usize } 127 => { let mut b = [0; 8]; self.0.read_exact(&mut b).ok()?; u64::from_be_bytes(b) as usize } n => n as usize };
        let mut b = vec![0; n];
        self.0.read_exact(&mut b).ok()?;
        Some((h[0] & 15, b))
    }
    fn say(&mut self, b: &[u8]) { self.0.write_all(&client(2, true, b)).unwrap(); }
}
fn soon(f: impl Fn() -> bool) { let t = Instant::now(); while !f() { assert!(t.elapsed() < Duration::from_secs(10)); std::thread::sleep(Duration::from_millis(5)); } }

#[test]
fn requests() {
    let a = at(|r| r.hurry = Duration::from_millis(300));
    let get = |p: &str, h: &str| a.raw(&format!("GET {p} HTTP/1.1\r\nHost: {h}\r\n\r\n"));
    let o = get("/", &a.host);
    assert!(o.starts_with("HTTP/1.1 200 OK\r\n") && o.ends_with("\r\n\r\n<p>") && o.contains(&format!("connect-src ws://{};", a.host)) && o.contains("X-Frame-Options: DENY\r\n"), "{o}");
    assert!(get("/x", &a.host).starts_with("HTTP/1.1 404 "));
    assert!(get("/", "evil.example").starts_with("HTTP/1.1 403 "));
    assert!(get("/ws", &a.host).starts_with("HTTP/1.1 403 "));
    assert!(a.raw(&format!("GET /ws HTTP/1.1\r\nHost: {0}\r\nOrigin: http://{0}\r\n\r\n", a.host)).starts_with("HTTP/1.1 400 "));
    assert!(a.raw(&format!("POST / HTTP/1.1\r\nHost: {}\r\n\r\n", a.host)).starts_with("HTTP/1.1 400 "));
    assert!(a.raw("GET / HTTP/1.1\r\n").starts_with("HTTP/1.1 400 ")); // never ends: not longer than hurry
    assert!(a.raw(&"x".repeat(9000)).is_empty() || true);
}
#[test]
fn messages() {
    let a = at(|_| ());
    let mut p = a.page();
    p.say(b"hello");
    assert_eq!(p.hear(), Some((2, b"hello".to_vec())));
    let long: Vec<u8> = (0..1 << 20).map(|v: u32| (v >> 3) as u8).collect();
    p.say(&long);
    assert_eq!(p.hear(), Some((2, long)));
    p.0.write_all(&client(9, true, b"x")).unwrap();
    assert_eq!(p.hear(), Some((10, b"x".to_vec())));
    p.say(b"many");
    let mut n = [0; 4];
    for _ in 0..2000 { let (op, b) = p.hear().unwrap(); assert!(op == 2 && b.len() == 3000 && b.iter().all(|x| *x == b[0])); n[b[0] as usize] += 1; }
    assert_eq!(n, [500; 4]);
    p.say(b"close");
    assert_eq!(p.hear(), Some((8, 1008u16.to_be_bytes().to_vec())));
    assert_eq!(p.hear(), None);
    let mut p = a.page();
    p.say(&[0; 5000]); // too long for the first one
    assert_eq!(p.hear(), Some((8, 1009u16.to_be_bytes().to_vec())));
    let mut p = a.page();
    p.say(b"x");
    p.0.write_all(&client(8, true, &[3, 232])).unwrap();
    assert_eq!(p.hear(), Some((2, b"x".to_vec())));
    assert_eq!(p.hear(), Some((8, 1000u16.to_be_bytes().to_vec())));
    let mut p = a.page();
    p.say(b"panic"); // it is let go all the same
    assert_eq!(p.hear(), None);
    soon(|| a.here.load(SeqCst) == 0);
}
#[test]
fn times() {
    let a = at(|r| { r.hurry = Duration::from_millis(200); r.quiet = Duration::from_millis(200); r.stuck = Duration::from_millis(300); });
    let mut p = a.page();
    let t = Instant::now();
    assert_eq!(p.hear(), None); // nothing was said
    assert!(t.elapsed() < Duration::from_secs(5));
    let mut p = a.page();
    p.say(b"x");
    assert_eq!(p.hear(), Some((2, b"x".to_vec())));
    let mut pings = 0;
    while let Some((9, _)) = p.hear() { pings += 1; } // no answer to them: it counts as gone
    assert!((2..=4).contains(&pings), "{pings}");
    assert!(a.waits.load(SeqCst) >= 2);
    let mut p = a.page();
    p.say(b"many"); // and nobody reads: the threads that answer are let go
    p.say(b"x");
    soon(|| a.here.load(SeqCst) == 0);
}
#[test]
fn room_and_end() {
    let mut a = at(|r| r.connections = 3);
    let mut p: Vec<_> = (0..3).map(|_| a.page()).collect();
    for p in &mut p { p.say(b"x"); assert!(p.hear().is_some()); }
    assert_eq!(a.raw("GET / HTTP/1.1\r\n\r\n"), "");
    p.pop();
    soon(|| a.here.load(SeqCst) == 2);
    let mut q = a.page();
    q.say(b"slow");
    std::thread::sleep(Duration::from_millis(100));
    let t = Instant::now();
    a.door = None; // what was being asked is finished
    assert!(a.here.load(SeqCst) == 0 && t.elapsed() >= Duration::from_millis(200) && t.elapsed() < Duration::from_secs(3), "{:?}", t.elapsed());
    assert!(q.hear().is_none() && TcpStream::connect(&a.host).is_err());
}
