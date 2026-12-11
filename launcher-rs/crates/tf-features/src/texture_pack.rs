//! Ports launcher/Logic/TexturePack.cs.
//!
//! ((Triforce, 11-25) Evil HD's remastered textures, downloaded into the game folder's triforce_texpack, where the game's renderer
//! finds them (gpu/vk/vk_texture.cpp texpack: &lt;key&gt;.png and its &lt;key&gt;_mN.png levels). The pack is made from the game's own
//! textures, so it is hosted apart from the release (BuildInfo.TexturePackBase) and never ships with Triforce.
//!
//! One part at a time: downloaded into the launcher's downloads folder (Downloader: a stopped download goes on from its .part),
//! its SHA-256 checked against the manifest, unpacked into the folder, then deleted. The folder's .pack.json names the pack and
//! the parts in it, so a stopped install goes on at the next part, and needs about one part of room beyond the pack. A part whose
//! hash is wrong is deleted and fetched anew at the next try. Only names a pack file has (16 hex digits, an optional _mN, .png)
//! are written, flat in the folder: nothing in a zip can reach outside it.
//!
//! The page: [`TexturePack::manifest`], [`TexturePack::have`] and [`TexturePack::remaining`] (its status),
//! [`TexturePack::install`] and [`TexturePack::remove`].
use std::io::Read;
use std::path::{Path, PathBuf};
use std::sync::LazyLock;

use regex::Regex;
use serde_json::{Map, Value};
use sha2::{Digest, Sha256};
use tf_logic::cancel::Cancel;
use tf_logic::guard::download::{self, Downloader};
use tf_logic::guard::space::NoRoom;
use tf_logic::paths;
use tf_logic::TriforceContext;

use crate::errors::{FormatError, InvalidDataError};
use crate::json::{self, Escape};

/// ((Triforce, 11-25) Evil HD's texture pack: one part of the download (an uncompressed zip of whole textures).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct TexturePackPart {
    /// Its file name.
    pub name: String,
    /// Its size.
    pub size: i64,
    /// Its SHA-256, lower-case hex.
    pub sha256: String,
    /// The pictures in it.
    pub files: i32,
    /// Their bytes unpacked.
    pub unpacked: i64,
}

/// The pack's manifest (manifest.json beside its parts, made by the release's pack_textures.ps1).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct TexturePackManifest {
    /// The pack's id.
    pub id: String,
    /// The textures it remasters.
    pub textures: i32,
    /// Its pictures.
    pub files: i32,
    /// Its bytes unpacked.
    pub unpacked: i64,
    /// Its bytes to download.
    pub download: i64,
    /// Its parts.
    pub parts: Vec<TexturePackPart>,
}

/// How far an install is: the part (1-based) of how many, that part's download 0..1, the whole install 0..1, words.
#[derive(Clone, Debug, PartialEq)]
pub struct TexturePackProgress {
    /// The part (1-based).
    pub part: i32,
    /// The parts.
    pub parts: i32,
    /// That part's download, 0..1.
    pub part_fraction: f64,
    /// The whole install, 0..1.
    pub fraction: f64,
    /// Words for the page.
    pub text: String,
}

/// What the game folder has of the pack: none, some parts of one (an install stopped part way), or one whole.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum TexturePackHave {
    /// Nothing.
    None,
    /// Some parts of one.
    Partial,
    /// One whole.
    Installed,
}

/// The pack's folder's name in the game folder.
pub const FOLDER_NAME: &str = "triforce_texpack";
/// The folder's list of the pack and its parts.
pub const STATE_NAME: &str = ".pack.json";

// ((Triforce, 11-26) \z, not $: $ also matches before a last line break, so a name ending in a line break passed)
static FILE_NAME: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"^[0-9a-f]{16}(_m[0-9]{1,2})?\.png\z").expect("a regex"));
// (.NET's $: the end, or before a line break that ends the text)
static PART_NAME: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"^[A-Za-z0-9._-]{1,80}\.zip\n?\z").expect("a regex"));
static PACK_ID: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"^[A-Za-z0-9._-]{1,60}\n?\z").expect("a regex"));

/// The pack's list in its folder.
#[derive(Clone, Debug)]
struct State {
    id: String,
    done: Vec<String>,
    whole: bool,
}

/// Evil HD's textures in a game folder.
pub struct TexturePack {
    ctx: TriforceContext,
    downloader: Downloader,
}

impl TexturePack {
    /// The pack of a context; downloader: a test's own.
    pub fn new(ctx: &TriforceContext, downloader: Option<Downloader>) -> Self {
        Self { ctx: ctx.clone(), downloader: downloader.unwrap_or_else(|| Downloader::new(ctx)) }
    }

    /// Where the pack's manifest and parts are: TRIFORCE_TEXPACK_URL over BuildInfo's (a test's own server). (C#: the static
    /// BaseUrl, from the process's environment; here the context's, which is the process's unless a test gives its own.)
    pub fn base_url(&self) -> String {
        let e = self.ctx.env("TRIFORCE_TEXPACK_URL").filter(|e| !e.trim().is_empty());
        e.as_deref().map(str::trim).unwrap_or(tf_logic::build_info::TEXTURE_PACK_BASE).trim_end_matches('/').to_string()
    }

    /// The pack's folder in a game folder.
    pub fn folder(game: &Path) -> PathBuf {
        game.join(FOLDER_NAME)
    }

    /// The manifest's JSON as a manifest; FormatError for one that is not whole (no parts, a part without a size, a hash or a
    /// plain name). A text that is no JSON is an error of its own.
    pub fn parse(json: &str) -> anyhow::Result<TexturePackManifest> {
        let o: Value = serde_json::from_str(json)?;
        let Some(o) = o.as_object() else { return Err(FormatError("the pack's manifest is not an object".into()).into()) };
        let mut parts = Vec::new();
        if let Some(Value::Array(a)) = o.get("parts") {
            for p in a {
                let get = |k: &str| p.as_object().and_then(|p| p.get(k));
                let name = json::str_of(get("name")).unwrap_or("").to_string();
                let sha = json::str_of(get("sha256")).unwrap_or("").to_lowercase();
                let size = json::i64_of(get("size")).unwrap_or(0);
                if !PART_NAME.is_match(&name) || sha.encode_utf16().count() != 64 || size <= 0 {
                    return Err(FormatError(format!("the pack's manifest has a part it cannot use: {name}")).into());
                }
                parts.push(TexturePackPart {
                    name,
                    size,
                    sha256: sha,
                    files: json::i64_of(get("files")).unwrap_or(0) as i32,
                    unpacked: json::i64_of(get("unpacked")).unwrap_or(0),
                });
            }
        }
        let id = json::str_of(o.get("id")).unwrap_or("").to_string();
        if parts.is_empty() || !PACK_ID.is_match(&id) {
            return Err(FormatError("the pack's manifest names no pack or no parts".into()).into());
        }
        Ok(TexturePackManifest {
            id,
            textures: json::i64_of(o.get("textures")).unwrap_or(0) as i32,
            files: json::i64_of(o.get("files")).unwrap_or(0) as i32,
            unpacked: json::i64_of(o.get("unpacked")).unwrap_or_else(|| parts.iter().map(|x| x.unpacked).sum()),
            download: json::i64_of(o.get("download")).unwrap_or_else(|| parts.iter().map(|x| x.size).sum()),
            parts,
        })
    }

    /// The pack's manifest from its server.
    pub fn manifest(&self, http: &ureq::Agent, cancel: &Cancel) -> anyhow::Result<TexturePackManifest> {
        let r = download::get(http, &format!("{}/manifest.json", self.base_url()), &[], cancel, None)?;
        download::ensure_success(&r)?;
        Self::parse(&download::text(r, 4 << 20, cancel)?)
    }

    fn read_state(game: &Path) -> Option<State> {
        let text = paths::read_text(&Self::folder(game).join(STATE_NAME)).ok()?;
        let o: Value = serde_json::from_str(&text).ok()?;
        let o = o.as_object()?;
        let mut done = Vec::new();
        if let Some(Value::Array(a)) = o.get("done") {
            for x in a {
                match x {
                    Value::String(s) if !s.is_empty() => done.push(s.clone()),
                    Value::String(_) | Value::Null => {}
                    // ((string?)node of a number or an object throws: the list is not read)
                    _ => return None,
                }
            }
        }
        let id = match o.get("id") {
            None | Some(Value::Null) => String::new(),
            Some(Value::String(s)) => s.clone(),
            _ => return None,
        };
        let whole = match o.get("whole") {
            None | Some(Value::Null) => false,
            Some(Value::Bool(b)) => *b,
            _ => return None,
        };
        Some(State { id, done, whole })
    }

    fn write_state(game: &Path, s: &State) -> std::io::Result<()> {
        let mut o = Map::new();
        o.insert("id".into(), s.id.clone().into());
        o.insert("whole".into(), s.whole.into());
        o.insert("done".into(), Value::Array(s.done.iter().map(|x| Value::String(x.clone())).collect()));
        let path = Self::folder(game).join(STATE_NAME);
        let mut tmp = path.as_os_str().to_owned();
        tmp.push(".new");
        std::fs::write(&tmp, json::write(&Value::Object(o), true, Escape::Default))?;
        paths::move_over(Path::new(&tmp), &path)
    }

    /// What the folder has: Installed only with every part of a pack in it (by its own list; a manifest, when given, must be the
    /// same pack). A folder of pictures with no list (the pack moved in by hand) counts as Installed too.
    pub fn have(&self, game: &Path, m: Option<&TexturePackManifest>) -> TexturePackHave {
        let Some(s) = Self::read_state(game) else {
            let f = Self::folder(game);
            let any_png = std::fs::read_dir(&f).is_ok_and(|d| {
                d.flatten().any(|e| e.file_type().is_ok_and(|t| !t.is_dir()) && png_name(&e.file_name().to_string_lossy()))
            });
            return if f.is_dir() && any_png { TexturePackHave::Installed } else { TexturePackHave::None };
        };
        if let Some(m) = m {
            if s.id != m.id {
                return if s.done.is_empty() { TexturePackHave::None } else { TexturePackHave::Partial };
            }
        }
        if s.whole {
            TexturePackHave::Installed
        } else if !s.done.is_empty() {
            TexturePackHave::Partial
        } else {
            TexturePackHave::None
        }
    }

    /// The bytes the install still downloads, for a manifest (the parts not in the folder yet).
    pub fn remaining(&self, game: &Path, m: &TexturePackManifest) -> i64 {
        let done = Self::read_state(game).filter(|s| s.id == m.id).map(|s| s.done).unwrap_or_default();
        m.parts.iter().filter(|p| !done.contains(&p.name)).map(|p| p.size).sum()
    }

    /// Downloads and unpacks the parts the folder does not have yet. Another pack in the folder (an older one) is removed first.
    /// The game must not be running (its renderer lists the folder at its start).
    pub fn install(
        &self,
        http: &ureq::Agent,
        game: &Path,
        m: &TexturePackManifest,
        progress: Option<&dyn Fn(TexturePackProgress)>,
        cancel: &Cancel,
    ) -> anyhow::Result<()> {
        let folder = Self::folder(game);
        let mut s = Self::read_state(game);
        if s.as_ref().is_some_and(|s| s.id != m.id) {
            self.remove(game)?;
            s = None;
        } else if s.is_none() && folder.is_dir() {
            self.remove(game)?; // (pictures with no list: not this pack's for sure)
        }
        std::fs::create_dir_all(&folder)?;
        let mut s = s.unwrap_or_else(|| State { id: m.id.clone(), done: Vec::new(), whole: false });
        if s.whole && m.parts.iter().all(|p| s.done.contains(&p.name)) {
            return Ok(());
        }
        s.whole = false;
        Self::write_state(game, &s)?;
        let cache = self.ctx.downloads_folder().join("texpack");
        std::fs::create_dir_all(&cache)?;
        let left: Vec<&TexturePackPart> = m.parts.iter().filter(|p| !s.done.contains(&p.name)).collect();
        let need = left.iter().map(|p| if p.unpacked > 0 { p.unpacked } else { p.size }).sum::<i64>()
            + left.iter().map(|p| p.size).max().unwrap_or(0);
        if let Some(none) = self.ctx.space_problem(&format!("Evil HD's textures ({} GB)", m.download >> 30), need, &folder) {
            return Err(NoRoom(none).into());
        }
        let mut before: i64 = m.parts.iter().filter(|p| s.done.contains(&p.name)).map(|p| p.size).sum();
        let total = m.parts.iter().map(|p| p.size).sum::<i64>().max(1);
        let count = m.parts.len() as i32;
        for (i, p) in m.parts.iter().enumerate() {
            if s.done.contains(&p.name) {
                continue;
            }
            cancel.check()?;
            let n = i as i32 + 1;
            let zip = cache.join(&p.name);
            let start = before;
            let say = |f: f64, text: String| {
                if let Some(pr) = progress {
                    pr(TexturePackProgress {
                        part: n,
                        parts: count,
                        part_fraction: f,
                        fraction: ((start as f64 + f * p.size as f64) / total as f64).min(1.0),
                        text,
                    });
                }
            };
            if !(zip.is_file() && std::fs::metadata(&zip).map(|x| x.len() as i64).ok() == Some(p.size)) {
                let on = |d: download::DownloadProgress| say(d.fraction * 0.9, format!("Downloading part {n} of {count}"));
                self.downloader.to_file(http, &format!("{}/{}", self.base_url(), p.name), &zip, p.size, Some(&on), cancel, 0)?;
            }
            say(0.9, format!("Checking part {n} of {count}"));
            let sha = sha256_of(&zip)?;
            if sha != p.sha256 {
                let _ = std::fs::remove_file(&zip);
                return Err(InvalidDataError(format!("Part {n} of Evil HD's textures did not download whole. Try again: it is fetched anew.")).into());
            }
            say(0.95, format!("Unpacking part {n} of {count}"));
            unpack(&zip, &folder)?;
            s.done.push(p.name.clone());
            Self::write_state(game, &s)?;
            let _ = std::fs::remove_file(&zip);
            before += p.size;
            self.ctx.log().write(&format!("texture pack {}: part {n} of {count} in ({})", m.id, p.name));
        }
        s.whole = true;
        Self::write_state(game, &s)?;
        if let Some(pr) = progress {
            pr(TexturePackProgress { part: count, parts: count, part_fraction: 1.0, fraction: 1.0, text: "Evil HD's textures are in".into() });
        }
        self.ctx.log().write(&format!("texture pack {}: installed in {}", m.id, folder.display()));
        Ok(())
    }

    /// The pack gone (its pictures, their .new leftovers and its list); the game then draws its own textures. ((Triforce, 11-26)
    /// only files with a pack picture's name: anything else a player keeps in the folder (in folders of its own, or with other
    /// names) stays, and the folder goes only when nothing is left in it.
    pub fn remove(&self, game: &Path) -> anyhow::Result<()> {
        let f = Self::folder(game);
        if !f.is_dir() {
            return Ok(());
        }
        // (a link to a folder elsewhere, the lab's: only the link goes)
        if std::fs::symlink_metadata(&f).is_ok_and(|m| m.file_type().is_symlink()) {
            if cfg!(windows) {
                std::fs::remove_dir(&f)?;
            } else {
                std::fs::remove_file(&f)?;
            }
            return Ok(());
        }
        let files: Vec<PathBuf> =
            std::fs::read_dir(&f)?.flatten().filter(|e| e.path().is_file()).map(|e| e.path()).collect();
        for file in files {
            let name = paths::file_name(&file);
            let new_of = name.strip_suffix(".new").is_some_and(|n| FILE_NAME.is_match(n));
            if name == STATE_NAME || FILE_NAME.is_match(&name) || new_of {
                std::fs::remove_file(&file)?;
            }
        }
        if std::fs::read_dir(&f)?.next().is_none() {
            std::fs::remove_dir(&f)?;
        } else {
            self.ctx.log().write(&format!("texture pack: removed; other files in {} are kept", f.display()));
        }
        Ok(())
    }
}

/// A name EnumerateFiles(folder, "*.png") lists (without case on Windows).
fn png_name(name: &str) -> bool {
    if cfg!(windows) {
        paths::ends_with_ignore_case(name, ".png")
    } else {
        name.ends_with(".png")
    }
}

/// A file's SHA-256, lower-case hex.
fn sha256_of(file: &Path) -> std::io::Result<String> {
    let mut f = std::fs::File::open(file)?;
    let mut h = Sha256::new();
    let mut buf = vec![0u8; 1 << 20];
    loop {
        let n = f.read(&mut buf)?;
        if n == 0 {
            break;
        }
        h.update(&buf[..n]);
    }
    Ok(crate::randomizer::ootrr::hex(&h.finalize()))
}

/// The most a picture of the pack can be.
const MAX_PICTURE: u64 = 256 << 20;

/// A part's pictures into the folder, each through name.new then into place (a stop leaves no half picture).
fn unpack(zip: &Path, folder: &Path) -> anyhow::Result<()> {
    let mut z = zip::ZipArchive::new(std::fs::File::open(zip)?)?;
    for i in 0..z.len() {
        let mut e = z.by_index(i)?;
        let name = e.name().to_string();
        if name.ends_with('/') {
            continue;
        }
        if !FILE_NAME.is_match(&name) {
            return Err(InvalidDataError(format!("a file Evil HD's textures do not have: {name}")).into());
        }
        // (one picture is a few MB: an entry far larger is no picture of the pack's, whatever its name)
        if e.size() > MAX_PICTURE {
            return Err(InvalidDataError(format!("a file far larger than a texture: {name}")).into());
        }
        let dst = folder.join(&name);
        let mut tmp = dst.as_os_str().to_owned();
        tmp.push(".new");
        let tmp = PathBuf::from(tmp);
        let r = (|| -> anyhow::Result<()> {
            let mut out = std::fs::File::create(&tmp)?;
            // (no more than the entry says it holds, whatever its stream gives)
            let n = std::io::copy(&mut (&mut e).take(MAX_PICTURE + 1), &mut out)?;
            if n > MAX_PICTURE {
                return Err(InvalidDataError(format!("a file far larger than a texture: {name}")).into());
            }
            out.sync_all()?;
            Ok(())
        })();
        if let Err(err) = r {
            let _ = std::fs::remove_file(&tmp);
            return Err(err);
        }
        paths::move_over(&tmp, &dst)?;
    }
    Ok(())
}
