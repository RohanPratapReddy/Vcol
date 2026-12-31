//! The head of a request. What could be read in two ways is no request.

pub const HEAD_MOST: usize = 8192;

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Head {
    pub method: String,
    pub path: String,
    pub host: String,
    pub origin: Option<String>,
    pub key: String,
    pub protocol: String,
    /// It asks for a WebSocket of version 13.
    pub upgrade: bool,
}
/// Is `word` one of the words between the commas?
pub fn has(v: &str, word: &str) -> bool { v.split(',').any(|w| w.trim_matches([' ', '\t']).eq_ignore_ascii_case(word)) }

/// Where the head ends, if all of it is there.
pub fn end(b: &[u8]) -> Option<usize> { b.windows(4).position(|w| w == b"\r\n\r\n").map(|k| k + 4) }

/// `b`: the head with the empty line at its end, and nothing behind it: a page that asks has to wait for the answer.
pub fn parse(b: &[u8]) -> Option<Head> {
    if b.len() > HEAD_MOST || end(b) != Some(b.len()) || b.iter().any(|&c| !(32..127).contains(&c) && !matches!(c, b'\t' | b'\r' | b'\n')) { return None; }
    let text = std::str::from_utf8(b).ok()?.strip_suffix("\r\n\r\n")?;
    let mut lines = text.split("\r\n");
    let mut first = lines.next()?.split(' ');
    let (method, path, version) = (first.next()?, first.next()?, first.next()?);
    if first.next().is_some() || version != "HTTP/1.1" || method.is_empty() || method.len() > 7 || !path.starts_with('/') || path.len() > 4095 || path.contains(['\t', '\r', '\n']) { return None; }
    let mut h = Head { method: method.into(), path: path.into(), ..Head::default() };
    let (mut up, mut con, mut version) = (false, false, false);
    // twice is an error: two readers could take different ones
    let put = |to: &mut String, v: &str, most: usize| if to.is_empty() && !v.is_empty() && v.len() < most { *to = v.into(); Some(()) } else { None };
    for line in lines {
        if line.contains(['\r', '\n']) { return None; }
        let (name, v) = line.split_once(':')?;
        if name.is_empty() || name.contains([' ', '\t']) { return None; }
        let v = v.trim_matches([' ', '\t']);
        match name.to_ascii_lowercase().as_str() {
            "host" => put(&mut h.host, v, 128)?,
            "origin" => { let mut o = h.origin.take().unwrap_or_default(); put(&mut o, v, 256)?; h.origin = Some(o); }
            "sec-websocket-key" => put(&mut h.key, v, 32)?,
            "sec-websocket-protocol" => put(&mut h.protocol, v, 64)?,
            "sec-websocket-version" => { if version || v != "13" { return None; } version = true; }
            "upgrade" => up |= has(v, "websocket"),
            "connection" => con |= has(v, "upgrade"),
            "transfer-encoding" => return None, // no request here has a body
            "content-length" if v != "0" => return None,
            _ => (),
        }
    }
    h.upgrade = up && con && version;
    Some(h)
}
