//! Without frames and colours, line by line: for screen readers, simple terminals and pipes. It does the same as the rest.
use crate::app::{App, Ev, JobState, Mode, Over};
use crate::grid::harmless;
use std::io::{BufRead, Write};
use std::sync::mpsc::{Receiver, Sender};
use std::time::Duration;
fn say(t: &str) { let mut o = std::io::stdout().lock(); let _ = writeln!(o, "{}", t.chars().map(harmless).collect::<String>()); }
fn wait(a: &mut App, from: &Receiver<Ev>, all: bool) {
    // until nothing is read any more; long changes go on behind
    let mut quiet = 0; let mut told = (std::time::Instant::now(), String::new()); let begin = std::time::Instant::now();
    loop {
        match from.recv_timeout(Duration::from_millis(30)) { Ok(Ev::Done(i, o)) => { a.done(i, o); quiet = 0 } Ok(_) => {} Err(_) => quiet += 1 }
        for l in std::mem::take(&mut a.plain) { say(&l) }
        // a long one says from time to time how far it is
        if told.0.elapsed() > Duration::from_secs(4) { told.0 = std::time::Instant::now(); let t = a.jobs.iter().find(|j| j.state == JobState::Runs).and_then(|j| a.far(j.id)).or(a.read_far()).unwrap_or_default(); if !t.is_empty() && t != told.1 { say(&t); told.1 = t } }
        let busy = a.reading() || a.waits() || (a.runs() > 0 && (all || begin.elapsed() < Duration::from_secs(5))); if !busy && quiet > 0 { break }
    }
}
fn place(a: &App) { let v = a.v(); let m = match a.mode { Mode::Look => "look only", Mode::Ask => "ask first", Mode::Change => "change" }; let t = [("database", "db"), ("table", "table"), ("branch", "branch")].iter().filter(|x| !v.var(x.1).is_empty()).map(|x| format!(", {} {}", x.0, v.var(x.1))).collect::<String>(); say(&format!("vcol: {}{t}. Mode: {m}.", if v.path.is_empty() { "this folder" } else { &v.path })) }
pub fn run(mut a: App, to: Sender<Ev>, from: Receiver<Ev>, path: &str) {
    let _ = to; a.start(path); wait(&mut a, &from, false); place(&a); say("Type a command of vcol, or: open FILE, tables, rows, next, filter CONDITION, sort COLUMN desc, undo, mode look, mode ask, mode change, jobs, help, end.");
    let input = std::io::stdin(); let mut at = 0i64;
    loop {
        { let mut o = std::io::stdout().lock(); let _ = write!(o, "> "); let _ = o.flush(); }
        let mut l = String::new(); match input.lock().read_line(&mut l) { Ok(0) | Err(_) => break, _ => {} } let t = l.trim();
        if a.asked.is_some() { match t { "y" | "yes" => a.answered('y'), "k" | "g" if a.buttons().iter().any(|b| t.starts_with(b.1)) => a.answered(if t == "k" { 'k' } else { 'g' }), _ => { a.answered('n'); } } wait(&mut a, &from, true); ask(&a); continue }
        if let Some(Over::Sure { need, change, .. }) = a.over.last() { let (n, c) = (need.clone(), change.clone()); a.over.pop(); if (n.is_empty() && matches!(t, "y" | "yes")) || (!n.is_empty() && t == n) { a.sure(c) } else { say("Nothing was done.") } wait(&mut a, &from, true); ask(&a); continue }
        match t {
            "" => {} "end" | "quit" | "exit" => { if a.runs() > 0 { say("Waiting for what still runs. Ctrl+C stops it."); wait(&mut a, &from, true) } break }
            "where" => place(&a), "jobs" => { if a.jobs.is_empty() { say("No jobs.") } for (i, j) in a.jobs.iter().enumerate() { say(&format!("{}: vcol {}. {}", i + 1, a.shown(&j.change.args), match j.state { JobState::Done => crate::view::code(j.out.code).to_string(), JobState::Runs => a.far(j.id).unwrap_or("runs".into()), JobState::Waits => "waits".into() })) } }
            "tables" => { let l: Vec<String> = a.v().side.iter().filter(|x| !x.set.is_empty()).map(|x| format!("{} {}", x.text.trim(), x.right.trim_end_matches(" ◂"))).collect(); if l.is_empty() { say("Nothing to choose from here.") } for x in l { say(&x) } }
            "rows" | "next" => { if t == "rows" { at = 0 } let v = a.v(); if v.var("file").is_empty() || !matches!(v.kind, crate::view::Kind::Db | crate::view::Kind::Table | crate::view::Kind::Parts | crate::view::Kind::Dataset) { say("Open a table first."); continue } if let Some(i) = crate::view::tabs(v.kind).iter().position(|x| x.look == crate::view::Look::Rows) { if a.v().tab != i { a.vm().tab = i; a.load(); wait(&mut a, &from, false) } } let r = &a.v().rows; let n = r.known(); if at >= n { say("No more rows."); continue } a.vm().rows.go(at); a.load(); wait(&mut a, &from, false); let r = &a.v().rows; for i in at..(at + 5).min(n) { if let Some((no, w)) = r.at(i) { say(&format!("Row {} of {n}.", no.unwrap_or(i))); for (c, x) in r.cols.iter().zip(w) { say(&format!("{c} {}", crate::view::value(x).0)) } } } at += 5 }
            _ if t == "filter" || t.starts_with("filter ") => { if a.v().rows.cols.is_empty() { say("Type rows first.") } else { a.only(t[6..].trim().into()); wait(&mut a, &from, false); at = 0; fits(&a) } }
            _ if t == "sort" || t.starts_with("sort ") => { let c = a.v().rows.cols.clone(); let mut o = vec![]; let mut no = c.is_empty(); for x in t[4..].split(',').map(|x| x.trim()).filter(|x| !x.is_empty()) { let (n, down) = match x.strip_suffix(" desc") { Some(n) if !c.iter().any(|y| y == x) => (n.trim(), true), _ => (x, false) }; if c.iter().any(|y| y == n) { o.push((n.to_string(), down)) } else { no = true } } if no { say(&if c.is_empty() { "Type rows first.".to_string() } else { format!("The columns are: {}.", c.join(", ")) }) } else { a.vm().rows.sort = o; a.anew(); wait(&mut a, &from, false); at = 0; fits(&a) } }
            _ if t.starts_with("table ") => { let n = t[6..].trim().to_string(); if a.choose(&n) { at = 0; wait(&mut a, &from, false); place(&a) } else { say("There is no such table. Type: tables") } }
            _ => { a.typed(t); wait(&mut a, &from, true); if t.starts_with("open ") { at = 0; place(&a) } }
        }
        ask(&a)
    }
    a.stop_all()
}
fn fits(a: &App) { let r = &a.v().rows; if r.error.is_empty() { say(&format!("{}. Type rows.", crate::view::plural(r.known(), "row"))) } else { say(&r.error) } }
fn ask(a: &App) { if a.asked.is_some() { let k = |c| a.buttons().iter().any(|b| b.1 == c); say(if k('k') { "Answer y for yes, n for no, k for yes and keep the old values." } else if k('g') { "Answer y for yes, n for no, g for yes and gone for good." } else { "Answer y for yes, n for no." }) } else if let Some(Over::Sure { need, .. }) = a.over.last() { say(&if need.is_empty() { "This is for good. Answer y for yes, n for no.".to_string() } else { format!("This is for good. Type {need} to do it, anything else leaves it.") }) } }
