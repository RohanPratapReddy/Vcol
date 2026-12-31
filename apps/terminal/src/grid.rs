//! The screen as a grid of characters: colours by meaning, and only what changed is written.
use std::fmt::Write;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum C { Bg, Pale, Line, Grid, Sel, Ink, Mid, Dim, Command, Table, Number, Text, Program, Variable, Warn, WarnBg, Bad, BadBg, Good, GoodBg, Main, OnMain, Added, OnAdded, Gone, OnGone }

const DARK: [u32; 26] = [0x15181B, 0x1D2125, 0x5C636A, 0x6F7982, 0x343A40, 0xF8F9FA, 0xC6CDD4, 0x8B949D, 0x8AB8FF, 0x56D6C9, 0xFF9FC4, 0xA3DB87, 0xD6ADFF, 0xFFB66B, 0xFFCF5C, 0x33290F, 0xFF9C94, 0x3A1D1D, 0xA3DB87, 0x1B2F18, 0xE9ECEF, 0x15181B, 0x1F6336, 0xE0FFE7, 0x85480A, 0xFFF0DC];
const LIGHT: [u32; 26] = [0xFFFFFF, 0xF1F3F5, 0xADB5BD, 0x87919A, 0xDEE2E6, 0x0F1215, 0x3D444B, 0x616A72, 0x1D4ED8, 0x0A5F5A, 0xA8154F, 0x2B611C, 0x7327B0, 0x8F4300, 0x7A4B00, 0xFFF7E0, 0xB42318, 0xFCE8E8, 0x2B611C, 0xE9F6E4, 0x343A40, 0xFFFFFF, 0xA9E2B5, 0x0A421B, 0xFFC98A, 0x5C2600];
// for colour blindness: blue and orange, never red against green
const BLIND_DARK: [(C, u32); 8] = [(C::Added, 0x1F4E8C), (C::OnAdded, 0xE3EEFF), (C::Good, 0x8AB8FF), (C::GoodBg, 0x14263F), (C::Bad, 0xFFB066), (C::BadBg, 0x3A2410), (C::Text, 0xE9ECEF), (C::Number, 0xFFD98A)];
const BLIND_LIGHT: [(C, u32); 8] = [(C::Added, 0xA9CCF5), (C::OnAdded, 0x0B2F5C), (C::Good, 0x1D4ED8), (C::GoodBg, 0xE6EFFC), (C::Bad, 0x8F4300), (C::BadBg, 0xFFF0DC), (C::Text, 0x0F1215), (C::Number, 0x7A4B00)];

#[derive(Clone, Copy, PartialEq)]
pub enum Depth { None, C256, Full }
/// How everything looks; part of the settings
#[derive(Clone)]
pub struct Look { pub dark: bool, pub blind: bool, pub depth: Depth, pub ascii: bool, pub rows: bool, pub columns: bool }
impl Look {
    pub fn colour(&self, c: C) -> u32 {
        if self.blind {
            let t = if self.dark { &BLIND_DARK } else { &BLIND_LIGHT };
            if let Some(x) = t.iter().find(|x| x.0 == c) { return x.1 }
        }
        if self.dark { DARK[c as usize] } else { LIGHT[c as usize] }
    }
}

#[derive(Clone, Copy, PartialEq, Debug)]
pub struct Cell { pub ch: char, pub mark: char, pub fg: C, pub bg: C, pub bold: bool, pub under: bool }
const EMPTY: Cell = Cell { ch: ' ', mark: '\0', fg: C::Ink, bg: C::Bg, bold: false, under: false };
/// the second half of a wide character
const REST: char = '\0';

/// How many places a character takes: 0, 1 or 2
pub fn wide(c: char) -> usize {
    let u = c as u32;
    if u < 0x300 { return 1 }
    if matches!(u, 0x300..=0x36F | 0x483..=0x489 | 0x591..=0x5BD | 0x5BF | 0x5C1 | 0x5C2 | 0x610..=0x61A | 0x64B..=0x65F | 0x670 | 0x6D6..=0x6DC | 0x93A | 0x93C | 0x941..=0x948 | 0x94D | 0xE31 | 0xE34..=0xE3A | 0xE47..=0xE4E | 0x1AB0..=0x1AFF | 0x1DC0..=0x1DFF | 0x20D0..=0x20FF | 0xFE00..=0xFE0F | 0xFE20..=0xFE2F | 0xE0100..=0xE01EF) { return 0 }
    if matches!(u, 0x1100..=0x115F | 0x231A | 0x231B | 0x23E9..=0x23EC | 0x25FD | 0x25FE | 0x2614 | 0x2615 | 0x2648..=0x2653 | 0x26A1 | 0x26BD | 0x26BE | 0x2705 | 0x2728 | 0x274C | 0x2753..=0x2755 | 0x2757 | 0x2B50 | 0x2E80..=0x303E | 0x3041..=0x33FF | 0x3400..=0x4DBF | 0x4E00..=0x9FFF | 0xA000..=0xA4CF | 0xAC00..=0xD7A3 | 0xF900..=0xFAFF | 0xFE30..=0xFE6F | 0xFF00..=0xFF60 | 0xFFE0..=0xFFE6 | 0x1F300..=0x1F64F | 0x1F680..=0x1F6FF | 0x1F900..=0x1FAFF | 0x20000..=0x3FFFD) { return 2 }
    1
}
/// Text out of a file must never reach the terminal as a command: controls, and marks that turn the direction of writing, become a dot
pub fn harmless(c: char) -> char {
    match c { '\t' => ' ', '\n' | '\r' => '↵', c if c.is_control() => '·', '\u{200B}'..='\u{200F}' | '\u{2028}'..='\u{202E}' | '\u{2060}'..='\u{206F}' | '\u{FEFF}' | '\u{61C}' => '·', c => c }
}
pub fn width(t: &str) -> usize { t.chars().map(|c| wide(harmless(c))).sum() }
/// At most `n` places; what is cut ends with ".."
pub fn cut(t: &str, n: usize) -> String {
    if width(t) <= n { return t.into() }
    let (mut o, mut w, keep) = (String::new(), 0, n.saturating_sub(2));
    for c in t.chars() { let k = wide(harmless(c)); if w + k > keep { break } o.push(c); w += k }
    for _ in 0..n.min(2) { o.push('.') }
    o
}
fn ascii(c: char) -> char {
    match c { '─' => '-', '│' => '|', '┌' | '┐' | '└' | '┘' | '├' | '┤' | '┬' | '┴' | '┼' => '+', '▾' => 'v', '◂' => '<', '▸' | '›' | '→' => '>', '●' => '*', '○' => 'o', '◆' => '#', '✓' => '+', '✗' => 'x', '·' | '…' => '.', '█' => '#', '↵' => '/', '↑' => '^', '↓' => 'v', c => c }
}

pub struct Grid { pub spots: Vec<(usize, usize, usize, usize, bool, crate::app::Spot)>, pub w: usize, pub h: usize, pub cells: Vec<Cell>, was: Vec<Cell> }
impl Grid {
    pub fn new(w: usize, h: usize) -> Grid { Grid { spots: vec![], w, h, cells: vec![EMPTY; w * h], was: vec![] } }
    pub fn clear(&mut self) { self.cells.fill(EMPTY); self.spots.clear() }
    /// The next `flush` writes everything anew
    pub fn forget(&mut self) { self.was.clear() }
    pub fn at(&mut self, r: usize, c: usize) -> Option<&mut Cell> { if r < self.h && c < self.w { Some(&mut self.cells[r * self.w + c]) } else { None } }
    /// Writes `t` from `c` on and never over `end`; gives the place behind it
    pub fn put(&mut self, r: usize, c: usize, end: usize, t: &str, fg: C, bold: bool) -> usize {
        let (mut x, end) = (c, end.min(self.w));
        if r >= self.h { return c }
        for ch in t.chars() {
            let ch = harmless(ch); let n = wide(ch);
            if n == 0 { if x > c { let i = r * self.w + x - 1; let i = if self.cells[i].ch == REST && i > 0 { i - 1 } else { i }; self.cells[i].mark = ch } continue }
            if x + n > end { break }
            let i = r * self.w + x;
            for k in 0..n { let q = &mut self.cells[i + k]; q.ch = if k == 0 { ch } else { REST }; q.mark = '\0'; q.fg = fg; q.bold = bold }
            x += n;
        }
        x
    }
    pub fn bar(&mut self, r: usize, c: usize, end: usize, bg: C) { for x in c..end.min(self.w) { if let Some(q) = self.at(r, x) { q.bg = bg } } }
    /// Words on a ground of their own
    pub fn tag(&mut self, r: usize, c: usize, end: usize, t: &str, fg: C, bg: C, bold: bool) -> usize { let e = self.put(r, c, end, t, fg, bold); self.bar(r, c, e, bg); e }
    pub fn wipe(&mut self, r: usize, c: usize, end: usize, bg: C) { for x in c..end.min(self.w) { if let Some(q) = self.at(r, x) { *q = Cell { bg, ..EMPTY } } } }
    /// What has to be written so that the terminal shows this grid
    pub fn flush(&mut self, k: &Look, cursor: Option<(usize, usize)>) -> String {
        let mut o = String::from("\x1b[?2026h\x1b[?25l"); let all = self.was.len() != self.cells.len(); let mut pen: Option<Cell> = None;
        if all { o.push_str("\x1b[0m\x1b[2J") }
        for r in 0..self.h {
            let mut here = usize::MAX;
            for c in 0..self.w {
                let i = r * self.w + c; let q = self.cells[i];
                if !all && self.was[i] == q { continue }
                if q.ch == REST { continue }
                if here != c { let _ = write!(o, "\x1b[{};{}H", r + 1, c + 1); }
                let same = pen.is_some_and(|p| p.fg == q.fg && p.bg == q.bg && p.bold == q.bold && p.under == q.under);
                if !same { style(&mut o, &q, k); pen = Some(q) }
                o.push(if k.ascii { ascii(q.ch) } else { q.ch }); if q.mark != '\0' && !k.ascii { o.push(q.mark) }
                here = c + wide(q.ch);
            }
        }
        o.push_str("\x1b[0m");
        if let Some((r, c)) = cursor { let _ = write!(o, "\x1b[{};{}H\x1b[?25h", r + 1, c + 1); }
        o.push_str("\x1b[?2026l"); self.was = self.cells.clone(); o
    }
}
fn style(o: &mut String, q: &Cell, k: &Look) {
    o.push_str("\x1b[0"); if q.bold { o.push_str(";1") }
    match k.depth {
        Depth::None => { if matches!(q.bg, C::Main | C::Sel | C::Ink) { o.push_str(";7") } if q.fg == C::Dim { o.push_str(";2") } }
        Depth::Full => { let (f, b) = (k.colour(q.fg), k.colour(q.bg)); let _ = write!(o, ";38;2;{};{};{};48;2;{};{};{}", f >> 16, f >> 8 & 255, f & 255, b >> 16, b >> 8 & 255, b & 255); }
        Depth::C256 => { let _ = write!(o, ";38;5;{};48;5;{}", near(k.colour(q.fg)), near(k.colour(q.bg))); }
    }
    o.push('m');
    if q.under && k.rows && k.depth == Depth::Full && !k.ascii { let g = k.colour(C::Grid); let _ = write!(o, "\x1b[4m\x1b[58:2::{}:{}:{}m", g >> 16, g >> 8 & 255, g & 255); }
}
/// The nearest of the 256 colours
fn near(rgb: u32) -> u32 {
    let p = [(rgb >> 16) as i32, (rgb >> 8 & 255) as i32, (rgb & 255) as i32]; let step = |i: i32| if i == 0 { 0 } else { 55 + 40 * i };
    let q = p.map(|v| (0..6).min_by_key(|&i| (step(i) - v).abs()).unwrap()); let far = |a: [i32; 3]| (0..3).map(|i| (a[i] - p[i]).pow(2)).sum::<i32>();
    let g = ((p[0] + p[1] + p[2]) / 3 - 8).clamp(0, 230) / 10; let gv = 8 + 10 * g;
    if far([gv; 3]) < far(q.map(step)) { 232 + g as u32 } else { (16 + 36 * q[0] + 6 * q[1] + q[2]) as u32 }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn commands_in_text_stay_text() {
        let mut g = Grid::new(20, 1); g.put(0, 0, 20, "a\x1b[31mb\u{202E}c\x07", C::Ink, false);
        let k = Look { dark: true, blind: false, depth: Depth::None, ascii: false, rows: true, columns: true };
        let o = g.flush(&k, None); assert!(!o.contains("\x1b[31m") && !o.contains('\u{202E}') && !o.contains('\x07'));
    }
    #[test]
    fn wide_characters() { assert_eq!(width("東京"), 4); assert_eq!(width("e\u{301}"), 1); assert_eq!(cut("東京都庁", 5), "東.."); let mut g = Grid::new(3, 1); assert_eq!(g.put(0, 0, 3, "東京", C::Ink, false), 2); }
    #[test]
    fn only_changes() {
        let k = Look { dark: true, blind: false, depth: Depth::Full, ascii: false, rows: true, columns: true };
        let mut g = Grid::new(10, 2); g.flush(&k, None); g.clear(); g.put(1, 3, 10, "x", C::Ink, false); let o = g.flush(&k, None); assert!(o.contains("\x1b[2;4H") && o.matches('H').count() == 1);
    }
}
