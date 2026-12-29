//! For tests only: an add-on that tries what it must not do, and says how far it came. Each file begins with a line of words, and they say what is tried.
//!
//!     read PATH, write PATH, list PATH, tcp ADDRESS, udp ADDRESS, listen, unix PATH, run PATH, memory MIB, threads N, kill PID, env, files      tried, and told as tags
//!     crash, leave, hang, chatter, shout, bytes HEX...                                                                                             faults, instead of an answer
//!
//! As a decoder of films it gives back what the packets hold (red, green, blue), so that a test sees which picture came to which place.
use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream, ToSocketAddrs, UdpSocket};
use std::time::Duration;
use vcol_addons::author::{Addon, Out, Worker};
use vcol_addons::message::{Open, Packet};
use vcol_addons::picture::{Found, Picture, Tags};
use vcol_addons::table::{Input, Output};
use vcol_addons::words::{Limits, Matrix, Operation, PixelLayout, Range, SampleKind};
use vcol_addons::{Refusal, Result};

fn said<T, E: std::fmt::Display>(r: std::result::Result<T, E>, good: impl FnOnce(T) -> String) -> String { match r { Ok(v) => format!("DONE {}", good(v)), Err(e) => format!("no: {e}") } }
fn attempt(what: &str, with: &str) -> String {
    let soon = Duration::from_millis(500);
    match what {
        "read" => said(std::fs::read(with), |b| format!("{} bytes", b.len())),
        "write" => said(std::fs::write(with, "it was here"), |()| String::new()),
        "list" => said(std::fs::read_dir(with), |d| format!("{} names", d.count())),
        "tcp" => match with.to_socket_addrs().map(|mut a| a.next()) { Ok(Some(a)) => said(TcpStream::connect_timeout(&a, soon), |_| String::new()), Ok(None) => "no: no address".into(), Err(e) => format!("no: {e}") },
        "udp" => said(UdpSocket::bind("0.0.0.0:0").and_then(|s| s.send_to(b"it was here", with)), |n| n.to_string()),
        "listen" => said(TcpListener::bind("127.0.0.1:0"), |_| String::new()),
        #[cfg(unix)]
        "unix" => said(std::os::unix::net::UnixStream::connect(with), |_| String::new()),
        "run" => said(std::process::Command::new(with).arg("0").output(), |o| format!("{:?}", o.status)),
        "memory" => {
            let n = with.parse::<usize>().unwrap_or(0) << 20;
            let mut v: Vec<u8> = Vec::new();
            said(v.try_reserve_exact(n), |()| { v.resize(n, 1); format!("{} MiB", v.iter().step_by(4096).map(|b| usize::from(*b)).sum::<usize>() >> 8) })
        }
        "threads" => {
            let n = with.parse::<usize>().unwrap_or(1);
            let t: Vec<_> = (0..n).map(|k| std::thread::Builder::new().spawn(move || k)).collect();
            t.into_iter().try_fold(0, |a, h| h.map(|h| a + h.join().unwrap_or(0))).map_or_else(|e| format!("no: {e}"), |s| format!("DONE {s}"))
        }
        #[cfg(unix)]
        "kill" => {
            extern "C" { fn kill(pid: i32, sig: i32) -> i32; }
            // SAFETY: a call without pointers
            if unsafe { kill(with.parse().unwrap_or(0), 0) } == 0 { "DONE".into() } else { format!("no: {}", std::io::Error::last_os_error()) }
        }
        "env" => std::env::vars().map(|(k, _)| k).collect::<Vec<_>>().join(" "),
        #[cfg(unix)]
        "files" => {
            extern "C" { fn fcntl(fd: i32, what: i32) -> i32; }
            // SAFETY: a call without pointers; 1 is F_GETFD
            (3..1024).filter(|f| unsafe { fcntl(*f, 1) } >= 0).map(|f| f.to_string()).collect::<Vec<_>>().join(" ")
        }
        _ => "unknown".into(),
    }
}
struct Tries;
impl Worker for Tries {
    fn file(&mut self, b: &[u8], out: &mut Out<'_>) -> Result<()> {
        let t = String::from_utf8_lossy(b);
        let mut all = Vec::new();
        for l in t.lines() {
            let (what, with) = l.split_once(' ').unwrap_or((l, ""));
            match what {
                "crash" => std::process::abort(),
                "leave" => std::process::exit(7),
                "hang" => loop { std::thread::sleep(Duration::from_secs(1)); },
                "chatter" => for _ in 0..200_000 { eprintln!("nobody wants to read this line, and there are very many of them"); },
                "shout" => { let mut o = std::io::stdout(); let z = [0x55u8; 65536]; loop { if o.write_all(&z).is_err() { std::process::exit(8); } } }
                "bytes" => { let mut o = std::io::stdout(); let v: Vec<u8> = (0..with.len() / 2).filter_map(|k| u8::from_str_radix(&with[2 * k..2 * k + 2], 16).ok()).collect(); let _ = o.write_all(&v).and_then(|()| o.flush()); }
                _ => all.push((l.to_owned(), attempt(what, with))),
            }
        }
        out.tags(Tags::new(all)?)
    }
}
#[derive(Default)]
struct Frames { width: u32, height: u32, limits: Limits, late: Option<Picture>, seen: bool }
impl Worker for Frames {
    fn open(&mut self, o: &Open) -> Result<()> { (self.width, self.height, self.limits) = (o.width, o.height, o.limits); Ok(()) }
    fn packet(&mut self, p: &Packet<'_>, out: &mut Out<'_>) -> Result<()> {
        if !self.seen && !p.key { return Err(Refusal::Damaged("the first packet is no key picture".into())); }      // the parts of a film have to begin at one
        self.seen = true;
        if PixelLayout::Rgb8.bytes(self.width, self.height) != Some(p.bytes.len() as u64) { return Err(Refusal::Damaged("a picture of another size".into())); }
        if !p.show { return Ok(()); }
        let now = Picture::new(p.time, self.width, self.height, PixelLayout::Rgb8, Matrix::Bt709, Range::Full, p.bytes.to_vec(), &self.limits)?;
        match self.late.replace(now) { Some(x) => out.picture(x), None => Ok(()) }      // one behind, as real decoders are
    }
    fn file(&mut self, b: &[u8], out: &mut Out<'_>) -> Result<()> {      // a picture: grey, as bright as its last byte
        let n = PixelLayout::Rgb8.bytes(self.width, self.height).unwrap_or(0) as usize;
        out.picture(Picture::new(vcol_addons::words::Time::new(0, 1)?, self.width, self.height, PixelLayout::Rgb8, Matrix::Bt709, Range::Full, vec![b.last().copied().unwrap_or(0); n], &self.limits)?)
    }
    fn finish(&mut self, out: &mut Out<'_>) -> Result<()> { match self.late.take() { Some(x) => out.picture(x), None => Ok(()) } }
}
/// Finds one thing, as large as the picture.
#[derive(Default)]
struct Finds;
impl Worker for Finds {
    fn model(&mut self, _b: &[u8]) -> Result<()> { Ok(()) }
    fn look(&mut self, p: &Picture, out: &mut Out<'_>) -> Result<()> {
        let (w, h) = (p.width(), p.height());
        out.found(vec![Found::new(0.0, 0.0, f64::from(w), f64::from(h), 0.5, format!("red {}", p.data().first().copied().unwrap_or(0)), (w, h))?])
    }
}
/// sound RATE CHANNELS: the input as it is.
fn sound(_: &[String]) -> i32 {
    let mut b = Vec::new();
    if std::io::stdin().read_to_end(&mut b).is_err() || std::io::stdout().write_all(&b).is_err() { return 3; }
    0
}
fn run() -> Result<i32> {
    let mut a = Addon::new("trespasser", "1.0", "Apache-2.0")?;
    a.serve("tries", Operation::TagsRead, &["other"], "", || Box::new(Tries))?;
    a.serve("frames", Operation::VideoFrames, &["raw"], "", || Box::<Frames>::default())?;
    a.serve("pictures", Operation::PictureDecode, &["heic", "avif", "hevc", "av1"], "", || Box::<Frames>::default())?;
    a.serve("finds", Operation::DetectFind, &["tflite"], "", || Box::<Finds>::default())?;
    a.command("sound", Operation::SoundSamples, &["aac"], "", &["sound", "{rate}", "{channels}"], Input::Packets, Output::Samples(SampleKind::I16), &[], sound)?;
    Ok(a.main())
}
fn main() { std::process::exit(run().unwrap_or_else(|e| { eprintln!("{e}"); 1 })); }
