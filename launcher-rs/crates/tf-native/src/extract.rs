//! A title's romfs written out of a `.nup` as `nx2/nup.py extract` writes it (HOOKSHOT_NUP_IN_PLACE, its default), but
//! its members side by side: the same files, the same checks in the same words, the same `zs_checked.json`.
//!
//! Folders first, one thread, in the package's order: each looked at once (there and no link, or made). Then the members,
//! taken in the package's order by as many threads as asked, each with its own reader of the package: a member that is
//! there whole is kept, one of another size unlinked (never truncated: another hard link to it keeps its data), the rest
//! created afresh (never over a file: O_EXCL) and deleted again if their write fails. The first failure in the package's
//! order is the one said, as nup.py, which stops at it, says it; members after it may have been written meanwhile (the
//! build removes a failed unpack's folder whole, make_game.clean_incomplete_unpack).

use std::collections::HashSet;
use std::fs::{self, OpenOptions};
use std::io::{self, Read};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU64, AtomicUsize, Ordering};
use std::sync::Mutex;
use std::time::{Duration, Instant};

use crate::fsx;
use crate::nup::{Copier, Fail, Nup, Rec, Src, Title};
use crate::zframe::zstd_start;
use crate::Exit;

const WINDOWS_DEVICES: [&str; 6] = ["CON", "CONIN$", "CONOUT$", "PRN", "AUX", "NUL"];

fn windows_device(stem: &str) -> bool {
    if WINDOWS_DEVICES.contains(&stem) {
        return true;
    }
    for p in ["COM", "LPT"] {
        if let Some(rest) = stem.strip_prefix(p) {
            let mut cs = rest.chars();
            if let (Some(c), None) = (cs.next(), cs.next()) {
                if ('1'..='9').contains(&c) || "¹²³".contains(c) {
                    return true;
                }
            }
        }
    }
    false
}

/// nup.py package_parts: a package path's parts ("/" between them), or the build stops: no empty part, no "." or "..", no
/// backslash, drive or stream, nothing Windows would rename or open as a device.
pub fn package_parts(rel: &str) -> Result<Vec<&str>, Exit> {
    let parts: Vec<&str> = rel.split('/').collect();
    let bad = rel.is_empty()
        || rel.contains('\\')
        || parts.iter().any(|p| {
            p.is_empty()
                || *p == "."
                || *p == ".."
                || p.ends_with(' ')
                || p.ends_with('.')
                || p.chars().any(|c| "<>:\"|?*".contains(c) || (c as u32) < 32)
                || windows_device(&p.split('.').next().unwrap_or("").trim_end_matches(' ').to_uppercase())
        });
    if bad {
        return Err(Exit(format!("unsafe path in the package: {}", fsx::py_repr(rel))));
    }
    Ok(parts)
}

/// nup.py Destination: where one extraction writes, the output folder resolved once and each folder under it looked at once.
pub struct Destination {
    pub root: PathBuf,
    checked: HashSet<PathBuf>,
    made: HashSet<PathBuf>,
}

impl Destination {
    pub fn new(out: &Path) -> Destination {
        Destination { root: fsx::long_path(&fsx::realpath_lenient(out)), checked: HashSet::new(), made: HashSet::new() }
    }

    /// `path` (the root, or a folder under it) is a real folder from here on: its parent first, then itself.
    fn folder(&mut self, path: &Path, base: &Path) -> Result<(), Exit> {
        if self.checked.contains(path) {
            return Ok(());
        }
        if path != self.root {
            if !path.starts_with(base) {
                return Err(Exit(format!("path leaves the extraction folder: {}", fsx::py_repr(&fsx::shown(path)))));
            }
            let parent = path.parent().map(Path::to_path_buf).unwrap_or_default();
            self.folder(&parent, base)?;
        }
        let mut info = fsx::lstat(path)?;
        if info.is_none() {
            let made = if path == self.root { fs::create_dir_all(path) } else { fs::create_dir(path) };
            match made {
                Ok(()) => {
                    self.made.insert(path.to_path_buf());
                }
                // (made meanwhile by another unpack of the same package: looked at like any other)
                Err(e) if e.kind() == io::ErrorKind::AlreadyExists => info = fsx::lstat(path)?,
                Err(e) => return Err(e.into()),
            }
        }
        if let Some(info) = info {
            if fsx::is_link(&info) {
                return Err(Exit(format!("extraction path is a link or reparse point: {}", fsx::shown(path))));
            }
            if !info.is_dir() {
                return Err(Exit(format!("extraction path is not a folder: {}", fsx::shown(path))));
            }
        }
        self.checked.insert(path.to_path_buf());
        Ok(())
    }

    /// Where the package's `rel` of `part` goes, its folder there: (the path, whether this run made that folder).
    pub fn member(&mut self, part: &str, rel: &str) -> Result<(PathBuf, bool), Exit> {
        let parts = package_parts(rel)?;
        let base = self.root.join(part);
        let mut folder = base.clone();
        for p in &parts[..parts.len() - 1] {
            folder.push(p);
        }
        if !self.checked.contains(&folder) {
            self.folder(&folder, &base)?;
        }
        let fresh = self.made.contains(&folder);
        Ok((folder.join(parts[parts.len() - 1]), fresh))
    }
}

/// The romfs .zs files there are, and those of them that do not start as zstd data (paths under romfs, "/" between the parts):
/// what nup.py writes to zs_checked.json.
#[derive(Default, Debug, PartialEq)]
pub struct ZsSeen {
    pub files: u64,
    pub damaged: Vec<String>,
}

pub struct Done {
    pub files: u64,
    pub bytes: u64,
    pub zs: ZsSeen,
}

/// What became of one member.
#[derive(Clone, Copy, Default)]
struct Outcome {
    written: bool,
    /// a .zs member looked at (written, or there already)
    looked: bool,
    damaged: bool,
}

/// A full drive said with the member being written and what its drive reports (nup.py out_of_space), as Python's
/// OSError says it.
fn out_of_space(error: &io::Error, dst: &Path, part: &str, rel: &str, size: u64) -> Option<String> {
    if !fsx::is_disk_full(error) {
        return None;
    }
    let folder = dst.parent().unwrap_or(dst);
    let free = match fsx::free_bytes(folder) {
        Some(b) => format!("{:.1} GB free there", b as f64 / 1e9),
        None => "free space unknown".to_string(),
    };
    let kind = fsx::file_system(folder).map(|k| format!(", {}", k)).unwrap_or_default();
    Some(format!("OSError: [Errno 28] No space left on device writing {}/{} ({} bytes): {}{}", part, rel, size, free, kind))
}

/// An error of the file system as Python would have stopped on it: its last traceback line.
pub fn os_error(e: &io::Error, path: &Path) -> String {
    fsx::os_error_line(e, &fsx::shown(path))
}

struct Member<'a> {
    rel: &'a str,
    rec: Rec,
    dst: PathBuf,
    fresh: bool,
    looked: bool,
}

/// The first four bytes written, kept (nup.py HeadSink).
struct Head {
    bytes: [u8; 4],
    n: usize,
}

impl Head {
    fn take(&mut self, data: &[u8]) {
        let k = (4 - self.n).min(data.len());
        self.bytes[self.n..self.n + k].copy_from_slice(&data[..k]);
        self.n += k;
    }
}

fn one(c: &mut Copier, m: &Member, part: &str, written: &AtomicU64) -> Result<Outcome, String> {
    let mut out = Outcome { looked: m.looked, ..Default::default() };
    if let Some(info) = fsx::lstat(&m.dst).map_err(|e| os_error(&e, &m.dst))? {
        if fsx::is_link(&info) {
            return Err(format!("extraction path is a link or reparse point: {}", fsx::shown(&m.dst)));
        }
        if info.is_file() && info.len() == m.rec.size {
            if m.looked {
                let mut head = [0u8; 4];
                let mut f = fs::File::open(&m.dst).map_err(|e| os_error(&e, &m.dst))?;
                let mut n = 0;
                while n < 4 {
                    match f.read(&mut head[n..]) {
                        Ok(0) => break,
                        Ok(k) => n += k,
                        Err(e) if e.kind() == io::ErrorKind::Interrupted => {}
                        Err(e) => return Err(os_error(&e, &m.dst)),
                    }
                }
                out.damaged = !zstd_start(&head[..n]);
            }
            return Ok(out); // (re-runs pick up where they stopped)
        }
        fs::remove_file(&m.dst).map_err(|e| os_error(&e, &m.dst))?;
    }
    if !m.fresh {
        // (a <member>.part an interrupted older run left: a folder this run made has none)
        let mut part_file = m.dst.clone().into_os_string();
        part_file.push(".part");
        match fs::remove_file(&part_file) {
            Ok(()) => {}
            Err(e) if e.kind() == io::ErrorKind::NotFound => {}
            Err(e) => return Err(os_error(&e, Path::new(&part_file))),
        }
    }
    let mut g = OpenOptions::new().write(true).create_new(true).open(&m.dst).map_err(|e| os_error(&e, &m.dst))?;
    let mut head = Head { bytes: [0; 4], n: 0 };
    let copied = c.copy_to(&m.rec, m.rel, &mut g, &mut |data| {
        if m.looked && head.n < 4 {
            head.take(data);
        }
        written.fetch_add(data.len() as u64, Ordering::Relaxed);
    });
    drop(g);
    if let Err(fail) = copied {
        let said = match &fail {
            Fail::Exit(e) => e.0.clone(),
            Fail::Write(e) => out_of_space(e, &m.dst, part, m.rel, m.rec.size).unwrap_or_else(|| os_error(e, &m.dst)),
        };
        let _ = fs::remove_file(&m.dst); // (its space freed, the error kept)
        return Err(said);
    }
    out.written = true;
    out.damaged = m.looked && !zstd_start(&head.bytes[..head.n]);
    Ok(out)
}

/// The title's `part` (romfs) written under `out`/`part` by `jobs` threads. zs: whether the .zs files are looked at
/// (romfs). progress: nup.py's "  %.1f MiB written (%d files completed)" every 2 s.
pub fn extract(nup: &Nup, nup_path: &Path, t: &Title, out: &Path, part: &str, jobs: usize, progress: bool)
               -> Result<Done, Exit> {
    let dir = match part {
        "romfs" => t.romfs,
        "exefs" => t.exefs,
        _ => return Err(Exit(format!("no part {} in a title", part))),
    };
    let listed = nup.walk(dir)?;
    let mut where_ = Destination::new(out);
    let mut members = Vec::with_capacity(listed.len());
    for (rel, rec) in &listed {
        let (dst, fresh) = where_.member(part, rel)?;
        let looked = part == "romfs" && rel.ends_with(".zs");
        members.push(Member { rel, rec: *rec, dst, fresh, looked });
    }
    let outcomes: Vec<Mutex<Outcome>> = (0..members.len()).map(|_| Mutex::new(Outcome::default())).collect();
    let next = AtomicUsize::new(0);
    let stop = AtomicBool::new(false);
    let failed: Mutex<Option<(usize, String)>> = Mutex::new(None);
    let written = AtomicU64::new(0);
    let completed = AtomicU64::new(0);
    let running = AtomicBool::new(true);
    let jobs = jobs.clamp(1, 64).min(members.len().max(1));
    std::thread::scope(|s| -> Result<(), Exit> {
        if progress {
            s.spawn(|| {
                let mut said = 0u64;
                let mut due = Instant::now() + Duration::from_secs(2);
                while running.load(Ordering::Relaxed) {
                    std::thread::sleep(Duration::from_millis(50));
                    let now = Instant::now();
                    let w = written.load(Ordering::Relaxed);
                    if now >= due && w != said {
                        println!("  {:.1} MiB written ({} files completed)", w as f64 / (1u64 << 20) as f64,
                                 completed.load(Ordering::Relaxed));
                        said = w;
                        due = now + Duration::from_secs(2);
                    }
                }
            });
        }
        let mut workers = Vec::new();
        for _ in 0..jobs {
            let src = Src::open(nup_path, &nup.given).map_err(|e| Exit(format!("{}: {}", nup.given, e)))?;
            let mut c = Copier::new(src)?;
            let (members, outcomes, next, stop, failed, written, completed) =
                (&members, &outcomes, &next, &stop, &failed, &written, &completed);
            workers.push(s.spawn(move || {
                loop {
                    if stop.load(Ordering::Relaxed) {
                        break;
                    }
                    let i = next.fetch_add(1, Ordering::Relaxed);
                    if i >= members.len() {
                        break;
                    }
                    match one(&mut c, &members[i], part, written) {
                        Ok(o) => {
                            if o.written {
                                completed.fetch_add(1, Ordering::Relaxed);
                            }
                            *outcomes[i].lock().unwrap() = o;
                        }
                        Err(said) => {
                            let mut f = failed.lock().unwrap();
                            if f.as_ref().is_none_or(|(at, _)| i < *at) {
                                *f = Some((i, said));
                            }
                            stop.store(true, Ordering::Relaxed);
                        }
                    }
                }
            }));
        }
        for w in workers {
            if w.join().is_err() {
                stop.store(true, Ordering::Relaxed);
                failed.lock().unwrap().get_or_insert((usize::MAX, "a thread of the unpack stopped".into()));
            }
        }
        running.store(false, Ordering::Relaxed);
        Ok(())
    })?;
    if let Some((_, said)) = failed.into_inner().unwrap() {
        return Err(Exit(said));
    }
    let mut done = Done { files: 0, bytes: 0, zs: ZsSeen::default() };
    for (m, o) in members.iter().zip(outcomes) {
        let o = o.into_inner().unwrap();
        if o.written {
            done.files += 1;
            done.bytes += m.rec.size;
        }
        if o.looked {
            done.zs.files += 1;
            if o.damaged {
                done.zs.damaged.push(m.rel.to_string());
            }
        }
    }
    Ok(done)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn unsafe_paths_stop_the_unpack() {
        for bad in ["", "a//b", "./a", "a/..", "a\\b", "a/b.", "a/b ", "c:x", "a/con", "a/CON.txt", "lpt1", "com\u{b9}.x",
                    "a/nul .zs", "x\u{1}y"] {
            assert!(package_parts(bad).is_err(), "{:?}", bad);
        }
        for good in ["a/b.zs", "Tex/X_Nrm.bntx.zs", "console/com10", "a/.hidden", "lpt0"] {
            assert!(package_parts(good).is_ok(), "{:?}", good);
        }
        assert_eq!(package_parts("a/b/c").unwrap(), vec!["a", "b", "c"]);
        match package_parts("a/../b") {
            Err(e) => assert_eq!(e.0, "unsafe path in the package: 'a/../b'"),
            Ok(_) => panic!(),
        }
    }
}
