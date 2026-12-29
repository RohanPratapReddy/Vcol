//! An add-on that is covered by no patent: pictures that lie in the film as they are (red, green, blue), a tone as sound, and names of files as tags. It shows both kinds of rows.
//!
//!     vcol addon add target/release/examples/plain
use vcol_addons::author::{Addon, Out, Worker};
use vcol_addons::message::{Open, Packet};
use vcol_addons::picture::{Picture, Tags};
use vcol_addons::table::{Input, Meaning, Output};
use vcol_addons::words::{Limits, Matrix, Operation, PixelLayout, Range, SampleKind};
use vcol_addons::{Refusal, Result};
use std::io::Write;

#[derive(Default)]
struct Frames { width: u32, height: u32, limits: Limits }
impl Worker for Frames {
    fn open(&mut self, o: &Open) -> Result<()> {
        (self.width, self.height, self.limits) = (o.width, o.height, o.limits);
        Ok(())
    }
    fn packet(&mut self, p: &Packet<'_>, out: &mut Out<'_>) -> Result<()> {
        if PixelLayout::Rgb8.bytes(self.width, self.height) != Some(p.bytes.len() as u64) { return Err(Refusal::Damaged("a picture of another size".into())); }
        if !p.show { return Ok(()); }
        out.picture(Picture::new(p.time, self.width, self.height, PixelLayout::Rgb8, Matrix::Bt709, Range::Full, p.bytes.to_vec(), &self.limits)?)
    }
}
struct Lines;
impl Worker for Lines {
    /// `name: text`, line by line.
    fn file(&mut self, b: &[u8], out: &mut Out<'_>) -> Result<()> {
        let t = std::str::from_utf8(b).map_err(|_| Refusal::Damaged("this is no text".into()))?;
        out.tags(Tags::new(t.lines().filter_map(|l| l.split_once(": ")).map(|(k, v)| (k.to_owned(), v.to_owned())).collect())?)
    }
}
/// tone RATE CHANNELS: one second of 440 Hz.
fn tone(words: &[String]) -> i32 {
    let mut n = words.iter().map(|w| w.parse::<u32>());
    let (Some(Ok(rate)), Some(Ok(channels)), None) = (n.next(), n.next(), n.next()) else { return 2 };
    let mut b = Vec::new();
    for k in 0..rate {
        let v = ((f64::from(k) * 440.0 * std::f64::consts::TAU / f64::from(rate)).sin() * 8000.0) as i16;
        for _ in 0..channels { b.extend(v.to_le_bytes()); }
    }
    if std::io::stdout().write_all(&b).is_ok() { 0 } else { 3 }
}
fn run() -> Result<i32> {
    let mut a = Addon::new("plain", "1.0", "Apache-2.0")?;
    a.serve("frames", Operation::VideoFrames, &["raw", "other"], "most-pixels=3840x2160", || Box::<Frames>::default())?;
    a.serve("lines", Operation::TagsRead, &["other"], "", || Box::new(Lines))?;
    a.command("tone", Operation::SoundSamples, &["other"], "", &["tone", "{rate}", "{channels}"], Input::Packets, Output::Samples(SampleKind::I16), &[(2, Meaning::Unsupported), (3, Meaning::Damaged)], tone)?;
    a.check(|| if PixelLayout::Yuv420.bytes(3, 3) == Some(17) { Ok(()) } else { Err(Refusal::Broken("sizes are wrong".into())) });
    Ok(a.main())
}
fn main() {
    std::process::exit(run().unwrap_or_else(|e| { eprintln!("{e}"); 1 }));
}
