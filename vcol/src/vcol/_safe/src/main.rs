//! `vcol-safe verify FILE`, `vcol-safe inspect FILE`. Ends with 0 only if everything asked for was checked and right.
#![forbid(unsafe_code)]
use std::path::PathBuf;
use std::process::ExitCode;
use vcol_safe::{reader, sign, Error, Limits, OpenOptions, PublicKey, SafeFile};

const HELP: &str = "vcol-safe verify FILE [--key PUBLIC.pem].. [--sig FILE.sig] [--file NAME] [--version LOWEST] [--no-nan]
vcol-safe inspect FILE [the same]
Checks every byte and value of a safe .vcol file. With --key it must also be signed by one of these keys: by the block
inside the file, or by --sig. 0: all is right; 1: refused; 2: wrong use.";

struct Args {
    inspect: bool,
    path: PathBuf,
    options: OpenOptions,
    file: Option<String>,
    version: Option<u64>,
}
fn args() -> Result<Args, String> {
    let mut it = std::env::args_os().skip(1);
    let cmd = it.next().ok_or("")?;
    let inspect = match cmd.to_str() { Some("verify") => false, Some("inspect") => true, _ => return Err(String::new()) };
    let (mut path, mut a) = (None, Args { inspect, path: PathBuf::new(), options: OpenOptions::default(), file: None, version: None });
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
            Some(o) if o.starts_with("--") => return Err(format!("unknown option {o}")),
            _ if path.is_none() => path = Some(PathBuf::from(x)),
            _ => return Err("one file at a time".into()),
        }
    }
    if a.options.keys.is_empty() && (a.options.signature.is_some() || a.file.is_some() || a.version.is_some()) {
        return Err("a signature means nothing without a --key that is trusted".into());
    }
    a.path = path.ok_or("no file")?;
    Ok(a)
}
/// Text from a file for a terminal: no control characters.
fn plain(s: &str) -> String {
    s.chars().flat_map(|c| if c.is_control() { c.escape_unicode().collect::<Vec<_>>() } else { vec![c] }).collect()
}
fn run(a: &Args) -> Result<(), Error> {
    let f = SafeFile::open(&a.path, &a.options)?;
    if let Some(s) = f.signed() {
        s.demand(a.file.as_deref(), a.version)?;
        println!("signed by {}", s.key);
        for (n, v) in &s.attributes {
            println!("  {} = {}", plain(n), plain(v));
        }
    } else {
        println!("verified: the file agrees with itself. Nothing says who made it");
    }
    println!("{} rows, {} columns", f.rows(), f.columns().len());
    for c in f.columns().iter().filter(|_| a.inspect) {
        let shape = if c.shape.is_empty() { String::new() } else { format!(" {:?}", c.shape) };
        println!("  {}: {}{shape}, {} nulls", plain(&c.name), c.ty, c.nulls);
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
                eprintln!("{}: {}", a.path.display(), plain(&e.to_string()));
                ExitCode::from(1)
            }
        },
    }
}
