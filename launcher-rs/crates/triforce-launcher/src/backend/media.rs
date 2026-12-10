//! The player's own game as the page's art and sound: the title logo, Saria's Song and the menu sounds, read from the .nup
//! they dropped (or, once built, from the game folder's romfs) and kept decoded in the launcher's cache
//! (C#: App/Backend.Media.cs).
use super::Backend;
use crate::log;
use serde_json::json;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use tf_gamefiles::game_media::{self, GameMedia};
use tf_gamefiles::IGameSource;

#[derive(Default)]
pub(crate) struct State {
    inner: Mutex<Inner>,
}

#[derive(Default)]
struct Inner {
    media: Option<Arc<GameMedia>>,
    from: Option<PathBuf>,
    version: i32,
}

impl Backend {
    pub(crate) fn media_for(&self, kind: &str, name: &str) -> Option<Vec<u8>> {
        let m = self.media.inner.lock().unwrap_or_else(|e| e.into_inner()).media.clone()?;
        match kind {
            // (a name the game does not have: nothing, as the C#'s exception served nothing)
            "png" => m.png(name).ok(),
            "wav" => m.wav(name).ok(),
            _ => None,
        }
    }

    /// Use this game for the art and sounds (None: none). Decodes the logo set and the first music right away, so the
    /// reveal shows them at once.
    pub(crate) fn use_media(&self, path: Option<&Path>) -> bool {
        {
            let inner = self.media.inner.lock().unwrap_or_else(|e| e.into_inner());
            if inner.media.is_some() && inner.from.as_deref() == path {
                return true;
            }
        }
        let Some(path) = path else {
            {
                let mut inner = self.media.inner.lock().unwrap_or_else(|e| e.into_inner());
                inner.media = None;
                inner.from = None;
            }
            self.send_media();
            return false;
        };
        let opened = (|| -> anyhow::Result<Arc<GameMedia>> {
            let src: Arc<dyn IGameSource> = Arc::from(tf_gamefiles::game_source::open(path)?);
            let m = Arc::new(GameMedia::new(src, &self.data_dir.join("media"))?);
            let t = std::time::Instant::now();
            for n in game_media::LOGO_SET {
                m.png_file(n)?;
            }
            m.wav_file("saria")?;
            log::write(&format!("media from {}: logo + Saria's Song ready in {} ms", path.display(), t.elapsed().as_millis()));
            Ok(m)
        })();
        match opened {
            Ok(m) => {
                {
                    let mut inner = self.media.inner.lock().unwrap_or_else(|e| e.into_inner());
                    inner.media = Some(m.clone());
                    inner.from = Some(path.to_path_buf());
                    inner.version += 1;
                }
                // the rest in the background
                std::thread::spawn(move || {
                    for (id, _) in game_media::SOUNDS {
                        if let Err(e) = m.wav_file(id) {
                            log::write(&format!("media: {e}"));
                            break;
                        }
                    }
                });
                self.send_media();
                true
            }
            Err(e) => {
                // (a source without the game's files: keep what is shown now)
                log::write(&format!("media from {}: {e}", path.display()));
                if self.media.inner.lock().unwrap_or_else(|e| e.into_inner()).media.is_none() {
                    self.send_media();
                }
                false
            }
        }
    }

    pub(crate) fn send_media(&self) {
        let (on, v) = {
            let inner = self.media.inner.lock().unwrap_or_else(|e| e.into_inner());
            (inner.media.is_some(), inner.version)
        };
        self.send(json!({"t": "state", "media": {"art": on, "music": on, "sfx": on, "v": v}}));
    }
}
