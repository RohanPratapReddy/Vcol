//! What a person brings in: through a window of the system, a drop, or the command line. The page never names a path itself.
use crate::service::Service;
use serde::Serialize;
use std::fs;
use std::io::{Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};
use std::sync::Mutex;

#[derive(Serialize, Clone)]
pub struct Chosen {
    folder: u32,
    path: String,
    programs: bool,
}
#[derive(Serialize, Clone)]
pub struct Loose {
    no: usize,
    path: String,
    size: u64,
}
#[derive(Serialize, Clone, Default)]
pub struct Brought {
    folders: Vec<String>,
    files: Vec<Chosen>,
    loose: Vec<Loose>,
    folder: Option<u32>,
    problem: Option<String>,
}

/// Files that are not of Vcol and were dropped: the page may read these, by their numbers, for an import.
#[derive(Default)]
pub struct Dropped(Mutex<Vec<PathBuf>>);

const MOST: usize = 5000; // files of a folder that is dropped
const DEEP: usize = 8;
const PIECE: u64 = 16 << 20;

fn ends(name: &str, with: &str) -> bool {
    name.len() > with.len() && name.is_char_boundary(name.len() - with.len()) && name[name.len() - with.len()..].eq_ignore_ascii_case(with)
}

impl Dropped {
    fn add(&self, path: PathBuf) -> usize {
        let mut all = self.0.lock().unwrap_or_else(|e| e.into_inner());
        all.push(path);
        all.len() - 1
    }

    pub fn piece(&self, no: usize, from: u64, to: u64) -> Result<Vec<u8>, String> {
        let path = self.0.lock().unwrap_or_else(|e| e.into_inner()).get(no).cloned().ok_or("no such file")?;
        if to < from || to - from > PIECE {
            return Err("too much at once".into());
        }
        let mut b = Vec::with_capacity((to - from) as usize);
        let mut f = fs::File::open(path).map_err(|e| e.to_string())?;
        f.seek(SeekFrom::Start(from)).and_then(|_| f.take(to - from).read_to_end(&mut b)).map_err(|e| e.to_string())?;
        Ok(b)
    }

    fn below(&self, dir: &Path, name: &str, deep: usize, out: &mut Vec<Loose>) {
        let Ok(list) = fs::read_dir(dir) else { return };
        for e in list.flatten() {
            let (Ok(kind), Ok(n)) = (e.file_type(), e.file_name().into_string()) else { continue };
            if out.len() >= MOST {
                return;
            }
            let path = format!("{name}/{n}");
            // links are not followed: only what is in the folder was dropped
            if kind.is_dir() && deep < DEEP {
                self.below(&e.path(), &path, deep + 1, out);
            } else if kind.is_file() {
                let size = e.metadata().map_or(0, |m| m.len());
                out.push(Loose { no: self.add(e.path()), path, size });
            }
        }
    }
}

/// `drop`: folders are for an import then, and other files too.
pub fn bring(service: &Service, dropped: &Dropped, paths: impl IntoIterator<Item = PathBuf>, drop: bool) -> Brought {
    let mut b = Brought::default();
    for path in paths {
        let Some(name) = path.file_name().map(|n| n.to_string_lossy().into_owned()) else {
            // "." or "..": a folder all the same
            match service.folder(&path) {
                Ok(no) => b.folder = Some(no),
                Err(e) => b.problem = Some(e),
            }
            continue;
        };
        let programs = ends(&name, ".qvcol");
        if path.is_dir() {
            if drop {
                dropped.below(&path, &name, 0, &mut b.loose);
            } else {
                match service.folder(&path) {
                    Ok(no) => b.folder = Some(no),
                    Err(e) => b.problem = Some(e),
                }
            }
        } else if programs || ends(&name, ".vcol") || ends(&name, ".vcolx") {
            match service.folder(&path) {
                // of programs the file beside them, which they belong to
                Ok(folder) => b.files.push(Chosen { folder, path: if programs { format!("{}.vcol", &name[..name.len() - 6]) } else { name }, programs }),
                Err(e) => b.problem = Some(e),
            }
        } else if drop {
            let size = fs::metadata(&path).map_or(0, |m| m.len());
            b.loose.push(Loose { no: dropped.add(path), path: name, size });
        } else {
            b.problem = Some(format!("{name} is no .vcol or .qvcol file."));
        }
    }
    b.folders = service.folders();
    b
}
