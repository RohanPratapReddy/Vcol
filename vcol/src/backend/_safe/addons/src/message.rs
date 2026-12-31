//! What goes to a wrapper that runs as `serve`, and what comes back. Both directions are here, because the helper for authors reads what the port writes.
#![forbid(unsafe_code)]
use crate::description::Description;
use crate::picture::{Found, Picture, Samples, Tags};
use crate::wire::{Dec, Enc};
use crate::words::{printable, Limits, Matrix, Operation, PixelLayout, Range, SampleKind, ShortName, Time};
use crate::{Refusal, Result};

/// Vcol reads this one and, once it is released, goes on reading it.
pub const PROTOCOL: u32 = 1;
/// The same, and functions for formulas (functions.rs). An add-on that has functions speaks it.
pub const PROTOCOL_FUNCTIONS: u32 = 2;

pub mod kind {
    pub const HELLO: u8 = 1;
    pub const OPEN: u8 = 2;
    pub const PACKET: u8 = 3;
    pub const FILE: u8 = 4;
    pub const MODEL: u8 = 5;
    pub const LOOK: u8 = 6;
    pub const FINISH: u8 = 7;
    /// functions: head (function u32, rows u32, columns u16, more u8, 0), then the columns
    pub const CALL: u8 = 8;
    pub const DESCRIPTION: u8 = 64;
    pub const IS: u8 = 65;
    pub const READY: u8 = 66;
    pub const REFUSED: u8 = 67;
    pub const PICTURE: u8 = 68;
    pub const SAMPLES: u8 = 69;
    pub const TAGS: u8 = 70;
    pub const FOUND: u8 = 71;
    pub const DONE: u8 = 72;
    /// functions: head (columns u16), then the columns of the results
    pub const COLUMNS: u8 = 73;
    /// functions: row u32 (u32::MAX: the whole block), text
    pub const FAILED: u8 = 74;
}

/// What is wanted, and what is known about it. 0: not known, or does not matter.
#[derive(Debug, Clone, PartialEq)]
pub struct Open {
    pub operation: Operation,
    pub utility: ShortName,
    pub codec: ShortName,
    /// What the container has for the decoder (avcC, hvcC, ..), as it is.
    pub config: Vec<u8>,
    pub width: u32,
    pub height: u32,
    /// The size that is needed. An add-on that cannot scale gives the whole size.
    pub want_width: u32,
    pub want_height: u32,
    pub from: f64,
    pub to: f64,
    pub step: f64,
    pub count: u64,
    pub rate: u32,
    pub channels: u32,
    /// How many threads it should use; more would only take them from others.
    pub threads: u32,
    /// Hardware that it may use and that is there (`conditions::Device`, bits). It has to work without, too.
    pub devices: u8,
    pub limits: Limits,
}
impl Open {
    pub fn write(&self) -> Vec<u8> {
        let mut e = Enc::default();
        e.u8(self.operation.number()).text(self.utility.as_str()).text(self.codec.as_str()).bytes(&self.config);
        e.u32(self.width).u32(self.height).u32(self.want_width).u32(self.want_height).f64(self.from).f64(self.to).f64(self.step).u64(self.count).u32(self.rate).u32(self.channels).u32(self.threads).u8(self.devices);
        limits_out(&mut e, &self.limits);
        e.0
    }
    pub fn read(b: &[u8]) -> Result<Self> {
        let mut d = Dec::new(b);
        let o = Self {
            operation: Operation::from_number(d.u8()?)?,
            utility: ShortName::new(d.text(32)?)?,
            codec: ShortName::new(d.text(32)?)?,
            config: d.bytes(1 << 24)?.to_vec(),
            width: d.u32()?,
            height: d.u32()?,
            want_width: d.u32()?,
            want_height: d.u32()?,
            from: d.f64()?,
            to: d.f64()?,
            step: d.f64()?,
            count: d.u64()?,
            rate: d.u32()?,
            channels: d.u32()?,
            threads: d.u32()?,
            devices: d.u8()?,
            limits: limits_in(&mut d)?,
        };
        d.end()?;
        Ok(o)
    }
}
fn limits_out(e: &mut Enc, l: &Limits) {
    e.u32(l.width).u32(l.height).u64(l.bytes).u64(l.memory).u32(l.seconds);
}
fn limits_in(d: &mut Dec<'_>) -> Result<Limits> {
    Ok(Limits { width: d.u32()?, height: d.u32()?, bytes: d.u64()?, memory: d.u64()?, seconds: d.u32()? })
}
pub fn hello(l: &Limits) -> Vec<u8> {
    let mut e = Enc::default();
    e.u32(PROTOCOL);
    limits_out(&mut e, l);
    e.0
}
pub fn read_hello(b: &[u8]) -> Result<(u32, Limits)> {
    let mut d = Dec::new(b);
    let r = (d.u32()?, limits_in(&mut d)?);
    d.end()?;
    Ok(r)
}

/// `show` false: the decoder needs it for later pictures, nobody wants to see it.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Packet<'a> { pub time: Time, pub key: bool, pub show: bool, pub bytes: &'a [u8] }
impl<'a> Packet<'a> {
    pub fn head(&self) -> Vec<u8> {
        let mut e = Enc::default();
        e.i64(self.time.ticks()).u32(self.time.per()).u8(self.key.into()).u8(self.show.into());
        e.0
    }
    pub fn read(b: &'a [u8]) -> Result<Self> {
        let mut d = Dec::new(b);
        Ok(Self { time: Time::new(d.i64()?, d.u32()?)?, key: d.flag()?, show: d.flag()?, bytes: d.rest() })
    }
}

/// Head of a picture on the wire, in both directions; the numbers follow.
pub fn picture_head(p: &Picture) -> Vec<u8> {
    let mut e = Enc::default();
    e.i64(p.time().ticks()).u32(p.time().per()).u32(p.width()).u32(p.height()).u8(p.layout().number()).u8(p.matrix().number()).u8(p.range().number());
    e.0
}
pub fn read_picture(b: Vec<u8>, l: &Limits) -> Result<Picture> {
    const HEAD: usize = 23;
    let mut d = Dec::new(b.get(..HEAD).ok_or_else(|| Refusal::Broken("a picture without a head".into()))?);
    let time = Time::new(d.i64()?, d.u32()?)?;
    let (w, h) = (d.u32()?, d.u32()?);
    let (layout, matrix, range) = (PixelLayout::from_number(d.u8()?)?, Matrix::from_number(d.u8()?)?, Range::from_number(d.u8()?)?);
    let mut b = b;
    b.drain(..HEAD);
    Picture::new(time, w, h, layout, matrix, range, b, l)
}

#[derive(Debug, Clone, PartialEq)]
pub enum Answer { Description(Box<Description>), Is(Box<Description>), Ready, Picture(Picture), Samples(Samples), Tags(Tags), Found(Vec<Found>), Done, Refused(Refusal), Columns(u16, Vec<u8>), Failed(u32, String) }
impl Answer {
    /// `of`: size of the picture in which things are searched.
    pub fn read(k: u8, b: Vec<u8>, l: &Limits, of: (u32, u32)) -> Result<Self> {
        // whatever a type refuses here is a fault of the add-on, not of the one who called
        Self::parse(k, b, l, of).map_err(|e| match e { Refusal::Invalid(t) => Refusal::Broken(t), e => e })
    }
    fn parse(k: u8, b: Vec<u8>, l: &Limits, of: (u32, u32)) -> Result<Self> {
        if k == kind::PICTURE { return read_picture(b, l).map(Self::Picture); }
        if k == kind::COLUMNS {                                       // checked by functions.rs, which knows what was asked
            if b.len() < 2 { return Err(Refusal::Broken("results without a head".into())); }
            let n = u16::from_le_bytes([b[0], b[1]]);
            let mut b = b;
            b.drain(..2);
            return Ok(Self::Columns(n, b));
        }
        let mut d = Dec::new(&b);
        let a = match k {
            kind::DESCRIPTION => Self::Description(Box::new(Description::read(&mut d)?)),
            kind::IS => Self::Is(Box::new(Description::read(&mut d)?)),
            kind::READY => Self::Ready,
            kind::DONE => Self::Done,
            kind::SAMPLES => {
                let (time, rate, channels, kind) = (Time::new(d.i64()?, d.u32()?)?, d.u32()?, d.u32()?, SampleKind::from_number(d.u8()?)?);
                Self::Samples(Samples::new(time, rate, channels, kind, d.rest().to_vec())?)
            }
            kind::FAILED => Self::Failed(d.u32()?, printable(d.text(4096)?, 200)),
            kind::TAGS => Self::Tags(Tags::new(d.list(Tags::MOST, |d| Ok((d.text(512)?.to_owned(), d.text(1 << 20)?.to_owned())))?)?),
            kind::FOUND => Self::Found(d.list(100_000, |d| Found::new(d.f64()?, d.f64()?, d.f64()?, d.f64()?, d.f64()?, d.text(512)?.to_owned(), of))?),
            kind::REFUSED => {
                let (why, text) = (d.u8()?, printable(d.text(4096)?, 200));
                Self::Refused(match why { 1 => Refusal::Unsupported(text), 2 => Refusal::Damaged(text), 3 => Refusal::TooLarge(text), _ => return Err(Refusal::Broken("a refusal of an unknown kind".into())) })
            }
            _ => return Err(Refusal::Broken(format!("a message of the unknown kind {k}"))),
        };
        d.end()?;
        Ok(a)
    }
    /// Bytes of its picture or samples.
    pub fn size(&self) -> usize { match self { Self::Picture(p) => p.data().len(), Self::Samples(s) => s.data().len(), _ => 0 } }
    /// For the helper: kind, head, and what follows it.
    pub fn write(&self) -> (u8, Vec<u8>, &[u8]) {
        let mut e = Enc::default();
        let mut tail: &[u8] = &[];
        let k = match self {
            Self::Description(d) => { d.write(&mut e); kind::DESCRIPTION }
            Self::Is(d) => { d.write(&mut e); kind::IS }
            Self::Ready => kind::READY,
            Self::Done => kind::DONE,
            Self::Picture(p) => { e.0 = picture_head(p); tail = p.data(); kind::PICTURE }
            Self::Samples(s) => { e.i64(s.time().ticks()).u32(s.time().per()).u32(s.rate()).u32(s.channels()).u8(s.kind().number()); tail = s.data(); kind::SAMPLES }
            Self::Tags(t) => { e.list(t.all(), |e, (k, v)| { e.text(k).text(v); }); kind::TAGS }
            Self::Found(v) => { e.list(v, |e, f| { let (n, label) = f.parts(); for x in n { e.f64(x); } e.text(label); }); kind::FOUND }
            Self::Refused(r) => { e.u8(match r { Refusal::Unsupported(_) => 1, Refusal::TooLarge(_) => 3, _ => 2 }).text(&printable(&r.to_string(), 200)); kind::REFUSED }
            Self::Columns(n, b) => { e.u16(*n); tail = b; kind::COLUMNS }
            Self::Failed(row, t) => { e.u32(*row).text(t); kind::FAILED }
        };
        (k, e.0, tail)
    }
}
