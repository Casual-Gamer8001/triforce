//! What the page asks the window for, by path under the origin (C#: App/Content.cs):
//!   ui/...            the page itself (embedded in the exe by build.rs)
//!   media/png/NAME    a texture from the player's own game (tf-gamefiles), e.g. the title logo
//!   media/wav/ID      music or a sound from the player's own game
//!   save/N.jpg        the picture in save file N (the game's own caption.sav)
//!   char/...          the Character page's Link: his posed mesh, textures, masks and recoloured maps
//! Anything not there answers 404, and the page falls back (no game yet: no game art, no music).
use std::collections::HashMap;
use std::sync::{Arc, RwLock};

include!(concat!(env!("OUT_DIR"), "/ui_files.rs"));

/// A texture or a sound of the player's game: (kind "png" | "wav", name) -> its bytes.
pub type MediaSource = Arc<dyn Fn(&str, &str) -> Option<Vec<u8>> + Send + Sync>;
/// The picture in save file n.
pub type SavePictureSource = Arc<dyn Fn(i32) -> Option<Vec<u8>> + Send + Sync>;
/// char/...: (path after char/) -> (bytes, mime).
pub type CharacterSource = Arc<dyn Fn(&str) -> Option<(Vec<u8>, String)> + Send + Sync>;

#[derive(Default)]
struct Sources {
    media: Option<MediaSource>,
    save_picture: Option<SavePictureSource>,
    character: Option<CharacterSource>,
}

/// The page's files and the game's media, served to the window.
pub struct Content {
    names: HashMap<String, &'static [u8]>,
    sources: RwLock<Sources>,
}

impl Content {
    pub fn new() -> Content {
        // (looked up without regard to case, as the C# resource names were)
        let names = UI_FILES.iter().map(|(n, d)| (n.to_ascii_lowercase(), *d)).collect();
        Content { names, sources: RwLock::new(Sources::default()) }
    }

    pub fn set_media(&self, f: MediaSource) {
        self.sources.write().unwrap().media = Some(f);
    }

    pub fn set_save_picture(&self, f: SavePictureSource) {
        self.sources.write().unwrap().save_picture = Some(f);
    }

    pub fn set_character(&self, f: CharacterSource) {
        self.sources.write().unwrap().character = Some(f);
    }

    /// The bytes and type of what the page asks for at `path` (the URL's path, with or without its leading slash, query and
    /// fragment as the page wrote them), None for a 404.
    pub fn get(&self, path: &str) -> Option<(Vec<u8>, String)> {
        let path = path.split(['?', '#']).next().unwrap_or("");
        let path = percent_decode(path);
        let mut path = path.trim_start_matches('/').to_string();
        // The page names the game's art and sounds as its own files (as the prototype did); they come from the game.
        if let Some(rest) = path.strip_prefix("ui/img/game/") {
            path = format!("media/png/{rest}");
        } else if let Some(rest) = path.strip_prefix("ui/audio/") {
            path = format!("media/wav/{rest}");
        } else if path.starts_with("ui/img/save") && path.ends_with(".jpg") {
            path = format!("save/{}", &path["ui/img/save".len()..]);
        }
        if path.starts_with("ui/") {
            let data = self.names.get(&path.to_ascii_lowercase())?;
            return Some((data.to_vec(), mime(&path).to_string()));
        }
        let sources = self.sources.read().unwrap();
        if path.starts_with("media/") {
            let parts: Vec<&str> = path.split('/').collect();
            let media = sources.media.as_ref()?;
            if parts.len() != 3 {
                return None;
            }
            let name = stem(parts[2]);
            let data = guarded(&path, || media(parts[1], name))?;
            return Some((data, if parts[1] == "png" { "image/png" } else { "audio/wav" }.to_string()));
        }
        if let (Some(rest), Some(ch)) = (path.strip_prefix("char/"), sources.character.as_ref()) {
            return guarded(&path, || ch(rest));
        }
        if let (Some(rest), Some(pic)) = (path.strip_prefix("save/"), sources.save_picture.as_ref()) {
            // (the file's number: the first one or two characters of its name, "3.jpg" or "3.jpg?v=..." already cut)
            let s = stem(rest);
            let n: String = s.chars().take(2).collect();
            if let Ok(n) = n.parse::<i32>() {
                return guarded(&path, || pic(n)).map(|j| (j, "image/jpeg".to_string()));
            }
        }
        None
    }
}

/// A source that panics answers 404 and is logged, as the C# caught its exception.
fn guarded<T>(path: &str, f: impl FnOnce() -> Option<T>) -> Option<T> {
    match std::panic::catch_unwind(std::panic::AssertUnwindSafe(f)) {
        Ok(v) => v,
        Err(_) => {
            crate::log::write(&format!("content {path}: failed"));
            None
        }
    }
}

fn stem(name: &str) -> &str {
    match name.rfind('.') {
        Some(i) if i > 0 => &name[..i],
        _ => name,
    }
}

/// Uri.UnescapeDataString: %XX sequences decoded as UTF-8 (a malformed one is left as it is).
fn percent_decode(s: &str) -> String {
    let b = s.as_bytes();
    let mut out = Vec::with_capacity(b.len());
    let mut i = 0;
    while i < b.len() {
        if b[i] == b'%' && i + 2 < b.len() {
            if let (Some(h), Some(l)) = ((b[i + 1] as char).to_digit(16), (b[i + 2] as char).to_digit(16)) {
                out.push((h * 16 + l) as u8);
                i += 3;
                continue;
            }
        }
        out.push(b[i]);
        i += 1;
    }
    String::from_utf8(out).unwrap_or_else(|_| s.to_string())
}

fn mime(p: &str) -> &'static str {
    let ext = p.rfind('.').map(|i| p[i..].to_ascii_lowercase()).unwrap_or_default();
    match ext.as_str() {
        ".html" => "text/html; charset=utf-8",
        ".css" => "text/css; charset=utf-8",
        ".js" => "text/javascript; charset=utf-8",
        ".png" => "image/png",
        ".jpg" | ".jpeg" => "image/jpeg",
        ".svg" => "image/svg+xml",
        ".woff2" => "font/woff2",
        ".ttf" => "font/ttf",
        ".wav" => "audio/wav",
        ".json" => "application/json",
        _ => "application/octet-stream",
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_page_is_embedded_and_nothing_of_the_game() {
        let c = Content::new();
        let (html, m) = c.get("/ui/index.html").expect("index.html");
        assert_eq!(m, "text/html; charset=utf-8");
        assert!(!html.is_empty());
        assert!(c.get("ui/APP.JS?v=1").is_some(), "names without regard to case, the query cut");
        assert!(c.get("ui/nothing.js").is_none());
        for (name, _) in UI_FILES {
            assert!(!name.starts_with("ui/audio/") && !name.starts_with("ui/img/game/"), "{name}");
            assert!(!(name.starts_with("ui/img/save") && name.ends_with(".jpg")), "{name}");
        }
    }

    #[test]
    fn the_games_art_comes_from_the_media_source() {
        let c = Content::new();
        assert!(c.get("ui/img/game/title.png").is_none(), "no source yet: 404");
        c.set_media(Arc::new(|kind, name| Some(format!("{kind}:{name}").into_bytes())));
        assert_eq!(c.get("ui/img/game/title.png").unwrap(), (b"png:title".to_vec(), "image/png".to_string()));
        assert_eq!(c.get("/ui/audio/theme.wav").unwrap(), (b"wav:theme".to_vec(), "audio/wav".to_string()));
        assert!(c.get("media/png/a/b.png").is_none());
        c.set_save_picture(Arc::new(|n| Some(vec![n as u8])));
        assert_eq!(c.get("ui/img/save3.jpg?v=123").unwrap(), (vec![3], "image/jpeg".to_string()));
        assert_eq!(c.get("ui/img/save%33.jpg").unwrap().0, vec![3], "escaped");
        c.set_media(Arc::new(|_, _| panic!("a broken file")));
        assert!(c.get("media/png/x.png").is_none(), "a source that fails is a 404");
    }
}
