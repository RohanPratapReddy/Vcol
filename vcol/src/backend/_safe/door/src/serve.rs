//! The connections. What is behind the door is a `House`; `ffi` makes one of the functions of C.
use crate::frame::{self, frame, Got, Reader};
use crate::head::{self, Head, HEAD_MOST};
use crate::sha1::accept;
use std::borrow::Cow;
use std::net::TcpListener;
use std::sync::{Arc, Mutex};
use std::time::Duration;
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::tcp::{OwnedReadHalf, OwnedWriteHalf};
use tokio::net::TcpStream;
use tokio::runtime::{Builder, Handle};
use tokio::sync::{mpsc, oneshot, OwnedSemaphorePermit, Semaphore};
use tokio::task::AbortHandle;
use tokio::time::{sleep, timeout, timeout_at, Instant};
use zeroize::Zeroizing;

/// What a browser gets: 200, 400, 403 or 404, the type, and the page.
pub struct Answer { pub code: u16, pub kind: &'static str, pub body: Cow<'static, [u8]>, pub gzip: bool }

/// Everything that is not about sockets. All of it may take its time and is never called on the thread that waits for the connections.
pub trait House: Send + Sync + 'static {
    type Guest: Send;
    /// Every path but /ws. `origin`: the request said where it comes from.
    fn get(&self, path: &str, origin: bool) -> Answer;
    /// A page has opened its WebSocket. None: no room.
    fn come(&self, line: Line) -> Option<Self::Guest>;
    /// One message. Err: the connection ends with this number. The first good one is what makes a guest known.
    fn ask(&self, guest: &mut Self::Guest, message: &mut [u8]) -> Result<(), u16>;
    /// Nothing was asked for a while.
    fn wait(&self, guest: &mut Self::Guest);
    /// It has ended. No answer reaches anybody any more.
    fn gone(&self, guest: Self::Guest);
}
#[derive(Clone)]
pub struct Rules {
    /// 127.0.0.1:PORT: what Host has to say, and Origin with http:// before it.
    pub host: String,
    pub protocol: &'static str,
    pub connections: u32,
    /// Bytes of a message, and of the first one.
    pub most: usize,
    pub first: usize,
    /// For the head of a request, and for the first message.
    pub hurry: Duration,
    /// So long nothing is asked: the other side is looked for; after three times that it counts as gone.
    pub quiet: Duration,
    /// So long a write may stand still.
    pub stuck: Duration,
}
impl Rules {
    pub fn new(host: String, most: usize) -> Self {
        Rules { host, protocol: "vcol-app-1", connections: 32, most, first: 4096, hurry: Duration::from_secs(10), quiet: Duration::from_secs(30), stuck: Duration::from_secs(10) }
    }
}

struct Out { bytes: Vec<u8>, last: bool, done: Option<oneshot::Sender<()>> }
/// The way of answers to one page. Good for every thread but that of the door.
#[derive(Clone)]
pub struct Line(mpsc::Sender<Out>);
impl Line {
    /// Comes back when the bytes have gone out. false: the page is not there any more.
    pub fn say(&self, p: &[u8]) -> bool {
        let (done, heard) = oneshot::channel();
        self.0.blocking_send(Out { bytes: frame(2, p), last: false, done: Some(done) }).is_ok() && heard.blocking_recv().is_ok()
    }
    fn close(&self, why: u16) { let _ = self.0.blocking_send(ending(why)); }
}
fn ending(why: u16) -> Out { Out { bytes: frame(8, &why.to_be_bytes()), last: true, done: None } }

/// `stuck` is for every step: a long answer to a slow page may take longer.
async fn write<W: AsyncWriteExt + Unpin>(w: &mut W, mut p: &[u8], stuck: Duration) -> bool {
    while !p.is_empty() {
        match timeout(stuck, w.write(p)).await { Ok(Ok(n)) if n > 0 => p = &p[n..], _ => return false }
    }
    true
}

/// What the thread of a page is told.
enum Told { Message(Zeroizing<Vec<u8>>, Option<oneshot::Sender<()>>), Quiet }

struct Shared<H> { house: Arc<H>, rules: Rules, tasks: Mutex<Tasks> }
#[derive(Default)]
struct Tasks { closing: bool, all: Vec<AbortHandle> }
impl<H> Shared<H> {
    /// Runs until the door is closed.
    fn run(&self, on: &Handle, f: impl std::future::Future<Output = ()> + Send + 'static) -> Option<AbortHandle> {
        let mut t = self.tasks.lock().unwrap_or_else(|e| e.into_inner());
        if t.closing { return None; }
        t.all.retain(|h| !h.is_finished());
        let h = on.spawn(f).abort_handle();
        t.all.push(h.clone());
        Some(h)
    }
}

/// The open door. Dropping it closes it: what has begun is finished first.
pub struct Door { stop: Option<Box<dyn FnOnce() + Send>> }
impl Drop for Door {
    fn drop(&mut self) { if let Some(f) = self.stop.take() { f(); } }
}
/// `l` listens already.
pub fn open<H: House>(l: TcpListener, house: H, rules: Rules) -> std::io::Result<Door> {
    l.set_nonblocking(true)?;
    let rt = Builder::new_current_thread().enable_io().enable_time().max_blocking_threads(4).build()?;
    let room = Arc::new(Semaphore::new(rules.connections as usize));
    let s = Arc::new(Shared { house: Arc::new(house), rules, tasks: Mutex::default() });
    let l = { let _in = rt.enter(); tokio::net::TcpListener::from_std(l)? };
    let on = rt.handle().clone();
    let (s2, room2, on2) = (s.clone(), room.clone(), on.clone());
    s.run(&on, async move {
        loop {
            let Ok((c, _)) = l.accept().await else { sleep(Duration::from_millis(50)).await; continue };
            // no room: it is closed at once
            if let Ok(permit) = room2.clone().try_acquire_owned() { s2.run(&on2, talk(s2.clone(), c, permit, on2.clone())); }
        }
    });
    let (end, ended) = oneshot::channel::<()>();
    let t = std::thread::Builder::new().name("vcol door".into()).spawn(move || { let _ = rt.block_on(ended); })?;
    let connections = s.rules.connections;
    Ok(Door { stop: Some(Box::new(move || {
        let all = { let mut t = s.tasks.lock().unwrap_or_else(|e| e.into_inner()); t.closing = true; std::mem::take(&mut t.all) };
        for h in all { h.abort(); }
        // the threads of pages give their place back at their very end. The door's own thread still runs the tasks meanwhile
        let _ = on.block_on(room.acquire_many(connections));
        let _ = end.send(());
        let _ = t.join();
    })) })
}

async fn hear_head(c: &mut TcpStream) -> Option<Head> {
    let (mut b, mut n) = (Zeroizing::new(vec![0; HEAD_MOST]), 0);
    while n < b.len() {
        let k = c.read(&mut b[n..]).await.ok().filter(|&k| k > 0)?;
        let was = n.saturating_sub(3);
        n += k;
        if head::end(&b[was..n]).is_some() { return head::parse(&b[..n]); }
    }
    None
}
async fn http(c: &mut TcpStream, r: &Rules, code: u16, kind: &str, body: &[u8], gzip: bool) {
    let word = match code { 200 => "OK", 403 => "Forbidden", 404 => "Not Found", _ => "Bad Request" };
    let h = format!("HTTP/1.1 {code} {word}\r\nContent-Type: {kind}\r\n{}Content-Length: {}\r\nConnection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\n\
        Referrer-Policy: no-referrer\r\nCross-Origin-Resource-Policy: same-origin\r\nCross-Origin-Opener-Policy: same-origin\r\n\
        Content-Security-Policy: default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self' blob:; media-src blob:; font-src 'self'; connect-src ws://{}; base-uri 'none'; form-action 'none'; frame-ancestors 'none'\r\n\r\n", if gzip { "Content-Encoding: gzip\r\n" } else { "" }, body.len(), r.host);
    if write(c, h.as_bytes(), r.stuck).await && write(c, body, r.stuck).await { let _ = c.shutdown().await; }
}
const PLAIN: &str = "text/plain; charset=utf-8";

async fn talk<H: House>(s: Arc<Shared<H>>, mut c: TcpStream, permit: OwnedSemaphorePermit, on: Handle) {
    let r = &s.rules;
    let _ = c.set_nodelay(true);
    // sockets that the system hands out by accept do not have it of their own there; Linux is told at every write, by the standard library
    #[cfg(target_vendor = "apple")]
    if socket2::SockRef::from(&c).set_nosigpipe(true).is_err() { return; }
    let no = |code, why| (code, why);
    let refusal = 'no: {
        let Some(h) = timeout(r.hurry, hear_head(&mut c)).await.ok().flatten() else { break 'no no(400, "no request\n") };
        if h.host != r.host { break 'no no(403, "not under this name\n"); }
        if h.method != "GET" { break 'no no(400, "only GET\n"); }
        if h.path != "/ws" {
            let (house, path, origin) = (s.house.clone(), Zeroizing::new(h.path), h.origin.is_some()); // the path may hold the code of a provider
            match tokio::task::spawn_blocking(move || house.get(&path, origin)).await {
                Ok(a) => http(&mut c, r, a.code, a.kind, &a.body, a.gzip).await,
                Err(_) => (),
            }
            return;
        }
        // other pages in the same browser can reach this port, but they cannot say that they come from here
        if h.origin.as_deref().and_then(|o| o.strip_prefix("http://")) != Some(r.host.as_str()) { break 'no no(403, "not from this page\n"); }
        if !h.upgrade || h.key.len() != 24 || !head::has(&h.protocol, r.protocol) { break 'no no(400, "no WebSocket\n"); }
        let yes = format!("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {}\r\nSec-WebSocket-Protocol: {}\r\n\r\n", accept(&h.key), r.protocol);
        if write(&mut c, yes.as_bytes(), r.stuck).await { begin(s.clone(), c, permit, &on); }
        return;
    };
    http(&mut c, r, refusal.0, PLAIN, refusal.1.as_bytes(), false).await;
}

/// Two tasks, one that reads and one that writes, and a thread for what is behind the door.
fn begin<H: House>(s: Arc<Shared<H>>, c: TcpStream, permit: OwnedSemaphorePermit, on: &Handle) {
    let (read, write) = c.into_split();
    let (say, says) = mpsc::channel(4);
    let (tell, mut told) = mpsc::channel(1);
    let line = Line(say.clone());
    let s1 = s.clone();
    let t = std::thread::Builder::new().name("vcol page".into()).stack_size(8 << 20).spawn(move || {
        // given back last of all, also when something in between fails
        let _permit = permit;
        let Some(guest) = s1.house.come(line.clone()) else { return line.close(1013) };
        let mut g = Guest { house: &*s1.house, guest: Some(guest) };
        while let Some(t) = told.blocking_recv() {
            let Some(guest) = g.guest.as_mut() else { break };
            match t {
                Told::Quiet => g.house.wait(guest),
                Told::Message(mut m, good) => match g.house.ask(guest, &mut m) {
                    Ok(()) => if let Some(good) = good { let _ = good.send(()); },
                    Err(why) => { line.close(why); break; }
                },
            }
        }
    });
    if t.is_err() { return; }
    let rules = s.rules.clone();
    let Some(reading) = s.run(on, async move { hear(read, say, tell, rules).await }) else { return };
    let stuck = s.rules.stuck;
    s.run(on, async move { speak(write, says, stuck).await; reading.abort(); });
}
struct Guest<'a, H: House> { house: &'a H, guest: Option<H::Guest> }
impl<H: House> Drop for Guest<'_, H> {
    fn drop(&mut self) { if let Some(g) = self.guest.take() { self.house.gone(g); } }
}

async fn speak(mut w: OwnedWriteHalf, mut says: mpsc::Receiver<Out>, stuck: Duration) {
    while let Some(o) = says.recv().await {
        if !write(&mut w, &o.bytes, stuck).await { return; }
        if let Some(d) = o.done { let _ = d.send(()); }
        if !o.last { continue; }
        // nothing may follow. The page answers with its own end and closes; a moment is enough for that
        says.close();
        while says.try_recv().is_ok() {}
        let _ = w.shutdown().await;
        sleep(Duration::from_secs(1)).await;
        return;
    }
}
async fn hear(mut c: OwnedReadHalf, say: mpsc::Sender<Out>, tell: mpsc::Sender<Told>, r: Rules) {
    let (mut b, mut at, mut n) = (Zeroizing::new(vec![0; 64 << 10]), 0, 0);
    let (mut reader, mut known, mut heard) = (Reader::default(), false, Instant::now());
    let first = heard + r.hurry;
    let why = loop {
        match reader.next(&mut b[..n], &mut at, if known { r.most } else { r.first }) {
            Err(why) => break why,
            Ok(Got::Close) => break frame::OK,
            Ok(Got::Ping(p)) => { if say.send(Out { bytes: frame(10, &p), last: false, done: None }).await.is_err() { return; } continue; }
            Ok(Got::Message(m)) => {
                let m = Zeroizing::new(m);
                if known { if tell.send(Told::Message(m, None)).await.is_err() { return drain(c).await; } continue; }
                // before the first one is found good, nothing longer is read
                let (good, is) = oneshot::channel();
                if tell.send(Told::Message(m, Some(good))).await.is_err() || is.await.is_err() { return drain(c).await; }
                known = true;
                continue;
            }
            Ok(Got::More) => (),
        }
        if at > 0 { b.copy_within(at..n, 0); n -= at; at = 0; }
        let until = if known { Instant::now() + r.quiet } else { first };
        match timeout_at(until, c.read(&mut b[n..])).await {
            Ok(Ok(k)) if k > 0 => { n += k; heard = Instant::now(); }
            Ok(_) => return,
            Err(_) if !known || heard.elapsed() > 3 * r.quiet => return,
            Err(_) => {
                // a browser answers a ping by itself
                if say.send(Out { bytes: frame(9, &[]), last: false, done: None }).await.is_err() { return; }
                let _ = tell.try_send(Told::Quiet);
            }
        }
    };
    let _ = say.send(ending(why)).await;
    drop(tell);
    drain(c).await;
}
/// What still comes is thrown away: a socket that is closed with unread bytes in it takes its last answer along.
async fn drain(mut c: OwnedReadHalf) {
    let mut b = [0; 4096];
    let _ = timeout(Duration::from_secs(1), async { while matches!(c.read(&mut b).await, Ok(k) if k > 0) {} }).await;
}
