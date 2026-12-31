//! Folders and files inside one .vcol file, with rights, older versions and tenants. The names of all options and results stand in `porting/tools/fs/fs.h`; options are given as the inside of
//! a JSON object (`r#""most":10"#`, or `""`), and lists come as JSON texts, for the JSON crate of your choice.
//!
//! ```no_run
//! use vcol::fs::FileSystem;
//! FileSystem::make("docs.vcol", "")?;
//! let f = FileSystem::open("docs.vcol", r#""user":"anna""#)?;
//! f.folder("/notes", "")?;
//! f.put("/notes/a.txt", b"hello")?;
//! println!("{}", f.list("/notes", "")?);
//! f.close()?;
//! # Ok::<(), vcol::db::DbError>(())
//! ```

use crate::archive::quote;
use crate::db::{bytes, call, text, Buf, Result, NONE};
use vcol_sys as sys;

/// `parts`: names and values that are JSON already.
fn run(what: &str, parts: &[(&str, String)], options: &str, data: Option<&[u8]>) -> Result<Buf> {
    let mut o = format!("{{\"do\":{}", quote(what));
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
    call(|e| i64::from(unsafe { sys::vrs_fs(text(&o), d, &mut out.0, e) }))?;
    Ok(out)
}

/// An open file system. Calls of several threads wait for each other.
pub struct FileSystem {
    handle: u64,
}
impl FileSystem {
    /// A new one in a new file. Options: mode (`linux`, `mask8`, `mask16`), perm.
    pub fn make(file: &str, options: &str) -> Result<()> {
        run("make", &[("file", quote(file))], options, None).map(|_| ())
    }
    /// Options: user (who asks, a name or a number; none: the administrator), read_only, wait_ms, idle_ms, level. Whoever gives a user must have checked who it is: no password is asked for here.
    pub fn open(file: &str, options: &str) -> Result<FileSystem> {
        let j = run("open", &[("file", quote(file))], options, None)?.json();
        let n: String = j.chars().skip_while(|c| !c.is_ascii_digit()).take_while(char::is_ascii_digit).collect();
        Ok(FileSystem { handle: n.parse().unwrap_or(0) })
    }
    /// Anything of `porting/tools/fs/fs.h`: `what` and its options; `data` for put, write and attr_set. It gives JSON, or the bytes themselves. The calls below are the usual ones.
    pub fn ask(&self, what: &str, options: &str, data: Option<&[u8]>) -> Result<Vec<u8>> {
        Ok(self.run(what, vec![], options, data)?.get().to_vec())
    }
    fn run(&self, what: &str, mut parts: Vec<(&str, String)>, options: &str, data: Option<&[u8]>) -> Result<Buf> {
        parts.push(("handle", self.handle.to_string()));
        run(what, &parts, options, data)
    }
    fn json(&self, what: &str, parts: Vec<(&str, String)>, options: &str) -> Result<String> {
        Ok(self.run(what, parts, options, None)?.json())
    }
    fn none(&self, what: &str, parts: Vec<(&str, String)>, options: &str, data: Option<&[u8]>) -> Result<()> {
        self.run(what, parts, options, data).map(|_| ())
    }
    pub fn stat(&self, path: &str) -> Result<String> {
        self.json("stat", vec![("path", quote(path))], "")
    }
    /// What is in a folder, by name. Options: after (a name), most.
    pub fn list(&self, path: &str, options: &str) -> Result<String> {
        self.json("list", vec![("path", quote(path))], options)
    }
    /// A new folder. Options: mode, perm.
    pub fn folder(&self, path: &str, options: &str) -> Result<()> {
        self.none("folder", vec![("path", quote(path))], options, None)
    }
    /// `all`: a folder with everything that is in it.
    pub fn remove(&self, path: &str, all: bool) -> Result<()> {
        self.none("remove", vec![("path", quote(path)), ("all", all.to_string())], "", None)
    }
    /// Another name or folder.
    pub fn rename(&self, path: &str, to: &str, replace: bool) -> Result<()> {
        self.none("move", vec![("path", quote(path)), ("to", quote(to)), ("replace", replace.to_string())], "", None)
    }
    /// A symbolic link.
    pub fn link(&self, path: &str, target: &str) -> Result<()> {
        self.none("link", vec![("path", quote(path)), ("target", quote(target))], "", None)
    }
    pub fn read(&self, path: &str) -> Result<Vec<u8>> {
        Ok(self.run("read", vec![("path", quote(path))], "", None)?.get().to_vec())
    }
    /// `count` bytes from `start` on; fewer at the end of the file.
    pub fn read_at(&self, path: &str, start: u64, count: u64) -> Result<Vec<u8>> {
        let p = vec![("path", quote(path)), ("start", start.to_string()), ("count", count.to_string())];
        Ok(self.run("read", p, "", None)?.get().to_vec())
    }
    /// A whole file, new or in the place of the old bytes.
    pub fn put(&self, path: &str, data: &[u8]) -> Result<()> {
        self.none("put", vec![("path", quote(path))], "", Some(data))
    }
    /// A part of a file that is there.
    pub fn write_at(&self, path: &str, start: u64, data: &[u8]) -> Result<()> {
        self.none("write", vec![("path", quote(path)), ("start", start.to_string())], "", Some(data))
    }
    pub fn cut(&self, path: &str, size: u64) -> Result<()> {
        self.none("cut", vec![("path", quote(path)), ("size", size.to_string())], "", None)
    }
    /// How many older states of each file are kept; 0: none.
    pub fn keep_versions(&self, most: u32) -> Result<()> {
        self.none("versions_keep", vec![("most", most.to_string())], "", None)
    }
    pub fn versions(&self, path: &str) -> Result<String> {
        self.json("versions", vec![("path", quote(path))], "")
    }
    pub fn read_version(&self, path: &str, no: u64) -> Result<Vec<u8>> {
        Ok(self.run("version_read", vec![("path", quote(path)), ("no", no.to_string())], "", None)?.get().to_vec())
    }
    pub fn restore_version(&self, path: &str, no: u64) -> Result<()> {
        self.none("version_restore", vec![("path", quote(path)), ("no", no.to_string())], "", None)
    }
    /// Code in a folder, kept with the git that the user has installed and switched on: `{"do":"on"}` once, then `{"do":"make","folder":"/code"}`, `"save"`, `"log"` .. See
    /// `utils/versioning/external/git/git.h`.
    pub fn git(&self, command: &str) -> Result<String> {
        self.json("git", vec![("ask", command.to_string())], "")
    }
    /// Code in a folder, with the compilers that the user has installed and switched on: `{"do":"on","name":"all"}` once, then `{"do":"trust","folder":"/code"}`, `"build"`, `"test"`, `"run"` .. See
    /// `utils/versioning/external/code/code.h`. The program vcol sets the locks: it has to be named in `VCOL_BOX`.
    pub fn code(&self, command: &str) -> Result<String> {
        self.json("code", vec![("ask", command.to_string())], "")
    }
    /// The same as dropping it, with the error.
    pub fn close(mut self) -> Result<()> {
        self.end()
    }
    fn end(&mut self) -> Result<()> {
        if self.handle == 0 {
            return Ok(());
        }
        let r = self.none("close", vec![], "", None);
        self.handle = 0;
        r
    }
}
impl Drop for FileSystem {
    fn drop(&mut self) {
        let _ = self.end();
    }
}
