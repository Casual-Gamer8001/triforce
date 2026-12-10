//! Ports `launcher/Core/GameFiles/GameMedia.cs`.
//!
//! What the launcher shows and plays from the player's own game: the title art as PNG and the music and interface sounds
//! as WAV, decoded at run time from their .nup or game folder (DESIGN.md section 10 lists the sounds and where each plays).
//! Results are kept as files in a cache folder the caller gives (in the user's own app data, never the repository or the
//! install folder), keyed by a cheap identity of the source files, so the second start of the launcher reads them back at
//! once and a changed game file (another dump, an update, a mod) is decoded again.

use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::sync::{Arc, LazyLock, Mutex, OnceLock};

use sha2::{Digest, Sha256};

use crate::bntx::{Bntx, BntxTexture};
use crate::bwav::{self, Pcm};
use crate::error::{err, ErrorKind, Kept};
use crate::i_game_source::{full_path, IGameSource};
use crate::png;
use crate::zs::{self, Zs};

/// Changes whenever a decoder's output would change, so older cache files are not used.
const CACHE_VERSION: &str = "gamemedia-1";

/// The same for the sounds alone (the art's files keep their names): "loop-1" since the WAV files carry the game's loop in
/// a smpl chunk, so a cache made before is decoded again once, its old files removed.
const SOUND_VERSION: &str = "gamemedia-1+loop-1";

/// The title screen's texture archive.
pub const TITLE_ARCHIVE: &str = "UI/Layout2Archive/Title.Product.100.Nin_Ounce_NVN2.bntx.zs";

/// The textures the launcher shows (the logo set): the logo, its aura, the button ornament and the logo's glow.
pub const LOGO_SET: [&str; 4] = ["Logo_USEU_00", "TitleLogoAura_00", "TitleBtnDeco_00", "Logo_GlowL_USEU_00"];

/// The sounds by the launcher's name for them, each the game's stream file(s) mixed (DESIGN.md section 10), in the C#
/// dictionary's order.
pub const SOUNDS: &[(&str, &[&str])] = &[
    // music
    (
        "saria",
        &[
            "BGM_LostWood_0",
            "BGM_LostWood_1",
            "BGM_LostWood_2",
            "BGM_LostWood_3",
            "BGM_LostWood_4",
            "BGM_LostWood_5",
            "BGM_LostWood_6",
            "BGM_LostWood_7",
        ],
    ), // the 8 layers at once: the whole song
    ("fairy", &["BGM_GreatFairyFountain"]),
    ("temple", &["BGM_ShrineOfTime_Child"]),
    ("itemget", &["BGM_ItemGet_Large"]),
    // interface sounds
    ("cursor", &["SE_Sys_SysMenu_Cursor00"]),
    ("tab_l", &["SE_Sys_MinusMenu_TabMove_L00"]),
    ("tab_r", &["SE_Sys_MinusMenu_TabMove_R00"]),
    ("decide", &["SE_Sys_SysMenu_DecideS00"]),
    ("decide_l", &["SE_Sys_SysMenu_DecideL00"]),
    ("cancel", &["SE_Sys_Cancel00"]),
    ("open", &["SE_Sys_PlusMenu_Open00"]),
    ("close", &["SE_Sys_PlusMenu_Close00"]),
    ("success", &["SE_Sys_OcarinaWindow_Success00"]),
    ("error", &["SE_Sys_SysMenu_Error00"]),
];

/// The stream files of a sound (one of [`SOUNDS`]' names), or None.
pub fn sound(id: &str) -> Option<&'static [&'static str]> {
    SOUNDS.iter().find(|(n, _)| *n == id).map(|(_, s)| *s)
}

/// A stream file's romfs path.
pub fn stream_path(name: &str) -> String {
    format!("Sound/Resource/Stream/{name}.bwav")
}

type ArchiveCell = Arc<OnceLock<Result<Arc<Bntx>, Kept>>>;

/// One lock per cache file, for the whole process: two instances on the same cache folder decode an item once. (By the
/// path ignoring case, as the C#'s OrdinalIgnoreCase.)
static GATES: LazyLock<Mutex<HashMap<String, Arc<Mutex<()>>>>> = LazyLock::new(|| Mutex::new(HashMap::new()));

/// The game's art and audio for the launcher, decoded on first use and cached. Thread-safe: two calls for the same item
/// decode it once; different items decode side by side.
pub struct GameMedia {
    source: Arc<dyn IGameSource>,
    cache_dir: PathBuf,
    zs: Zs,
    archives: Mutex<HashMap<String, ArchiveCell>>,
}

impl GameMedia {
    /// The media of a game source, cached in `cache_dir` (made when first written).
    pub fn new(source: Arc<dyn IGameSource>, cache_dir: &Path) -> anyhow::Result<GameMedia> {
        Ok(GameMedia {
            zs: Zs::new(source.clone()),
            source,
            cache_dir: full_path(cache_dir)?,
            archives: Mutex::new(HashMap::new()),
        })
    }

    /// The game source read.
    pub fn source(&self) -> &Arc<dyn IGameSource> {
        &self.source
    }

    /// A texture of the title archive as a PNG file's bytes.
    pub fn png(&self, texture_name: &str) -> anyhow::Result<Vec<u8>> {
        self.png_in(TITLE_ARCHIVE, texture_name)
    }

    /// A texture of any BNTX archive in the romfs (a .bntx.zs or a plain .bntx) as a PNG file's bytes.
    pub fn png_in(&self, archive: &str, texture_name: &str) -> anyhow::Result<Vec<u8>> {
        Ok(std::fs::read(self.png_file_in(archive, texture_name)?)?)
    }

    /// A sound (one of [`SOUNDS`]' names) as a WAV file's bytes.
    pub fn wav(&self, id: &str) -> anyhow::Result<Vec<u8>> {
        Ok(std::fs::read(self.wav_file(id)?)?)
    }

    /// The cache file holding the texture's PNG, decoded first when it is not there (for a page that loads it by path or
    /// URL). KeyNotFound when the archive has no such texture.
    pub fn png_file_in(&self, archive: &str, texture_name: &str) -> anyhow::Result<PathBuf> {
        self.cached(&(safe(texture_name) + ".png"), &[archive, zs::DICTIONARY_PACK], CACHE_VERSION, || {
            let bntx = self.archive(archive)?;
            let texture = bntx.find(texture_name).ok_or_else(|| {
                err(ErrorKind::KeyNotFound, format!("The game's {archive} has no texture {texture_name}"))
            })?;
            let rgba = bntx.decode_rgba(texture, false)?;
            png::encode(&rgba, texture.width, texture.height)
        })
    }

    /// The cache file holding a texture of the title archive as PNG.
    pub fn png_file(&self, texture_name: &str) -> anyhow::Result<PathBuf> {
        self.png_file_in(TITLE_ARCHIVE, texture_name)
    }

    /// The cache file holding the sound's WAV, decoded first when it is not there. KeyNotFound for a name not in
    /// [`SOUNDS`].
    pub fn wav_file(&self, id: &str) -> anyhow::Result<PathBuf> {
        let Some(names) = sound(id) else {
            let known: Vec<&str> = SOUNDS.iter().map(|(n, _)| *n).collect();
            return Err(err(ErrorKind::KeyNotFound, format!("No sound called {id} (known: {})", known.join(", "))));
        };
        let paths: Vec<String> = names.iter().map(|n| stream_path(n)).collect();
        let inputs: Vec<&str> = paths.iter().map(String::as_str).collect();
        self.cached(&(safe(id) + ".wav"), &inputs, SOUND_VERSION, || {
            // (the layers of a mixed song are read and decoded side by side)
            let tracks: Vec<anyhow::Result<Pcm>> = if paths.len() == 1 {
                vec![self.source.read(&paths[0]).and_then(|b| bwav::decode(&b))]
            } else {
                std::thread::scope(|s| {
                    let handles: Vec<_> =
                        paths.iter().map(|p| s.spawn(move || self.source.read(p).and_then(|b| bwav::decode(&b)))).collect();
                    handles
                        .into_iter()
                        .map(|h| h.join().unwrap_or_else(|_| Err(anyhow::anyhow!("a sound's decoding thread failed"))))
                        .collect()
                })
            };
            let tracks = tracks.into_iter().collect::<anyhow::Result<Vec<Pcm>>>()?;
            Ok(bwav::to_wav(&bwav::mix(&tracks)?))
        })
    }

    /// The textures in an archive (to check a name, or to pick another piece of art); [`TITLE_ARCHIVE`] is the C#'s
    /// default.
    pub fn textures(&self, archive: &str) -> anyhow::Result<Vec<BntxTexture>> {
        Ok(self.archive(archive)?.textures().to_vec())
    }

    /// Lets go of the unpacked archives kept for further textures (about 30 MB for the title archive).
    pub fn trim(&self) {
        self.archives.lock().unwrap_or_else(|p| p.into_inner()).clear();
    }

    /// The archive, unpacked once (a failure is kept and given again, as the C#'s Lazy, until `trim`).
    fn archive(&self, archive: &str) -> anyhow::Result<Arc<Bntx>> {
        let cell = self
            .archives
            .lock()
            .unwrap_or_else(|p| p.into_inner())
            .entry(archive.to_string())
            .or_default()
            .clone();
        let r = cell.get_or_init(|| {
            let data = if archive.ends_with(".zs") { self.zs.unpack(archive) } else { self.source.read(archive) };
            data.and_then(Bntx::new).map(Arc::new).map_err(|e| Kept::of(&e))
        });
        match r {
            Ok(b) => Ok(b.clone()),
            Err(k) => Err(k.error()),
        }
    }

    /// The cache file for an item: "<name>-<key>.<ext>", the key a hash of the decoders' version and the source files'
    /// stamps. Made by `make` when it is not there (written beside and then moved into place, so a reader never sees half a
    /// file); other versions of the same item are removed then.
    fn cached(
        &self,
        file_name: &str,
        inputs: &[&str],
        version: &str,
        make: impl FnOnce() -> anyhow::Result<Vec<u8>>,
    ) -> anyhow::Result<PathBuf> {
        let mut identity = format!("{version}|{file_name}");
        for input in inputs {
            let Some(stamp) = self.source.stamp(input)? else {
                return Err(err(ErrorKind::FileNotFound, format!("The game has no {input} ({})", self.source.describe())));
            };
            identity.push('|');
            identity.push_str(input);
            identity.push('=');
            identity.push_str(&stamp);
        }
        let hash = Sha256::digest(identity.as_bytes());
        let key: String = hash[..8].iter().map(|b| format!("{b:02x}")).collect();
        let (stem, ext) = match file_name.rfind('.') {
            Some(i) => (&file_name[..i], &file_name[i..]),
            None => (file_name, ""),
        };
        let path = self.cache_dir.join(format!("{stem}-{key}{ext}"));

        let gate = GATES
            .lock()
            .unwrap_or_else(|p| p.into_inner())
            .entry(path.to_string_lossy().to_lowercase())
            .or_default()
            .clone();
        let _held = gate.lock().unwrap_or_else(|p| p.into_inner());
        if path.is_file() {
            return Ok(path);
        }
        let bytes = make()?;
        std::fs::create_dir_all(&self.cache_dir)?;
        let mut part = path.clone().into_os_string();
        part.push(format!(".{}.part", std::process::id()));
        std::fs::write(&part, &bytes)?;
        std::fs::rename(&part, &path)?;
        let name_len = path.file_name().map(|n| n.len()).unwrap_or(0);
        let (prefix, suffix) = (format!("{stem}-"), ext.to_string());
        if let Ok(entries) = std::fs::read_dir(&self.cache_dir) {
            for e in entries.flatten() {
                let name = e.file_name();
                let n = name.to_string_lossy();
                let matches = if cfg!(windows) {
                    let l = n.to_lowercase();
                    l.starts_with(&prefix.to_lowercase()) && l.ends_with(&suffix.to_lowercase())
                } else {
                    n.starts_with(&prefix) && n.ends_with(&suffix)
                };
                let old = e.path();
                if matches
                    && e.file_type().map(|t| t.is_file()).unwrap_or(false)
                    && old.to_string_lossy().to_lowercase() != path.to_string_lossy().to_lowercase()
                    && name.len() == name_len
                {
                    let _ = std::fs::remove_file(&old);
                }
            }
        }
        Ok(path)
    }
}

/// A name made safe as a file name.
fn safe(name: &str) -> String {
    name.chars().map(|c| if c.is_ascii_alphanumeric() || c == '_' || c == '.' { c } else { '_' }).collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::bwav::tests::{test_bwav, test_tone};
    use crate::folder_source::FolderSource;

    #[test]
    fn music_cache() {
        let root = std::env::temp_dir().join(format!("tf-gamefiles-media-loop-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let stream = root.join("romfs").join("Sound").join("Resource").join("Stream");
        std::fs::create_dir_all(&stream).unwrap();
        let tone = test_tone(1000, 7);
        std::fs::write(stream.join("BGM_GreatFairyFountain.bwav"), test_bwav(&[&tone, &tone], 300, 1000, 48000)).unwrap();
        std::fs::write(stream.join("BGM_ItemGet_Large.bwav"), test_bwav(&[&tone, &tone], 0, 0xFFFFFFFF, 48000)).unwrap();
        let cache = root.join("media");
        std::fs::create_dir_all(&cache).unwrap();
        // (what an older launcher left: the same name with another key, and no loop in it)
        let old = cache.join("fairy-0123456789abcdef.wav");
        std::fs::write(&old, bwav::to_wav(&Pcm { rate: 48000, samples: vec![0; 20], loop_: None })).unwrap();

        let source: Arc<dyn IGameSource> = Arc::new(FolderSource::new(&root).unwrap());
        let media = GameMedia::new(source.clone(), &cache).unwrap();
        let file = media.wav_file("fairy").unwrap();
        assert!(!old.exists(), "the older launcher's WAV is replaced");
        let name = file.file_name().unwrap().to_string_lossy().into_owned();
        assert!(name.starts_with("fairy-") && name.len() == "fairy-0123456789abcdef.wav".len(), "named as before: {name}");
        assert_eq!(bwav::from_wav(&std::fs::read(&file).unwrap()).unwrap().loop_, Some((300, 1000)), "the cached WAV has the game's loop");
        assert_eq!(GameMedia::new(source, &cache).unwrap().wav_file("fairy").unwrap(), file, "read back from the cache the next time");
        assert_eq!(bwav::from_wav(&media.wav("itemget").unwrap()).unwrap().loop_, None, "the fanfare plays once");

        // (a sound the game does not have, and a name that is none)
        let e = media.wav_file("temple").unwrap_err();
        assert!(crate::error::is(&e, ErrorKind::FileNotFound));
        assert!(e.to_string().starts_with("The game has no Sound/Resource/Stream/BGM_ShrineOfTime_Child.bwav (folder "), "{e}");
        let e = media.wav_file("nothing").unwrap_err();
        assert!(crate::error::is(&e, ErrorKind::KeyNotFound));
        assert!(e.to_string().starts_with("No sound called nothing (known: saria, fairy, temple, itemget, cursor,"), "{e}");
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn title_art_from_a_plain_bntx() {
        let root = std::env::temp_dir().join(format!("tf-gamefiles-media-art-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(root.join("romfs/UI")).unwrap();
        std::fs::create_dir_all(root.join("romfs/Pack")).unwrap();
        let px: Vec<u8> = (0..2 * 2 * 4).map(|i| i as u8 * 10).collect();
        std::fs::write(root.join("romfs/UI/art.bntx"), crate::bntx::tests::make_bntx("Logo", 0x0b01, 2, 2, 1, 0, std::slice::from_ref(&px))).unwrap();
        std::fs::write(root.join("romfs/Pack/ZsDic.pack.zs"), b"(stamped only)").unwrap();
        let source: Arc<dyn IGameSource> = Arc::new(FolderSource::new(&root).unwrap());
        let media = GameMedia::new(source, &root.join("cache")).unwrap();
        let png_bytes = media.png_in("UI/art.bntx", "Logo").unwrap();
        assert_eq!(png::decode(&png_bytes).unwrap(), (2, 2, px));
        assert_eq!(media.textures("UI/art.bntx").unwrap()[0].name, "Logo");
        let e = media.png_in("UI/art.bntx", "Other").unwrap_err();
        assert_eq!(e.to_string(), "The game's UI/art.bntx has no texture Other");
        media.trim();
        assert_eq!(safe("a b/c.d-e"), "a_b_c.d_e");
        let _ = std::fs::remove_dir_all(&root);
    }
}
