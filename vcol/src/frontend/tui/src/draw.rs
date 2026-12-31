//! Puts everything on the grid: the frame, the left side, tables, windows.
use crate::app::{Spot, RUNS, App, Focus, Hit, JobState, Mode, Over, Sort};
use crate::edit::Edit;
use crate::gate;
use crate::grid::{cut, width, Grid, C};
use crate::help;
use crate::query::KINDS;
use crate::view::{self, many, plural, tabs, Kind, Look, Tbl, B};

#[derive(Clone, Copy)]
struct Box4 { r: usize, c: usize, end: usize, bottom: usize }                          // bottom and end: the first ones outside
type Hits = Vec<(usize, usize, usize, usize, Hit)>;

fn border(g: &mut Grid, b: Box4) { for c in b.c..b.end { let x = |t: &str| t.to_string(); let (a, z) = if c == b.c { (x("┌"), x("└")) } else if c + 1 == b.end { (x("┐"), x("┘")) } else { (x("─"), x("─")) }; g.put(b.r, c, b.end, &a, C::Line, false); g.put(b.bottom - 1, c, b.end, &z, C::Line, false); } for r in b.r + 1..b.bottom - 1 { g.put(r, b.c, b.end, "│", C::Line, false); g.put(r, b.end - 1, b.end, "│", C::Line, false); } }
fn across(g: &mut Grid, r: usize, c: usize, end: usize) { for x in c..end { let t = if x == c { "├" } else if x + 1 == end { "┤" } else { "─" }; g.put(r, x, end, t, C::Line, false); } }
fn spans(g: &mut Grid, r: usize, c: usize, end: usize, l: &[view::Span]) -> usize { let mut x = c; for (t, f) in l { x = match f { C::OnGone => g.tag(r, x, end, t, C::OnGone, C::Gone, false), C::OnAdded => g.tag(r, x, end, t, C::OnAdded, C::Added, false), f => g.put(r, x, end, t, *f, false) } } x }
fn typing(g: &mut Grid, r: usize, c: usize, end: usize, e: &Edit, on: bool, secret: bool, f: C, bg: C, spot: Spot) -> Option<(usize, usize)> {
    g.wipe(r, c, end, bg); let room = end.saturating_sub(c + 2).max(1); let w = |a: &[char]| width(&a.iter().collect::<String>()); let mut from = 0; while w(&e.t[from..e.at]) > room { from += 1 } g.spots.push((r, c + 1, end, from, secret, spot));
    let t: String = if secret { "*".repeat(e.t.len() - from) } else { e.t[from..].iter().collect() }; g.put(r, c + 1, end, &t, f, false); if on { let x = c + 1 + if secret { e.at - from } else { w(&e.t[from..e.at]) }; Some((r, x.min(end - 1))) } else { None }
}
/// Widths of columns: as wide as needed, the widest give first. `left`: so many columns are not shown
fn widths(t: &Tbl, room: usize, left: usize, from: usize, to: usize) -> Vec<(usize, usize)> {
    let n = t.heads.len(); let mut w: Vec<usize> = (0..n).map(|i| width(&t.heads[i].0).max(t.rows[from.min(t.rows.len())..to.min(t.rows.len())].iter().map(|r| r.cells.get(i).map_or(0, |c| width(&c.0).min(200))).max().unwrap_or(0)).max(1)).collect(); let pad = 3;
    let mut on: Vec<usize> = (0..n).skip(left.min(n.saturating_sub(1))).collect(); let sum = |w: &[usize], on: &[usize]| on.iter().map(|i| w[*i] + pad).sum::<usize>();
    loop { if sum(&w, &on) <= room { break } let Some(&big) = on.iter().max_by_key(|i| w[**i]) else { break }; let over = sum(&w, &on) - room; let next = on.iter().filter(|i| **i != big).map(|i| w[*i]).max().unwrap_or(0).max(12); if w[big] > 12 && w[big] > next { w[big] -= over.min(w[big] - next.min(w[big] - 1)) } else if w[big] > 12 { w[big] -= 1 } else if on.len() > 1 { on.pop(); } else { w[big] = room.saturating_sub(pad).max(1); break } }
    on.into_iter().map(|i| (i, w[i])).collect()
}
#[allow(clippy::too_many_arguments)]
fn table(g: &mut Grid, b: Box4, t: &Tbl, cur: Option<usize>, top: usize, left: usize, lines: bool, chosen: &dyn Fn(usize) -> bool, cell: Option<usize>) -> Vec<(usize, usize, usize, usize)> {
    let room = b.end.saturating_sub(b.c); let h = b.bottom.saturating_sub(b.r + 1); let cols = widths(t, room, left, top, top + h); let mut hits = vec![]; let stop = (b.c + cols.iter().map(|x| x.1 + 3).sum::<usize>()).min(b.end); let mut x = b.c;
    for (i, w) in &cols { let (n, right) = &t.heads[*i]; let n = cut(n, *w); let c = if *right { x + 1 + w - width(&n) } else { x + 1 }; g.put(b.r, c, b.end, &n, C::Mid, true); x += w + 3 }
    for k in 0..h {
        let Some(row) = t.rows.get(top + k) else { break }; let r = b.r + 1 + k; let on = cur == Some(top + k); if on { g.bar(r, b.c, stop, C::Sel) } let mut x = b.c; if chosen(top + k) { g.put(r, b.c, b.end, "✓", C::Good, true); }
        for (i, w) in &cols { if let Some((s, f)) = row.cells.get(*i) { let s = cut(s, *w); let c = if t.heads[*i].1 { x + 1 + w - width(&s) } else { x + 1 }; if on && cell == Some(*i) { g.bar(r, x, x + w + 2, C::Main); g.put(r, c, b.end, &s, C::OnMain, true); } else { g.put(r, c, b.end, &s, *f, on && *i == 0); } } hits.push((r, *i, x, x + w + 2)); x += w + 3 }
    }
    let n = (t.rows.len().saturating_sub(top)).min(h);
    for r in b.r..b.r + 1 + n { if lines { let mut x = b.c; for (_, w) in &cols { x += w + 3; if x - 1 < b.end { g.put(r, x - 1, b.end, "│", C::Grid, false); } } } for c in b.c..stop { if let Some(q) = g.at(r, c) { q.under = true } } }
    if t.rows.is_empty() && !t.none.is_empty() { g.put(b.r + 1, b.c + 1, b.end, &t.none, C::Dim, false); }
    hits
}
/// Headings, lines and tables, one below the other. Tables share the room that the rest leaves
#[allow(clippy::too_many_arguments)]
fn blocks(g: &mut Grid, b: Box4, l: &[B], cur: &[usize], tops: &mut [usize], part: Option<usize>, left: usize, lines: bool, hits: &mut Hits, chosen: &dyn Fn(usize) -> bool) {
    // lines that are too long go on in the next one
    let room = b.end.saturating_sub(b.c + 2).max(8); let mut long = vec![]; let l = if l.iter().any(|x| matches!(x, B::L(s) if s.iter().map(|y| width(&y.0)).sum::<usize>() > room)) { for x in l.iter().take(2000) { match x { B::L(s) if s.iter().map(|y| width(&y.0)).sum::<usize>() > room => long.extend(fold(s, room).into_iter().map(B::L)), x => long.push(x.clone()) } } &long[..] } else { l };
    let h = b.bottom.saturating_sub(b.r); let need: Vec<usize> = l.iter().filter_map(|x| if let B::T(t) = x { Some(t.rows.len().max(1) + 1 + if t.title.is_empty() { 0 } else { 2 }) } else { None }).collect(); let fixed = l.len() - need.len(); let mut room = h.saturating_sub(fixed.min(h / 2)); let mut give = vec![0; need.len()]; let mut order: Vec<usize> = (0..need.len()).collect(); order.sort_by_key(|i| need[*i]);
    for (k, i) in order.iter().enumerate() { let share = room / (need.len() - k); give[*i] = need[*i].min(share.max(3)); room = room.saturating_sub(give[*i]) }
    let (mut r, mut k) = (b.r, 0);
    for x in l {
        if r >= b.bottom { break }
        match x {
            B::H(t) => { g.put(r, b.c + 1, b.end, t, C::Mid, true); r += 1 } B::L(s) => { spans(g, r, b.c + 1, b.end, s); r += 1 }
            B::T(t) => { let mut n = give[k]; if !t.title.is_empty() { r += 1; if r < b.bottom { g.put(r, b.c + 1, b.end, &t.title, C::Mid, true); } r += 1; n = n.saturating_sub(2) } let bottom = (r + n).min(b.bottom); let seen = bottom.saturating_sub(r + 1).max(1); let c = cur.get(k).copied().unwrap_or(0); if let Some(top) = tops.get_mut(k) { if c < *top { *top = c } if c >= *top + seen { *top = c + 1 - seen } *top = (*top).min(t.rows.len().saturating_sub(seen)) }
                let top = tops.get(k).copied().unwrap_or(0); if r < b.bottom { let part_on = part == Some(k); for (y, _, a, z) in table(g, Box4 { r, bottom, ..b }, t, if part_on && !t.rows.is_empty() { Some(c) } else { None }, top, left, lines, &|i| k == 0 && chosen(i), None) { hits.push((y, 0, a, z + 1, Hit::Row(k, top + y - r - 1))); } } r = bottom; k += 1 }
        }
    }
}

impl App {
    pub fn draw(&mut self) -> String {
        let (w, h) = (self.grid.w, self.grid.h); let mut g = std::mem::replace(&mut self.grid, Grid::new(0, 0)); g.clear(); let mut hits: Hits = vec![]; self.cursor = None;
        if w < 30 || h < 8 { g.put(0, 0, w, "too small", C::Warn, true); } else if self.views.is_empty() { g.put(h / 2, 2, w, "reading ..", C::Dim, false); } else { self.all(&mut g, w, h, &mut hits) }
        let o = g.flush(&self.look, self.cursor); self.grid = g; self.hits = hits; self.dirty = false; o + &std::mem::take(&mut self.said_to_terminal)
    }
    fn all(&mut self, g: &mut Grid, w: usize, h: usize, hits: &mut Hits) {
        let small = w < 80 || h < 24; let v = self.v(); let t = tabs(v.kind); let side = self.side_open() && !small; let lines = self.look.columns;
        // the path above
        g.bar(0, 0, w, C::Pale); let mut c = g.put(0, 1, w, "vcol", C::Ink, true) + 2; let mut path: Vec<String> = match v.kind { Kind::Network => vec!["network".into()], Kind::Jobs => vec!["jobs".into()], Kind::Addons => vec!["add-ons".into()], Kind::Keys => vec!["help and settings".into()], _ => { let p = if v.path.is_empty() || v.path == "." { std::env::current_dir().map(|x| x.to_string_lossy().into_owned()).unwrap_or(".".into()) } else { v.path.clone() }; let home = std::env::var("HOME").unwrap_or_default(); vec![if !home.is_empty() && p.starts_with(&home) { format!("~{}", &p[home.len()..]) } else { p }] } };
        for k in ["branch", "db", "table", "dir"] { if !v.var(k).is_empty() && !(k == "db" && v.kind != Kind::Db) { path.push(v.var(k).into()) } } if v.kind == Kind::Safety { path.push("safety".into()) } if !v.rows.before.is_empty() { path.push(format!("before {}", v.rows.before)) }
        let facts = match t[v.tab].look { Look::Rows => self.row_facts(), Look::Query => format!("{}{}", KINDS[v.query.kind], if v.query.all { " · all or nothing" } else { "" }), _ => v.state().map(|x| x.page.facts.clone()).unwrap_or_default() }; let fw = width(&facts);
        let room = w.saturating_sub(fw + 4); let n = path.len(); for (i, p) in path.iter().enumerate() { c = g.put(0, c, room, p, if i + 1 == n { C::Table } else { C::Mid }, i + 1 == n); if i + 1 < n { c = g.put(0, c, room, " › ", C::Dim, false) } } if fw + 2 < w { g.put(0, w - 1 - fw, w, &facts, C::Dim, false); }
        // the frame
        let bars = self.bar_lines(w, h); let keys_r = h - bars; let (mode_r, bottom) = (keys_r - 1, keys_r - 1); let line_r = if small { bottom - 1 } else { bottom - 2 }; let sep2 = line_r - 1;
        // what was said last takes room only when there is something
        let last_rows = if self.asked.is_none() && self.last.is_none() { 0 } else if small { 1 } else { 3 }; let sep1 = if last_rows == 0 { sep2 } else { sep2 - last_rows - 1 };
        if !small { border(g, Box4 { r: 1, c: 0, end: w, bottom }); across(g, 3, 0, w); across(g, sep1, 0, w); across(g, sep2, 0, w) } else { for r in [sep1, sep2] { for x in 0..w { g.put(r, x, w, "─", C::Line, false); } } }
        let sw = if side { (w / 5).clamp(29, 44) } else { 0 }; let (l, e) = if small { (0, w) } else { (sw + 1, w - 1) };
        if side { for r in 3..=sep1 { g.put(r, sw, w, if r == 3 { "┬" } else if r == sep1 { "┴" } else { "│" }, C::Line, false); } g.put(3, 2, sw - 1, &format!(" {} ", cut(view::side_title(v), sw - 6)), C::Mid, self.focus == Focus::Side); }
        self.strip(g, w, small, hits); let top = if small { 2 } else { 4 };
        let main = Box4 { r: top, c: l, end: e, bottom: sep1 }; let high = main.bottom - main.r; self.tall(high); if side { self.left(g, Box4 { r: top, c: 1, end: sw, bottom: sep1 }, hits) }
        match self.tab().look { Look::Rows => self.rows(g, main, lines, hits), Look::Query => self.query(g, main, lines), Look::Page => self.page(g, main, lines, hits) }
        if last_rows > 0 { self.last(g, sep1, last_rows, if small { 0 } else { 2 }, w - if small { 0 } else { 2 }, small, hits) }
        // the line for commands
        let x = if small { 1 } else { 2 }; g.put(line_r, x, w, "›", C::Command, true); let on = self.focus == Focus::Line && self.over.is_empty() && self.asked.is_none(); let p = typing(g, line_r, x + 1, w - 2, &self.line, on, false, C::Ink, C::Bg, Spot::Line); if on { self.cursor = p; if let (Some((_, c)), Some(t)) = (p, self.hint()) { g.put(line_r, c, w - 2, &cut(&t, (w - 2).saturating_sub(c)), C::Dim, false); } } if self.line.t.is_empty() { g.put(line_r, x + 4, w - 2, if on { "a command, or / for the list of all" } else { "click here or press : to type a command" }, C::Dim, false); } hits.push((line_r, 0, x, w - 2, Hit::Line));
        // the mode, always in words
        let (b, f, n, say) = match self.mode { Mode::Look => (C::GoodBg, C::Good, "○ Look only", "nothing can be changed"), Mode::Ask => (C::WarnBg, C::Warn, "● Ask first", "changes are shown before they are done"), Mode::Change => (C::BadBg, C::Bad, "◆ Change", "changes are done at once") }; g.bar(mode_r, 0, w, b); let c = g.put(mode_r, 1, w, n, f, true); if !small { g.put(mode_r, c + 2, w, say, C::Mid, false); } hits.push((mode_r, 0, 0, c, Hit::Mode));
        let job = self.jobs.iter().find(|j| j.state == JobState::Runs).map(|j| { let n = self.runs(); format!("{}  {}{} s{}", cut(&self.shown(&j.change.args), 34), self.far(j.id).map(|x| x + "  ").unwrap_or_default(), j.since.elapsed().as_secs(), if n > 1 { format!("  +{}", n - 1) } else { String::new() }) }).unwrap_or(if let Some(x) = self.read_far() { format!("{x}, Esc stops") } else if self.reading() { "reading, Esc stops".into() } else { String::new() }); let jw = width(&job); if jw + 40 < w { g.put(mode_r, w - 1 - jw, w, &job, C::Mid, false); }
        for i in 0..self.over.len() { let top = i + 1 == self.over.len(); if top || matches!(self.over[i], Over::Form(_)) { self.window(g, i, w, keys_r, top, hits) } }
        for (y, a, z, k) in self.bar(g, keys_r, w, bars) { hits.push((y, 0, a, z, Hit::Bar(k))) }
    }
    /// The tabs in a panel of their own: all cells equally wide, together as wide as the terminal, the names in the middle.
    /// Is there no room for all, those around the open one are shown, and arrows say on which side there are more
    fn strip(&self, g: &mut Grid, w: usize, small: bool, hits: &mut Hits) {
        let (t, at) = (tabs(self.v().kind), self.v().tab); let up = self.focus == Focus::Tabs && self.over.is_empty() && self.asked.is_none(); let label = |i: usize| if t.len() > 1 { format!("{} {}", i + 1, t[i].name) } else { t[i].name.to_string() };
        let need = (0..t.len()).map(|i| width(&label(i))).max().unwrap_or(1) + 3; let n = ((w - 1) / need).clamp(1, t.len()); let from = (at + 1).saturating_sub(n).max(at.saturating_sub(n / 2)).min(t.len() - n);
        for k in 0..n {
            // the walls stand at k/n of the width: the cells differ by one place at most
            let (a, z) = (k * (w - 1) / n, (k + 1) * (w - 1) / n); let i = from + k; let on = i == at; let name = cut(&label(i), z - a - 1); let x = a + 1 + (z - a - 1 - width(&name)) / 2;
            if on { g.bar(1 + !small as usize, a + 1, z, C::Main) } let r = 1 + !small as usize; g.put(r, x, z, &name, if on { C::OnMain } else { C::Mid }, on); hits.push((r, 0, a + 1, z, Hit::Tab(i)));
            if on && up && z - a > width(&name) + 4 { g.put(r, x - 2, z, "◂", C::OnMain, true); g.put(r, x + width(&name) + 1, z, "▸", C::OnMain, true); }
            if k > 0 { g.put(r, a, w, "│", C::Line, false); if !small { g.put(1, a, w, "┬", C::Line, false); let under = g.at(3, a).map_or(' ', |q| q.ch); if under == '─' || under == '┬' { g.put(3, a, w, if under == '─' { "┴" } else { "┼" }, C::Line, false); } } }
        }
        let r = 1 + !small as usize; if from > 0 { g.put(r, 1, w, "◂", if at == from { C::OnMain } else { C::Warn }, true); } if from + n < t.len() { g.put(r, w - 2, w, "▸", if at + 1 == from + n { C::OnMain } else { C::Warn }, true); }
    }
    fn row_facts(&self) -> String { let r = &self.v().rows; if r.wait.is_some() && r.rows.is_empty() { return "reading ..".into() } if !r.error.is_empty() { return String::new() } let c = plural(r.cols.len() as i64, "column"); match r.total { Some(n) => format!("{}{} · {c}", if r.only.is_empty() { "" } else { "fit: " }, plural(n, "row")), None => format!("more than {} rows · {c}", many(r.known())) } }
    fn left(&mut self, g: &mut Grid, b: Box4, hits: &mut Hits) {
        let h = b.bottom - b.r; let on = self.focus == Focus::Side; let v = self.vm(); if v.side_cur < v.side_top { v.side_top = v.side_cur } if v.side_cur >= v.side_top + h { v.side_top = v.side_cur + 1 - h }
        for (k, x) in v.side.iter().enumerate().skip(v.side_top).take(h) { let r = b.r + k - v.side_top; let here = k == v.side_cur; if here { g.bar(r, b.c, b.end, if on { C::Main } else { C::Sel }) } let f = if here && on { C::OnMain } else { x.colour }; let rw = width(&x.right); let room = (b.end - b.c).saturating_sub(rw + 4 + 2 * x.deep); g.put(r, b.c + 1 + 2 * x.deep, b.end, &cut(&x.text, room), f, here); if rw + 2 < b.end { g.put(r, b.end - 1 - rw, b.end, &x.right, if here && on { C::OnMain } else { C::Dim }, false); } if !x.set.is_empty() || x.tab.is_some() { hits.push((r, 0, b.c, b.end, Hit::Side(k))) } }
    }
    fn page(&mut self, g: &mut Grid, b: Box4, lines: bool, hits: &mut Hits) {
        let v = self.vm(); let Some(st) = v.state_mut() else { return }; let two = b.end - b.c >= 88 && (!st.page.right.is_empty() || !st.detail.is_empty() || !st.of.is_empty()); let split = if two { b.c + (b.end - b.c) * 62 / 100 } else { b.end };
        let foot = b.bottom;
        let ch = std::mem::take(&mut st.chosen); let mut tops = std::mem::take(&mut st.top); blocks(g, Box4 { end: split, bottom: foot, ..b }, &st.page.left, &st.cur, &mut tops, Some(st.part), st.right, lines, hits, &|i| ch.contains(&i)); st.chosen = ch; st.top = tops;
        if two { for r in b.r..b.bottom { g.put(r, split, b.end, "│", C::Line, false); } let over = g.at(b.r - 1, split).map_or(' ', |q| q.ch); if over == '─' || over == '┴' { g.put(b.r - 1, split, b.end, if over == '─' { "┬" } else { "┼" }, C::Line, false); } g.put(b.bottom, split, b.end, "┴", C::Line, false); let l = if st.detail.is_empty() { &st.page.right } else { &st.detail }; blocks(g, Box4 { c: split + 1, ..b }, l, &[], &mut [], None, 0, lines, &mut vec![], &|_| false) }
        else if !st.page.right.is_empty() { let used: usize = st.page.left.iter().map(|x| if let B::T(t) = x { t.rows.len() + 2 } else { 1 }).sum(); if b.r + used + 2 < foot { blocks(g, Box4 { r: b.r + used + 1, bottom: foot - 1, ..b }, &st.page.right, &[], &mut [], None, 0, lines, &mut vec![], &|_| false) } }
    }
    fn rows(&mut self, g: &mut Grid, b: Box4, lines: bool, hits: &mut Hits) {
        let foot = b.bottom;
        let db = self.v().kind == Kind::Db && self.v().var("table").is_empty() && !self.v().side.is_empty(); let far = self.read_far(); let r = &mut self.vm().rows; let mut y = b.r;
        if !r.only.is_empty() || !r.sort.is_empty() || !r.before.is_empty() { let mut l = vec![]; if !r.before.is_empty() { l.push((format!("as it was before version {}   ", r.before), C::Warn)) } if !r.only.is_empty() { l.push(("where ".into(), C::Dim)); l.push((format!("{}   ", r.only), C::Text)) } if !r.sort.is_empty() { l.push(("sort ".into(), C::Dim)); l.push((r.sort.iter().map(|x| format!("{}{}", x.0, if x.1 { " (largest first)" } else { "" })).collect::<Vec<_>>().join(", "), C::Mid)) } spans(g, y, b.c + 1, b.end, &l); y += 1 }
        if !r.error.is_empty() { let e = r.error.clone(); g.put(y + 1, b.c + 1, b.end, e.strip_prefix("vcol ").unwrap_or(&e), C::Bad, false); g.put(y + 3, b.c + 1, b.end, if r.only.is_empty() { "Ctrl+L tries again." } else { "Esc takes the filter away, f changes it." }, C::Dim, false); return }
        if db { g.put(y + 1, b.c + 1, b.end, "There are no tables here yet: CREATE TABLE in the tab Query, or i in the list of files.", C::Mid, false); return }
        let h = foot.saturating_sub(y + 2).max(1) as i64; if r.cur < r.top { r.top = r.cur } if r.cur >= r.top + h { r.top = r.cur + 1 - h } if let Some(t) = r.total { r.top = r.top.min((t - h).max(0)) }
        if r.rows.is_empty() { if r.wait.is_some() || !r.read { g.put(y + 1, b.c + 1, b.end, &far.map_or("reading ..   Esc stops".into(), |x| format!("{x}   Esc stops")), C::Dim, false); } else if r.only.is_empty() { g.put(y + 1, b.c + 1, b.end, "There are no rows yet.", C::Ink, true); g.put(y + 3, b.c + 1, b.end, "i adds rows from a file, INSERT in the tab Query adds them by hand", C::Mid, false); } else { g.put(y + 1, b.c + 1, b.end, "No row fits.", C::Ink, true); g.put(y + 3, b.c + 1, b.end, "f changes the filter, Esc takes it away", C::Mid, false); } return }
        // only the part that is seen goes into the table; the column that is chosen is always in it
        let last = (r.top + h).min(r.known().max(r.top)); let seen: Vec<view::Row> = (r.top..last).map(|i| match r.at(i) { Some((n, w)) => view::Row { cells: std::iter::once((n.map(|n| many(n)).unwrap_or(many(i)), C::Dim)).chain(w.iter().map(view::value)).collect(), data: crate::json::J::Null }, None => view::Row { cells: vec![(many(i), C::Dim), ("..".into(), C::Dim)], data: crate::json::J::Null } }).collect();
        let right: Vec<bool> = (0..r.cols.len()).map(|c| r.rows.iter().take(300).map(|x| x.1.get(c)).flatten().filter(|v| !v.null()).all(|v| matches!(v, crate::json::J::Num(_)))).collect(); let make = |left: usize| Tbl { title: String::new(), none: String::new(), heads: std::iter::once(("#".to_string(), true)).chain(r.cols.iter().cloned().zip(right.iter().cloned()).skip(left)).collect(), rows: seen.iter().map(|x| view::Row { cells: x.cells.iter().take(1).chain(x.cells.iter().skip(1 + left)).cloned().collect(), data: crate::json::J::Null }).collect() };
        let area = Box4 { r: y, bottom: y + 1 + h as usize, ..b }; if r.col < r.left { r.left = r.col } let mut t = make(r.left); loop { let w = widths(&t, area.end - area.c, 0, 0, t.rows.len()); if w.iter().any(|x| x.0 == r.col - r.left + 1) || r.left >= r.col { break } r.left += 1; t = make(r.left) }
        let ch: Vec<bool> = (r.top..last).map(|i| r.at(i).and_then(|x| x.0).is_some_and(|n| r.chosen.contains(&n))).collect(); let hit = table(g, area, &t, Some((r.cur - r.top) as usize), 0, 0, lines, &|i| ch.get(i).copied().unwrap_or(false), Some(r.col - r.left + 1)); for (y2, c, a, z) in hit { if c > 0 { hits.push((y2, 0, a, z, Hit::Cell(r.top + (y2 - y - 1) as i64, c - 1 + r.left))) } }
        let shown = widths(&t, area.end - area.c, 0, 0, t.rows.len()).len() - 1; let mut s = format!("rows {}-{}{}", many(r.top), many(last - 1), r.total.map(|n| format!(" of {}", many(n))).unwrap_or(" of more".into())); if shown < r.cols.len() { s += &format!("   columns {}-{} of {}", r.left + 1, r.left + shown, r.cols.len()) } if !r.chosen.is_empty() { s += &format!("   {} chosen", r.chosen.len()) } let at = y + 1 + (last - r.top) as usize; if at < foot { g.put(at, b.c + 1, b.end, &s, C::Dim, false); }
    }
    fn query(&mut self, g: &mut Grid, b: Box4, lines: bool) {
        let main = self.focus == Focus::Main && self.over.is_empty() && self.asked.is_none(); let first = self.v().query.first(self.v()); let v = self.vm(); let q = &mut v.query; let mut c = b.c + 1; for (i, k) in KINDS.iter().enumerate() { let on = i == q.kind; let z = g.put(b.r, c, b.end, &format!(" {k} "), if on { C::OnMain } else { C::Mid }, on); if on { g.bar(b.r, c, z, C::Main) } c = z + 1 }
        let e = &q.text[q.kind]; let text = e.text(); let l: Vec<&str> = text.split('\n').collect(); let (cl, cc) = e.place(); let most = ((b.bottom - b.r) / 2).max(3); let n = l.len().min(most); let from = if cl >= n { cl + 1 - n } else { 0 }; let mut cursor = None;
        for (i, t) in l.iter().enumerate().skip(from).take(n) { let r = b.r + 1 + i - from; g.put(r, b.c + 1, b.end, &format!("{:>3}", i + 1), C::Dim, false); let x = b.c + 6; let room = b.end - x - 1; let skip = if i == cl { let mut s = 0; let ch: Vec<char> = t.chars().collect(); while width(&ch[s..cc.min(ch.len())].iter().collect::<String>()) >= room { s += 1 } s } else { 0 }; let t: String = t.chars().skip(skip).collect(); g.spots.push((r, x, b.end, skip, false, Spot::Query(i))); colour(g, r, x, b.end, &t, q.kind); if main && q.on == 0 && i == cl { let x = (x + width(&t.chars().take(cc - skip).collect::<String>())).min(b.end - 1); cursor = Some((r, x)) } }
        if text.is_empty() { let x = g.put(b.r + 1, b.c + 7, b.end, &first, C::Dim, false); g.put(b.r + 1, x + 3, b.end, "F5 runs it, → takes it", C::Dim, false); }
        let mut r = b.r + 1 + n; let vals = q.places(); if vals > 0 { q.values.resize(vals.max(q.values.len()), Edit::default()); let on = q.on; let mut x = b.c + 1; for i in 0..vals { if x + 28 > b.end { break } x = g.put(r, x, b.end, &format!("${}", i + 1), C::Variable, false) + 1; let p = typing(g, r, x, x + 20, &q.values[i], main && on == i + 1, false, C::Text, C::Sel, Spot::Value(i)); if p.is_some() { cursor = p } x += 22 } g.put(r, x, b.end, "a value, never part of the text", C::Dim, false); r += 1 }
        if r < b.bottom { for x in b.c..b.end { g.put(r, x, b.end, "─", C::Line, false); } g.put(r, b.c + 1, b.end, " Answer ", C::Mid, false); } r += 1; let area = Box4 { r, ..b };
        if q.wait.is_some() { g.put(r, b.c + 1, b.end, "it runs ..   Esc stops", C::Dim, false); } else if q.page.left.is_empty() { for (i, t) in q.said.lines().take(4).enumerate() { g.put(r + i, b.c + 1, b.end, t, C::Mid, false); } }
        else { let h = area.bottom.saturating_sub(area.r + 1).max(1); let is = matches!(q.page.left.first(), Some(B::T(_))); if q.cur < q.top { q.top = q.cur } if q.cur >= q.top + h { q.top = q.cur + 1 - h } let on = main && q.on > 2000; if is { let mut top = [q.top]; blocks(g, area, &q.page.left, &[q.cur], &mut top, if on { Some(0) } else { None }, q.right, lines, &mut vec![], &|_| false) } else { blocks(g, area, &q.page.left[q.top.min(q.page.left.len() - 1)..], &[], &mut [], None, 0, lines, &mut vec![], &|_| false) } }
        self.cursor = cursor
    }
    #[allow(clippy::too_many_arguments)]
    fn last(&self, g: &mut Grid, r: usize, n: usize, c: usize, end: usize, small: bool, hits: &mut Hits) {
        if !small { g.put(r, 2, end, " Last command ", C::Mid, false); }
        if let Some(a) = &self.asked { let (first, buttons) = if small { (r + 1, r + 1) } else { (r + 1, r + n) }; let mut x = g.put(first, c, end, "? ", C::Warn, true); if !small { x = g.put(first, x, end, "vcol ", C::Dim, false); command(g, first, x, end, &self.shown(&a.change.args)); if let Some(l) = a.lines.first() { spans(g, r + 2, c + 2, end, l); } x = c + 2 } for (i, (b, _)) in self.buttons().iter().enumerate() { let z = g.tag(buttons, x, end, &format!(" {b} "), if i == a.on { C::OnMain } else { C::Ink }, if i == a.on { C::Main } else { C::Sel }, i == a.on); hits.push((buttons, 0, x, z, Hit::Button(i))); x = z + 2 } return }
        let Some(l) = &self.last else { return }; let f = match l.sign { '✓' => C::Good, '✗' => C::Bad, '…' => C::Command, _ => C::Mid }; let ms = if l.ms > 0 { if l.ms < 1000 { format!("{} ms", l.ms) } else { format!("{:.1} s", l.ms as f64 / 1000.0) } } else { String::new() }; let mut x = g.put(r + 1, c, end, &l.sign.to_string(), f, true) + 1; let mut y = r + 1;
        if !l.args.is_empty() { x = g.put(y, x, end, "vcol ", C::Dim, false); let stop = end - width(&ms) - 1; command(g, y, x, stop, &cut(&self.shown(&l.args), stop.saturating_sub(x))); g.put(y, end - width(&ms), end, &ms, C::Dim, false); y += 1; x = c + 2 }
        let far = if l.sign == '…' && l.lines.first().is_some_and(|x| x.first().is_some_and(|x| x.0 == RUNS)) { self.jobs.iter().find(|j| j.state == JobState::Runs && j.change.args == l.args).and_then(|j| self.far(j.id)) } else { None }; let now = far.map(|x| vec![vec![view::s(x, C::Command)]]);
        for t in now.as_ref().unwrap_or(&l.lines).iter().flat_map(|t| fold(t, end.saturating_sub(c + 3).max(20))) { if y > r + n { break } spans(g, y, x, end, &t); y += 1; x = c + 2 }
    }
    fn window(&mut self, g: &mut Grid, i: usize, w: usize, h: usize, top: bool, hits: &mut Hits) {
        let lines = self.look.columns; let found = if let Over::Commands { find, .. } = &self.over[i] { self.found(&find.text()) } else { vec![] }; let shown = |a: &[String]| self.shown(a); let mut cursor = None;
        let place = |g: &mut Grid, iw: usize, ih: usize, title: &str| { let iw = iw.min(w); let ih = ih.min(h - 2).max(3); let b = Box4 { r: 1 + (h - 2 - ih) / 2, c: (w - iw) / 2, end: (w - iw) / 2 + iw, bottom: 1 + (h - 2 - ih) / 2 + ih }; for r in b.r..b.bottom { g.wipe(r, b.c, b.end, C::Pale) } border(g, b); g.put(b.r, b.c + 2, b.end - 2, &format!(" {} ", cut(title, iw.saturating_sub(8))), C::Mid, true); b };
        let feet = std::cell::RefCell::new(vec![]); let foot = |_: &mut Grid, _: Box4, k: &[(&str, &str)]| *feet.borrow_mut() = k.iter().map(|x| (x.0.to_string(), x.1.to_string())).collect::<Vec<_>>(); let mut tops: Option<(usize, usize)> = None;
        match &self.over[i] {
            Over::Commands { find, on } => {
                let b = place(g, w.saturating_sub(8).min(110), h - 4, "Commands"); let p = typing(g, b.r + 1, b.c + 3, b.end - 3, find, top, false, C::Ink, C::Sel, Spot::Find); g.put(b.r + 1, b.c + 1, b.end, "/", C::Command, true); if top { cursor = p } let room = (b.bottom - b.r).saturating_sub(5); let from = (on + 1).saturating_sub(room);
                if found.is_empty() { g.put(b.r + 3, b.c + 3, b.end, "No command says that. Other words?", C::Mid, false); }
                for (k, (n, t, gr)) in found.iter().enumerate().skip(from).take(room) { let r = b.r + 3 + k - from; if k == *on { g.bar(r, b.c + 1, b.end - 1, C::Sel) } g.put(r, b.c + 3, b.end, n, C::Command, k == *on); g.put(r, b.c + 20, b.end - 16, &cut(t, (b.end - 16).saturating_sub(b.c + 20)), C::Mid, false); g.put(r, b.end - 13, b.end - 1, gr, C::Dim, false); hits.push((r, 0, b.c, b.end, Hit::Item(k))) }
                foot(g, b, &[("Up Down", "choose"), ("Enter", "its form; or runs what is typed in full"), ("Esc", "close")])
            }
            Over::Search { title, all, find, on, .. } => {
                let l: Vec<&(String, String)> = all.iter().filter(|x| crate::past::fits(&x.0, &find.text())).collect(); let b = place(g, w.saturating_sub(8).min(110), (all.len() + 6).min(h - 4), title); let p = typing(g, b.r + 1, b.c + 3, b.end - 3, find, top, false, C::Ink, C::Sel, Spot::Find); if top { cursor = p } let room = (b.bottom - b.r).saturating_sub(4).max(1); let on = (*on).min(l.len().saturating_sub(1)); let from = (on + 1).saturating_sub(room);
                if l.is_empty() { g.put(b.r + 3, b.c + 3, b.end - 1, "Nothing has these letters.", C::Mid, false); } let side = l.iter().map(|x| width(&x.1)).max().unwrap_or(0).min((b.end - b.c) / 2); let a = l.iter().map(|x| width(x.0.lines().next().unwrap_or(""))).max().unwrap_or(0).min((b.end - b.c).saturating_sub(side + 8));
                for (k, x) in l.iter().enumerate().skip(from).take(room) { let r = b.r + 3 + k - from; if r + 1 >= b.bottom { break } if k == on { g.bar(r, b.c + 1, b.end - 1, C::Sel) } let more = x.0.contains('\n'); let t = x.0.lines().next().unwrap_or("").to_string() + if more { " .." } else { "" }; g.put(r, b.c + 3, b.end - 1, &cut(&t, a.max(10)), C::Ink, k == on); g.put(r, b.c + 5 + a.max(10), b.end - 1, &cut(&x.1, (b.end - 1).saturating_sub(b.c + 5 + a.max(10))), C::Dim, false); hits.push((r, 0, b.c, b.end, Hit::Item(k))) }
                foot(g, b, &[("Up Down", "choose"), ("Enter", "take it"), ("Esc", "close")])
            }
            Over::Pick { title, items, on, marks, go, .. } => {
                let a = items.iter().map(|x| width(&x.0).min(60)).max().unwrap_or(0) + 4 + if marks.is_some() { 4 } else { 0 }; let z = items.iter().map(|x| width(&x.1).min(80)).max().unwrap_or(0); let b = place(g, (a + z + 8).max(width(title) + 8).max(40), items.len() + 4, title); let room = (b.bottom - b.r).saturating_sub(4); let from = (on + 1).saturating_sub(room);
                for (k, x) in items.iter().enumerate().skip(from).take(room) { let r = b.r + 1 + k - from; if k == *on { g.bar(r, b.c + 1, b.end - 1, C::Sel) } let c = if let Some(m) = marks { g.put(r, b.c + 3, b.end, if m.get(k) == Some(&true) { "[x] " } else { "[ ] " }, C::Ink, false) } else { b.c + 3 }; g.put(r, c, b.end - 1, &cut(if x.0 == "\0" { "null" } else { x.0.lines().next().unwrap_or("") }, 60), if x.0 == "\0" { C::Dim } else { C::Ink }, k == *on); g.put(r, b.c + a + 2, b.end - 1, &x.1, C::Dim, false); hits.push((r, 0, b.c, b.end, Hit::Item(k))) }
                foot(g, b, if *go == "filter" { &[("Space", "choose"), ("Enter", "use it"), ("w", "write it"), ("x", "no filter")] } else if *go == "sort" { &[("Space", "up, down, not"), ("Enter", "use it"), ("Esc", "close")] } else { &[("Enter", "take it"), ("Esc", "close")] })
            }
            Over::With { title, fields, on, .. } => {
                let a = fields.iter().map(|f| width(&f.label)).max().unwrap_or(0).min(44); let room = h.saturating_sub(8).max(1); let b = place(g, (a + 60).clamp(60, 100), fields.len().min(room) + 5, title); let from = (on + 1).saturating_sub(room);
                for (k, f) in fields.iter().enumerate().skip(from).take(room) { let r = b.r + 2 + k - from; let o = k == *on; g.put(r, b.c + 3, b.c + 3 + a, &cut(&f.label, a), if o { C::Ink } else { C::Mid }, o); let x = b.c + a + 5; match &f.kind { Sort::Check => { g.spots.push((r, b.c + 3, b.end - 2, 0, false, Spot::With(k))); g.tag(r, x, b.end, if f.val.t.is_empty() { "[ ]" } else { "[x]" }, C::Ink, if o { C::Sel } else { C::Pale }, o); } Sort::Choice(c) => { let p = typing(g, r, x, b.end - 3, &f.val, o && top, false, C::Text, C::Sel, Spot::With(k)); if p.is_some() { cursor = p } if o { let t = format!("Space: {} choices", c.len()); let tw = width(&t); if width(&f.val.text()) + tw + 8 < b.end - x { g.put(r, b.end - 4 - tw, b.end - 3, &t, C::Dim, false); } } } s => { let p = typing(g, r, x, b.end - 3, &f.val, o && top, matches!(s, Sort::Secret), C::Text, C::Sel, Spot::With(k)); if p.is_some() { cursor = p } } } }
                foot(g, b, &[("Enter", "go on"), ("Tab", "next one"), ("Space", "on, off"), ("Left Right", "move in the text"), ("Esc", "leave it")])
            }
            Over::Text { title, ed, .. } => {
                let b = place(g, w.saturating_sub(8).min(120), h - 4, title); let t = ed.text(); let l: Vec<&str> = t.split('\n').collect(); let (cl, cc) = ed.place(); let room = (b.bottom - b.r).saturating_sub(4); let from = (cl + 1).saturating_sub(room); for (k, x) in l.iter().enumerate().skip(from).take(room) { let r = b.r + 1 + k - from; g.put(r, b.c + 2, b.end, &format!("{:>3}", k + 1), C::Dim, false); let mut e = Edit::new(x); e.at = if k == cl { cc } else { 0 }; let p = typing(g, r, b.c + 6, b.end - 2, &e, k == cl && top, false, C::Text, C::Pale, Spot::Text(k)); if p.is_some() { cursor = p } }
                foot(g, b, &[("F2", "save"), ("Enter", "new line"), ("Arrows", "move in the text"), ("Esc", "leave it as it was")])
            }
            Over::Show { title, left, cur, top: at, right } => {
                let b = place(g, w.saturating_sub(6), h - 4, title); let area = Box4 { r: b.r + 1, c: b.c + 1, end: b.end - 1, bottom: b.bottom - 2 }; let room = area.bottom - area.r;
                if let Some(k) = left.iter().position(|x| matches!(x, B::T(_))) { let mut t = [*at]; let c = [*cur]; blocks(g, area, &left[k..], &c, &mut t, Some(0), *right, lines, &mut vec![], &|_| false); tops = Some((t[0], *cur)) } else { let c = (*cur).min(left.len().saturating_sub(1)); let mut t = *at; if c < t { t = c } if c >= t + room { t = c + 1 - room } let from = t.min(left.len()); for (k, x) in left[from..].iter().take(room).enumerate() { if let B::L(l) = x { let l: Vec<view::Span> = l.iter().map(|(t, f)| (t.chars().skip(right * 20).collect(), *f)).collect(); spans(g, area.r + k, area.c + 1, area.end, &l); } } if left.len() > room { g.bar(area.r + c - t, area.c, area.c + 1, C::Main) } tops = Some((t, c)) }
                foot(g, b, &[("Up Down", "move"), ("Left Right", "sideways"), ("y", "copy"), ("Esc", "close")])
            }
            Over::Sure { title, lines: l, need, typed, change } => {
                let b = place(g, 84, l.len().min(8) + 8, title); let mut r = b.r + 2; for t in l.iter().take(8) { for x in wrap(t, b.end - b.c - 6) { g.put(r, b.c + 3, b.end - 2, &x, C::Bad, false); r += 1 } } g.put(r, b.c + 3, b.end - 2, &cut(&format!("vcol {}", shown(&change.args)), b.end - b.c - 6), C::Dim, false); r += 2; if !need.is_empty() && r < b.bottom - 2 { let x = g.put(r, b.c + 3, b.end, &format!("type {need} to do it  "), C::Ink, true); cursor = typing(g, r, x, x + 14, typed, top, false, C::Text, C::Sel, Spot::Sure) }
                let mut k: Vec<(&str, &str)> = if need.is_empty() { vec![("y", "do it"), ("n", "leave it")] } else { vec![("Enter", "do it"), ("Esc", "leave it")] }; if gate::keeps(&change.args) { k.push(("k", "keep the old values as a version instead")) } foot(g, b, &k)
            }
            Over::Form(f) => {
                let b = place(g, w.saturating_sub(4), h - 3, &format!("vcol {}{}", f.cmd, if f.every { ": options for every command" } else { "" })); let mut r = b.r + 1; g.put(r, b.c + 2, b.end - 2, &f.usage, C::Command, true); r += 1; g.put(r, b.c + 2, b.end - 2, &f.say, C::Ink, false); r += 1; let s = f.seen(); let full = b.bottom.saturating_sub(4 + r); let need = s.len() + 1; let notes = if need + 3 < full { (full - need - 1).min(f.body.len()) } else { 0 };
                for t in f.body.iter().take(notes) { g.put(r, b.c + 2, b.end - 2, t, if t.trim_start().starts_with("vcol ") { C::Command } else { C::Dim }, false); r += 1 } if notes > 0 { r += 1 }
                let room = b.bottom.saturating_sub(5 + r).max(1); let c = f.cur.min(s.len().saturating_sub(1)); let from = (c + 1).saturating_sub(room); let (x1, x2, x3) = (b.c + 2, b.c + 26.min((b.end - b.c) / 3), b.c + 26.min((b.end - b.c) / 3) + ((b.end - b.c) / 3).clamp(18, 40)); for (x, t) in [(x1, "Option"), (x2, "Value"), (x3 + 1, "What it does")] { g.put(r, x, b.end - 2, t, C::Mid, true); } let head = r; r += 1;
                if s.is_empty() { g.put(r, x1, b.end, "It has no options of its own.", C::Dim, false); }
                for (k, &i) in s.iter().enumerate().skip(from).take(room) { let x = &f.fields[i]; let o = k == c; g.spots.push((r, b.c + 1, b.end - 1, 0, false, Spot::Form(k))); if o { g.bar(r, b.c + 1, b.end - 1, C::Sel) } let pos = !x.long.starts_with('-'); g.put(r, x1, x2 - 1, &format!("{}{}", if x.short.is_empty() { String::new() } else { format!("{}, ", x.short) }, x.long), if pos { C::Variable } else { C::Command }, o);
                    if pos || !x.meta.is_empty() { if x.val.t.is_empty() && !(o && top) { g.put(r, x2 + 1, x3, &x.meta, C::Dim, false); } else { let p = typing(g, r, x2, x3 - 1, &x.val, o && top, false, C::Text, if o { C::Bg } else { C::Pale }, Spot::Form(k)); if p.is_some() { cursor = p } } } else { g.put(r, x2 + 1, x3, if x.on { "[x]" } else { "[ ]" }, C::Ink, x.on); }
                    let ch = help::choices(&f.cmd, x); let t = if x.needed { "needed".into() } else if pos && x.text.is_empty() { "may be left out".into() } else { x.text.clone() }; let t = if ch.is_empty() { t } else { format!("{t}   F2: list") }; g.put(r, x3 + 1, b.end - 2, &cut(&t, (b.end - 2).saturating_sub(x3 + 1)), if x.needed && x.val.t.is_empty() { C::Warn } else { C::Mid }, false); r += 1 }
                for q in head..r { for x in b.c + 1..b.end - 1 { if let Some(q) = g.at(q, x) { q.under = true } } if lines && !s.is_empty() { for x in [x2 - 1, x3] { if let Some(z) = g.at(q, x) { if z.ch == ' ' { z.ch = '│'; z.fg = C::Grid } } } } }
                if let Some(&i) = s.get(c) { let t = &f.fields[i].text; if width(t) > (b.end - 2).saturating_sub(x3 + 1) { g.put(b.bottom - 4, x1, b.end - 2, t, C::Ink, false); } } let say = match f.args() { Ok(a) => (format!("runs  vcol {}", shown(&a)), C::Mid), Err(e) => (e, C::Warn) }; g.put(b.bottom - 3, x1, b.end - 2, &cut(&say.0, b.end - b.c - 5), say.1, false); foot(g, b, &[("Tab", "next"), ("Space", "on, off"), ("F2", "list"), ("F3", if f.every { "its own options" } else { "options for every command" }), ("F8", "copy"), ("Left Right", "move in the text"), ("Enter", "run"), ("Esc", "back")])
            }
        }
        self.foot = feet.into_inner(); if cursor.is_some() || top { self.cursor = cursor } if let (Some((t, c)), Some(Over::Show { top, cur, .. })) = (tops, self.over.get_mut(i)) { *top = t; *cur = c }
    }
}
/// The words of a coloured line in lines that are short enough
fn fold(l: &[view::Span], room: usize) -> Vec<Vec<view::Span>> {
    let mut o = vec![vec![]]; let mut w = 0;
    for (t, c) in l { for x in t.split_inclusive(' ') { let mut x = x.to_string(); let n = width(x.trim_end()); if w + n > room && w > 0 { o.push(vec![]); w = 0; if n + 2 <= room { x.insert_str(0, "  ") } } while width(x.trim_end()) > room { let a: String = { let mut a = String::new(); for ch in x.chars() { if width(&a) + 2 > room { break } a.push(ch) } a }; x = x[a.len()..].into(); let k = o.len() - 1; o[k].push((a, *c)); o.push(vec![]); w = 0 } w += width(&x); let k = o.len() - 1; match o[k].last_mut() { Some(y) if y.1 == *c => y.0 += &x, _ => o[k].push((x, *c)) } } } o
}
fn wrap(t: &str, w: usize) -> Vec<String> { let mut o = vec![String::new()]; for x in t.split(' ') { let l = o.len() - 1; if !o[l].is_empty() && width(&o[l]) + width(x) + 1 > w { o.push(x.into()) } else { if !o[l].is_empty() { o[l].push(' ') } o[l] += x } } o }
fn command(g: &mut Grid, r: usize, c: usize, end: usize, t: &str) { let (a, b) = t.split_once(' ').unwrap_or((t, "")); let x = g.put(r, c, end, a, C::Command, false); g.put(r, x + 1, end, b, C::Mid, false); }
const WORDS: &str = " select from where group by order having limit offset as on join left right inner outer full cross union all distinct insert into values update set delete create table index view trigger function procedure drop alter add column rename to begin commit rollback with case when then else end and or not in is null like between exists explain show grant revoke user after before for each row returning primary key references default check unique asc desc ";
fn colour(g: &mut Grid, r: usize, c: usize, end: usize, t: &str, kind: usize) {
    let ch: Vec<char> = t.chars().collect(); let (mut i, mut x) = (0, c);
    while i < ch.len() { let s = i; let f = if ch[i] == '\'' || ch[i] == '"' { let q = ch[i]; i += 1; while i < ch.len() && ch[i] != q { i += 1 } i = (i + 1).min(ch.len()); C::Text } else if ch[i] == '$' { i += 1; while i < ch.len() && ch[i].is_alphanumeric() { i += 1 } C::Variable } else if ch[i] == '-' && ch.get(i + 1) == Some(&'-') && kind == 0 { i = ch.len(); C::Dim } else if ch[i].is_ascii_digit() { while i < ch.len() && (ch[i].is_ascii_digit() || ch[i] == '.') { i += 1 } C::Number } else if ch[i].is_alphanumeric() || ch[i] == '_' { while i < ch.len() && (ch[i].is_alphanumeric() || ch[i] == '_') { i += 1 } let w: String = ch[s..i].iter().collect::<String>().to_lowercase(); if kind == 0 && WORDS.contains(&format!(" {w} ")) || kind == 2 && s == 0 { C::Command } else { C::Ink } } else { i += 1; C::Mid }; x = g.put(r, x, end, &ch[s..i].iter().collect::<String>(), f, false) }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test] fn folded() { for room in 8..40 { let l = vec![("one two three 四四四四四四四四四 ".to_string(), C::Ink), ("averyveryverylongwordwithoutanyspaceinit end".to_string(), C::Dim)]; let f = fold(&l, room); let all: String = f.iter().flatten().map(|x| x.0.as_str()).collect(); assert_eq!(all.replace(' ', ""), "onetwothree四四四四四四四四四averyveryverylongwordwithoutanyspaceinitend"); for x in &f { assert!(x.iter().map(|y| width(&y.0)).sum::<usize>() <= room + 1, "{room} {x:?}") } } }
}
