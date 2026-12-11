//! Ports `launcher/Logic/Guard/SaveLock.cs`: (Triforce) the save's lock between the game and the launcher (old Guard.cs
//! SaveLock). The game holds <user>\save.lock open without sharing from its first save mount to its end (host/save_tx.h
//! save_tx_lock); NX2navi holds <profile>\instance.lock the same way. Taken by the launcher across the whole copy, the lock says
//! for certain whether the game runs, and a game started meanwhile waits for it before it mounts its save.
//!
//! Linux: the lock is an advisory flock there (as .NET takes FileShare.None), and the game takes none (research/02 section
//! 11: "No Linux guard exists today"), so on Linux only the process check (Saves running_game) guards a copy.

use std::fs::File;
use std::path::{Path, PathBuf};

use anyhow::{bail, Result};

use crate::paths;

/// What a copy says when the game holds its save.
pub const RUNNING: &str = "The game is running: quit it first. It keeps its save open while it runs, and would write over the copy.";

/// The lock of a save folder <user>\save\<uid> (or a commit waiting in <user>\save-tx\<uid>\ready-<n>): <user>\save.lock, or
/// instance.lock in NX2navi's profile folder; None for another kind of save folder (an emulator's).
pub fn path_of(save: &Path) -> Option<PathBuf> {
    let dir = PathBuf::from(paths::trimmed(&paths::full_path(save).ok()?));
    let mut parent = paths::parent(&dir);
    if let Some(p) = &parent {
        if let Some(tx) = paths::parent(p) {
            if paths::eq_ignore_case(&paths::file_name(&tx), "save-tx") {
                parent = Some(paths::parent(&tx).unwrap_or(tx).join("save"));
            }
        }
    }
    let parent = parent?;
    if !paths::eq_ignore_case(&paths::file_name(&parent), "save") {
        return None;
    }
    let user = paths::parent(&parent)?;
    if user.as_os_str().is_empty() {
        return None;
    }
    let name = if paths::eq_ignore_case(&paths::file_name(&user), "profile") { "instance.lock" } else { "save.lock" };
    Some(user.join(name))
}

/// The lock of a save folder, held until the file is dropped (an open handle that shares nothing). Ok(None) when the folder
/// has none or it cannot be made there (nothing is locked: the copy goes on as before). Err(RUNNING) when a game holds it.
pub fn take(save: &Path) -> Result<Option<File>> {
    let Some(path) = path_of(save) else { return Ok(None) };
    if let Some(dir) = path.parent() {
        if std::fs::create_dir_all(dir).is_err() {
            return Ok(None);
        }
    }
    let mut o = std::fs::OpenOptions::new();
    o.read(true).write(true).create(true).truncate(false);
    #[cfg(windows)]
    {
        use std::os::windows::fs::OpenOptionsExt;
        o.share_mode(0);
    }
    match o.open(&path) {
        Ok(f) => {
            #[cfg(unix)]
            {
                use std::os::unix::io::AsRawFd;
                if unsafe { libc::flock(f.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) } != 0 {
                    let e = std::io::Error::last_os_error();
                    if e.raw_os_error() == Some(libc::EWOULDBLOCK) {
                        bail!(RUNNING);
                    }
                    return Ok(None);
                }
            }
            Ok(Some(f))
        }
        // (ERROR_SHARING_VIOLATION, ERROR_LOCK_VIOLATION)
        Err(e) if cfg!(windows) && matches!(e.raw_os_error(), Some(32) | Some(33)) => bail!(RUNNING),
        Err(_) => Ok(None),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn lock_paths() {
        let root = std::env::temp_dir().join("tf-savelock");
        let user = root.join("game").join("user");
        assert_eq!(path_of(&user.join("save").join("0123")), Some(user.join("save.lock")));
        assert_eq!(path_of(&user.join("save-tx").join("0123").join("ready-1")), Some(user.join("save.lock")));
        let profile = root.join("nx").join("profile");
        assert_eq!(path_of(&profile.join("save").join("0123")), Some(profile.join("instance.lock")));
        assert_eq!(path_of(&root.join("emu").join("saves").join("x")), None);
    }

    #[cfg(windows)]
    #[test]
    fn held_lock_is_running() {
        let root = std::env::temp_dir().join(format!("tf-savelock-{}", std::process::id()));
        let save = root.join("user").join("save").join("0001");
        std::fs::create_dir_all(&save).unwrap();
        let first = take(&save).unwrap();
        assert!(first.is_some());
        let second = take(&save);
        assert_eq!(second.unwrap_err().to_string(), RUNNING);
        drop(first);
        assert!(take(&save).unwrap().is_some());
        let _ = std::fs::remove_dir_all(&root);
    }
}
