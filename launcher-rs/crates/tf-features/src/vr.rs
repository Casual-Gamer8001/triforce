//! ((Triforce, 12-06) The VR tab's version: the VR version of Triforce that ParchmentWolf and its contributors publish
//! (github.com/ParchmentWolf/triforce, branch vr-support, GPL-3.0 as Triforce is), whole and as they publish it, built from
//! the player's own game files beside the main game, in a folder of its own, and played from the VR tab. The owner: "it will
//! be a standalone version inside its own tab, dont leave things out, and make sure there is a button to check for updates".
//!
//!   vr\source\<commit>\           their source at that commit (GitHub's zip of it), with what the installed tools carry
//!                                  beside their own source (work\'s profiles, SDL2.dll): make_game.py runs from here with the
//!                                  tools' Python, compiler and libraries (BuildRequest source_root)
//!   vr\openxr\<version>\           Khronos's OpenXR loader (openxr_loader.dll), checked against its pinned SHA-256: their VR
//!                                  opens it beside the game at the start (gpu/vk/vk_xr.cpp), and a PC VR runtime's own
//!                                  loader is not always on the system
//!   downloads\vr\                  the downloads while they come
//!   <Games>\Triforce VR\           the VR game folder (VrGameFolder), built and updated with its own work folder (build-vr)
//!
//! Updates: GitHub's newest commit of the branch (its API, asked when the tab opens at most every 6 hours, or when Check for
//! updates is pressed), against the commit the folder was built from (VrSource). Update fetches that commit's source and
//! builds the folder again (make_game --update: the game files the folder keeps). The folder's triforce_env.txt turns the
//! game's own update offer off (HOOKSHOT_NO_UPDATE_CHECK=1): that one would build it again from the main tools' source.
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::time::Duration;

use anyhow::{bail, Result};
use serde_json::Value;
use sha2::{Digest, Sha256};
use tf_logic::cancel::{self, Cancel};
use tf_logic::game::Game;
use tf_logic::guard::download::{self, DownloadProgress, Downloader, HttpRequestError};
use tf_logic::paths;
use tf_logic::tools::Tools;
use tf_logic::TriforceContext;

/// The repository their VR version is published in.
pub const REPO: &str = "ParchmentWolf/triforce";
/// Its branch.
pub const BRANCH: &str = "vr-support";
/// Their page, for the tab's link.
pub const PAGE: &str = "https://github.com/ParchmentWolf/triforce/tree/vr-support";
const BRANCH_API: &str = "https://api.github.com/repos/ParchmentWolf/triforce/branches/vr-support";
const ZIP_URL: &str = "https://codeload.github.com/ParchmentWolf/triforce/zip/";
/// Khronos's OpenXR loader for Windows (the OpenXR SDK's release 1.1.61, the headers' version their source pins:
/// third_party/openxr/PROVENANCE.md), its NuGet package, checked against the SHA-256 GitHub gives for it: its version.
pub const LOADER_VERSION: &str = "1.1.61";
const LOADER_URL: &str = "https://github.com/KhronosGroup/OpenXR-SDK-Source/releases/download/release-1.1.61/OpenXR.Loader.1.1.61.nupkg";
const LOADER_SHA256: &str = "f9d5b5fee7038c470c6f80cf7bec1b802b55050c11d4f11179dae36c10082dae";
const LOADER_SIZE: i64 = 1_902_348;
/// The loader's file, beside the VR game's exe.
pub const LOADER_DLL: &str = "openxr_loader.dll";
/// The launcher's setting: the commit the VR folder was built from (sha|date|message).
pub const SETTING_SOURCE: &str = "VrSource";
/// The VR game folder.
pub const SETTING_FOLDER: &str = "VrGameFolder";
/// The newest commit last seen: when|sha|date|message.
pub const SETTING_LATEST: &str = "VrLatest";
/// What the tools carry beside their source that make_game reads from its own folder (the profiles; the libraries the
/// game folder gets), copied into each source folder
const FROM_TOOLS: &[&str] = &["work", "third_party/sdl2/SDL2.dll", "renhdrum.dll", "third_party/renhdrum/renhdrum.dll"];
/// The largest source zip taken (theirs is about 30 MB)
const MOST_ZIP: i64 = 400 << 20;
const STAMP: &str = ".triforce-vr";

/// A commit of the branch: its id, when it was made (ISO 8601) and its message's first line.
#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct VrSource {
    /// The commit's id (40 hex digits).
    pub sha: String,
    /// When it was made (ISO 8601).
    pub date: String,
    /// Its message's first line.
    pub message: String,
}

impl VrSource {
    /// The commit's first 7 characters.
    pub fn short(&self) -> &str {
        &self.sha[..self.sha.len().min(7)]
    }

    fn record(&self) -> String {
        let clean = |s: &str| s.replace(['|', '\n', '\r'], " ");
        format!("{}|{}|{}", clean(&self.sha), clean(&self.date), clean(&self.message))
    }

    fn parse(s: &str) -> Option<Self> {
        let mut p = s.splitn(3, '|');
        let sha = p.next()?.trim().to_string();
        if !good_sha(&sha) {
            return None;
        }
        Some(Self { sha, date: p.next().unwrap_or("").to_string(), message: p.next().unwrap_or("").to_string() })
    }

    /// A branch answer of GitHub's API (repos/<o>/<r>/branches/<b>): commit.sha, commit.commit.committer.date and its message.
    pub fn from_branch(json: &str) -> Result<Self> {
        let v: Value = serde_json::from_str(json)?;
        let c = &v["commit"];
        let sha = c["sha"].as_str().unwrap_or("").to_string();
        if !good_sha(&sha) {
            bail!("GitHub's answer names no commit of {BRANCH}.");
        }
        let date = c["commit"]["committer"]["date"].as_str().or_else(|| c["commit"]["author"]["date"].as_str()).unwrap_or("").to_string();
        let message = c["commit"]["message"].as_str().unwrap_or("").lines().next().unwrap_or("").to_string();
        Ok(Self { sha, date, message })
    }
}

/// A commit id: 40 hex digits (nothing else goes into a path or an address).
pub fn good_sha(s: &str) -> bool {
    s.len() == 40 && s.bytes().all(|b| b.is_ascii_hexdigit())
}

/// The VR version on this PC.
#[derive(Clone)]
pub struct Vr {
    ctx: TriforceContext,
    downloader: Arc<Downloader>,
}

impl Vr {
    /// The VR version of this context's install.
    pub fn new(ctx: &TriforceContext) -> Self {
        Self { ctx: ctx.clone(), downloader: Arc::new(Downloader::new(ctx)) }
    }

    /// <install>\vr.
    pub fn home(&self) -> PathBuf {
        self.ctx.home().join("vr")
    }

    /// The VR game folder: the setting, else "Triforce VR" beside the main game's folder (the same drive: the game files are
    /// hard links there, and the build's caches take as much room as the main game's), else beside its default folder.
    pub fn game_folder(&self) -> PathBuf {
        if let Some(f) = self.ctx.settings().get(SETTING_FOLDER).filter(|s| !s.trim().is_empty()) {
            return PathBuf::from(f);
        }
        if let Some(parent) = self.ctx.settings().game_folder().as_deref().map(Path::new).and_then(Path::parent) {
            return parent.join("Triforce VR");
        }
        self.ctx.default_game_folder().with_file_name("Triforce VR")
    }

    /// Another VR game folder kept.
    pub fn set_game_folder(&self, folder: &Path) -> Result<()> {
        self.ctx.settings().set(SETTING_FOLDER, &folder.to_string_lossy())
    }

    /// Its own work folder, beside the PC's build folder (make_game's lock and caches are a work folder's).
    pub fn work_folder(&self) -> PathBuf {
        let w = self.ctx.work_folder();
        let name = w.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_else(|| "build".into());
        w.with_file_name(format!("{name}-vr"))
    }

    /// The VR game's exe, when the folder has one.
    pub fn exe(&self) -> Option<PathBuf> {
        Game::new(&self.ctx).find_exe(Some(&self.game_folder()))
    }

    /// The commit the VR folder was built from, while it has a game.
    pub fn installed(&self) -> Option<VrSource> {
        self.exe()?;
        self.ctx.settings().get(SETTING_SOURCE).and_then(|s| VrSource::parse(&s))
    }

    /// The commit the VR folder now holds, kept.
    pub fn remember(&self, s: &VrSource) -> Result<()> {
        self.ctx.settings().set(SETTING_SOURCE, &s.record())
    }

    /// The newest commit last seen and when it was asked (RFC 3339), from the settings.
    pub fn latest_known(&self) -> Option<(VrSource, String)> {
        let rec = self.ctx.settings().get(SETTING_LATEST)?;
        let (when, rest) = rec.split_once('|')?;
        Some((VrSource::parse(rest)?, when.to_string()))
    }

    /// Whether the newest commit should be asked again (not in the last 6 hours).
    pub fn due(&self) -> bool {
        let Some((_, when)) = self.latest_known() else { return true };
        match chrono::DateTime::parse_from_rfc3339(&when) {
            Ok(t) => chrono::Utc::now().signed_duration_since(t.with_timezone(&chrono::Utc)) > chrono::Duration::hours(6),
            Err(_) => true,
        }
    }

    /// Asks GitHub for the branch's newest commit, and keeps the answer.
    pub fn check(&self, http: &ureq::Agent, cancel: &Cancel) -> Result<VrSource> {
        let text = github_text(&self.ctx, http, BRANCH_API, 1 << 20, cancel)?;
        let s = VrSource::from_branch(&text)?;
        let _ = self.ctx.settings().set(SETTING_LATEST, &format!("{}|{}", chrono::Utc::now().to_rfc3339(), s.record()));
        self.ctx.log().write(&format!("vr: {REPO} {BRANCH} is at {} ({})", s.short(), s.date));
        Ok(s)
    }

    /// A commit's source folder.
    pub fn source_folder(&self, sha: &str) -> PathBuf {
        self.home().join("source").join(sha)
    }

    /// The commit's source, downloaded and unpacked once (GitHub's zip of that commit, its top folder taken off), with what the
    /// tools carry beside their source copied in (again each time: the tools may have been updated since). progress: the
    /// download's bytes.
    pub fn fetch_source(&self, http: &ureq::Agent, s: &VrSource, progress: Option<&dyn Fn(DownloadProgress)>, cancel: &Cancel) -> Result<PathBuf> {
        if !good_sha(&s.sha) {
            bail!("Not a commit: {}.", s.sha);
        }
        let folder = self.source_folder(&s.sha);
        self.ctx.require(&folder)?;
        let whole = folder.join("nx2").join("make_game.py").is_file()
            && std::fs::read_to_string(folder.join(STAMP)).map(|t| t.trim() == s.sha).unwrap_or(false);
        if !whole {
            let file = self.ctx.downloads_folder().join("vr").join(format!("triforce-vr-{}.zip", s.sha));
            self.ctx.require(&file)?;
            self.downloader.to_file(http, &format!("{ZIP_URL}{}", s.sha), &file, 0, progress, cancel, MOST_ZIP)?;
            let temp = with_suffix(&folder, ".new");
            if temp.is_dir() {
                std::fs::remove_dir_all(&temp)?;
            }
            std::fs::create_dir_all(&temp)?;
            let r = unzip_stripped(&file, &temp, cancel).and_then(|()| {
                if !temp.join("nx2").join("make_game.py").is_file() {
                    bail!("Triforce VR's download holds no nx2/make_game.py: it is not a source Triforce can build.");
                }
                std::fs::write(temp.join("version.txt"), format!("vr-{}\n", &s.sha[..10]))?;
                std::fs::write(temp.join(STAMP), format!("{}\n", s.sha))?;
                if folder.is_dir() {
                    std::fs::remove_dir_all(&folder)?;
                }
                std::fs::rename(&temp, &folder)?;
                Ok(())
            });
            if let Err(e) = r {
                let _ = std::fs::remove_dir_all(&temp);
                return Err(e);
            }
            let _ = std::fs::remove_file(&file);
            self.ctx.log().write(&format!("vr: source {} unpacked in {}", s.short(), folder.display()));
        }
        let Some(tools) = Tools::new(&self.ctx).find() else {
            bail!("The Triforce tools are not here: start Triforce again to download them.");
        };
        for rel in FROM_TOOLS {
            let from = tools.root.join(rel);
            let to = folder.join(rel);
            if from.is_dir() {
                copy_tree(&from, &to)?;
            } else if from.is_file() {
                if let Some(p) = to.parent() {
                    std::fs::create_dir_all(p)?;
                }
                std::fs::copy(&from, &to)?;
            }
        }
        Ok(folder)
    }

    /// Khronos's OpenXR loader, downloaded once and checked: its openxr_loader.dll for desktop Windows (x64). A kept one
    /// that is the Store build (what this launcher took before 12-07) is thrown away and the right one downloaded.
    pub fn fetch_loader(&self, http: &ureq::Agent, progress: Option<&dyn Fn(DownloadProgress)>, cancel: &Cancel) -> Result<PathBuf> {
        let dll = self.home().join("openxr").join(LOADER_VERSION).join(LOADER_DLL);
        if dll.is_file() {
            if std::fs::read(&dll).is_ok_and(|b| is_desktop_loader(&b)) {
                return Ok(dll);
            }
            self.ctx.log().write(&format!("vr: the kept OpenXR loader {} is not the desktop build: downloaded again", dll.display()));
            std::fs::remove_file(&dll)?;
        }
        self.ctx.require(&dll)?;
        let file = self.ctx.downloads_folder().join("vr").join(format!("OpenXR.Loader.{LOADER_VERSION}.nupkg"));
        self.ctx.require(&file)?;
        self.downloader.to_file(http, LOADER_URL, &file, LOADER_SIZE, progress, cancel, 0)?;
        let hash = sha256_of(&file, cancel)?;
        if hash != LOADER_SHA256 {
            let _ = std::fs::remove_file(&file);
            bail!("The OpenXR loader's download is not the file Triforce expects (its SHA-256 is {hash}). It was deleted. Try again later.");
        }
        let mut z = zip::ZipArchive::new(std::fs::File::open(&file)?)?;
        let mut pick = None;
        for i in 0..z.len() {
            if is_desktop_x64_entry(z.by_index(i)?.name()) {
                pick = Some(i);
                break;
            }
        }
        let Some(i) = pick else { bail!("The OpenXR loader's package holds no desktop x64 openxr_loader.dll.") };
        let mut bytes = Vec::new();
        z.by_index(i)?.read_to_end(&mut bytes)?;
        if !is_desktop_loader(&bytes) {
            bail!("The OpenXR loader's package's x64 openxr_loader.dll is not a desktop Windows one.");
        }
        if let Some(p) = dll.parent() {
            std::fs::create_dir_all(p)?;
        }
        let temp = with_suffix(&dll, ".new");
        std::fs::write(&temp, &bytes)?;
        std::fs::rename(&temp, &dll)?;
        let _ = std::fs::remove_file(&file);
        self.ctx.log().write(&format!("vr: the OpenXR loader {LOADER_VERSION} is in {}", dll.display()));
        Ok(dll)
    }

    /// The loader beside the VR game's exe, and the folder's own switches: the game's update offer off (it would build the
    /// folder again from the main tools' source).
    pub fn finish_folder(&self, loader: &Path) -> Result<()> {
        let game = self.game_folder();
        std::fs::copy(loader, game.join(LOADER_DLL))?;
        set_line(&game.join("triforce_env.txt"), "HOOKSHOT_NO_UPDATE_CHECK", "1")?;
        Ok(())
    }

    /// The loader beside the VR game's exe is there and is the desktop build (one the game can open).
    pub fn loader_ok(&self) -> bool {
        std::fs::read(self.game_folder().join(LOADER_DLL)).is_ok_and(|b| is_desktop_loader(&b))
    }

    /// VR on for the next start: the game's options file's vr=1 (its 3D Style's Mode, a VR one), the rest as it is.
    pub fn vr_on(&self) -> Result<()> {
        set_line(&self.game_folder().join("triforce_options.ini"), "vr", "1")
    }

    /// Other commits' source folders removed (the one in use kept).
    pub fn tidy(&self, keep: &str) {
        let Ok(rd) = std::fs::read_dir(self.home().join("source")) else { return };
        for e in rd.flatten() {
            let name = e.file_name().to_string_lossy().into_owned();
            if name != keep && e.path().is_dir() {
                let _ = std::fs::remove_dir_all(e.path());
            }
        }
    }
}

fn with_suffix(p: &Path, suffix: &str) -> PathBuf {
    let mut s = p.as_os_str().to_owned();
    s.push(suffix);
    PathBuf::from(s)
}

/// A file's lines with name=value set (replaced where the name is, else added at the end), the rest as it is.
fn set_line(file: &Path, name: &str, value: &str) -> Result<()> {
    let text = std::fs::read_to_string(file).unwrap_or_default();
    let mut found = false;
    let mut out = String::new();
    for line in text.lines() {
        let key = line.split('=').next().unwrap_or("").trim();
        if key.eq_ignore_ascii_case(name) && line.contains('=') {
            if !found {
                out.push_str(&format!("{name}={value}{}", paths::NEWLINE));
            }
            found = true;
        } else {
            out.push_str(line);
            out.push_str(paths::NEWLINE);
        }
    }
    if !found {
        out.push_str(&format!("{name}={value}{}", paths::NEWLINE));
    }
    if let Some(p) = file.parent() {
        std::fs::create_dir_all(p)?;
    }
    std::fs::write(file, out)?;
    Ok(())
}

/// A zip unpacked into folder with its one top folder taken off (GitHub's "<repo>-<commit>/"). Each entry's path is the zip
/// crate's enclosed_name (nothing outside the folder, no absolute path); links are not made.
fn unzip_stripped(file: &Path, folder: &Path, cancel: &Cancel) -> Result<()> {
    let mut z = zip::ZipArchive::new(std::fs::File::open(file)?)?;
    for i in 0..z.len() {
        cancel.check()?;
        let mut e = z.by_index(i)?;
        let Some(path) = e.enclosed_name() else { continue };
        let mut parts = path.components();
        parts.next();   // (the top folder)
        let rest = parts.as_path();
        if rest.as_os_str().is_empty() {
            continue;
        }
        let to = folder.join(rest);
        if e.is_dir() {
            std::fs::create_dir_all(&to)?;
            continue;
        }
        if e.is_symlink() {
            continue;
        }
        if let Some(p) = to.parent() {
            std::fs::create_dir_all(p)?;
        }
        let mut out = std::fs::File::create(&to)?;
        std::io::copy(&mut e, &mut out)?;
        out.flush()?;
    }
    Ok(())
}

fn copy_tree(from: &Path, to: &Path) -> Result<()> {
    std::fs::create_dir_all(to)?;
    for e in std::fs::read_dir(from)? {
        let e = e?;
        let target = to.join(e.file_name());
        if e.file_type()?.is_dir() {
            copy_tree(&e.path(), &target)?;
        } else {
            std::fs::copy(e.path(), &target)?;
        }
    }
    Ok(())
}

/// The package's entry for desktop Windows x64: native/x64/release/bin/openxr_loader.dll. Not native/x64_uwp/...: that one is
/// for Store apps (it needs VCRUNTIME140_APP.dll, which only Store apps have), so the game cannot open it.
fn is_desktop_x64_entry(name: &str) -> bool {
    let name = name.replace('\\', "/").to_ascii_lowercase();
    let parts: Vec<&str> = name.split('/').collect();
    parts.last() == Some(&"openxr_loader.dll") && parts.contains(&"x64") && parts.contains(&"release") && !name.contains("uwp")
}

/// An x64 Windows DLL that needs none of the Store apps' runtime (VCRUNTIME140_APP.dll, MSVCP140_APP.dll).
fn is_desktop_loader(bytes: &[u8]) -> bool {
    let at = bytes.get(0x3c..0x40).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]) as usize);
    let x64 = at.and_then(|p| bytes.get(p..p.checked_add(6)?)).is_some_and(|h| h[..4] == *b"PE\0\0" && h[4..6] == [0x64, 0x86]);
    let store = b"140_app.dll";
    x64 && !bytes.windows(store.len()).any(|w| w.eq_ignore_ascii_case(store))
}

fn sha256_of(file: &Path, cancel: &Cancel) -> Result<String> {
    let mut f = std::fs::File::open(file)?;
    let mut h = Sha256::new();
    let mut buf = vec![0u8; 1 << 16];
    loop {
        cancel.check()?;
        let n = f.read(&mut buf)?;
        if n == 0 {
            break;
        }
        h.update(&buf[..n]);
    }
    Ok(h.finalize().iter().map(|b| format!("{b:02x}")).collect())
}

/// A text answer from GitHub's API (https only; 20 seconds for the whole answer or the caller's Stop), in plain words when it
/// does not come: its rate limit, not found, offline.
fn github_text(ctx: &TriforceContext, http: &ureq::Agent, url: &str, max: usize, cancel: &Cancel) -> Result<String> {
    if !paths::starts_with_ignore_case(url, "https://") && !(ctx.test_root().is_some() && url.starts_with("http://127.0.0.1")) {
        bail!("Not asked: {url} is not https.");
    }
    let ask = Cancel::new();
    let _linked = cancel.register({
        let ask = ask.clone();
        move || ask.cancel()
    });
    let timed_out = Arc::new(AtomicBool::new(false));
    {
        let (ask, timed_out) = (ask.clone(), timed_out.clone());
        std::thread::spawn(move || {
            if !ask.sleep(Duration::from_secs(20)) {
                timed_out.store(true, Ordering::SeqCst);
                ask.cancel();
            }
        });
    }
    let r = (|| -> Result<String> {
        let response = download::get(http, url, &[("Accept", "application/vnd.github+json")], &ask, None)?;
        let code = response.status().as_u16();
        if code == 403 || code == 429 {
            bail!("GitHub turned the question away for now (its limit of questions an hour). Try again in an hour.");
        }
        if code == 404 {
            bail!("GitHub has no {REPO} {BRANCH} any more (it answered 404).");
        }
        if !response.status().is_success() {
            bail!("GitHub answered {code} when asked about Triforce VR. Try again later.");
        }
        download::text(response, max, &ask)
    })();
    ask.cancel();
    match r {
        Ok(t) => Ok(t),
        Err(e) if cancel::is_cancelled(&e) && timed_out.load(Ordering::SeqCst) && !cancel.is_cancelled() => {
            bail!("GitHub did not answer within 20 seconds. Try again later.")
        }
        Err(e) => match e.downcast_ref::<HttpRequestError>() {
            Some(h) => bail!("Triforce could not reach GitHub: are you online? ({})", h.message),
            None => Err(e),
        },
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn branch_answer_read() {
        let json = r#"{"name":"vr-support","commit":{"sha":"97710a14905b9f147e21b7ac4f3189fba05ddc2b","commit":{"message":"Merge pull request #29\n\nmore","committer":{"date":"2026-12-06T17:48:47Z"}}}}"#;
        let s = VrSource::from_branch(json).unwrap();
        assert_eq!(s.sha, "97710a14905b9f147e21b7ac4f3189fba05ddc2b");
        assert_eq!(s.date, "2026-12-06T17:48:47Z");
        assert_eq!(s.message, "Merge pull request #29");
        assert_eq!(s.short(), "97710a1");
        assert_eq!(VrSource::parse(&s.record()), Some(s));
        assert!(VrSource::from_branch(r#"{"commit":{"sha":"../../x"}}"#).is_err());
    }

    #[test]
    fn shas_only() {
        assert!(good_sha("97710a14905b9f147e21b7ac4f3189fba05ddc2b"));
        assert!(!good_sha("97710a1"));
        assert!(!good_sha("97710a14905b9f147e21b7ac4f3189fba05ddc2/"));
    }

    #[test]
    fn loader_entry_is_the_desktop_one() {
        assert!(is_desktop_x64_entry("native/x64/release/bin/openxr_loader.dll"));
        assert!(is_desktop_x64_entry("native\\x64\\release\\bin\\openxr_loader.dll"));
        assert!(!is_desktop_x64_entry("native/x64_uwp/release/bin/openxr_loader.dll"));
        assert!(!is_desktop_x64_entry("native/Win32/release/bin/openxr_loader.dll"));
        assert!(!is_desktop_x64_entry("native/arm64/release/bin/openxr_loader.dll"));
        assert!(!is_desktop_x64_entry("native/x64/release/lib/openxr_loader.lib"));
    }

    #[test]
    fn store_loader_refused() {
        let mut pe = vec![0u8; 0x200];
        pe[0..2].copy_from_slice(b"MZ");
        pe[0x3c..0x40].copy_from_slice(&0x80u32.to_le_bytes());
        pe[0x80..0x84].copy_from_slice(b"PE\0\0");
        pe[0x84..0x86].copy_from_slice(&0x8664u16.to_le_bytes());
        let mut desktop = pe.clone();
        desktop.extend_from_slice(b"VCRUNTIME140.dll\0MSVCP140.dll\0");
        assert!(is_desktop_loader(&desktop));
        let mut store = pe.clone();
        store.extend_from_slice(b"MSVCP140_APP.dll\0VCRUNTIME140_APP.dll\0");
        assert!(!is_desktop_loader(&store));
        let mut x86 = desktop.clone();
        x86[0x84..0x86].copy_from_slice(&0x014cu16.to_le_bytes());
        assert!(!is_desktop_loader(&x86));
        assert!(!is_desktop_loader(b"MZ"));
    }

    #[test]
    fn lines_set() {
        let dir = std::env::temp_dir().join(format!("tf-vr-lines-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let f = dir.join("triforce_options.ini");
        std::fs::write(&f, "fullscreen=1\nvr=0\nhdr=2\n").unwrap();
        set_line(&f, "vr", "1").unwrap();
        let t = std::fs::read_to_string(&f).unwrap();
        assert!(t.contains("vr=1") && !t.contains("vr=0") && t.contains("fullscreen=1") && t.contains("hdr=2"));
        let g = dir.join("triforce_env.txt");
        set_line(&g, "HOOKSHOT_NO_UPDATE_CHECK", "1").unwrap();
        assert!(std::fs::read_to_string(&g).unwrap().contains("HOOKSHOT_NO_UPDATE_CHECK=1"));
        let _ = std::fs::remove_dir_all(&dir);
    }
}
