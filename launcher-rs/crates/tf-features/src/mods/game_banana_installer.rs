//! Ports launcher/Logic/Mods/GameBananaInstaller.cs.
//! Installing what GameBanana offers (vk_mods.cpp run_install / run_kit), with the launcher's own checked unpacking (ModManager:
//! names, links, sizes, room) where the game used tar.exe as is.
//!   a mod   downloaded into mods\.triforce-download, unpacked there, each folder holding romfs (or exefs) found (five levels down;
//!           a folder of the game's own RomFS folders with no romfs above them is wrapped in one), then moved into mods\NN-<name>
//!           with triforce_mod.json beside it. A reinstall or an update replaces the folders this mod had and keeps the first one's
//!           place in the order and its on/off; several roots are the mod's options: the first on, the others off (_).
//!   a kit   (Kits: an allow-list, never what a download holds) unpacked into kits\<folder>, its start file found (three levels
//!           down), its files moved over what is there (the kit's own settings stay), triforce_kit.json written, then its start file
//!           run in a console of its own. Windows only, as in the game.
use std::path::{Path, PathBuf, MAIN_SEPARATOR};

use serde_json::{Map, Value};
use tf_logic::cancel::Cancel;
use tf_logic::guard::download::{DownloadProgress, Downloader};
use tf_logic::guard::partial::Partial;
use tf_logic::mods::mod_manager::{self, ModManager};
use tf_logic::mods::mods::{self, ModsException};
use tf_logic::paths;
use tf_logic::TriforceContext;

use super::game_banana::{GbDetails, GbFile, GbMod};
use crate::json::{self, Escape};

/// A program of its own posted in the section, not a romfs mod.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Kit {
    /// Posted as a work in progress.
    pub wip: bool,
    /// GameBanana's id.
    pub id: i32,
    /// Its folder under kits.
    pub folder: &'static str,
    /// The file that starts it.
    pub start: &'static str,
}

/// The kits the launcher installs and starts (C#: Kits).
pub mod kits {
    use super::Kit;

    /// ((Triforce) 11-18, "make sure the multiplayer mod is included": daurosk's Squadala!, online co-op,
    /// github.com/daurosk/oot-remake-multiplayer.) Only the ones named here: a download is never started because of what it holds.
    pub static ALL: &[Kit] = &[Kit { wip: true, id: 105323, folder: "Squadala", start: "Start Squadala.bat" }];

    /// The kit of a record, if it is one.
    pub fn find(wip: bool, id: i32) -> Option<&'static Kit> {
        ALL.iter().find(|k| k.wip == wip && k.id == id)
    }
}

/// A mod or kit that came from GameBanana, as its json says (id, WiP or Mod, the file's date).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct InstalledMod {
    /// GameBanana's id.
    pub id: i32,
    /// A work in progress.
    pub wip: bool,
    /// The installed file's date.
    pub file_date: i64,
    /// Its folder.
    pub folder: PathBuf,
}

const ROMFS_DIRS: [&str; 21] = [
    "Model", "UI", "Tex", "Pack", "Sound", "Event", "Banc", "Effect", "Mals", "Font2", "Logic", "Phive", "Scene", "System", "GameData",
    "Voice", "Movie", "AS", "AI", "Game", "Env",
];

/// Installs what GameBanana offers.
pub struct GameBananaInstaller {
    ctx: TriforceContext,
    mods: ModManager,
}

/// A folder's subfolders, by name in ordinal order (the C#'s GetDirectories(...).OrderBy(x =&gt; x, StringComparer.Ordinal)).
fn dirs_sorted(dir: &Path) -> std::io::Result<Vec<PathBuf>> {
    let mut v: Vec<PathBuf> = std::fs::read_dir(dir)?.flatten().filter(|e| e.file_type().is_ok_and(|t| t.is_dir())).map(|e| e.path()).collect();
    v.sort_by(|a, b| {
        let (x, y) = (a.to_string_lossy(), b.to_string_lossy());
        x.encode_utf16().cmp(y.encode_utf16())
    });
    Ok(v)
}

/// A folder's files.
fn files_of(dir: &Path) -> std::io::Result<Vec<PathBuf>> {
    Ok(std::fs::read_dir(dir)?.flatten().filter(|e| e.file_type().is_ok_and(|t| t.is_file())).map(|e| e.path()).collect())
}

/// File.SetAttributes(dir, Hidden) on Windows; nothing elsewhere.
fn hide(dir: &Path) {
    #[cfg(windows)]
    {
        use std::os::windows::ffi::OsStrExt;
        use windows_sys::Win32::Storage::FileSystem::{GetFileAttributesW, SetFileAttributesW, FILE_ATTRIBUTE_HIDDEN, INVALID_FILE_ATTRIBUTES};
        let w: Vec<u16> = dir.as_os_str().encode_wide().chain(std::iter::once(0)).collect();
        // SAFETY: w is a NUL-terminated wide string that outlives both calls.
        unsafe {
            let a = GetFileAttributesW(w.as_ptr());
            if a != INVALID_FILE_ATTRIBUTES {
                SetFileAttributesW(w.as_ptr(), a | FILE_ATTRIBUTE_HIDDEN);
            }
        }
    }
    #[cfg(not(windows))]
    let _ = dir;
}

impl GameBananaInstaller {
    /// An installer of a context; mods: a test's own manager.
    pub fn new(ctx: &TriforceContext, mods: Option<ModManager>) -> Self {
        Self { ctx: ctx.clone(), mods: mods.unwrap_or_else(|| ModManager::new(ctx)) }
    }

    /// The mods folder's manager it installs with (the Mods page lists and switches the mods with the same one).
    pub fn mods(&self) -> &ModManager {
        &self.mods
    }

    /// What came from GameBanana into this game folder: mods (triforce_mod.json) and kits (triforce_kit.json).
    pub fn installed(&self, game: &Path) -> Vec<InstalledMod> {
        let mut o = Vec::new();
        let root = mods::folder_of(game);
        if let Ok(list) = std::fs::read_dir(&root) {
            for d in list.flatten().filter(|e| e.file_type().is_ok_and(|t| t.is_dir())) {
                if d.file_name().to_string_lossy().starts_with('.') {
                    continue;
                }
                let d = d.path();
                if let Some(i) = mod_manager::read_info(&d).filter(|i| i.game_banana_id > 0) {
                    o.push(InstalledMod { id: i.game_banana_id as i32, wip: i.wip, file_date: i.file_date, folder: d });
                }
            }
        }
        for k in kits::ALL {
            let dir = game.join("kits").join(k.folder);
            if let Some((id, date)) = read_json(&dir.join("triforce_kit.json")) {
                if id == k.id as i64 {
                    o.push(InstalledMod { id: k.id, wip: k.wip, file_date: date, folder: dir });
                }
            }
        }
        o
    }

    /// Installed, and is there a newer file (an "Update" mark): newest file date &gt; the one installed.
    pub fn state(&self, game: &Path, m: &GbMod, d: Option<&GbDetails>) -> (bool, bool) {
        let Some(hit) = self.installed(game).into_iter().find(|i| i.id == m.id && i.wip == m.wip) else { return (false, false) };
        let newest = d.and_then(|d| d.files.iter().map(|f| f.added).max()).unwrap_or(0);
        (true, newest > hit.file_date && hit.file_date > 0)
    }

    /// A folder name: no characters Windows refuses, never "off" by its name, at most 60 characters (vk_mods.cpp safe_name).
    pub fn safe_name(name: &str) -> String {
        let s: String = name.chars().filter(|&c| c as u32 >= 32 && !"<>:\"/\\|?*".contains(c)).collect();
        let s = s.trim_end_matches(['.', ' ']).trim_start_matches(['_', '-', '.', ' ']);
        // (Substring(0, 60): 60 UTF-16 units, a pair never cut in two)
        let mut n = 0;
        let mut cut = String::new();
        for c in s.chars() {
            n += c.len_utf16();
            if n > 60 {
                break;
            }
            cut.push(c);
        }
        let s = cut.trim_end_matches(['.', ' ']);
        if s.is_empty() {
            "mod".into()
        } else {
            s.to_string()
        }
    }

    fn info_json(name: &str, m: &GbMod, f: &GbFile, kit: bool) -> String {
        let mut o = Map::new();
        o.insert("name".into(), name.into());
        o.insert("author".into(), m.author.clone().into());
        if let Some(p) = &m.page {
            o.insert("page".into(), p.clone().into());
        }
        o.insert("gamebanana_id".into(), m.id.into());
        if kit || m.wip {
            o.insert("gamebanana_model".into(), (if m.wip { "Wip" } else { "Mod" }).into());
        }
        o.insert("file".into(), f.name.clone().into());
        o.insert("file_date".into(), f.added.into());
        o.insert("installed_by".into(), "Triforce's launcher".into());
        json::write(&Value::Object(o), true, Escape::Default) + "\n"
    }

    /// Downloads and installs one of a mod's files; a kit goes to kits and is started. Returns the sentence the App shows.
    /// Refused while the game runs.
    pub fn install(
        &self,
        http: &ureq::Agent,
        m: &GbMod,
        f: &GbFile,
        game: &Path,
        progress: Option<&dyn Fn(DownloadProgress)>,
        cancel: &Cancel,
    ) -> anyhow::Result<String> {
        if let Some(kit) = kits::find(m.wip, m.id) {
            return self.install_kit(http, m, f, game, kit, progress, cancel);
        }
        if (self.mods.game_runs)(game) {
            return Err(ModsException(
                "Close the game first. Mods are added, switched, ordered and removed only while it is not running.".into(),
            )
            .into());
        }
        let root = mods::folder_of(game);
        let stage = root.join(".triforce-download");
        self.ctx.require(&stage)?;
        let unpacked = self.download_unpack(http, m, f, &root, &stage, progress, cancel)?;
        let r = self.place(m, f, game, &root, &stage, &unpacked);
        Partial::remove(&stage);
        r.map(|(msg, _)| msg)
    }

    /// ((Triforce, 12-07) A mod made on this PC from one of the mod's GameBanana files (Hyrule Survivors: its author's installer
    /// builds it from the player's game files) put in place as an install of that file is: its folder in built (a hidden folder
    /// in the mods folder) moved to mods\NN-<name> with triforce_mod.json, the folders it had before to mods\.removed, its place
    /// in the order and its on/off kept. Returns the sentence and the folders.
    pub fn place_built(&self, m: &GbMod, f: &GbFile, game: &Path, built: &Path) -> anyhow::Result<(String, Vec<PathBuf>)> {
        if (self.mods.game_runs)(game) {
            return Err(ModsException(
                "Close the game first. Mods are added, switched, ordered and removed only while it is not running.".into(),
            )
            .into());
        }
        let root = mods::folder_of(game);
        self.place(m, f, game, &root, built, built)
    }

    fn place(&self, m: &GbMod, f: &GbFile, game: &Path, root: &Path, stage: &Path, unpacked: &Path) -> anyhow::Result<(String, Vec<PathBuf>)> {
        let (mut roots, bare) = find_roots(unpacked)?;
        if roots.is_empty() && !bare.is_empty() {
            // (packed without a romfs folder: one made around the game's folders)
            let made = stage.join("wrapped");
            std::fs::create_dir_all(&made)?;
            std::fs::rename(&bare[0], made.join("romfs"))?;
            roots.push(made);
        }
        if roots.is_empty() {
            return Err(ModsException("This download has no romfs folder in it, so it is not a mod Triforce can load (it may need its own installer, or be for another version of the game).".into()).into());
        }
        // (a reinstall or an update: the folders this mod had go, and the new one takes the first one's place and its on or off)
        let mut number = 0;
        let mut was_off = false;
        let mut old: Vec<PathBuf> = Vec::new();
        for d in dirs_sorted(root)? {
            let name = paths::file_name(&d);
            if name.starts_with('.') {
                continue;
            }
            // ((Triforce, 11-26) the same id and the same kind: GameBanana's mods and works in progress are numbered apart)
            match mod_manager::read_info(&d) {
                Some(info) if info.game_banana_id == m.id as i64 && info.wip == m.wip => {}
                _ => continue,
            }
            if old.is_empty() {
                let (off, num, _) = mods::parse(&name);
                was_off = off;
                number = num.unwrap_or(0);
            }
            old.push(d);
        }
        let mut aside: Vec<(PathBuf, PathBuf)> = Vec::new();
        // ((Triforce, 11-26) out of the way first, into mods\.removed as the Mods page's Remove does: kept there once the new one is
        // in (a copy the player made and edited is never lost), put back if it fails)
        let bin = root.join(mods::REMOVED);
        for o in &old {
            let r = (|| -> anyhow::Result<PathBuf> {
                std::fs::create_dir_all(&bin)?;
                let n = paths::file_name(o);
                let n = n.trim_start_matches(['-', '_']);
                let gone = free(&bin, if n.is_empty() { "mod" } else { n });
                self.ctx.require(&gone)?;
                std::fs::rename(o, &gone)?;
                Ok(gone)
            })();
            match r {
                Ok(gone) => aside.push((o.clone(), gone)),
                Err(e) => self.ctx.log().write(&format!("mods: the old {} could not be moved aside: {e}", o.display())),
            }
        }
        let label0 = Self::safe_name(&m.name);
        if number == 0 {
            number = next_number(root);
        }
        let mut placed: Vec<PathBuf> = Vec::new();
        let mut err: Option<String> = None;
        for (i, r) in roots.iter().enumerate() {
            let mut label = label0.clone();
            if roots.len() > 1 && !paths::same_path(r, unpacked) {
                label = format!("{label} - {}", Self::safe_name(&paths::file_name(r)));
            }
            let prefix = format!("{}{:02}-", if i > 0 || was_off { "_" } else { "" }, number);
            number += 1;
            let mut target = root.join(format!("{prefix}{label}"));
            let mut k = 2;
            while target.is_dir() {
                target = root.join(format!("{prefix}{label} ({k})"));
                k += 1;
            }
            let moved = self.ctx.require(&target).and_then(|_| std::fs::rename(r, &target).map_err(anyhow::Error::from));
            if let Err(e) = moved {
                err = Some(format!("could not move it into {} ({e})", target.display()));
                break;
            }
            std::fs::write(target.join("triforce_mod.json"), Self::info_json(if roots.len() > 1 { &label } else { &m.name }, m, f, false))?;
            placed.push(target);
        }
        if placed.is_empty() {
            for (was, gone) in &aside {
                let _ = std::fs::rename(gone, was);
            }
            return Err(ModsException(format!(
                "It could not be installed: {}.{}",
                err.unwrap_or_default(),
                if aside.is_empty() { "" } else { " The one installed before is kept." }
            ))
            .into());
        }
        let listed = self.mods.list(root, true);
        let built = placed.iter().any(|p| listed.iter().find(|x| paths::same_path(Path::new(&x.path), p)).is_some_and(|x| x.built()));
        if built && self.mods.built_mark(game).is_none() {
            self.mods.mark_changed(game)?;
        }
        self.ctx.log().write(&format!(
            "mods: installed {} ({}) into {} folder(s), the first {}",
            m.name,
            m.id,
            placed.len(),
            placed[0].display()
        ));
        let mut msg = format!("Installed into mods{MAIN_SEPARATOR}{}.", paths::file_name(&placed[0]));
        if placed.len() > 1 {
            msg += &format!(" It came with {} options: the first is on, the others are off. Choose on the Mods page.", placed.len());
        }
        if !aside.is_empty() {
            msg += &format!(" The version before is kept in mods{MAIN_SEPARATOR}{}.", mods::REMOVED);
        }
        // (code patches are built into the game: said, so a player knows what this one changes and when)
        if placed.iter().any(|p| std::fs::read_dir(p.join("exefs")).is_ok_and(|mut d| d.next().is_some())) {
            msg += " It changes the game's code (exefs): build the game again to apply it.";
        }
        Ok((msg, placed))
    }

    /// The file downloaded into stage (made anew) and unpacked into stage\unpacked with the checked unpacking.
    #[allow(clippy::too_many_arguments)]
    fn download_unpack(
        &self,
        http: &ureq::Agent,
        m: &GbMod,
        f: &GbFile,
        within: &Path,
        stage: &Path,
        progress: Option<&dyn Fn(DownloadProgress)>,
        cancel: &Cancel,
    ) -> anyhow::Result<PathBuf> {
        Partial::remove(stage);
        std::fs::create_dir_all(stage)?;
        hide(stage);
        let name = Self::safe_name(if f.name.is_empty() { "mod.zip" } else { &f.name });
        let archive = stage.join(name);
        self.ctx.log().write(&format!("mods: installing {} ({}), file {} ({} bytes) from {}", m.name, m.id, f.name, f.bytes, f.url));
        let r = (|| -> anyhow::Result<PathBuf> {
            // (the size the server names: GameBanana's listed size is not trusted to the byte, but a server that offers or sends far
            // more than it lists is refused, before the disk fills)
            let most = if f.bytes > 0 { f.bytes * 2 + (256i64 << 20) } else { 16i64 << 30 };
            Downloader::new(&self.ctx).to_file(http, &f.url, &archive, 0, progress, cancel, most)?;
            let unpacked = stage.join("unpacked");
            unpack(&self.mods, within, &archive, &unpacked)?;
            Ok(unpacked)
        })();
        if r.is_err() {
            Partial::remove(stage);
        }
        r
    }

    #[allow(clippy::too_many_arguments)]
    fn install_kit(
        &self,
        http: &ureq::Agent,
        m: &GbMod,
        f: &GbFile,
        game: &Path,
        k: &Kit,
        progress: Option<&dyn Fn(DownloadProgress)>,
        cancel: &Cancel,
    ) -> anyhow::Result<String> {
        if !cfg!(windows) {
            return Err(ModsException(format!(
                "{} is not available on Linux from the launcher yet: download it from its page and follow its own steps.",
                m.name
            ))
            .into());
        }
        let kits_dir = game.join("kits");
        let dir = kits_dir.join(k.folder);
        let stage = kits_dir.join(".triforce-download");
        self.ctx.require(&stage)?;
        // (this file installed already, and its start file there: started again, nothing downloaded)
        let have = read_json(&dir.join("triforce_kit.json")).is_some_and(|(id, date)| id == k.id as i64 && date >= f.added)
            && dir.join(k.start).is_file();
        if !have {
            self.ctx.log().write(&format!("mods: {} is a kit: into {}", m.name, dir.display()));
            let unpacked = self.download_unpack(http, m, f, &kits_dir, &stage, progress, cancel)?;
            let r = (|| -> anyhow::Result<()> {
                let top = find_kit_top(&unpacked, k.start, 0).ok_or_else(|| {
                    ModsException(format!(
                        "This download has no \"{}\" in it: GameBanana's file may have changed. Nothing was installed.",
                        k.start
                    ))
                })?;
                if let Err(e) = move_over(&top, &dir) {
                    return Err(ModsException(format!(
                        "It could not be put into kits\\{}: {e}. If {} is running, close it and try again.",
                        k.folder, m.name
                    ))
                    .into());
                }
                std::fs::write(dir.join("triforce_kit.json"), Self::info_json(&m.name, m, f, true))?;
                Ok(())
            })();
            Partial::remove(&stage);
            r?;
        }
        if !self.ctx.allowed(&dir) {
            return Err(ModsException(self.ctx.test_only()).into());
        }
        let start = dir.join(k.start);
        if let Err(e) = start_kit(&dir, &start) {
            return Err(ModsException(format!(
                "{} could not be started ({e}). It is in kits\\{} beside the game: start it from there.",
                k.start, k.folder
            ))
            .into());
        }
        self.ctx.log().write(&format!(
            "mods: kit {} {}, started: {}",
            m.name,
            if have { "installed already" } else { "installed" },
            start.display()
        ));
        Ok(format!(
            "{} in a window of its own. Follow its steps there.",
            if have { "Started".to_string() } else { format!("Installed into kits\\{} and started", k.folder) }
        ))
    }
}

/// The kit's start file run in a console of its own, from its folder: cmd /c, a .bat or any start file Windows runs.
fn start_kit(dir: &Path, start: &Path) -> std::io::Result<()> {
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        let system = std::env::var_os("SystemRoot").or_else(|| std::env::var_os("windir")).map(PathBuf::from).unwrap_or_else(|| PathBuf::from(r"C:\Windows"));
        let cmd = system.join("System32").join("cmd.exe");
        std::process::Command::new(cmd).raw_arg(format!("/c \"\"{}\"\"", start.display())).current_dir(dir).spawn().map(|_| ())
    }
    #[cfg(not(windows))]
    {
        let _ = (dir, start);
        Err(std::io::Error::new(std::io::ErrorKind::Unsupported, "kits start on Windows only"))
    }
}

/// triforce_kit.json's (gamebanana_id, file_date); None when there is none or it is no JSON object.
fn read_json(file: &Path) -> Option<(i64, i64)> {
    if !file.is_file() {
        return None;
    }
    let r: Value = serde_json::from_str(&paths::read_text(file).ok()?).ok()?;
    let r = r.as_object()?;
    let n = |k: &str| r.get(k).and_then(Value::as_i64).unwrap_or(0);
    Some((n("gamebanana_id"), n("file_date")))
}

/// The folders holding romfs (or exefs) under dir, five levels down; a folder of the game's RomFS folders with no romfs above them
/// counts as a romfs itself (bare).
fn find_roots(dir: &Path) -> std::io::Result<(Vec<PathBuf>, Vec<PathBuf>)> {
    fn look(d: &Path, depth: usize, roots: &mut Vec<PathBuf>, bare: &mut Vec<PathBuf>) -> std::io::Result<()> {
        if d.join("romfs").is_dir() || d.join("exefs").is_dir() {
            roots.push(d.to_path_buf());
            return Ok(());
        }
        let subs = dirs_sorted(d)?;
        if subs.iter().any(|s| ROMFS_DIRS.iter().any(|r| paths::eq_ignore_case(&paths::file_name(s), r))) {
            bare.push(d.to_path_buf());
            return Ok(());
        }
        if depth >= 5 {
            return Ok(());
        }
        for s in subs {
            look(&s, depth + 1, roots, bare)?;
        }
        Ok(())
    }
    let (mut roots, mut bare) = (Vec::new(), Vec::new());
    look(dir, 0, &mut roots, &mut bare)?;
    Ok((roots, bare))
}

/// After the highest "NN-" there: a new mod wins over those installed before.
fn next_number(root: &Path) -> i32 {
    let mut hi = 0;
    if let Ok(list) = std::fs::read_dir(root) {
        for d in list.flatten().filter(|e| e.file_type().is_ok_and(|t| t.is_dir())) {
            if let (_, Some(n), _) = mods::parse(&d.file_name().to_string_lossy()) {
                hi = hi.max(n);
            }
        }
    }
    hi + 1
}

/// dir\name, or the first of "name (2)", "name (3)" ... that is not there (ModManager.Free; tf-logic keeps its own
/// crate-private).
fn free(dir: &Path, name: &str) -> PathBuf {
    let mut k = 1;
    loop {
        let path = dir.join(if k == 1 { name.to_string() } else { format!("{name} ({k})") });
        if std::fs::symlink_metadata(&path).is_err() {
            return path;
        }
        k += 1;
    }
}

/// The download unpacked into a folder and checked there (names, links, sizes, counts) by the launcher's own checked unpacking:
/// ModManager.Unpack.
fn unpack(mods: &ModManager, within: &Path, archive: &Path, into: &Path) -> anyhow::Result<()> {
    mods.unpack(within, archive, into, None)
}

/// The folder under dir (dir itself, or 3 levels down at most) whose files hold the kit's start file.
fn find_kit_top(dir: &Path, start: &str, depth: usize) -> Option<PathBuf> {
    if files_of(dir).ok()?.iter().any(|f| paths::eq_ignore_case(&paths::file_name(f), start)) {
        return Some(dir.to_path_buf());
    }
    if depth >= 3 {
        return None;
    }
    dirs_sorted(dir).ok()?.iter().find_map(|d| find_kit_top(d, start, depth + 1))
}

/// from's files moved over into's (folders made, files there replaced; what into has more stays: the kit's own settings).
fn move_over(from: &Path, into: &Path) -> std::io::Result<()> {
    std::fs::create_dir_all(into)?;
    for f in files_of(from)? {
        let to = into.join(paths::file_name(&f));
        if to.is_file() {
            let mut p = std::fs::metadata(&to)?.permissions();
            #[allow(clippy::permissions_set_readonly_false)]
            p.set_readonly(false);
            std::fs::set_permissions(&to, p)?;
        }
        paths::move_over(&f, &to)?;
    }
    for d in std::fs::read_dir(from)?.flatten().filter(|e| e.file_type().is_ok_and(|t| t.is_dir())) {
        move_over(&d.path(), &into.join(d.file_name()))?;
    }
    Ok(())
}
