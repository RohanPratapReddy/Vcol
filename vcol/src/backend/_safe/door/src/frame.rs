//! Frames of RFC 6455, the side of the server. No sockets here: bytes go in, messages come out.

pub const OK: u16 = 1000;
pub const RULE: u16 = 1002;
pub const KIND: u16 = 1003;
pub const LONG: u16 = 1009;

#[derive(Debug, PartialEq, Eq)]
pub enum Got {
    /// Nothing whole is there yet.
    More,
    Message(Vec<u8>),
    Ping(Vec<u8>),
    /// The page ends it.
    Close,
}
#[derive(Clone, Copy)]
struct Frame { fin: bool, op: u8, len: u64, mask: [u8; 4] }

/// The head of a frame, and how many bytes it has. Ok(None): not all of it is there.
fn head(b: &[u8]) -> Result<Option<(Frame, usize)>, u16> {
    let [a, z, rest @ ..] = b else { return Ok(None) };
    let (fin, op, small) = (a & 128 != 0, a & 15, z & 127);
    if a & 0x70 != 0 || z & 128 == 0 || !matches!(op, 0..=2 | 8..=10) || (op >= 8 && (!fin || small > 125)) { return Err(RULE); }
    let more = match small { 126 => 2, 127 => 8, _ => 0 };
    if rest.len() < more + 4 { return Ok(None); }
    let mut len = u64::from(small);
    if more > 0 {
        len = rest[..more].iter().fold(0, |v, &b| v << 8 | u64::from(b));
        // more bytes than it needs, or a negative one
        if len < if more == 2 { 126 } else { 65536 } || len >> 63 != 0 { return Err(RULE); }
    }
    let mask = [rest[more], rest[more + 1], rest[more + 2], rest[more + 3]];
    Ok(Some((Frame { fin, op, len, mask }, 6 + more)))
}
fn unmask(p: &mut [u8], mask: [u8; 4], turn: usize) {
    let m = [mask[turn & 3], mask[turn + 1 & 3], mask[turn + 2 & 3], mask[turn + 3 & 3]];
    for c in p.chunks_mut(4) { for (b, m) in c.iter_mut().zip(m) { *b ^= m; } }
}

/// Puts messages together.
#[derive(Default)]
pub struct Reader {
    at: Option<(Frame, u64)>, // the frame that is being read, and how much of it was there
    inside: bool,
    message: Vec<u8>,
}
impl Drop for Reader {
    fn drop(&mut self) { zeroize::Zeroize::zeroize(&mut self.message); }
}
impl Reader {
    /// Takes from the front of `b`; how many bytes it took is added to `took`. An error is what the connection is closed with. A message has at most `most` bytes.
    pub fn next(&mut self, b: &mut [u8], took: &mut usize, most: usize) -> Result<Got, u16> {
        loop {
            let b = &mut b[*took..];
            if let Some((f, was)) = self.at {
                let n = b.len().min(usize::try_from(f.len - was).unwrap_or(usize::MAX));
                let p = &mut b[..n];
                unmask(p, f.mask, (was & 3) as usize);
                self.message.extend_from_slice(p);
                *took += n;
                if was + (n as u64) < f.len { self.at = Some((f, was + n as u64)); return Ok(Got::More); }
                self.at = None;
                if f.fin { self.inside = false; return Ok(Got::Message(std::mem::take(&mut self.message))); }
                continue;
            }
            let Some((f, h)) = head(b)? else { return Ok(Got::More) };
            if f.op < 8 {
                if f.op == 1 { return Err(KIND); }
                if (f.op == 0) != self.inside { return Err(RULE); }
                if f.len > most as u64 || self.message.len() + f.len as usize > most { return Err(LONG); }
                *took += h;
                self.inside = true;
                self.at = Some((f, 0));
                continue;
            }
            let n = f.len as usize; // 125 at most
            if b.len() < h + n { return Ok(Got::More); }
            let mut p = b[h..h + n].to_vec();
            unmask(&mut p, f.mask, 0);
            *took += h + n;
            match f.op { 8 => return Ok(Got::Close), 9 => return Ok(Got::Ping(p)), _ => continue }
        }
    }
}
/// A whole frame of the server. op: 2 a message, 8 the end, 9 ping, 10 pong.
pub fn frame(op: u8, p: &[u8]) -> Vec<u8> {
    let mut o = Vec::with_capacity(p.len() + 10);
    o.push(128 | op);
    match p.len() {
        n @ 0..=125 => o.push(n as u8),
        n @ 126..=65535 => { o.push(126); o.extend_from_slice(&(n as u16).to_be_bytes()); }
        n => { o.push(127); o.extend_from_slice(&(n as u64).to_be_bytes()); }
    }
    o.extend_from_slice(p);
    o
}
