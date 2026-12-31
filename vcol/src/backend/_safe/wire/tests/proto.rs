//! The table against app.proto and vcolnet.proto: names, numbers, types, what may come again and what excludes each other.
use std::collections::BTreeMap;
use vcol_safe_wire::table::{Is, Message, ASK, SAY};

type Fields = BTreeMap<u32, (String, String, bool, bool)>; // name, type, repeated, one of several
fn read(path: &str, all: &mut BTreeMap<String, Fields>) {
    let text = std::fs::read_to_string(path).unwrap_or_else(|e| panic!("{path}: {e}"));
    let text: String = text.lines().map(|l| l.split("//").next().unwrap()).collect::<Vec<_>>().join(" ");
    let mut words = Vec::new();
    let mut word = String::new();
    for c in text.chars() {
        if c.is_alphanumeric() || "_.\"".contains(c) { word.push(c); continue; }
        if !word.is_empty() { words.push(std::mem::take(&mut word)); }
        if "{};=".contains(c) { words.push(c.to_string()); }
    }
    let mut k = 0;
    while k < words.len() {
        if words[k] != "message" { k += 1; continue; }
        let (name, mut fields, mut deep, mut one) = (words[k + 1].clone(), Fields::new(), 1, false);
        k += 3;
        while deep > 0 {
            match words[k].as_str() {
                "oneof" => { one = true; deep += 1; k += 3; }
                "}" => { one = false; deep -= 1; k += 1; }
                _ => {
                    let many = words[k] == "repeated";
                    if many || words[k] == "optional" { k += 1; }
                    assert_eq!(words[k + 2], "=", "{name}: {:?}", &words[k..k + 4]);
                    let kind = words[k].rsplit('.').next().unwrap().to_string();
                    let old = fields.insert(words[k + 3].parse().unwrap(), (words[k + 1].clone(), kind, many, one));
                    assert!(old.is_none(), "{name}: a number twice");
                    k += 5;
                }
            }
        }
        assert!(all.insert(name.clone(), fields).is_none(), "{name} twice");
    }
}
fn same(m: &'static Message, all: &BTreeMap<String, Fields>, seen: &mut Vec<&'static str>) {
    if seen.contains(&m.name) { return; }
    seen.push(m.name);
    let there = all.get(m.name).unwrap_or_else(|| panic!("app.proto has no {}", m.name));
    let own: Vec<u32> = m.fields.iter().map(|f| f.no).collect();
    assert_eq!(own, there.keys().copied().collect::<Vec<_>>(), "{}: other fields in the table (left) than in the .proto. Change src/table.rs", m.name);
    assert!(m.fields.iter().filter(|f| f.many > 0).count() <= 2 && m.fields.len() <= 64, "{}: check.rs counts two", m.name);
    for f in m.fields {
        let (name, kind, many, one) = &there[&f.no];
        let is = match f.is {
            Is::Bool => "bool", Is::U32 => "uint32", Is::U64 => "uint64", Is::S64 => "sint64", Is::F64 => "double", Is::Type => "Type",
            Is::Text(_) | Is::Value(_) => "string", Is::Bytes(_) | Is::Exact(_) => "bytes", Is::In(m) => m.name,
        };
        assert_eq!((f.name, is, f.many > 0, f.one_of), (name.as_str(), kind.as_str(), *many, *one), "{}.{}", m.name, f.name);
        if let Is::In(m) = f.is { same(m, all, seen); }
    }
}
#[test]
fn the_table_is_the_proto() {
    let utils = concat!(env!("CARGO_MANIFEST_DIR"), "/../../utils");
    let mut all = BTreeMap::new();
    read(&format!("{utils}/app/app.proto"), &mut all);
    read(&format!("{utils}/socks/vcolnet.proto"), &mut all);
    let mut seen = Vec::new();
    same(&ASK, &all, &mut seen);
    same(&SAY, &all, &mut seen);
    let left: Vec<_> = all.keys().filter(|n| !seen.contains(&n.as_str())).collect();
    assert!(left.is_empty(), "messages that nothing uses: {left:?}");
}
