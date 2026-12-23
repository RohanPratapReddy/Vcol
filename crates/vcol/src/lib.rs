use std::ffi::{CStr, CString};
use std::fmt;
use std::os::raw::{c_char, c_int, c_void};
use std::path::Path;
use std::ptr;
use std::slice;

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

    pub fn rows(&self) -> u64 {
        unsafe { vcol_sys::w5set_rows(self.ptr) }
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

    pub fn find_col(&self, name: &str) -> Option<u32> {
        let idx = unsafe {
            vcol_sys::w5set_find_name(self.ptr, name.as_ptr(), name.len() as u32)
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

pub fn delete_rows(path: impl AsRef<Path>, row_ids: &[u64]) -> Result<()> {
    let cp = c_path(path)?;
    let mut err = [0 as c_char; 256];
    let rc = unsafe {
        vcol_sys::w5_delete_rows(
            cp.as_ptr(),
            row_ids.as_ptr(),
            row_ids.len() as u64,
            ptr::null(),
            err.as_mut_ptr(),
            err.len(),
        )
    };
    if rc != 0 {
        Err(err_from_buf(&err))
    } else {
        Ok(())
    }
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

#[cfg(test)]
mod tests {
    use super::*;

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
}
