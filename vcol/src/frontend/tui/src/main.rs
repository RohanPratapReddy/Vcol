//! vcol-tui: the terminal interface of vcol. It draws and asks; everything that touches a file is done by the program vcol.
mod app;
mod bar;
mod draw;
mod edit;
mod gate;
mod grid;
mod help;
mod json;
mod keys;
mod past;
mod plain;
mod query;
mod rows;
mod run;
mod settings;
mod term;
mod view;
use app::{App, Ev, Mode};
use std::sync::{atomic::Ordering, mpsc};
use std::time::Duration;

const HELP: &str = "vcol tui [FOLDER|FILE] [OPTIONS]

vcol in the terminal: tables, databases, datasets, versions, archives and file systems

It begins with 'look only': Shift+Tab allows changes, the keys stand at the bottom, F1 explains them, Ctrl+Q ends it.
The program vcol does the work. It is taken from the variable VCOL, from beside this
program, or from where the system looks for programs.

Options
      --ask                      begin with 'ask first': changes are shown before they are done
      --look                     begin with 'look only': nothing can be changed
      --plain                    lines of text without frames, for screen readers and pipes
  -h, --help                     this text
      --version                  the version of this program
";
fn main() {
    let (mut path, mut mode, mut lines, mut only) = (String::new(), None, false, false);
    for a in std::env::args().skip(1) { match a.as_str() { "--" if !only => only = true, "-h" | "--help" if !only => { print!("{HELP}"); return } "--version" if !only => { println!("vcol-tui {}", env!("CARGO_PKG_VERSION")); return } "--ask" if !only => mode = Some(Mode::Ask), "--look" if !only => mode = Some(Mode::Look), "--plain" if !only => lines = true, x if x.starts_with('-') && !only => { eprintln!("vcol tui: there is no option {x}\nTry: vcol tui --help"); std::process::exit(2) } x if path.is_empty() => path = x.into(), _ => { eprintln!("vcol tui: one folder or file"); std::process::exit(2) } } }
    if path.is_empty() { path = ".".into() } if !std::path::Path::new(path.split('@').next().unwrap_or("")).exists() { eprintln!("vcol tui: {path}: there is no such file or folder"); std::process::exit(4) }
    let set = settings::Settings::read(); let (to, from) = mpsc::channel::<Ev>();
    if lines || !term::is_terminal() || std::env::var("TERM").is_ok_and(|t| t == "dumb") { let a = App::new(to.clone(), set, mode, true); plain::run(a, to, from, &path); return }
    let old = std::panic::take_hook(); std::panic::set_hook(Box::new(move |i| { term::end(); old(i) }));
    if !term::begin(set.mouse) { eprintln!("vcol tui: this terminal cannot be used; try --plain"); std::process::exit(3) }
    term::watch(); let send = to.clone();
    std::thread::spawn(move || { let mut b = [0u8; 8192]; loop { match term::read(&mut b, 100) { Some(0) => { if term::PAUSED.load(Ordering::SeqCst) { std::thread::sleep(Duration::from_millis(50)) } } Some(n) => if send.send(Ev::Input(b[..n].to_vec())).is_err() { break }, None => { let _ = send.send(Ev::Gone); break } } } });
    // the ground tells whether it is dark or light; who does not answer gets dark
    term::write("\x1b]11;?\x1b\\"); let mut a = App::new(to, set, mode, false); let mut keys = keys::Keys::default(); a.start(&path);
    let first = std::time::Instant::now(); let mut size = app::size();
    while !a.end && !term::END.load(Ordering::SeqCst) {
        let wait = a.tick(); if a.dirty && (first.elapsed() > Duration::from_millis(80) || !a.views.is_empty() && a.colours() && first.elapsed() > Duration::from_millis(40)) { let o = a.draw(); term::write(&o) }
        let mut e = from.recv_timeout(if keys.waits() { Duration::from_millis(30) } else if a.dirty { Duration::from_millis(20) } else { wait }); let last = e.is_err();
        // what is there already is taken in before it is drawn
        while let Ok(x) = e { match x { Ev::Input(b) => { keys.feed(&b); while let Some(i) = keys.next(false) { a.input(i) } } Ev::Done(i, o) => a.done(i, o), Ev::Gone => a.end = true } if a.end { break } e = from.try_recv().map_err(|_| mpsc::RecvTimeoutError::Timeout) }
        if last { while let Some(i) = keys.next(true) { a.input(i) } }
        let now = app::size(); if now != size { size = now; a.resize(now.0, now.1) }
    }
    a.stop_all(); term::end();
    // what was asked to stop gets a moment to put things in order
    let t = std::time::Instant::now(); while a.runs() > 0 && t.elapsed() < Duration::from_secs(5) { if let Ok(Ev::Done(i, o)) = from.recv_timeout(Duration::from_millis(100)) { a.done(i, o) } }
}
