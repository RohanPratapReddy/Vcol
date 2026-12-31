//! The terminal itself: no echo, its size, waiting for keys. Linux, macOS, BSD and the console of Windows.
use std::io::Write;
use std::sync::atomic::{AtomicBool, Ordering};
/// While true nobody reads keys here: another program has the terminal
pub static PAUSED: AtomicBool = AtomicBool::new(false);
/// The computer or the user wants this program to end
pub static END: AtomicBool = AtomicBool::new(false);
static ON: AtomicBool = AtomicBool::new(false);
static MOUSE: AtomicBool = AtomicBool::new(false);

pub fn write(t: &str) { let mut o = std::io::stdout().lock(); let _ = o.write_all(t.as_bytes()); let _ = o.flush(); }
pub fn begin(mouse: bool) -> bool {
    if !sys::raw(true) { return false }
    ON.store(true, Ordering::SeqCst); write("\x1b[?1049h\x1b[?2004h\x1b[5 q\x1b[2J"); set_mouse(mouse); true
}
pub fn set_mouse(on: bool) { MOUSE.store(on, Ordering::SeqCst); write(if on { "\x1b[?1000h\x1b[?1006h" } else { "\x1b[?1006l\x1b[?1000l" }) }
/// Everything as it was before; may be called more than once
pub fn end() { if ON.swap(false, Ordering::SeqCst) { write("\x1b[0m\x1b[0 q\x1b[?1006l\x1b[?1000l\x1b[?2004l\x1b[?25h\x1b[?1049l"); sys::raw(false); } }
pub use sys::{is_terminal, read, size, watch};

#[cfg(unix)]
mod sys {
    use super::*;
    use std::ffi::{c_int, c_ulong, c_void};
    use std::sync::Mutex;
    #[repr(C)] struct Poll { fd: c_int, want: i16, got: i16 }
    extern "C" {
        fn tcgetattr(fd: c_int, t: *mut c_void) -> c_int;
        fn tcsetattr(fd: c_int, when: c_int, t: *const c_void) -> c_int;
        fn cfmakeraw(t: *mut c_void);
        fn ioctl(fd: c_int, what: c_ulong, ...) -> c_int;
        fn poll(p: *mut Poll, n: c_ulong, ms: c_int) -> c_int;
        #[link_name = "read"] fn read_fd(fd: c_int, b: *mut c_void, n: usize) -> isize;
        fn isatty(fd: c_int) -> c_int;
        fn signal(n: c_int, f: extern "C" fn(c_int)) -> usize;
    }
    // struct termios is 36 to 72 bytes on the systems that we know; nobody here looks inside
    type Set = [u64; 32];
    static WAS: Mutex<Option<Set>> = Mutex::new(None);
    pub fn is_terminal() -> bool { unsafe { isatty(0) == 1 && isatty(1) == 1 } }
    pub fn raw(on: bool) -> bool {
        let mut was = WAS.lock().unwrap_or_else(|e| e.into_inner());
        unsafe {
            if !on { return was.take().is_some_and(|t| tcsetattr(0, 2, t.as_ptr().cast()) == 0) }
            let mut t: Set = [0; 32]; if tcgetattr(0, t.as_mut_ptr().cast()) != 0 { return false }
            *was = Some(t); cfmakeraw(t.as_mut_ptr().cast()); tcsetattr(0, 2, t.as_ptr().cast()) == 0
        }
    }
    pub fn size() -> Option<(usize, usize)> {
        let ask: c_ulong = if cfg!(any(target_os = "linux", target_os = "android")) { 0x5413 } else { 0x40087468 }; let mut w = [0u16; 4];
        if unsafe { ioctl(1, ask, w.as_mut_ptr()) } == 0 && w[0] > 0 && w[1] > 0 { Some((w[1] as usize, w[0] as usize)) } else { None }
    }
    /// What was typed within `ms`; None: the terminal is gone
    pub fn read(b: &mut [u8], ms: i32) -> Option<usize> {
        let mut p = Poll { fd: 0, want: 1, got: 0 };
        if unsafe { poll(&mut p, 1, ms) } <= 0 || PAUSED.load(Ordering::SeqCst) { return Some(0) }
        match unsafe { read_fd(0, b.as_mut_ptr().cast(), b.len()) } { n if n > 0 => Some(n as usize), _ => None }
    }
    extern "C" fn told(_: c_int) { END.store(true, Ordering::SeqCst) }
    pub fn watch() { for n in [1, 15] { unsafe { signal(n, told); } } }
}
#[cfg(windows)]
mod sys {
    use super::*;
    use std::ffi::c_void;
    use std::sync::Mutex;
    type H = *mut c_void;
    #[repr(C)] #[derive(Default)] struct Info { size: [i16; 2], at: [i16; 2], look: u16, win: [i16; 4], most: [i16; 2] }
    #[link(name = "kernel32")]
    extern "system" {
        fn GetStdHandle(n: u32) -> H;
        fn GetConsoleMode(h: H, m: *mut u32) -> i32;
        fn SetConsoleMode(h: H, m: u32) -> i32;
        fn GetConsoleScreenBufferInfo(h: H, i: *mut Info) -> i32;
        fn WaitForSingleObject(h: H, ms: u32) -> u32;
        fn ReadConsoleW(h: H, b: *mut u16, n: u32, got: *mut u32, c: *const c_void) -> i32;
        fn GetConsoleOutputCP() -> u32;
        fn SetConsoleOutputCP(n: u32) -> i32;
    }
    fn input() -> H { unsafe { GetStdHandle(-10i32 as u32) } }
    fn output() -> H { unsafe { GetStdHandle(-11i32 as u32) } }
    static WAS: Mutex<Option<(u32, u32, u32)>> = Mutex::new(None);
    static HALF: Mutex<Option<u16>> = Mutex::new(None);
    pub fn is_terminal() -> bool { let mut m = 0; unsafe { GetConsoleMode(input(), &mut m) != 0 && GetConsoleMode(output(), &mut m) != 0 } }
    pub fn raw(on: bool) -> bool {
        let mut was = WAS.lock().unwrap_or_else(|e| e.into_inner());
        unsafe {
            if !on { return was.take().is_some_and(|(i, o, cp)| { SetConsoleOutputCP(cp); SetConsoleMode(output(), o); SetConsoleMode(input(), i) != 0 }) }
            let (mut i, mut o) = (0, 0); if GetConsoleMode(input(), &mut i) == 0 || GetConsoleMode(output(), &mut o) == 0 { return false }
            *was = Some((i, o, GetConsoleOutputCP())); SetConsoleOutputCP(65001);
            // keys come as sequences, nothing is echoed, no line is waited for; the output understands sequences
            SetConsoleMode(output(), o | 1 | 4 | 8) != 0 && SetConsoleMode(input(), 0x0200 | 0x0080) != 0
        }
    }
    pub fn size() -> Option<(usize, usize)> { let mut i = Info::default(); if unsafe { GetConsoleScreenBufferInfo(output(), &mut i) } == 0 { return None } Some(((i.win[2] - i.win[0] + 1).max(1) as usize, (i.win[3] - i.win[1] + 1).max(1) as usize)) }
    pub fn read(b: &mut [u8], ms: i32) -> Option<usize> {
        if unsafe { WaitForSingleObject(input(), ms as u32) } != 0 || PAUSED.load(Ordering::SeqCst) { return Some(0) }
        let mut w = [0u16; 1024]; let mut n = 0u32; let most = (b.len() / 3).min(1023) as u32;
        if unsafe { ReadConsoleW(input(), w.as_mut_ptr(), most, &mut n, std::ptr::null()) } == 0 { return None }
        let mut half = HALF.lock().unwrap_or_else(|e| e.into_inner()); let mut all: Vec<u16> = half.take().into_iter().collect(); all.extend(&w[..n as usize]);
        if all.last().is_some_and(|c| (0xD800..0xDC00).contains(c)) { *half = all.pop() }
        let t = String::from_utf16_lossy(&all); let k = t.len().min(b.len()); b[..k].copy_from_slice(&t.as_bytes()[..k]); Some(k)
    }
    pub fn watch() {}
}
