//! What an add-on may answer. Each type can only be made through `new`, which refuses whatever does not fit together.
#![forbid(unsafe_code)]
use crate::words::{hidden, printable, Limits, Matrix, PixelLayout, Range, SampleKind, Time};
use crate::{Refusal, Result};
use std::fmt::Write;

fn broken<T>(t: impl Into<String>) -> Result<T> {
    Err(Refusal::Broken(t.into()))
}

#[derive(Debug, Clone, PartialEq)]
pub struct Picture { time: Time, width: u32, height: u32, layout: PixelLayout, matrix: Matrix, range: Range, data: Vec<u8> }
impl Picture {
    #[allow(clippy::too_many_arguments)]
    pub fn new(time: Time, width: u32, height: u32, layout: PixelLayout, matrix: Matrix, range: Range, data: Vec<u8>, limits: &Limits) -> Result<Self> {
        if width == 0 || height == 0 || width > limits.width || height > limits.height {
            return broken(format!("a picture of {width}x{height}, allowed are 1x1 to {}x{}", limits.width, limits.height));
        }
        match layout.bytes(width, height) {
            Some(n) if n == data.len() as u64 => Ok(Self { time, width, height, layout, matrix, range, data }),
            n => broken(format!("a picture of {width}x{height} as {layout} has {} bytes, not {}", n.unwrap_or(u64::MAX), data.len())),
        }
    }
    pub fn time(&self) -> Time { self.time }
    pub fn width(&self) -> u32 { self.width }
    pub fn height(&self) -> u32 { self.height }
    pub fn layout(&self) -> PixelLayout { self.layout }
    pub fn matrix(&self) -> Matrix { self.matrix }
    pub fn range(&self) -> Range { self.range }
    pub fn data(&self) -> &[u8] { &self.data }

    /// The numbers as they came. Their count is right for size and layout, which `new` has tested; utils/addons/kernels.c makes red, green and blue of Yuv.
    pub fn into_data(self) -> Vec<u8> { self.data }
}

/// Moment by moment, all channels of one moment together.
#[derive(Debug, Clone, PartialEq)]
pub struct Samples { time: Time, rate: u32, channels: u32, kind: SampleKind, data: Vec<u8> }
impl Samples {
    pub fn new(time: Time, rate: u32, channels: u32, kind: SampleKind, data: Vec<u8>) -> Result<Self> {
        if !(1..=768_000).contains(&rate) || !(1..=64).contains(&channels) {
            return broken(format!("sound with {channels} channels and {rate} samples in a second"));
        }
        if data.is_empty() || data.len() as u64 % (kind.bytes_each() * u64::from(channels)) != 0 {
            return broken("samples that do not end with a whole moment");
        }
        Ok(Self { time, rate, channels, kind, data })
    }
    pub fn time(&self) -> Time { self.time }
    pub fn rate(&self) -> u32 { self.rate }
    pub fn channels(&self) -> u32 { self.channels }
    pub fn kind(&self) -> SampleKind { self.kind }
    pub fn data(&self) -> &[u8] { &self.data }
    pub fn moments(&self) -> u64 { self.data.len() as u64 / (self.kind.bytes_each() * u64::from(self.channels)) }
    pub fn into_data(self) -> Vec<u8> { self.data }
}

/// Names and texts. A text may be long (words of a song), and may have line ends and tabs; other control characters are refused.
#[derive(Debug, Clone, PartialEq, Default)]
pub struct Tags(Vec<(String, String)>);
impl Tags {
    pub const MOST: usize = 4096;
    pub fn new(v: Vec<(String, String)>) -> Result<Self> {
        if v.len() > Self::MOST { return broken("too many tags"); }
        for (k, t) in &v {
            if k.is_empty() || k.chars().count() > 128 || k.chars().any(hidden) { return broken("a tag without a proper name"); }
            if t.len() > 1 << 20 || t.chars().any(|c| hidden(c) && !matches!(c, '\n' | '\r' | '\t')) { return broken(format!("the tag '{}' is too long or has control characters", printable(k, 40))); }
        }
        Ok(Self(v))
    }
    pub fn all(&self) -> &[(String, String)] { &self.0 }
    /// {"name":"text", ..}; of equal names the first one counts.
    pub fn json(&self) -> String {
        let mut s = String::from("{");
        for (k, (name, text)) in self.0.iter().enumerate() {
            if self.0[..k].iter().any(|(n, _)| n == name) { continue; }
            if s.len() > 1 { s.push(','); }
            quote(&mut s, name);
            s.push(':');
            quote(&mut s, text);
        }
        s.push('}');
        s
    }
}

/// Something in a picture: a box in its places, how sure, and what it is.
#[derive(Debug, Clone, PartialEq)]
pub struct Found { x: f64, y: f64, width: f64, height: f64, score: f64, label: String }
impl Found {
    pub fn new(x: f64, y: f64, width: f64, height: f64, score: f64, label: String, of: (u32, u32)) -> Result<Self> {
        let all = [x, y, width, height, score];
        if all.iter().any(|v| !v.is_finite() || *v < 0.0) || score > 1.0 { return broken("a found thing with impossible numbers"); }
        // a hair over the border comes from rounding
        if x + width > f64::from(of.0) + 0.01 || y + height > f64::from(of.1) + 0.01 { return broken("a found thing outside the picture"); }
        if label.is_empty() || label.chars().count() > 128 || label.chars().any(hidden) { return broken("a found thing without a proper name"); }
        Ok(Self { x, y, width, height, score, label })
    }
    /// The same form as that of image_detect.
    pub fn json(all: &[Self]) -> String {
        let r = |v: f64, by: f64| (v * by).round() / by;
        let mut s = String::from("[");
        for f in all {
            if s.len() > 1 { s.push(','); }
            s.push_str("{\"label\":");
            quote(&mut s, &f.label);
            let _ = write!(s, ",\"score\":{},\"x\":{},\"y\":{},\"width\":{},\"height\":{}}}", r(f.score, 1e6), r(f.x, 100.0), r(f.y, 100.0), r(f.width, 100.0), r(f.height, 100.0));
        }
        s.push(']');
        s
    }
    pub fn parts(&self) -> ([f64; 5], &str) { ([self.x, self.y, self.width, self.height, self.score], &self.label) }
}

pub fn quote(s: &mut String, t: &str) {
    s.push('"');
    for c in t.chars() {
        match c {
            '"' => s.push_str("\\\""),
            '\\' => s.push_str("\\\\"),
            c if (c as u32) < 32 => { let _ = write!(s, "\\u{:04x}", c as u32); }
            c => s.push(c),
        }
    }
    s.push('"');
}
