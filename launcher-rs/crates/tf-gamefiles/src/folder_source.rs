//! Ports `launcher/Core/GameFiles/FolderSource.cs`.
//!
//! A game the player keeps unpacked: the folder that holds romfs/ (and exefs/), or the romfs folder itself.

use std::fs::DirEntry;
use std::path::{Path, PathBuf};

use crate::error::{err, ErrorKind};
use crate::i_game_source::{full_path, game_source, ticks, IGameSource};

/// Reads romfs files straight from a folder. Never writes to it.
#[derive(Debug)]
pub struct FolderSource {
    romfs: PathBuf,
}

impl FolderSource {
    /// `path`: the game folder holding romfs/, or the romfs folder itself (it is taken as one when it has the folders
    /// every romfs of this game has: Pack and Sound). A `DirectoryNotFound` error for neither.
    pub fn new(path: &Path) -> anyhow::Result<FolderSource> {
        let full = full_path(path)?;
        let romfs = if full.join("romfs").is_dir() {
            full.join("romfs")
        } else if full.join("Pack").is_dir() || full.join("Sound").is_dir() {
            full
        } else {
            return Err(err(
                ErrorKind::DirectoryNotFound,
                format!("No romfs folder in {} (choose the game folder that holds romfs and exefs)", full.display()),
            ));
        };
        Ok(FolderSource { romfs })
    }

    /// The romfs folder in use.
    pub fn romfs(&self) -> &Path {
        &self.romfs
    }

    fn full(&self, romfs_path: &str) -> PathBuf {
        let clean = game_source::clean(romfs_path);
        let mut p = self.romfs.clone();
        for part in clean.split('/').filter(|s| !s.is_empty()) {
            p.push(part);
        }
        p
    }
}

/// Whether a folder entry is a folder (a link to a folder counts, as .NET's enumeration has it).
fn entry_is_dir(e: &DirEntry) -> bool {
    match e.file_type() {
        Ok(t) if t.is_dir() => true,
        Ok(t) if t.is_symlink() => e.path().is_dir(),
        _ => false,
    }
}

impl IGameSource for FolderSource {
    fn exists(&self, romfs_path: &str) -> anyhow::Result<bool> {
        Ok(self.full(romfs_path).is_file())
    }

    fn read(&self, romfs_path: &str) -> anyhow::Result<Vec<u8>> {
        let file = self.full(romfs_path);
        // (std opens shared for reading and writing: another program, the game itself, may have the file open; we only read)
        match std::fs::read(&file) {
            Ok(d) => Ok(d),
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
                Err(err(ErrorKind::FileNotFound, format!("Could not find file '{}'.", file.display())))
            }
            Err(e) => Err(e.into()),
        }
    }

    fn list(&self, dir: &str) -> anyhow::Result<Vec<String>> {
        let clean = game_source::clean(dir);
        let folder = if clean.is_empty() { self.romfs.clone() } else { self.full(&clean) };
        if !folder.is_dir() {
            return Ok(Vec::new());
        }
        let prefix = if clean.is_empty() { String::new() } else { clean + "/" };
        let entries: Vec<DirEntry> = std::fs::read_dir(&folder)?.collect::<Result<_, _>>()?;
        let mut out = Vec::with_capacity(entries.len());
        // (the folders first, then the files, as Directory.EnumerateDirectories and EnumerateFiles give them)
        for e in entries.iter().filter(|e| entry_is_dir(e)) {
            out.push(format!("{prefix}{}/", e.file_name().to_string_lossy()));
        }
        for e in entries.iter().filter(|e| !entry_is_dir(e)) {
            out.push(format!("{prefix}{}", e.file_name().to_string_lossy()));
        }
        Ok(out)
    }

    fn describe(&self) -> String {
        format!("folder {}", self.romfs.display())
    }

    fn stamp(&self, romfs_path: &str) -> anyhow::Result<Option<String>> {
        match std::fs::metadata(self.full(romfs_path)) {
            Ok(m) if m.is_file() => Ok(Some(format!("{}-{}", m.len(), ticks(m.modified()?)))),
            _ => Ok(None),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn temp(name: &str) -> PathBuf {
        let p = std::env::temp_dir().join(format!("tf-gamefiles-{}-{}", name, std::process::id()));
        let _ = std::fs::remove_dir_all(&p);
        std::fs::create_dir_all(&p).unwrap();
        p
    }

    #[test]
    fn reads_a_game_folder() {
        let root = temp("folder");
        std::fs::create_dir_all(root.join("romfs/Sound/Resource")).unwrap();
        std::fs::write(root.join("romfs/Sound/Resource/a.bwav"), b"abc").unwrap();
        std::fs::write(root.join("romfs/top.txt"), b"t").unwrap();
        let s = FolderSource::new(&root).unwrap();
        assert_eq!(s.romfs(), root.join("romfs").as_path());
        assert!(s.exists("/Sound\\Resource/a.bwav").unwrap());
        assert!(!s.exists("Sound/Resource").unwrap(), "a folder is no file");
        assert_eq!(s.read("Sound/Resource/a.bwav").unwrap(), b"abc");
        let missing = s.read("Sound/none.bwav").unwrap_err();
        assert!(crate::error::is(&missing, ErrorKind::FileNotFound) && crate::error::is_io(&missing));
        assert_eq!(s.list("").unwrap(), vec!["Sound/".to_string(), "top.txt".to_string()]);
        assert_eq!(s.list("Sound").unwrap(), vec!["Sound/Resource/".to_string()]);
        assert!(s.list("Nothing").unwrap().is_empty());
        let stamp = s.stamp("top.txt").unwrap().unwrap();
        assert!(stamp.starts_with("1-"), "{stamp}");
        assert_eq!(s.stamp("none").unwrap(), None);
        // (the romfs folder itself, by its Sound folder)
        let inner = FolderSource::new(&root.join("romfs")).unwrap();
        assert_eq!(inner.romfs(), root.join("romfs").as_path());
        let e = FolderSource::new(&root.join("romfs/Sound/Resource")).unwrap_err();
        assert!(crate::error::is(&e, ErrorKind::DirectoryNotFound));
        assert!(e.to_string().starts_with("No romfs folder in "));
        let _ = std::fs::remove_dir_all(&root);
    }
}
