//! When, where and how an add-on may be used. Written as `until=2027-06-30 use=video in="/data/my films.vcol"`. What is not known is an error: a mistyped word must not allow anything.
#![forbid(unsafe_code)]
use crate::words::{listed, printable, Limits, Operation, ShortName, Use};
use crate::{invalid, Refusal, Result};
use std::fmt::{self, Write};
use std::path::{Component, Path};

listed! {
    /// Which program of Vcol asks.
    Asker { Cli = 1, "cli"; Program = 2, "program"; Server = 4, "server"; }
}
listed! {
    /// What the launcher closes. Bits; the numbers also stand in utils/addons/launch.c.
    Lock { Files = 1, "files"; Network = 2, "network"; Programs = 4, "programs"; Memory = 8, "memory"; }
}
pub const ALL_LOCKS: u8 = 15;
listed! {
    /// Hardware that an add-on may use to be faster: graphics cards, and chips for neural networks. Bits, as in utils/addons/launch.c.
    Device { Gpu = 1, "gpu"; Npu = 2, "npu"; }
}
/// Those of `allowed` that this computer has. Where the system does not show them as files, the add-on finds out by itself.
pub fn devices_here(allowed: u8) -> u8 {
    if !cfg!(target_os = "linux") { return allowed; }
    let any = |all: &[&str]| all.iter().any(|p| Path::new(p).exists());
    let gpu = any(&["/dev/nvidiactl", "/dev/dri", "/dev/dxg", "/dev/kfd"]);
    allowed & (if gpu { Device::Gpu.number() } else { 0 } | if any(&["/dev/accel"]) { Device::Npu.number() } else { 0 })
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
pub struct Date { pub year: i32, pub month: u8, pub day: u8 }

/// The clock of this computer, in its own time zone.
#[derive(Debug, Clone, Copy)]
pub struct Now {
    pub date: Date,
    pub hour: u8,
    /// 0: Monday.
    pub weekday: u8,
    /// Seconds since 1970, for counting requests in an hour.
    pub seconds: i64,
}
impl Now {
    /// `offset`: minutes that the time here is ahead of UTC. C asks the system for it; Rust has no function for that.
    pub fn new(seconds: i64, offset: i32) -> Self {
        let here = seconds.saturating_add(i64::from(offset) * 60);
        let days = here.div_euclid(86_400);
        // from days to a date: counted in eras of 400 years that begin in March, so that the leap day is the last one of a year
        let z = days.clamp(-1_000_000_000, 1_000_000_000) + 719_468;
        let (era, doe) = (z.div_euclid(146_097), z.rem_euclid(146_097));
        let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
        let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        let mp = (5 * doy + 2) / 153;
        let month = if mp < 10 { mp + 3 } else { mp - 9 };
        let year = yoe + era * 400 + i64::from(month <= 2);
        Self {
            date: Date { year: year as i32, month: month as u8, day: (doy - (153 * mp + 2) / 5 + 1) as u8 },
            hour: (here.rem_euclid(86_400) / 3600) as u8,
            weekday: (days + 3).rem_euclid(7) as u8,
            seconds,
        }
    }
}

/// Where a request comes from, as Vcol itself knows it: nothing in it was read from a file of data.
#[derive(Debug, Clone)]
pub struct Place {
    pub asker: Asker,
    pub background: bool,
    pub account: Option<String>,
    /// The whole path of the file that is read.
    pub path: Option<String>,
}

#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Conditions {
    pub background: Option<bool>,
    pub until: Option<Date>,
    /// From, to; the second one does not belong to it. 22-06 goes over midnight.
    pub hours: Option<(u8, u8)>,
    /// Bits from Monday.
    pub days: Option<u8>,
    pub askers: Option<u8>,
    pub inside: Vec<String>,
    pub accounts: Vec<String>,
    pub systems: Vec<ShortName>,
    pub uses: Vec<Use>,
    pub utilities: Vec<ShortName>,
    pub codecs: Vec<ShortName>,
    pub pixels: Option<(u32, u32)>,
    /// Seconds a film or a sound may last.
    pub longest: Option<u32>,
    pub memory: Option<u64>,
    pub seconds: Option<u32>,
    pub processes: Option<u32>,
    /// Threads of one process.
    pub threads: Option<u32>,
    pub per_hour: Option<u32>,
    /// Locks that may be missing: only the owner can say so.
    pub without: u8,
    /// Hardware it may use: only the owner can say so, because drivers are a large way into the system.
    pub devices: u8,
    pub ask: Option<bool>,
    pub keep: Option<bool>,
}

const DAYS: [&str; 7] = ["mon", "tue", "wed", "thu", "fri", "sat", "sun"];

/// `a=b c="d e"` -> pairs. A quoted value has no way to hold a quote; no path or name needs one.
fn pairs(s: &str) -> Result<Vec<(String, String)>> {
    let mut v: Vec<(String, String)> = Vec::new();
    let mut rest = s.trim_start();
    while !rest.is_empty() {
        let (key, after) = rest.split_once('=').ok_or_else(|| Refusal::Invalid(format!("'{}': a condition looks like until=2027-06-30", printable(rest, 40))))?;
        let (value, next) = if let Some(q) = after.strip_prefix('"') {
            let (a, b) = q.split_once('"').ok_or_else(|| Refusal::Invalid("a quote that does not end".into()))?;
            if !b.is_empty() && !b.starts_with(char::is_whitespace) {
                return invalid("something stands right behind a quote");
            }
            (a, b)
        } else {
            after.split_at(after.find(char::is_whitespace).unwrap_or(after.len()))
        };
        if value.is_empty() || value.contains('"') || value.chars().any(crate::words::hidden) {
            return invalid(format!("{}: a value is missing, or has characters that cannot be there", printable(key, 40)));
        }
        if v.iter().any(|(k, _)| k == key) {
            return invalid(format!("{} stands there twice", printable(key, 40)));
        }
        v.push((key.into(), value.into()));
        rest = next.trim_start();
    }
    Ok(v)
}
fn number<T: std::str::FromStr + PartialOrd>(s: &str, least: T, most: T) -> Result<T> {
    let plain = !s.is_empty() && s.len() <= 10 && s.bytes().all(|b| b.is_ascii_digit());
    s.parse::<T>().ok().filter(|v| plain && *v >= least && *v <= most).ok_or_else(|| Refusal::Invalid(format!("'{}' is not a number that is allowed there", printable(s, 40))))
}
fn date(s: &str) -> Result<Date> {
    let p: Vec<&str> = s.split('-').collect();
    if p.len() != 3 || p[0].len() != 4 || p[1].len() != 2 || p[2].len() != 2 {
        return invalid(format!("'{}' is not a day like 2027-06-30", printable(s, 40)));
    }
    let (year, month) = (number::<i32>(p[0], 1970, 9999)?, number::<u8>(p[1], 1, 12)?);
    let leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    let last = match month { 2 => 28 + u8::from(leap), 4 | 6 | 9 | 11 => 30, _ => 31 };
    Ok(Date { year, month, day: number(p[2], 1, last)? })
}
fn yes(s: &str) -> Result<bool> {
    match s { "yes" => Ok(true), "no" => Ok(false), _ => invalid(format!("'{}' is neither yes nor no", printable(s, 40))) }
}
fn many<T>(s: &str, f: impl Fn(&str) -> Result<T>) -> Result<Vec<T>> {
    s.split(',').map(f).collect()
}
fn days(s: &str) -> Result<u8> {
    let day = |w: &str| DAYS.iter().position(|d| *d == w).ok_or_else(|| Refusal::Invalid(format!("'{}' is no day: mon, tue, wed, thu, fri, sat, sun", printable(w, 40))));
    let mut bits = 0;
    for part in s.split(',') {
        let (a, b) = match part.split_once('-') { Some((a, b)) => (day(a)?, day(b)?), None => (day(part)?, day(part)?) };
        let mut k = a;
        loop {
            bits |= 1 << k;
            if k == b { break; }
            k = (k + 1) % 7;
        }
    }
    Ok(bits)
}
/// A whole path without `..`: only such a one can be compared.
fn whole_path(s: &str) -> Result<String> {
    let p = Path::new(s);
    if p.is_absolute() && p.components().all(|c| !matches!(c, Component::ParentDir | Component::CurDir)) { Ok(s.into()) } else { invalid(format!("'{}': a whole path is needed, without '..'", printable(s, 200))) }
}
/// This system, as `on=` names it: linux-x86_64.
pub fn this_system() -> String {
    format!("{}-{}", std::env::consts::OS, std::env::consts::ARCH)
}

impl Conditions {
    /// `owner`: may loosen what Vcol does by itself (`keep`, `locks`). A wrapper may not.
    pub fn parse(s: &str, owner: bool) -> Result<Self> {
        let mut c = Self::default();
        for (key, v) in pairs(s)? {
            let v = v.as_str();
            let r: Result<()> = (|| {
                match key.as_str() {
                    "when" => c.background = Some(match v { "query" => false, "any" => true, _ => return invalid("when is query or any") }),
                    "until" => c.until = Some(date(v)?),
                    "hours" => {
                        let (a, b) = v.split_once('-').ok_or_else(|| Refusal::Invalid("hours look like 08-18".into()))?;
                        let h = (number(a, 0, 23)?, number(b, 0, 24)?);
                        if h.0 == h.1 { return invalid("these hours are none"); }
                        c.hours = Some(h);
                    }
                    "days" => c.days = Some(days(v)?),
                    "where" => c.askers = Some(many(v, Asker::from_word)?.into_iter().fold(0, |a, x| a | x.number())),
                    "in" => c.inside = many(v, whole_path)?,
                    "for-users" => c.accounts = many(v, |x| if x.is_empty() { invalid("an account without a name") } else { Ok(x.to_owned()) })?,
                    "on" => c.systems = many(v, |x| ShortName::new(&x.replace('_', "-")))?,
                    "use" => c.uses = many(v, Use::from_word)?,
                    "utilities" => c.utilities = many(v, ShortName::new)?,
                    "codecs" => c.codecs = many(v, ShortName::new)?,
                    "most-pixels" => {
                        let (w, h) = v.split_once('x').ok_or_else(|| Refusal::Invalid("most-pixels looks like 3840x2160".into()))?;
                        c.pixels = Some((number(w, 1, 65_535)?, number(h, 1, 65_535)?));
                    }
                    "longest" => c.longest = Some(number(v, 1, 1_000_000_000)?),
                    "memory" => c.memory = Some(number(v, 16, 1 << 20)?),
                    "seconds" => c.seconds = Some(number(v, 1, 3600)?),
                    "processes" => c.processes = Some(number(v, 1, 256)?),
                    "threads" => c.threads = Some(number(v, 1, 1024)?),
                    "per-hour" => c.per_hour = Some(number(v, 1, 1_000_000_000)?),
                    "ask" => c.ask = Some(yes(v)?),
                    "keep" | "locks" | "devices" if !owner => return invalid("only the owner may set this, not the add-on"),
                    "keep" => c.keep = Some(yes(v)?),
                    "devices" if v == "none" => {}
                    "devices" => c.devices = many(v, Device::from_word)?.into_iter().fold(0, |a, x| a | x.number()),
                    "locks" if v == "all" => {}
                    "locks" => {
                        let w = v.strip_prefix("all-but-").ok_or_else(|| Refusal::Invalid("locks is all, or all-but-network, all-but-files,network ..".into()))?;
                        c.without = many(w, Lock::from_word)?.into_iter().fold(0, |a, x| a | x.number());
                    }
                    _ => return invalid("there is no such condition"),
                }
                Ok(())
            })();
            r.map_err(|e| Refusal::Invalid(format!("{}: {e}", printable(&key, 40))))?;
        }
        Ok(c)
    }

    /// Ok, or which condition says no. What cannot be decided is a no.
    pub fn allows(&self, name: &str, place: &Place, now: &Now) -> Result<()> {
        let no = |why: String| Err(Refusal::NotAllowed(format!("{name} may not be used here: {why}")));
        if place.background && self.background != Some(true) { return no("it is only for queries, not for work in the background".into()); }
        if let Some(d) = self.until { if now.date > d { return no(format!("it was allowed until {d}")); } }
        if let Some((a, b)) = self.hours {
            let in_it = if a < b { (a..b).contains(&now.hour) } else { now.hour >= a || now.hour < b };
            if !in_it { return no(format!("it is allowed from {a:02} to {b:02} o'clock")); }
        }
        if let Some(d) = self.days { if d >> now.weekday & 1 == 0 { return no("it is not allowed on this day of the week".into()); } }
        if let Some(w) = self.askers { if w & place.asker.number() == 0 { return no(format!("not from {}", place.asker)); } }
        if !self.inside.is_empty() && !place.path.as_deref().is_some_and(|p| self.inside.iter().any(|i| Path::new(p).starts_with(i) || std::fs::canonicalize(i).is_ok_and(|real| Path::new(p).starts_with(real)))) { return no("only in certain files".into()); }
        if !self.accounts.is_empty() && !place.account.as_deref().is_some_and(|a| self.accounts.iter().any(|x| x == a)) { return no("not for this account".into()); }
        if !self.systems.is_empty() {
            let here = this_system().replace('_', "-");
            if !self.systems.iter().any(|s| s.as_str() == here || s.as_str() == std::env::consts::OS) { return no(format!("not on {here}")); }
        }
        Ok(())
    }
    /// The part that says for what; it does not change while Vcol runs.
    pub fn covers(&self, operation: Operation, utility: &ShortName, codec: &ShortName) -> bool {
        (self.uses.is_empty() || self.uses.contains(&operation.serves())) && (self.utilities.is_empty() || self.utilities.contains(utility)) && (self.codecs.is_empty() || self.codecs.contains(codec))
    }
    pub fn fits(&self, name: &str, w: u32, h: u32, seconds: f64) -> Result<()> {
        if let Some((mw, mh)) = self.pixels {
            // an upright film is as large as one that lies
            if w.max(h) > mw.max(mh) || w.min(h) > mw.min(mh) { return Err(Refusal::NotAllowed(format!("{name} may not be used here: pictures are allowed up to {mw}x{mh}, this one has {w}x{h}"))); }
        }
        if let Some(l) = self.longest { if seconds > f64::from(l) { return Err(Refusal::NotAllowed(format!("{name} may not be used here: {l} seconds are allowed, this lasts {seconds:.0}"))); } }
        Ok(())
    }
    pub fn limit(&self, l: &mut Limits) {
        if let Some((w, h)) = self.pixels { let m = w.max(h); (l.width, l.height) = (l.width.min(m), l.height.min(m)); }
        if let Some(m) = self.memory { l.memory = l.memory.min(m); }
        if let Some(s) = self.seconds { l.seconds = l.seconds.min(s); }
    }
    /// Can never both be true at the same time in the same place. In doubt: false.
    pub fn apart(&self, o: &Self) -> bool {
        fn none<T: PartialEq>(a: &[T], b: &[T]) -> bool { !a.is_empty() && !b.is_empty() && !a.iter().any(|x| b.contains(x)) }
        let bits = |a: Option<u8>, b: Option<u8>| matches!((a, b), (Some(a), Some(b)) if a & b == 0);
        let paths = !self.inside.is_empty() && !o.inside.is_empty() && !self.inside.iter().any(|a| o.inside.iter().any(|b| Path::new(a).starts_with(b) || Path::new(b).starts_with(a)));
        none(&self.uses, &o.uses) || none(&self.codecs, &o.codecs) || none(&self.accounts, &o.accounts) || bits(self.askers, o.askers) || bits(self.days, o.days) || paths
    }
    /// Would `to` allow something that this one does not? In doubt: yes.
    pub fn widens(&self, to: &Self) -> bool {
        fn set<T: PartialEq>(a: &[T], b: &[T]) -> bool { !a.is_empty() && (b.is_empty() || b.iter().any(|x| !a.contains(x))) }
        fn most<T: PartialOrd>(a: Option<T>, b: Option<T>) -> bool { match (a, b) { (None, _) => false, (Some(_), None) => true, (Some(a), Some(b)) => b > a } }
        let bits = |a: Option<u8>, b: Option<u8>| match (a, b) { (None, _) => false, (Some(_), None) => true, (Some(a), Some(b)) => b & !a != 0 };
        (to.background == Some(true) && self.background != Some(true)) || most(self.until, to.until) || (self.hours.is_some() && self.hours != to.hours) || bits(self.days, to.days) || bits(self.askers, to.askers)
            || set(&self.inside, &to.inside) || set(&self.accounts, &to.accounts) || set(&self.systems, &to.systems) || set(&self.uses, &to.uses) || set(&self.utilities, &to.utilities) || set(&self.codecs, &to.codecs)
            || most(self.pixels.map(|p| u64::from(p.0) * u64::from(p.1)), to.pixels.map(|p| u64::from(p.0) * u64::from(p.1))) || most(self.longest, to.longest) || most(self.memory, to.memory) || most(self.seconds, to.seconds)
            || most(self.processes, to.processes) || most(self.per_hour, to.per_hour) || most(self.threads, to.threads) || to.devices & !self.devices != 0 || to.without & !self.without != 0 || (self.ask == Some(true) && to.ask != Some(true)) || (to.keep == Some(true) && self.keep != Some(true))
    }
}
impl fmt::Display for Date {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result { write!(f, "{:04}-{:02}-{:02}", self.year, self.month, self.day) }
}
/// As `parse` reads it.
impl fmt::Display for Conditions {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        fn join<T: fmt::Display>(v: &[T]) -> String { v.iter().map(T::to_string).collect::<Vec<_>>().join(",") }
        let bits = |v: u8, all: &[(u8, &str)]| all.iter().filter(|(b, _)| v & b != 0).map(|(_, w)| *w).collect::<Vec<_>>().join(",");
        let yes = |b: bool| if b { "yes" } else { "no" };
        let mut s = String::new();
        let mut put = |k: &str, v: String| { if !v.is_empty() { let q = if v.contains(char::is_whitespace) { "\"" } else { "" }; let _ = write!(s, "{}{k}={q}{v}{q}", if s.is_empty() { "" } else { " " }); } };
        if let Some(b) = self.background { put("when", if b { "any" } else { "query" }.into()); }
        if let Some(d) = self.until { put("until", d.to_string()); }
        if let Some((a, b)) = self.hours { put("hours", format!("{a:02}-{b:02}")); }
        if let Some(d) = self.days { put("days", bits(d, &std::array::from_fn::<_, 7, _>(|k| (1u8 << k, DAYS[k])))); }
        if let Some(w) = self.askers { put("where", bits(w, &[(1, "cli"), (2, "program"), (4, "server")])); }
        put("in", self.inside.join(","));
        put("for-users", self.accounts.join(","));
        put("on", join(&self.systems));
        put("use", join(&self.uses));
        put("utilities", join(&self.utilities));
        put("codecs", join(&self.codecs));
        if let Some((w, h)) = self.pixels { put("most-pixels", format!("{w}x{h}")); }
        if let Some(v) = self.longest { put("longest", v.to_string()); }
        if let Some(v) = self.memory { put("memory", v.to_string()); }
        if let Some(v) = self.seconds { put("seconds", v.to_string()); }
        if let Some(v) = self.processes { put("processes", v.to_string()); }
        if let Some(v) = self.threads { put("threads", v.to_string()); }
        if let Some(v) = self.per_hour { put("per-hour", v.to_string()); }
        if let Some(v) = self.ask { put("ask", yes(v).into()); }
        if let Some(v) = self.keep { put("keep", yes(v).into()); }
        if self.devices != 0 { put("devices", bits(self.devices, &[(1, "gpu"), (2, "npu")])); }
        if self.without != 0 { put("locks", format!("all-but-{}", bits(self.without, &[(1, "files"), (2, "network"), (4, "programs"), (8, "memory")]))); }
        f.write_str(&s)
    }
}
