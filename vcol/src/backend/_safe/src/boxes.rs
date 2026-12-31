//! Files with more than one image (SPEC 15, 15.1, 19.13, 20): tables that rows were added to or that have changes waiting, and databases. Such a file is judged as a whole, one image after
//! the other, and none of it is held for longer than it is looked at. What was judged is known by its hashes, one for each MiB, and whatever is read later is compared with them first:
//! every image in it is a safe file in itself, and all that stands around them, lists, pages, registries, records of changes, is checked before a reader of another kind gets a byte of it.
//!
//! Not taken: old versions (their images hold differences that somebody would have to work out), a database whose log still has commits, and everything compressed, which archives always are.
//! What no list names any more (older generations, dead ranges) is not looked at, for no reader looks at it.
use crate::error::{bad, extent, need, printable, unsupported, Error, Result};
use crate::format::{slice, u16_at, u32_at, u64_at, zero, CONTAINER_TAIL, FOOTER_LEN, MIN_HLEN, NONE, IDENT_LEN};
use crate::integrity::{crc32, hash, Hash, Sha256Fn};
use crate::json::Json;
use crate::limits::Limits;
use crate::profile::{Type, Visible};
use crate::reader::{pread, OpenOptions, SafeFile, BOX};
use crate::prefix::{self, Bare};
use crate::repair;
#[cfg(feature = "aead")]
use crate::seal::Seal;
#[cfg(feature = "aead")]
use crate::through::Checked;
use std::collections::HashSet;
use std::fs::File;
use std::io::{Read, Seek, SeekFrom};
use std::path::Path;
use std::sync::Mutex;

/// What [`crate::SafeFile`] and [`crate::PartsFile`] say about a file that belongs here (`Error::UnsupportedProfile`).
pub const WHY: &str = BOX;
const TRAILER: u64 = 72;
const ENTRY: u64 = 48;
const PAGE_REF: u64 = 24;
const BOUND: u64 = 24;
const PAGE_ENTRIES: u64 = 64;
/// The least that a segment takes, with its entry.
const SEGMENT_LEAST: u64 = 208;
const JSON_MOST: u64 = 1 << 20;

/// A table in a file that was judged.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SafeTable {
    /// Empty in a file that is one table.
    pub database: String,
    pub name: String,
    /// As a reader sees it, with the changes that wait.
    pub rows: u64,
    pub columns: Vec<(String, Type)>,
}
/// See the head of this module.
pub struct SafeBox {
    held: Held,
    kind: u8,
    tables: Vec<SafeTable>,
    #[cfg(feature = "aead")]
    seal: Option<Seal>,
}
impl SafeBox {
    pub fn open(path: impl AsRef<Path>, options: &OpenOptions) -> Result<Self> {
        need!(std::fs::metadata(path.as_ref())?.is_file(), Error::Io(std::io::Error::new(std::io::ErrorKind::InvalidInput, "not a regular file")));
        Self::open_from(File::open(path)?, options)
    }
    /// Reads and judges all of it. No image in it may be larger than `max_file_bytes`, which is what is in memory at one time; the file itself may. With a seal every piece is compared first.
    pub fn open_from<R: Read + Seek + Send + 'static>(mut r: R, options: &OpenOptions) -> Result<Self> {
        need!(options.keys.is_empty() && options.signature.is_none(), Error::BadSignature { detail: "only a file with one image can have one: this one can be sealed".into() });
        let all = r.seek(SeekFrom::End(0))?;
        let size = repair::whole(all, &mut |off, len| pread(&mut r, off, len))?;
        #[cfg(feature = "aead")]
        {
            let mut read = |off: u64, len: u64| pread(&mut r, off, len);
            if let Some(b) = options.sealed(size, &mut read)? {
                let mut p = b.open(&options.asked(), options.seal_set.as_deref(), &mut read)?;
                need!(p.signature.is_empty(), unsupported("a signature inside of a file with many images"));
                let mut c = Checked::new(r, &b, &mut p, options)?;
                p.fits(c.piece(0)?)?;
                let held = Held::new(Box::new(c), p.last, options.sha256);
                let (kind, tables) = judge(&held, options)?;
                need!(kind == p.kind, unsupported("it is not what its seal says"));
                return Ok(SafeBox { held, kind, tables, seal: Some(p.seal) });
            }
        }
        let held = Held::new(Box::new(Bare::new(r, size)?), size, options.sha256);
        let (kind, tables) = judge(&held, options)?;
        Ok(SafeBox {
            held,
            kind,
            tables,
            #[cfg(feature = "aead")]
            seal: None,
        })
    }
    /// 2 a table, 3 a database.
    pub fn kind(&self) -> u8 {
        self.kind
    }
    pub fn tables(&self) -> &[SafeTable] {
        &self.tables
    }
    #[cfg(feature = "aead")]
    pub fn seal(&self) -> Option<&Seal> {
        self.seal.as_ref()
    }
    /// Bytes of the file, without a seal and repair bytes.
    pub fn size(&self) -> u64 {
        self.held.size
    }
    /// Bytes that were judged. When somebody has changed them since then this is an error.
    pub fn read_at(&self, off: u64, out: &mut [u8]) -> Result<()> {
        self.held.fill(off, out)
    }
}

const PIECE: u64 = 1 << 20;
/// Pieces in memory at one time.
const KEPT: usize = 16;
trait Source: Read + Seek + Send {}
impl<T: Read + Seek + Send> Source for T {}
struct Kept {
    from: Box<dyn Source>,
    /// Of every piece that was read once.
    seen: Vec<Option<Hash>>,
    /// The last ones, the newest at the end.
    last: Vec<(u64, Vec<u8>)>,
}
/// A file that stays as it was when it was read first, or gives an error. Nobody keeps others from writing to it: so each piece is known by its hash from then on.
struct Held {
    size: u64,
    sha: Sha256Fn,
    kept: Mutex<Kept>,
}
impl Held {
    fn new(from: Box<dyn Source>, size: u64, sha: Option<Sha256Fn>) -> Self {
        Held { size, sha: sha.unwrap_or(hash), kept: Mutex::new(Kept { from, seen: Vec::new(), last: Vec::new() }) }
    }
    /// Whether `len` bytes from `off` on are in it.
    fn inside(&self, off: u64, len: u64) -> Result<u64> {
        off.checked_add(len).filter(|&e| e <= self.size).ok_or(Error::Truncated { needed: off.saturating_add(len), available: self.size })
    }
    fn fill(&self, off: u64, mut out: &mut [u8]) -> Result<()> {
        self.inside(off, out.len() as u64)?;
        let (mut at, mut kept) = (off, self.kept.lock().unwrap_or_else(|p| p.into_inner()));
        while !out.is_empty() {
            let k = at / PIECE;
            let place = match kept.last.iter().position(|p| p.0 == k) {
                Some(i) => i,
                None => {
                    let b = pread(&mut kept.from, k * PIECE, PIECE.min(self.size - k * PIECE))?;
                    let (h, i) = ((self.sha)(None, &b), usize::try_from(k).map_err(|_| extent("a file that is too long"))?);
                    if i >= kept.seen.len() {
                        kept.seen.resize(i + 1, None);
                    }
                    need!(kept.seen[i].map_or(true, |was| was == h), bad("the file", "somebody has changed it since it was opened"));
                    kept.seen[i] = Some(h);
                    if kept.last.len() == KEPT {
                        kept.last.remove(0);
                    }
                    kept.last.push((k, b));
                    kept.last.len() - 1
                }
            };
            let b = kept.last[place].1.get((at % PIECE) as usize..).unwrap_or(&[]);
            let n = b.len().min(out.len());
            need!(n > 0, extent("outside of the file"));
            out[..n].copy_from_slice(&b[..n]);
            out = &mut out[n..];
            at += n as u64;
        }
        Ok(())
    }
    fn get(&self, off: u64, len: u64) -> Result<Vec<u8>> {
        self.inside(off, len)?;
        let no = || Error::LimitExceeded { limit: "memory", value: len, max: 0 };
        let n = usize::try_from(len).map_err(|_| no())?;
        let mut b = Vec::new();
        b.try_reserve_exact(n).map_err(|_| no())?;
        b.resize(n, 0);
        self.fill(off, &mut b)?;
        Ok(b)
    }
}

fn judge(b: &Held, options: &OpenOptions) -> Result<(u8, Vec<SafeTable>)> {
    let odd = || bad("S1", "a trailer that makes no sense");
    let end = b.size;
    need!(end >= TRAILER + ENTRY, odd());
    let t = b.get(end - TRAILER, TRAILER)?;
    let t = &t[..];
    need!(t.ends_with(CONTAINER_TAIL), unsupported("it has one image: open it as such"));
    need!(&t[..4] == b"VCLT" && crc32(0, &t[..60]) == u32_at(t, 60)?, Error::CrcMismatch { region: "trailer" });
    let version = u16_at(t, 4)?;
    need!(u16_at(t, 6)? == 0 && u64_at(t, 8)? == end && u64_at(t, 16)? > 0, odd());
    let mut m = Many { b, options: OpenOptions { limits: options.limits, sha256: options.sha256, ..Default::default() }, spans: vec![(end - TRAILER, end)], segments: 0 };
    let (kind, tables) = match version {
        3 | 4 | 6 => {
            let (prev, at, rows) = (u64_at(t, 24)?, u64_at(t, 32)?, u64_at(t, 48)?);
            let (n, groups, crc) = (u64::from(u32_at(t, 40)?), u64::from(u32_at(t, 44)?), u32_at(t, 56)?);
            need!(prev > 0 && prev <= at && at <= end - TRAILER, odd());
            let len = end - TRAILER - at;
            let pages = if version == 6 { len / PAGE_REF } else { 0 };
            need!(len == if version == 6 { pages * PAGE_REF } else { n.saturating_mul(ENTRY) } && (version != 6 || pages > 0), odd());
            let mut one = m.table(&List { at, n, pages, groups, crc, rows })?;
            one.name = "table".into();
            let first = b.get(0, prefix::LEN as u64)?;
            need!(prefix::is(&first) && prefix::grows(&first), bad("header", "it does not say that the file grows"));
            (2, vec![one])
        }
        5 => (3, m.database(t)?),
        _ => return Err(Error::BadVersion { found: format!("trailer {version}") }),
    };
    // what is alive has its own bytes: nothing can be a list to one reader and values to another
    m.spans.sort_unstable();
    need!(m.spans.windows(2).all(|w| w[0].1 <= w[1].0), extent("two parts of the file lie over each other"));
    Ok((kind, tables))
}

struct List {
    at: u64,
    n: u64,
    /// 0: the list is in one piece.
    pages: u64,
    groups: u64,
    crc: u32,
    rows: u64,
}
struct Segment {
    off: u64,
    len: u64,
    first: u64,
    rows: u64,
    group: u64,
    change: bool,
    crc: u32,
    bounds: Vec<Bound>,
}
struct Bound {
    lo: u64,
    hi: u64,
    column: u32,
    kind: u8,
    unit: u8,
}
/// What the columns of a table look like while its changes are played.
struct Shown {
    is: Visible,
    gone: bool,
}

struct Many<'a> {
    b: &'a Held,
    /// Limits only: keys and seals are for the whole file.
    options: OpenOptions,
    spans: Vec<(u64, u64)>,
    segments: u64,
}
impl Many<'_> {
    /// A block that somebody names by offset, length and CRC.
    fn block(&mut self, off: u64, len: u64, crc: u32, what: &'static str) -> Result<Vec<u8>> {
        need!(off > 0 && off % 8 == 0 && len > 0, bad(what, "a wrong place"));
        Limits::check("a block", len, self.options.limits.max_section_bytes)?;
        let x = self.b.get(off, len)?;
        need!(crc32(0, &x) == crc, Error::CrcMismatch { region: what });
        self.spans.push((off, off + len));
        Ok(x)
    }

    /// The entries of a segment list, in the order of the list.
    fn list(&mut self, l: &List) -> Result<Vec<Segment>> {
        let odd = || bad("segment list", "it makes no sense");
        need!(l.n > 0 && l.groups > 0 && l.groups <= l.n && l.rows > 0 && l.n <= self.b.size / SEGMENT_LEAST, odd());
        self.segments = self.segments.saturating_add(l.n);
        Limits::check("images", self.segments, self.options.limits.max_segments)?;
        let mut out = Vec::new();
        if l.pages == 0 {
            let b = self.block(l.at, l.n * ENTRY, l.crc, "segment list")?;
            for e in b.chunks_exact(ENTRY as usize) {
                need!(u32_at(e, 44)? == 0, odd());
                out.push(segment(e)?);
            }
            return Ok(out);
        }
        need!(l.pages <= l.n && l.n <= l.pages.saturating_mul(PAGE_ENTRIES), odd());
        let root = self.block(l.at, l.pages * PAGE_REF, l.crc, "segment list")?;
        for p in root.chunks_exact(PAGE_REF as usize) {
            let (off, len, n) = (u64_at(p, 0)?, u64::from(u32_at(p, 8)?), u64::from(u32_at(p, 12)?));
            need!((1..=PAGE_ENTRIES).contains(&n) && u32_at(p, 20)? == 0 && len >= n * ENTRY, odd());
            let b = self.block(off, len, u32_at(p, 16)?, "a page of a segment list")?;
            let (entries, mut rest) = b.split_at((n * ENTRY) as usize);
            for e in entries.chunks_exact(ENTRY as usize) {
                let mut s = segment(e)?;
                let nb = u64::from(u32_at(e, 44)?);
                need!(nb <= 8 && (nb == 0 || !s.change) && rest.len() as u64 >= nb * BOUND, odd());
                let (mine, more) = rest.split_at((nb * BOUND) as usize);
                rest = more;
                for x in mine.chunks_exact(BOUND as usize) {
                    let y = Bound { lo: u64_at(x, 0)?, hi: u64_at(x, 8)?, column: u32_at(x, 16)?, kind: x[20], unit: x[21] };
                    need!(y.kind < 4 && (y.unit < 10 || y.unit == 255) && x[22..] == [0, 0] && s.bounds.last().map_or(true, |z| z.column < y.column), odd());
                    s.bounds.push(y);
                }
                out.push(s);
            }
            need!(rest.is_empty(), odd());
        }
        need!(out.len() as u64 == l.n, odd());
        Ok(out)
    }

    /// A table: its list, every image in it, and that the changes can be played. The name is left empty.
    fn table(&mut self, l: &List) -> Result<SafeTable> {
        let list = self.list(l)?;
        let odd = |d: &str| bad("segment list", d);
        let mut filled = vec![0u64; usize::try_from(l.groups).map_err(|_| odd("too many groups"))?];
        let mut heads: Vec<Vec<Visible>> = Vec::new();                 // of every group, those of its first image
        let mut shown: Vec<Shown> = Vec::new();
        let mut rows = 0u64;
        for (k, s) in list.iter().enumerate() {
            need!(s.off % 8 == 0 && s.len >= MIN_HLEN + FOOTER_LEN && s.rows > 0 && s.group < l.groups, odd("a wrong entry"));
            need!(!s.change || (k > 0 && s.group == 0 && s.first == 0), odd("a wrong entry"));
            Limits::check("an image", s.len, self.options.limits.max_file_bytes)?;
            let image = self.b.get(s.off, s.len)?;
            let image = &image[..];
            self.spans.push((s.off, s.off + s.len));
            need!(crc32(0, &image[image.len() - FOOTER_LEN as usize..]) == s.crc, odd("the image is another one"));
            let named = |e: Error| Error::MalformedStructure { section: "an image", detail: format!("number {k}: {e}") };
            need!(s.off == 0 || (prefix::is(image) && prefix::more(image) == 0), odd("an image with an id or a uid inside of a file"));
            let f = SafeFile::segment(image, &self.options, s.change).map_err(named)?;
            need!(f.rows() == s.rows, odd("another number of rows"));
            if s.change {
                rows = play(&f, rows, &mut shown).map_err(named)?;
                continue;
            }
            let g = s.group as usize;
            need!(filled[g] == s.first && s.first.checked_add(s.rows).is_some_and(|e| e <= l.rows), odd("the rows of a group do not follow each other"));
            filled[g] += s.rows;
            if g < heads.len() {
                let same = heads[g].len() == f.columns().len() && heads[g].iter().zip(f.columns()).all(|(a, b)| a.name == b.name && a.like(b));
                need!(same, odd("images of one group with different columns"));
                if g == 0 {
                    rows = rows.checked_add(s.rows).ok_or_else(|| odd("too many rows"))?;
                }
            } else {
                need!(g == heads.len(), odd("a group before the one that comes first"));
                for c in f.columns() {
                    need!(shown.iter().all(|x| x.is.name != c.name), odd("a column that is there twice"));
                    shown.push(Shown { is: c.clone(), gone: false });
                }
                Limits::check("columns", shown.len() as u64, self.options.limits.max_columns)?;
                heads.push(f.columns().to_vec());
                if g == 0 {
                    need!(k == 0, odd("a wrong entry"));
                    rows = s.rows;
                }
            }
            for b in &s.bounds {
                let c = f.columns().get(b.column as usize).ok_or_else(|| odd("bounds of a column that is not there"))?;
                true_bound(&f, c, b)?;
            }
        }
        need!(heads.len() == filled.len() && filled.iter().all(|&n| n == l.rows), odd("a group does not have every row"));
        Limits::check("rows", rows, self.options.limits.max_rows)?;
        let columns = shown.into_iter().filter(|c| !c.gone).map(|c| (c.is.name, c.is.ty)).collect();
        Ok(SafeTable { database: String::new(), name: String::new(), rows, columns })
    }

    /// `t`: the trailer.
    fn database(&mut self, t: &[u8]) -> Result<Vec<SafeTable>> {
        let odd = |d: &str| bad("registry", d);
        let first = prefix::database(&self.b.get(0, self.b.size.min((prefix::LEN + IDENT_LEN) as u64))?)? as u64;
        self.spans.push((0, first));
        let (count, pages, dead) = (u64::from(u32_at(t, 40)?), u64::from(u32_at(t, 44)?), u64::from(u32_at(t, 48)?));
        need!(u32_at(t, 52)? == 0 && count > 0 && count <= pages * PAGE_ENTRIES, odd("a trailer that makes no sense"));
        let root = self.block(u64_at(t, 32)?, 64 + 16 * (pages + dead), u32_at(t, 56)?, "the root of the file")?;
        let root = &root[..];
        need!(&root[..4] == b"VREG" && u32_at(root, 4)? == 2, unsupported("a registry of another version: every new commit writes the one that is known here"));
        need!(u32_at(root, 28)? < 2, odd("a flag that is not known"));
        need!(u64_at(root, 56)? == 0, unsupported("commits of this database still stand in its log (NAME.wal), which is not read here: who made it has to close it, or to run a checkpoint, and send it again"));
        self.json(u64_at(root, 32)?, u64::from(u32_at(root, 40)?), u32_at(root, 44)?, 64 * JSON_MOST, "the head of the file")?;
        let next = u32_at(root, 24)?;
        let refs = |b: &[u8], from: u64, k: u64| -> Result<(u64, u64, u32)> { Ok((u64_at(b, from + 16 * k)?, u32_at(b, from + 16 * k + 8)?.into(), u32_at(b, from + 16 * k + 12)?)) };
        let (mut out, mut names, mut seen, mut last) = (Vec::new(), HashSet::new(), 0, None);
        for p in 0..pages {
            let (off, n, crc) = refs(root, 64, p)?;
            need!((1..=PAGE_ENTRIES).contains(&n), odd("a page that makes no sense"));
            for e in self.block(off, n * 64, crc, "a page of databases")?.chunks_exact(64) {
                let no = u32_at(e, 16)?;
                need!(u32_at(e, 20)? == 0 && no < next && last.map_or(true, |l| l < no), odd("a database with a wrong number"));
                last = Some(no);
                seen += 1;
                let name = self.one_database(&e[..16], (u64_at(e, 32)?, u32_at(e, 40)?.into(), u32_at(e, 44)?), &mut out)?;
                need!(names.insert(name), odd("two databases with one name"));
            }
        }
        need!(seen == count, odd("another number of databases"));
        // the dead ranges: a writer puts zeros there, so none of them may be alive
        let mut to = 0;
        for p in pages..pages + dead {
            let (off, n, crc) = refs(root, 64, p)?;
            need!((1..=256).contains(&n), odd("a page that makes no sense"));
            for x in self.block(off, n * 16, crc, "a page of dead ranges")?.chunks_exact(16) {
                let (a, len) = (u64_at(x, 0)?, u64_at(x, 8)?);
                need!(a >= to && len > 0, odd("a wrong dead range"));
                to = self.b.inside(a, len)?;
                self.spans.push((a, to));
            }
        }
        Ok(out)
    }
    fn one_database(&mut self, id: &[u8], (off, len, crc): (u64, u64, u32), out: &mut Vec<SafeTable>) -> Result<String> {
        let odd = |d: &str| bad("registry", d);
        need!(len >= 64, odd("the root of a database"));
        let b = self.block(off, len, crc, "the root of a database")?;
        let b = &b[..];
        let (next, count, pages) = (u32_at(b, 24)?, u64::from(u32_at(b, 28)?), u64::from(u32_at(b, 48)?));
        need!(&b[..4] == b"VDBR" && u32_at(b, 4)? == 1 && b[8..24] == *id && len == 64 + 16 * pages, odd("the root of a database"));
        zero(&b[52..64], "the root of a database")?;
        let head = self.json(u64_at(b, 32)?, u32_at(b, 40)?.into(), u32_at(b, 44)?, JSON_MOST, "the head of a database")?;
        let database = name_of(&head)?;
        Limits::check("tables", (out.len() as u64).saturating_add(count), self.options.limits.max_segments)?;
        let mut tables: Vec<(u32, u32)> = Vec::new();                  // number, and that of the table it is a part of
        let mut names = HashSet::new();
        for p in 0..pages {
            let (at, n, crc) = (u64_at(b, 64 + 16 * p)?, u64::from(u32_at(b, 72 + 16 * p)?), u32_at(b, 76 + 16 * p)?);
            need!((1..=PAGE_ENTRIES).contains(&n), odd("a page that makes no sense"));
            for e in self.block(at, n * 96, crc, "a page of tables")?.chunks_exact(96) {
                let (no, parent) = (u32_at(e, 16)?, u32_at(e, 20)?);
                need!(no < next && tables.last().map_or(true, |l| l.0 < no), odd("a table with a wrong number"));
                let h = self.block(u64_at(e, 64)?, u32_at(e, 72)?.into(), u32_at(e, 60)?, "the head of a table")?;
                let h = &h[..];
                need!(h.len() as u64 <= 2 * JSON_MOST + 64, odd("the head of a table is too long"));
                let (j, v) = (u64::from(u32_at(h, 0)?), u64::from(u32_at(h, 4)?));
                need!(8 + j + v == h.len() as u64, odd("the head of a table"));
                let name = name_of(&Json::parse(slice(h, 8, j)?)?)?;
                if v > 0 {
                    rules(slice(h, 8 + j, v)?)?;
                }
                need!(names.insert(name.clone()), odd("two tables with one name"));
                let (rows, at, n, groups) = (u64_at(e, 32)?, u64_at(e, 40)?, u64::from(u32_at(e, 48)?), u64::from(u32_at(e, 52)?));
                let mut one = if n == 0 {
                    need!(rows == 0 && at == 0 && u32_at(e, 76)? == 0, odd("a table without images"));
                    SafeTable { database: String::new(), name: String::new(), rows: 0, columns: Vec::new() }
                } else {
                    let l = List { at, n, pages: u32_at(e, 76)?.into(), groups, crc: u32_at(e, 56)?, rows };
                    self.table(&l).map_err(|e| bad("a table", format!("{}: {e}", printable(&name))))?
                };
                tables.push((no, parent));
                one.database.clone_from(&database);
                one.name = name;
                out.push(one);
            }
        }
        need!(tables.len() as u64 == count, odd("another number of tables"));
        let whole: HashSet<u32> = tables.iter().filter(|t| t.1 == NONE).map(|t| t.0).collect();
        need!(tables.iter().all(|t| t.1 == NONE || whole.contains(&t.1)), odd("a part of a table that is not there"));
        Ok(database)
    }
    fn json(&mut self, off: u64, len: u64, crc: u32, most: u64, what: &'static str) -> Result<Json> {
        Limits::check("a head", len, most)?;
        let j = Json::parse(&self.block(off, len, crc, what)?)?;
        need!(matches!(j, Json::Object(_)), bad(what, "not an object"));
        Ok(j)
    }
}

fn segment(e: &[u8]) -> Result<Segment> {
    let change = match u32_at(e, 36)? {
        0 => false,
        1 => true,
        2 => return Err(unsupported("it keeps old versions: drop them first")),
        _ => return Err(bad("segment list", "a flag that is not known")),
    };
    Ok(Segment { off: u64_at(e, 0)?, len: u64_at(e, 8)?, first: u64_at(e, 16)?, rows: u64_at(e, 24)?, group: u32_at(e, 32)?.into(), change, crc: u32_at(e, 40)?, bounds: Vec::new() })
}
fn name_of(head: &Json) -> Result<String> {
    let n = head.get("name").and_then(Json::text).filter(|n| !n.is_empty() && n.len() <= 4096 && !n.chars().any(char::is_control));
    n.map(str::to_owned).ok_or_else(|| bad("registry", "a name that is none"))
}
/// The block `vcol.db`: its form, and that its body is JSON. The rules in it are a small tree that says true or false of a row; what they mean is up to whoever writes.
fn rules(b: &[u8]) -> Result<()> {
    let odd = || bad("vcol.db", "a block that makes no sense");
    need!(b.len() >= 48 && &b[..4] == b"VDB5" && b[4] == 1, odd());
    need!(matches!(b[5], 1 | 2) && matches!(b[6], 1 | 2) && matches!(b[7], 1..=3) && matches!(u32_at(b, 32)?, 0 | 2), odd());
    let n = u64::from(u32_at(b, 36)?);
    need!(n <= JSON_MOST && n == b.len() as u64 - 48, odd());
    need!(n == 0 || matches!(Json::parse(&b[48..])?, Json::Object(_)), odd());
    Ok(())
}

/// The smallest and the largest value that is stored in a column lie inside of a bound. A null counts with its zeros, NaN does not count.
fn true_bound(f: &SafeFile<&[u8]>, c: &Visible, b: &Bound) -> Result<()> {
    let odd = || bad("segment list", format!("the bounds of column '{}'", printable(&c.name.chars().take(100).collect::<String>())));
    let (kind, unit) = match c.ty {
        Type::Int(_) | Type::Decimal(_) => (0, 255),
        Type::Datetime(u) => (0, u),
        Type::Uint(_) => (1, 255),
        Type::Float(_) => (2, 255),
        _ => return Err(odd()),
    };
    need!(b.kind == kind && b.unit == unit && c.shape.is_empty() && matches!(c.width, 1 | 2 | 4 | 8), odd());
    let (lo, hi) = (f64::from_bits(b.lo), f64::from_bits(b.hi));
    need!(match kind { 0 => b.lo as i64 <= b.hi as i64, 1 => b.lo <= b.hi, _ => lo <= hi }, odd());
    let (w, shift) = (c.width as usize, 64 - 8 * c.width as u32);
    let mut at = 0;
    while at < c.rows {
        let n = (c.rows - at).min(1 << 20);
        let r = f.read(c, at, n)?;
        let good = r.data.chunks_exact(w).all(|x| {
            let v = x.iter().rev().fold(0u64, |s, &y| s << 8 | u64::from(y));
            match kind {
                0 => {
                    let v = (v << shift) as i64 >> shift;
                    b.lo as i64 <= v && v <= b.hi as i64
                }
                1 => b.lo <= v && v <= b.hi,
                _ => {
                    let v = match w { 2 => half(v as u16), 4 => f32::from_bits(v as u32).into(), _ => f64::from_bits(v) };
                    v.is_nan() || (lo <= v && v <= hi)
                }
            }
        });
        need!(good, odd());
        at += n;
    }
    Ok(())
}
/// A float of 16 bits.
fn half(v: u16) -> f64 {
    let (e, m) = (i32::from(v >> 10 & 31), f64::from(v & 1023));
    let x = match e {
        0 => m * 2f64.powi(-24),
        31 if m > 0.0 => f64::NAN,
        31 => f64::INFINITY,
        _ => (1024.0 + m) * 2f64.powi(e - 25),
    };
    if v >> 15 == 1 { -x } else { x }
}

/// One change that waits: what its record says fits its image, and its rows are there. `rows`: how many the table has before it -> after it.
fn play(f: &SafeFile<&[u8]>, rows: u64, shown: &mut [Shown]) -> Result<u64> {
    let odd = |d: &str| bad("vcol.change", d);
    let record = Json::parse(f.change()?.ok_or_else(|| odd("no record"))?)?;
    let Json::Object(members) = &record else { return Err(odd("not an object")) };
    for (name, v) in members {
        let right = match name.as_str() {
            "kind" | "what" => matches!(v, Json::Text(_)),
            "time" => matches!(v, Json::Int(0..)),
            "names" => v.texts().is_some(),
            "dummy" => *v == Json::Int(1),
            "version" | "until" | "label" | "scope" | "scopes" | "lost" | "with" => return Err(unsupported("it keeps old versions: drop them first")),
            _ => false,
        };
        need!(right, odd("a member that is not known"));
    }
    let (kind, dummy) = (record.get("kind").and_then(Json::text).unwrap_or(""), record.get("dummy").is_some());
    let c = f.columns();
    let first = c.first().filter(|x| x.name == "vcol.c.row" && x.ty == Type::Uint(8) && x.nulls == 0).ok_or_else(|| odd("no row numbers"))?;
    if kind == "drop" {
        need!(dummy && c.len() == 1 && f.rows() == 1, odd("columns that go bring no values"));
        let names = record.get("names").and_then(Json::texts).ok_or_else(|| odd("no names"))?;
        for n in names {
            shown.iter_mut().find(|s| !s.gone && s.is.name == n).ok_or_else(|| odd("a column that is not there"))?.gone = true;
        }
        need!(shown.iter().any(|s| !s.gone), odd("no column is left"));
        return Ok(rows);
    }
    need!(!dummy && record.get("names").is_none(), odd("a member that has no place there"));
    let n = f.rows();
    let (most, after) = match kind {
        "update" => (rows, rows),
        "delete" => (rows, rows.checked_sub(n).ok_or_else(|| odd("more rows go than there are"))?),
        "insert" => {
            let sum = rows.checked_add(n).ok_or_else(|| odd("too many rows"))?;
            (sum, sum)
        }
        _ => return Err(odd("a kind that is not known")),
    };
    let (mut at, mut before) = (0, None);
    while at < n {
        let r = f.read(first, at, (n - at).min(1 << 20))?;
        for x in r.data.chunks_exact(8) {
            let v = u64_at(x, 0)?;
            need!(v < most && before.map_or(true, |b| b < v), odd("rows that are not there"));
            before = Some(v);
        }
        at += r.len() as u64;
    }
    let values = match kind {
        "insert" => {
            need!(c.get(1).is_some_and(|x| x.name == "vcol.c.id" && x.ty == Type::Uint(8) && x.nulls == 0), odd("rows without ids"));
            &c[2..]
        }
        _ => &c[1..],
    };
    need!(kind != "delete" || values.is_empty(), odd("values of rows that go"));
    for v in values {
        let s = shown.iter().find(|s| !s.gone && s.is.name == v.name).ok_or_else(|| odd("a column that is not there"))?;
        need!(s.is.like(v), odd("values of another type than their column"));
    }
    need!(kind != "insert" || values.len() == shown.iter().filter(|s| !s.gone).count(), odd("new rows without a value for every column"));
    need!(kind != "update" || !values.is_empty(), odd("a change of nothing"));
    Ok(after)
}
