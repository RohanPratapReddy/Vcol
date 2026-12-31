//! An add-on with functions for formulas and SQL, and nothing else.
//!
//!     vcol addon add target/release/examples/shop
//!     vcol addon try SHOP.PRICE 100 0.2            =SHOP.PRICE([net], 0.2)            SELECT shop.price(net, 0.2) FROM sales
//!
//! For the tests it also has functions that answer wrongly on purpose, by the first input: SHOP.WRONG.
use vcol_addons::columns::Column;
use vcol_addons::author::Addon;
use vcol_addons::{Refusal, Result};

fn price(c: &[Column], rows: u32) -> Result<(Vec<Column>, Vec<(u32, String)>)> {
    let (mut v, mut failed) = (Vec::with_capacity(rows as usize), Vec::new());
    for k in 0..rows {
        let net = c[0].number_at(k);
        let rate = c.get(1).and_then(|r| r.number_at(k)).unwrap_or(0.2);
        match net {
            Some(n) if n < 0.0 => { failed.push((k, "a price below 0".into())); v.push(None); }
            Some(n) => v.push(Some(n * (1.0 + rate))),
            None => v.push(None),
        }
    }
    Ok((vec![Column::numbers(&v)], failed))
}
fn label(c: &[Column], rows: u32) -> Result<(Vec<Column>, Vec<(u32, String)>)> {
    let v: Vec<Option<String>> = (0..rows).map(|k| c[0].text_at(k).map(|t| format!("[{}]", t.to_uppercase()))).collect();
    Ok((vec![Column::texts(&v.iter().map(Option::as_deref).collect::<Vec<_>>())], vec![]))
}
fn total(c: &[Column], rows: u32) -> Result<(Vec<Column>, Vec<(u32, String)>)> {
    let s: f64 = (0..rows).filter_map(|k| c[0].number_at(k)).sum();
    Ok((vec![Column::numbers(&[Some(s)])], vec![]))
}
/// 1: one row too few, 2: a text instead of a number, 3: hangs, 4: ends, 5: the whole block fails, else as PRICE.
fn wrong(c: &[Column], rows: u32) -> Result<(Vec<Column>, Vec<(u32, String)>)> {
    match c[0].number_at(0).unwrap_or(0.0) as i64 {
        1 => Ok((vec![Column::numbers(&vec![Some(1.0); rows.saturating_sub(1) as usize])], vec![])),
        2 => Ok((vec![Column::texts(&vec![Some("x"); rows as usize])], vec![])),
        3 => loop { std::thread::sleep(std::time::Duration::from_secs(60)); },
        4 => std::process::exit(3),
        5 => Err(Refusal::Unsupported("this block cannot be worked out".into())),
        _ => price(c, rows),
    }
}
fn main() -> Result<()> {
    let mut a = Addon::new("shop", "1.0", "Apache-2.0")?;
    a.function("PRICE", &["net number", "rate number = 0.2"], "number", "row", true, "the price with tax", price)?
        .function("LABEL", &["name text"], "text", "row", true, "a name as a label", label)?
        .function("TOTAL", &["values number"], "number", "all", true, "the sum of a column", total)?
        .function("WRONG", &["how number"], "number", "row", false, "answers wrongly on purpose, for tests", wrong)?;
    std::process::exit(a.main())
}
