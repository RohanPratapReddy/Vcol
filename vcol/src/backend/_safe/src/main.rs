//! `vcol-safe verify FILE`, `vcol-safe inspect FILE`. Ends with 0 only if everything asked for was checked and right.
#![forbid(unsafe_code)]
use std::path::PathBuf;
use std::process::ExitCode;
use vcol_safe::{boxes, error::printable, reader, sign, Error, Limits, OpenOptions, PublicKey, SafeBox, SafeFile};
#[cfg(feature = "aead")]
use vcol_safe::{keys, Password, SealKey, SealedFile, SetSeal};

const HELP: &str = "vcol-safe verify FILE [--key PUBLIC.pem].. [--sig FILE.sig] [--file NAME] [--version LOWEST] [--no-nan]
vcol-safe inspect FILE [the same]
      seals: [--seal-key NAME.pub].. [--seal-password-file FILE] [--need-seal] [--min-seal N] [--seal-set TABLE.ptn.lku] [--sealed-only]
Checks every byte and value of a safe .vcol file, of a database or of a table with changes whose images are all safe. With --key it must also be signed by one of these keys: by the block
inside the file, or by --sig. With --seal-key or --seal-password-file it must be sealed by one of them; --sealed-only checks
that and nothing else, also of databases, archives and tables with changes: every byte is the one that was sealed. 0: all is right; 1: refused; 2: wrong use.";

/// A column in a line, and its fields below it.
fn show(c: &vcol_safe::Visible, deep: usize) {
    let shape = if c.shape.is_empty() { String::new() } else { format!(" {:?}", c.shape) };
    let names = if c.names.is_empty() { String::new() } else { format!(" of {} names", c.names.len()) };
    println!("{:w$}{}: {}{shape}{names}, {} nulls", "", printable(&c.name), c.ty, c.nulls, w = 2 * deep);
    c.fields.iter().for_each(|f| show(f, deep + 1));
}

struct Args {
    inspect: bool,
    path: PathBuf,
    options: OpenOptions,
    file: Option<String>,
    version: Option<u64>,
    sealed_only: bool,
}
fn args() -> Result<Args, String> {
    let mut it = std::env::args_os().skip(1);
    let cmd = it.next().ok_or("")?;
    let inspect = match cmd.to_str() { Some("verify") => false, Some("inspect") => true, _ => return Err(String::new()) };
    let (mut path, mut a) = (None, Args { inspect, path: PathBuf::new(), options: OpenOptions::default(), file: None, version: None, sealed_only: false });
    #[cfg(feature = "aead")]
    let mut set = None;
    while let Some(x) = it.next() {
        let mut value = || it.next().ok_or_else(|| format!("{} needs a value", x.to_string_lossy()));
        match x.to_str() {
            Some("--key") => {
                let p = PathBuf::from(value()?);
                let b = reader::load(&p, 4096).map_err(|e| format!("{}: {e}", p.display()))?;
                a.options.keys.push(PublicKey::from_pem(&String::from_utf8_lossy(&b)).map_err(|e| format!("{}: {e}", p.display()))?);
            }
            Some("--sig") => {
                let p = PathBuf::from(value()?);
                a.options.signature = Some(reader::load(&p, sign::MAX_DETACHED).map_err(|e| format!("{}: {e}", p.display()))?);
            }
            Some("--file") => a.file = Some(value()?.into_string().map_err(|_| "--file: not UTF-8")?),
            Some("--version") => a.version = Some(value()?.to_str().and_then(|v| v.parse().ok()).ok_or("--version: not a number")?),
            Some("--no-nan") => a.options.limits = Limits { no_nan: true, ..a.options.limits },
            #[cfg(feature = "aead")]
            Some("--seal-key") => {
                let p = PathBuf::from(value()?);
                let b = reader::load(&p, keys::MAX_KEY_FILE).map_err(|e| format!("{}: {e}", p.display()))?;
                a.options.seal_keys.push(SealKey::from_text(&b, None, &Limits::default()).map_err(|e| format!("{}: {e}", p.display()))?);
            }
            #[cfg(feature = "aead")]
            Some("--seal-password-file") => {
                let p = PathBuf::from(value()?);
                let b = reader::load(&p, 4096).map_err(|e| format!("{}: {e}", p.display()))?;
                let n = b.iter().rposition(|c| !matches!(c, b'\n' | b'\r')).map_or(0, |k| k + 1);
                if n == 0 {
                    return Err(format!("{}: no password in it", p.display()));
                }
                a.options.seal_password = Some(Password::new(&b[..n]));
            }
            #[cfg(feature = "aead")]
            Some("--seal-set") => set = Some(PathBuf::from(value()?)),
            #[cfg(feature = "aead")]
            Some("--sealed-only") => a.sealed_only = true,
            #[cfg(feature = "aead")]
            Some("--need-seal") => a.options.need_seal = true,
            #[cfg(feature = "aead")]
            Some("--min-seal") => a.options.min_seal = value()?.to_str().and_then(|v| v.parse().ok()).ok_or("--min-seal: not a number")?,
            Some(o) if o.starts_with("--") => return Err(format!("unknown option {o}")),
            _ if path.is_none() => path = Some(PathBuf::from(x)),
            _ => return Err("one file at a time".into()),
        }
    }
    if a.options.keys.is_empty() && (a.options.signature.is_some() || a.file.is_some() || a.version.is_some()) {
        return Err("a signature means nothing without a --key that is trusted".into());
    }
    #[cfg(feature = "aead")]
    if let Some(p) = set {
        let b = reader::load(&p, 1 << 31).map_err(|e| format!("{}: {e}", p.display()))?;
        let s = SetSeal::open(&b, &a.options.seal_keys, a.options.seal_password.as_ref(), a.options.min_seal, &a.options.limits).map_err(|e| format!("{}: {e}", p.display()))?;
        a.options.seal_set = Some(std::sync::Arc::new(s));
    }
    a.path = path.ok_or("no file")?;
    Ok(a)
}
fn run(a: &Args) -> Result<(), Error> {
    #[cfg(feature = "aead")]
    if a.sealed_only {
        let f = SealedFile::open_from(std::fs::File::open(&a.path)?, &a.options)?;
        f.check_all()?;
        println!("sealed by {}, seal {}: every byte of {} is as it was sealed. Its values were not looked at", f.seal().proven_by, f.seal().number, f.size());
        return Ok(());
    }
    let f = match SafeFile::open(&a.path, &a.options) {
        Err(Error::UnsupportedProfile { reason }) if reason == boxes::WHY => return many(a),
        f => f?,
    };
    if let Some(s) = f.signed() {
        s.demand(a.file.as_deref(), a.version)?;
        println!("signed by {}", s.key);
        for (n, v) in &s.attributes {
            println!("  {} = {}", printable(n), printable(v));
        }
    }
    #[cfg(feature = "aead")]
    let sealed = f.seal().filter(|s| !s.proven_by.is_empty());
    #[cfg(feature = "aead")]
    if let Some(s) = sealed {
        println!("sealed by {}, seal {}", s.proven_by, s.number);
        for (n, v) in &s.attributes {
            println!("  {} = {}", printable(n), printable(v));
        }
    }
    #[cfg(not(feature = "aead"))]
    let sealed: Option<()> = None;
    if f.signed().is_none() && sealed.is_none() {
        println!("verified: the file agrees with itself. Nothing says who made it");
    }
    println!("{} rows, {} columns", f.rows(), f.columns().len());
    for c in f.columns().iter().filter(|_| a.inspect) {
        show(c, 1);
    }
    Ok(())
}
/// A database, or a table with changes.
fn many(a: &Args) -> Result<(), Error> {
    let f = SafeBox::open(&a.path, &a.options)?;
    #[cfg(feature = "aead")]
    let sealed = f.seal().filter(|s| !s.proven_by.is_empty()).map(|s| println!("sealed by {}, seal {}", s.proven_by, s.number));
    #[cfg(not(feature = "aead"))]
    let sealed: Option<()> = None;
    if sealed.is_none() {
        println!("verified: the file agrees with itself. Nothing says who made it");
    }
    println!("{} tables", f.tables().len());
    for t in f.tables().iter().filter(|_| a.inspect) {
        println!("  {}{}{}: {} rows", printable(&t.database), if t.database.is_empty() { "" } else { "/" }, printable(&t.name), t.rows);
        for (n, ty) in &t.columns {
            println!("    {}: {ty}", printable(n));
        }
    }
    Ok(())
}
fn main() -> ExitCode {
    match args() {
        Err(e) => {
            eprintln!("{e}{}{HELP}", if e.is_empty() { "" } else { "\n" });
            ExitCode::from(2)
        }
        Ok(a) => match run(&a) {
            Ok(()) => ExitCode::SUCCESS,
            Err(e) => {
                eprintln!("{}: {e}", a.path.display());
                ExitCode::from(1)
            }
        },
    }
}
