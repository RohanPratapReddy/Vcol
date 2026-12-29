//! The versions of a table, a database file or a set of partition files, as branches: `sales.ver.lku` and the folder `sales.versions` stand beside `sales.vcol`. A version is named by its
//! number or a text: `dev` (the newest of a branch), a label, `dev~2` (two before), `""` (the newest of the open branch); `Table::open("sales.vcol@dev")` reads one like a file. They have
//! nothing to do with the versions inside one file ([`crate::versions()`]). Nothing stays open between calls.
//!
//! The names of all options and results stand in `porting/tools/version/version.h`; options are given as the inside of a JSON object (`r#""branch":"dev""#`, or `""`), and results come as JSON texts, for
//! the JSON crate of your choice.
//!
//! ```no_run
//! use vcol::versions::Versions;
//! let v = Versions::init("sales.vcol", "")?;
//! v.branch("dev", "")?;
//! println!("{}", v.work(r#""branch":"dev""#)?); // change this file as usual
//! v.commit("new prices", r#""branch":"dev""#)?;
//! println!("{}", v.merge("dev", r#""into":"main""#)?);
//! # Ok::<(), vcol::db::DbError>(())
//! ```

use crate::archive::quote;
use crate::db::{call, text, Buf, Result};
use vcol_sys as sys;

/// `parts`: names and values that are JSON already.
fn run(perms: bool, what: &str, path: &str, parts: &[(&str, String)], options: &str) -> Result<String> {
    let mut o = format!("{{\"do\":\"{what}\",\"path\":{}", quote(path));
    for (k, v) in parts {
        o.push_str(&format!(",\"{k}\":{v}"));
    }
    if !options.trim().is_empty() {
        o.push(',');
        o.push_str(options);
    }
    o.push('}');
    let mut out = Buf::new();
    call(|e| i64::from(unsafe { if perms { sys::vrs_perms(text(&o), &mut out.0, e) } else { sys::vrs_versions(text(&o), &mut out.0, e) } }))?;
    Ok(out.json())
}

/// What may be done with a file: `{"permissions","name","bits","versions_inside","signed","sealed","files","differ"}`. These bits keep programs from mistakes, not people from the file.
pub fn permissions(path: &str) -> Result<String> {
    run(true, "get", path, &[], "")
}
/// Options: to, allow, deny (a name such as `"readonly"`, or letters of `rwacduvp`), versions_inside, drop_versions, now, unsign.
pub fn set_permissions(path: &str, options: &str) -> Result<String> {
    run(true, "set", path, &[], options)
}

#[derive(Debug, Clone)]
pub struct Versions {
    path: String,
}
impl Versions {
    /// The versions of a dataset that has them.
    pub fn new(path: &str) -> Self {
        Versions { path: path.to_string() }
    }
    /// Begins them. Options: branch, author, note, most_diffs, most_percent, ecc.
    pub fn init(path: &str, options: &str) -> Result<Self> {
        let v = Self::new(path);
        v.call("init", &[], options)?;
        Ok(v)
    }
    pub fn exist(path: &str) -> bool {
        Self::new(path).call("is", &[], "").is_ok_and(|j| j == "true")
    }
    /// Any call of tools/version/version.h by its name. `parts`: names and values that are JSON already.
    pub fn call(&self, what: &str, parts: &[(&str, String)], options: &str) -> Result<String> {
        run(false, what, &self.path, parts, options)
    }
    /// The number of a version: `{"version"}`.
    pub fn find(&self, version: &str) -> Result<String> {
        self.call("find", &[("version", quote(version))], "")
    }
    /// The tables of a version.
    pub fn tables(&self, version: &str) -> Result<String> {
        self.call("tables", &[("version", quote(version))], "")
    }
    /// `{"address"}`: what [`crate::Table::open`] takes for a table of a version; null: the table has no rows. Options: database, table.
    pub fn address(&self, version: &str, options: &str) -> Result<String> {
        self.call("address", &[("version", quote(version))], options)
    }
    /// A complete ordinary file: `{"path","temporary"}` (temporary: remove it after use).
    pub fn file(&self, version: &str) -> Result<String> {
        self.call("file", &[("version", quote(version))], "")
    }
    /// A version into a file.
    pub fn export(&self, to: &str, version: &str, replace: bool) -> Result<()> {
        self.call("export", &[("to", quote(to)), ("version", quote(version)), ("replace", replace.to_string())], "").map(|_| ())
    }
    /// The file to change: `{"path"}`; `commit` makes a version of it. Options: branch.
    pub fn work(&self, options: &str) -> Result<String> {
        self.call("work", &[], options)
    }
    /// `{"version","changed"}`. Options: branch, author, complete, checkpoint.
    pub fn commit(&self, note: &str, options: &str) -> Result<String> {
        self.call("commit", &[("note", quote(note))], options)
    }
    /// The working file is as the newest version again. Options: branch, database, table.
    pub fn discard(&self, options: &str) -> Result<()> {
        self.call("discard", &[], options).map(|_| ())
    }
    /// A new branch. from `""`: the newest version of the open one.
    pub fn branch(&self, name: &str, from: &str) -> Result<()> {
        self.call("branch", &[("name", quote(name)), ("from", quote(from))], "").map(|_| ())
    }
    /// Another name for a branch.
    pub fn rename(&self, name: &str, to: &str) -> Result<()> {
        self.call("rename", &[("name", quote(name)), ("to", quote(to))], "").map(|_| ())
    }
    /// Removes a branch.
    pub fn delete(&self, name: &str, force: bool) -> Result<()> {
        self.call("delete", &[("name", quote(name)), ("force", force.to_string())], "").map(|_| ())
    }
    /// It only takes merges.
    pub fn protect(&self, name: &str, on: bool) -> Result<()> {
        self.call(if on { "protect" } else { "unprotect" }, &[("name", quote(name))], "").map(|_| ())
    }
    /// It takes nothing more.
    pub fn close(&self, name: &str, on: bool) -> Result<()> {
        self.call(if on { "close" } else { "reopen" }, &[("name", quote(name))], "").map(|_| ())
    }
    /// The branch that is meant when none is named.
    pub fn switch(&self, name: &str) -> Result<()> {
        self.call("switch", &[("name", quote(name))], "").map(|_| ())
    }
    /// Lets a branch end at another version.
    pub fn reset(&self, name: &str, from: &str, force: bool) -> Result<()> {
        self.call("reset", &[("name", quote(name)), ("from", quote(from)), ("force", force.to_string())], "").map(|_| ())
    }
    /// A name for a version.
    pub fn label(&self, name: &str, version: &str) -> Result<()> {
        self.call("label", &[("name", quote(name)), ("version", quote(version))], "").map(|_| ())
    }
    /// Takes it away.
    pub fn unlabel(&self, name: &str) -> Result<()> {
        self.call("unlabel", &[("name", quote(name))], "").map(|_| ())
    }
    /// `clean` never takes it.
    pub fn keep(&self, version: &str, on: bool) -> Result<()> {
        self.call("keep", &[("version", quote(version)), ("on", on.to_string())], "").map(|_| ())
    }
    /// When a version is stored whole. Options: most_diffs, most_percent.
    pub fn limits(&self, options: &str) -> Result<()> {
        self.call("limits", &[], options).map(|_| ())
    }
    /// What is changed and not a version yet. Options: branch.
    pub fn status(&self, options: &str) -> Result<String> {
        self.call("status", &[], options)
    }
    /// A list of versions. Options: most, all, table.
    pub fn log(&self, version: &str, options: &str) -> Result<String> {
        self.call("log", &[("version", quote(version))], options)
    }
    /// All about one version.
    pub fn show(&self, version: &str) -> Result<String> {
        self.call("show", &[("version", quote(version))], "")
    }
    /// A list.
    pub fn branches(&self) -> Result<String> {
        self.call("branches", &[], "")
    }
    /// A list.
    pub fn labels(&self) -> Result<String> {
        self.call("labels", &[], "")
    }
    /// `{"same","details"}`. Options: to, or work (the working file of this branch); database, table, rows, most.
    pub fn diff(&self, from: &str, options: &str) -> Result<String> {
        self.call("diff", &[("from", quote(from))], options)
    }
    /// The version that changed this cell last. Options: version, database.
    pub fn who(&self, table: &str, column: &str, row: u64, options: &str) -> Result<String> {
        self.call("who", &[("table", quote(table)), ("column", quote(column)), ("row", row.to_string())], options)
    }
    /// `{"version","versions","conflicts","waits","forward","details"}`. waits: nothing has changed yet: `conflicts`, `resolve`, then `finish` or `stop`. Options: into, note, author, prefer (`"ask"`, `"ours"`, `"theirs"`), dry, force.
    pub fn merge(&self, version: &str, options: &str) -> Result<String> {
        self.call("merge", &[("version", quote(version))], options)
    }
    /// Options: onto, and those of `merge`.
    pub fn rebase(&self, options: &str) -> Result<String> {
        self.call("rebase", &[], options)
    }
    /// The changes of one version again. Options as for `merge`.
    pub fn pick(&self, version: &str, options: &str) -> Result<String> {
        self.call("pick", &[("version", quote(version))], options)
    }
    /// Takes the changes of one version back. Options as for `merge`.
    pub fn revert(&self, version: &str, options: &str) -> Result<String> {
        self.call("revert", &[("version", quote(version))], options)
    }
    /// One version of many. Options as for `merge`.
    pub fn squash(&self, version: &str, options: &str) -> Result<String> {
        self.call("squash", &[("version", quote(version))], options)
    }
    /// `{"open","conflicts"}`. Options: branch.
    pub fn conflicts(&self, options: &str) -> Result<String> {
        self.call("conflicts", &[], options)
    }
    /// `{"left"}`. Options: take (`"ours"`, `"theirs"`) or value; which: all, n, or table with column, row, database.
    pub fn resolve(&self, options: &str) -> Result<String> {
        self.call("resolve", &[], options)
    }
    /// Ends a merge whose conflicts are decided. Options: branch.
    pub fn finish(&self, options: &str) -> Result<String> {
        self.call("finish", &[], options)
    }
    /// Gives a merge up. Options: branch.
    pub fn stop(&self, options: &str) -> Result<()> {
        self.call("stop", &[], options).map(|_| ())
    }
    /// Puts changes aside. Options: branch.
    pub fn stash(&self, note: &str, options: &str) -> Result<String> {
        self.call("stash", &[("note", quote(note))], options)
    }
    /// They are in the details.
    pub fn stashes(&self) -> Result<String> {
        self.call("stashes", &[], "")
    }
    /// Brings them back. Options: name, branch.
    pub fn unstash(&self, options: &str) -> Result<String> {
        self.call("unstash", &[], options)
    }
    /// Forgets them. Options: name.
    pub fn unstash_drop(&self, options: &str) -> Result<String> {
        self.call("unstash_drop", &[], options)
    }
    /// Removes versions that nothing needs. Options: days, dry, deep.
    pub fn clean(&self, options: &str) -> Result<String> {
        self.call("clean", &[], options)
    }
    /// Stores a version whole.
    pub fn complete(&self, version: &str) -> Result<()> {
        self.call("complete", &[("version", quote(version))], "").map(|_| ())
    }
    /// Every byte: `{"bad","details"}`. Options: version.
    pub fn verify(&self, options: &str) -> Result<String> {
        self.call("verify", &[], options)
    }
    /// The lookup file is lost: made again from the version files.
    pub fn rebuild(&self) -> Result<String> {
        self.call("rebuild", &[], "")
    }
    /// These rows leave EVERY version. tests: `[[column, op, value, value2], ..]`. Options: any, database, table.
    pub fn purge(&self, tests: &str, options: &str) -> Result<String> {
        self.call("purge", &[("where", tests.to_string())], options)
    }
}
