//! A romfs folder mirrored into the game folder by hard links, as `nx2/make_game.py link_or_copy` mirrors it, its links made
//! side by side: 186,587 files, where each link is a call that waits on the file system.
//!
//! One walk of the source (top-down; a folder that cannot be listed passed over, as os.walk passes it; a link to a folder
//! not walked into); the folders made first, in that order; then the files, each a hard link, or where the disk cannot link
//! (another drive, FAT, a file at its most links) a copy written beside it under a temporary name and renamed into place
//! once whole. A target already there is kept: a retry picks up where the last try stopped.

use std::fs;
use std::io;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU64, AtomicUsize, Ordering};
use std::sync::Mutex;
use std::time::Duration;

use crate::fsx;
use crate::Exit;

struct Task {
    from: PathBuf,
    to: PathBuf,
}

/// The source's folders top-down (as os.walk yields them) and its files under each, with where each goes.
fn plan(src: &Path, dst: &Path) -> (Vec<PathBuf>, Vec<Task>) {
    let mut folders = Vec::new();
    let mut tasks = Vec::new();
    let mut pending = vec![(src.to_path_buf(), dst.to_path_buf())];
    while let Some((from, to)) = pending.pop() {
        let entries = match fs::read_dir(&from) {
            Ok(e) => e,
            Err(_) => continue, // (os.walk's default: a folder it cannot list is passed over)
        };
        let mut subs = Vec::new();
        let mut files = Vec::new();
        for entry in entries.flatten() {
            let name = entry.file_name();
            let kind = match entry.file_type() {
                Ok(k) => k,
                Err(_) => continue,
            };
            let link = kind.is_symlink() || entry.metadata().map(|m| fsx::is_link(&m)).unwrap_or(false);
            let is_dir = if kind.is_symlink() { fs::metadata(entry.path()).map(|m| m.is_dir()).unwrap_or(false) } else { kind.is_dir() };
            if is_dir {
                if !link {
                    subs.push((from.join(&name), to.join(&name)));
                }
            } else {
                files.push(Task { from: from.join(&name), to: to.join(&name) });
            }
        }
        folders.push(to);
        tasks.extend(files);
        // (top-down, in listing order: the first sub-folder walked next)
        pending.extend(subs.into_iter().rev());
    }
    (folders, tasks)
}

/// make_game's staged copy, for a disk that cannot link: written whole under a temporary name in the folder, then renamed.
fn staged_copy(from: &Path, to: &Path) -> io::Result<()> {
    let folder = to.parent().unwrap_or(Path::new("."));
    let mut n = 0u32;
    let staged = loop {
        let name = format!(".romfs-{:08x}{:04x}", std::process::id(), n);
        let p = folder.join(name);
        match fs::OpenOptions::new().write(true).create_new(true).open(&p) {
            Ok(_) => break p,
            Err(e) if e.kind() == io::ErrorKind::AlreadyExists && n < 10000 => n += 1,
            Err(e) => return Err(e),
        }
    };
    let result = fs::copy(from, &staged).and_then(|_| fs::rename(&staged, to));
    if result.is_err() {
        if let Ok(m) = fs::metadata(&staged) {
            let mut p = m.permissions();
            #[allow(clippy::permissions_set_readonly_false)]
            p.set_readonly(false);
            let _ = fs::set_permissions(&staged, p);
        }
        let _ = fs::remove_file(&staged);
    }
    result
}

/// `src`'s files under `dst` by hard links, on `jobs` threads: how many files. progress: "progress <done fraction>" lines,
/// for make_game to pass on as its own.
pub fn mirror(src: &Path, dst: &Path, jobs: usize, progress: bool) -> Result<u64, Exit> {
    let (src, dst) = (fsx::long_path(src), fsx::long_path(dst));
    let (folders, tasks) = plan(&src, &dst);
    for f in &folders {
        fs::create_dir_all(f).map_err(|e| Exit(fsx::os_error_line(&e, &fsx::shown(f))))?;
    }
    let total = tasks.len();
    let next = AtomicUsize::new(0);
    let done = AtomicU64::new(0);
    let stop = AtomicBool::new(false);
    let running = AtomicBool::new(true);
    let failed: Mutex<Option<(usize, String)>> = Mutex::new(None);
    let jobs = jobs.clamp(1, 64).min(total.max(1));
    std::thread::scope(|s| {
        if progress {
            s.spawn(|| {
                let mut said = u64::MAX;
                println!("progress {:.3}", 0.0);
                while running.load(Ordering::Relaxed) {
                    std::thread::sleep(Duration::from_millis(250));
                    let d = done.load(Ordering::Relaxed);
                    if d != said && running.load(Ordering::Relaxed) {
                        println!("progress {:.3}", d as f64 / total.max(1) as f64);
                        said = d;
                    }
                }
            });
        }
        let workers: Vec<_> = (0..jobs)
            .map(|_| {
                s.spawn(|| loop {
                    if stop.load(Ordering::Relaxed) {
                        break;
                    }
                    let i = next.fetch_add(1, Ordering::Relaxed);
                    if i >= total {
                        break;
                    }
                    let t = &tasks[i];
                    let result = match fs::hard_link(&t.from, &t.to) {
                        Ok(()) => Ok(()),
                        Err(e) if e.kind() == io::ErrorKind::AlreadyExists => Ok(()), // (a retry: what an earlier try put there stays)
                        Err(_) if fs::symlink_metadata(&t.to).is_ok() => Ok(()),
                        Err(_) => staged_copy(&t.from, &t.to).map_err(|e| fsx::os_error_line(&e, &fsx::shown(&t.to))),
                    };
                    match result {
                        Ok(()) => {
                            done.fetch_add(1, Ordering::Relaxed);
                        }
                        Err(said) => {
                            let mut f = failed.lock().unwrap();
                            if f.as_ref().is_none_or(|(at, _)| i < *at) {
                                *f = Some((i, said));
                            }
                            stop.store(true, Ordering::Relaxed);
                        }
                    }
                })
            })
            .collect();
        for w in workers {
            if w.join().is_err() {
                stop.store(true, Ordering::Relaxed);
                failed.lock().unwrap().get_or_insert((usize::MAX, "a thread of the mirror stopped".into()));
            }
        }
        running.store(false, Ordering::Relaxed);
    });
    if let Some((_, said)) = failed.into_inner().unwrap() {
        return Err(Exit(said));
    }
    if progress {
        println!("progress {:.3}", 1.0);
    }
    Ok(total as u64)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn scratch(name: &str) -> PathBuf {
        let p = std::env::temp_dir().join(format!("tf-native-{}-{}", name, std::process::id()));
        let _ = fs::remove_dir_all(&p);
        fs::create_dir_all(&p).unwrap();
        p
    }

    #[test]
    fn mirrors_a_tree_by_links_and_keeps_what_is_there() {
        let root = scratch("mirror");
        let src = root.join("src");
        for (rel, body) in [("a.txt", "A"), ("d/b.zs", "BB"), ("d/e/c.bin", "CCC"), ("empty/.keep", "")] {
            let p = src.join(rel);
            fs::create_dir_all(p.parent().unwrap()).unwrap();
            fs::write(&p, body).unwrap();
        }
        fs::create_dir_all(src.join("only-a-folder")).unwrap();
        let dst = root.join("dst");
        fs::create_dir_all(dst.join("d")).unwrap();
        fs::write(dst.join("d/b.zs"), "kept").unwrap(); // (a retry: what an earlier try put there stays)
        assert_eq!(mirror(&src, &dst, 4, false).unwrap(), 4);
        assert_eq!(fs::read_to_string(dst.join("a.txt")).unwrap(), "A");
        assert_eq!(fs::read_to_string(dst.join("d/e/c.bin")).unwrap(), "CCC");
        assert_eq!(fs::read_to_string(dst.join("d/b.zs")).unwrap(), "kept");
        assert!(dst.join("only-a-folder").is_dir());
        assert!(dst.join("empty/.keep").is_file());
        // a hard link: the same file
        fs::write(src.join("a.txt"), "changed").unwrap();
        assert_eq!(fs::read_to_string(dst.join("a.txt")).unwrap(), "changed");
        let _ = fs::remove_dir_all(&root);
    }
}
