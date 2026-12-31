//! The table that translates: an operation of Vcol on the left, a command of an add-on on the right. The port builds it from what the wrapper says about itself; nobody writes it by hand.
#![forbid(unsafe_code)]
use crate::conditions::Conditions;
use crate::wire::{Dec, Enc};
use crate::words::{listed, Operation, PixelLayout, PlainWord, SampleKind, ShortName};
use crate::{invalid, Refusal, Result};
use std::fmt::Write;

listed! {
    /// What may be put into a command: numbers, words from a fixed list, and one file name that is always the same.
    Slot {
        Codec = 1, "codec"; Width = 2, "width"; Height = 3, "height"; Layout = 4, "layout"; From = 5, "from"; To = 6, "to"; Step = 7, "step"; Count = 8, "count"; Rate = 9, "rate";
        Channels = 10, "channels"; MostBytes = 11, "most-bytes"; Input = 12, "input";
        Threads = 13, "threads"; Device = 14, "device";
    }
}
listed! {
    /// `packets`: one behind the other, as the container has them. `file`: the whole file that is read.
    Input { Packets = 1, "packets"; File = 2, "file"; }
}
listed! { Meaning { Done = 1, "done"; Unsupported = 2, "unsupported"; Damaged = 3, "damaged"; TooLarge = 4, "too-large"; } }

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Output { Messages, Pixels(PixelLayout), Samples(SampleKind) }
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Part { Fixed(PlainWord), Value(Slot) }
/// One word of a command: its parts without a gap.
pub type Word = Vec<Part>;

#[derive(Debug, Clone, PartialEq)]
pub enum Call {
    /// Messages, through `WRAPPER serve`.
    Serve,
    /// A command of its own for each request.
    Command { words: Vec<Word>, input: Input, output: Output, exits: Vec<(u8, Meaning)> },
}
#[derive(Debug, Clone, PartialEq)]
pub struct Row { pub operation: Operation, pub utility: ShortName, pub codecs: Vec<ShortName>, pub call: Call, pub conditions: Conditions }

/// The values for one request.
#[derive(Debug, Clone)]
pub struct Values { pub codec: ShortName, pub width: u32, pub height: u32, pub from: f64, pub to: f64, pub step: f64, pub count: u64, pub rate: u32, pub channels: u32, pub most_bytes: u64, pub threads: u32, pub devices: u8 }

/// `{width}x{height}` -> its parts. What stands outside of the braces has to be plain.
pub fn word(s: &str) -> Result<Word> {
    let mut parts = Vec::new();
    let mut rest = s;
    while !rest.is_empty() {
        let at = rest.find('{').unwrap_or(rest.len());
        let (plain, after) = rest.split_at(at);
        if !plain.is_empty() { parts.push(Part::Fixed(PlainWord::new(plain)?)); }
        if after.is_empty() { break; }
        let (name, next) = after[1..].split_once('}').ok_or_else(|| Refusal::Invalid(format!("'{}': a brace that does not end", crate::words::printable(s, 70))))?;
        parts.push(Part::Value(Slot::from_word(name)?));
        rest = next;
    }
    if parts.is_empty() || parts.len() > 16 { return invalid("a word of a command is empty, or has more than 16 parts"); }
    Ok(parts)
}

impl Row {
    pub fn write(&self, e: &mut Enc) {
        e.u8(self.operation.number()).text(self.utility.as_str()).list(&self.codecs, |e, c| { e.text(c.as_str()); });
        match &self.call {
            Call::Serve => { e.u8(1); }
            Call::Command { words, input, output, exits } => {
                e.u8(2).list(words, |e, w| { e.text(&shown(w)); }).u8(input.number());
                match output { Output::Messages => e.u8(1).u8(0), Output::Pixels(l) => e.u8(2).u8(l.number()), Output::Samples(k) => e.u8(3).u8(k.number()) };
                e.list(exits, |e, (code, m)| { e.u8(*code).u8(m.number()); });
            }
        }
        e.text(&self.conditions.to_string());
    }
    pub fn read(d: &mut Dec<'_>) -> Result<Self> {
        let (operation, utility) = (Operation::from_number(d.u8()?)?, ShortName::new(d.text(32)?)?);
        let codecs = d.list(64, |d| ShortName::new(d.text(32)?))?;
        let call = match d.u8()? {
            1 => Call::Serve,
            2 => {
                let words = d.list(64, |d| word(d.text(512)?))?;
                let input = Input::from_number(d.u8()?)?;
                let output = match (d.u8()?, d.u8()?) { (1, 0) => Output::Messages, (2, l) => Output::Pixels(PixelLayout::from_number(l)?), (3, k) => Output::Samples(SampleKind::from_number(k)?), _ => return invalid("a kind of output that is not known") };
                Call::Command { words, input, output, exits: d.list(256, |d| Ok((d.u8()?, Meaning::from_number(d.u8()?)?)))? }
            }
            _ => return invalid("a kind of row that is not known"),
        };
        Ok(Self { operation, utility, codecs, call, conditions: Conditions::parse(d.text(4096)?, false)? })
    }
    fn uses(&self, slot: Slot) -> bool {
        matches!(&self.call, Call::Command { words, .. } if words.iter().flatten().any(|p| *p == Part::Value(slot)))
    }
    /// The answer has the size that was asked for, not that of the film.
    pub fn scales(&self) -> bool { self.uses(Slot::Width) && self.uses(Slot::Height) }
    pub fn input_as_file(&self) -> bool { self.uses(Slot::Input) }

    pub fn check(&self) -> Result<()> {
        let no = |t: &str| invalid(format!("the row {} -> {}: {t}", self.operation, self.utility));
        if self.codecs.is_empty() { return no("it names no codec"); }
        let Call::Command { words, output, exits, input } = &self.call else { return Ok(()) };
        let Some(first) = words.first() else { return no("a command without words") };
        // the wrapper has to tell its own commands from the three that every wrapper has
        match first.as_slice() {
            [Part::Fixed(w)] if !w.as_str().starts_with('-') && !["describe", "serve", "check", "look"].contains(&w.as_str()) => {}
            _ => return no("a command begins with a fixed word, which is not describe, serve or check"),
        }
        use Operation::*;
        for p in words.iter().flatten() {
            let Part::Value(s) = p else { continue };
            let fits = match s {
                Slot::Codec | Slot::MostBytes | Slot::Input | Slot::Threads | Slot::Device => true,
                Slot::Width | Slot::Height | Slot::Layout => matches!(self.operation, VideoFrames | PictureDecode),
                Slot::From | Slot::To => matches!(self.operation, VideoFrames | SoundSamples),
                Slot::Step | Slot::Count => self.operation == VideoFrames,
                Slot::Rate | Slot::Channels => self.operation == SoundSamples,
            };
            if !fits { return no(&format!("{{{s}}} means nothing there")); }
        }
        if self.uses(Slot::Width) != self.uses(Slot::Height) { return no("{width} and {height} belong together"); }
        let fits = matches!((self.operation, output), (VideoFrames | PictureDecode, Output::Pixels(_)) | (SoundSamples, Output::Samples(_)) | (_, Output::Messages));
        if !fits { return no("this kind of output does not belong to the operation"); }
        if self.operation == VideoFrames && matches!(output, Output::Pixels(_)) && !(self.uses(Slot::From) && (self.uses(Slot::To) || self.uses(Slot::Count))) {
            return no("without {from} and {to} or {count} nobody knows which pictures come out");
        }
        if self.operation == DetectFind { return no("detection needs a picture and a network: only the kind 'serve' can take both"); }
        if matches!(self.operation, PictureDecode | TagsRead) && *input != Input::File { return no("there are no packets here, only the file"); }
        for (k, (code, _)) in exits.iter().enumerate() {
            if exits[..k].iter().any(|(c, _)| c == code) { return no("an exit code stands there twice"); }
        }
        if exits.iter().any(|(c, m)| (*c == 0) != (*m == Meaning::Done)) { return no("0 means done, and nothing else does"); }
        Ok(())
    }
    /// Would both answer the same question?
    pub fn meets(&self, o: &Self) -> bool {
        self.operation == o.operation && self.codecs.iter().any(|c| o.codecs.contains(c)) && !self.conditions.apart(&o.conditions)
    }
    /// What an exit code says. A code that nobody has explained means damage.
    pub fn exit(&self, code: i32) -> Meaning {
        let Call::Command { exits, .. } = &self.call else { return if code == 0 { Meaning::Done } else { Meaning::Damaged } };
        if code == 0 { return Meaning::Done; }
        exits.iter().find(|(c, _)| i32::from(*c) == code).map_or(Meaning::Damaged, |(_, m)| *m)
    }

    /// The words behind the name of the wrapper. Values are numbers and words that Vcol itself has: none can begin with '-', hold a space or become a second word.
    pub fn translate(&self, v: &Values) -> Result<Vec<String>> {
        let Call::Command { words, output, .. } = &self.call else { return Ok(vec!["serve".into()]) };
        words.iter().map(|w| w.iter().map(|p| match p {
            Part::Fixed(f) => Ok(f.as_str().to_owned()),
            Part::Value(s) => Ok(match s {
                Slot::Codec => v.codec.to_string(),
                Slot::Width => v.width.to_string(),
                Slot::Height => v.height.to_string(),
                Slot::Layout => match output { Output::Pixels(l) => l.word().to_owned(), _ => return invalid("{layout} without pixels") },
                Slot::From => seconds(v.from)?,
                Slot::To => seconds(v.to)?,
                Slot::Step => seconds(v.step)?,
                Slot::Count => v.count.to_string(),
                Slot::Rate => v.rate.to_string(),
                Slot::Channels => v.channels.to_string(),
                Slot::MostBytes => v.most_bytes.to_string(),
                Slot::Input => INPUT.to_owned(),
                Slot::Threads => v.threads.max(1).to_string(),
                // the best that is allowed and there; cpu: none
                Slot::Device => crate::conditions::Device::ALL.iter().find(|d| v.devices & d.number() != 0).map_or("cpu", |d| d.word()).to_owned(),
            }),
        }).collect::<Result<String>>()).collect()
    }
    /// For people: the command with its slots.
    pub fn command(&self) -> String {
        match &self.call {
            Call::Serve => format!("(serve) {}", self.utility),
            Call::Command { words, .. } => words.iter().map(|w| shown(w)).collect::<Vec<_>>().join(" "),
        }
    }
}
/// The one name of a file that an add-on is ever told; it lies in the empty folder in which the process starts.
pub const INPUT: &str = "input";

fn seconds(v: f64) -> Result<String> {
    if !(0.0..1e9).contains(&v) { return invalid("a time that cannot stand in a command"); }
    let s = format!("{v:.6}");
    Ok(s.trim_end_matches('0').trim_end_matches('.').to_owned())
}
fn shown(w: &[Part]) -> String {
    let mut s = String::new();
    for p in w {
        match p { Part::Fixed(f) => s.push_str(f.as_str()), Part::Value(v) => { let _ = write!(s, "{{{v}}}"); } }
    }
    s
}
