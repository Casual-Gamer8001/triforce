//! Ports `launcher/Logic/Mods/ModManager.cs`: a game folder's mods folder: list, on/off, order, remove, add from an archive,
//! and the "Build again to apply" mark (old Mods.cs and Shell.Mods.cs, with their hooks as instance settings rather than
//! statics).

use std::fmt;
use std::fs::{File, OpenOptions};
use std::io::{BufRead, BufReader, Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::Arc;
use std::time::{Duration, SystemTime};

use anyhow::Result;
use serde_json::Value;

use crate::game::Game;
use crate::mods::mods::{self, Mod, ModInfo, ModsException};
use crate::paths;
use crate::triforce_context::TriforceContext;

/// The launcher would have written outside the mods folder, and did not (InvalidOperationException: never caught as a
/// ModsException).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct NotWritten(pub String);
impl fmt::Display for NotWritten {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.0)
    }
}
impl std::error::Error for NotWritten {}

/// The question "does the game of this game folder run?".
pub type GameRunsFn = Arc<dyn Fn(&Path) -> bool + Send + Sync>;
/// The tar that reads .7z and .rar, None when there is none.
pub type TarFn = Arc<dyn Fn() -> Option<PathBuf> + Send + Sync>;

/// A game folder's mods folder.
pub struct ModManager {
    ctx: TriforceContext,
    /// The most an archive may unpack to (the game's own RomFS is 12 GB in 18,000 files).
    pub max_bytes: i64,
    /// The most files it may hold.
    pub max_files: usize,
    /// Does the game of this game folder run? Asked before every change (a test puts its own answer here).
    pub game_runs: GameRunsFn,
    /// The tar that reads .7z and .rar: Windows' own System32\tar.exe (bsdtar), never whatever "tar" the PATH names; Linux
    /// bsdtar (libarchive) when installed: GNU tar reads neither. None: none.
    pub tar: TarFn,
}

fn mx(s: impl Into<String>) -> anyhow::Error {
    ModsException(s.into()).into()
}

/// The tar of this system (see ModManager::tar).
pub fn default_tar() -> Option<PathBuf> {
    #[cfg(windows)]
    {
        let root = std::env::var_os("SystemRoot").or_else(|| std::env::var_os("windir")).map(PathBuf::from).unwrap_or_else(|| PathBuf::from(r"C:\Windows"));
        let tar = root.join("System32").join("tar.exe");
        tar.is_file().then_some(tar)
    }
    #[cfg(not(windows))]
    {
        ["/usr/bin/bsdtar", "/bin/bsdtar", "/usr/local/bin/bsdtar"].iter().map(PathBuf::from).find(|p| p.is_file())
    }
}

/// The Character tab's colours for Link (C#: LinkColors.ModFolder).
pub const LINK_COLORS_FOLDER: &str = "~Link colors";
/// The Character tab's colours for Linkle (C#: LinkColors.LinkleFolder).
pub const LINKLE_COLORS_FOLDER: &str = "~Linkle colors";
/// The start of a Randomizer seed's folder (C#: Randomizer.Last + Randomizer.Prefix).
pub const RANDOMIZER_SEED_PREFIX: &str = "~Randomizer ";

fn same(a: &str, b: &str) -> bool {
    paths::path_eq(a, b)
}

fn hex8() -> String {
    uuid::Uuid::new_v4().simple().to_string()[..8].to_string()
}

/// Path.GetFullPath(path).TrimEnd('\\', '/').
fn full(path: &Path) -> String {
    paths::trimmed(&paths::full_path_or_same(path))
}

fn parent_of(path: &str) -> Option<PathBuf> {
    paths::parent(Path::new(path))
}

/// The folders in a folder (Directory.GetDirectories: links to folders too), none when it cannot be read.
fn folders(dir: &Path) -> Vec<PathBuf> {
    let Ok(list) = std::fs::read_dir(dir) else { return Vec::new() };
    list.flatten().map(|e| e.path()).filter(|p| p.is_dir()).collect()
}

fn is_io(e: &anyhow::Error) -> bool {
    e.downcast_ref::<std::io::Error>().is_some()
}

/// The error's message as the C# showed it (an io error's without its os error number).
fn message(e: &anyhow::Error) -> String {
    match e.downcast_ref::<std::io::Error>() {
        Some(io) => {
            let s = io.to_string();
            match s.find(" (os error ") {
                Some(i) => s[..i].to_string(),
                None => s,
            }
        }
        None => e.to_string(),
    }
}

/// The external attributes of a zip's entries, in the order of its central directory (the zip crate does not give them raw).
fn external_attributes(zip: &Path) -> Result<Vec<u32>> {
    let mut f = File::open(zip)?;
    let len = f.metadata()?.len();
    let tail = len.min(22 + 65535 + 20);
    f.seek(SeekFrom::Start(len - tail))?;
    let mut buf = vec![0u8; tail as usize];
    f.read_exact(&mut buf)?;
    let u16_at = |b: &[u8], i: usize| u16::from_le_bytes([b[i], b[i + 1]]) as u64;
    let u32_at = |b: &[u8], i: usize| u32::from_le_bytes([b[i], b[i + 1], b[i + 2], b[i + 3]]) as u64;
    let u64_at = |b: &[u8], i: usize| u64::from_le_bytes(b[i..i + 8].try_into().unwrap_or([0; 8]));
    let Some(e) = (0..buf.len().saturating_sub(21)).rev().find(|&i| u32_at(&buf, i) == 0x0605_4b50) else { anyhow::bail!("End of Central Directory record could not be found.") };
    let eocd = len - tail + e as u64;
    let (mut count, mut size) = (u16_at(&buf, e + 10), u32_at(&buf, e + 12));
    let mut cd_end = eocd;
    if (count == 0xFFFF || size == 0xFFFF_FFFF) && e >= 20 && u32_at(&buf, e - 20) == 0x0706_4b50 {
        let at = u64_at(&buf, e - 20 + 8);
        let mut r = [0u8; 56];
        f.seek(SeekFrom::Start(at))?;
        f.read_exact(&mut r)?;
        if u32_at(&r, 0) == 0x0606_4b50 {
            count = u64_at(&r, 32);
            size = u64_at(&r, 40);
            cd_end = at;
        }
    }
    // (where the directory lies by its size, before its end: data in front of the zip moves it from where it says)
    let start = cd_end.checked_sub(size).ok_or_else(|| anyhow::anyhow!("The central directory is corrupt."))?;
    let mut cd = vec![0u8; size as usize];
    f.seek(SeekFrom::Start(start))?;
    f.read_exact(&mut cd)?;
    let mut out = Vec::new();
    let mut i = 0usize;
    while out.len() < count as usize && i + 46 <= cd.len() && u32_at(&cd, i) == 0x0201_4b50 {
        out.push(u32_at(&cd, i + 38) as u32);
        i += 46 + (u16_at(&cd, i + 28) + u16_at(&cd, i + 30) + u16_at(&cd, i + 32)) as usize;
    }
    Ok(out)
}

/// tar with these words: its lines (at most so many: one more and it is stopped), its exit code, what it said of errors.
fn run(exe: &Path, arguments: &[&str], dir: &Path, most: usize) -> Result<(i32, Vec<String>, String)> {
    let mut si = Command::new(exe);
    si.args(arguments).current_dir(dir).stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::piped());
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        si.creation_flags(crate::platform::windows_platform::CREATE_NO_WINDOW);
    }
    let mut p = si.spawn()?;
    let err = p.stderr.take().map(|mut e| {
        std::thread::spawn(move || {
            let mut s = Vec::new();
            let _ = e.read_to_end(&mut s);
            String::from_utf8_lossy(&s).into_owned()
        })
    });
    let mut lines = Vec::new();
    if let Some(out) = p.stdout.take() {
        let mut r = BufReader::new(out);
        let mut buf = Vec::new();
        loop {
            buf.clear();
            match r.read_until(b'\n', &mut buf) {
                Ok(0) | Err(_) => break,
                Ok(_) => {}
            }
            let line = String::from_utf8_lossy(&buf).trim_end_matches(['\r', '\n']).to_string();
            if line.is_empty() {
                continue;
            }
            lines.push(line);
            if lines.len() > most && most > 0 {
                let _ = p.kill();
                break;
            }
        }
    }
    let status = p.wait()?;
    let said = err.and_then(|t| t.join().ok()).unwrap_or_default();
    let code = if lines.len() > most && most > 0 { 0 } else { status.code().unwrap_or(-1) };
    Ok((code, lines, said))
}

fn reason(error: &str, code: i32) -> String {
    match error.replace('\r', "").split('\n').map(str::trim).find(|l| !l.is_empty()) {
        Some(line) => mods::short(line),
        None => format!("exit code {code}"),
    }
}

fn by_hand(kind: &str) -> String {
    format!(" Unpack the {kind} file yourself and put the mod's folder (the one that holds romfs) into the mods folder.")
}

/// dir\name, or the first of "name (2)", "name (3)" ... that is not there.
pub fn free(dir: &Path, name: &str) -> PathBuf {
    let mut k = 1;
    loop {
        let path = dir.join(if k == 1 { name.to_string() } else { format!("{name} ({k})") });
        if std::fs::symlink_metadata(&path).is_err() {
            return path;
        }
        k += 1;
    }
}

/// Empties and removes a folder, quietly: a link in it is removed as a link, read-only files lose that first.
pub fn empty(dir: &Path) {
    if let Ok(list) = std::fs::read_dir(dir) {
        for e in list.flatten() {
            let p = e.path();
            let Ok(m) = std::fs::symlink_metadata(&p) else { continue };
            if m.permissions().readonly() {
                let mut perm = m.permissions();
                #[allow(clippy::permissions_set_readonly_false)]
                perm.set_readonly(false);
                let _ = std::fs::set_permissions(&p, perm);
            }
            let link = mods::is_link(&p);
            if p.is_dir() && !link {
                empty(&p);
            } else if p.is_dir() || (link && m.is_dir()) {
                let _ = std::fs::remove_dir(&p);
            } else {
                let _ = std::fs::remove_file(&p);
            }
        }
    }
    let _ = std::fs::remove_dir(dir);
}

/// triforce_mod.json beside a mod, when it came from GameBanana (the old Setup did not read it: vk_mods.h's mismatch).
pub fn read_info(dir: &Path) -> Option<ModInfo> {
    let file = dir.join("triforce_mod.json");
    if !file.is_file() {
        return None;
    }
    let r: Value = serde_json::from_str(&paths::read_text(&file).ok()?).ok()?;
    let s = |n: &str| r.get(n).and_then(Value::as_str).map(str::to_string);
    let n = |n: &str| r.get(n).and_then(Value::as_i64).unwrap_or(0);
    Some(ModInfo {
        name: s("name"),
        author: s("author"),
        page: s("page"),
        game_banana_id: n("gamebanana_id"),
        wip: s("gamebanana_model").as_deref() == Some("Wip"),
        file: s("file"),
        file_date: n("file_date"),
    })
}

fn walk(dir: &Path, rel: &str, depth: usize, off_above: Option<&str>, found: &mut Vec<Mod>, carried: bool) {
    let folder = if depth > 0 { paths::file_name(dir) } else { String::new() };
    let (is_off, number, name) = mods::parse(&folder);
    // (romfs and exefs make a folder a mod for the game, whatever they are; a cheats folder for the build)
    let has = |part: &str| dir.join(part).is_dir() || part != "cheats" && dir.join(part).is_file();
    if depth > 0 && mods::PARTS.iter().any(|p| has(p)) {
        let mut m = Mod {
            path: dir.to_string_lossy().into_owned(),
            rel: rel.to_string(),
            top: rel.split('/').next().unwrap_or("").to_string(),
            folder: folder.clone(),
            name: if name.is_empty() { folder.clone() } else { name },
            number,
            on: off_above.is_none() && !is_off,
            off_above: off_above.map(str::to_string),
            info: read_info(dir),
            ..Default::default()
        };
        if carried {
            fill(&mut m);
        }
        found.push(m);
        return;
    }
    if depth >= 4 {
        return;
    }
    let above = off_above.map(str::to_string).or_else(|| is_off.then(|| folder.clone()));
    for sub in folders(dir) {
        let child = paths::file_name(&sub);
        if child.is_empty() || child.starts_with('.') {
            continue;
        }
        let r = if rel.is_empty() { child.clone() } else { format!("{rel}/{child}") };
        walk(&sub, &r, depth + 1, above.as_deref(), found, carried);
    }
}

/// What a mod carries: its RomFS files as the game indexes them (32 folders deep, a link to a folder left out, the romfs folder
/// itself too when it is one), and how many files its exefs and cheats folders hold.
fn fill(m: &mut Mod) {
    let romfs = Path::new(&m.path).join("romfs");
    if romfs.is_dir() {
        if mods::is_link(&romfs) {
            m.romfs_is_link = true;
        } else {
            index(m, &romfs, "", 0);
        }
    }
    m.files.sort();
    m.patches = count(&Path::new(&m.path).join("exefs"));
    m.cheats = count(&Path::new(&m.path).join("cheats"));
}

fn index(m: &mut Mod, dir: &Path, rel: &str, depth: usize) {
    if depth > 32 {
        return;
    }
    let Ok(list) = std::fs::read_dir(dir) else { return };
    for e in list.flatten() {
        let p = e.path();
        let is_dir = p.is_dir();
        if is_dir && mods::is_link(&p) {
            continue;
        }
        let name = e.file_name().to_string_lossy().into_owned();
        let path = if rel.is_empty() { name } else { format!("{rel}/{name}") };
        if is_dir {
            index(m, &p, &path, depth + 1);
        } else {
            m.files.push(mods::key(&path));
            if let Ok(md) = std::fs::metadata(&p) {
                m.bytes += md.len() as i64;
            }
        }
    }
}

fn count(dir: &Path) -> i32 {
    if dir.is_dir() && !mods::is_link(dir) {
        mods::all_files(dir).len() as i32
    } else {
        0
    }
}

/// The folder of what was unpacked that is the mod: the one that holds romfs, exefs or cheats, looked for four folders down
/// as the game looks. None, several (a download with versions to choose from) or one for another game are said so.
fn find_root(into: &Path) -> Result<PathBuf> {
    fn look(dir: &Path, depth: usize, found: &mut Vec<PathBuf>) {
        if mods::PARTS.iter().any(|p| dir.join(p).is_dir()) {
            found.push(dir.to_path_buf());
            return;
        }
        if depth >= 4 {
            return;
        }
        for sub in folders(dir) {
            look(&sub, depth + 1, found);
        }
    }
    let mut found = Vec::new();
    look(into, 0, &mut found);
    if found.is_empty() {
        return Err(mx("The archive holds no romfs, exefs or cheats folder, so the launcher cannot tell where the mod's files belong. Nothing was added. \
             (A mod's files go into mods\\<name>\\romfs, laid out as the game's own files are.)"));
    }
    if found.len() > 1 {
        let names: Vec<String> = found.iter().take(4).map(|f| paths::file_name(f)).collect();
        return Err(mx(format!(
            "The archive holds {} mods ({}{}), most likely versions to choose from. Nothing was added. Unpack it yourself and put the one you want into the mods folder.",
            found.len(),
            names.join(", "),
            if found.len() > 4 { ", ..." } else { "" }
        )));
    }
    // (an emulator's layout, ...\contents\<title id>\romfs: made for the game of that number)
    let title = paths::file_name(&found[0]);
    if !same(&full(&found[0]), &full(into)) && title.len() == 16 && title.chars().all(|c| c.is_ascii_hexdigit()) && !title.eq_ignore_ascii_case(mods::TITLE_ID) {
        return Err(mx(format!(
            "The archive holds a mod for another game (title {}), not for this one ({}). Nothing was added.",
            title.to_ascii_uppercase(),
            mods::TITLE_ID
        )));
    }
    Ok(found.swap_remove(0))
}

impl ModManager {
    /// The mods of a context's game folders.
    pub fn new(ctx: &TriforceContext) -> Self {
        let c = ctx.clone();
        Self {
            ctx: ctx.clone(),
            max_bytes: 32_i64 << 30,
            max_files: 200_000,
            game_runs: Arc::new(move |folder| Game::new(&c).is_running(folder)),
            tar: Arc::new(default_tar),
        }
    }

    // ---- only inside the mods folder ----

    /// Is the path the mods folder or inside it? Every folder made, renamed or written to is asked this first.
    pub fn inside(mods: &Path, path: &Path) -> bool {
        TriforceContext::inside(mods, path)
    }

    fn within(&self, mods: &Path, path: &Path) -> Result<()> {
        if !Self::inside(mods, path) {
            return Err(NotWritten(format!("The launcher would have written outside the mods folder ({}), and did not.", path.display())).into());
        }
        self.ctx.require(path)
    }

    fn make_folder(&self, mods: &Path, dir: &Path) -> Result<()> {
        self.within(mods, dir)?;
        std::fs::create_dir_all(dir)?;
        Ok(())
    }

    fn move_folder(&self, mods: &Path, from: &Path, to: &Path) -> Result<()> {
        self.within(mods, from)?;
        self.within(mods, to)?;
        std::fs::rename(from, to)?;
        Ok(())
    }

    fn refuse(&self, mods: &Path) -> Result<()> {
        let f = full(mods);
        let game = parent_of(&f).unwrap_or_else(|| mods.to_path_buf());
        if (self.game_runs)(&game) {
            return Err(mx("Close the game first. Mods are added, switched, ordered and removed only while it is not running."));
        }
        Ok(())
    }

    fn game_of(mods: &Path) -> PathBuf {
        parent_of(&full(mods)).unwrap_or_default()
    }

    // ---- the list ----

    /// The mods of a mods folder as the game finds them (host/mods.c find_mods), those that are off too, in the order the game
    /// loads them: the last one wins a file two of them carry. carried: false leaves out what each mod carries.
    pub fn list(&self, mods: &Path, carried: bool) -> Vec<Mod> {
        let mut found = Vec::new();
        if mods.is_dir() {
            walk(mods, "", 0, None, &mut found, carried);
        }
        // (the game's order among the mods that are on; one that is off keeps the place it would have without its switch)
        found.sort_by(|a, b| {
            let c = mods::compare(&mods::place(&a.rel), &mods::place(&b.rel));
            if c != 0 {
                c.cmp(&0)
            } else {
                a.rel.cmp(&b.rel)
            }
        });
        found
    }

    /// The mods of a game folder.
    pub fn list_game(&self, game: &Path, carried: bool) -> Vec<Mod> {
        self.list(&mods::folder_of(game), carried)
    }

    /// The file the game reads for one of its RomFS paths ("Sound/Resource/x.bwav"): that of the last mod, among those that
    /// are on, that carries it (a link to a folder not followed, the romfs folder itself neither when it is one), else the
    /// game's own under <game>\romfs. None when neither has it. (For the game's own sounds and music the App plays.)
    pub fn romfs_file(&self, game: &Path, rel: &str) -> Option<PathBuf> {
        let rel = rel.replace('\\', "/");
        let parts: Vec<&str> = rel.split('/').filter(|p| !p.is_empty()).collect();
        if parts.is_empty() || parts.iter().any(|p| *p == "." || *p == ".." || p.contains(':')) {
            return None;
        }
        let in_ = |romfs: PathBuf| -> Option<PathBuf> {
            let mut at = romfs;
            for (i, p) in parts.iter().enumerate() {
                if !at.is_dir() || mods::is_link(&at) {
                    return None;
                }
                at = at.join(p);
                if i == parts.len() - 1 {
                    return at.is_file().then_some(at);
                }
            }
            None
        };
        for m in self.list(&mods::folder_of(game), false).iter().rev().filter(|m| m.on) {
            if let Some(theirs) = in_(Path::new(&m.path).join("romfs")) {
                return Some(theirs);
            }
        }
        let own = parts.iter().fold(game.join("romfs"), |p, part| p.join(part));
        own.is_file().then_some(own)
    }

    // ---- what the game must be built again for ----

    /// The mark of the mods' code the game folder was last built with (ModsBuilt "<game>|<mark>"), None when none is kept for it.
    pub fn built_mark(&self, game: &Path) -> Option<String> {
        let kept = self.ctx.settings().mods_built()?;
        let g = format!("{}|", game.to_string_lossy());
        paths::starts_with_ignore_case(&kept, &g).then(|| kept.chars().skip(g.chars().count()).collect())
    }

    /// A build of this game folder ended well: its mods' code patches are in it as they are now.
    pub fn mark_built(&self, game: &Path) -> Result<()> {
        let mark = format!("{}|{}", game.to_string_lossy(), mods::code_state(&self.list_game(game, true)));
        self.ctx.settings().set_mods_built(Some(&mark))
    }

    /// A mod with code patches changed before any build was marked: built in or not, the game is not as its mods are.
    pub fn mark_changed(&self, game: &Path) -> Result<()> {
        if self.built_mark(game).is_none() {
            self.ctx.settings().set_mods_built(Some(&format!("{}|changed", game.to_string_lossy())))?;
        }
        Ok(())
    }

    /// "Build again to apply" (old Shell.Mods.cs ModsRefresh): the code patches of the mods that are on are not the ones of the
    /// last build. Then BuildRunner with BuildRequest::update(game) (refused while the game runs).
    pub fn needs_rebuild(&self, game: &Path) -> bool {
        mods::needs_build(&mods::code_state(&self.list_game(game, true)), self.built_mark(game).as_deref())
    }

    // ---- on and off ----

    /// Switches a mod on or off by its folder's name: "-" in front of it, or no - and _ there. Returns its folder now. on_name:
    /// switched on, the folder takes this name in place of its own without the switch (the Randomizer's seeds, which must sort
    /// after the other mods: Randomizer.OnName).
    pub fn set_on(&self, mods: &Path, m: &Mod, on: bool, on_name: Option<&str>) -> Result<PathBuf> {
        self.refuse(mods)?;
        if !Path::new(&m.path).is_dir() {
            return Err(mx(format!("{} is no longer in the mods folder.", m.name)));
        }
        let (off, _, _) = mods::parse(&m.folder);
        if on {
            if let Some(above) = &m.off_above {
                return Err(mx(format!(
                    "{} is inside the folder {}, whose name switches off everything in it. Take the - or _ off that folder's name.",
                    m.name, above
                )));
            }
        }
        if on == !off {
            return Ok(PathBuf::from(&m.path));
        }
        // (an on_name that would be off, or is no plain folder name, is not taken)
        let own = on_name.filter(|n| !n.is_empty() && !n.starts_with('-') && !n.starts_with('_') && !n.contains(['/', '\\']));
        let name = if on { own.map(str::to_string).unwrap_or_else(|| m.folder.trim_start_matches(['-', '_']).to_string()) } else { format!("-{}", m.folder) };
        if name.is_empty() || name.starts_with('.') {
            return Err(mx(format!(
                "Without the {} in front, the folder {} has no name the game looks at. Rename it by hand.",
                m.folder.chars().next().map(String::from).unwrap_or_default(),
                m.folder
            )));
        }
        let target = parent_of(&m.path).unwrap_or_default().join(&name);
        if std::fs::symlink_metadata(&target).is_ok() {
            return Err(mx(format!("There is already a folder named {name} in the mods folder. Rename or remove one of the two first.")));
        }
        if let Err(e) = self.move_folder(mods, Path::new(&m.path), &target) {
            if is_io(&e) {
                return Err(mx(format!(
                    "{} could not be switched {}: {} Close any window that shows its folder and try again.",
                    m.name,
                    if on { "on" } else { "off" },
                    message(&e)
                )));
            }
            return Err(e);
        }
        if m.built() {
            self.mark_changed(&Self::game_of(mods))?;
        }
        self.ctx.log().write(&format!("mods: {} switched {}", m.name, if on { "on" } else { "off" }));
        Ok(target)
    }

    // ---- the order ----

    /// Moves a mod one place: later (it then wins over the mod it passes) or earlier. The folders of the mods folder are
    /// numbered anew, 01- 02- ..., each keeping its own name and its switch; a mod deeper down moves with the folder of the mods
    /// folder it is in. False when it is at that end already. ((12-05) The launcher's own folders (launcher_own) are never
    /// numbered and never move: they keep their names, after the numbered mods.)
    pub fn move_(&self, mods: &Path, m: &Mod, later: bool) -> Result<bool> {
        self.refuse(mods)?;
        if Self::launcher_own(&m.top) {
            return Ok(false);
        }
        let mut tops: Vec<String> = mods::tops(&self.list(mods, true)).into_iter().filter(|t| !Self::launcher_own(t)).collect();
        let Some(at) = tops.iter().position(|t| same(t, &m.top)) else { return Err(mx(format!("{} is no longer in the mods folder.", m.name))) };
        let to = at as i64 + if later { 1 } else { -1 };
        if to < 0 || to >= tops.len() as i64 {
            return Ok(false);
        }
        tops.swap(at, to as usize);
        self.number(mods, &tops)?;
        if m.built() {
            self.mark_changed(&Self::game_of(mods))?;
        }
        Ok(true)
    }

    /// ((Triforce, 12-05) A folder of the mods folder the launcher names and finds by its name, which sorts it last with its "~":
    /// the Character tab's colours (~Link colors, ~Linkle colors) and the Randomizer's seeds (~Randomizer &lt;seed&gt;), on or off. A
    /// reorder numbered them ("05-~Link colors"): the launcher then lost them (the Character tab saw no colours, a new Apply wrote
    /// a second folder) and the game no longer knew ~Link colors (host/mods.c gives way by that name). One a player numbered by
    /// hand is theirs: it moves with the others. (C#: LinkColors.ModFolder, LinkColors.LinkleFolder, Randomizer.Last +
    /// Randomizer.Prefix; tf-features holds them, tf-logic cannot see it: these are the same names, held to them by
    /// tf-features' tests)
    pub fn launcher_own(folder: &str) -> bool {
        let (_, number, name) = mods::parse(folder);
        number.is_none() && (name == LINK_COLORS_FOLDER || name == LINKLE_COLORS_FOLDER || name.starts_with(RANDOMIZER_SEED_PREFIX))
    }

    /// The folders, in this order, under the numbers 01- 02- ... (three digits from a hundred folders on): all of them or, when
    /// one cannot be renamed, none.
    fn number(&self, mods: &Path, tops: &[String]) -> Result<()> {
        let width = if tops.len() >= 100 { 3 } else { 2 };
        let mut plan: Vec<(String, String)> = Vec::new();
        for (i, top) in tops.iter().enumerate() {
            let (_, _, name) = mods::parse(top);
            let switches = &top[..top.len() - top.trim_start_matches(['-', '_']).len()];
            let to = format!("{switches}{:0width$}-{name}", i + 1);
            if *top != to {
                plan.push((top.clone(), to));
            }
        }
        let leaving = |n: &str| plan.iter().any(|(f, _)| paths::eq_ignore_case(f, n));
        for (_, to) in &plan {
            let path = mods.join(to);
            if !leaving(to) && std::fs::symlink_metadata(&path).is_ok() {
                return Err(mx(format!(
                    "There is already something named {to} in the mods folder, where a mod's folder would be renamed to. Rename or remove it first. Nothing was changed."
                )));
            }
        }
        // (a new name that is another folder's old one, two mods of one name changing places: each goes through a name of its
        // own first, one the game does not look at)
        let mut steps: Vec<(String, String)> = Vec::new();
        if plan.iter().any(|(_, t)| leaving(t)) {
            let aside = format!("{}{}-", mods::MOVING, hex8());
            steps.extend(plan.iter().enumerate().map(|(i, (f, _))| (f.clone(), format!("{aside}{i}"))));
            steps.extend(plan.iter().enumerate().map(|(i, (_, t))| (format!("{aside}{i}"), t.clone())));
        } else {
            steps.extend(plan.iter().cloned());
        }
        let mut done: Vec<&(String, String)> = Vec::new();
        for step in &steps {
            if let Err(e) = self.move_folder(mods, &mods.join(&step.0), &mods.join(&step.1)) {
                if !is_io(&e) {
                    return Err(e);
                }
                let mut back = true;
                for (from, to) in done.iter().rev() {
                    if self.move_folder(mods, &mods.join(to), &mods.join(from)).is_err() {
                        back = false;
                    }
                }
                return Err(mx(format!(
                    "The mods could not be put in that order: {}{} Close any window that shows a mod's folder and try again.",
                    message(&e),
                    if back { " Nothing was changed." } else { " Some folders have their new names and some their old ones." }
                )));
            }
            done.push(step);
        }
        Ok(())
    }

    // ---- removing ----

    /// Takes a mod out of the game's sight: its folder moves into mods\.removed (under a free name). Nothing is deleted.
    pub fn remove(&self, mods: &Path, m: &Mod) -> Result<PathBuf> {
        self.refuse(mods)?;
        if !Path::new(&m.path).is_dir() {
            return Err(mx(format!("{} is no longer in the mods folder.", m.name)));
        }
        let bin = mods.join(mods::REMOVED);
        let r = (|| -> Result<PathBuf> {
            self.make_folder(mods, &bin)?;
            let n = m.folder.trim_start_matches(['-', '_']);
            let target = free(&bin, if n.is_empty() { "mod" } else { n });
            self.move_folder(mods, Path::new(&m.path), &target)?;
            if m.built() {
                self.mark_changed(&Self::game_of(mods))?;
            }
            self.ctx.log().write(&format!("mods: {} removed to {}", m.name, target.display()));
            Ok(target)
        })();
        match r {
            Err(e) if is_io(&e) => Err(mx(format!("{} could not be removed: {} Close any window that shows its folder and try again.", m.name, message(&e)))),
            other => other,
        }
    }

    // ---- adding from an archive ----

    /// Adds a mod from a .zip, .7z or .rar file. The archive is unpacked into a folder of its own inside the mods folder (one
    /// the game does not look at), what lies there is checked, the folder that holds romfs, exefs or cheats is looked for, and
    /// only then does that folder move into the mods folder under the mod's name. Anything else ends with a sentence that says
    /// why, and with nothing added. Returns the new mod.
    pub fn add(&self, mods: &Path, archive: &Path, progress: Option<&dyn Fn(f64)>) -> Result<Mod> {
        self.refuse(mods)?;
        let kind = paths::extension(archive).to_lowercase();
        if kind != ".zip" && kind != ".7z" && kind != ".rar" {
            return Err(mx("That is no .zip, .7z or .rar file."));
        }
        if !archive.is_file() {
            return Err(mx(format!("The file is not there: {}", archive.display())));
        }
        let temp = (|| -> Result<PathBuf> {
            self.make_folder(mods, mods)?;
            self.sweep(mods);
            let temp = mods.join(format!("{}{}", mods::ADDING, hex8()));
            self.make_folder(mods, &temp)?;
            Ok(temp)
        })();
        let temp = match temp {
            Ok(t) => t,
            Err(e) if is_io(&e) => return Err(mx(format!("The mods folder could not be written to: {}", message(&e)))),
            Err(e) => return Err(e),
        };
        let r = (|| -> Result<Mod> {
            let into = temp.join("x");
            self.unpack(mods, archive, &into, progress)?;
            let root = find_root(&into)?;
            // (the mod's name: its own folder's in the archive, else the archive's)
            let given = if same(&full(&root), &full(&into)) || mods::generic(&paths::file_name(&root)) { paths::file_stem(archive) } else { paths::file_name(&root) };
            let mut name = mods::clean(&given);
            // (where the folders are numbered, the new mod gets the next number: it loads last, and wins, wherever its name would
            // sort)
            let numbers: Vec<i32> = mods::tops(&self.list(mods, true)).iter().filter_map(|t| mods::parse(t).1).collect();
            if let Some(max) = numbers.iter().max() {
                if mods::parse(&name).1.is_none() {
                    let next = max + 1;
                    name = if next >= 100 { format!("{next:03}-{name}") } else { format!("{next:02}-{name}") };
                }
            }
            let target = free(mods, &name);
            self.move_folder(mods, &root, &target)?;
            if let Some(p) = progress {
                p(1.0);
            }
            let t = target.to_string_lossy();
            let Some(m) = self.list(mods, true).into_iter().find(|m| same(&m.path, &t)) else {
                return Err(mx(format!("The mod was unpacked into {t}, but the game would not find it there.")));
            };
            if m.code() {
                self.mark_changed(&Self::game_of(mods))?;
            }
            self.ctx.log().write(&format!("mods: added {} from {}", m.rel, paths::file_name(archive)));
            Ok(m)
        })();
        self.delete(mods, &temp);
        match r {
            Err(e) if e.downcast_ref::<ModsException>().is_none() && (is_io(&e) || e.downcast_ref::<zip::result::ZipError>().is_some()) => {
                Err(mx(if self.ctx.platform().is_disk_full(&e) {
                    "The disk filled while the archive was unpacked. Nothing was added.".to_string()
                } else {
                    format!("The archive could not be unpacked: {} Nothing was added.", message(&e))
                }))
            }
            other => other,
        }
    }

    /// The archive unpacked into a folder and checked there (names, links, sizes, counts), before anything moves. Public for
    /// tf-features' GameBanana installer, which unpacks its downloads with it (C# GameBananaInstaller calls ModManager.Unpack).
    pub fn unpack(&self, mods: &Path, archive: &Path, into: &Path, progress: Option<&dyn Fn(f64)>) -> Result<()> {
        let kind = paths::extension(archive).to_lowercase();
        if kind == ".zip" {
            self.unpack_zip(mods, archive, into, progress)?;
        } else {
            self.unpack_with_tar(mods, archive, into, &kind)?;
        }
        self.check(into, kind != ".zip")
    }

    /// What an adding that was cut off left in the mods folder a day ago or longer.
    fn sweep(&self, mods: &Path) {
        for d in folders(mods) {
            let n = paths::file_name(&d);
            let Some(rest) = n.strip_prefix(mods::ADDING) else { continue };
            if rest.len() != 8 || !rest.chars().all(|c| c.is_ascii_digit() || ('a'..='f').contains(&c)) {
                continue;
            }
            let old = std::fs::metadata(&d).and_then(|m| m.modified()).ok().and_then(|t| SystemTime::now().duration_since(t).ok()).is_some_and(|age| age > Duration::from_secs(86_400));
            if old {
                self.delete(mods, &d);
            }
        }
    }

    /// Removes the folder an archive was unpacked into, with what is left in it. A link in it is removed as a link.
    fn delete(&self, mods: &Path, dir: &Path) {
        if self.within(mods, dir).is_err() {
            return;
        }
        let f = full(dir);
        let parent = parent_of(&f).map(|p| p.to_string_lossy().into_owned()).unwrap_or_default();
        if !same(&parent, &full(mods)) || !paths::file_name(Path::new(&f)).starts_with(mods::ADDING) {
            return;
        }
        empty(dir);
    }

    fn too_big(&self) -> String {
        format!("The archive unpacks to more than {} GB, the most a mod may take. Nothing was added.", self.max_bytes >> 30)
    }

    /// A zip, with its list checked whole before the first file is written: every name, no links, no two files of one name,
    /// what it says it unpacks to against the bound and against the room on the disk. A file that turns out longer than its
    /// entry said stops the unpacking.
    fn unpack_zip(&self, mods: &Path, archive: &Path, into: &Path, progress: Option<&dyn Fn(f64)>) -> Result<()> {
        let not_zip = |e: &dyn fmt::Display| mx(format!("That is not a zip file the launcher can read ({e}). Nothing was added."));
        let mut zip = match File::open(archive).map_err(anyhow::Error::from).and_then(|f| zip::ZipArchive::new(f).map_err(anyhow::Error::from)) {
            Ok(z) => z,
            Err(e) => return Err(not_zip(&message(&e))),
        };
        let attrs = external_attributes(archive).map_err(|e| not_zip(&e))?;
        let n = zip.len();
        if n > self.max_files {
            return Err(mx(format!("The archive holds {} files, more than the {} a mod may have. Nothing was added.", n, self.max_files)));
        }
        let mut total: i64 = 0;
        let mut seen: Vec<String> = Vec::new();
        let mut names = Vec::with_capacity(n);
        let mut sizes = Vec::with_capacity(n);
        for i in 0..n {
            let e = zip.by_index_raw(i)?;
            let full_name = e.name().to_string();
            if let Some(why) = mods::unsafe_(&full_name, true) {
                return Err(mx(format!("The archive holds {}: \"{}\". Nothing was unpacked.", why, mods::short(&full_name))));
            }
            // (how the zip marks what an entry is: Unix's file type in the high half of its attributes, Windows' in the low)
            let a = attrs.get(i).copied().unwrap_or(0);
            let kind = (a >> 16) & 0xF000;
            if kind == 0xA000 || a & 0x400 != 0 {
                return Err(mx(format!("The archive holds a link (\"{}\"), which could point anywhere on this PC. Nothing was unpacked.", mods::short(&full_name))));
            }
            if kind != 0 && kind != 0x8000 && kind != 0x4000 {
                return Err(mx(format!("The archive holds something that is neither a file nor a folder (\"{}\"). Nothing was unpacked.", mods::short(&full_name))));
            }
            let plain = full_name.replace('\\', "/").split('/').filter(|p| !p.is_empty() && *p != ".").collect::<Vec<_>>().join("/");
            let size = e.size() as i64;
            names.push(full_name.clone());
            sizes.push(size);
            if plain.is_empty() {
                continue;
            }
            if seen.iter().any(|s| paths::eq_ignore_case(s, &plain)) {
                return Err(mx(format!("The archive holds two files of one name (\"{}\"). Nothing was unpacked.", mods::short(&full_name))));
            }
            seen.push(plain);
            total += size;
            if size < 0 || size > self.max_bytes || total > self.max_bytes {
                return Err(mx(self.too_big()));
            }
        }
        if let Some(none) = self.ctx.space_problem("this mod", total + n as i64 * 4096, mods) {
            return Err(mx(none));
        }
        self.make_folder(mods, into)?;
        let root = format!("{}{}", full(into), std::path::MAIN_SEPARATOR);
        let mut written: i64 = 0;
        let mut buffer = vec![0u8; 1 << 16];
        for i in 0..n {
            let name = names[i].replace('\\', "/");
            let dest = paths::full_path(&into.join(name.replace('/', std::path::MAIN_SEPARATOR_STR)))?;
            if !paths::path_starts_with(&format!("{}{}", dest.to_string_lossy(), std::path::MAIN_SEPARATOR), &root) {
                return Err(mx(format!("The archive holds a path that leaves its own folder: \"{}\".", mods::short(&names[i]))));
            }
            self.within(mods, &dest)?;
            if name.ends_with('/') {
                std::fs::create_dir_all(&dest)?;
                continue;
            }
            if let Some(dir) = dest.parent() {
                std::fs::create_dir_all(dir)?;
            }
            let mut size: i64 = 0;
            let mut from = zip.by_index(i)?;
            let time = crate::tools::entry_time(from.last_modified());
            {
                let mut to = OpenOptions::new().write(true).create_new(true).open(&dest)?;
                loop {
                    let k = from.read(&mut buffer)?;
                    if k == 0 {
                        break;
                    }
                    size += k as i64;
                    written += k as i64;
                    if size > sizes[i] || written > self.max_bytes {
                        return Err(mx(format!("The archive unpacks to more than it says (\"{}\"). Nothing was added.", mods::short(&names[i]))));
                    }
                    to.write_all(&buffer[..k])?;
                }
                if let Some(t) = time {
                    let _ = to.set_modified(t);
                }
            }
            if i & 31 == 0 {
                if let Some(p) = progress {
                    p(0.95 * i as f64 / n as f64);
                }
            }
        }
        Ok(())
    }

    /// A .7z or .rar, with the system's bsdtar (Windows' own tar.exe). Its list is asked for first, twice: the names (checked as
    /// a zip's are) and the long form, whose first letter says what each entry is (a link is refused) and whose fifth word is
    /// its size (counted against the bound and the room on the disk). tar then unpacks into the folder, without -P: it refuses
    /// paths that leave it. What lies there afterwards is checked again, as files (check).
    fn unpack_with_tar(&self, mods: &Path, archive: &Path, into: &Path, kind: &str) -> Result<()> {
        let Some(tar) = (self.tar)() else {
            return Err(mx(if cfg!(windows) {
                format!("This PC has no tar.exe in its System32 folder (Windows 10 and 11 bring one), and the launcher opens {kind} files with nothing else.{}", by_hand(kind))
            } else {
                format!("This PC has no bsdtar (libarchive's tar; GNU tar does not read {kind} files).{}", by_hand(kind))
            }));
        };
        self.make_folder(mods, into)?;
        let a = archive.to_string_lossy().into_owned();
        let (code, names, error) = run(&tar, &["-tf", &a], into, self.max_files + 1)?;
        if code != 0 {
            return Err(mx(format!("This PC's tar could not read the {kind} file ({}).{}", reason(&error, code), by_hand(kind))));
        }
        if names.len() > self.max_files {
            return Err(mx(format!("The archive holds more than the {} files a mod may have. Nothing was added.", self.max_files)));
        }
        for n in &names {
            if let Some(why) = mods::unsafe_(n, false) {
                return Err(mx(format!("The archive holds {}: \"{}\". Nothing was unpacked.", why, mods::short(n))));
            }
        }
        let (code2, lines, error2) = run(&tar, &["-tvf", &a], into, self.max_files + 1)?;
        if code2 != 0 || lines.len() != names.len() {
            return Err(mx(format!("This PC's tar could not list the {kind} file ({}).{}", reason(&error2, code2), by_hand(kind))));
        }
        let mut total: i64 = 0;
        for (i, line) in lines.iter().enumerate() {
            let words: Vec<&str> = line.split([' ', '\t']).filter(|w| !w.is_empty()).collect();
            let size = words.get(4).and_then(|w| w.parse::<i64>().ok());
            let Some(size) = size.filter(|s| words.len() >= 6 && words[0].chars().count() >= 10 && *s >= 0) else {
                return Err(mx(format!("This PC's tar lists the {kind} file in a way the launcher cannot read, so it was not unpacked.{}", by_hand(kind))));
            };
            let first = words[0].chars().next().unwrap_or(' ');
            if first == 'l' || first == 'h' {
                return Err(mx(format!("The archive holds a link (\"{}\"), which could point anywhere on this PC. Nothing was unpacked.", mods::short(&names[i]))));
            }
            if first != '-' && first != 'd' {
                return Err(mx(format!("The archive holds something that is neither a file nor a folder (\"{}\"). Nothing was unpacked.", mods::short(&names[i]))));
            }
            total += size;
            if size > self.max_bytes || total > self.max_bytes {
                return Err(mx(self.too_big()));
            }
        }
        if let Some(none) = self.ctx.space_problem("this mod", total + names.len() as i64 * 4096, mods) {
            return Err(mx(none));
        }
        self.within(mods, into)?;
        let i = into.to_string_lossy().into_owned();
        let (code3, _, error3) = run(&tar, &["-xf", &a, "-C", &i], into, 0)?;
        if code3 != 0 {
            return Err(mx(format!("This PC's tar could not unpack the {kind} file ({}). Nothing was added.{}", reason(&error3, code3), by_hand(kind))));
        }
        Ok(())
    }

    /// What an archive unpacked to, looked at as it lies on the disk before any of it moves into the mods folder: no link of any
    /// kind, nothing under a device's name, not more files or bytes than a mod may have.
    fn check(&self, into: &Path, links: bool) -> Result<()> {
        let base = full(into).chars().count() + 1;
        let mut files = 0usize;
        let mut bytes: i64 = 0;
        self.look(into, 0, base, links, &mut files, &mut bytes)
    }

    fn look(&self, dir: &Path, depth: usize, base: usize, links: bool, files: &mut usize, bytes: &mut i64) -> Result<()> {
        if depth > mods::MAX_DEPTH {
            return Err(mx(format!("The archive's folders go more than {} deep. Nothing was added.", mods::MAX_DEPTH)));
        }
        for e in std::fs::read_dir(dir)? {
            let e = e?;
            let p = e.path();
            let shown = mods::short(&p.to_string_lossy().chars().skip(base).collect::<String>());
            let link = format!("The archive holds a link (\"{shown}\"), which could point anywhere on this PC. Nothing was added.");
            let m = std::fs::symlink_metadata(&p)?;
            if mods::is_link(&p) || m.file_type().is_symlink() {
                return Err(mx(link));
            }
            if mods::is_device(&e.file_name().to_string_lossy()) {
                return Err(mx(format!("The archive holds a name Windows keeps for a device (\"{shown}\"). Nothing was added.")));
            }
            if m.is_dir() {
                self.look(&p, depth + 1, base, links, files, bytes)?;
                continue;
            }
            if links && self.ctx.platform().has_other_name(&p) {
                return Err(mx(link));
            }
            *files += 1;
            if *files > self.max_files {
                return Err(mx(format!("The archive holds more than the {} files a mod may have. Nothing was added.", self.max_files)));
            }
            *bytes += m.len() as i64;
            if *bytes > self.max_bytes {
                return Err(mx(self.too_big()));
            }
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn free_names() {
        let d = std::env::temp_dir().join(format!("tf-free-{}", hex8()));
        std::fs::create_dir_all(d.join("a")).unwrap();
        std::fs::create_dir_all(d.join("a (2)")).unwrap();
        assert_eq!(free(&d, "a"), d.join("a (3)"));
        assert_eq!(free(&d, "b"), d.join("b"));
        empty(&d);
        assert!(!d.exists());
    }
}
