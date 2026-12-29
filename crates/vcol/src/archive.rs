//! A whole folder as one file, which can be read and changed while it stays packed. The names of all options and results stand in `porting/tools/archive/archive.h`; options are given as the
//! inside of a JSON object (`r#""depth":1"#`, or `""`), and lists come as JSON texts, for the JSON crate of your choice.
//!
//! ```no_run
//! use vcol::archive::{pack, Archive};
//! pack("docs", "docs.vcol", "")?;
//! let a = Archive::open("docs.vcol", true, "")?;
//! let plan = a.read("notes/plan.md")?; // only what it needs is unpacked
//! a.put("notes/new.md", b"text", "")?;
//! println!("{}", a.list("notes", r#""depth":1"#)?);
//! a.close()?;
//! # Ok::<(), vcol::db::DbError>(())
//! ```

use crate::db::{bytes, call, text, Buf, Result, NONE};
use vcol_sys as sys;

pub(crate) fn quote(s: &str) -> String {
    let mut o = String::with_capacity(s.len() + 2);
    o.push('"');
    for c in s.chars() {
        match c {
            '"' => o.push_str("\\\""),
            '\\' => o.push_str("\\\\"),
            c if (c as u32) < 32 => o.push_str(&format!("\\u{:04x}", c as u32)),
            c => o.push(c),
        }
    }
    o.push('"');
    o
}
/// `parts`: names and values that are JSON already.
fn run(what: &str, parts: &[(&str, String)], options: &str, data: Option<&[u8]>) -> Result<Buf> {
    let mut o = format!("{{\"do\":\"{what}\"");
    for (k, v) in parts {
        o.push_str(&format!(",\"{k}\":{v}"));
    }
    if !options.trim().is_empty() {
        o.push(',');
        o.push_str(options);
    }
    o.push('}');
    let mut out = Buf::new();
    let d = data.map_or(NONE, bytes);
    call(|e| i64::from(unsafe { sys::vrs_archive(text(&o), d, &mut out.0, e) }))?;
    Ok(out)
}

/// Packs the folder `dir` into a new file -> `{"files","bytes","packed","notes"}`. Look at the notes: files that could not be read are named there, and the call is no error. Every
/// file comes back byte for byte; that is proved before the file is there.
pub fn pack(dir: &str, path: &str, options: &str) -> Result<String> {
    Ok(run("pack", &[("from", quote(dir)), ("path", quote(path))], options, None)?.json())
}
/// As small as a new one, into another file or in its place. Nobody may have it open.
pub fn repack(path: &str, to: Option<&str>, options: &str) -> Result<()> {
    let mut p = vec![("path", quote(path))];
    if let Some(t) = to {
        p.push(("to", quote(t)));
    }
    run("repack", &p, options, None).map(|_| ())
}
pub fn is_archive(path: &str) -> bool {
    run("is", &[("path", quote(path))], "", None).is_ok_and(|b| b.json() == "true")
}

/// An open archive. Calls of several threads wait for each other.
pub struct Archive {
    handle: u64,
}
impl Archive {
    /// `write`: for changes too. One from somebody else: options `{"untrusted":true}`, and `seal_keys`, `seal_password`, `need_seal`, `min_seal`; a process that is locked in reads it then (`box_program`).
    pub fn open(path: &str, write: bool, options: &str) -> Result<Archive> {
        let j = run("open", &[("path", quote(path)), ("write", write.to_string())], options, None)?.json();
        // {"handle":n} or {"sealed_by":"..","handle":n}: the last one, and only its digits
        let at = j.rfind("\"handle\":").map_or(j.len(), |k| k + 9);
        let n: String = j[at..].chars().skip_while(|c| *c == ' ').take_while(char::is_ascii_digit).collect();
        Ok(Archive { handle: n.parse().unwrap_or(0) })
    }
    fn run(&self, what: &str, mut parts: Vec<(&str, String)>, options: &str, data: Option<&[u8]>) -> Result<Buf> {
        parts.push(("handle", self.handle.to_string()));
        run(what, &parts, options, data)
    }
    fn json(&self, what: &str, parts: Vec<(&str, String)>, options: &str) -> Result<String> {
        Ok(self.run(what, parts, options, None)?.json())
    }
    /// What is in the folder `name`, `""`: the root. `"depth":1`: only what is right in it.
    pub fn list(&self, name: &str, options: &str) -> Result<String> {
        self.json("list", vec![("name", quote(name))], options)
    }
    pub fn stat(&self, name: &str) -> Result<String> {
        self.json("stat", vec![("name", quote(name))], "")
    }
    /// Names that fit: `*` stays in one folder, `**` does not.
    pub fn find(&self, pattern: &str) -> Result<String> {
        self.json("find", vec![("pattern", quote(pattern))], "")
    }
    /// The lines that hold `text`. Options: name (a folder), nocase, binary, most.
    pub fn grep(&self, text: &str, options: &str) -> Result<String> {
        self.json("grep", vec![("text", quote(text))], options)
    }
    /// A whole file. Only what it needs is unpacked.
    pub fn read(&self, name: &str) -> Result<Vec<u8>> {
        Ok(self.run("read", vec![("name", quote(name))], "", None)?.get().to_vec())
    }
    /// `count` bytes from `start` on; fewer at the end of the file.
    pub fn read_at(&self, name: &str, start: u64, count: u64) -> Result<Vec<u8>> {
        let p = vec![("name", quote(name)), ("start", start.to_string()), ("count", count.to_string())];
        Ok(self.run("read", p, "", None)?.get().to_vec())
    }
    /// Adds or replaces a file. Options: mode, mtime_ms, only_if (the "content" it must have now), ..
    pub fn put(&self, name: &str, data: &[u8], options: &str) -> Result<String> {
        Ok(self.run("put", vec![("name", quote(name))], options, Some(data))?.json())
    }
    /// Adds or replaces a file, or a folder with all in it, from the disk.
    pub fn put_from(&self, name: &str, from: &str, options: &str) -> Result<String> {
        self.json("put", vec![("name", quote(name)), ("from", quote(from))], options)
    }
    /// Files, and folders with all in them.
    pub fn remove(&self, names: &[&str]) -> Result<String> {
        self.json("remove", vec![("names", list(names))], "")
    }
    /// Another name or folder.
    pub fn rename(&self, from: &str, to: &str) -> Result<()> {
        self.json("move", vec![("from", quote(from)), ("to", quote(to))], "").map(|_| ())
    }
    /// `names`, or everything when there are none, into the folder `dir`. Options: replace, links_out, restore, setuid, flat.
    pub fn unpack(&self, dir: &str, names: &[&str], options: &str) -> Result<String> {
        let mut p = vec![("to", quote(dir))];
        if !names.is_empty() {
            p.push(("names", list(names)));
        }
        self.json("unpack", p, options)
    }
    pub fn info(&self) -> Result<String> {
        self.json("info", vec![], "")
    }
    /// Every byte; damaged files are in the notes.
    pub fn test(&self) -> Result<String> {
        self.json("test", vec![], "")
    }
    /// The bytes of removed files leave the archive now.
    pub fn clean(&self) -> Result<String> {
        self.json("clean", vec![], "")
    }
    /// The newest state from now on -> true: it is another one.
    pub fn refresh(&self) -> Result<bool> {
        Ok(self.json("refresh", vec![], "")? == "true")
    }
    /// The changes that follow are one, up to [`Archive::commit`] or [`Archive::rollback`]: all or nothing.
    pub fn begin(&self) -> Result<()> {
        self.json("begin", vec![], "").map(|_| ())
    }
    /// `is_busy`: commit again. `is_conflict`: somebody changed the same files, nothing was done: begin again.
    pub fn commit(&self) -> Result<String> {
        self.json("commit", vec![], "")
    }
    pub fn rollback(&self) -> Result<()> {
        self.json("rollback", vec![], "").map(|_| ())
    }
    /// The same as dropping it, with the error. Removed bytes leave the file now at the latest.
    pub fn close(mut self) -> Result<()> {
        self.end()
    }
    fn end(&mut self) -> Result<()> {
        if self.handle == 0 {
            return Ok(());
        }
        let r = self.json("close", vec![], "").map(|_| ());
        self.handle = 0;
        r
    }
}
impl Drop for Archive {
    fn drop(&mut self) {
        let _ = self.end();
    }
}
fn list(names: &[&str]) -> String {
    format!("[{}]", names.iter().map(|n| quote(n)).collect::<Vec<_>>().join(","))
}
