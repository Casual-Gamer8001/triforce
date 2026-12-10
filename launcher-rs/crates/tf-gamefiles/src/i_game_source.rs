//! Ports `launcher/Core/GameFiles/IGameSource.cs`.
//!
//! The player's own game files, wherever they are: a .nup dump ([`NupSource`]) or a folder holding romfs/ and exefs/
//! ([`FolderSource`]). Everything the launcher shows from the game (title art, music, sounds) is read through this, at run
//! time, from the player's copy. Nothing read here is ever written into the repository or a release.

use std::path::{Component, Path, PathBuf};

use crate::folder_source::FolderSource;
use crate::nup_source::NupSource;

/// A read-only view of a game's romfs. Paths are romfs paths with "/" between the parts and no leading slash, for example
/// "UI/Layout2Archive/Title.Product.100.Nin_Ounce_NVN2.bntx.zs". All members are safe to call from several threads.
/// (C# `IDisposable`: dropping the source closes it.)
pub trait IGameSource: Send + Sync {
    /// Whether the romfs has this file (an error for a package whose index is damaged).
    fn exists(&self, romfs_path: &str) -> anyhow::Result<bool>;

    /// The file's bytes, as the game sees them (a .zs file stays zstd: see [`crate::zs::Zs`]). A `FileNotFound` error
    /// when there is no such file.
    fn read(&self, romfs_path: &str) -> anyhow::Result<Vec<u8>>;

    /// What a romfs folder holds, one level deep, as romfs paths: files as they are, folders with a trailing "/". ""
    /// lists the romfs root. Empty for a folder that does not exist.
    fn list(&self, dir: &str) -> anyhow::Result<Vec<String>>;

    /// A short description for logs: what kind of source, and where.
    fn describe(&self) -> String;

    /// A cheap identity of one file (size and time, or where it sits in the package): it changes when the file can have
    /// changed. Used to key caches. None when there is no such file.
    fn stamp(&self, romfs_path: &str) -> anyhow::Result<Option<String>>;
}

/// Opening a source from whatever the player dropped or chose (C# static class `GameSource`).
pub mod game_source {
    use super::*;

    /// A .nup file, a game folder (holding romfs/) or a romfs folder itself.
    pub fn open(path: &Path) -> anyhow::Result<Box<dyn IGameSource>> {
        if path.is_file() {
            return Ok(Box::new(NupSource::new(path)?));
        }
        if path.is_dir() {
            return Ok(Box::new(FolderSource::new(path)?));
        }
        Err(crate::error::err(crate::error::ErrorKind::FileNotFound, format!("No game file or folder at {}", path.display())))
    }

    /// A romfs path made uniform: "/" between the parts, no leading or trailing "/".
    pub(crate) fn clean(romfs_path: &str) -> String {
        romfs_path.replace('\\', "/").trim_matches('/').to_string()
    }
}

/// `Path.GetFullPath`: the path made absolute against the current folder, "." and ".." taken out.
pub(crate) fn full_path(path: &Path) -> std::io::Result<PathBuf> {
    let abs = std::path::absolute(path)?;
    if cfg!(windows) {
        // (GetFullPathNameW, which std::path::absolute calls on Windows, already resolves "." and "..")
        return Ok(abs);
    }
    let mut out = PathBuf::new();
    for c in abs.components() {
        match c {
            Component::ParentDir => {
                out.pop();
            }
            Component::CurDir => {}
            other => out.push(other.as_os_str()),
        }
    }
    Ok(out)
}

/// `DateTime.Ticks` of a file time (100 ns since 0001-01-01, UTC), as `FileInfo.LastWriteTimeUtc.Ticks` gives it.
pub(crate) fn ticks(t: std::time::SystemTime) -> i64 {
    const UNIX_EPOCH_TICKS: i64 = 621_355_968_000_000_000;
    match t.duration_since(std::time::UNIX_EPOCH) {
        Ok(d) => UNIX_EPOCH_TICKS + (d.as_secs() as i64) * 10_000_000 + (d.subsec_nanos() / 100) as i64,
        Err(e) => {
            let d = e.duration();
            // (before 1970: ticks counted back, rounded toward the earlier tick as .NET's do)
            let hundreds = d.as_secs() as i64 * 10_000_000 + d.subsec_nanos().div_ceil(100) as i64;
            UNIX_EPOCH_TICKS - hundreds
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn clean_paths() {
        assert_eq!(game_source::clean("/UI\\Layout/x.zs/"), "UI/Layout/x.zs");
        assert_eq!(game_source::clean(""), "");
    }

    #[test]
    fn ticks_of_the_epoch() {
        assert_eq!(ticks(std::time::UNIX_EPOCH), 621_355_968_000_000_000);
        assert_eq!(ticks(std::time::UNIX_EPOCH + std::time::Duration::from_nanos(1_234_567_899)), 621_355_968_012_345_678);
    }
}
