//! Ports `launcher/Logic/Saves.cs`: saves of this game (Ocarina of Time, 0400486024DEC000), wherever they are (old
//! setup/Saves.cs, Shell.Saves.cs): Triforce keeps them in <game>\user\save\<uid> (Linux:
//! ~/.local/share/triforce/user/save/<uid>, host/hos_main.c saves_dir; older builds ~/.local/share/hookshot), emulators in their
//! NAND (Eden, yuzu, suyu, sudachi, citron, torzu, EvilOOT: nand\user\save\0000000000000000\<user>\0400486024DEC000) or
//! Ryujinx's bis\user\save\<index>\0, NX2navi in its game folder's profile (navi_save). The files are the same everywhere
//! (account.sav, option.sav, slot_00..05\caption.sav + progress.sav), so bringing saves in or out is a copy, with what gets
//! replaced backed up first.

use std::collections::VecDeque;
use std::fmt;
use std::path::{Path, PathBuf};
use std::time::SystemTime;

use anyhow::{bail, Result};
use serde_json::Value;

use crate::guard::partial::Partial;
use crate::guard::save_lock;
use crate::paths;
use crate::triforce_context::TriforceContext;

/// A place that holds this game's saves (or, empty, a place to copy them into).
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct SaveSet {
    /// Its name for the player.
    pub name: String,
    /// Its folder.
    pub folder: String,
    /// Its used files (slots).
    pub slots: i32,
    /// When a .sav in it was last written (None: no file, DateTime.MinValue).
    pub last: Option<SystemTime>,
    /// It holds no .sav.
    pub empty: bool,
}

impl fmt::Display for SaveSet {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.name)
    }
}

/// One of the six files of the game (slot_00..slot_05 = File 1..6). caption: slot_0N\caption.sav, whose JPEG (from the first
/// FF D8 FF to the last FF D9) the App decodes for the picture (DESIGN 7); written: when it was last saved.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SaveSlot {
    /// 0..5.
    pub index: i32,
    /// Its folder.
    pub folder: PathBuf,
    /// It holds a game (progress.sav).
    pub used: bool,
    /// Its caption.sav, when there is one.
    pub caption: Option<PathBuf>,
    /// When it was last saved.
    pub written: Option<SystemTime>,
}

impl SaveSlot {
    /// "File 4": the game's own numbering.
    pub fn file_number(&self) -> i32 {
        self.index + 1
    }
}

/// SavesException: a sentence for the player.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SavesException(pub String);
impl fmt::Display for SavesException {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.0)
    }
}
impl std::error::Error for SavesException {}

/// The game's title.
pub const TITLE_ID: &str = "0400486024DEC000";
/// Triforce's save folder name (host/nn_applet.c user_uid, host/nn_fs.c: save\<uid hi><uid lo>).
pub const TRIFORCE_UID: &str = "5a3c9e1f0b7d24680000000000000001";
/// The game's files.
pub const SLOT_COUNT: i32 = 6;
const EMULATORS: [&str; 9] = ["eden", "EvilOOT", "yuzu", "suyu", "sudachi", "citron", "torzu", "eglantine", "Ryujinx"];

/// The saves of a context's game folders.
pub struct Saves {
    ctx: TriforceContext,
}

fn modified(p: &Path) -> Option<SystemTime> {
    std::fs::metadata(p).and_then(|m| m.modified()).ok()
}

fn safe_dirs(d: &Path) -> Vec<PathBuf> {
    let Ok(list) = std::fs::read_dir(d) else { return Vec::new() };
    list.flatten().map(|e| e.path()).filter(|p| p.is_dir()).collect()
}

/// The highest ready-<n> (at most `digits` digits) that is a save set, in a save-tx folder.
fn newest_ready(tx: &Path, digits: usize) -> Option<PathBuf> {
    let mut best: Option<(u64, PathBuf)> = None;
    for d in safe_dirs(tx) {
        let name = paths::file_name(&d);
        let Some(n) = name.strip_prefix("ready-") else { continue };
        if n.is_empty() || n.len() > digits || !n.bytes().all(|c| c.is_ascii_digit()) || !is_save_set(&d) {
            continue;
        }
        let v: u64 = n.parse().unwrap_or(0);
        if best.as_ref().is_none_or(|(b, _)| v > *b) {
            best = Some((v, d));
        }
    }
    best.map(|(_, d)| d)
}

/// Triforce commits its save as a transaction (host/save_tx.h): a finished commit that could not be put in place yet
/// (<user>\save-tx\<uid>\ready-<n>, the highest n) waits beside the save folder and is newer. The folder of that transaction for
/// a save folder <user>\save\<uid>, or None when it is no such save folder.
fn triforce_tx(save: &Path) -> Option<PathBuf> {
    let s = paths::trimmed(save);
    let parent = paths::parent(Path::new(&s))?;
    if !paths::eq_ignore_case(&paths::file_name(&parent), "save") {
        return None;
    }
    let user = paths::parent(&parent)?;
    Some(user.join("save-tx").join(paths::file_name(Path::new(&s))))
}

/// The six files of any save folder.
pub fn slots_in(save_folder: &Path) -> Vec<SaveSlot> {
    (0..SLOT_COUNT)
        .map(|i| {
            let dir = save_folder.join(format!("slot_{i:02}"));
            let progress = dir.join("progress.sav");
            let caption = dir.join("caption.sav");
            let written = [&progress, &caption].iter().filter(|p| p.is_file()).filter_map(|p| modified(p)).max();
            SaveSlot { index: i, used: progress.is_file(), caption: caption.is_file().then_some(caption), written, folder: dir }
        })
        .collect()
}

/// A folder holding this game's saves.
pub fn is_save_set(dir: &Path) -> bool {
    dir.is_dir() && (dir.join("option.sav").is_file() || dir.join("slot_00").join("progress.sav").is_file() || dir.join("account.sav").is_file())
}

fn is_sav(p: &Path) -> bool {
    let n = paths::file_name(p);
    if cfg!(windows) {
        paths::ends_with_ignore_case(&n, ".sav")
    } else {
        n.ends_with(".sav")
    }
}

/// A save set's name, slots, last write and emptiness.
pub fn describe(name: &str, dir: &Path) -> SaveSet {
    let mut s = SaveSet { name: name.to_string(), folder: dir.to_string_lossy().into_owned(), ..Default::default() };
    if !dir.is_dir() {
        s.empty = true;
        return s;
    }
    s.slots = safe_dirs(dir).iter().filter(|d| paths::starts_with_ignore_case(&paths::file_name(d), "slot_") && d.join("progress.sav").is_file()).count() as i32;
    let files: Vec<PathBuf> = crate::mods::mods::all_files(dir).into_iter().filter(|f| is_sav(f)).collect();
    s.empty = files.is_empty();
    s.last = files.iter().filter_map(|f| modified(f)).max();
    s
}

/// The save an NX2navi game would load, given its game folder or that folder's profile folder. NX2navi keeps the save in
/// <game>\profile\save\<account> (32 hex digits) and commits through <game>\profile\save-tx: a finished commit there (ready-<n>,
/// the highest n) is newer than the account folder until the game's next start swaps it in.
pub fn navi_save(dir: &Path) -> Option<PathBuf> {
    for profile in [dir.join("profile"), dir.to_path_buf()] {
        let saves = profile.join("save");
        if !saves.is_dir() {
            continue;
        }
        let tx = profile.join("save-tx");
        if tx.is_dir() {
            // (the game names them with ten digits, ready-0000000001: its runtime/fs_host.c "ready-%010u", an unsigned 32-bit n)
            if let Some(r) = newest_ready(&tx, 10) {
                return Some(r);
            }
        }
        let mut best: Option<(Option<SystemTime>, PathBuf)> = None;
        for d in safe_dirs(&saves) {
            let n = paths::file_name(&d);
            if n.len() != 32 || !n.chars().all(|c| c.is_ascii_hexdigit()) || !is_save_set(&d) {
                continue;
            }
            let last = describe("", &d).last;
            if best.as_ref().is_none_or(|(b, _)| last > *b) {
                best = Some((last, d));
            }
        }
        if let Some((_, account)) = best {
            return Some(account);
        }
    }
    None
}

/// The game folder NX2navi's launcher built into (<launcher>\data\launcher.json "game_dir").
fn navi_game_dir(launcher: &Path) -> Option<PathBuf> {
    let file = launcher.join("data").join("launcher.json");
    if !file.is_file() {
        return None;
    }
    let v: Value = serde_json::from_str(&paths::read_text(&file).ok()?).ok()?;
    v.get("game_dir").and_then(Value::as_str).filter(|g| !g.is_empty()).map(PathBuf::from)
}

fn pretty(e: &str) -> String {
    match e.to_lowercase().as_str() {
        "eden" => "Eden",
        "yuzu" => "yuzu",
        "suyu" => "suyu",
        "sudachi" => "Sudachi",
        "citron" => "Citron",
        "torzu" => "torzu",
        "eglantine" => "Eglantine",
        "eviloot" => "EvilOOT",
        _ => e,
    }
    .to_string()
}

/// The .exe files the desktop and Start menu shortcuts start (the .lnk read), at most 400 per folder.
fn shortcut_targets() -> Vec<PathBuf> {
    #[cfg(windows)]
    {
        use crate::platform::windows_platform::win::{known_folder, read_link_target};
        use windows_sys::Win32::UI::Shell::{FOLDERID_CommonPrograms, FOLDERID_Desktop, FOLDERID_Programs, FOLDERID_PublicDesktop};
        let mut exes: Vec<PathBuf> = Vec::new();
        for id in [&FOLDERID_Desktop, &FOLDERID_PublicDesktop, &FOLDERID_Programs, &FOLDERID_CommonPrograms] {
            let p = known_folder(id);
            if p.as_os_str().is_empty() || !p.is_dir() {
                continue;
            }
            let all = paths::ends_with_ignore_case(&p.to_string_lossy(), "Programs");
            let links: Vec<PathBuf> = if all {
                crate::mods::mods::all_files(&p)
            } else {
                std::fs::read_dir(&p).map(|l| l.flatten().map(|e| e.path()).filter(|x| x.is_file()).collect()).unwrap_or_default()
            };
            for l in links.into_iter().filter(|l| paths::ends_with_ignore_case(&l.to_string_lossy(), ".lnk")).take(400) {
                if let Some(target) = read_link_target(&l) {
                    let t = PathBuf::from(&target);
                    if paths::ends_with_ignore_case(&target, ".exe") && t.is_file() && !exes.iter().any(|e| paths::eq_ignore_case(&e.to_string_lossy(), &target)) {
                        exes.push(t);
                    }
                }
            }
        }
        exes
    }
    #[cfg(not(windows))]
    {
        Vec::new()
    }
}

/// The fixed drives' roots (DriveInfo.GetDrives, DriveType.Fixed, ready).
fn fixed_drives() -> Vec<PathBuf> {
    #[cfg(windows)]
    {
        use windows_sys::Win32::Storage::FileSystem::{GetDriveTypeW, GetLogicalDrives};
        let mask = unsafe { GetLogicalDrives() };
        (0..26u8)
            .filter(|i| mask & (1 << i) != 0)
            .map(|i| format!("{}:\\", (b'A' + i) as char))
            .filter(|root| {
                let w: Vec<u16> = root.encode_utf16().chain(std::iter::once(0)).collect();
                (unsafe { GetDriveTypeW(w.as_ptr()) }) == 3 && Path::new(root).is_dir()
            })
            .map(PathBuf::from)
            .collect()
    }
    #[cfg(not(windows))]
    {
        Vec::new()
    }
}

/// A chosen folder: the save set it is, an NX2navi save inside it, or the first one inside it (breadth first, 7 levels, at
/// most 4000 folders).
pub fn find_in(dir: &Path) -> Option<PathBuf> {
    if is_save_set(dir) {
        return Some(dir.to_path_buf());
    }
    if let Some(navi) = navi_save(dir) {
        return Some(navi);
    }
    let mut queue = VecDeque::from([(dir.to_path_buf(), 0)]);
    let mut looked = 0;
    while let Some((d, depth)) = queue.pop_front() {
        if looked >= 4000 {
            break;
        }
        looked += 1;
        for s in safe_dirs(&d) {
            if is_save_set(&s) {
                return Some(s);
            }
            if depth < 7 {
                queue.push_back((s, depth + 1));
            }
        }
    }
    None
}

/// The newest finished commit waiting beside a Triforce save folder (save-tx\<uid>\ready-n), or None.
fn waiting_commit(save: &Path) -> Option<PathBuf> {
    let tx = triforce_tx(save)?;
    if !tx.is_dir() {
        return None;
    }
    newest_ready(&tx, 9)
}

fn copy_tree(from: &Path, to: &Path) -> Result<()> {
    std::fs::create_dir_all(to)?;
    let mut dirs = Vec::new();
    for e in std::fs::read_dir(from)? {
        let p = e?.path();
        if p.is_dir() {
            dirs.push(p);
        } else {
            std::fs::copy(&p, to.join(paths::file_name(&p)))?;
        }
    }
    for d in dirs {
        copy_tree(&d, &to.join(paths::file_name(&d)))?;
    }
    Ok(())
}

/// A label as a folder name: the characters a file name may not hold, and spaces, as '-'.
fn safe_label(label: &str) -> String {
    let invalid = |c: char| if cfg!(windows) { (c as u32) < 32 || "\"<>|:*?\\/".contains(c) } else { c == '\0' || c == '/' };
    label.chars().map(|c| if invalid(c) || c == ' ' { '-' } else { c }).collect()
}

impl Saves {
    /// The saves of a context.
    pub fn new(ctx: &TriforceContext) -> Self {
        Self { ctx: ctx.clone() }
    }

    /// Triforce's save folder for a game folder.
    pub fn triforce_folder(&self, game: &Path) -> PathBuf {
        self.ctx.platform().save_folder(game, TRIFORCE_UID)
    }

    /// The save Triforce would load at its next start: a finished commit still waiting, else the save folder.
    pub fn triforce_newest(&self, game: &Path) -> PathBuf {
        let folder = self.triforce_folder(game);
        if let Some(tx) = triforce_tx(&folder).filter(|t| t.is_dir()) {
            if let Some(r) = newest_ready(&tx, 9) {
                return r;
            }
        }
        folder
    }

    /// The six files of a game folder's save, as the game would load them (a waiting commit first).
    pub fn slots(&self, game: &Path) -> Vec<SaveSlot> {
        slots_in(&self.triforce_newest(game))
    }

    /// The file saved last: the one whose caption.sav was written last (DESIGN 7 "Newest save"), None when none is used.
    pub fn newest(&self, game: &Path) -> Option<SaveSlot> {
        let mut best: Option<(Option<SystemTime>, SaveSlot)> = None;
        for s in self.slots(game).into_iter().filter(|s| s.used) {
            let t = match &s.caption {
                Some(c) => modified(c),
                None => s.written,
            };
            if best.as_ref().is_none_or(|(b, _)| t > *b) {
                best = Some((t, s));
            }
        }
        best.map(|(_, s)| s)
    }

    /// Every save of this game found on this PC, newest first: the emulators' usual folders, the folders of programs the
    /// desktop and Start menu start (portable emulators keep a "user" folder beside them), Ryujinx's numbered saves, and
    /// NX2navi's games. A test run looks only in its own Roaming and Local folders (no drives, no shortcuts).
    pub fn find_emulator_saves(&self) -> Vec<SaveSet> {
        let mut found: Vec<SaveSet> = Vec::new();
        let mut seen: Vec<String> = Vec::new();
        let mut add = |name: &str, dir: &Path| {
            if !is_save_set(dir) {
                return;
            }
            let full = paths::trimmed(&paths::full_path_or_same(dir));
            if !seen.iter().any(|s| paths::path_eq(s, &full)) {
                seen.push(full.clone());
                found.push(describe(name, Path::new(&full)));
            }
        };
        fn nand(add: &mut dyn FnMut(&str, &Path), name: &str, root: &Path) {
            // (root\nand\user\save\0000000000000000\<user>\<title>)
            let users = root.join("nand").join("user").join("save").join("0000000000000000");
            for u in safe_dirs(&users) {
                add(name, &u.join(TITLE_ID));
            }
        }
        fn ryujinx(add: &mut dyn FnMut(&str, &Path), name: &str, root: &Path) {
            // (root\bis\user\save\<index>\0; the title is not checked)
            for s in safe_dirs(&root.join("bis").join("user").join("save")) {
                add(name, &s.join("0"));
            }
        }
        fn navi(add: &mut dyn FnMut(&str, &Path), game: &Path) {
            if let Some(save) = navi_save(game) {
                add("NX2navi", &save);
            }
        }
        fn navi_launcher(add: &mut dyn FnMut(&str, &Path), launcher: &Path) {
            navi(add, &launcher.join("game"));
            if let Some(game) = navi_game_dir(launcher) {
                navi(add, &game);
            }
        }
        let ctx = &self.ctx;
        let (roaming, local) = ctx.platform().emulator_data_roots();
        let test = ctx.test_root().is_some();
        if ctx.is_windows() {
            navi_launcher(&mut add, &local.join("Programs").join("NX2navi"));
            if !test {
                for drive in fixed_drives() {
                    navi(&mut add, &drive.join("Games").join("NX2navi"));
                }
            }
            for e in EMULATORS {
                let root = roaming.join(e);
                if e == "Ryujinx" {
                    ryujinx(&mut add, "Ryujinx", &root);
                } else {
                    nand(&mut add, &pretty(e), &root);
                }
            }
            // (portable copies: the programs the shortcuts start)
            for exe in if test { Vec::new() } else { shortcut_targets() } {
                let Some(dir) = paths::parent(&exe) else { continue };
                let name = format!("{} ({})", paths::file_stem(&exe), dir.display());
                nand(&mut add, &name, &dir.join("user"));
                ryujinx(&mut add, &name, &dir.join("portable"));
                navi(&mut add, &dir);
                navi_launcher(&mut add, &dir);
            }
        } else {
            // (Linux, docs/saves.md: ~/.local/share/<emu>, ~/.config/Ryujinx, the Flatpaks' own folders; NX2navi's AppImage builds
            // into ~/Games/Ocarina. Guess-level beyond docs/saves.md: check on a Deck)
            let home = ctx.test_root().map(Path::to_path_buf).unwrap_or_else(|| PathBuf::from(std::env::var("HOME").unwrap_or_default()));
            for e in EMULATORS.iter().filter(|e| **e != "Ryujinx") {
                nand(&mut add, &pretty(e), &roaming.join(e));
                nand(&mut add, &pretty(e), &roaming.join(e.to_lowercase()));
            }
            ryujinx(&mut add, "Ryujinx", &local.join("Ryujinx"));
            if !test {
                let flat = home.join(".var").join("app");
                for (id, emu) in [("dev.eden_emu.eden", "eden"), ("org.yuzu_emu.yuzu", "yuzu"), ("org.suyu_emu.suyu", "suyu"), ("org.citron_emu.citron", "citron")] {
                    nand(&mut add, &format!("{} (Flatpak)", pretty(emu)), &flat.join(id).join("data").join(emu));
                }
                ryujinx(&mut add, "Ryujinx (Flatpak)", &flat.join("org.ryujinx.Ryujinx").join("config").join("Ryujinx"));
            }
            navi(&mut add, &home.join("Games").join("Ocarina"));
        }
        // (newest first; the same time keeps the order found)
        found.sort_by_key(|s| std::cmp::Reverse(s.last));
        found
    }

    /// A game or emulator that has these saves open (it would write over the copy when it closes): its name, or None. In a test
    /// run only a program started from inside the test folder counts.
    pub fn running_game(&self) -> Option<String> {
        // ("ocarina" is the program NX2navi builds)
        let names = ["Triforce", "hookshot", "EvilOOT", "eden", "yuzu", "suyu", "sudachi", "citron", "torzu", "Ryujinx", "ocarina"];
        for p in self.ctx.platform().find_processes(&names) {
            let counts = match self.ctx.test_root() {
                None => true,
                Some(t) => p.exe.as_ref().is_some_and(|e| TriforceContext::inside(t, e)),
            };
            if counts {
                return Some(if p.name == "ocarina" { "NX2navi".into() } else { p.name });
            }
        }
        None
    }

    /// Copies one save set over another: the destination's old files are copied to the backup folder first (nothing is merged
    /// slot by slot: the copy is exactly the source). Returns the backup folder, or None when there was nothing to back up. The
    /// games' save locks are held across all of it (save_lock), and the copy is made as <save>.partial and swapped in once
    /// complete (Partial): a copy that fails or is cut off leaves the destination as it was. TRIFORCE_SAVE_LOCK=0: no lock.
    pub fn copy(&self, from: &Path, to: &Path, backup_root: &Path, label: &str) -> Result<Option<PathBuf>> {
        let ctx = &self.ctx;
        let src = PathBuf::from(paths::trimmed(&paths::full_path(from)?));
        let dst = PathBuf::from(paths::trimmed(&paths::full_path(to)?));
        ctx.require(&dst)?;
        if TriforceContext::same_path(&src, &dst) {
            bail!("That is the same save folder.");
        }
        // ((Triforce, 11-26) one inside the other: the copy would copy itself without end, or replace the folder it reads)
        if TriforceContext::inside(&src, &dst) || TriforceContext::inside(&dst, &src) {
            bail!("One of those save folders is inside the other.");
        }
        let locking = ctx.env("TRIFORCE_SAVE_LOCK").as_deref() != Some("0");
        let _dst_lock = if locking { save_lock::take(&dst)? } else { None };
        let same_lock = match (save_lock::path_of(&src), save_lock::path_of(&dst)) {
            (Some(a), Some(b)) => paths::eq_ignore_case(&a.to_string_lossy(), &b.to_string_lossy()),
            (None, None) => true,
            _ => false,
        };
        let _src_lock = if locking && !same_lock { save_lock::take(&src)? } else { None };
        let partial = Partial::new(ctx.platform().clone());
        Partial::recover(&dst);
        let staged = partial.stage(&src, &dst)?;
        let safe = safe_label(label);
        let stamp = chrono::Local::now().format("%Y-%m-%d_%H-%M-%S").to_string();
        let backed = (|| -> Result<Option<PathBuf>> {
            let mut backup = None;
            if dst.is_dir() && std::fs::read_dir(&dst)?.next().is_some() {
                let b = backup_root.join(format!("{stamp}_{safe}"));
                ctx.require(&b)?;
                std::fs::create_dir_all(&b)?;
                copy_tree(&dst, &b)?;
                backup = Some(b);
            }
            // ((Triforce, 11-26) into Triforce: a finished commit still waiting (save-tx\<uid>\ready-n) is the newest save, the
            // one the game would load next, and it is taken away below. It is backed up too, as a save of its own)
            if let Some(waiting) = waiting_commit(&dst) {
                let newest = backup_root.join(format!("{stamp}_{safe}-newest"));
                ctx.require(&newest)?;
                std::fs::create_dir_all(&newest)?;
                copy_tree(&waiting, &newest)?;
                backup.get_or_insert(newest);
            }
            Ok(backup)
        })();
        let backup = match backed {
            Ok(b) => b,
            Err(e) => {
                Partial::remove(&staged);
                return Err(e);
            }
        };
        partial.swap_in(&staged, &dst)?;
        // (into Triforce: its working copy and any finished commit still waiting belong to the save that was replaced, and the
        // game would put such a commit over the copy at its next start)
        if let Some(tx) = triforce_tx(&dst).filter(|t| t.is_dir()) {
            let _ = std::fs::remove_dir_all(&tx);
        }
        Ok(backup)
    }

    fn refuse(&self) -> Result<()> {
        if let Some(running) = self.running_game() {
            return Err(SavesException(format!("Close {running} first: it would write its own saves back over the copy when it closes.")).into());
        }
        Ok(())
    }

    /// Bring saves in: a found (or chosen) save set becomes Triforce's; Triforce's own are backed up first, into
    /// <install>\save-backups\<date>_Triforce-before-<name>. Refused while a game or emulator runs. Returns the backup folder.
    /// (Blocking: the App runs it on a thread of its own.)
    pub fn import(&self, from: &SaveSet, game: &Path) -> Result<Option<PathBuf>> {
        self.refuse()?;
        if from.empty || !is_save_set(Path::new(&from.folder)) {
            return Err(SavesException("That folder has no saves to bring in.".into()).into());
        }
        let backup = self.copy(Path::new(&from.folder), &self.triforce_folder(game), &self.ctx.save_backups_folder(), &format!("Triforce before {}", from.name))?;
        self.ctx.log().write(&format!("saves: {} -> Triforce{}", from.folder, backup.as_ref().map(|b| format!(" (backup {})", b.display())).unwrap_or_default()));
        Ok(backup)
    }

    /// Copy saves out: Triforce's newest save becomes the target's; the target's are backed up first. Returns the backup
    /// folder. (Blocking: the App runs it on a thread of its own.)
    pub fn export(&self, game: &Path, to: &SaveSet) -> Result<Option<PathBuf>> {
        self.refuse()?;
        let source = self.triforce_newest(game);
        if !is_save_set(&source) {
            return Err(SavesException("Triforce has no saves yet to take out.".into()).into());
        }
        let backup = self.copy(&source, Path::new(&to.folder), &self.ctx.save_backups_folder(), &format!("{} before Triforce", to.name))?;
        self.ctx.log().write(&format!("saves: Triforce -> {}{}", to.folder, backup.as_ref().map(|b| format!(" (backup {})", b.display())).unwrap_or_default()));
        Ok(backup)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn tx_and_labels() {
        let save = Path::new("/g/user/save/abc");
        assert_eq!(triforce_tx(save), Some(PathBuf::from("/g/user").join("save-tx").join("abc")));
        assert_eq!(triforce_tx(Path::new("/g/user/other/abc")), None);
        assert_eq!(safe_label("Triforce before Eden"), "Triforce-before-Eden");
        assert_eq!(pretty("EVILOOT"), "EvilOOT");
    }
}
