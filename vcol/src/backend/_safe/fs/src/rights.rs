//! Users, groups, roles and rules: checked once, then asked what somebody may do. `right = (class | GRANTs) & LIMITs & !DENYs`.
use crate::image::{next_id, Reader};
use crate::limits::{ADMIN, EVERYBODY, FIRST, GROUPS_DEEP, ID_MOST, PEOPLE_MOST};
use crate::masks::{Class, Kind, Perm};
use crate::{need, no, Refusal, Result};
use std::collections::{HashMap, HashSet};

#[derive(Clone, Copy, PartialEq, Eq)]
enum Sort { User, Users, Role, All }
struct Tenant { suspended: bool }
struct Principal { tenant: u64, sort: Sort, suspended: bool }
struct Member { of: u64, from: i64, to: i64 }
#[derive(Clone, Copy)]
enum Effect { Grant, Limit, Deny }
struct Rule { principal: u64, from: i64, to: i64, effect: Effect, mask: u16, this: bool, below: bool }
struct Policy { tenant: u64, enabled: bool, rules: Vec<Rule> }
/// All that a user is in, at this moment.
struct Known { user: u64, now: i64, is: HashSet<u64> }

pub struct Rights { tenants: HashMap<u64, Tenant>, principals: HashMap<u64, Principal>, members: HashMap<u64, Vec<Member>>, policies: HashMap<u64, Policy>, known: Option<Known> }
/// One folder on the way, or the entry itself (`here`).
pub struct Step { pub policy: u64, pub own_grants: bool, pub here: bool }
/// `tenant`: whose the entry is, 0: nobody's.
pub struct Ask { pub user: u64, pub now: i64, pub tenant: u64, pub mode: u32, pub perm: u64, pub kind: u32, pub owner: u64, pub group: u64 }
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Answer { pub right: u16, pub class: u16, pub grant: u16, pub limit: u16, pub deny: u16, pub who: u32 }

impl Rights {
    pub fn open(p: &[u8]) -> Result<Rights> {
        let mut r = Reader::new(p, b"VFSR")?;
        let (np, nm, no_, nr, nt) = (r.u32()?, r.u32()?, r.u32()?, r.u32()?, r.u32()?);
        let most = PEOPLE_MOST as usize;
        let mut x = Rights { tenants: HashMap::new(), principals: HashMap::new(), members: HashMap::new(), policies: HashMap::new(), known: None };
        let mut homes = HashSet::new();
        for _ in 0..r.count(nt, most, 24)? {
            let (id, home, suspended, zero) = (r.u64()?, r.u64()?, r.u32()?, r.u32()?);
            next_id(id, FIRST)?;
            next_id(home, FIRST)?;
            need(suspended <= 1 && zero == 0, "a tenant is damaged")?;
            need(homes.insert(home), "two tenants have the same folder")?;
            if x.tenants.insert(id, Tenant { suspended: suspended == 1 }).is_some() { return no(format!("tenant {id} is there twice")); }
        }
        for _ in 0..r.count(np, most, 24)? {
            let (id, tenant, sort, suspended) = (r.u64()?, r.u64()?, r.u32()?, r.u32()?);
            let sort = match sort { 1 => Sort::User, 2 => Sort::Users, 3 => Sort::Role, 4 => Sort::All, _ => return no(format!("principal {id} is of no known kind")) };
            need((id == EVERYBODY) == (sort == Sort::All) && (id >= FIRST || id == ADMIN || id == EVERYBODY) && id < ID_MOST, "a principal has an id that cannot be")?;
            need(suspended <= 1 && (suspended == 0 || (sort == Sort::User && id != ADMIN)), "somebody is suspended who cannot be")?;
            need(tenant == 0 || (id >= FIRST && x.tenants.contains_key(&tenant)), "a principal belongs to a tenant that is not there")?;
            if x.principals.insert(id, Principal { tenant, sort, suspended: suspended == 1 }).is_some() { return no(format!("principal {id} is there twice")); }
        }
        need(x.principals.get(&ADMIN).is_some_and(|a| a.sort == Sort::User) && x.principals.contains_key(&EVERYBODY), "the administrator or everybody is missing")?;
        for _ in 0..r.count(nm, most, 32)? {
            let (member, of, from, to) = (r.u64()?, r.u64()?, r.i64()?, r.i64()?);
            let (Some(a), Some(b)) = (x.principals.get(&member), x.principals.get(&of)) else { return no("a membership of somebody who is not there") };
            need(a.sort != Sort::All && matches!(b.sort, Sort::Users | Sort::Role) && a.tenant == b.tenant && from < to, "a membership that cannot be")?;
            let l = x.members.entry(member).or_default();
            l.push(Member { of, from, to });
        }
        for (id, l) in &x.members {
            let mut seen = HashSet::new();
            if !l.iter().all(|m| seen.insert(m.of)) { return no(format!("{id} is a member of the same group twice")); }
        }
        x.no_circles()?;
        for _ in 0..r.count(no_, most, 24)? {
            let (id, tenant, enabled, zero) = (r.u64()?, r.u64()?, r.u32()?, r.u32()?);
            next_id(id, FIRST)?;
            need(enabled <= 1 && zero == 0, "a policy is damaged")?;
            if x.policies.insert(id, Policy { tenant, enabled: enabled == 1, rules: Vec::new() }).is_some() { return no(format!("policy {id} is there twice")); }
        }
        let mut ids = HashSet::new();
        for _ in 0..r.count(nr, most, 64)? {
            let (id, policy, principal, by, from, to) = (r.u64()?, r.u64()?, r.u64()?, r.u64()?, r.i64()?, r.i64()?);
            let (effect, mask, reach, zero) = (r.u32()?, r.u32()?, r.u32()?, r.u32()?);
            let bad = |why: &str| Refusal(format!("rule {id}: {why}"));
            next_id(id, FIRST)?;
            if !ids.insert(id) { return Err(bad("it is there twice")); }
            let effect = match effect { 1 => Effect::Grant, 2 => Effect::Limit, 3 => Effect::Deny, _ => return Err(bad("an unknown effect")) };
            let mask = u16::try_from(mask).ok().filter(|&m| m != 0).ok_or_else(|| bad("a mask that cannot be"))?;
            if !(1..=3).contains(&reach) || zero != 0 || from >= to { return Err(bad("it is damaged")); }
            let (Some(to_whom), true) = (x.principals.get(&principal), x.principals.contains_key(&by)) else { return Err(bad("it is for or by somebody who is not there")) };
            let p = x.policies.get_mut(&policy).ok_or_else(|| bad("its policy is not there"))?;
            if principal != EVERYBODY && to_whom.tenant != p.tenant { return Err(bad("it is for somebody of another tenant")); }
            p.rules.push(Rule { principal, from, to, effect, mask, this: reach & 1 != 0, below: reach & 2 != 0 });
        }
        r.end()?;
        Ok(x)
    }
    /// Takes away, again and again, all who have no members left. Who remains lies in a circle; how often it takes says how deep groups lie in each other. Times are not looked at.
    fn no_circles(&self) -> Result<()> {
        let mut members: HashMap<u64, u32> = HashMap::new();
        for m in self.members.values().flatten() { *members.entry(m.of).or_default() += 1; }
        let mut now: Vec<u64> = self.principals.keys().copied().filter(|id| !members.contains_key(id)).collect();
        let (mut left, mut deep) = (self.principals.len(), 0u32);
        while !now.is_empty() {
            left -= now.len();
            need(deep <= GROUPS_DEEP, "too many groups in each other")?;
            deep += 1;
            let mut next = Vec::new();
            for m in now.iter().filter_map(|id| self.members.get(id)).flatten() {
                if let Some(n) = members.get_mut(&m.of) { *n -= 1; if *n == 0 { next.push(m.of); } }
            }
            now = next;
        }
        need(left == 0, "groups are members of each other in a circle")
    }
    /// All that this user is in now, everybody included. Kept while the same is asked again for the same moment.
    fn know(&mut self, user: u64, now: i64) -> Result<()> {
        if self.known.as_ref().is_some_and(|k| k.user == user && k.now == now) { return Ok(()); }
        need(self.principals.get(&user).is_some_and(|p| p.sort == Sort::User), "there is no such user")?;
        let (mut is, mut todo) = (HashSet::from([user, EVERYBODY]), vec![user]);
        while let Some(id) = todo.pop() {      // open() has seen that there are no circles; the set would end one, too
            for m in self.members.get(&id).into_iter().flatten() { if m.from <= now && now < m.to && is.insert(m.of) { todo.push(m.of); } }
        }
        self.known = Some(Known { user, now, is });
        Ok(())
    }
    pub fn right(&mut self, a: &Ask, steps: &[Step]) -> Result<Answer> {
        let kind = match a.kind { 1 => Kind::Folder, 2 => Kind::File, 3 => Kind::Link, _ => return no("unknown kind") };
        let perm = Perm::new(a.mode, a.perm, kind)?;
        let Some((last, above)) = steps.split_last() else { return no("no way to the entry was given") };
        need(last.here && above.iter().all(|s| !s.here) && a.owner != 0, "the way to the entry is not whole")?;
        self.know(a.user, a.now)?;
        let Some(k) = &self.known else { return no("there is no such user") };
        let who = if a.owner == a.user { Class::Owner } else if a.group != 0 && k.is.contains(&a.group) { Class::Group } else { Class::Others };
        let mut o = Answer { right: 0, class: 0, grant: 0, limit: u16::MAX, deny: 0, who: who as u32 };
        // GRANTs count only from the last entry on that wants its own; LIMITs and DENYs from everywhere.
        let own = steps.iter().rposition(|s| s.own_grants).unwrap_or(0);
        for (i, s) in steps.iter().enumerate() {
            if s.policy == 0 { continue; }
            let p = self.policies.get(&s.policy).ok_or_else(|| Refusal(format!("policy {} is not there", s.policy)))?;
            if !p.enabled { continue; }
            for r in p.rules.iter().filter(|r| if s.here { r.this } else { r.below }) {
                if a.now < r.from || a.now >= r.to || !k.is.contains(&r.principal) { continue; }
                match r.effect { Effect::Grant => if i >= own { o.grant |= r.mask; }, Effect::Limit => o.limit &= r.mask, Effect::Deny => o.deny |= r.mask }
            }
        }
        // Nobody reaches into the folder of another tenant but the administrator, and nobody at all from a suspended one.
        let out = |p: &Principal| p.suspended || (p.tenant != 0 && self.tenants.get(&p.tenant).is_none_or(|t| t.suspended)) || (p.tenant != a.tenant && a.user != ADMIN);
        if self.principals.get(&a.user).is_none_or(out) { return Ok(Answer { right: 0, class: 0, grant: 0, limit: 0, deny: 0, who: who as u32 }); }
        o.class = perm.class(kind, who);
        o.right = (o.class | o.grant) & o.limit & !o.deny;
        Ok(o)
    }
}
