//! What a wrapper says about itself when it is started as `describe`. What does not stand here does not exist for Vcol.
#![forbid(unsafe_code)]
use crate::conditions::Conditions;
use crate::functions::{self, Function};
use crate::message::{PROTOCOL, PROTOCOL_FUNCTIONS};
use crate::table::Row;
use crate::wire::{Dec, Enc};
use crate::words::{ShortName, Text, Use, Version};
use crate::{invalid, Result};

#[derive(Debug, Clone, PartialEq)]
pub struct Utility { pub name: ShortName, pub does: Use, pub about: Text }

/// A program that the wrapper starts itself: a path inside its folder, and what must lie there.
#[derive(Debug, Clone, PartialEq)]
pub struct Helper { path: String, sha256: [u8; 32] }
impl Helper {
    pub fn new(path: &str, sha256: [u8; 32]) -> Result<Self> {
        let good = (1..=200).contains(&path.len()) && path.split('/').all(|p| !p.is_empty() && p != "." && p != "..") && path.bytes().all(|b| b.is_ascii_alphanumeric() || b"._-/".contains(&b));
        if good { Ok(Self { path: path.into(), sha256 }) } else { invalid("a program of the add-on needs a path inside its folder, of letters, digits and . _ - /") }
    }
    pub fn path(&self) -> &str { &self.path }
    pub fn sha256(&self) -> &[u8; 32] { &self.sha256 }
}

#[derive(Debug, Clone, PartialEq)]
pub struct Description {
    pub name: ShortName,
    pub version: Version,
    pub licence: Text,
    pub utilities: Vec<Utility>,
    pub rows: Vec<Row>,
    pub helpers: Vec<Helper>,
    /// Only narrower than what the owner allows; as text, so that it is kept as it was said.
    pub conditions: Conditions,
    /// Functions for formulas (functions.rs); only in protocol 2. An add-on of protocol 1 has none.
    pub functions: Vec<Function>,
}
impl Description {
    pub fn write(&self, e: &mut Enc) {
        e.u32(if self.functions.is_empty() { PROTOCOL } else { PROTOCOL_FUNCTIONS }).text(self.name.as_str()).text(self.version.as_str()).text(self.licence.as_str());
        e.list(&self.utilities, |e, u| { e.text(u.name.as_str()).u8(u.does.number()).text(u.about.as_str()); });
        e.list(&self.rows, |e, r| r.write(e));
        e.list(&self.helpers, |e, h| { e.text(&h.path).bytes(&h.sha256); });
        e.text(&self.conditions.to_string());
        if !self.functions.is_empty() { e.list(&self.functions, |e, f| f.write(e)); }
    }
    pub fn read(d: &mut Dec<'_>) -> Result<Self> {
        let protocol = d.u32()?;
        if protocol != PROTOCOL && protocol != PROTOCOL_FUNCTIONS { return invalid(format!("it speaks version {protocol} of the messages, this Vcol speaks {PROTOCOL} and {PROTOCOL_FUNCTIONS}")); }
        let r = Self {
            name: ShortName::new(d.text(32)?)?,
            version: Version::new(d.text(32)?)?,
            licence: Text::new(d.text(800)?)?,
            utilities: d.list(64, |d| Ok(Utility { name: ShortName::new(d.text(32)?)?, does: Use::from_number(d.u8()?)?, about: Text::new(d.text(800)?)? }))?,
            rows: d.list(256, Row::read)?,
            helpers: d.list(16, |d| Helper::new(d.text(200)?, d.bytes(32)?.try_into().map_err(|_| crate::Refusal::Invalid("a SHA-256 of a wrong length".into()))?))?,
            conditions: Conditions::parse(d.text(4096)?, false)?,
            functions: if protocol == PROTOCOL_FUNCTIONS { d.list(2000, Function::read)? } else { Vec::new() },
        };
        if protocol == PROTOCOL_FUNCTIONS && r.functions.is_empty() { return invalid("version 2 of the messages without functions"); }
        r.check()?;
        Ok(r)
    }
    /// Complete in both directions: every utility has a row, every row a utility of the same use, and no question has two answers.
    pub fn check(&self) -> Result<()> {
        if self.utilities.is_empty() && self.functions.is_empty() { return invalid("it has no utilities and no functions"); }
        functions::check_all(self.name.as_str(), &self.functions)?;
        for (k, u) in self.utilities.iter().enumerate() {
            if self.utilities[..k].iter().any(|o| o.name == u.name) { return invalid(format!("the utility '{}' stands there twice", u.name)); }
            if !self.rows.iter().any(|r| r.utility == u.name) { return invalid(format!("the utility '{}' has no counterpart in Vcol: no row leads to it", u.name)); }
        }
        for (k, r) in self.rows.iter().enumerate() {
            let u = self.utilities.iter().find(|u| u.name == r.utility).ok_or_else(|| crate::Refusal::Invalid(format!("a row leads to '{}', and there is no such utility", r.utility)))?;
            if r.operation.serves() == crate::words::Use::Functions { return invalid(format!("the row of '{}' is for {}: functions are described as functions, not as rows", u.name, r.operation)); }
            if u.does != r.operation.serves() { return invalid(format!("the utility '{}' is for {}, and its row is for {}", u.name, u.does, r.operation)); }
            r.check()?;
            if let Some(o) = self.rows[..k].iter().find(|o| o.meets(r)) { return invalid(format!("'{}' and '{}' both answer {} for the same codec, and no condition keeps them apart", o.utility, r.utility, r.operation)); }
        }
        Ok(())
    }
    pub fn bytes(&self) -> Vec<u8> {
        let mut e = Enc::default();
        self.write(&mut e);
        e.0
    }
}
