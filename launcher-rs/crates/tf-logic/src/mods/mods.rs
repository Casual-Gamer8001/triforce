//! Ports `launcher/Logic/Mods/Mods.cs`: (Triforce) the mods of a game folder as they lie on the disk (old setup/Mods.cs,
//! Shell.Mods.cs). The rules are the game's (host/mods.c). Nothing here changes them or keeps a list of its own, so a player who
//! arranges the folders by hand and one who uses the launcher see the same thing:
//!   <game>\mods\<name>\romfs\...     a mod is a folder, up to four levels down, that holds romfs, exefs or cheats
//!   a name that starts with - or _    switches the folder off, and every mod in it (a name that starts with a dot is not looked at)
//!   the name that sorts last wins     among the mods that carry the same file (compared without case, as the game does)
//! On and off is a rename: with a "-" in front, or without. The order is a number in front of the name ("01-", "02-"), kept
//! apart from the mod's own name, so "-02-Tall grass" is the mod Tall grass, second, switched off. RomFS files and cheats are
//! read when the game starts; code patches (exefs) are built into the game, so a change of those waits for the next build
//! (code_state).
//!
//! Every change is a rename or a new folder inside the mods folder and nowhere else (within), and none is made while the game
//! runs (game_runs). A mod that is removed goes to mods\.removed, which the game does not look at: nothing is ever deleted but
//! what an archive's own unpacking left in its temporary folder.

use std::fmt;
use std::path::{Path, PathBuf};
use std::sync::OnceLock;

use regex::Regex;

use crate::guard::instance::fnv1a64;
use crate::paths;

/// ModsException: what the Mods page tells the player when something cannot be done: a whole sentence, in plain words.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ModsException(pub String);
impl fmt::Display for ModsException {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.0)
    }
}
impl std::error::Error for ModsException {}

/// triforce_mod.json (written by the game's Mods menu and the launcher's GameBanana install): name, author, page, id.
#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct ModInfo {
    /// Its name.
    pub name: Option<String>,
    /// Its author.
    pub author: Option<String>,
    /// Its page.
    pub page: Option<String>,
    /// GameBanana's id.
    pub game_banana_id: i64,
    /// A work in progress.
    pub wip: bool,
    /// The file it came from.
    pub file: Option<String>,
    /// That file's date.
    pub file_date: i64,
}

/// One mod as the game would find it.
#[derive(Debug, Clone, PartialEq, Default)]
pub struct Mod {
    /// Its folder, in full.
    pub path: String,
    /// Its place under the mods folder, "/" between folders: what the game sorts by.
    pub rel: String,
    /// The folder of the mods folder it is, or is in.
    pub top: String,
    /// Its folder's name as it is on the disk.
    pub folder: String,
    /// Its own name: the folder's without the switch and the number.
    pub name: String,
    /// The number its folder's name starts with, "01-", when it has one.
    pub number: Option<i32>,
    /// Switched on.
    pub on: bool,
    /// The folder above it whose name switches it off, when it is not its own name that does.
    pub off_above: Option<String>,
    /// Its RomFS files as the game looks them up: lower case, "/" between folders.
    pub files: Vec<String>,
    /// Its size.
    pub bytes: i64,
    /// The files in its exefs.
    pub patches: i32,
    /// The files in its cheats folder.
    pub cheats: i32,
    /// Its romfs folder is a link, which the game leaves out.
    pub romfs_is_link: bool,
    /// What GameBanana said of it (triforce_mod.json beside it), when it came from there.
    pub info: Option<ModInfo>,
}

impl Mod {
    /// Below another mod's folder.
    pub fn deep(&self) -> bool {
        self.rel.contains('/')
    }
    /// It carries code patches or cheats.
    pub fn code(&self) -> bool {
        self.patches > 0 || self.cheats > 0
    }
    /// It carries code patches: what is built into the game (its cheats are read when the game starts: host/mod_cheats.c).
    pub fn built(&self) -> bool {
        self.patches > 0
    }
}

impl fmt::Display for Mod {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.rel)
    }
}

/// A file more than one of the mods that are on carry: the last of them, in the order the game loads them, wins.
#[derive(Debug, Clone, PartialEq, Default)]
pub struct Conflict {
    /// The file.
    pub file: String,
    /// The mods that carry it, in the order the game loads them.
    pub mods: Vec<Mod>,
}

impl Conflict {
    /// The one the game takes.
    pub fn winner(&self) -> &Mod {
        &self.mods[self.mods.len() - 1]
    }
}

/// The game this is built for: a mod in an emulator's layout names the game it is made for by this number.
pub const TITLE_ID: &str = "0400486024DEC000";
/// What a code mod's change asks for.
pub const BUILD_AGAIN: &str = "Build again to apply";
/// Where removed mods go. It starts with a dot: the game does not look at such folders (host/mods.c find_mods).
pub const REMOVED: &str = ".removed";
/// Where an archive is unpacked and checked before its mod moves in.
pub const ADDING: &str = ".adding-";
/// Where a mod waits while it moves.
pub const MOVING: &str = ".moving-";
/// The folders that make a folder a mod.
pub const PARTS: [&str; 3] = ["romfs", "exefs", "cheats"];
/// How deep a path in an archive may go (the game follows a RomFS 32 folders down).
pub const MAX_DEPTH: usize = 40;

/// <game>\mods.
pub fn folder_of(game: &Path) -> PathBuf {
    game.join("mods")
}

/// A folder's name taken apart: switched off (it starts with - or _), its number ("01-": two or three digits and a hyphen, so
/// that "4K-grass" and "2024-pack" keep their names whole) and the mod's own name.
pub fn parse(folder: &str) -> (bool, Option<i32>, String) {
    static RE: OnceLock<Regex> = OnceLock::new();
    let off = folder.starts_with('-') || folder.starts_with('_');
    let rest = folder.trim_start_matches(['-', '_']);
    // ((Triforce, 11-26) the digits 0 to 9 only: \d takes any script's digits ("０１-" in full width), which int.Parse refuses,
    // and one such folder emptied the Mods page and the seed list)
    let re = RE.get_or_init(|| Regex::new(r"(?s)^([0-9]{2,3})-(.+)$").expect("a fixed pattern"));
    match re.captures(rest) {
        Some(m) => (off, m[1].parse::<i32>().ok(), m[2].to_string()),
        None => (off, None, rest.to_string()),
    }
}

/// As the game compares names (host/mods.c mod_cmp, _stricmp): byte by byte, the letters A to Z without case.
pub fn compare(a: &str, b: &str) -> i32 {
    let (x, y) = (a.as_bytes(), b.as_bytes());
    for i in 0..x.len().min(y.len()) {
        let p = if x[i].is_ascii_uppercase() { x[i] + 32 } else { x[i] } as i32;
        let q = if y[i].is_ascii_uppercase() { y[i] + 32 } else { y[i] } as i32;
        if p != q {
            return p - q;
        }
    }
    x.len() as i32 - y.len() as i32
}

/// A RomFS path as the game looks it up (host/mods.c lower_slash): "/" between folders, A to Z in lower case.
pub fn key(rel: &str) -> String {
    rel.chars().map(|c| if c == '\\' { '/' } else { c.to_ascii_lowercase() }).collect()
}

/// A mod's place in the list: its path as the game sorts it, read without the switches.
pub fn place(rel: &str) -> String {
    rel.split('/').map(|p| p.trim_start_matches(['-', '_'])).collect::<Vec<_>>().join("/")
}

/// A number with thousands separated by commas ("N0", invariant).
pub fn n0(n: i64) -> String {
    let s = n.unsigned_abs().to_string();
    let mut out = String::new();
    for (i, c) in s.chars().enumerate() {
        if i > 0 && (s.len() - i) % 3 == 0 {
            out.push(',');
        }
        out.push(c);
    }
    if n < 0 {
        format!("-{out}")
    } else {
        out
    }
}

/// What a mod carries, in words: "1,204 game files, 2 code patch files, 1 cheat file".
pub fn carries(m: &Mod) -> String {
    let some = |n: i64, one: &str, many: &str| format!("{} {}", n0(n), if n == 1 { one } else { many });
    let mut parts = Vec::new();
    if !m.files.is_empty() || !m.code() {
        parts.push(if m.romfs_is_link { "a romfs folder that is a link (the game leaves it out)".to_string() } else { some(m.files.len() as i64, "game file", "game files") });
    }
    if m.patches > 0 {
        parts.push(some(m.patches as i64, "code patch file", "code patch files"));
    }
    if m.cheats > 0 {
        parts.push(some(m.cheats as i64, "cheat file", "cheat files"));
    }
    parts.join(", ")
}

/// The files more than one of the mods that are on carry, each with its mods in the order the game loads them.
pub fn conflicts(mods: &[Mod]) -> Vec<Conflict> {
    let mut by: Vec<Conflict> = Vec::new();
    let mut index: std::collections::HashMap<String, usize> = std::collections::HashMap::new();
    for m in mods.iter().filter(|m| m.on) {
        for f in &m.files {
            let i = *index.entry(f.clone()).or_insert_with(|| {
                by.push(Conflict { file: f.clone(), mods: Vec::new() });
                by.len() - 1
            });
            if !by[i].mods.iter().any(|x| x.path == m.path) {
                by[i].mods.push(m.clone());
            }
        }
    }
    let mut out: Vec<Conflict> = by.into_iter().filter(|c| c.mods.len() > 1).collect();
    out.sort_by(|a, b| a.file.cmp(&b.file));
    out
}

/// For one mod: each other mod it shares files with, how many, and whether this one wins them (it loads later).
pub fn shared(m: &Mod, all: &[Mod], conflicts: &[Conflict]) -> Vec<(Mod, i32, bool)> {
    let index_of = |x: &Mod| all.iter().position(|a| a.path == x.path).map(|i| i as i64).unwrap_or(-1);
    let mut count: Vec<(Mod, i32)> = Vec::new();
    for c in conflicts.iter().filter(|c| c.mods.iter().any(|x| x.path == m.path)) {
        for other in c.mods.iter().filter(|o| o.path != m.path) {
            match count.iter_mut().find(|(o, _)| o.path == other.path) {
                Some(e) => e.1 += 1,
                None => count.push((other.clone(), 1)),
            }
        }
    }
    count.sort_by_key(|(o, _)| index_of(o));
    let me = index_of(m);
    count.into_iter().map(|(o, n)| {
        let wins = me > index_of(&o);
        (o, n, wins)
    })
    .collect()
}

/// Every conflict as text, for the clipboard: the file, the mods that carry it, and which one the game takes.
pub fn conflict_text(conflicts: &[Conflict]) -> String {
    let mut s = String::new();
    for c in conflicts {
        let others: Vec<&str> = c.mods[..c.mods.len() - 1].iter().map(|m| m.rel.as_str()).collect();
        s.push_str(&format!("{}  <-  {} wins over {}", c.file, c.winner().rel, others.join(", ")));
        s.push_str(paths::NEWLINE);
    }
    s
}

/// DateTime.Ticks of a file's last write, in UTC (100 ns units since 0001-01-01).
pub fn write_ticks(m: &std::fs::Metadata) -> i64 {
    const UNIX_EPOCH_TICKS: i128 = 621_355_968_000_000_000;
    let Ok(t) = m.modified() else { return 0 };
    let nanos: i128 = match t.duration_since(std::time::UNIX_EPOCH) {
        Ok(d) => d.as_nanos() as i128,
        Err(e) => -(e.duration().as_nanos() as i128),
    };
    (UNIX_EPOCH_TICKS + nanos.div_euclid(100)) as i64
}

/// Every file below a folder (Directory.GetFiles(dir, "*", AllDirectories)).
pub fn all_files(dir: &Path) -> Vec<PathBuf> {
    let mut out = Vec::new();
    let mut stack = vec![dir.to_path_buf()];
    while let Some(d) = stack.pop() {
        let Ok(list) = std::fs::read_dir(&d) else { continue };
        for e in list.flatten() {
            let p = e.path();
            if p.is_dir() {
                stack.push(p);
            } else {
                out.push(p);
            }
        }
    }
    out
}

/// The code patches of the mods that are on, as one short mark: it changes when such a mod is added, removed, switched or
/// edited, or when their order changes, and stays when only RomFS mods or cheats change or the folders are numbered anew. ""
/// when no mod that is on carries any. FNV-1a 64 over the UTF-16 units of the lines joined by \n, as 16 hex digits.
pub fn code_state(mods: &[Mod]) -> String {
    let mut lines = Vec::new();
    for m in mods.iter().filter(|m| m.on && m.built()) {
        lines.push(format!("mod {}", m.name));
        // (not "cheats": the game reads those itself, at its start)
        for part in ["exefs"] {
            let dir = Path::new(&m.path).join(part);
            let mut files = if dir.is_dir() && !is_link(&dir) { all_files(&dir) } else { Vec::new() };
            files.sort_by_key(|f| paths::upper_invariant(&f.to_string_lossy()));
            let dir_len = dir.to_string_lossy().len();
            for f in files {
                let Ok(info) = std::fs::metadata(&f) else { continue };
                let full = f.to_string_lossy();
                // (the relative path as the old Setup wrote it, with \ on Windows: a mark kept by an old Setup still matches)
                let rel = full.get(dir_len..).unwrap_or("").to_lowercase();
                lines.push(format!("{}{}|{}|{}", part, rel, info.len(), write_ticks(&info)));
            }
        }
    }
    if lines.is_empty() {
        return String::new();
    }
    format!("{:016x}", fnv1a64(&lines.join("\n")))
}

/// Is the game to be built again for its mods? built is the mark kept at the last build: None when none (then any code a mod
/// that is on carries is news), and anything that is no mark ("changed") never matches.
pub fn needs_build(state: &str, built: Option<&str>) -> bool {
    match built {
        None => !state.is_empty(),
        Some(b) => state != b,
    }
}

/// The folders of the mods folder that are mods or hold them, in the order the game loads them.
pub fn tops(mods: &[Mod]) -> Vec<String> {
    let mut out: Vec<String> = Vec::new();
    for m in mods {
        if !out.iter().any(|t| paths::eq_ignore_case(t, &m.top)) {
            out.push(m.top.clone());
        }
    }
    out
}

/// A link (a reparse point on Windows: a symbolic link or a junction).
pub fn is_link(path: &Path) -> bool {
    let Ok(m) = std::fs::symlink_metadata(path) else { return false };
    #[cfg(windows)]
    {
        use std::os::windows::fs::MetadataExt;
        m.file_attributes() & 0x400 != 0
    }
    #[cfg(not(windows))]
    {
        m.file_type().is_symlink()
    }
}

/// Is this a name Windows keeps for a device, with or without an extension (NUL, con.txt)? Kept on Linux too: mods and saves
/// move between systems.
pub fn is_device(name: &str) -> bool {
    let stem = match name.find('.') {
        Some(i) => &name[..i],
        None => name,
    }
    .trim_end_matches(' ');
    let chars: Vec<char> = stem.chars().collect();
    // (COM1 to COM9 and LPT1 to LPT9; Windows takes the raised digits 1, 2 and 3 for digits there too)
    if chars.len() == 4 && (paths::starts_with_ignore_case(stem, "COM") || paths::starts_with_ignore_case(stem, "LPT")) {
        let d = chars[3];
        return ('1'..='9').contains(&d) || d == '\u{b9}' || d == '\u{b2}' || d == '\u{b3}';
    }
    ["CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"].iter().any(|d| paths::eq_ignore_case(d, stem))
}

/// Why a file of an archive must not be unpacked under its name, None when it may be: a path that leaves the folder it is
/// unpacked into (from the disk's root, with a drive's letter, through ..), a device's name, a colon (a hidden stream of another
/// file) and, where the name is known exactly (exact: a zip's own list), what Windows would drop or refuse.
pub fn unsafe_(name: &str, exact: bool) -> Option<String> {
    let n = name.replace('\\', "/");
    if n.trim().is_empty() {
        return Some("a file without a name".into());
    }
    if n.starts_with('/') {
        return Some("a path that starts at the disk's root".into());
    }
    if n.contains(':') {
        return Some("a name with a colon or a drive's letter".into());
    }
    let parts: Vec<&str> = n.split('/').filter(|p| !p.is_empty() && *p != ".").collect();
    if parts.len() > MAX_DEPTH {
        return Some(format!("folders more than {MAX_DEPTH} deep"));
    }
    for p in parts {
        if p == ".." {
            return Some("a path that leaves its own folder (..)".into());
        }
        if p.chars().all(|c| c == '.' || c == ' ') {
            return Some("a name of dots and spaces only".into());
        }
        if is_device(p) {
            return Some(format!("a name Windows keeps for a device ({p})"));
        }
        if !exact {
            continue;
        }
        if p.ends_with('.') || p.ends_with(' ') {
            return Some("a name that ends in a dot or a space, which Windows drops".into());
        }
        if p.chars().any(|c| (c as u32) < 32 || "<>\"|?*".contains(c)) {
            return Some("a name with a character Windows does not allow".into());
        }
    }
    None
}

/// A name for the mod's folder from an archive's or a folder's name: what Windows allows, and nothing in front that would
/// switch the mod off or hide it from the game.
pub fn clean(name: &str) -> String {
    let s: String = name.chars().filter(|&c| c as u32 >= 32 && !"<>:\"/\\|?*".contains(c)).collect();
    let s = s.trim();
    let mut s = s.trim_start_matches(['-', '_', '.', ' ']).trim_end_matches(['.', ' ']).to_string();
    if s.encode_utf16().count() > 80 {
        let units: Vec<u16> = s.encode_utf16().take(80).collect();
        s = String::from_utf16_lossy(&units).trim_end_matches(['.', ' ']).to_string();
    }
    if s.is_empty() || is_device(&s) {
        "Mod".into()
    } else {
        s
    }
}

/// A folder's name in an archive that says nothing about the mod: an emulator's layout, or the part itself.
pub fn generic(name: &str) -> bool {
    (name.len() == 16 && name.chars().all(|c| c.is_ascii_hexdigit())) || ["contents", "atmosphere", "mods", "mod"].iter().any(|g| paths::eq_ignore_case(g, name))
}

/// A name cut to 120 characters ("..." at its end).
pub fn short(name: &str) -> String {
    if name.chars().count() > 120 {
        format!("{}...", name.chars().take(117).collect::<String>())
    } else {
        name.to_string()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn names() {
        assert_eq!(parse("-02-Tall grass"), (true, Some(2), "Tall grass".to_string()));
        assert_eq!(parse("4K-grass"), (false, None, "4K-grass".to_string()));
        assert_eq!(parse("2024-pack"), (false, None, "2024-pack".to_string()));
        assert_eq!(parse("_001-x"), (true, Some(1), "x".to_string()));
        assert_eq!(parse("０１-x"), (false, None, "０１-x".to_string()));
        assert!(compare("abc", "ABD") < 0);
        assert_eq!(compare("Mod", "mod"), 0);
        assert_eq!(place("-01-a/_b"), "01-a/b");
        assert_eq!(key("RomFS\\A.bin"), "romfs/a.bin");
        assert_eq!(n0(1204), "1,204");
        assert_eq!(n0(1234567), "1,234,567");
    }

    #[test]
    fn unsafe_names() {
        assert_eq!(unsafe_("../x", true).unwrap(), "a path that leaves its own folder (..)");
        assert_eq!(unsafe_("/x", true).unwrap(), "a path that starts at the disk's root");
        assert_eq!(unsafe_("C:x", true).unwrap(), "a name with a colon or a drive's letter");
        assert_eq!(unsafe_("a/con.txt", false).unwrap(), "a name Windows keeps for a device (con.txt)");
        assert_eq!(unsafe_("a/COM\u{b9}", false).unwrap(), "a name Windows keeps for a device (COM\u{b9})");
        assert_eq!(unsafe_("a/b. ", true).unwrap(), "a name that ends in a dot or a space, which Windows drops");
        assert!(unsafe_("a/b. ", false).is_none());
        assert_eq!(unsafe_("a/b?", true).unwrap(), "a name with a character Windows does not allow");
        assert_eq!(unsafe_(" ", true).unwrap(), "a file without a name");
        assert!(unsafe_(&"a/".repeat(41), true).is_some());
        assert!(unsafe_("tools/nx2/make_game.py", true).is_none());
        assert_eq!(clean("--.Hello?.. "), "Hello");
        assert_eq!(clean("nul"), "Mod");
        assert!(generic("0400486024DEC000") && generic("Atmosphere") && !generic("grass"));
    }
}
