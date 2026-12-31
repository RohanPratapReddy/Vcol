//! Types that cannot hold a wrong value: whoever has one need not test it again.
#![forbid(unsafe_code)]
use crate::{invalid, Refusal, Result};
use std::fmt;

/// 1 to 32 characters `a-z 0-9 . -`, the first one a letter or a digit: names of add-ons, utilities and codecs.
#[derive(Debug, Clone, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub struct ShortName(String);
impl ShortName {
    pub fn new(s: &str) -> Result<Self> {
        let fits = |b: u8| b.is_ascii_lowercase() || b.is_ascii_digit();
        let good = (1..=32).contains(&s.len()) && s.bytes().next().is_some_and(fits) && s.bytes().all(|b| fits(b) || b == b'.' || b == b'-') && !s.ends_with('.');
        if good { Ok(Self(s.into())) } else { invalid(format!("'{}' is not a short name: 1 to 32 characters a-z, 0-9, '.' and '-', the first one a letter or a digit", printable(s, 40))) }
    }
    pub fn as_str(&self) -> &str {
        &self.0
    }
}
impl fmt::Display for ShortName {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.0)
    }
}

/// Text for people: at most 200 characters, without control characters or those that turn the direction of writing.
#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct Text(String);
impl Text {
    pub const MOST: usize = 200;
    pub fn new(s: &str) -> Result<Self> {
        if s.chars().count() > Self::MOST {
            return invalid("a text of more than 200 characters");
        }
        if s.chars().any(hidden) { invalid("a text with control characters") } else { Ok(Self(s.into())) }
    }
    pub fn as_str(&self) -> &str {
        &self.0
    }
}
impl fmt::Display for Text {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.0)
    }
}
pub(crate) fn hidden(c: char) -> bool {
    c.is_control() || matches!(c, '\u{200b}'..='\u{200f}' | '\u{2028}'..='\u{202e}' | '\u{2060}'..='\u{2069}' | '\u{feff}')
}
/// What somebody else wrote, for a message: cut, and without anything that changes a terminal.
pub fn printable(s: &str, most: usize) -> String {
    let mut t: String = s.chars().take(most).map(|c| if hidden(c) { '?' } else { c }).collect();
    if s.chars().nth(most).is_some() {
        t.push_str("..");
    }
    t
}

/// A word that stands on the command line of an add-on as it is: 1 to 64 characters `A-Z a-z 0-9 . _ - = : /`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PlainWord(String);
impl PlainWord {
    pub fn new(s: &str) -> Result<Self> {
        let good = (1..=64).contains(&s.len()) && s.bytes().all(|b| b.is_ascii_alphanumeric() || b"._-=:/".contains(&b));
        if !good {
            return invalid(format!("'{}' cannot stand on a command line: 1 to 64 characters A-Z, a-z, 0-9 and . _ - = : /", printable(s, 70)));
        }
        // a path may only lead into the folder of the add-on, wherever in the word it begins
        if s.split(['=', ':']).any(|part| part.starts_with('/') || part.split('/').any(|p| p == "..")) {
            return invalid(format!("'{s}' leads out of the folder of the add-on"));
        }
        Ok(Self(s.into()))
    }
    pub fn as_str(&self) -> &str {
        &self.0
    }
}

/// `1.2.3`: one to four numbers.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Version(String);
impl Version {
    pub fn new(s: &str) -> Result<Self> {
        let parts: Vec<&str> = s.split('.').collect();
        let good = parts.len() <= 4 && parts.iter().all(|p| (1..=6).contains(&p.len()) && p.bytes().all(|b| b.is_ascii_digit()));
        if good { Ok(Self(s.into())) } else { invalid(format!("'{}' is not a version like 1.2.3", printable(s, 40))) }
    }
    pub fn as_str(&self) -> &str {
        &self.0
    }
}
impl fmt::Display for Version {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.0)
    }
}

/// An enum with a number for the wire and a word for people. Both directions come from one list, so they cannot differ.
macro_rules! listed {
    ($(#[$doc:meta])* $name:ident { $($(#[$vdoc:meta])* $variant:ident = $number:literal, $word:literal;)+ }) => {
        $(#[$doc])*
        #[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Hash)]
        pub enum $name { $($(#[$vdoc])* $variant),+ }
        impl $name {
            pub const ALL: &'static [$name] = &[$($name::$variant),+];
            pub fn number(self) -> u8 { match self { $($name::$variant => $number),+ } }
            pub fn word(self) -> &'static str { match self { $($name::$variant => $word),+ } }
            pub fn from_number(n: u8) -> $crate::Result<Self> {
                Self::ALL.iter().copied().find(|x| x.number() == n).ok_or_else(|| $crate::Refusal::Invalid(format!("{n} is no {}", stringify!($name))))
            }
            pub fn from_word(w: &str) -> $crate::Result<Self> {
                Self::ALL.iter().copied().find(|x| x.word() == w).ok_or_else(|| {
                    let all: Vec<&str> = Self::ALL.iter().map(|x| x.word()).collect();
                    $crate::Refusal::Invalid(format!("'{}' is not known here; known are: {}", $crate::words::printable(w, 40), all.join(", ")))
                })
            }
        }
        impl std::fmt::Display for $name {
            fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result { f.write_str(self.word()) }
        }
    };
}
pub(crate) use listed;

listed! {
    /// What add-ons are for. There is nothing else.
    Use { Video = 1, "video"; Picture = 2, "picture"; Sound = 3, "sound"; Tags = 4, "tags"; Detection = 5, "detection"; Functions = 6, "functions"; }
}
listed! {
    /// The commands of Vcol. The many functions for media need only these. The numbers also stand in utils/addons/addons.h.
    Operation {
        VideoFrames = 1, "video.frames"; PictureDecode = 2, "picture.decode"; SoundSamples = 3, "sound.samples"; TagsRead = 4, "tags.read"; DetectFind = 5, "detect.find";
        FunctionRow = 6, "function.row"; FunctionAll = 7, "function.all"; FunctionList = 8, "function.list";
    }
}
impl Operation {
    pub fn serves(self) -> Use {
        match self {
            Operation::VideoFrames => Use::Video,
            Operation::PictureDecode => Use::Picture,
            Operation::SoundSamples => Use::Sound,
            Operation::TagsRead => Use::Tags,
            Operation::DetectFind => Use::Detection,
            Operation::FunctionRow | Operation::FunctionAll | Operation::FunctionList => Use::Functions,
        }
    }
}
listed! {
    /// How the numbers of a picture lie. From `grey16` on two bytes each, the lower one first. Planes of Yuv: one behind the other, without gaps.
    PixelLayout {
        Grey8 = 1, "grey8"; Rgb8 = 2, "rgb8"; Rgba8 = 3, "rgba8"; Yuv420 = 4, "yuv420"; Yuv422 = 5, "yuv422"; Yuv444 = 6, "yuv444";
        Grey16 = 16, "grey16"; Rgb16 = 17, "rgb16"; Rgba16 = 18, "rgba16";
        Yuv420p10 = 20, "yuv420p10"; Yuv422p10 = 21, "yuv422p10"; Yuv444p10 = 22, "yuv444p10"; Yuv420p12 = 23, "yuv420p12"; Yuv422p12 = 24, "yuv422p12"; Yuv444p12 = 25, "yuv444p12";
    }
}
impl PixelLayout {
    pub fn is_yuv(self) -> bool {
        matches!(self.number(), 4..=6 | 20..=25)
    }
    /// Bits that count in one number.
    pub fn depth(self) -> u32 {
        match self.number() { 1..=6 => 8, 16..=18 => 16, 20..=22 => 10, _ => 12 }
    }
    pub fn bytes_each(self) -> u64 {
        if self.depth() == 8 { 1 } else { 2 }
    }
    /// 1, 3 or 4: channels after Yuv has become red, green and blue.
    pub fn channels(self) -> u32 {
        match self { PixelLayout::Grey8 | PixelLayout::Grey16 => 1, PixelLayout::Rgba8 | PixelLayout::Rgba16 => 4, _ => 3 }
    }
    /// Size of the planes for colour of a Yuv picture.
    pub fn chroma(self, w: u32, h: u32) -> (u32, u32) {
        use PixelLayout::*;
        match self {
            Yuv420 | Yuv420p10 | Yuv420p12 => (w.div_ceil(2), h.div_ceil(2)),
            Yuv422 | Yuv422p10 | Yuv422p12 => (w.div_ceil(2), h),
            _ => (w, h),
        }
    }
    /// Bytes of one picture; None: more than fit into a number.
    pub fn bytes(self, w: u32, h: u32) -> Option<u64> {
        let all = u64::from(w).checked_mul(u64::from(h))?;
        let places = if self.is_yuv() {
            let (cw, ch) = self.chroma(w, h);
            all.checked_add(u64::from(cw).checked_mul(u64::from(ch))?.checked_mul(2)?)?
        } else {
            all.checked_mul(u64::from(self.channels()))?
        };
        places.checked_mul(self.bytes_each())
    }
}
listed! { SampleKind { I16 = 1, "i16"; I32 = 2, "i32"; F32 = 3, "f32"; } }
impl SampleKind {
    pub fn bytes_each(self) -> u64 {
        if self == SampleKind::I16 { 2 } else { 4 }
    }
}
listed! { Matrix { Bt601 = 1, "bt601"; Bt709 = 2, "bt709"; Bt2020 = 3, "bt2020"; } }
listed! {
    /// Full: 0 to 255. Limited: black is 16 and white 235, as films mostly have it.
    Range { Full = 1, "full"; Limited = 2, "limited"; }
}

/// A moment: `ticks / per` seconds.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Time { ticks: i64, per: u32 }
impl Time {
    pub const MICRO: u32 = 1_000_000;
    pub fn new(ticks: i64, per: u32) -> Result<Self> {
        if per == 0 { invalid("a time without a unit") } else { Ok(Self { ticks, per }) }
    }
    pub fn from_seconds(s: f64) -> Result<Self> {
        let t = (s * f64::from(Self::MICRO)).round();
        if t.is_finite() && t.abs() < 9e15 { Ok(Self { ticks: t as i64, per: Self::MICRO }) } else { invalid("a time that is no time") }
    }
    pub fn seconds(self) -> f64 {
        self.ticks as f64 / f64::from(self.per)
    }
    pub fn ticks(self) -> i64 {
        self.ticks
    }
    pub fn per(self) -> u32 {
        self.per
    }
}

/// How much an answer may take.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Limits {
    pub width: u32,
    pub height: u32,
    /// Bytes of all answers to one request together.
    pub bytes: u64,
    /// Memory of the process, MiB.
    pub memory: u64,
    /// Seconds without any answer.
    pub seconds: u32,
}
impl Default for Limits {
    fn default() -> Self {
        Self { width: 16384, height: 16384, bytes: 4 << 30, memory: 2048, seconds: 10 }
    }
}
impl From<std::str::Utf8Error> for Refusal {
    fn from(_: std::str::Utf8Error) -> Self {
        Refusal::Invalid("a text that is not UTF-8".into())
    }
}
