//! Ports `launcher/Logic/Steam.cs`: (Triforce) Add to Steam: the game as a "non-Steam game" in the player's Steam library (old
//! setup/Steam.cs, Shell.Steam.cs). Steam's folder is always handed in; a test run has only <root>\Steam (Platform steam_roots),
//! never the PC's real Steam.
//!
//! Steam keeps an account's shortcuts in <Steam>\userdata\<account>\config\shortcuts.vdf, a binary file of named values:
//!   00 name 00 ... 08      a map (its values, then 08)
//!   01 name 00 text 00     a text
//!   02 name 00 4 bytes     a number (03, 04 and 06 are four bytes too; 07 and 0A are eight)
//! The whole file is one map, "shortcuts", of one map for each shortcut, named "0", "1", ...; then one more 08 ends the file.
//! This file is another program's: it is read whole, every shortcut and every value in it that is not ours goes back byte for
//! byte, a file that does not read to its very end as such a file is refused and left alone, the new file is written beside the
//! old one and takes its name in one step, and the file as it was is kept (shortcuts.vdf.triforce-backup: before the last
//! change; shortcuts.vdf.before-triforce: before the first).
//!
//! Steam reads the file when it starts and writes its own list back when it closes: a shortcut written while Steam runs would
//! not show and would be gone at Steam's next exit. So nothing is written while Steam runs: "Close Steam first".
//!
//! The pictures (config\grid\<appid><suffix>) are drawn by the App: it hands add the PNG bytes for each kind of PICTURES.
//! Linux (the Steam Deck): the same file and the same appid algorithm (research/02 section 11); the shortcut starts the
//! folder's "triforce" launcher script.

use std::collections::HashMap;
use std::fmt;
use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::time::SystemTime;

use anyhow::Result;

use crate::game::Game;
use crate::paths;
use crate::triforce_context::TriforceContext;

/// SteamException: a sentence for the player.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SteamException(pub String);
impl fmt::Display for SteamException {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.0)
    }
}
impl std::error::Error for SteamException {}

/// An account that signed in to Steam on this PC.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct SteamUser {
    /// Steam's folder.
    pub root: String,
    /// The account's folder name under userdata.
    pub id: String,
    /// Its PersonaName.
    pub name: String,
    /// Steam's most recent account.
    pub recent: bool,
    /// When it last signed in (Timestamp).
    pub seen: i64,
}

impl SteamUser {
    /// <root>\userdata\<id>\config.
    pub fn config(&self) -> PathBuf {
        Path::new(&self.root).join("userdata").join(&self.id).join("config")
    }
    /// Its shortcuts.vdf.
    pub fn shortcuts(&self) -> PathBuf {
        self.config().join("shortcuts.vdf")
    }
    /// Its grid folder (the pictures).
    pub fn grid(&self) -> PathBuf {
        self.config().join("grid")
    }
}

/// The binary shortcuts file, byte-exact (old Steam.cs, unchanged in its rules).
pub mod steam_vdf {
    use super::*;

    /// The shortcut's name in the library.
    pub const NAME: &str = "Triforce";
    /// The game's program, by any of its names (Windows Triforce.exe / hookshot.exe; Linux the folder's triforce script).
    pub const GAME_EXES: [&str; 4] = ["Triforce.exe", "hookshot.exe", "triforce", "hookshot"];

    /// A picture of a shortcut: what it is, the end of its file's name after the shortcut's number in config\grid, and the size
    /// Steam's library shows it at.
    #[derive(Debug, Clone, Copy, PartialEq, Eq)]
    pub struct Picture {
        /// What it is.
        pub kind: &'static str,
        /// Its file's name's end.
        pub file: &'static str,
        /// Its width.
        pub width: u32,
        /// Its height.
        pub height: u32,
    }

    /// The pictures of a shortcut.
    pub const PICTURES: [Picture; 5] = [
        Picture { kind: "portrait", file: "p.png", width: 600, height: 900 },
        Picture { kind: "wide", file: ".png", width: 920, height: 430 },
        Picture { kind: "hero", file: "_hero.png", width: 1920, height: 620 },
        Picture { kind: "logo", file: "_logo.png", width: 640, height: 360 },
        Picture { kind: "icon", file: "_icon.png", width: 256, height: 256 },
    ];

    struct Node {
        kind: u8,
        name: String,
        start: usize,
        value: usize,
        end: usize,
        values: Option<Vec<Node>>,
    }

    fn bad(why: &str) -> anyhow::Error {
        SteamException(format!("Steam's shortcuts file is not as Steam writes it ({why}), so the launcher left it alone. Nothing was changed.")).into()
    }

    fn read(b: &[u8]) -> Result<Vec<Node>> {
        let mut at = 0;
        let top = map(b, &mut at, 0)?;
        if at != b.len() {
            return Err(bad("it goes on after its end"));
        }
        Ok(top)
    }

    fn zero(b: &[u8], from: usize) -> Option<usize> {
        b.get(from..)?.iter().position(|&x| x == 0).map(|i| i + from)
    }

    fn map(b: &[u8], at: &mut usize, depth: usize) -> Result<Vec<Node>> {
        if depth > 16 {
            return Err(bad("its maps are nested too deep"));
        }
        let mut values = Vec::new();
        loop {
            if *at >= b.len() {
                return Err(bad("it is cut off"));
            }
            let start = *at;
            let kind = b[*at];
            *at += 1;
            if kind == 8 {
                return Ok(values);
            }
            let Some(end) = zero(b, *at) else { return Err(bad("it is cut off")) };
            let name = String::from_utf8_lossy(&b[*at..end]).into_owned();
            *at = end + 1;
            let value = *at;
            let mut sub = None;
            match kind {
                0 => sub = Some(map(b, at, depth + 1)?),
                1 => {
                    let Some(end) = zero(b, *at) else { return Err(bad("it is cut off")) };
                    *at = end + 1;
                }
                2 | 3 | 4 | 6 => *at += 4,
                7 | 10 => *at += 8,
                k => return Err(bad(&format!("it holds a value of a kind the launcher does not know, {k}"))),
            }
            if *at > b.len() {
                return Err(bad("it is cut off"));
            }
            values.push(Node { kind, name, start, value, end: *at, values: sub });
        }
    }

    fn named<'a>(values: &'a [Node], name: &str, kind: u8) -> Option<&'a Node> {
        values.iter().find(|v| v.kind == kind && paths::eq_ignore_case(&v.name, name))
    }

    fn text(b: &[u8], n: &Node) -> String {
        String::from_utf8_lossy(&b[n.value..n.end - 1]).into_owned()
    }

    fn u32_at(b: &[u8], i: usize) -> u32 {
        u32::from_le_bytes([b[i], b[i + 1], b[i + 2], b[i + 3]])
    }

    fn put_text(o: &mut Vec<u8>, name: &str, text: &str) -> Result<()> {
        if text.contains('\0') {
            return Err(SteamException("A path with a zero in it cannot be written into Steam's shortcuts file.".into()).into());
        }
        o.push(1);
        o.extend_from_slice(name.as_bytes());
        o.push(0);
        o.extend_from_slice(text.as_bytes());
        o.push(0);
        Ok(())
    }

    fn put_number(o: &mut Vec<u8>, name: &str, number: u32) {
        o.push(2);
        o.extend_from_slice(name.as_bytes());
        o.push(0);
        o.extend_from_slice(&number.to_le_bytes());
    }

    /// The number Steam knows a shortcut by, and names its pictures by: the CRC-32 of its Exe and AppName as they stand in the
    /// file (Exe quoted), with the top bit set.
    pub fn id(exe: &str, name: &str) -> u32 {
        let mut crc = 0xFFFF_FFFFu32;
        for x in exe.bytes().chain(name.bytes()) {
            crc ^= x as u32;
            for _ in 0..8 {
                crc = if crc & 1 != 0 { (crc >> 1) ^ 0xEDB8_8320 } else { crc >> 1 };
            }
        }
        !crc | 0x8000_0000
    }

    fn shortcuts(top: &[Node]) -> Result<&Node> {
        named(top, "shortcuts", 0).ok_or_else(|| bad("it has no list of shortcuts"))
    }

    /// Is this shortcut ours? By its number (this game folder's), or by the name Triforce on a program called as the game is (a
    /// game folder that was moved): another program the player named Triforce is not.
    fn ours(b: &[u8], shortcut: &Node, id: u32) -> bool {
        let Some(values) = &shortcut.values else { return false };
        if named(values, "appid", 2).is_some_and(|n| u32_at(b, n.value) == id) {
            return true;
        }
        if !named(values, "AppName", 1).is_some_and(|n| text(b, n) == NAME) {
            return false;
        }
        let Some(exe) = named(values, "Exe", 1) else { return false };
        let file = text(b, exe).trim().trim_matches('"').replace('/', "\\");
        let file = file.rsplit('\\').next().unwrap_or("");
        GAME_EXES.iter().any(|g| paths::eq_ignore_case(g, file))
    }

    fn counted(shortcuts: &Node) -> bool {
        shortcuts.values.as_ref().is_some_and(|v| v.iter().enumerate().all(|(i, s)| s.kind == 0 && s.name == i.to_string()))
    }

    fn empty() -> Vec<u8> {
        let mut o = vec![0];
        o.extend_from_slice(b"shortcuts");
        o.extend_from_slice(&[0, 8, 8]);
        o
    }

    /// The file (no bytes: none yet) with our shortcut in it: added after the others, or, where one of ours is there, with its
    /// number, name, program, folder and icon set and everything else in it as it was (launch options, tags, hidden). Returns
    /// (the new file, the shortcut's number, whether one of ours was there).
    pub fn with(file: &[u8], exe: &str, start_dir: &str, icon: &str) -> Result<(Vec<u8>, u32, bool)> {
        let number = id(exe, NAME);
        let file: Vec<u8> = if file.is_empty() { empty() } else { file.to_vec() };
        let top = read(&file)?;
        let sc = shortcuts(&top)?;
        let list = sc.values.as_deref().unwrap_or(&[]);
        let found = list.iter().find(|s| ours(&file, s, number));
        let was_there = found.is_some();
        let mut o: Vec<u8> = Vec::new();
        if let Some(ours_) = found {
            const SET: [&str; 5] = ["appid", "AppName", "Exe", "StartDir", "icon"];
            let put = |o: &mut Vec<u8>, which: &str, spelled: &str| -> Result<()> {
                match which {
                    "appid" => {
                        put_number(o, spelled, number);
                        Ok(())
                    }
                    "AppName" => put_text(o, spelled, NAME),
                    "Exe" => put_text(o, spelled, exe),
                    "StartDir" => put_text(o, spelled, start_dir),
                    _ => put_text(o, spelled, icon),
                }
            };
            o.extend_from_slice(&file[..ours_.value]);
            let mut done: Vec<&str> = Vec::new();
            for v in ours_.values.as_deref().unwrap_or(&[]) {
                let Some(which) = SET.iter().copied().find(|s| paths::eq_ignore_case(s, &v.name)) else {
                    o.extend_from_slice(&file[v.start..v.end]);
                    continue;
                };
                if !done.contains(&which) {
                    // (under the name as the file spells it; a second value of one name dropped)
                    done.push(which);
                    put(&mut o, which, &v.name)?;
                }
            }
            for s in SET.iter().filter(|s| !done.contains(s)) {
                put(&mut o, s, s)?;
            }
            o.push(8);
            o.extend_from_slice(&file[ours_.end..]);
        } else {
            let mut key = list.len();
            if !counted(sc) {
                key = 0;
                while list.iter().any(|v| v.name == key.to_string()) {
                    key += 1;
                }
            }
            o.extend_from_slice(&file[..sc.end - 1]);
            o.push(0);
            o.extend_from_slice(key.to_string().as_bytes());
            o.push(0);
            put_number(&mut o, "appid", number);
            put_text(&mut o, "AppName", NAME)?;
            put_text(&mut o, "Exe", exe)?;
            put_text(&mut o, "StartDir", start_dir)?;
            put_text(&mut o, "icon", icon)?;
            put_text(&mut o, "ShortcutPath", "")?;
            put_text(&mut o, "LaunchOptions", "")?;
            put_number(&mut o, "IsHidden", 0);
            put_number(&mut o, "AllowDesktopConfig", 1);
            put_number(&mut o, "AllowOverlay", 1);
            put_number(&mut o, "OpenVR", 0);
            put_number(&mut o, "Devkit", 0);
            put_text(&mut o, "DevkitGameID", "")?;
            put_number(&mut o, "DevkitOverrideAppID", 0);
            put_number(&mut o, "LastPlayTime", 0);
            put_text(&mut o, "FlatpakAppID", "")?;
            o.push(0);
            o.extend_from_slice(b"tags");
            o.extend_from_slice(&[0, 8]);
            o.push(8);
            o.extend_from_slice(&file[sc.end - 1..]);
        }
        let want = list.iter().filter(|s| ours(&file, s, number)).count().max(1);
        let fresh = proved(&file, o, number, want)?;
        Ok((fresh, number, was_there))
    }

    /// The file without our shortcuts, and the numbers they had. The same bytes when none of ours is in it. The shortcuts after
    /// ours are named anew where the file counted them 0, 1, 2 ...; their values are the same bytes.
    pub fn without(file: &[u8], exe: &str) -> Result<(Vec<u8>, Vec<u32>)> {
        let mut ids = Vec::new();
        if file.is_empty() {
            return Ok((file.to_vec(), ids));
        }
        let top = read(file)?;
        let sc = shortcuts(&top)?;
        let number = id(exe, NAME);
        let list = sc.values.as_deref().unwrap_or(&[]);
        if !list.iter().any(|s| ours(file, s, number)) {
            return Ok((file.to_vec(), ids));
        }
        let is_counted = counted(sc);
        let mut o = file[..sc.value].to_vec();
        let mut kept = 0;
        for s in list {
            if ours(file, s, number) {
                ids.push(s.values.as_deref().and_then(|v| named(v, "appid", 2)).map(|n| u32_at(file, n.value)).unwrap_or(number));
                continue;
            }
            if is_counted {
                o.push(s.kind);
                o.extend_from_slice(kept.to_string().as_bytes());
                o.push(0);
                o.extend_from_slice(&file[s.value..s.end]);
            } else {
                o.extend_from_slice(&file[s.start..s.end]);
            }
            kept += 1;
        }
        o.extend_from_slice(&file[sc.end - 1..]);
        Ok((proved(file, o, number, 0)?, ids))
    }

    /// Does the file hold a shortcut of ours? False for a file that cannot be read.
    pub fn has(file: &[u8], exe: &str) -> bool {
        if file.is_empty() {
            return false;
        }
        let Ok(top) = read(file) else { return false };
        let Ok(sc) = shortcuts(&top) else { return false };
        sc.values.as_deref().unwrap_or(&[]).iter().any(|s| ours(file, s, id(exe, NAME)))
    }

    /// The program our shortcut starts (unquoted), "" when it names none, None when there is none.
    pub fn where_(file: &[u8], exe: &str) -> Result<Option<String>> {
        if file.is_empty() {
            return Ok(None);
        }
        let number = id(exe, NAME);
        let top = read(file)?;
        let sc = shortcuts(&top)?;
        let Some(o) = sc.values.as_deref().unwrap_or(&[]).iter().find(|s| ours(file, s, number)) else { return Ok(None) };
        Ok(Some(o.values.as_deref().and_then(|v| named(v, "Exe", 1)).map(|e| text(file, e).trim().trim_matches('"').to_string()).unwrap_or_default()))
    }

    /// Before a new file is written: it reads as a shortcuts file, holds as many of ours as it should, and every shortcut of the
    /// old one that is not ours is in it, in the same order, with the same bytes.
    fn proved(old: &[u8], fresh: Vec<u8>, id: u32, want: usize) -> Result<Vec<u8>> {
        let others = |b: &[u8]| -> Result<(Vec<Vec<u8>>, usize)> {
            let top = read(b)?;
            let all = shortcuts(&top)?.values.as_deref().unwrap_or(&[]);
            let mine = all.iter().filter(|s| ours(b, s, id)).count();
            Ok((all.iter().filter(|s| !ours(b, s, id)).map(|s| b[s.value..s.end].to_vec()).collect(), mine))
        };
        let (before, _) = others(old)?;
        let (after, now) = others(&fresh)?;
        if now != want || before != after {
            return Err(SteamException(
                "The launcher could not put Steam's shortcuts file together again without changing other shortcuts, so it left the file alone. Nothing was changed.".into(),
            )
            .into());
        }
        Ok(fresh)
    }
}

/// Is Steam running (asked with Steam's folder)?
pub type SteamRunningFn = Arc<dyn Fn(&Path) -> bool + Send + Sync>;

/// Steam on this PC: its folder, its accounts, add / remove / where for the game.
pub struct SteamLibrary {
    ctx: TriforceContext,
    /// Is Steam running? Asked before every write (a test puts its own answer here).
    pub running: SteamRunningFn,
}

/// The file as it was before the last change.
pub const BACKUP: &str = ".triforce-backup";
/// The file as it was before the first change.
pub const FIRST: &str = ".before-triforce";
/// A file being written.
pub const TEMP: &str = ".triforce-tmp";
/// Steam is running.
pub const CLOSE_FIRST: &str = "Close Steam first. Steam writes its own list of shortcuts when it closes, and would take this change away again.";

fn plus(p: &Path, s: &str) -> PathBuf {
    let mut o = p.as_os_str().to_os_string();
    o.push(s);
    PathBuf::from(o)
}

/// The words and braces of one of Steam's text files ("name" "value", "name" { ... }); a word keeps its opening quote.
fn words(text: &str) -> Vec<String> {
    let t: Vec<char> = text.chars().collect();
    let mut words = Vec::new();
    let mut i = 0;
    while i < t.len() {
        let c = t[i];
        if c == '{' || c == '}' {
            words.push(c.to_string());
        } else if c == '/' && i + 1 < t.len() && t[i + 1] == '/' {
            while i < t.len() && t[i] != '\n' {
                i += 1;
            }
        } else if c == '"' {
            let mut s = String::from("\"");
            i += 1;
            while i < t.len() && t[i] != '"' {
                if t[i] == '\\' && i + 1 < t.len() {
                    i += 1;
                }
                s.push(t[i]);
                i += 1;
            }
            words.push(s);
        }
        i += 1;
    }
    words
}

/// Is this Steam's folder?
pub fn valid(root: &Path) -> bool {
    root.join("userdata").is_dir() || root.join("steam.exe").is_file() || root.join("steam.sh").is_file()
}

/// The accounts that have a folder under userdata, the one to use first: the one Steam marks as its most recent
/// (config\loginusers.vdf), then by when each last signed in, then by when their folder was last written to.
pub fn users(root: &Path) -> Vec<SteamUser> {
    let r = root.to_string_lossy().into_owned();
    let mut users: Vec<SteamUser> = Vec::new();
    if let Ok(list) = std::fs::read_dir(root.join("userdata")) {
        for e in list.flatten().filter(|e| e.path().is_dir()) {
            let id = e.file_name().to_string_lossy().into_owned();
            if id != "0" && !id.is_empty() && id.len() <= 10 && id.bytes().all(|c| c.is_ascii_digit()) {
                users.push(SteamUser { root: r.clone(), id, ..Default::default() });
            }
        }
    }
    if let Ok(text) = paths::read_text(&root.join("config").join("loginusers.vdf")) {
        let w = words(&text);
        const FIRST_ID: i64 = 76561197960265728; // (an account's number in that file is this much more than its folder's name)
        let mut user: Option<usize> = None;
        let mut depth = 0;
        let mut i = 0;
        while i < w.len() {
            if w[i] == "{" {
                depth += 1;
            } else if w[i] == "}" {
                depth -= 1;
                if depth < 2 {
                    user = None;
                }
            } else {
                let word = &w[i][1..];
                if depth == 1 && i + 1 < w.len() && w[i + 1] == "{" {
                    user = match word.parse::<i64>() {
                        Ok(id64) if id64 > FIRST_ID => users.iter().position(|u| u.id == (id64 - FIRST_ID).to_string()),
                        _ => None,
                    };
                } else if let (2, Some(u)) = (depth, user) {
                    if i + 1 < w.len() && w[i + 1].starts_with('"') {
                        i += 1;
                        let value = w[i][1..].to_string();
                        if paths::eq_ignore_case(word, "PersonaName") {
                            users[u].name = value;
                        } else if paths::eq_ignore_case(word, "MostRecent") {
                            users[u].recent = value == "1";
                        } else if paths::eq_ignore_case(word, "Timestamp") {
                            users[u].seen = value.parse().unwrap_or(0);
                        }
                    }
                }
            }
            i += 1;
        }
    }
    let written = |u: &SteamUser| -> Option<SystemTime> {
        let c = u.config();
        let d = if c.is_dir() { c } else { paths::parent(&c)? };
        std::fs::metadata(d).and_then(|m| m.modified()).ok()
    };
    let mut keyed: Vec<(Option<SystemTime>, SteamUser)> = users.into_iter().map(|u| (written(&u), u)).collect();
    keyed.sort_by(|(wa, a), (wb, b)| {
        b.recent.cmp(&a.recent).then(b.seen.cmp(&a.seen)).then(wb.cmp(wa)).then_with(|| a.id.as_str().cmp(b.id.as_str()))
    });
    keyed.into_iter().map(|(_, u)| u).collect()
}

fn bytes(file: &Path) -> Result<Vec<u8>> {
    match std::fs::read(file) {
        Ok(b) => Ok(b),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(Vec::new()),
        Err(e) => Err(e.into()),
    }
}

fn quoted(path: &str) -> String {
    format!("\"{path}\"")
}

/// IOException and UnauthorizedAccessException as the sentence the player sees.
fn guarded<T>(r: Result<T>) -> Result<T> {
    r.map_err(|e| match e.downcast_ref::<std::io::Error>() {
        Some(io) => {
            let m = io.to_string();
            let m = m.find(" (os error ").map(|i| m[..i].to_string()).unwrap_or(m);
            SteamException(format!("Steam's files could not be written: {m}")).into()
        }
        None => e,
    })
}

impl SteamLibrary {
    /// Steam of a context.
    pub fn new(ctx: &TriforceContext) -> Self {
        let c = ctx.clone();
        // (a test run has its own Steam folder, which the PC's Steam, running or not, has nothing to do with)
        let running: SteamRunningFn = Arc::new(move |_root: &Path| {
            let procs = c.platform().find_processes(&["steam"]);
            match c.test_root() {
                None => !procs.is_empty(),
                Some(t) => procs.iter().any(|p| p.exe.as_ref().is_some_and(|e| TriforceContext::inside(t, e))),
            }
        });
        Self { ctx: ctx.clone(), running }
    }

    /// Steam's folder on this PC, None when Steam is not there.
    pub fn root(&self) -> Option<PathBuf> {
        self.ctx.platform().steam_roots().into_iter().find(|r| valid(r))
    }

    /// The account Steam was last signed in with, None when there is no Steam or nobody signed in.
    pub fn user(&self) -> Option<SteamUser> {
        users(&self.root()?).into_iter().next()
    }

    /// What the game's shortcut starts: Windows the game's own Triforce.exe; Linux the folder's "triforce" launcher script
    /// (research/12 6: it shows Update; the AppImage's --play would go straight to the game).
    pub fn shortcut_target(&self, game_folder: &Path) -> PathBuf {
        if self.ctx.is_windows() {
            Game::new(&self.ctx).find_exe(Some(game_folder)).unwrap_or_else(|| game_folder.join("Triforce.exe"))
        } else {
            game_folder.join("triforce")
        }
    }

    /// Only an account's own config folder is ever written to (and, in a test run, only inside the test folder).
    fn within(&self, user: &SteamUser, path: &Path) -> Result<()> {
        let config = user.config();
        if !TriforceContext::inside(&config, path) || TriforceContext::same_path(&config, path) {
            anyhow::bail!("The launcher would have written outside Steam's settings folder for the account ({}), and did not.", path.display());
        }
        self.ctx.require(path)
    }

    /// A file written whole or not at all: beside its place first, then under its name in one step.
    fn write_whole(&self, user: &SteamUser, file: &Path, data: &[u8]) -> Result<()> {
        self.within(user, file)?;
        let temp = plus(file, TEMP);
        let r = (|| -> Result<()> {
            {
                let mut f = std::fs::File::create(&temp)?;
                f.write_all(data)?;
                f.sync_all()?;
            }
            self.ctx.platform().replace_file(&temp, file).map_err(|e| std::io::Error::other(e.to_string()))?;
            Ok(())
        })();
        if r.is_err() {
            let _ = std::fs::remove_file(&temp);
        }
        r
    }

    /// The new shortcuts file in place of the old one: the file as it was is kept first; should the file have changed since it
    /// was read, nothing is written.
    fn replace(&self, user: &SteamUser, old: &[u8], fresh: &[u8]) -> Result<()> {
        let file = user.shortcuts();
        if old == fresh && file.is_file() {
            return Ok(());
        }
        if (self.running)(Path::new(&user.root)) {
            return Err(SteamException(CLOSE_FIRST.into()).into());
        }
        if bytes(&file)? != old {
            return Err(SteamException("Steam's shortcuts file changed while the launcher worked on it. Nothing was changed. Close Steam and try again.".into()).into());
        }
        if file.is_file() {
            if !plus(&file, FIRST).is_file() {
                self.write_whole(user, &plus(&file, FIRST), old)?;
            }
            self.write_whole(user, &plus(&file, BACKUP), old)?;
        }
        self.write_whole(user, &file, fresh)
    }

    /// Is our shortcut in this account's library?
    pub fn added(&self, user: &SteamUser, game_exe: &Path) -> bool {
        bytes(&user.shortcuts()).map(|b| steam_vdf::has(&b, &quoted(&game_exe.to_string_lossy()))).unwrap_or(false)
    }

    /// The program our shortcut in this account's library starts, None when there is none (the "Set to this folder" case when
    /// it is another folder's).
    pub fn where_(&self, user: &SteamUser, game_exe: &Path) -> Option<String> {
        let b = bytes(&user.shortcuts()).ok()?;
        steam_vdf::where_(&b, &quoted(&game_exe.to_string_lossy())).ok().flatten()
    }

    /// Adds the game to an account's library, or sets a shortcut of ours that is there to this game folder. pictures: each kind
    /// of steam_vdf::PICTURES as a PNG file's bytes (the App draws them); where the shortcut was there already, only the pictures
    /// that are missing are written, and the pictures of its old number move to the new one. True when the shortcut is new.
    pub fn add(&self, user: &SteamUser, game_exe: &Path, pictures: &HashMap<String, Vec<u8>>) -> Result<bool> {
        guarded((|| -> Result<bool> {
            if (self.running)(Path::new(&user.root)) {
                return Err(SteamException(CLOSE_FIRST.into()).into());
            }
            if !paths::parent(&user.config()).is_some_and(|p| p.is_dir()) {
                return Err(SteamException("Steam has no folder for that account. Start Steam, sign in once, close it, then try again.".into()).into());
            }
            let old = bytes(&user.shortcuts())?;
            let ge = game_exe.to_string_lossy().into_owned();
            let exe = quoted(&ge);
            let grid = user.grid();
            let icon = grid.join(format!("{}_icon.png", steam_vdf::id(&exe, steam_vdf::NAME)));
            let start_dir = quoted(&paths::parent(game_exe).map(|p| p.to_string_lossy().into_owned()).unwrap_or_default());
            let icon_text = if pictures.contains_key("icon") { icon.to_string_lossy().into_owned() } else { ge.clone() };
            let (fresh, id, was_there) = steam_vdf::with(&old, &exe, &start_dir, &icon_text)?;
            self.within(user, &grid.join("x"))?;
            std::fs::create_dir_all(&grid)?;
            let had = if was_there { steam_vdf::without(&old, &exe)?.1 } else { Vec::new() };
            for p in steam_vdf::PICTURES {
                let file = grid.join(format!("{id}{}", p.file));
                for before in had.iter().filter(|h| **h != id).map(|h| grid.join(format!("{h}{}", p.file))).filter(|b| b.is_file()) {
                    self.within(user, &before)?;
                    if file.is_file() {
                        std::fs::remove_file(&before)?;
                    } else {
                        std::fs::rename(&before, &file)?;
                    }
                }
                if let Some(png) = pictures.get(p.kind) {
                    if !was_there || !file.is_file() {
                        self.write_whole(user, &file, png)?;
                    }
                }
            }
            self.replace(user, &old, &fresh)?;
            // (no account's name or number in the log: it is pasted where help is asked for)
            self.ctx.log().write(&format!(
                "steam: the shortcut was {} for the account Steam was last signed in with",
                if was_there { format!("set to {ge}") } else { "added".to_string() }
            ));
            Ok(!was_there)
        })())
    }

    /// Takes our shortcut out of an account's library again, and its pictures out of config\grid. False when it was not there.
    pub fn remove(&self, user: &SteamUser, game_exe: &Path) -> Result<bool> {
        guarded((|| -> Result<bool> {
            if (self.running)(Path::new(&user.root)) {
                return Err(SteamException(CLOSE_FIRST.into()).into());
            }
            let old = bytes(&user.shortcuts())?;
            let (fresh, ids) = steam_vdf::without(&old, &quoted(&game_exe.to_string_lossy()))?;
            if ids.is_empty() {
                return Ok(false);
            }
            self.replace(user, &old, &fresh)?;
            for id in ids {
                for p in steam_vdf::PICTURES {
                    let file = user.grid().join(format!("{id}{}", p.file));
                    self.within(user, &file)?;
                    if file.is_file() {
                        let _ = std::fs::remove_file(&file);
                    }
                }
            }
            self.ctx.log().write("steam: the shortcut was removed for the account Steam was last signed in with");
            Ok(true)
        })())
    }
}

#[cfg(test)]
mod tests {
    use super::steam_vdf::*;

    #[test]
    fn vdf_round_trip() {
        let exe = "\"C:\\Games\\Triforce\\Triforce.exe\"";
        let (one, id1, was) = with(&[], exe, "\"C:\\Games\\Triforce\"", "icon.png").unwrap();
        assert!(!was);
        assert_eq!(id1, id(exe, NAME));
        assert!(id1 & 0x8000_0000 != 0);
        assert!(has(&one, exe));
        assert_eq!(where_(&one, exe).unwrap().as_deref(), Some("C:\\Games\\Triforce\\Triforce.exe"));
        // (moved: found by name and program, set to the new folder)
        let moved = "\"D:\\Triforce\\Triforce.exe\"";
        let (two, id2, was2) = with(&one, moved, "\"D:\\Triforce\"", "").unwrap();
        assert!(was2);
        assert_ne!(id1, id2);
        let (back, ids) = without(&two, moved).unwrap();
        assert_eq!(ids, vec![id2]);
        assert!(!has(&back, moved));
        assert_eq!(back, b"\0shortcuts\0\x08\x08");
        let mut cut = one.clone();
        cut.pop();
        assert!(with(&cut, exe, "", "").unwrap_err().to_string().contains("it is cut off"));
        assert_eq!(super::words("\"a\" { \"b\" \"c\\\"d\" } // x\n\"e\""), vec!["\"a", "{", "\"b", "\"c\"d", "}", "\"e"]);
    }
}
