//! Ports `launcher/Logic/Guard/Partial.cs`: (Triforce) a copy that is never seen half done (old Guard.cs Partial). The old Setup
//! copied itself into the install folder and a save over the one there file by file, in place: a full disk, a file held open or
//! Setup closed in the middle left a Setup that does not start under the name every shortcut starts, or half a save. Now the
//! copy is written as <name>.partial beside its place and renamed into it once complete; what was there is replaced in one
//! step (a file) or moved aside as <name>.old and removed after (a folder), and moved back when the new one cannot go in.

use std::path::{Path, PathBuf};
use std::sync::Arc;

use anyhow::Result;

use crate::paths;
use crate::platform::i_platform::Platform;

// ((Triforce, 11-26) names only the launcher makes: with ".partial" and ".old", a copy into a save folder removed a folder the
// player had named "<save>.old" beside it, their own backup)
/// The ending of a copy being written.
pub const SUFFIX: &str = ".triforce-partial";
/// The ending of what a copy replaces, while it goes in.
pub const ASIDE: &str = ".triforce-old";

/// A hook called with the partial once it is complete (testing).
pub type CopiedHook = Arc<dyn Fn(&Path) -> Result<()> + Send + Sync>;

/// Copies through a partial.
pub struct Partial {
    platform: Arc<dyn Platform>,
    /// (testing) called with the partial once it is complete, before it goes into its place: a test checks what holds then,
    /// or returns an error to stand for a failure there.
    pub copied: Option<CopiedHook>,
}

fn with(p: &Path, suffix: &str) -> PathBuf {
    let mut s = p.as_os_str().to_os_string();
    s.push(suffix);
    PathBuf::from(s)
}

impl Partial {
    /// Copies with this platform's one-step replace.
    pub fn new(platform: Arc<dyn Platform>) -> Self {
        Self { platform, copied: None }
    }

    /// A file or a folder and what is in it, gone; quietly when it cannot be.
    pub fn remove(path: &Path) {
        if path.is_file() {
            if let Ok(m) = std::fs::metadata(path) {
                let mut perm = m.permissions();
                #[allow(clippy::permissions_set_readonly_false)]
                perm.set_readonly(false);
                let _ = std::fs::set_permissions(path, perm);
            }
            let _ = std::fs::remove_file(path);
        } else if path.is_dir() {
            let _ = std::fs::remove_dir_all(path);
        }
    }

    /// from copied to to, through to.partial: an older to is replaced in one step only once the copy is complete.
    pub fn copy_file(&self, from: &Path, to: &Path) -> Result<()> {
        let partial = with(to, SUFFIX);
        let r = (|| -> Result<()> {
            Self::remove(&partial);
            copy_new(from, &partial)?;
            if let Some(c) = &self.copied {
                c(&partial)?;
            }
            self.platform.replace_file(&partial, to)
        })();
        if r.is_err() {
            Self::remove(&partial);
        }
        r
    }

    /// The folder from copied as to.partial (one there from a copy that was cut off is removed first); its path.
    pub fn stage(&self, from: &Path, to: &Path) -> Result<PathBuf> {
        let partial = with(to, SUFFIX);
        Self::remove(&partial);
        match tree(from, &partial) {
            Ok(()) => Ok(partial),
            Err(e) => {
                Self::remove(&partial);
                Err(e)
            }
        }
    }

    /// A complete partial folder put in to's place: the folder there moved aside as to.old first and removed after, or moved
    /// back when the new one cannot go in (the partial is then removed).
    pub fn swap_in(&self, partial: &Path, to: &Path) -> Result<()> {
        let old = with(to, ASIDE);
        let r = (|| -> Result<()> {
            if let Some(c) = &self.copied {
                c(partial)?;
            }
            Self::remove(&old);
            if to.is_dir() {
                std::fs::rename(to, &old)?;
            }
            if let Err(e) = std::fs::rename(partial, to) {
                if !to.is_dir() && old.is_dir() {
                    let _ = std::fs::rename(&old, to);
                }
                return Err(e.into());
            }
            Ok(())
        })();
        if r.is_err() {
            Self::remove(partial);
            return r;
        }
        Self::remove(&old);
        Ok(())
    }

    /// What a copy that was cut off left beside to: the folder moved aside goes back when to is gone, and a partial goes.
    pub fn recover(to: &Path) {
        let aside = with(to, ASIDE);
        if !to.is_dir() && aside.is_dir() {
            let _ = std::fs::rename(&aside, to);
        }
        if to.is_dir() {
            Self::remove(&aside);
        }
        Self::remove(&with(to, SUFFIX));
    }
}

/// File.Copy(from, to, overwrite: false).
fn copy_new(from: &Path, to: &Path) -> Result<()> {
    if to.exists() {
        anyhow::bail!("The file '{}' already exists.", to.display());
    }
    std::fs::copy(from, to)?;
    Ok(())
}

fn tree(from: &Path, to: &Path) -> Result<()> {
    std::fs::create_dir_all(to)?;
    let mut files = Vec::new();
    let mut dirs = Vec::new();
    for e in std::fs::read_dir(from)? {
        let e = e?;
        if e.path().is_dir() {
            dirs.push(e.path());
        } else {
            files.push(e.path());
        }
    }
    for f in files {
        copy_new(&f, &to.join(paths::file_name(&f)))?;
    }
    for d in dirs {
        tree(&d, &to.join(paths::file_name(&d)))?;
    }
    Ok(())
}
