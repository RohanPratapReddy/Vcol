use std::ffi::{CStr, CString};
use std::fmt;
use std::os::raw::{c_char, c_int, c_void};
use std::path::Path;
use std::ptr;
use std::slice;

pub mod archive;
pub mod db;
pub mod fs;
pub mod log;
pub mod versions;
pub mod workers;
pub use log::log_to;

pub use vcol_sys::{
    W5DateTime, W5_CAP_APPEND_COLS, W5_CAP_ARROW_C, W5_CAP_DTR5, W5_CAP_ED25519, W5_CAP_FEC5,
    W5_CAP_GSRVQ, W5_CAP_LZMA, W5_CAP_SIMD_X86, W5_CAP_URL5, W5_CAP_VIRTUAL_IO, W5_CAP_ZSTD,
};

#[derive(Debug, Clone)]
pub struct FileStats {
    pub file_bytes: u64,
    pub logical_bytes: u64,
    pub rows: u64,
    pub fec_bytes: u64,
    pub ncols: u32,
    pub nsegments: u32,
    pub ngroups: u32,
    pub is_container: bool,
    pub has_fec: bool,
}

#[derive(Debug, Clone)]
pub struct ColInfo {
    pub name: String,
    pub dtype: u32,
    pub group_id: u32,
    pub nsegments: u32,
    pub width: u64,
    pub nulls: u64,
    pub has_hashdir: bool,
    pub has_timetree: bool,
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PredOp {
    Eq = vcol_sys::W5_OP_EQ,
    Ne = vcol_sys::W5_OP_NE,
    Lt = vcol_sys::W5_OP_LT,
    Le = vcol_sys::W5_OP_LE,
    Gt = vcol_sys::W5_OP_GT,
    Ge = vcol_sys::W5_OP_GE,
    Between = vcol_sys::W5_OP_BETWEEN,
    IsNull = vcol_sys::W5_OP_IS_NULL,
    IsNotNull = vcol_sys::W5_OP_IS_NOT_NULL,
    Prefix = vcol_sys::W5_OP_PREFIX,
}

#[derive(Debug, Clone)]
pub struct Pred<'a> {
    pub col: u32,
    pub op: PredOp,
    pub val: &'a [u8],
    pub val2: &'a [u8],
}

pub fn version() -> &'static str {
    unsafe { CStr::from_ptr(vcol_sys::w5_version()) }
        .to_str()
        .unwrap_or("unknown")
}

pub fn capabilities() -> u64 {
    unsafe { vcol_sys::w5_capabilities() }
}

#[derive(Debug, Clone)]
pub struct VcolError(pub String);

impl fmt::Display for VcolError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.0)
    }
}

impl std::error::Error for VcolError {}

pub type Result<T> = std::result::Result<T, VcolError>;

fn err_from_buf(buf: &[c_char]) -> VcolError {
    let msg = unsafe { CStr::from_ptr(buf.as_ptr()) }
        .to_string_lossy()
        .into_owned();
    VcolError(if msg.is_empty() {
        "vcol error".to_string()
    } else {
        msg
    })
}

fn c_path(path: impl AsRef<Path>) -> Result<CString> {
    let s = path
        .as_ref()
        .to_str()
        .ok_or_else(|| VcolError("path is not valid UTF-8".to_string()))?;
    CString::new(s).map_err(|_| VcolError("path contains NUL byte".to_string()))
}

/// How a file from others is opened ([`Table::open_safe_with`]).
#[derive(Debug, Clone, Copy, Default)]
pub struct SafeOptions<'a> {
    /// Public key files, one of which must have signed the file: inside it ([`sign_inside`]), or in `path` + ".sig". Empty: not asked for.
    pub keys: &'a [&'a Path],
    /// The name that must be signed, inside.
    pub file: Option<&'a str>,
    /// The lowest signed version; 0: any.
    pub min_version: u64,
    /// The file is encrypted with these bytes.
    pub secret: Option<&'a [u8; 32]>,
    /// A file with hashes is not read whole: every group of rows is checked when it is read.
    pub parts: bool,
    pub no_nan: bool,
    /// Key files `NAME.pub`, or `NAME.key`: one of them must have sealed the file (`vcol seal`). A private one also opens an encrypted file that was made for it.
    pub seal_keys: &'a [&'a Path],
    /// The password it was sealed or encrypted with; with private keys that have one, theirs.
    pub seal_password: Option<&'a str>,
    /// A file without a seal is refused.
    pub need_seal: bool,
    /// The lowest number of a seal that is taken; 0: any.
    pub min_seal: u64,
    /// The lookup file (`*.ptn.lku`) of the sealed set that the file belongs to. `None`: it has a proof of its own.
    pub seal_set: Option<&'a Path>,
    /// Whoever sealed the file is trusted with what is in it. Then other files than safe ones are taken too: tables with changes, tables of a database or an archive. The reader in
    /// Rust compares every byte with the seal, but the readers in C decode it.
    pub trust_sealed: bool,
}
/// Who signed a file, and the names and values that the block inside it signs.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Signer {
    pub key: String,
    pub signed: Vec<(String, String)>,
}

fn optional(s: Option<&str>) -> Result<Option<CString>> {
    s.map(|s| CString::new(s).map_err(|_| VcolError("text contains NUL byte".to_string()))).transpose()
}
/// Signs a safe file with a block behind it, and a name, a time ("now" or `YYYY-MM-DDTHH:MM:SSZ`) and a version with it. -> the fingerprint of the key.
pub fn sign_inside(path: impl AsRef<Path>, private_key: impl AsRef<Path>, password: Option<&str>, file: Option<&str>, time: Option<&str>, version: Option<i64>) -> Result<String> {
    let (p, k, w, f, t) = (c_path(path)?, c_path(private_key)?, optional(password)?, optional(file)?, optional(time)?);
    let at = |s: &Option<CString>| s.as_ref().map_or(ptr::null(), |s| s.as_ptr());
    let (mut err, mut fp) = ([0 as c_char; 512], [0 as c_char; 65]);
    let rc = unsafe { vcol_sys::w5_sign_inside(p.as_ptr(), k.as_ptr(), at(&w), at(&f), at(&t), version.unwrap_or(-1), fp.as_mut_ptr(), err.as_mut_ptr(), err.len()) };
    if rc != 0 {
        return Err(err_from_buf(&err));
    }
    Ok(unsafe { CStr::from_ptr(fp.as_ptr()) }.to_string_lossy().into_owned())
}
/// Takes the signatures inside a file off.
pub fn sign_remove(path: impl AsRef<Path>) -> Result<()> {
    let (p, mut err) = (c_path(path)?, [0 as c_char; 512]);
    if unsafe { vcol_sys::w5_sign_remove(p.as_ptr(), err.as_mut_ptr(), err.len()) } != 0 { Err(err_from_buf(&err)) } else { Ok(()) }
}
/// Encrypts a file. It hides the file; who made it is what a signature says.
pub fn seal(path: impl AsRef<Path>, out: impl AsRef<Path>, secret: &[u8; 32]) -> Result<()> {
    let (p, o, mut err) = (c_path(path)?, c_path(out)?, [0 as c_char; 512]);
    if unsafe { vcol_sys::w5_seal(p.as_ptr(), o.as_ptr(), secret.as_ptr(), err.as_mut_ptr(), err.len()) } != 0 { Err(err_from_buf(&err)) } else { Ok(()) }
}
/// Decrypts it again into a file.
pub fn unseal(path: impl AsRef<Path>, out: impl AsRef<Path>, secret: &[u8; 32]) -> Result<()> {
    let (p, o, mut err) = (c_path(path)?, c_path(out)?, [0 as c_char; 512]);
    if unsafe { vcol_sys::w5_unseal(p.as_ptr(), o.as_ptr(), secret.as_ptr(), err.as_mut_ptr(), err.len()) } != 0 { Err(err_from_buf(&err)) } else { Ok(()) }
}

pub struct Table {
    ptr: *mut vcol_sys::W5Many,
}

unsafe impl Send for Table {}

impl Drop for Table {
    fn drop(&mut self) {
        if !self.ptr.is_null() {
            unsafe { vcol_sys::w5set_close(self.ptr) };
            self.ptr = ptr::null_mut();
        }
    }
}

/// The path under which `Table::open`, `Writer` and all functions for files find a table of a file with several: a plain file (database `"main"`) or a database file.
/// A `Writer` with the address of a table that a plain file does not have yet makes it.
pub fn table_address(path: impl AsRef<Path>, database: &str, table: &str) -> Result<String> {
    let (p, d, t) = (c_path(path)?, c_path(database)?, c_path(table)?);
    unsafe {
        let a = vcol_sys::vdb_address(p.as_ptr(), d.as_ptr(), t.as_ptr());
        if a.is_null() {
            return Err(err_from_buf(&[0 as c_char; 1]));
        }
        let s = std::ffi::CStr::from_ptr(a).to_string_lossy().into_owned();
        vcol_sys::free(a.cast());
        Ok(s)
    }
}

impl Table {
    pub fn open(path: impl AsRef<Path>) -> Result<Self> {
        Self::open_with_profile(path, 2)
    }

    pub fn open_with_profile(path: impl AsRef<Path>, profile: c_int) -> Result<Self> {
        let cp = c_path(path)?;
        let mut err = [0 as c_char; 256];
        let ptr = unsafe { vcol_sys::w5set_open(cp.as_ptr(), profile, err.as_mut_ptr(), err.len()) };
        if ptr.is_null() {
            return Err(err_from_buf(&err));
        }
        Ok(Self { ptr })
    }

    /// Compressed tables, tables with old versions, documents: [`Table::open_safe`] refuses them unless the program `vcol` of the same version is named here. It unpacks them in a
    /// process of its own that can do nothing but send bytes back (Linux), and what comes back is checked like any other file. `None`: the one that `VCOL_BOX` in the environment names, or none.
    pub fn box_program(path: Option<&Path>) -> Result<()> {
        let p = path.map(c_path).transpose()?;
        unsafe { vcol_sys::vcol_box_program(p.as_ref().map_or(ptr::null(), |p| p.as_ptr())) };
        Ok(())
    }

    /// A file from anyone (written with `safe`): the reader in Rust checks every byte and value of a private copy before C code sees it.
    /// `keys`: public key files, one of which must have signed it (`path` + ".sig"); empty: not asked for. -> the table and the key that signed.
    pub fn open_safe(path: impl AsRef<Path>, keys: &[&Path]) -> Result<(Self, Option<String>)> {
        Self::open_safe_with(path, &SafeOptions { keys, ..Default::default() }).map(|(t, s)| (t, s.map(|s| s.key)))
    }

    /// The same with more to ask for: a signed name and version, an encrypted file, reading in parts.
    pub fn open_safe_with(path: impl AsRef<Path>, options: &SafeOptions) -> Result<(Self, Option<Signer>)> {
        let cp = c_path(path)?;
        let keys = options.keys.iter().map(c_path).collect::<Result<Vec<_>>>()?;
        let list: Vec<*const c_char> = keys.iter().map(|k| k.as_ptr()).collect();
        let file = options.file.map(c_path).transpose()?;
        let seal_keys = options.seal_keys.iter().map(c_path).collect::<Result<Vec<_>>>()?;
        let seal_list: Vec<*const c_char> = seal_keys.iter().map(|k| k.as_ptr()).collect();
        let password = optional(options.seal_password)?;
        let set = options.seal_set.map(c_path).transpose()?;
        let mut names = vec![0 as c_char; 4097];
        let o = vcol_sys::W5SafeOpt {
            keys: if list.is_empty() { ptr::null() } else { list.as_ptr() }, nkeys: list.len() as u32, sig_path: ptr::null(), schema: ptr::null(),
            limits: vcol_sys::VuLimits { max_file_bytes: 0, max_rows: 0, max_decoded: 0, max_columns: 0 }, parts: options.parts.into(), no_nan: options.no_nan.into(),
            secret: options.secret.map_or(ptr::null(), |s| s.as_ptr()), file: file.as_ref().map_or(ptr::null(), |f| f.as_ptr()), min_version: options.min_version,
            attributes: names.as_mut_ptr(),
            seal_keys: if seal_list.is_empty() { ptr::null() } else { seal_list.as_ptr() }, nseal_keys: seal_list.len() as u32, seal_password: password.as_ref().map_or(ptr::null(), |p| p.as_ptr()),
            need_seal: options.need_seal.into(), min_seal: options.min_seal, sealed_by: ptr::null_mut(), seal_set: set.as_ref().map_or(ptr::null(), |p| p.as_ptr()), trust_sealed: options.trust_sealed.into(),
        };
        let (mut err, mut fp) = ([0 as c_char; 512], [0 as c_char; 65]);
        let ptr = unsafe { vcol_sys::w5set_open_safe(cp.as_ptr(), &o, fp.as_mut_ptr(), err.as_mut_ptr(), err.len()) };
        if ptr.is_null() {
            return Err(err_from_buf(&err));
        }
        let text = |b: &[c_char]| String::from_utf8_lossy(&b.iter().take_while(|&&c| c != 0).map(|&c| c as u8).collect::<Vec<_>>()).into_owned();
        let key = text(&fp);
        let signed = text(&names).lines().filter_map(|l| l.split_once('=')).map(|(n, v)| (n.to_owned(), v.to_owned())).collect();
        Ok((Self { ptr }, (!key.is_empty()).then_some(Signer { key, signed })))
    }

    /// An encrypted file of our own ([`seal`]). Nothing decrypted goes to the disk. For files from others: [`Table::open_safe_with`].
    pub fn open_sealed(path: impl AsRef<Path>, secret: &[u8; 32]) -> Result<Self> {
        let cp = c_path(path)?;
        let mut err = [0 as c_char; 256];
        let ptr = unsafe { vcol_sys::w5set_open_sealed(cp.as_ptr(), secret.as_ptr(), 2, err.as_mut_ptr(), err.len()) };
        if ptr.is_null() {
            return Err(err_from_buf(&err));
        }
        Ok(Self { ptr })
    }

    /// The table as it was right before change `version` (0: as it is now).
    pub fn open_at(path: impl AsRef<Path>, version: u64) -> Result<Self> {
        let cp = c_path(path)?;
        let mut err = [0 as c_char; 256];
        let ptr = unsafe { vcol_sys::w5set_open_at(cp.as_ptr(), 2, version, err.as_mut_ptr(), err.len()) };
        if ptr.is_null() {
            return Err(err_from_buf(&err));
        }
        Ok(Self { ptr })
    }

    /// The version this handle shows, 0 for the current table.
    pub fn version(&self) -> u64 {
        unsafe { vcol_sys::w5set_version(self.ptr) }
    }

    /// Ids of rows: given once and kept while the row lives.
    pub fn row_ids(&mut self, start: u64, count: u64) -> Result<Vec<u64>> {
        if start > self.rows() || count > self.rows() - start {
            return Err(VcolError("rows out of range".to_string()));
        }
        let mut out = vec![0u64; count as usize];
        let mut err = [0 as c_char; 256];
        check(unsafe { vcol_sys::w5set_row_ids(self.ptr, start, count, out.as_mut_ptr(), err.as_mut_ptr(), err.len()) }, &err)?;
        Ok(out)
    }

    /// For an older version: whether the value of each row of `col` was kept.
    pub fn kept(&mut self, col: u32) -> Result<Vec<bool>> {
        let mut out = vec![0u8; self.rows() as usize];
        let mut err = [0 as c_char; 256];
        check(unsafe { vcol_sys::w5set_kept(self.ptr, col, 0, out.len() as u64, out.as_mut_ptr(), err.as_mut_ptr(), err.len()) }, &err)?;
        Ok(out.into_iter().map(|b| b != 0).collect())
    }

    pub fn rows(&self) -> u64 {
        unsafe { vcol_sys::w5set_rows(self.ptr) }
    }

    /// What rows of a column need in the memory of a graphics card. The caller takes that memory and writes its addresses into the answer.
    pub fn card_ask(&mut self, col: u32, start: u64, count: u64) -> Result<vcol_sys::W5Card> {
        let mut card = vcol_sys::W5Card::default();
        let mut err = [0 as c_char; 256];
        check(unsafe { vcol_sys::w5set_card_ask(self.ptr, col, start, count, &mut card, err.as_mut_ptr(), err.len()) }, &err)?;
        Ok(card)
    }

    /// Reads them into that memory; `card.nulls` tells how many are null.
    ///
    /// # Safety
    /// The addresses in `card` must be memory of a graphics card that nothing else uses during the call.
    pub unsafe fn card_read(&mut self, col: u32, start: u64, count: u64, card: &mut vcol_sys::W5Card) -> Result<()> {
        let mut err = [0 as c_char; 256];
        check(unsafe { vcol_sys::w5set_card_read(self.ptr, col, start, count, card, err.as_mut_ptr(), err.len()) }, &err)
    }

    pub fn ncols(&self) -> u32 {
        unsafe { vcol_sys::w5set_ncols(self.ptr) }
    }

    pub fn col_name(&self, col: u32) -> Option<String> {
        let mut len: u32 = 0;
        let p = unsafe { vcol_sys::w5set_col_name(self.ptr, col, &mut len) };
        if p.is_null() {
            return None;
        }
        let bytes = unsafe { slice::from_raw_parts(p, len as usize) };
        Some(String::from_utf8_lossy(bytes).into_owned())
    }

    pub fn col_names(&self) -> Vec<String> {
        (0..self.ncols()).filter_map(|c| self.col_name(c)).collect()
    }

    /// What a struct, enum, bytes, complex numbers or fractions consist of; `None`: another type.
    pub fn form(&self, col: u32) -> Option<Form> {
        unsafe {
            let kind = vcol_sys::w5_form_kind(vcol_sys::w5set_col_dtype(self.ptr, col));
            if kind.is_null() {
                return None;
            }
            let p = vcol_sys::w5set_form(self.ptr, col);
            let json = if p.is_null() { String::new() } else { CStr::from_ptr(p).to_string_lossy().into_owned() };
            vcol_sys::free(p as *mut _);
            Some(Form { kind: CStr::from_ptr(kind).to_string_lossy().into_owned(), json })
        }
    }

    /// Also of one part of a struct, a complex number or a fraction: `place.x`, `z.re`, `price.num`. Such a number is not below [`Table::ncols`]; it can be read, searched and filtered by like
    /// a column.
    pub fn find_col(&self, name: &str) -> Option<u32> {
        let idx = unsafe {
            vcol_sys::w5set_find_col(self.ptr, name.as_ptr(), name.len() as u32)
        };
        if idx < 0 {
            None
        } else {
            Some(idx as u32)
        }
    }

    pub fn verify(&mut self) -> Result<()> {
        let mut err = [0 as c_char; 256];
        let rc = unsafe { vcol_sys::w5set_verify(self.ptr, err.as_mut_ptr(), err.len()) };
        if rc != 0 {
            Err(err_from_buf(&err))
        } else {
            Ok(())
        }
    }

    pub fn find(&mut self, col: u32, low: &[u8], high: &[u8]) -> Result<Vec<u64>> {
        let mut rows_ptr: *mut u64 = ptr::null_mut();
        let mut n: u64 = 0;
        let mut err = [0 as c_char; 256];
        let rc = unsafe {
            vcol_sys::w5set_find(
                self.ptr,
                col,
                low.as_ptr(),
                low.len() as u64,
                high.as_ptr(),
                high.len() as u64,
                &mut rows_ptr,
                &mut n,
                err.as_mut_ptr(),
                err.len(),
            )
        };
        if rc != 0 {
            return Err(err_from_buf(&err));
        }
        let out = if rows_ptr.is_null() || n == 0 {
            Vec::new()
        } else {
            unsafe { slice::from_raw_parts(rows_ptr, n as usize) }.to_vec()
        };
        if !rows_ptr.is_null() {
            unsafe { vcol_sys::free(rows_ptr as *mut c_void) };
        }
        Ok(out)
    }

    pub fn doc_find(
        &mut self,
        col: u32,
        json_path: &str,
        low: &[u8],
        high: &[u8],
    ) -> Result<Vec<u64>> {
        let cjp = CString::new(json_path)
            .map_err(|_| VcolError("json_path contains NUL byte".to_string()))?;
        let mut rows_ptr: *mut u64 = ptr::null_mut();
        let mut n: u64 = 0;
        let mut err = [0 as c_char; 256];
        let rc = unsafe {
            vcol_sys::w5set_doc_find(
                self.ptr,
                col,
                cjp.as_ptr(),
                low.as_ptr(),
                low.len() as u64,
                high.as_ptr(),
                high.len() as u64,
                &mut rows_ptr,
                &mut n,
                err.as_mut_ptr(),
                err.len(),
            )
        };
        if rc != 0 {
            return Err(err_from_buf(&err));
        }
        let out = if rows_ptr.is_null() || n == 0 {
            Vec::new()
        } else {
            unsafe { slice::from_raw_parts(rows_ptr, n as usize) }.to_vec()
        };
        if !rows_ptr.is_null() {
            unsafe { vcol_sys::free(rows_ptr as *mut c_void) };
        }
        Ok(out)
    }

    pub fn stats(&self) -> Result<FileStats> {
        let mut raw = unsafe { std::mem::zeroed::<vcol_sys::W5FileStats>() };
        let mut err = [0 as c_char; 256];
        let rc = unsafe {
            vcol_sys::w5set_stats(self.ptr, &mut raw, err.as_mut_ptr(), err.len())
        };
        if rc != 0 {
            return Err(err_from_buf(&err));
        }
        Ok(FileStats {
            file_bytes: raw.file_bytes,
            logical_bytes: raw.logical_bytes,
            rows: raw.rows,
            fec_bytes: raw.fec_bytes,
            ncols: raw.ncols,
            nsegments: raw.nsegments,
            ngroups: raw.ngroups,
            is_container: raw.is_container != 0,
            has_fec: raw.has_fec != 0,
        })
    }

    pub fn col_info(&self, col: u32) -> Option<ColInfo> {
        let mut raw = unsafe { std::mem::zeroed::<vcol_sys::W5ColInfo>() };
        let rc = unsafe { vcol_sys::w5set_col_info(self.ptr, col, &mut raw) };
        if rc != 0 {
            return None;
        }
        let name = if raw.name.is_null() {
            String::new()
        } else {
            String::from_utf8_lossy(unsafe {
                slice::from_raw_parts(raw.name, raw.name_len as usize)
            })
            .into_owned()
        };
        Some(ColInfo {
            name,
            dtype: raw.dtype,
            group_id: raw.group_id,
            nsegments: raw.nsegments,
            width: raw.width,
            nulls: raw.nulls,
            has_hashdir: raw.has_hashdir != 0,
            has_timetree: raw.has_timetree != 0,
        })
    }

    pub fn filter(&mut self, preds: &[Pred<'_>], match_all: bool) -> Result<Vec<u64>> {
        let raw_preds: Vec<vcol_sys::W5Pred> = preds
            .iter()
            .map(|p| vcol_sys::W5Pred {
                col: p.col,
                op: p.op as u8,
                val: p.val.as_ptr(),
                val_len: p.val.len() as u64,
                val2: p.val2.as_ptr(),
                val2_len: p.val2.len() as u64,
            })
            .collect();
        let mut rows_ptr: *mut u64 = ptr::null_mut();
        let mut n: u64 = 0;
        let mut err = [0 as c_char; 256];
        let rc = unsafe {
            vcol_sys::w5set_filter(
                self.ptr,
                raw_preds.as_ptr(),
                raw_preds.len() as u32,
                if match_all { 1 } else { 0 },
                &mut rows_ptr,
                &mut n,
                err.as_mut_ptr(),
                err.len(),
            )
        };
        if rc != 0 {
            return Err(err_from_buf(&err));
        }
        let out = if rows_ptr.is_null() || n == 0 {
            Vec::new()
        } else {
            unsafe { slice::from_raw_parts(rows_ptr, n as usize) }.to_vec()
        };
        if !rows_ptr.is_null() {
            unsafe { vcol_sys::free(rows_ptr as *mut c_void) };
        }
        Ok(out)
    }
}

fn check(rc: c_int, err: &[c_char]) -> Result<()> {
    if rc != 0 {
        Err(err_from_buf(err))
    } else {
        Ok(())
    }
}

fn c_text(s: Option<&str>) -> Result<Option<CString>> {
    s.map(|t| CString::new(t).map_err(|_| VcolError("text contains NUL byte".to_string()))).transpose()
}

fn opt_ptr(s: &Option<CString>) -> *const c_char {
    s.as_ref().map_or(ptr::null(), |t| t.as_ptr())
}

/// How a change is made. The default is permanent: old values are not kept and are gone from the file when the call returns.
#[derive(Debug, Clone, Default)]
pub struct Change {
    /// Keep a version of the table as it was before this change.
    pub versioned: bool,
    /// A scope saved in the file: which of the touched cells the version keeps.
    pub scope: Option<String>,
    /// A text stored with the version.
    pub label: Option<String>,
    /// For so many days what the change deletes or replaces can be got back: a version that ends by itself. 0: off.
    pub keep_days: u32,
    /// Old values that no version keeps can never be read, but their bytes may stay until the file is left alone, the program ends or the next fold.
    pub purge_later: bool,
    /// They are gone from the file when the call returns. With neither of the two: when the file was left alone for a while or the program ends.
    pub purge_now: bool,
    /// New rows may bring names behind those an enum has.
    pub new_names: bool,
    /// Of a new file: what may be done with it, a name such as `readonly` or `append-only`, or letters of `rwacduvp`.
    pub permissions: Option<String>,
    /// Of a new file: it never keeps versions of its own.
    pub no_versions_inside: bool,
    /// JPEG files in columns of images are stored a fifth smaller and come back byte for byte, but reading takes longer.
    pub lepton: bool,
}
impl Change {
    fn purge(&self) -> c_int {
        if self.purge_later { 1 } else if self.purge_now { 0 } else { 2 }
    }
    /// What w5_change_options does not take. Not 0: a message in err.
    unsafe fn more(&self, w: *mut vcol_sys::W5Write, permissions: &Option<CString>, err: &mut [c_char]) -> c_int {
        vcol_sys::w5_change_days(w, self.keep_days);
        vcol_sys::w5_change_lepton(w, self.lepton as c_int);
        vcol_sys::w5_change_more(w, self.new_names as c_int, opt_ptr(permissions), self.no_versions_inside as c_int, err.as_mut_ptr(), err.len())
    }
}

/// Runs one change with C options -> the number of the version it made, if any.
fn with_options(c: &Change, f: impl FnOnce(*const vcol_sys::W5Write, *mut c_char, usize) -> c_int) -> Result<Option<u64>> {
    let (scope, label, permissions) = (c_text(c.scope.as_deref())?, c_text(c.label.as_deref())?, c_text(c.permissions.as_deref())?);
    let mut made: u64 = 0;
    let mut err = [0 as c_char; 512];
    let rc = unsafe {
        let w = vcol_sys::w5_change_options(c.versioned as c_int, opt_ptr(&scope), opt_ptr(&label), c.purge(), &mut made);
        let mut rc = c.more(w, &permissions, &mut err);
        if rc == 0 {
            rc = f(w, err.as_mut_ptr(), err.len());
        }
        vcol_sys::free(w as *mut _);
        rc
    };
    check(rc, &err)?;
    Ok(if made != 0 { Some(made) } else { None })
}

pub fn delete_rows(path: impl AsRef<Path>, row_ids: &[u64]) -> Result<()> {
    delete_rows_with(path, row_ids, &Change::default()).map(|_| ())
}

pub fn delete_rows_with(path: impl AsRef<Path>, row_ids: &[u64], change: &Change) -> Result<Option<u64>> {
    let cp = c_path(path)?;
    with_options(change, |w, e, n| unsafe { vcol_sys::w5_delete_rows(cp.as_ptr(), row_ids.as_ptr(), row_ids.len() as u64, w, e, n) })
}

pub fn drop_columns(path: impl AsRef<Path>, names: &[&str], change: &Change) -> Result<Option<u64>> {
    let cp = c_path(path)?;
    let own = names.iter().map(|t| c_text(Some(t)).map(|x| x.unwrap())).collect::<Result<Vec<_>>>()?;
    let ptrs: Vec<*const c_char> = own.iter().map(|t| t.as_ptr()).collect();
    with_options(change, |w, e, n| unsafe { vcol_sys::w5_drop_columns(cp.as_ptr(), ptrs.as_ptr(), ptrs.len() as u32, w, e, n) })
}

/// Folds waiting changes in and writes the file again.
pub fn compact(path: impl AsRef<Path>) -> Result<()> {
    let cp = c_path(path)?;
    with_options(&Change::default(), |w, e, n| unsafe { vcol_sys::w5_compact(cp.as_ptr(), w, e, n) }).map(|_| ())
}

/// Change segments waiting for a fold, and their bytes.
pub fn changes_pending(path: impl AsRef<Path>) -> Result<(u64, u64)> {
    let cp = c_path(path)?;
    let (mut c, mut b) = (0u64, 0u64);
    let mut err = [0 as c_char; 256];
    check(unsafe { vcol_sys::w5_changes_pending(cp.as_ptr(), &mut c, &mut b, err.as_mut_ptr(), err.len()) }, &err)?;
    Ok((c, b))
}

#[derive(Debug, Clone)]
pub struct VersionInfo {
    pub version: u64,
    /// Rows the change touched.
    pub rows: u64,
    pub bytes: u64,
    /// Milliseconds since 1970.
    pub time: i64,
    /// Not folded yet.
    pub pending: bool,
    pub what: String,
    pub label: Option<String>,
    pub scope: Option<String>,
    /// When it ends (`Change::keep_days`), in milliseconds since 1970; 0: never.
    pub until: i64,
}

pub fn versions(path: impl AsRef<Path>) -> Result<Vec<VersionInfo>> {
    let cp = c_path(path)?;
    let mut p: *mut vcol_sys::W5VersionInfo = ptr::null_mut();
    let mut n: u32 = 0;
    let mut err = [0 as c_char; 256];
    check(unsafe { vcol_sys::w5_versions(cp.as_ptr(), &mut p, &mut n, err.as_mut_ptr(), err.len()) }, &err)?;
    let text = |t: *mut c_char| if t.is_null() { None } else { Some(unsafe { CStr::from_ptr(t) }.to_string_lossy().into_owned()) };
    let out = (0..n as usize)
        .map(|k| {
            let v = unsafe { &*p.add(k) };
            VersionInfo { version: v.version, rows: v.rows, bytes: v.bytes, time: v.time, pending: v.pending != 0, what: text(v.what).unwrap_or_default(), label: text(v.label), scope: text(v.scope), until: v.until }
        })
        .collect();
    unsafe { vcol_sys::w5_versions_free(p, n) };
    Ok(out)
}

/// Rewrites all history as small as possible; reading an old value undoes at most `deep` differences (0: 16).
pub fn versions_pack(path: impl AsRef<Path>, deep: u32) -> Result<()> {
    let cp = c_path(path)?;
    with_options(&Change::default(), |w, e, n| unsafe { vcol_sys::w5_versions_pack(cp.as_ptr(), deep, w, e, n) }).map(|_| ())
}

/// Versions below `before` go, from the bytes too.
pub fn versions_drop(path: impl AsRef<Path>, before: u64) -> Result<()> {
    let cp = c_path(path)?;
    with_options(&Change::default(), |w, e, n| unsafe { vcol_sys::w5_versions_drop(cp.as_ptr(), before, w, e, n) }).map(|_| ())
}

fn take_buf(rc: c_int, b: vcol_sys::WJBuf, err: &[c_char]) -> Result<String> {
    let s = if b.p.is_null() { String::new() } else { String::from_utf8_lossy(unsafe { std::slice::from_raw_parts(b.p, b.n as usize) }).into_owned() };
    unsafe { vcol_sys::free(b.p as *mut _) };
    check(rc, err)?;
    Ok(s)
}

/// What differs between two versions (0: now), as JSON.
pub fn diff(path: impl AsRef<Path>, from: u64, to: u64, scope: Option<&str>) -> Result<String> {
    let cp = c_path(path)?;
    let sc = c_text(scope)?;
    let mut b = vcol_sys::WJBuf { p: ptr::null_mut(), n: 0, cap: 0 };
    let mut err = [0 as c_char; 256];
    let rc = unsafe { vcol_sys::w5_diff(cp.as_ptr(), from, to, opt_ptr(&sc), &mut b, err.as_mut_ptr(), err.len()) };
    take_buf(rc, b, &err)
}

/// Makes the table, or the cells of a saved scope, what it was right before change `version`.
pub fn restore(path: impl AsRef<Path>, version: u64, scope: Option<&str>, change: &Change) -> Result<Option<u64>> {
    let cp = c_path(path)?;
    let sc = c_text(scope)?;
    with_options(change, |w, e, n| unsafe { vcol_sys::w5_restore(cp.as_ptr(), version, opt_ptr(&sc), w, e, n) })
}

/// The scopes saved in a file, as JSON.
pub fn scopes(path: impl AsRef<Path>) -> Result<String> {
    let cp = c_path(path)?;
    let mut b = vcol_sys::WJBuf { p: ptr::null_mut(), n: 0, cap: 0 };
    let mut err = [0 as c_char; 256];
    let rc = unsafe { vcol_sys::w5_scopes(cp.as_ptr(), &mut b, err.as_mut_ptr(), err.len()) };
    take_buf(rc, b, &err)
}

pub fn fec_add(path: impl AsRef<Path>, fec_pct: u8) -> Result<()> {
    let cp = c_path(path)?;
    let mut err = [0 as c_char; 256];
    let rc = unsafe { vcol_sys::w5_fec_add(cp.as_ptr(), fec_pct, err.as_mut_ptr(), err.len()) };
    if rc != 0 {
        Err(err_from_buf(&err))
    } else {
        Ok(())
    }
}

pub fn fec_verify(path: impl AsRef<Path>) -> Result<u32> {
    let cp = c_path(path)?;
    let mut bad: u32 = 0;
    let mut err = [0 as c_char; 256];
    let rc = unsafe { vcol_sys::w5_fec_verify(cp.as_ptr(), &mut bad, err.as_mut_ptr(), err.len()) };
    if rc != 0 {
        Err(err_from_buf(&err))
    } else {
        Ok(bad)
    }
}

pub fn fec_repair(path: impl AsRef<Path>, fix: bool) -> Result<u32> {
    let cp = c_path(path)?;
    let mut repaired: u32 = 0;
    let mut err = [0 as c_char; 256];
    let rc = unsafe {
        vcol_sys::w5_fec_repair(
            cp.as_ptr(),
            if fix { 1 } else { 0 },
            &mut repaired,
            err.as_mut_ptr(),
            err.len(),
        )
    };
    if rc != 0 {
        Err(err_from_buf(&err))
    } else {
        Ok(repaired)
    }
}

pub fn year_encode(year: i32) -> u16 {
    unsafe { vcol_sys::w5_year_encode(year) }
}

pub fn year_decode(code: u16) -> (i32, bool, bool) {
    let mut is_leap: c_int = 0;
    let mut is_bce: c_int = 0;
    let y = unsafe { vcol_sys::w5_year_decode(code, &mut is_leap, &mut is_bce) };
    (y, is_leap != 0, is_bce != 0)
}

/// The values of one column of a batch.
#[derive(Debug, Clone, PartialEq)]
pub enum Values {
    /// Whole numbers, bools, datetimes (in the unit of the column) and decimals (without the point).
    Ints(Vec<i64>),
    Floats(Vec<f64>),
    /// Texts, files and label names; every other type as JSON text.
    Bytes(Vec<Vec<u8>>),
}

/// A type with parts, or bytes, and what it consists of.
#[derive(Debug, Clone, PartialEq)]
pub struct Form {
    /// `struct`, `enum`, `complex`, `fraction` or `bytes`.
    pub kind: String,
    /// `{"fields":{"x":"f8","y":"f8"},"called":"Point"}`, `{"names":["open","paid"]}`, `{"of":"f8"}`, `{"size":16}`; or nothing, for the usual one.
    pub json: String,
}

#[derive(Debug, Clone, PartialEq)]
pub struct Column {
    pub name: String,
    /// `None`: no nulls.
    pub valid: Option<Vec<bool>>,
    pub values: Values,
    /// Writing: `Bytes` are image files, not texts; with a form of the kind `vcol`: whole Vcol files, see [`Column::nested`].
    pub files: bool,
    /// Types with parts, and bytes. `values` are `Bytes`: the names of an enum and bytes as they are, and JSON for the others: `{"x": 1.5}`, `{"re": 1, "im": -2}`, `"1/3"`.
    pub form: Option<Form>,
}

impl Column {
    pub fn new(name: &str, values: Values) -> Self {
        Self { name: name.to_string(), valid: None, values, files: false, form: None }
    }
    /// Whole Vcol files as values, one in each row (`.vcol` or `.pkg.vcol`).
    pub fn nested(name: &str, values: Vec<Vec<u8>>) -> Self {
        Self { files: true, form: Some(Form { kind: "vcol".to_string(), json: String::new() }), ..Self::new(name, Values::Bytes(values)) }
    }
    /// A column of a type with parts, or of bytes; see [`Form`].
    pub fn formed(name: &str, kind: &str, json: &str, values: Vec<Vec<u8>>) -> Self {
        Self { form: Some(Form { kind: kind.to_string(), json: json.to_string() }), ..Self::new(name, Values::Bytes(values)) }
    }
    pub fn len(&self) -> usize {
        match &self.values {
            Values::Ints(v) => v.len(),
            Values::Floats(v) => v.len(),
            Values::Bytes(v) => v.len(),
        }
    }
    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }
    /// What it holds in memory, for [`workers::spawn_sized`].
    pub fn bytes(&self) -> u64 {
        let values = match &self.values {
            Values::Ints(v) => v.len() * 8,
            Values::Floats(v) => v.len() * 8,
            Values::Bytes(v) => v.iter().map(|b| b.len() + std::mem::size_of::<Vec<u8>>()).sum(),
        };
        (values + self.valid.as_ref().map_or(0, Vec::len) + self.name.len()) as u64
    }
}

/// Which rows and columns a scan reads. The default is everything in batches of 65536 rows.
#[derive(Debug, Clone, Default)]
pub struct ScanOptions<'a> {
    /// Empty: all columns.
    pub cols: Vec<u32>,
    pub start: u64,
    /// 0: to the last row.
    pub count: u64,
    pub batch_rows: u64,
    pub batch_bytes: u64,
    pub filter: Vec<Pred<'a>>,
    pub match_any: bool,
    pub threads: i32,
}

/// Batches of rows; also an iterator.
pub struct Scan<'t> {
    ptr: *mut vcol_sys::W5Scan,
    names: Vec<String>,
    forms: Vec<Option<Form>>,
    rows: usize,
    table: std::marker::PhantomData<&'t mut Table>,
}

impl Drop for Scan<'_> {
    fn drop(&mut self) {
        unsafe { vcol_sys::w5scan_close(self.ptr) };
    }
}

impl Table {
    pub fn scan(&mut self, o: &ScanOptions<'_>) -> Result<Scan<'_>> {
        let cols: Vec<u32> = if o.cols.is_empty() { (0..self.ncols()).collect() } else { o.cols.clone() };
        let preds: Vec<vcol_sys::W5Pred> = o
            .filter
            .iter()
            .map(|p| vcol_sys::W5Pred { col: p.col, op: p.op as u8, val: p.val.as_ptr(), val_len: p.val.len() as u64, val2: p.val2.as_ptr(), val2_len: p.val2.len() as u64 })
            .collect();
        let raw = vcol_sys::W5ScanOpt {
            cols: cols.as_ptr(),
            nc: cols.len() as u32,
            start: o.start,
            count: o.count,
            batch_rows: o.batch_rows,
            batch_bytes: o.batch_bytes,
            preds: preds.as_ptr(),
            npreds: preds.len() as u32,
            match_any: o.match_any as c_int,
            threads: o.threads,
        };
        let mut err = [0 as c_char; 256];
        let ptr = unsafe { vcol_sys::w5scan_open_opt(self.ptr, &raw, err.as_mut_ptr(), err.len()) };
        if ptr.is_null() {
            return Err(err_from_buf(&err));
        }
        let names = cols.iter().map(|&c| self.col_name(c).unwrap_or_default()).collect();
        let forms = cols.iter().map(|&c| self.form(c)).collect();
        Ok(Scan { ptr, names, forms, rows: 0, table: std::marker::PhantomData })
    }

    /// One text, document or file, read in pieces; `None` for a null.
    pub fn open_value(&mut self, col: u32, row: u64) -> Result<Option<Value<'_>>> {
        let mut ptr = ptr::null_mut();
        let mut size = 0u64;
        let mut err = [0 as c_char; 256];
        match unsafe { vcol_sys::w5blob_open(self.ptr, col, row, &mut ptr, &mut size, err.as_mut_ptr(), err.len()) } {
            0 => Ok(Some(Value { ptr, at: 0, size, table: std::marker::PhantomData })),
            1 => Ok(None),
            _ => Err(err_from_buf(&err)),
        }
    }
}

impl Scan<'_> {
    /// The next batch, `None` after the last one.
    pub fn next_batch(&mut self) -> Result<Option<Vec<Column>>> {
        let mut vals: Vec<vcol_sys::W5Val> = self.names.iter().map(|_| unsafe { std::mem::zeroed() }).collect();
        let mut got = 0u64;
        let mut err = [0 as c_char; 256];
        let rc = unsafe { vcol_sys::w5scan_next(self.ptr, vals.as_mut_ptr(), &mut got, err.as_mut_ptr(), err.len()) };
        self.rows = got as usize;
        if rc <= 0 {
            return if rc == 0 { Ok(None) } else { Err(err_from_buf(&err)) };
        }
        let mut out = Vec::with_capacity(vals.len());
        for ((v, name), form) in vals.iter_mut().zip(&self.names).zip(&self.forms) {
            out.push(Column { form: form.clone(), ..unsafe { column_of(v, got as usize, name) } });
            unsafe { vcol_sys::w5v_free(v) };
        }
        Ok(Some(out))
    }

    /// The row numbers of the last batch.
    pub fn rows(&self) -> Vec<u64> {
        let mut out = vec![0u64; self.rows];
        if self.rows > 0 {
            unsafe { vcol_sys::w5scan_rows(self.ptr, out.as_mut_ptr()) };
        }
        out
    }

    /// The next batch starts at this row, or at the next one that passes the filter.
    pub fn seek(&mut self, row: u64) {
        unsafe { vcol_sys::w5scan_seek(self.ptr, row) };
        self.rows = 0;
    }
}

impl Iterator for Scan<'_> {
    type Item = Result<Vec<Column>>;
    fn next(&mut self) -> Option<Self::Item> {
        self.next_batch().transpose()
    }
}

/// The bytes from ends[r - 1] to ends[r].
unsafe fn piece(bytes: *const u8, ends: *const u64, r: usize) -> Vec<u8> {
    let a = if r > 0 { *ends.add(r - 1) } else { 0 } as usize;
    let n = *ends.add(r) as usize - a;
    if n == 0 { Vec::new() } else { slice::from_raw_parts(bytes.add(a), n).to_vec() }
}

unsafe fn column_of(v: &vcol_sys::W5Val, n: usize, name: &str) -> Column {
    let valid = if v.valid.is_null() { None } else { Some(slice::from_raw_parts(v.valid, n).iter().map(|&x| x != 0).collect::<Vec<bool>>()) };
    let ok = |r: usize| valid.as_ref().map_or(true, |x| x[r]);
    let w = v.w as usize;
    let float = v.k as u8 == b'f';
    let values = match v.kind {
        vcol_sys::W5V_BYTES => Values::Bytes((0..n).map(|r| if ok(r) { piece(v.bytes, v.ends, r) } else { Vec::new() }).collect()),
        vcol_sys::W5V_LABELS => Values::Bytes(
            (0..n)
                .map(|r| {
                    let c = *(v.data as *const u32).add(r);
                    if ok(r) && c < v.nlevels { piece(v.lbytes, v.lends, c as usize) } else { Vec::new() }
                })
                .collect(),
        ),
        vcol_sys::W5V_DATETIME | vcol_sys::W5V_DECIMAL => Values::Ints((0..n).map(|r| *(v.data as *const i64).add(r)).collect()),
        vcol_sys::W5V_NUMBERS if float && w == 8 => Values::Floats((0..n).map(|r| *(v.data as *const f64).add(r)).collect()),
        vcol_sys::W5V_NUMBERS if float && w == 4 => Values::Floats((0..n).map(|r| *(v.data as *const f32).add(r) as f64).collect()),
        vcol_sys::W5V_NUMBERS if !float => Values::Ints(
            (0..n)
                .map(|r| {
                    let x = (0..w).rev().fold(0u64, |x, k| x << 8 | *v.data.add(r * w + k) as u64);
                    let s = 64 - 8 * w as u32;
                    if v.k as u8 == b'i' { ((x << s) as i64) >> s } else { x as i64 }
                })
                .collect(),
        ),
        _ => {
            let mut b = vcol_sys::WJBuf { p: ptr::null_mut(), n: 0, cap: 0 };
            let all = (0..n)
                .map(|r| {
                    b.n = 0;
                    if ok(r) && vcol_sys::w5v_json(v, r as u64, 0, &mut b) == 0 && b.n > 0 { slice::from_raw_parts(b.p, b.n as usize).to_vec() } else { Vec::new() }
                })
                .collect();
            vcol_sys::free(b.p as *mut c_void);
            Values::Bytes(all)
        }
    };
    Column { name: name.to_string(), valid, values, files: false, form: None }
}

/// One value in pieces: `Read` and `Seek`.
pub struct Value<'t> {
    ptr: *mut vcol_sys::W5Blob,
    at: u64,
    size: u64,
    table: std::marker::PhantomData<&'t mut Table>,
}

impl Value<'_> {
    pub fn size(&self) -> u64 {
        self.size
    }
}

impl Drop for Value<'_> {
    fn drop(&mut self) {
        unsafe { vcol_sys::w5blob_close(self.ptr) };
    }
}

impl std::io::Read for Value<'_> {
    fn read(&mut self, buf: &mut [u8]) -> std::io::Result<usize> {
        let mut err = [0 as c_char; 256];
        let n = unsafe { vcol_sys::w5blob_read(self.ptr, buf.as_mut_ptr(), buf.len() as u64, err.as_mut_ptr(), err.len()) };
        if n < 0 {
            return Err(std::io::Error::new(std::io::ErrorKind::Other, err_from_buf(&err)));
        }
        self.at += n as u64;
        Ok(n as usize)
    }
}

impl std::io::Seek for Value<'_> {
    fn seek(&mut self, to: std::io::SeekFrom) -> std::io::Result<u64> {
        let at = match to {
            std::io::SeekFrom::Start(x) => Some(x),
            std::io::SeekFrom::Current(x) => self.at.checked_add_signed(x),
            std::io::SeekFrom::End(x) => self.size.checked_add_signed(x),
        };
        let at = at.ok_or_else(|| std::io::Error::new(std::io::ErrorKind::InvalidInput, "position out of range"))?;
        self.at = at.min(self.size);
        unsafe { vcol_sys::w5blob_seek(self.ptr, self.at) };
        Ok(self.at)
    }
}

pub use vcol_sys::W5Range as Range;

impl Table {
    /// Many ranges of rows and many columns (none given: all) in one call: the rows of all ranges one after another.
    pub fn read_ranges(&mut self, cols: &[u32], ranges: &[Range]) -> Result<Vec<Column>> {
        let cols: Vec<u32> = if cols.is_empty() { (0..self.ncols()).collect() } else { cols.to_vec() };
        let mut vals: Vec<vcol_sys::W5Val> = cols.iter().map(|_| unsafe { std::mem::zeroed() }).collect();
        let mut err = [0 as c_char; 256];
        let rc = unsafe { vcol_sys::w5set_read_ranges(self.ptr, cols.as_ptr(), cols.len() as u32, ranges.as_ptr(), ranges.len() as u64, 0, vals.as_mut_ptr(), err.as_mut_ptr(), err.len()) };
        check(rc, &err)?;
        let n = ranges.iter().map(|r| r.count as usize).sum();
        let mut out = Vec::with_capacity(cols.len());
        for (v, &c) in vals.iter_mut().zip(&cols) {
            let name = self.col_name(c).unwrap_or_default();
            out.push(Column { form: self.form(c), ..unsafe { column_of(v, n, &name) } });
            unsafe { vcol_sys::w5v_free(v) };
        }
        Ok(out)
    }

    /// The row numbers of many keys, found in one pass over the column.
    pub fn find_many(&mut self, col: u32, keys: &Column) -> Result<Vec<Vec<u64>>> {
        let raw = raw_columns(slice::from_ref(keys))?;
        let mut ends = vec![0u64; keys.len()];
        let mut rows = ptr::null_mut();
        let mut err = [0 as c_char; 256];
        check(unsafe { vcol_sys::w5set_find_many(self.ptr, col, raw.raw.as_ptr(), &mut rows, ends.as_mut_ptr(), err.as_mut_ptr(), err.len()) }, &err)?;
        let mut at = 0usize;
        let out = ends
            .iter()
            .map(|&e| {
                let n = e as usize - at;
                let part = if n == 0 { Vec::new() } else { unsafe { slice::from_raw_parts(rows.add(at), n) }.to_vec() };
                at = e as usize;
                part
            })
            .collect();
        unsafe { vcol_sys::free(rows as *mut c_void) };
        Ok(out)
    }
}

/// One change of [`apply`]. Row numbers are those of the table before the call.
#[derive(Debug, Clone)]
pub enum Op {
    Append(Vec<Column>),
    Update(Vec<u64>, Vec<Column>),
    Delete(Vec<u64>),
    /// The key column, then the rows.
    Upsert(String, Vec<Column>),
}

/// Many changes as one: all of them or none, and at most one version, whose number is returned.
pub fn apply(path: impl AsRef<Path>, ops: &[Op], change: &Change) -> Result<Option<u64>> {
    let cp = c_path(path)?;
    let mut keep = Vec::with_capacity(ops.len());
    let mut raw = Vec::with_capacity(ops.len());
    for o in ops {
        let (op, rows, cols, key): (c_int, &[u64], &[Column], Option<&str>) = match o {
            Op::Append(c) => (vcol_sys::W5OP_APPEND, &[], c, None),
            Op::Update(r, c) => (vcol_sys::W5OP_UPDATE, r, c, None),
            Op::Delete(r) => (vcol_sys::W5OP_DELETE, r, &[], None),
            Op::Upsert(k, c) => (vcol_sys::W5OP_UPSERT, &[], c, Some(k)),
        };
        let (c, key) = (raw_columns(cols)?, c_text(key)?);
        raw.push(vcol_sys::W5Op { op, rows: rows.as_ptr(), nrows: rows.len() as u64, in_: if cols.is_empty() { ptr::null() } else { c.raw.as_ptr() }, ncols: cols.len() as u32, key: opt_ptr(&key) });
        keep.push((c, key));
    }
    with_options(change, |w, e, n| unsafe { vcol_sys::w5_apply(cp.as_ptr(), raw.as_ptr(), raw.len() as u32, w, e, n) })
}

/// What a [`Writer`] does with its rows.
#[derive(Debug, Clone, Default)]
pub enum WriteMode {
    /// A new table; it appears under its name when `finish` returns.
    #[default]
    New,
    Append,
    /// Rows whose key (a column) is there take the place of the old ones.
    Upsert(String),
    /// Values of rows given by number.
    Update,
    /// Rows given by number; they go at `finish`, all together.
    Delete,
}

/// Sizes of 0 mean segments of 2^20 rows or 64 MiB.
#[derive(Debug, Clone, Default)]
pub struct WriterOptions {
    pub mode: WriteMode,
    pub batch_rows: u64,
    pub batch_bytes: u64,
    pub change: Change,
}

/// Writes rows in batches of any size. Dropped without `finish` it is aborted: a new table does not appear.
pub struct Writer {
    ptr: *mut vcol_sys::W5StreamWriter,
    _texts: [Option<CString>; 2],
    _made: Box<u64>,
}

unsafe impl Send for Writer {}

impl Drop for Writer {
    fn drop(&mut self) {
        unsafe { vcol_sys::w5sw_abort(self.ptr) };
    }
}

struct RawColumns {
    raw: Vec<vcol_sys::W5In>,
    _own: Vec<(Vec<u8>, Vec<u8>, Vec<u64>)>,
    _keep: Keep,
}
/// What the library makes for columns with parts.
struct Keep(vcol_sys::W5Keep);
impl Drop for Keep {
    fn drop(&mut self) {
        unsafe { vcol_sys::w5b_keep_free(&mut self.0) };
    }
}

fn raw_columns(cols: &[Column]) -> Result<RawColumns> {
    let mut raw = Vec::with_capacity(cols.len());
    let mut own = Vec::with_capacity(cols.len());
    let mut keep = Keep(vcol_sys::W5Keep { p: ptr::null_mut(), n: 0, cap: 0 });
    for c in cols {
        if c.valid.as_ref().map_or(false, |v| v.len() != c.len()) {
            return Err(VcolError(format!("column '{}': as many valid as values", c.name)));
        }
        let valid: Vec<u8> = c.valid.iter().flatten().map(|&x| x as u8).collect();
        let mut x: vcol_sys::W5In = unsafe { std::mem::zeroed() };
        x.name = c.name.as_ptr();
        x.name_len = c.name.len() as u32;
        x.rows = c.len() as u64;
        x.valid = if c.valid.is_some() { valid.as_ptr() } else { ptr::null() };
        x.kind = vcol_sys::W5I_NUMBERS;
        x.nw = 8;
        let (mut bytes, mut ends) = (Vec::new(), Vec::new());
        match &c.values {
            Values::Ints(v) => {
                x.nk = b'i' as c_char;
                x.values = v.as_ptr() as *const c_void;
            }
            Values::Floats(v) => {
                x.nk = b'f' as c_char;
                x.values = v.as_ptr() as *const c_void;
            }
            Values::Bytes(v) => {
                for b in v {
                    bytes.extend_from_slice(b);
                    ends.push(bytes.len() as u64);
                }
                x.kind = if c.files { vcol_sys::W5I_FILES } else { vcol_sys::W5I_TEXT };
                x.arr.code = if !c.files { 0 } else if c.form.as_ref().is_some_and(|f| f.kind == "vcol") { 0xF3 } else { 0xE1 };
                x.bytes = bytes.as_ptr();
                x.ends = ends.as_ptr();
            }
        }
        if let Some(f) = c.form.as_ref().filter(|f| f.kind != "vcol") {
            if !matches!(c.values, Values::Bytes(_)) {
                return Err(VcolError(format!("column '{}': values of kind {} are given in Bytes", c.name, f.kind)));
            }
            let (kind, json) = (c_text(Some(&f.kind))?, c_text(Some(&f.json))?);
            let how = match f.kind.as_str() {
                "enum" => vcol_sys::W5F_TEXT,
                "bytes" => vcol_sys::W5F_RAW,
                _ => vcol_sys::W5F_JSON,
            };
            let texts = vcol_sys::W5In { kind: vcol_sys::W5I_TEXT, ..x };
            let mut err = [0 as c_char; 512];
            check(unsafe { vcol_sys::w5_form_in(&texts, how, opt_ptr(&kind), opt_ptr(&json), &mut x, &mut keep.0, err.as_mut_ptr(), err.len()) }, &err)?;
        }
        raw.push(x);
        own.push((valid, bytes, ends)); // moving a Vec does not move what it points to
    }
    Ok(RawColumns { raw, _own: own, _keep: keep })
}

impl Writer {
    pub fn new(path: impl AsRef<Path>) -> Result<Self> {
        Self::with_options(path, &WriterOptions::default())
    }

    pub fn with_options(path: impl AsRef<Path>, o: &WriterOptions) -> Result<Self> {
        let cp = c_path(path)?;
        let texts = [c_text(o.change.scope.as_deref())?, c_text(o.change.label.as_deref())?];
        let permissions = c_text(o.change.permissions.as_deref())?;
        let mut made = Box::new(0u64);
        let (mode, key) = match &o.mode {
            WriteMode::New => (vcol_sys::W5SW_NEW, None),
            WriteMode::Append => (vcol_sys::W5SW_APPEND, None),
            WriteMode::Upsert(k) => (vcol_sys::W5SW_UPSERT, Some(k.as_str())),
            WriteMode::Update => (vcol_sys::W5SW_UPDATE, None),
            WriteMode::Delete => (vcol_sys::W5SW_DELETE, None),
        };
        let key = c_text(key)?;
        let so = vcol_sys::W5StreamOpt { mode, key: opt_ptr(&key), batch_rows: o.batch_rows, batch_bytes: o.batch_bytes };
        let mut err = [0 as c_char; 512];
        let ptr = unsafe {
            let w = vcol_sys::w5_change_options(o.change.versioned as c_int, opt_ptr(&texts[0]), opt_ptr(&texts[1]), o.change.purge(), &mut *made);
            let p = if o.change.more(w, &permissions, &mut err) != 0 { ptr::null_mut() } else { vcol_sys::w5sw_open_opt(cp.as_ptr(), w, &so, err.as_mut_ptr(), err.len()) };
            vcol_sys::free(w as *mut _);
            p
        };
        if ptr.is_null() {
            return Err(err_from_buf(&err));
        }
        Ok(Self { ptr, _texts: texts, _made: made })
    }

    fn push(&mut self, rows: Option<&[u64]>, cols: &[Column], begin: bool) -> Result<()> {
        let c = raw_columns(cols)?;
        let ids = rows.map_or(ptr::null(), |r| r.as_ptr());
        let batch = if cols.is_empty() { ptr::null() } else { c.raw.as_ptr() };
        let mut err = [0 as c_char; 512];
        let rc = unsafe {
            if begin {
                vcol_sys::w5sw_begin(self.ptr, ids, batch, cols.len() as u32, err.as_mut_ptr(), err.len())
            } else {
                vcol_sys::w5sw_push_rows(self.ptr, ids, rows.map_or(0, |r| r.len() as u64), batch, cols.len() as u32, err.as_mut_ptr(), err.len())
            }
        };
        check(rc, &err)
    }

    /// Adds rows.
    pub fn write(&mut self, cols: &[Column]) -> Result<()> {
        self.push(None, cols, false)
    }

    /// New values for rows by number (`Update`), or with no columns the rows to delete (`Delete`).
    pub fn write_rows(&mut self, rows: &[u64], cols: &[Column]) -> Result<()> {
        self.push(Some(rows), cols, false)
    }

    /// One row whose value in column `col` (an index into `cols`) comes from `src` in pieces. `row`: its number, for `Update`.
    /// When `src` fails the row stays open and the writer can only be dropped.
    pub fn write_from(&mut self, row: Option<u64>, cols: &[Column], col: u32, src: &mut dyn std::io::Read) -> Result<()> {
        self.push(row.as_ref().map(slice::from_ref), cols, true)?;
        let mut err = [0 as c_char; 512];
        let mut buf = vec![0u8; 1 << 18];
        loop {
            let n = match src.read(&mut buf) {
                Ok(0) => break,
                Ok(n) => n,
                Err(e) if e.kind() == std::io::ErrorKind::Interrupted => continue,
                Err(e) => return Err(VcolError(e.to_string())),
            };
            check(unsafe { vcol_sys::w5sw_more(self.ptr, col, buf.as_ptr(), n as u64, err.as_mut_ptr(), err.len()) }, &err)?;
        }
        check(unsafe { vcol_sys::w5sw_end(self.ptr, err.as_mut_ptr(), err.len()) }, &err)
    }

    /// All that is left of a scan, batch by batch.
    pub fn write_scan(&mut self, scan: &mut Scan<'_>) -> Result<()> {
        let mut err = [0 as c_char; 512];
        check(unsafe { vcol_sys::w5sw_push_scan(self.ptr, scan.ptr, err.as_mut_ptr(), err.len()) }, &err)
    }

    /// Writes the waiting rows now.
    pub fn flush(&mut self) -> Result<()> {
        let mut err = [0 as c_char; 512];
        check(unsafe { vcol_sys::w5sw_flush(self.ptr, err.as_mut_ptr(), err.len()) }, &err)
    }

    /// Writes the rest -> number of rows.
    pub fn finish(mut self) -> Result<u64> {
        let mut err = [0 as c_char; 512];
        let mut n = 0u64;
        let p = std::mem::replace(&mut self.ptr, ptr::null_mut());
        check(unsafe { vcol_sys::w5sw_finish(p, &mut n, err.as_mut_ptr(), err.len()) }, &err)?;
        Ok(n)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn blocks_of_a_spreadsheet() {
        assert!(workers::blocks(None, "{\"do\":\"catalog\"}").unwrap().contains("\"XLOOKUP\""));
        assert!(workers::excel("{\"do\":\"sheets\",\"from\":\"no such file.xlsx\"}").is_err());
        assert!(workers::blocks(Some("no such file.vcol"), "{\"do\":\"columns\"}").is_err());
        assert!(workers::dataset("no such file.vcol", "{\"do\":\"list\"}").is_err());
    }
    #[test]
    fn many_tables_in_a_file() {
        let d = std::env::temp_dir().join(format!("vcol_tables_{}", std::process::id()));
        std::fs::create_dir_all(&d).unwrap();
        let f = d.join("many.vcol");
        let p = workers::quoted(f.to_str().unwrap());
        for name in ["a", "A"] {
            workers::tables(&format!("{{\"do\":\"add\",\"path\":{p},\"table\":\"{name}\",\"rows\":[{{\"id\":1}},{{\"id\":2}}]}}")).unwrap();
        }
        let r = workers::tables(&format!("{{\"do\":\"list\",\"path\":{p}}}")).unwrap();
        assert_eq!(workers::history(&format!("{{\"path\":{p}}}")).unwrap(), "{\"on\":false,\"exists\":false}");
        assert!(workers::history(&format!("{{\"do\":\"on\",\"most\":300,\"path\":{p}}}")).unwrap().contains("\"index_bytes\":2"));
        assert!(workers::history(&format!("{{\"do\":\"list\",\"path\":{p}}}")).unwrap().contains("switched on"));
        assert!(workers::history(&format!("{{\"do\":\"off\",\"path\":{p}}}")).unwrap().contains("\"on\":false,\"exists\":true"));
        assert_eq!(r, "{\"tables\":[{\"name\":\"a\",\"id\":0,\"rows\":2},{\"name\":\"A\",\"id\":1,\"rows\":2}],\"named\":true}");
        assert_eq!(Table::open(table_address(&f, "main", "A").unwrap()).unwrap().rows(), 2);
        assert!(workers::config(f.to_str().unwrap(), "{\"do\":\"check\"}").unwrap().contains("\"wrong\":0"));
        let to = workers::quoted(d.join("many.pkg.vcol").to_str().unwrap());
        workers::package(&format!("{{\"do\":\"pack\",\"what\":[{p}],\"to\":{to}}}")).unwrap();
        assert!(workers::package(&format!("{{\"do\":\"check\",\"path\":{to}}}")).unwrap().contains("\"wrong\":0"));
        assert!(workers::nested(&format!("{{\"do\":\"info\",\"path\":{to}}}")).unwrap().contains("\"use\":\"package\""));
        std::fs::remove_dir_all(&d).unwrap();
    }
    #[test]
    fn a_table_in_many_files() {
        let d = std::env::temp_dir().join(format!("vcol_sets_{}", std::process::id()));
        std::fs::create_dir_all(&d).unwrap();
        let p = workers::quoted(d.join("s.ptn.lku").to_str().unwrap());
        workers::partitions(&format!("{{\"do\":\"write\",\"path\":{p},\"table\":\"t\",\"rows\":[{{\"id\":1}},{{\"id\":2}},{{\"id\":3}}],\"split\":{{\"rows\":2}}}}")).unwrap();
        let r = workers::partitions(&format!("{{\"do\":\"read\",\"path\":{p},\"table\":\"t\",\"ids\":[2,0]}}")).unwrap();
        assert_eq!(r, "{\"rows\":3,\"ids\":[2,0],\"data\":[{\"id\":3},{\"id\":1}]}");
        std::fs::remove_dir_all(&d).unwrap();
    }
    #[test]
    fn year_roundtrip() {
        for y in [-500, 1970, 2000, 2024, 2026] {
            let code = year_encode(y);
            let (dy, _leap, bce) = year_decode(code);
            assert_eq!(dy, y);
            assert_eq!(bce, y < 0);
        }
    }

    #[test]
    fn versions_roundtrip() {
        let src = Path::new(env!("CARGO_MANIFEST_DIR")).join("..").join("..").join(".dmp").join("conformance").join("numeric.vcol");
        if !src.exists() {
            return;
        }
        let p = std::env::temp_dir().join(format!("vcol-rs-{}.vcol", std::process::id()));
        std::fs::copy(&src, &p).unwrap();
        let before = Table::open(&p).unwrap().rows();
        let keep = Change { versioned: true, label: Some("first".into()), ..Default::default() };
        assert_eq!(delete_rows_with(&p, &[0], &keep).unwrap(), Some(1));
        assert_eq!(Table::open(&p).unwrap().rows(), before - 1);
        let mut old = Table::open_at(&p, 1).unwrap();
        assert_eq!((old.rows(), old.version()), (before, 1));
        assert!(old.kept(0).unwrap().iter().all(|&k| k));
        assert_eq!(old.row_ids(0, 1).unwrap(), vec![0]);
        drop(old);
        let v = versions(&p).unwrap();
        assert_eq!((v.len(), v[0].label.as_deref()), (1, Some("first")));
        assert!(diff(&p, 1, 0, None).unwrap().contains("\"rows_removed\":[0]"));
        versions_pack(&p, 0).unwrap();
        assert_eq!(Table::open_at(&p, 1).unwrap().rows(), before);
        restore(&p, 1, None, &Change::default()).unwrap();
        assert_eq!(Table::open(&p).unwrap().rows(), before);
        versions_drop(&p, u64::MAX).unwrap();
        assert!(versions(&p).unwrap().is_empty());
        let _ = std::fs::remove_file(p.with_extension("vcol.lock"));
        std::fs::remove_file(&p).unwrap();
    }

    #[test]
    fn files_from_others_go_through_the_safe_reader() {
        let normal = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../.dmp/conformance/numeric.vcol");
        if normal.exists() {
            let e = Table::open_safe(&normal, &[]).err().expect("a normal file is not a safe one");
            assert!(!e.to_string().contains("built without"), "{e}");
        }
        let good = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../.dmp/build/safe_files/good-300-0.vcol");
        if good.exists() {
            let (t, by) = Table::open_safe(&good, &[]).unwrap();
            assert_eq!((t.rows(), by), (300, None));
            let tmp = std::env::temp_dir().join(format!("vcol_sealed_{}.vcolx", std::process::id()));
            seal(&good, &tmp, &[7; 32]).unwrap();
            assert!(Table::open_safe_with(&tmp, &SafeOptions { secret: Some(&[8; 32]), ..Default::default() }).is_err());
            assert_eq!(Table::open_safe_with(&tmp, &SafeOptions { secret: Some(&[7; 32]), parts: true, ..Default::default() }).unwrap().0.rows(), 300);
            assert_eq!(Table::open_sealed(&tmp, &[7; 32]).unwrap().rows(), 300);
            unseal(&tmp, &tmp, &[7; 32]).unwrap();
            assert_eq!(std::fs::read(&tmp).unwrap(), std::fs::read(&good).unwrap());
            assert!(sign_inside(&tmp, &tmp, None, None, Some("now"), None).is_err() && sign_remove(&tmp).is_err());
            std::fs::remove_file(&tmp).unwrap();
        }
    }

    #[test]
    fn a_card_needs_card_memory() {
        let path = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../.dmp/conformance/numeric.vcol");
        if !path.exists() {
            return;
        }
        let mut t = Table::open(&path).unwrap();
        let rows = t.rows();
        let mut asked = 0;
        for col in 0..t.ncols() {
            let Ok(mut card) = t.card_ask(col, 0, rows) else { continue };
            asked += 1;
            assert_eq!((card.rows, card.to, card.nulls), (rows, 0, 0));
            assert!(card.bytes >= rows * card.w as u64);
            card.to_size = card.bytes;
            assert!(unsafe { t.card_read(col, 0, rows, &mut card) }.is_err(), "address 0 is no memory of a card");
        }
        assert!(asked > 0);
        assert!(t.card_ask(0, 1, rows).is_err());
    }

    #[test]
    fn open_conformance_vector() {
        let p = Path::new(env!("CARGO_MANIFEST_DIR"))
            .join("..")
            .join("..")
            .join(".dmp")
            .join("conformance")
            .join("numeric.vcol");
        if !p.exists() {
            return;
        }
        let mut t = Table::open(&p).expect("open numeric.vcol");
        assert!(t.rows() > 0);
        assert!(t.ncols() > 0);
        assert_eq!(t.col_names().len(), t.ncols() as usize);
        t.verify().expect("verify numeric.vcol");
        assert_eq!(version(), "0.0.0");
        assert_ne!(capabilities() & W5_CAP_ZSTD, 0);
        assert_ne!(capabilities() & W5_CAP_ARROW_C, 0);
        let st = t.stats().expect("stats");
        assert_eq!(st.rows, t.rows());
        assert_eq!(st.ncols, t.ncols());
        let ci = t.col_info(0).expect("col_info(0)");
        assert!(!ci.name.is_empty());
        let all = t.filter(&[], true).expect("empty filter");
        assert_eq!(all.len() as u64, t.rows());
    }

    #[test]
    fn streams_roundtrip() {
        use std::io::{Read, Seek, SeekFrom};
        let p = std::env::temp_dir().join(format!("vcol_rs_stream_{}.vcol", std::process::id()));
        let o = WriterOptions { batch_rows: 100, ..Default::default() };
        let mut w = Writer::with_options(&p, &o).unwrap();
        let cols = |a: i64, n: i64| {
            let mut f = Column::new("f", Values::Floats((a..a + n).map(|i| i as f64 / 4.0).collect()));
            f.valid = Some((a..a + n).map(|i| i % 3 != 0).collect());
            let mut b = Column::new("b", Values::Bytes((a..a + n).map(|i| format!("n{i}").into_bytes()).collect()));
            b.files = true;
            vec![Column::new("id", Values::Ints((a..a + n).map(|i| i - 5).collect())), f, b]
        };
        for k in 0..25 {
            w.write(&cols(k * 10, 10)).unwrap();
        }
        let big: Vec<u8> = (0..700_000u32).map(|i| (i * 7 / 3) as u8).collect();
        let mut last = cols(250, 1);
        last[2].values = Values::Bytes(vec![Vec::new()]);
        w.write_from(None, &last, 2, &mut &big[..]).unwrap();
        assert!(!p.exists());
        assert_eq!(w.finish().unwrap(), 251);
        let mut t = Table::open(&p).unwrap();
        let q = ScanOptions { batch_rows: 40, filter: vec![Pred { col: 0, op: PredOp::Ge, val: b"95", val2: b"" }], ..Default::default() };
        let (mut seen, mut s) = (Vec::new(), t.scan(&q).unwrap());
        while let Some(b) = s.next_batch().unwrap() {
            let n = s.rows();
            let mut want = cols(n[0] as i64, n.len() as i64);
            want[2].files = false;
            if let (Values::Bytes(v), true) = (&mut want[2].values, n.contains(&250)) {
                *v.last_mut().unwrap() = big.clone();
            }
            // what lies under a null does not count
            if let (Values::Floats(x), Values::Floats(y), Some(ok)) = (&mut want[1].values, &b[1].values, &b[1].valid) {
                (0..x.len()).filter(|&r| !ok[r]).for_each(|r| x[r] = y[r]);
            }
            assert_eq!(b, want);
            seen.extend(n);
        }
        drop(s);
        assert_eq!(seen, (100..251).collect::<Vec<u64>>());
        let mut v = t.open_value(2, 250).unwrap().unwrap();
        let mut got = Vec::new();
        v.read_to_end(&mut got).unwrap();
        assert_eq!(got, big);
        assert_eq!(v.seek(SeekFrom::End(-2)).unwrap(), 699_998);
        got.clear();
        v.read_to_end(&mut got).unwrap();
        assert_eq!(got, &big[699_998..]);
        drop(v);
        drop(t);
        let mut w = Writer::with_options(&p, &WriterOptions { mode: WriteMode::Delete, ..Default::default() }).unwrap();
        w.write_rows(&[0, 1, 0], &[]).unwrap();
        assert_eq!(w.finish().unwrap(), 2);
        let mut w = Writer::new(&p).unwrap();
        w.write(&cols(0, 3)).unwrap();
        drop(w);
        assert_eq!(Table::open(&p).unwrap().rows(), 249);
        let _ = std::fs::remove_file(&p);
        let _ = std::fs::remove_file(format!("{}.lock", p.display()));
    }

    #[test]
    fn many_operations() {
        let p = std::env::temp_dir().join(format!("vcol_rs_many_{}.vcol", std::process::id()));
        let rows = |ids: &[i64], s: &[&str]| vec![Column::new("id", Values::Ints(ids.to_vec())), Column::new("s", Values::Bytes(s.iter().map(|x| x.as_bytes().to_vec()).collect()))];
        let mut w = Writer::new(&p).unwrap();
        for i in 0..20 {
            w.write(&rows(&[i], &[["s0", "s1", "s2", "s3"][i as usize % 4]])).unwrap();
        }
        w.finish().unwrap();
        let ops = [
            Op::Update(vec![3, 4], vec![rows(&[0, 0], &["x", "y"]).remove(1)]),
            Op::Append(rows(&[100], &["new"])),
            Op::Delete(vec![4, 0]),
            Op::Upsert("id".to_string(), rows(&[5], &["five"])),
        ];
        assert_eq!(apply(&p, &ops, &Change { versioned: true, ..Default::default() }).unwrap(), Some(1));
        assert!(apply(&p, &[Op::Delete(vec![0]), Op::Delete(vec![500])], &Change::default()).is_err());
        let mut t = Table::open(&p).unwrap();
        let got = t.read_ranges(&[], &[Range { start: 17, count: 2 }, Range { start: 0, count: 3 }]).unwrap();
        assert_eq!(got, rows(&[100, 5, 1, 2, 3], &["new", "five", "s1", "s2", "x"]));
        let keys = rows(&[0, 0, 0], &["x", "none", "s1"]).remove(1);
        assert_eq!(t.find_many(1, &keys).unwrap(), vec![vec![2], vec![], vec![0, 6, 10, 14]]);
        drop(t);
        let _ = std::fs::remove_file(&p);
        let _ = std::fs::remove_file(format!("{}.lock", p.display()));
    }
    #[test]
    fn file_system() {
        use crate::{fs::FileSystem, workers};
        let p = std::env::temp_dir().join(format!("vcol_rs_disk_{}.vcol", std::process::id()));
        let name = p.to_str().unwrap();
        FileSystem::make(name, "").unwrap();
        let f = FileSystem::open(name, "").unwrap();
        f.folder("/notes", "").unwrap();
        f.keep_versions(5).unwrap();
        f.put("/notes/a.txt", b"hello").unwrap();
        f.put("/notes/a.txt", b"hello again").unwrap();
        f.put("/notes/none", b"").unwrap();
        f.write_at("/notes/a.txt", 0, b"H").unwrap();
        assert_eq!(f.read("/notes/a.txt").unwrap(), b"Hello again");
        assert_eq!(f.read_at("/notes/a.txt", 6, 3).unwrap(), b"aga");
        assert_eq!(f.read("/notes/none").unwrap(), b"");
        f.rename("/notes/none", "/notes/empty", false).unwrap();
        assert!(f.list("/notes", r#""most":10"#).unwrap().contains(r#""name":"empty""#) && f.stat("/notes/a.txt").unwrap().contains(r#""size":11"#));
        assert!(f.versions("/notes/a.txt").unwrap().contains(r#""no":"#));
        assert!(f.git(r#"{"do":"state"}"#).unwrap().contains("Git"));
        assert!(f.code(r#"{"do":"tools"}"#).unwrap().contains("clang++") && f.code(r#"{"do":"build","folder":"/notes"}"#).is_err());
        assert!(f.git(r#"{"do":"log","folder":"/notes"}"#).is_err());
        f.close().unwrap();
        let v = workers::view(&format!(r#"{{"do":"open","path":{name:?},"place":"notes/a.txt","kind":"text"}}"#)).unwrap();
        let n: String = v.chars().skip_while(|c| !c.is_ascii_digit()).take_while(char::is_ascii_digit).collect();
        workers::view(&format!(r#"{{"do":"close","view":{n}}}"#)).unwrap();
        assert!(workers::search(r#"{"do":"find","pattern":"b+","on":"a\nabbbc\n"}"#).unwrap().contains("\"line\":2"));
        assert!(workers::folder(r#"{"do":"name","values":{"day":"2026-12-30"}}"#).unwrap().contains("day=2026-12-30") && workers::users(r#"{"do":"place"}"#).unwrap().contains("exists"));
        assert!(workers::far(r#"{"do":"close","far":99}"#).unwrap_err().to_string().contains("no far"));
        assert!(workers::office(r#"{"do":"state"}"#).unwrap().contains("LibreOffice") && workers::ffmpeg(r#"{"do":"state"}"#).unwrap().contains("FFmpeg"));
        let _ = std::fs::remove_file(&p);
        let _ = std::fs::remove_file(format!("{}.lock", p.display()));
    }
}
