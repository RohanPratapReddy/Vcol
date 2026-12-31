//! SHA-1 and base64, only for the answer to the browser (RFC 6455, 4.2.2), which proves nothing but that a WebSocket is spoken here.

fn sha1(p: &[u8]) -> [u8; 20] {
    let mut m = p.to_vec();
    m.push(0x80);
    while m.len() % 64 != 56 { m.push(0); }
    m.extend_from_slice(&(p.len() as u64 * 8).to_be_bytes());
    let mut h = [0x67452301u32, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0];
    for b in m.chunks_exact(64) {
        let mut w = [0u32; 80];
        for (w, b) in w.iter_mut().zip(b.chunks_exact(4)) { *w = u32::from_be_bytes([b[0], b[1], b[2], b[3]]); }
        for k in 16..80 { w[k] = (w[k - 3] ^ w[k - 8] ^ w[k - 14] ^ w[k - 16]).rotate_left(1); }
        let [mut a, mut b, mut c, mut d, mut e] = h;
        for (k, w) in w.iter().enumerate() {
            let (f, add) = match k { 0..=19 => (b & c | !b & d, 0x5A827999), 20..=39 => (b ^ c ^ d, 0x6ED9EBA1), 40..=59 => (b & c | b & d | c & d, 0x8F1BBCDC), _ => (b ^ c ^ d, 0xCA62C1D6u32) };
            let t = a.rotate_left(5).wrapping_add(f).wrapping_add(e).wrapping_add(*w).wrapping_add(add);
            (e, d, c, b, a) = (d, c, b.rotate_left(30), a, t);
        }
        for (h, v) in h.iter_mut().zip([a, b, c, d, e]) { *h = h.wrapping_add(v); }
    }
    let mut out = [0; 20];
    for (o, h) in out.chunks_exact_mut(4).zip(h) { o.copy_from_slice(&h.to_be_bytes()); }
    out
}
/// What Sec-WebSocket-Accept has to say to this Sec-WebSocket-Key.
pub fn accept(key: &str) -> String {
    const T: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut h = sha1(format!("{key}258EAFA5-E914-47DA-95CA-C5AB0DC85B11").as_bytes()).to_vec();
    h.push(0);
    let mut out = String::with_capacity(28);
    for b in h.chunks_exact(3) {
        let v = u32::from(b[0]) << 16 | u32::from(b[1]) << 8 | u32::from(b[2]);
        for k in [18, 12, 6, 0] { out.push(char::from(T[(v >> k & 63) as usize])); }
    }
    out.pop();
    out.push('=');
    out
}
