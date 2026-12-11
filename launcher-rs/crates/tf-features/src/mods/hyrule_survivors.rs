//! ((Triforce, 12-07) Hyrule Survivors, "The Village and the Temple": a fan-made expansion for Ocarina of Time by **Hyraald**
//! (GameBanana: https://gamebanana.com/mods/743269, source: https://github.com/raald/hyrule-survivors). Two new Threads of
//! Time quests through Kakariko Village and Lake Hylia, the Temple of Light, playable Sheik and Zelda. All of it is Hyraald's
//! work; Triforce only fetches it and lets the player switch it on. The owner: "add it to our launcher as a toggle people can
//! turn on to play in the main game, also i'd like it to be able to be updated. Make sure to give credit though before they
//! even download, and credit inside our source".
//!
//! Hyraald publishes it under CC BY-NC-ND 4.0, and his GameBanana permissions allow anyone to download and install it but ask
//! first for redistributing or changing it. So Triforce carries none of it and changes none of it: when a player asks (after
//! the Mods page's sheet has named Hyraald, his page and his license), the launcher downloads Hyraald's own installer from his
//! GameBanana page, as he publishes it, and runs it in its documented way on that player's PC:
//!     install.py --romfs <game>\romfs --output-dir <mods>\.making-hs-<id> --output-name HylianSurvivors
//! His installer builds the mod from the player's own game files (about 5 minutes): no game file is downloaded from anywhere.
//! The python.org runtime and the Python packages it needs are fetched the way his own Windows setup fetches them: the same
//! Python version (embeddable, its SHA-256 pinned here), the package versions his requirements.txt pins, each wheel checked
//! against the SHA-256 PyPI gives for it.
//!
//!   <install>\hyrule-survivors\python-<version>-<pins>\   the embeddable Python and his packages (Lib\site-packages)
//!   <install>\hyrule-survivors\installer\<file id>\       his installer's install-scripts folder, unpacked
//!   <install>\hyrule-survivors\logs\                      his installer's log of each build
//!   <install>\downloads\hyrule-survivors\                 the downloads while they come
//!   <game>\mods\.making-hs-<id>\                          a build under way (the game and the Mods page skip dot folders)
//!   <game>\mods\NN-Hyrule Survivors\                      the mod: romfs, his mod.json, README.md, preview.jpg, and
//!                                                         triforce_mod.json (gamebanana_id 743269, the file and version)
//!
//! On and off, the order, Remove: the Mods page's own (a "-" in front switches the folder off). Updates: GameBanana's newest
//! file of his Python installer (asked when the Mods page opens, at most every 6 hours, or on Check for updates) against the
//! one the folder was built from. Update builds it again; the folder keeps its place and its on/off, and the one before goes
//! to mods\.removed as any mod's update does. Windows for now: on Linux the page points to Hyraald's own installers.
use std::io::{BufRead, BufReader, Read, Write};
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::mpsc;
use std::time::{Duration, Instant};

use anyhow::{bail, Result};
use serde_json::{Map, Value};
use sha2::{Digest, Sha256};
use tf_logic::cancel::{Cancel, Cancelled};
use tf_logic::guard::download::{self, DownloadProgress, Downloader, HttpRequestError};
use tf_logic::mods::mod_manager::{self, ModManager};
use tf_logic::mods::mods::{self, Mod, ModsException};
use tf_logic::paths;
use tf_logic::TriforceContext;

use super::game_banana::{GbFile, GbMod};
use super::game_banana_installer::GameBananaInstaller;
use crate::json::{self, Escape};

/// GameBanana's id of Hyraald's mod.
pub const GB_ID: i32 = 743269;
/// Its name, as the Mods page and its folder say it.
pub const NAME: &str = "Hyrule Survivors";
/// Its subtitle.
pub const SUBTITLE: &str = "The Village and the Temple";
/// Who made it.
pub const AUTHOR: &str = "Hyraald";
/// His page for it: downloads, screenshots, updates, his guide.
pub const PAGE: &str = "https://gamebanana.com/mods/743269";
/// His source for it.
pub const SOURCE: &str = "https://github.com/raald/hyrule-survivors";
/// His license.
pub const LICENSE: &str = "CC BY-NC-ND 4.0";
/// The license's own page.
pub const LICENSE_PAGE: &str = "https://creativecommons.org/licenses/by-nc-nd/4.0/";
/// The launcher's setting: the newest file last seen (when|file id|date|bytes|version|name|url|picture).
pub const SETTING_LATEST: &str = "HyruleSurvivorsLatest";
/// A build's folder in the mods folder, before it is put in place.
pub const MAKING: &str = ".making-hs-";
/// The launcher's own folder for it (beside tools: tf_logic::install::OWN_FOLDERS).
pub const FOLDER: &str = tf_logic::install::HYRULE_SURVIVORS_FOLDER;
/// What his installer names its folder when it builds into a folder of ours.
const OUTPUT_NAME: &str = "HylianSurvivors";
const PROFILE_API: &str =
    "https://gamebanana.com/apiv11/Mod/743269?_csvProperties=_sName,_sVersion,_aFiles,_aPreviewMedia,_tsDateUpdated";
/// The Python his Windows setup bundles (installers/build_windows.py), python.org's embeddable zip, and its SHA-256.
const PY_VERSION: &str = "3.13.16";
const PY_TAG: &str = "cp313";
const PY_PTH: &str = "python313._pth";
const PY_URL: &str = "https://www.python.org/ftp/python/3.13.16/python-3.13.16-embed-amd64.zip";
const PY_SHA256: &str = "97dae5274cc54867065e8d5a3226e48c35017ed332a0fdb0e27d5b5821961297";
/// The files his installer checks the game's romfs for (install.py REQUIRED_ROMFS and its two stock event flows).
const ROMFS_NEEDS: [&str; 5] = [
    "Pack/ZsDic.pack.zs",
    "GameData/GameDataList.Product.110.byml.zs",
    "RSDB/ActorInfo.Product.111.rstbl.byml.zs",
    "RSDB/GameActorInfo.Product.111.rstbl.byml.zs",
    "System/Resource/ResourceSizeTable.Product.111.Nin_Ounce_NVN2.rsizetable.zs",
];
const EVENTS_NEEDED: [&str; 2] = ["WarpEvent", "Dm_SY_Ocarina"];
/// The room a build needs in the mods folder (the mod is about 45 MB; its build's work beside it) and in the launcher's folder (Python).
pub const ROOM: i64 = 400 << 20;
const HOME_ROOM: i64 = 200 << 20;
/// The largest download taken: his installer (about 1.3 MB), Python (about 11 MB), a wheel.
const MOST_DOWNLOAD: i64 = 128 << 20;
/// The most a zip may unpack to.
const MOST_UNPACKED: u64 = 512 << 20;
const STAMP: &str = ".triforce-hs";
/// What his installer says while it builds, as the page may show it (anything else: "Building").
const STEPS: [&str; 7] = [
    "Preparing files for the mod",
    "Preparing character and dialogue assets",
    "Building quests and encounters",
    "Assembling mod files",
    "Verifying and saving mod files",
    "Mod built and verified",
    "Removing temporary RomFS",
];

/// A file of his on GameBanana: the Python installer the launcher runs.
#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct HsRelease {
    /// GameBanana's id of the file.
    pub file_id: i32,
    /// Its name.
    pub file: String,
    /// When it was added (Unix time).
    pub added: i64,
    /// Its size.
    pub bytes: i64,
    /// The version it says (2.3.4).
    pub version: String,
    /// Its download link (https).
    pub url: String,
    /// The mod's first picture (https), when it has one.
    pub picture: Option<String>,
}

impl HsRelease {
    fn record(&self) -> String {
        let clean = |s: &str| s.replace(['|', '\n', '\r'], " ");
        format!(
            "{}|{}|{}|{}|{}|{}|{}",
            self.file_id,
            self.added,
            self.bytes,
            clean(&self.version),
            clean(&self.file),
            clean(&self.url),
            clean(self.picture.as_deref().unwrap_or(""))
        )
    }

    fn parse(s: &str) -> Option<Self> {
        let p: Vec<&str> = s.splitn(7, '|').collect();
        if p.len() < 6 {
            return None;
        }
        let url = p[5].trim().to_string();
        if !url.starts_with("https://") {
            return None;
        }
        Some(Self {
            file_id: p[0].trim().parse().ok()?,
            added: p[1].trim().parse().ok()?,
            bytes: p[2].trim().parse().unwrap_or(0),
            version: p[3].trim().to_string(),
            file: p[4].trim().to_string(),
            url,
            picture: p.get(6).map(|s| s.trim().to_string()).filter(|s| s.starts_with("https://")),
        })
    }

    /// The card GameBanana's install code takes it as.
    pub fn card(&self) -> GbMod {
        GbMod {
            id: GB_ID,
            wip: false,
            name: NAME.into(),
            author: AUTHOR.into(),
            category: String::new(),
            page: Some(PAGE.into()),
            likes: 0,
            views: 0,
            updated: self.added,
            thumb_url: self.picture.clone(),
        }
    }

    /// The file GameBanana's install code takes it as.
    pub fn gb_file(&self) -> GbFile {
        GbFile {
            id: self.file_id,
            name: self.file.clone(),
            description: String::new(),
            url: self.url.clone(),
            bytes: self.bytes,
            added: self.added,
        }
    }
}

/// The mod as it is in a game folder: its folders (one normally), its version and file.
#[derive(Debug, Clone)]
pub struct HsInstalled {
    /// Its folders in the mods folder (the top level, where it is put).
    pub folders: Vec<PathBuf>,
    /// On (any of its folders).
    pub on: bool,
    /// The version it was built from, when its json says.
    pub version: String,
    /// GameBanana's id of the file it was built from.
    pub file_id: i32,
    /// That file's date.
    pub file_date: i64,
}

/// One line of the installer's progress, for the page.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct HsStep {
    /// What it does now.
    pub text: String,
    /// Seconds since the build began.
    pub seconds: u64,
}

/// Hyrule Survivors on this PC.
pub struct HyruleSurvivors {
    ctx: TriforceContext,
    downloader: Downloader,
}

impl HyruleSurvivors {
    /// Hyrule Survivors of this context's install.
    pub fn new(ctx: &TriforceContext) -> Self {
        Self { ctx: ctx.clone(), downloader: Downloader::new(ctx) }
    }

    /// <install>\hyrule-survivors.
    pub fn home(&self) -> PathBuf {
        self.ctx.home().join(FOLDER)
    }

    /// Whether the launcher builds it on this system (Windows: his installer's Python is python.org's embeddable one).
    pub fn supported(&self) -> bool {
        cfg!(windows)
    }

    // ---------------- what is there ----------------

    /// The mod in this game folder, when it is there: the mods folder's own folders whose triforce_mod.json names GameBanana's id
    /// of it (its top level only, where it is put: the Play page asks often, and reads no mod's files for it).
    pub fn installed(&self, game: &Path) -> Option<HsInstalled> {
        let mut folders: Vec<PathBuf> = std::fs::read_dir(mods::folder_of(game))
            .ok()?
            .flatten()
            .filter(|e| e.file_type().is_ok_and(|t| t.is_dir()) && !e.file_name().to_string_lossy().starts_with('.'))
            .map(|e| e.path())
            .filter(|d| folder_is_it(d))
            .collect();
        folders.sort();
        let first = folders.first()?;
        let raw = read_object(&first.join("triforce_mod.json")).unwrap_or_default();
        let text = |k: &str| raw.get(k).and_then(Value::as_str).unwrap_or("").to_string();
        let num = |k: &str| raw.get(k).and_then(Value::as_i64).unwrap_or(0);
        Some(HsInstalled {
            on: folders.iter().any(|f| !mods::parse(&paths::file_name(f)).0),
            version: text("version"),
            file_id: num("gamebanana_file") as i32,
            file_date: num("file_date"),
            folders,
        })
    }

    /// Its folders as the Mods page's manager knows them (to switch or remove them).
    pub fn mods_of(&self, game: &Path) -> Vec<Mod> {
        ModManager::new(&self.ctx).list_game(game, true).into_iter().filter(is_it).collect()
    }

    /// Whether a newer file of his installer is there than the one this build came from.
    pub fn update_for(installed: &HsInstalled, latest: &HsRelease) -> bool {
        latest.file_id != 0 && latest.file_id != installed.file_id && latest.added > installed.file_date
    }

    /// What a build left in the mods folder when it was stopped (.making-hs-*): never a folder the game reads.
    pub fn left_overs(&self, mods_dir: &Path) {
        if !self.ctx.allowed(mods_dir) {
            return;
        }
        let Ok(list) = std::fs::read_dir(mods_dir) else { return };
        for d in list.flatten() {
            if !d.file_name().to_string_lossy().starts_with(MAKING) {
                continue;
            }
            match std::fs::remove_dir_all(d.path()) {
                Ok(()) => self.ctx.log().write(&format!("hyrule survivors: a stopped build's {} taken away", d.path().display())),
                Err(e) => self.ctx.log().write(&format!("hyrule survivors: {} could not be taken away: {e}", d.path().display())),
            }
        }
    }

    // ---------------- GameBanana: the newest file ----------------

    /// The newest file last seen and when it was asked (RFC 3339), from the settings.
    pub fn latest_known(&self) -> Option<(HsRelease, String)> {
        let rec = self.ctx.settings().get(SETTING_LATEST)?;
        let (when, rest) = rec.split_once('|')?;
        Some((HsRelease::parse(rest)?, when.to_string()))
    }

    /// Whether GameBanana should be asked again (not in the last 6 hours).
    pub fn due(&self) -> bool {
        let Some((_, when)) = self.latest_known() else { return true };
        match chrono::DateTime::parse_from_rfc3339(&when) {
            Ok(t) => chrono::Utc::now().signed_duration_since(t.with_timezone(&chrono::Utc)) > chrono::Duration::hours(6),
            Err(_) => true,
        }
    }

    /// Asks GameBanana for the mod's files, and keeps the newest Python installer.
    pub fn check(&self, http: &ureq::Agent, cancel: &Cancel) -> Result<HsRelease> {
        let r = download::get(http, PROFILE_API, &[], cancel, Some(Duration::from_secs(20)))?;
        let code = r.status().as_u16();
        if !r.status().is_success() {
            return Err(HttpRequestError { status: Some(code), message: format!("GameBanana answered {code}") }.into());
        }
        let doc: Value = serde_json::from_str(&download::text(r, 8 << 20, cancel)?)?;
        let rel = Self::pick(&doc)?;
        let _ = self.ctx.settings().set(SETTING_LATEST, &format!("{}|{}", chrono::Utc::now().to_rfc3339(), rel.record()));
        self.ctx.log().write(&format!("hyrule survivors: GameBanana's newest is {} ({}, file {})", rel.version, rel.file, rel.file_id));
        Ok(rel)
    }

    /// His newest Python installer among a GameBanana answer's files: a .zip whose name says python, not his Windows exe or the
    /// Linux and Mac ones; the newest by date.
    pub fn pick(doc: &Value) -> Result<HsRelease> {
        let picture = doc
            .get("_aPreviewMedia")
            .and_then(|m| m.get("_aImages"))
            .and_then(Value::as_array)
            .and_then(|a| a.first())
            .and_then(|i| {
                let base = i.get("_sBaseUrl")?.as_str()?;
                let file = i.get("_sFile530").and_then(Value::as_str).filter(|s| !s.is_empty()).or(i.get("_sFile")?.as_str())?;
                Some(format!("{base}/{file}"))
            })
            .filter(|u| u.starts_with("https://"));
        let files = doc.get("_aFiles").and_then(Value::as_array).cloned().unwrap_or_default();
        let mut best: Option<HsRelease> = None;
        for f in &files {
            let name = f.get("_sFile").and_then(Value::as_str).unwrap_or("");
            let low = name.to_ascii_lowercase();
            if !low.ends_with(".zip") || !low.contains("python") || ["exe", "linux", "mac"].iter().any(|w| low.contains(w)) {
                continue;
            }
            let url = f.get("_sDownloadUrl").and_then(Value::as_str).unwrap_or("");
            if !url.starts_with("https://") {
                continue;
            }
            let added = f.get("_tsDateAdded").and_then(Value::as_i64).unwrap_or(0);
            let mut version = f.get("_sVersion").and_then(Value::as_str).unwrap_or("").trim().to_string();
            for end in [".py", ".python"] {
                if let Some(v) = version.strip_suffix(end) {
                    version = v.to_string();
                }
            }
            let rel = HsRelease {
                file_id: f.get("_idRow").and_then(Value::as_i64).unwrap_or(0) as i32,
                file: name.to_string(),
                added,
                bytes: f.get("_nFilesize").and_then(Value::as_i64).unwrap_or(0),
                version,
                url: url.to_string(),
                picture: picture.clone(),
            };
            if best.as_ref().is_none_or(|b| rel.added > b.added) {
                best = Some(rel);
            }
        }
        match best {
            Some(mut b) => {
                if b.version.is_empty() {
                    b.version = doc.get("_sVersion").and_then(Value::as_str).unwrap_or("").to_string();
                }
                Ok(b)
            }
            None => bail!("Hyraald's GameBanana page lists no Python installer for {NAME} right now."),
        }
    }

    // ---------------- building it ----------------

    /// Downloads his installer (when this file is not here yet), gets Python ready, and builds the mod from the game's romfs into
    /// the mods folder, where it takes the place of the version before (kept in mods\.removed) with its order and on/off. say:
    /// what it does now, for the page. Returns the sentence the page shows.
    pub fn build(&self, http: &ureq::Agent, game: &Path, rel: &HsRelease, say: &dyn Fn(HsStep), cancel: &Cancel) -> Result<String> {
        let started = Instant::now();
        let tell = |t: &str| say(HsStep { text: t.to_string(), seconds: started.elapsed().as_secs() });
        if !self.supported() {
            bail!("{NAME} is built by the launcher on Windows for now. On Linux, Hyraald's page has his own installers.");
        }
        let romfs = game.join("romfs");
        if let Some(missing) = Self::romfs_missing(&romfs) {
            return Err(ModsException(format!(
                "Your game folder's romfs has no {missing}, which {NAME} is built from. Build the game again first (Settings, Repair)."
            ))
            .into());
        }
        let manager = ModManager::new(&self.ctx);
        if (manager.game_runs)(game) {
            return Err(ModsException("Close the game first: it reads its mods when it starts.".into()).into());
        }
        let mods_dir = mods::folder_of(game);
        self.ctx.require(&mods_dir)?;
        std::fs::create_dir_all(&mods_dir)?;
        if let Some(room) = self.ctx.space_problem(NAME, ROOM, &mods_dir) {
            return Err(ModsException(room).into());
        }
        let home = self.home();
        self.ctx.require(&home)?;
        std::fs::create_dir_all(&home)?;
        if let Some(room) = self.ctx.space_problem(NAME, HOME_ROOM, &home) {
            return Err(ModsException(room).into());
        }
        self.left_overs(&mods_dir);

        tell(&format!("Downloading Hyraald's installer ({})", rel.version));
        let scripts = self.fetch_installer(http, rel, cancel)?;
        let pins = pins_of(&scripts.join("requirements.txt"))?;
        tell("Getting Python ready");
        let python = self.runtime(http, &pins, cancel)?;
        cancel.check()?;

        let staging = mods_dir.join(format!("{MAKING}{}", &uuid::Uuid::new_v4().simple().to_string()[..10]));
        let logs = home.join("logs");
        std::fs::create_dir_all(&logs)?;
        let log = logs.join(format!("build-{}.log", chrono::Local::now().format("%Y%m%d-%H%M%S")));
        let r = (|| -> Result<String> {
            std::fs::create_dir_all(&staging)?;
            tell("Building it from your game files");
            self.run_installer(&python, &scripts, &romfs, &staging, &log, &|t| tell(t), cancel)?;
            let built = staging.join(OUTPUT_NAME);
            if !built.join("romfs").is_dir() || std::fs::read_dir(built.join("romfs"))?.next().is_none() {
                bail!("Hyraald's installer finished, but it wrote no game files. Its log: {}", log.display());
            }
            cancel.check()?;
            tell("Putting it in your mods folder");
            let (_, placed) = GameBananaInstaller::new(&self.ctx, Some(manager)).place_built(&rel.card(), &rel.gb_file(), game, &staging)?;
            for p in &placed {
                Self::stamp(p, rel)?;
            }
            let on = placed.first().is_some_and(|p| !mods::parse(&paths::file_name(p)).0);
            self.ctx.log().write(&format!(
                "hyrule survivors: {} built from {} into {} in {} s",
                rel.version,
                romfs.display(),
                placed.first().map(|p| p.display().to_string()).unwrap_or_default(),
                started.elapsed().as_secs()
            ));
            Ok(format!(
                "<b>{NAME}</b> {} is built from your game files and {}. It is Hyraald's work: thank him on his GameBanana page.",
                rel.version,
                if on { "on: start the game to play it" } else { "kept off, as the one before was: turn it on to play it" }
            ))
        })();
        if staging.is_dir() {
            if let Err(e) = std::fs::remove_dir_all(&staging) {
                self.ctx.log().write(&format!("hyrule survivors: {} left (the game does not read it): {e}", staging.display()));
            }
        }
        r
    }

    /// The first file his installer needs that the romfs does not have.
    pub fn romfs_missing(romfs: &Path) -> Option<String> {
        for f in ROMFS_NEEDS {
            if !romfs.join(f).is_file() {
                return Some(f.to_string());
            }
        }
        for e in EVENTS_NEEDED {
            let flows = romfs.join("Event").join("EventFlow");
            if !flows.join(format!("{e}.bfevfl.zs")).is_file() && !flows.join(format!("{e}.bfevfl")).is_file() {
                return Some(format!("Event/EventFlow/{e}.bfevfl.zs"));
            }
        }
        None
    }

    /// The json beside the mod with what the update check and the credit read: the version, GameBanana's file, his source, the
    /// license, and that it was built here.
    fn stamp(folder: &Path, rel: &HsRelease) -> Result<()> {
        let file = folder.join("triforce_mod.json");
        let mut o = read_object(&file).unwrap_or_default();
        o.insert("name".into(), NAME.into());
        o.insert("author".into(), AUTHOR.into());
        o.insert("version".into(), rel.version.clone().into());
        o.insert("gamebanana_file".into(), rel.file_id.into());
        o.insert("source".into(), SOURCE.into());
        o.insert("license".into(), LICENSE.into());
        o.insert("built_from".into(), "this PC's own game files, by Hyraald's installer".into());
        std::fs::write(&file, json::write(&Value::Object(o), true, Escape::Default) + "\n")?;
        Ok(())
    }

    /// His installer's install-scripts folder for this file: downloaded from GameBanana and unpacked once.
    fn fetch_installer(&self, http: &ureq::Agent, rel: &HsRelease, cancel: &Cancel) -> Result<PathBuf> {
        let dir = self.home().join("installer").join(rel.file_id.to_string());
        if dir.join("install.py").is_file() && std::fs::read_to_string(dir.join(STAMP)).is_ok_and(|t| t.trim() == rel.file) {
            return Ok(dir);
        }
        let downloads = self.ctx.downloads_folder().join(FOLDER);
        std::fs::create_dir_all(&downloads)?;
        let zip_file = downloads.join(GameBananaInstaller::safe_name(if rel.file.is_empty() { "installer.zip" } else { &rel.file }));
        self.ctx.require(&zip_file)?;
        self.downloader.to_file(http, &rel.url, &zip_file, 0, None::<&dyn Fn(DownloadProgress)>, cancel, MOST_DOWNLOAD)?;
        let temp = with_suffix(&dir, ".new");
        let _ = std::fs::remove_dir_all(&temp);
        std::fs::create_dir_all(&temp)?;
        let r = (|| -> Result<()> {
            unzip(&zip_file, &temp, cancel)?;
            let Some(scripts) = find_scripts(&temp, 0) else {
                bail!("Hyraald's download holds no install.py beside a requirements.txt and mod-source: it may have changed shape. Nothing was installed.");
            };
            std::fs::write(scripts.join(STAMP), format!("{}\n", rel.file))?;
            if dir.is_dir() {
                std::fs::remove_dir_all(&dir)?;
            }
            if let Some(p) = dir.parent() {
                std::fs::create_dir_all(p)?;
            }
            std::fs::rename(&scripts, &dir)?;
            Ok(())
        })();
        let _ = std::fs::remove_dir_all(&temp);
        let _ = std::fs::remove_file(&zip_file);
        r?;
        self.ctx.log().write(&format!("hyrule survivors: installer {} ({}) unpacked in {}", rel.file, rel.version, dir.display()));
        // (the installers of older files go: the folder of this one is what a build runs)
        if let Ok(list) = std::fs::read_dir(self.home().join("installer")) {
            for d in list.flatten() {
                if d.path() != dir {
                    let _ = std::fs::remove_dir_all(d.path());
                }
            }
        }
        Ok(dir)
    }

    /// python.org's embeddable Python with his pinned packages: made once for a set of pins, checked against the SHA-256s.
    fn runtime(&self, http: &ureq::Agent, pins: &[(String, String)], cancel: &Cancel) -> Result<PathBuf> {
        let key: String = {
            let mut h = Sha256::new();
            for (n, v) in pins {
                h.update(format!("{n}=={v}\n").as_bytes());
            }
            h.finalize().iter().take(4).map(|b| format!("{b:02x}")).collect()
        };
        let dir = self.home().join(format!("python-{PY_VERSION}-{key}"));
        let exe = dir.join("python.exe");
        if exe.is_file() && dir.join(STAMP).is_file() {
            return Ok(exe);
        }
        let downloads = self.ctx.downloads_folder().join(FOLDER);
        std::fs::create_dir_all(&downloads)?;
        let temp = with_suffix(&dir, ".new");
        let _ = std::fs::remove_dir_all(&temp);
        std::fs::create_dir_all(&temp)?;
        let r = (|| -> Result<()> {
            let zip_file = downloads.join(format!("python-{PY_VERSION}-embed-amd64.zip"));
            self.downloader.to_file(http, PY_URL, &zip_file, 0, None::<&dyn Fn(DownloadProgress)>, cancel, MOST_DOWNLOAD)?;
            let got = sha256_of(&zip_file, cancel)?;
            if !got.eq_ignore_ascii_case(PY_SHA256) {
                let _ = std::fs::remove_file(&zip_file);
                bail!("Python's download from python.org is not the file it should be (SHA-256 {got}). Try again.");
            }
            unzip(&zip_file, &temp, cancel)?;
            let _ = std::fs::remove_file(&zip_file);
            let pth = temp.join(PY_PTH);
            if !pth.is_file() || !temp.join("python.exe").is_file() {
                bail!("python.org's Python {PY_VERSION} holds no python.exe and {PY_PTH}.");
            }
            // (the embeddable Python reads its paths from ._pth only: his packages' folder added there, as his setup adds it)
            let mut f = std::fs::OpenOptions::new().append(true).open(&pth)?;
            f.write_all(b"\r\nLib/site-packages\r\n")?;
            let site = temp.join("Lib").join("site-packages");
            std::fs::create_dir_all(&site)?;
            for (name, version) in pins {
                cancel.check()?;
                self.wheel(http, name, version, &site, &downloads, cancel)?;
            }
            std::fs::write(temp.join(STAMP), pins.iter().map(|(n, v)| format!("{n}=={v}\n")).collect::<String>())?;
            Ok(())
        })();
        if let Err(e) = r {
            let _ = std::fs::remove_dir_all(&temp);
            return Err(e);
        }
        if dir.is_dir() {
            std::fs::remove_dir_all(&dir)?;
        }
        std::fs::rename(&temp, &dir)?;
        self.ctx.log().write(&format!("hyrule survivors: Python {PY_VERSION} with {} package(s) in {}", pins.len(), dir.display()));
        // (a Python made for other pins goes: an update of his that changed them made this one)
        if let Ok(list) = std::fs::read_dir(self.home()) {
            for d in list.flatten() {
                let n = d.file_name().to_string_lossy().into_owned();
                if n.starts_with("python-") && d.path() != dir {
                    let _ = std::fs::remove_dir_all(d.path());
                }
            }
        }
        Ok(exe)
    }

    /// One pinned package from PyPI: its wheel for this Python (or a pure one), checked against PyPI's SHA-256, unpacked into site.
    fn wheel(&self, http: &ureq::Agent, name: &str, version: &str, site: &Path, downloads: &Path, cancel: &Cancel) -> Result<()> {
        let r = download::get(http, &format!("https://pypi.org/pypi/{name}/{version}/json"), &[], cancel, Some(Duration::from_secs(30)))?;
        let code = r.status().as_u16();
        if !r.status().is_success() {
            bail!("PyPI answered {code} for {name} {version}, which {NAME} needs.");
        }
        let doc: Value = serde_json::from_str(&download::text(r, 8 << 20, cancel)?)?;
        let (file, url, sha) = pick_wheel(&doc, PY_TAG, "win_amd64")
            .ok_or_else(|| anyhow::anyhow!("PyPI has no {name} {version} for 64-bit Windows and Python {PY_VERSION}."))?;
        let to = downloads.join(&file);
        self.downloader.to_file(http, &url, &to, 0, None::<&dyn Fn(DownloadProgress)>, cancel, MOST_DOWNLOAD)?;
        let got = sha256_of(&to, cancel)?;
        if !got.eq_ignore_ascii_case(&sha) {
            let _ = std::fs::remove_file(&to);
            bail!("{file} from PyPI is not the file PyPI lists (SHA-256 {got}). Try again.");
        }
        let r = unzip(&to, site, cancel);
        let _ = std::fs::remove_file(&to);
        r
    }

    /// Runs his install.py as he documents it, with this Python, no window; each line of its progress for the page. The log is
    /// his installer's own (--setup-log).
    #[allow(clippy::too_many_arguments)]
    fn run_installer(&self, python: &Path, scripts: &Path, romfs: &Path, out: &Path, log: &Path, say: &dyn Fn(&str), cancel: &Cancel) -> Result<()> {
        let mut cmd = Command::new(python);
        cmd.arg("-X")
            .arg("utf8")
            .arg("-B")
            .arg(scripts.join("install.py"))
            .arg("--romfs")
            .arg(romfs)
            .arg("--output-dir")
            .arg(out)
            .arg("--output-name")
            .arg(OUTPUT_NAME)
            .arg("--setup-log")
            .arg(log)
            .current_dir(scripts)
            .stdin(Stdio::null())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped())
            .env("PYTHONIOENCODING", "utf-8")
            .env("PYTHONNOUSERSITE", "1")
            .env_remove("PYTHONPATH")
            .env_remove("PYTHONHOME");
        #[cfg(windows)]
        {
            use std::os::windows::process::CommandExt;
            const CREATE_NO_WINDOW: u32 = 0x0800_0000;
            cmd.creation_flags(CREATE_NO_WINDOW);
        }
        #[cfg(unix)]
        {
            use std::os::unix::process::CommandExt;
            cmd.process_group(0);
        }
        let mut p = cmd.spawn().map_err(|e| anyhow::anyhow!("Hyraald's installer could not be started: {e}"))?;
        let (tx, rx) = mpsc::channel::<Option<(bool, String)>>();
        let mut readers = Vec::new();
        for (is_out, stream) in [
            (true, p.stdout.take().map(|s| Box::new(s) as Box<dyn Read + Send>)),
            (false, p.stderr.take().map(|s| Box::new(s) as Box<dyn Read + Send>)),
        ] {
            let Some(stream) = stream else { continue };
            let tx = tx.clone();
            readers.push(std::thread::spawn(move || {
                let mut r = BufReader::new(stream);
                let mut buf = Vec::new();
                loop {
                    buf.clear();
                    match r.read_until(b'\n', &mut buf) {
                        Ok(0) | Err(_) => break,
                        Ok(_) => {
                            let l = String::from_utf8_lossy(&buf).trim_end().to_string();
                            let _ = tx.send(Some((is_out, l)));
                        }
                    }
                }
                let _ = tx.send(None);
            }));
        }
        drop(tx);
        let mut open = readers.len();
        let mut failed: Option<String> = None;
        let mut last = String::new();
        let mut errors = String::new();
        let status = loop {
            if cancel.is_cancelled() {
                self.ctx.platform().kill_tree(&mut p);
                let _ = p.wait();
                return Err(Cancelled.into());
            }
            if open > 0 {
                match rx.recv_timeout(Duration::from_millis(100)) {
                    Ok(Some((true, l))) => {
                        if let Some(ev) = setup_event(&l) {
                            match ev {
                                SetupEvent::Step(t) if t != last => {
                                    say(&t);
                                    last = t;
                                }
                                SetupEvent::Error(t) => failed = Some(t),
                                _ => {}
                            }
                        }
                    }
                    Ok(Some((false, l))) => {
                        if errors.len() < 8000 {
                            errors.push_str(&l);
                            errors.push('\n');
                        }
                    }
                    Ok(None) => open -= 1,
                    Err(mpsc::RecvTimeoutError::Timeout) => {}
                    Err(mpsc::RecvTimeoutError::Disconnected) => open = 0,
                }
                continue;
            }
            if let Some(s) = p.try_wait()? {
                break s;
            }
            std::thread::sleep(Duration::from_millis(20));
        };
        for r in readers {
            let _ = r.join();
        }
        if !status.success() || failed.is_some() {
            // (his own words are in his log; what the page says is ours: his installer serves other tools too, and names them)
            let why = failed.unwrap_or_else(|| errors.lines().rev().find(|l| !l.trim().is_empty()).unwrap_or("").to_string());
            self.ctx.log().write(&format!("hyrule survivors: the build stopped ({status}): {why}"));
            if !errors.trim().is_empty() {
                let _ = std::fs::OpenOptions::new().create(true).append(true).open(log).and_then(|mut f| f.write_all(errors.as_bytes()));
            }
            return Err(ModsException(format!(
                "Hyraald's installer could not build {NAME} from your game files. What it wrote is in {}: Hyraald's GameBanana page is the place to ask about it.",
                log.display()
            ))
            .into());
        }
        Ok(())
    }
}

/// What a line of his installer's output says, when it is one of its progress lines ("HS_SETUP {json}").
#[derive(Debug, PartialEq, Eq)]
enum SetupEvent {
    /// What it does now (one of STEPS, else "Building").
    Step(String),
    /// It failed: its message.
    Error(String),
    /// Anything else (complete, warning).
    Other,
}

fn setup_event(line: &str) -> Option<SetupEvent> {
    let json = line.strip_prefix("HS_SETUP ")?;
    let v: Value = serde_json::from_str(json).ok()?;
    let text = v.get("text").and_then(Value::as_str).unwrap_or("").trim();
    Some(match v.get("type").and_then(Value::as_str) {
        Some("progress") | Some("complete") => {
            SetupEvent::Step(if STEPS.contains(&text) { text.to_string() } else { "Building".to_string() })
        }
        Some("error") => SetupEvent::Error(text.to_string()),
        _ => SetupEvent::Other,
    })
}

/// His requirements file's pins (name, version), the files it includes (-r) followed, each name once: the versions his
/// installer was made with. Anything not pinned with == is refused.
pub fn pins_of(file: &Path) -> Result<Vec<(String, String)>> {
    fn walk(file: &Path, depth: usize, out: &mut Vec<(String, String)>) -> Result<()> {
        if depth > 4 {
            bail!("{} includes too many files.", file.display());
        }
        let text = std::fs::read_to_string(file).map_err(|e| anyhow::anyhow!("{}: {e}", file.display()))?;
        for line in text.lines() {
            let r = line.split('#').next().unwrap_or("").trim();
            if r.is_empty() {
                continue;
            }
            if let Some(inc) = r.strip_prefix("-r ") {
                let base = file.parent().unwrap_or(Path::new("."));
                walk(&base.join(inc.trim()), depth + 1, out)?;
                continue;
            }
            let Some((name, version)) = r.split_once("==") else {
                bail!("Hyraald's requirements name {r} without a pinned version: not installed.");
            };
            let (name, version) = (name.trim(), version.trim());
            let good = |s: &str, extra: &str| !s.is_empty() && s.len() < 64 && s.chars().all(|c| c.is_ascii_alphanumeric() || extra.contains(c));
            if !good(name, "-_.") || !good(version, ".+!-_") {
                bail!("Hyraald's requirements name a package this launcher does not take: {r}.");
            }
            if !out.iter().any(|(n, _)| n.eq_ignore_ascii_case(name)) {
                out.push((name.to_string(), version.to_string()));
            }
        }
        Ok(())
    }
    let mut out = Vec::new();
    walk(file, 0, &mut out)?;
    Ok(out)
}

/// A PyPI release's wheel for this Python and platform (cpXY-cpXY-<platform>) or a pure one (py3-none-any): its file name,
/// link and SHA-256.
pub fn pick_wheel(doc: &Value, tag: &str, platform: &str) -> Option<(String, String, String)> {
    let mut pure = None;
    for u in doc.get("urls")?.as_array()? {
        let file = u.get("filename")?.as_str()?;
        let Some(stem) = file.strip_suffix(".whl") else { continue };
        let parts: Vec<&str> = stem.rsplitn(4, '-').collect();
        if parts.len() < 4 {
            continue;
        }
        let (plat, abi, py) = (parts[0], parts[1], parts[2]);
        let url = u.get("url")?.as_str()?.to_string();
        let sha = u.get("digests")?.get("sha256")?.as_str()?.to_string();
        if !url.starts_with("https://") || file.contains(['/', '\\']) {
            continue;
        }
        if py == tag && abi == tag && plat.split('.').any(|p| p == platform) {
            return Some((file.to_string(), url, sha));
        }
        if py.split('.').any(|p| p == "py3") && abi == "none" && plat == "any" {
            pure = Some((file.to_string(), url, sha));
        }
    }
    pure
}

/// The folder under dir (dir itself, or 4 levels down at most) that holds install.py beside requirements.txt and mod-source.
fn find_scripts(dir: &Path, depth: usize) -> Option<PathBuf> {
    if dir.join("install.py").is_file() && dir.join("requirements.txt").is_file() && dir.join("mod-source").is_dir() {
        return Some(dir.to_path_buf());
    }
    if depth >= 4 {
        return None;
    }
    let mut subs: Vec<PathBuf> =
        std::fs::read_dir(dir).ok()?.flatten().filter(|e| e.file_type().is_ok_and(|t| t.is_dir())).map(|e| e.path()).collect();
    subs.sort();
    subs.iter().find_map(|d| find_scripts(d, depth + 1))
}

/// A zip unpacked into folder: each entry's path the zip crate's enclosed_name (nothing outside the folder), no links, at most
/// MOST_UNPACKED bytes in all.
fn unzip(file: &Path, folder: &Path, cancel: &Cancel) -> Result<()> {
    let mut z = zip::ZipArchive::new(std::fs::File::open(file)?)?;
    let mut total: u64 = 0;
    for i in 0..z.len() {
        cancel.check()?;
        let mut e = z.by_index(i)?;
        let Some(rel) = e.enclosed_name() else { continue };
        let to = folder.join(rel);
        if e.is_dir() {
            std::fs::create_dir_all(&to)?;
            continue;
        }
        if e.is_symlink() {
            continue;
        }
        total += e.size();
        if total > MOST_UNPACKED {
            bail!("{} unpacks to more than {} MB: not taken.", paths::file_name(file), MOST_UNPACKED >> 20);
        }
        if let Some(p) = to.parent() {
            std::fs::create_dir_all(p)?;
        }
        let mut out = std::fs::File::create(&to)?;
        std::io::copy(&mut (&mut e).take(MOST_UNPACKED), &mut out)?;
        out.flush()?;
    }
    Ok(())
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

fn with_suffix(p: &Path, suffix: &str) -> PathBuf {
    let mut s = p.as_os_str().to_owned();
    s.push(suffix);
    PathBuf::from(s)
}

fn read_object(file: &Path) -> Option<Map<String, Value>> {
    let v: Value = serde_json::from_str(paths::read_text(file).ok()?.trim_start_matches('\u{feff}')).ok()?;
    v.as_object().cloned()
}

/// Whether a mod listed on the Mods page is this one (its folder's json names GameBanana's id of it).
pub fn is_it(m: &Mod) -> bool {
    m.info.as_ref().is_some_and(|i| i.game_banana_id == GB_ID as i64 && !i.wip)
}

/// Whether a triforce_mod.json of a folder names it (mod_manager's reader).
pub fn folder_is_it(dir: &Path) -> bool {
    mod_manager::read_info(dir).is_some_and(|i| i.game_banana_id == GB_ID as i64 && !i.wip)
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn gb_answer() -> Value {
        json!({
            "_sName": "Hyrule Survivors [DLC] The Village and the Temple", "_sVersion": "2.3.4",
            "_aPreviewMedia": {"_aImages": [{"_sBaseUrl": "https://images.gamebanana.com/img/ss/mods", "_sFile": "a.jpg", "_sFile530": "530-90_a.jpg"}]},
            "_aFiles": [
                {"_idRow": 1917235, "_sFile": "hyrulesurvivors-233-python-install.zip", "_sVersion": "2.3.3.py", "_tsDateAdded": 1796323498, "_nFilesize": 1200000, "_sDownloadUrl": "https://gamebanana.com/dl/1917235"},
                {"_idRow": 1922249, "_sFile": "hyliansurvivors-234-auto-install2exe.zip", "_sVersion": "2.3.4.win", "_tsDateAdded": 1796590043, "_nFilesize": 13237659, "_sDownloadUrl": "https://gamebanana.com/dl/1922249"},
                {"_idRow": 1922070, "_sFile": "hyrulesurvivors-234-python-installer.zip", "_sVersion": "2.3.4", "_tsDateAdded": 1796581911, "_nFilesize": 1252911, "_sDownloadUrl": "https://gamebanana.com/dl/1922070"},
                {"_idRow": 1915487, "_sFile": "hyrulesurvivors-232-setup-linux-x86_64.zip", "_sVersion": "2.3.2.linux", "_tsDateAdded": 1796231892, "_nFilesize": 38090254, "_sDownloadUrl": "https://gamebanana.com/dl/1915487"},
                {"_idRow": 1999999, "_sFile": "hyrulesurvivors-999-python-installer.zip", "_sVersion": "9.9.9", "_tsDateAdded": 1799999999, "_nFilesize": 1, "_sDownloadUrl": "http://gamebanana.com/dl/1999999"}
            ]
        })
    }

    #[test]
    fn the_newest_python_installer_is_picked() {
        let r = HyruleSurvivors::pick(&gb_answer()).unwrap();
        assert_eq!(r.file_id, 1922070, "the exe and the Linux file are newer or there, but not the Python installer; http is refused");
        assert_eq!(r.version, "2.3.4");
        assert_eq!(r.url, "https://gamebanana.com/dl/1922070");
        assert_eq!(r.picture.as_deref(), Some("https://images.gamebanana.com/img/ss/mods/530-90_a.jpg"));
        let mut older = gb_answer();
        older["_aFiles"].as_array_mut().unwrap().retain(|f| f["_idRow"] != 1922070);
        let r = HyruleSurvivors::pick(&older).unwrap();
        assert_eq!((r.file_id, r.version.as_str()), (1917235, "2.3.3"), "\".py\" is taken off the version");
        assert!(HyruleSurvivors::pick(&json!({"_aFiles": []})).is_err());
    }

    #[test]
    fn a_release_is_kept_and_read_back() {
        let r = HyruleSurvivors::pick(&gb_answer()).unwrap();
        assert_eq!(HsRelease::parse(&r.record()), Some(r.clone()));
        let mut odd = r.clone();
        odd.version = "2|3\n4".into();
        assert_eq!(HsRelease::parse(&odd.record()).unwrap().version, "2 3 4");
        assert!(HsRelease::parse("1|2|3|v|f|http://x|").is_none(), "an address that is not https is not kept");
    }

    #[test]
    fn an_update_is_a_newer_file() {
        let r = HyruleSurvivors::pick(&gb_answer()).unwrap();
        let mut i = HsInstalled { folders: vec![], on: true, version: "2.3.3".into(), file_id: 1917235, file_date: 1796323498 };
        assert!(HyruleSurvivors::update_for(&i, &r));
        i.file_id = r.file_id;
        i.file_date = r.added;
        assert!(!HyruleSurvivors::update_for(&i, &r));
        i.file_id = 5;
        i.file_date = r.added + 10;
        assert!(!HyruleSurvivors::update_for(&i, &r), "a file older than the one built from is no update");
    }

    #[test]
    fn requirements_are_followed_and_must_be_pinned() {
        let d = std::env::temp_dir().join(format!("hs-pins-{}", std::process::id()));
        std::fs::create_dir_all(d.join("mod-source/Row")).unwrap();
        std::fs::write(d.join("requirements.txt"), "-r mod-source/Row/requirements.txt\nmmh3==5.3.1\n").unwrap();
        std::fs::write(d.join("mod-source/Row/requirements.txt"), "zstandard==0.25.0 # comment\nevfl==1.3.0\nzstandard==0.25.0\n").unwrap();
        let p = pins_of(&d.join("requirements.txt")).unwrap();
        assert_eq!(
            p,
            vec![("zstandard".into(), "0.25.0".into()), ("evfl".into(), "1.3.0".into()), ("mmh3".into(), "5.3.1".into())]
        );
        std::fs::write(d.join("requirements.txt"), "mmh3>=5\n").unwrap();
        assert!(pins_of(&d.join("requirements.txt")).is_err(), "not pinned");
        std::fs::write(d.join("requirements.txt"), "mmh3==5.3.1; os_name=='nt'\n").unwrap();
        assert!(pins_of(&d.join("requirements.txt")).is_err(), "a marker is not taken");
        std::fs::write(d.join("requirements.txt"), "../x==1\n").unwrap();
        assert!(pins_of(&d.join("requirements.txt")).is_err());
        let _ = std::fs::remove_dir_all(&d);
    }

    #[test]
    fn the_wheel_for_this_python_is_picked() {
        let doc = json!({"urls": [
            {"filename": "mmh3-5.3.1-cp313-cp313-manylinux1_x86_64.manylinux_2_28_x86_64.whl", "url": "https://files.pythonhosted.org/a", "digests": {"sha256": "aa"}},
            {"filename": "mmh3-5.3.1-cp313-cp313-win_amd64.whl", "url": "https://files.pythonhosted.org/b", "digests": {"sha256": "bb"}},
            {"filename": "mmh3-5.3.1-cp314-cp314-win_amd64.whl", "url": "https://files.pythonhosted.org/c", "digests": {"sha256": "cc"}},
            {"filename": "mmh3-5.3.1.tar.gz", "url": "https://files.pythonhosted.org/d", "digests": {"sha256": "dd"}}
        ]});
        assert_eq!(pick_wheel(&doc, "cp313", "win_amd64").unwrap().2, "bb");
        let pure = json!({"urls": [{"filename": "evfl-1.3.0-py3-none-any.whl", "url": "https://files.pythonhosted.org/e", "digests": {"sha256": "ee"}}]});
        assert_eq!(pick_wheel(&pure, "cp313", "win_amd64").unwrap().0, "evfl-1.3.0-py3-none-any.whl");
        let none = json!({"urls": [{"filename": "x-1-cp312-cp312-win_amd64.whl", "url": "https://h/x", "digests": {"sha256": "x"}}]});
        assert!(pick_wheel(&none, "cp313", "win_amd64").is_none());
    }

    #[test]
    fn its_progress_lines_are_read_and_only_known_words_shown() {
        assert_eq!(
            setup_event(r#"HS_SETUP {"type": "progress", "phase": "build", "text": "Assembling mod files", "percent": null, "seconds": 3}"#),
            Some(SetupEvent::Step("Assembling mod files".into()))
        );
        assert_eq!(
            setup_event(r#"HS_SETUP {"type": "progress", "phase": "extract", "text": "Something new", "percent": 4}"#),
            Some(SetupEvent::Step("Building".into()))
        );
        assert_eq!(setup_event(r#"HS_SETUP {"type": "error", "text": "Missing x"}"#), Some(SetupEvent::Error("Missing x".into())));
        assert_eq!(setup_event(r#"HS_SETUP {"type": "warning", "text": "w"}"#), Some(SetupEvent::Other));
        assert_eq!(setup_event("Running elevator_ai.py"), None);
        assert_eq!(setup_event("HS_SETUP {"), None);
    }

    #[test]
    fn the_romfs_check_names_what_is_missing() {
        let d = std::env::temp_dir().join(format!("hs-romfs-{}", std::process::id()));
        for f in ROMFS_NEEDS {
            let p = d.join(f);
            std::fs::create_dir_all(p.parent().unwrap()).unwrap();
            std::fs::write(p, b"x").unwrap();
        }
        assert_eq!(HyruleSurvivors::romfs_missing(&d).as_deref(), Some("Event/EventFlow/WarpEvent.bfevfl.zs"));
        std::fs::create_dir_all(d.join("Event/EventFlow")).unwrap();
        std::fs::write(d.join("Event/EventFlow/WarpEvent.bfevfl.zs"), b"x").unwrap();
        std::fs::write(d.join("Event/EventFlow/Dm_SY_Ocarina.bfevfl"), b"x").unwrap();
        assert_eq!(HyruleSurvivors::romfs_missing(&d), None);
        std::fs::remove_file(d.join(ROMFS_NEEDS[2])).unwrap();
        assert_eq!(HyruleSurvivors::romfs_missing(&d).as_deref(), Some(ROMFS_NEEDS[2]));
        let _ = std::fs::remove_dir_all(&d);
    }
}
