//! Text that somebody types: one line, or several.
use crate::keys::{Code, Key};
#[derive(Default, Clone)]
pub struct Edit { pub t: Vec<char>, pub at: usize, pub many: bool,
    /// what is typed here is never put aside for Ctrl+Y
    pub secret: bool, pub old: Vec<(Vec<char>, usize)>, pub new: Vec<(Vec<char>, usize)>, pub word: bool }
thread_local!(static CUT: std::cell::RefCell<String> = const { std::cell::RefCell::new(String::new()) });
impl Edit {
    pub fn new(t: &str) -> Edit { let t: Vec<char> = t.chars().collect(); Edit { at: t.len(), t, ..Default::default() } }
    pub fn lines(t: &str) -> Edit { Edit { many: true, at: 0, ..Edit::new(t) } }
    pub fn text(&self) -> String { self.t.iter().collect() }
    /// Puts a text in, as one step that can be taken back
    pub fn put(&mut self, s: &str) { self.keep(); self.ins(s) }
    fn keep(&mut self) { if self.old.len() > 500 { self.old.remove(0); } self.old.push((self.t.clone(), self.at)); self.new.clear(); self.word = false }
    fn cut(&mut self, a: usize, z: usize) { let c: String = self.t.drain(a..z).collect(); if !self.secret && !c.is_empty() { CUT.with(|x| *x.borrow_mut() = c) } self.at = a }
    fn ins(&mut self, s: &str) { for c in s.chars() { let c = if c == '\n' && !self.many { ' ' } else { c }; if c == '\n' || c == '\t' || !c.is_control() { self.t.insert(self.at, c); self.at += 1 } } }
    fn start(&self) -> usize { self.t[..self.at].iter().rposition(|c| *c == '\n').map_or(0, |i| i + 1) }
    fn stop(&self) -> usize { self.t[self.at..].iter().position(|c| *c == '\n').map_or(self.t.len(), |i| self.at + i) }
    /// line and column of the cursor
    pub fn place(&self) -> (usize, usize) { (self.t[..self.at].iter().filter(|c| **c == '\n').count(), self.at - self.start()) }
    /// The cursor goes where somebody clicked: `col` places behind character `from` of a line
    pub fn aim(&mut self, line: usize, from: usize, col: usize, secret: bool) {
        let mut i = 0; for _ in 0..line { match self.t[i..].iter().position(|c| *c == '\n') { Some(k) => i += k + 1, None => break } } let mut w = 0;
        let end = self.t[i..].iter().position(|c| *c == '\n').map_or(self.t.len(), |k| i + k); i = (i + from).min(end);
        while i < end { let n = if secret { 1 } else { crate::grid::width(&self.t[i].to_string()) }; if w + n > col { break } w += n; i += 1 } self.at = i
    }
    fn word(&self, on: bool) -> usize { let mut i = self.at; if on { while i < self.t.len() && !self.t[i].is_alphanumeric() { i += 1 } while i < self.t.len() && self.t[i].is_alphanumeric() { i += 1 } } else { while i > 0 && !self.t[i - 1].is_alphanumeric() { i -= 1 } while i > 0 && self.t[i - 1].is_alphanumeric() { i -= 1 } } i }
    /// Is the key one of these? Then it is done
    pub fn key(&mut self, k: Key) -> bool {
        match (k.code, k.ctrl, k.alt) {
            (Code::Char('z'), true, _) | (Code::Char('u'), false, true) => { if let Some(x) = self.old.pop() { self.new.push((std::mem::replace(&mut self.t, x.0), std::mem::replace(&mut self.at, x.1))) } self.word = false; return true }
            (Code::Char('e'), false, true) => { if let Some(x) = self.new.pop() { self.old.push((std::mem::replace(&mut self.t, x.0), std::mem::replace(&mut self.at, x.1))) } self.word = false; return true }
            (Code::Char('y'), true, _) => { let c = CUT.with(|x| x.borrow().clone()); if !c.is_empty() { self.put(&c) } return true }
            _ => {}
        }
        // letters of one word are one step
        let was = (self.t.clone(), self.at); let done = self.act(k); let letter = matches!(k.code, Code::Char(c) if !c.is_whitespace()) && !k.ctrl && !k.alt;
        if self.t != was.0 { if !(letter && self.word) { if self.old.len() > 500 { self.old.remove(0); } self.old.push(was) } self.new.clear(); self.word = letter } else { self.word = false }
        done
    }
    fn act(&mut self, k: Key) -> bool {
        match (k.code, k.ctrl, k.alt) {
            (Code::Char(c), false, false) => self.ins(&c.to_string()),
            (Code::Enter, _, _) if self.many => { let s = self.start(); let ind: String = self.t[s..self.at].iter().take_while(|c| **c == ' ').collect(); self.ins("\n"); self.ins(&ind) }
            (Code::Left, false, false) => self.at = self.at.saturating_sub(1), (Code::Right, false, false) => self.at = (self.at + 1).min(self.t.len()),
            (Code::Left, ..) | (Code::Char('b'), false, true) => self.at = self.word(false), (Code::Right, ..) | (Code::Char('f'), false, true) => self.at = self.word(true),
            (Code::Home, false, _) | (Code::Char('a'), true, _) => self.at = self.start(), (Code::End, false, _) | (Code::Char('e'), true, _) => self.at = self.stop(), (Code::Home, true, _) => self.at = 0, (Code::End, true, _) => self.at = self.t.len(),
            (Code::Up | Code::Down, false, false) if self.many => { let (l, c) = self.place(); let n = self.t.iter().filter(|c| **c == '\n').count(); let to = if k.code == Code::Up { if l == 0 { return false } l - 1 } else { if l == n { return false } l + 1 }; let mut i = 0; for _ in 0..to { i += self.t[i..].iter().position(|c| *c == '\n').unwrap_or(0) + 1 } self.at = i; self.at = (i + c).min(self.stop()) }
            (Code::Back, false, false) => if self.at > 0 { self.at -= 1; self.t.remove(self.at); }, (Code::Back, ..) | (Code::Char('w'), true, _) => { let i = self.word(false); self.cut(i, self.at) }
            (Code::Del, ..) => if self.at < self.t.len() { self.t.remove(self.at); }, (Code::Char('u'), true, _) => { let i = self.start(); self.cut(i, self.at) } (Code::Char('k'), true, _) => { let e = self.stop(); self.cut(self.at, e) }
            _ => return false,
        }
        true
    }
}
#[cfg(test)]
mod tests {
    use super::*; use crate::keys::key;
    #[test]
    fn a_click() { let mut e = Edit::lines("abc\nd四f"); e.aim(0, 0, 1, false); assert_eq!(e.at, 1); e.put("x"); assert_eq!(e.text(), "axbc\nd四f"); e.aim(1, 0, 2, false); assert_eq!(e.place(), (1, 1)); e.aim(1, 0, 3, false); assert_eq!(e.place(), (1, 2)); e.aim(0, 0, 99, false); assert_eq!(e.at, 4); e.aim(9, 0, 99, false); assert_eq!(e.at, e.t.len()); e.key(key(Code::Back)); assert_eq!(e.text(), "axbc\nd四") }
    #[test]
    fn undo_and_cut() {
        let c = |x| Key { ctrl: true, ..key(Code::Char(x)) }; let a = |x| Key { alt: true, ..key(Code::Char(x)) }; let mut e = Edit::new(""); for x in "one two".chars() { e.key(key(Code::Char(x))); }
        e.key(c('w')); assert_eq!(e.text(), "one "); e.key(c('z')); assert_eq!(e.text(), "one two"); e.key(c('z')); assert_eq!(e.text(), "one "); e.key(a('e')); assert_eq!(e.text(), "one two"); e.key(c('u')); assert_eq!(e.text(), ""); e.key(c('y')); assert_eq!(e.text(), "one two"); for _ in 0..9 { e.key(c('z')); } assert_eq!(e.text(), "");
        let mut p = Edit { secret: true, ..Edit::new("hidden") }; p.key(c('u')); e.key(c('y')); assert_eq!(e.text(), "one two")
    }
    #[test]
    fn typing() { let mut e = Edit::lines("ab\n  cd"); e.at = 7; e.key(key(Code::Enter)); assert_eq!(e.text(), "ab\n  cd\n  "); e.key(key(Code::Up)); assert_eq!(e.place(), (1, 2)); e.key(Key { ctrl: true, ..key(Code::Char('u')) }); assert_eq!(e.text(), "ab\ncd\n  "); let mut o = Edit::new("a b"); o.put("x\ny"); assert_eq!(o.text(), "a bx y"); o.key(Key { ctrl: true, ..key(Code::Char('w')) }); assert_eq!(o.text(), "a bx "); }
}
