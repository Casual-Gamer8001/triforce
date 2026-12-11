//! Ports `launcher/Core/GameFiles/OverlaySource.cs`.
//!
//! (Triforce, 11-29) A mod's romfs over the game's, as the game sees them both (host/mods.c: a mod's file wins over the
//! game's): the Character page reads Linkle (a mod: Model/, Tex/, Pack/ ...) this way, so her models and textures come from
//! the mod and everything she shares with the game from the game. Read-only, like every source.

use std::collections::HashSet;
use std::sync::Arc;

use crate::i_game_source::IGameSource;

/// The mod's files over the game's. (C#'s `ownsTop`: the sources are shared, each closed when its last holder lets go.)
pub struct OverlaySource {
    top: Arc<dyn IGameSource>,
    bottom: Arc<dyn IGameSource>,
}

impl OverlaySource {
    /// `top`: the mod's romfs (its files win); `bottom`: the game's romfs.
    pub fn new(top: Arc<dyn IGameSource>, bottom: Arc<dyn IGameSource>) -> OverlaySource {
        OverlaySource { top, bottom }
    }

    /// Whether the mod (not the game) has this file.
    pub fn in_top(&self, romfs_path: &str) -> anyhow::Result<bool> {
        self.top.exists(romfs_path)
    }
}

impl IGameSource for OverlaySource {
    fn exists(&self, romfs_path: &str) -> anyhow::Result<bool> {
        Ok(self.top.exists(romfs_path)? || self.bottom.exists(romfs_path)?)
    }

    fn read(&self, romfs_path: &str) -> anyhow::Result<Vec<u8>> {
        if self.top.exists(romfs_path)? {
            self.top.read(romfs_path)
        } else {
            self.bottom.read(romfs_path)
        }
    }

    fn list(&self, dir: &str) -> anyhow::Result<Vec<String>> {
        // (Enumerable.Union: the mod's entries, then the game's it does not have, each once)
        let mut seen = HashSet::new();
        let mut out = Vec::new();
        for e in self.top.list(dir)?.into_iter().chain(self.bottom.list(dir)?) {
            if seen.insert(e.clone()) {
                out.push(e);
            }
        }
        Ok(out)
    }

    fn describe(&self) -> String {
        format!("{} over {}", self.top.describe(), self.bottom.describe())
    }

    fn stamp(&self, romfs_path: &str) -> anyhow::Result<Option<String>> {
        if self.top.exists(romfs_path)? {
            Ok(Some(format!("mod:{}", self.top.stamp(romfs_path)?.unwrap_or_default())))
        } else {
            self.bottom.stamp(romfs_path)
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::folder_source::FolderSource;

    #[test]
    fn the_mod_wins() {
        let root = std::env::temp_dir().join(format!("tf-gamefiles-overlay-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        for (dir, file, text) in [("mod", "Tex/a.txt", "mod"), ("mod", "Tex/m.txt", "m"), ("game", "Tex/a.txt", "game"), ("game", "Tex/g.txt", "g")] {
            let p = root.join(dir).join("romfs").join(file);
            std::fs::create_dir_all(p.parent().unwrap()).unwrap();
            std::fs::write(p, text).unwrap();
        }
        let top: Arc<dyn IGameSource> = Arc::new(FolderSource::new(&root.join("mod")).unwrap());
        let bottom: Arc<dyn IGameSource> = Arc::new(FolderSource::new(&root.join("game")).unwrap());
        let o = OverlaySource::new(top, bottom);
        assert_eq!(o.read("Tex/a.txt").unwrap(), b"mod");
        assert_eq!(o.read("Tex/g.txt").unwrap(), b"g");
        assert!(o.in_top("Tex/m.txt").unwrap() && !o.in_top("Tex/g.txt").unwrap());
        let mut l = o.list("Tex").unwrap();
        l.sort();
        assert_eq!(l, vec!["Tex/a.txt", "Tex/g.txt", "Tex/m.txt"]);
        assert!(o.stamp("Tex/a.txt").unwrap().unwrap().starts_with("mod:3-"));
        assert!(o.describe().contains(" over folder "));
        let _ = std::fs::remove_dir_all(&root);
    }
}
