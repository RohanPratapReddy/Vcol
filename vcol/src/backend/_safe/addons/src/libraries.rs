//! Libraries in other languages, attached to an add-on (.dmp/design/addon-libraries.md). Vcol brings a host for each language (utils/addons/hosts); `vcol addon attach` registers the host with
//! a copy of the library as an ordinary add-on, so every rule of the port holds for it. Here: what a host says it has found (`look`), read behind its locks and checked before anything
//! of it reaches Vcol. A host that lies is a program like any other: its answer is checked, never believed.
use crate::json::Json;
use crate::picture::quote;
use crate::registry;
use crate::words::Limits;
use crate::{Refusal, Result};

/// The three groups of `look`, and how many of each at most.
const GROUPS: [&str; 3] = ["ready", "word", "not"];
const MOST: usize = 100_000;

fn short(s: &str, most: usize) -> String {
    let t: String = s.chars().filter(|c| !c.is_control()).take(most).collect();
    if s.chars().count() > most { format!("{t}..") } else { t }
}
/// Checks the answer of `look` and writes it again, with only what it may say: {"ready":[{"call","name","from"}],"word":[{"call","why"}],"not":[{"call","why"}]}.
pub fn checked(b: &[u8]) -> Result<String> {
    let r = Json::parse(b).map_err(|_| Refusal::Broken("its list of functions is no JSON".into()))?;
    let Json::Object(_) = &r.value else { return Err(Refusal::Broken("its list of functions is no object".into())) };
    let mut out = String::from("{");
    for (g, group) in GROUPS.iter().enumerate() {
        let items = match r.value.get(group) { Some(Json::List(l)) => l.as_slice(), None => &[], Some(_) => return Err(Refusal::Broken(format!("\"{group}\" in its list of functions is no list"))) };
        if items.len() > MOST { return Err(Refusal::Broken(format!("it names more than {MOST} functions"))); }
        if g > 0 { out.push(','); }
        quote(&mut out, group);
        out.push_str(":[");
        for (k, x) in items.iter().enumerate() {
            let Some(call) = x.get("call").and_then(Json::text) else { return Err(Refusal::Broken("a function in its list has no \"call\"".into())) };
            if k > 0 { out.push(','); }
            out.push_str("{\"call\":");
            quote(&mut out, &short(call, 300));
            for key in if g == 0 { &["name", "from"][..] } else { &["why"][..] } {
                if let Some(v) = x.get(key) {
                    let Some(t) = v.text() else { return Err(Refusal::Broken(format!("\"{key}\" of {} is no text", short(call, 60)))) };
                    out.push(',');
                    quote(&mut out, key);
                    out.push(':');
                    quote(&mut out, &short(t, if *key == "why" { 400 } else { 200 }));
                }
            }
            out.push('}');
        }
        out.push(']');
    }
    out.push('}');
    Ok(out)
}
/// `vcol addon look NAME`: the host of NAME loads its library behind the locks of NAME and says what it found. Not only when it is on: the owner looks before switching it on.
pub fn look(name: &str) -> Result<String> {
    let r = registry::current()?;
    let e = r.find(name)?;
    let limits = Limits { seconds: Limits::default().seconds.max(60), ..Limits::default() };      /* Java and numpy take a while to load the first time */
    let l = e.launch(limits, 1, 0, vec!["look".into()])?;
    let (out, code, said) = crate::process::once(&l, 4 << 20)?;
    if code != 0 { return Err(Refusal::Broken(format!("'look' ended with {code}{said}"))); }
    checked(&out)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn answers() {
        let good = br#"{"ready":[{"call":"m.f","name":"F","from":"types","extra":1}],"word":[{"call":"m.g","why":"the type of x"}]}"#;
        assert_eq!(checked(good).unwrap(), r#"{"ready":[{"call":"m.f","name":"F","from":"types"}],"word":[{"call":"m.g","why":"the type of x"}],"not":[]}"#);
        for bad in [&b"[]"[..], b"{\"ready\":1}", b"{\"ready\":[{\"name\":\"F\"}]}", b"{\"word\":[{\"call\":\"x\",\"why\":3}]}", b"no"] { assert!(checked(bad).is_err(), "{}", String::from_utf8_lossy(bad)); }
        let long = format!("{{\"not\":[{{\"call\":\"{}\\u0007\",\"why\":\"w\"}}]}}", "a".repeat(400));
        let c = checked(long.as_bytes()).unwrap();
        assert!(c.contains("..") && !c.contains('\u{7}'));
    }
}
