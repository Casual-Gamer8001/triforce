//! Ports `launcher/Logic/GameIntake.cs`: the player's own game files, as the build takes them (old Shell.cs:885-958,
//! research/02 section 4, research/12 section 3): a .nup file, or romfs + exefs folders. One path from a drop or a picker is
//! turned into a source; quick checks run without the tools (the file is there, a .nup's header reads, the folders are there,
//! exefs\main is the supported build, no NX2navi packed romfs); the full check is make_game.py --check (the tools read the
//! .nup's exefs). Nothing here writes to the game files: they are opened to read only.

use std::io::{BufRead, BufReader, Read, Seek};
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};

use anyhow::Result;
use regex::Regex;

use crate::build::build_protocol::{self, BuildEvent};
use crate::build::build_runner;
use crate::cancel::{Cancel, Cancelled};
use crate::paths;
use crate::tools::Tools;
use crate::triforce_context::TriforceContext;

/// What the game files are.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SourceKind {
    /// A .nup package.
    Nup,
    /// romfs and exefs folders.
    Folders,
}

/// The game files a build reads. For Folders, romfs and exefs (either may be missing: missing() names it).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GameSource {
    /// What they are.
    pub kind: SourceKind,
    /// The .nup.
    pub nup: Option<PathBuf>,
    /// The romfs folder.
    pub romfs: Option<PathBuf>,
    /// The exefs folder.
    pub exefs: Option<PathBuf>,
}

impl GameSource {
    /// The source is there whole (old SourceGiven: a .nup that exists; a romfs folder and exefs\main).
    pub fn complete(&self) -> bool {
        match self.kind {
            SourceKind::Nup => self.nup.as_ref().is_some_and(|n| n.is_file()),
            SourceKind::Folders => self.romfs.as_ref().is_some_and(|r| r.is_dir()) && self.exefs.as_ref().is_some_and(|e| e.join("main").is_file()),
        }
    }

    /// What is still to be chosen: "romfs", "exefs", or None.
    pub fn missing(&self) -> Option<&'static str> {
        if self.kind == SourceKind::Nup {
            return None;
        }
        if !self.romfs.as_ref().is_some_and(|r| r.is_dir()) {
            return Some("romfs");
        }
        if !self.exefs.as_ref().is_some_and(|e| e.is_dir()) {
            return Some("exefs");
        }
        None
    }

    /// The name the file card shows.
    pub fn display_name(&self) -> String {
        if self.kind == SourceKind::Nup {
            return self.nup.as_deref().map(paths::file_name).unwrap_or_default();
        }
        let either = self.romfs.as_ref().or(self.exefs.as_ref()).map(|p| p.to_string_lossy().into_owned()).unwrap_or_default();
        let n = paths::parent(Path::new(paths::trim_end_seps(&either))).map(|p| paths::file_name(&p)).unwrap_or_default();
        if !n.is_empty() {
            n
        } else {
            either
        }
    }

    /// make_game.py's arguments for it (--nup f, or --romfs d --exefs d).
    pub fn args(&self) -> Vec<String> {
        let s = |p: &Option<PathBuf>| p.as_ref().map(|p| p.to_string_lossy().into_owned()).unwrap_or_default();
        match self.kind {
            SourceKind::Nup => vec!["--nup".into(), s(&self.nup)],
            SourceKind::Folders => vec!["--romfs".into(), s(&self.romfs), "--exefs".into(), s(&self.exefs)],
        }
    }
}

/// One title in a .nup package (its header's table): the base game or an update.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct NupTitle {
    /// Its title id, 16 hex digits.
    pub id: String,
    /// Its version.
    pub version: u32,
}

/// A quick answer, without the tools.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct QuickCheck {
    /// Good.
    pub ok: bool,
    /// What it says.
    pub text: String,
    /// The .nup's titles.
    pub titles: Option<Vec<NupTitle>>,
    /// The folder's build id.
    pub build_id: Option<String>,
}

impl QuickCheck {
    fn new(ok: bool, text: impl Into<String>) -> Self {
        Self { ok, text: text.into(), titles: None, build_id: None }
    }

    /// The answer is final (a problem, or a folder whose build id was read): the tools' check adds nothing for folders.
    pub fn final_(&self) -> bool {
        !self.ok || self.build_id.is_some()
    }
}

/// make_game.py --check's answer.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct CheckResult {
    /// Good.
    pub ok: bool,
    /// What it says.
    pub text: String,
    /// The build id it named.
    pub build_id: Option<String>,
    /// There were no tools to ask.
    pub tools_missing: bool,
}

impl CheckResult {
    fn new(ok: bool, text: impl Into<String>, build_id: Option<String>) -> Self {
        Self { ok, text: text.into(), build_id, tools_missing: false }
    }
}

/// Room for a build on a disk (DESIGN 6: "Takes 60 GB while building, 24 GB after. 212 GB free on D:").
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SpaceInfo {
    /// The disk.
    pub disk: String,
    /// Its free bytes, when known.
    pub free: Option<i64>,
    /// What a build takes while it runs.
    pub need_while_building: i64,
    /// What a game folder keeps.
    pub need_after: i64,
}

impl SpaceInfo {
    /// Not enough: the line turns ruby and the Build button is off (the old Setup only asked; DESIGN 6 turns it off).
    pub fn too_little(&self) -> bool {
        self.free.is_some_and(|f| f < self.need_while_building)
    }

    /// The line.
    pub fn text(&self) -> String {
        format!(
            "Takes {} GB while building, about {} GB after.{}",
            self.need_while_building >> 30,
            self.need_after >> 30,
            self.free.map(|f| format!(" {} GB free on {}.", f >> 30, paths::trim_end_seps(&self.disk))).unwrap_or_default()
        )
    }
}

/// The build id the patches, the hot list and the profile were made from: the supported game version is identified only by
/// this (make_game.py BUILD_ID; there is no literal "1.0.0" anywhere).
pub const SUPPORTED_BUILD_ID: &str = "e0f3ccfa";
/// What a build takes while it runs (old Shell.cs NeededBytes).
pub const NEEDED_WHILE_BUILDING: i64 = 60 << 30;
/// About what a built game folder keeps (DESIGN 6). An estimate, said with "about".
pub const NEEDED_AFTER: i64 = 24 << 30;
/// make_game.py PACKED_ROMFS: NX2navi's romfs folder holds one packed romfs.bin, which the builder cannot read.
pub const PACKED_ROMFS: &str = "This romfs folder is NX2navi's: it holds the game's data packed in one file (romfs.bin), which Triforce cannot \
read, so the game would crash at start. Choose your game file (.nup) instead, or romfs and exefs folders with \
the game's files unpacked in them.";

/// One dropped or picked path as a source (old Shell.cs Dropped): a *.nup; a folder named romfs or exefs (the other one beside
/// it is taken along when it is there); a folder holding romfs and exefs; a built game folder keeps its exefs as
/// .triforce_exefs beside romfs. merge: a source the player gave before, whose other half this path may be. None when the path
/// is none of these.
pub fn normalize(path: &str, merge: Option<&GameSource>) -> Option<GameSource> {
    if path.trim().is_empty() {
        return None;
    }
    let path = path.trim().trim_matches('"');
    let path = PathBuf::from(paths::trimmed(&paths::full_path(Path::new(path)).ok()?));
    let name = paths::file_name(&path).to_lowercase();
    if name.ends_with(".nup") && !path.is_dir() {
        return Some(GameSource { kind: SourceKind::Nup, nup: Some(path), romfs: None, exefs: None });
    }
    if !path.is_dir() {
        return None;
    }
    let parent = paths::parent(&path);
    let keep = merge.filter(|m| m.kind == SourceKind::Folders);
    if name == "romfs" {
        let exefs = exefs_beside(parent.as_deref()).or_else(|| keep.and_then(|k| k.exefs.clone()));
        return Some(GameSource { kind: SourceKind::Folders, nup: None, romfs: Some(path), exefs });
    }
    if name == "exefs" || name == ".triforce_exefs" || name == ".hookshot_exefs" {
        let romfs = match &parent {
            Some(p) if p.join("romfs").is_dir() => Some(p.join("romfs")),
            _ => keep.and_then(|k| k.romfs.clone()),
        };
        return Some(GameSource { kind: SourceKind::Folders, nup: None, romfs, exefs: Some(path) });
    }
    if path.join("romfs").is_dir() {
        if let Some(exefs) = exefs_beside(Some(&path)) {
            return Some(GameSource { kind: SourceKind::Folders, nup: None, romfs: Some(path.join("romfs")), exefs: Some(exefs) });
        }
    }
    // (a folder with one .nup in it: that file)
    let nups: Vec<PathBuf> = std::fs::read_dir(&path)
        .map(|l| l.flatten().map(|e| e.path()).filter(|p| p.is_file() && paths::extension(p).eq_ignore_ascii_case(".nup")).collect())
        .unwrap_or_default();
    if nups.len() == 1 {
        return Some(GameSource { kind: SourceKind::Nup, nup: nups.into_iter().next(), romfs: None, exefs: None });
    }
    None
}

fn exefs_beside(folder: Option<&Path>) -> Option<PathBuf> {
    let folder = folder?;
    ["exefs", ".triforce_exefs", ".hookshot_exefs"].iter().map(|n| folder.join(n)).find(|p| p.is_dir())
}

/// The checks that need no tools. A .nup: there, and its header reads ("NUP\x01", a table of titles). Folders: there,
/// exefs\main an NSO whose build id is read (0x40..0x60 of its header) and compared, and no packed romfs.bin.
pub fn quick(s: &GameSource) -> QuickCheck {
    if s.kind == SourceKind::Nup {
        let Some(nup) = s.nup.as_ref().filter(|n| n.is_file()) else {
            return QuickCheck::new(false, format!("The file is not there: {}", s.nup.as_deref().map(|n| n.display().to_string()).unwrap_or_default()));
        };
        return match read_nup_titles(nup) {
            Ok(titles) if titles.is_empty() => QuickCheck::new(false, "This .nup file holds no game."),
            Ok(titles) => {
                if !titles.iter().any(|t| t.id.eq_ignore_ascii_case("0400486024dec000")) {
                    let ids: Vec<String> = titles.iter().map(|t| t.id.to_uppercase()).collect();
                    let mut q = QuickCheck::new(false, format!("This .nup file holds another game ({}), not Ocarina of Time (0400486024DEC000).", ids.join(", ")));
                    q.titles = Some(titles);
                    return q;
                }
                let mut q = QuickCheck::new(true, "The game file reads.");
                q.titles = Some(titles);
                q
            }
            Err(e) => QuickCheck::new(false, format!("This is not a .nup game file Triforce can read ({e}).")),
        };
    }
    if s.missing() == Some("romfs") {
        return QuickCheck::new(false, "Choose the romfs folder too.");
    }
    if s.romfs.as_ref().is_some_and(|r| r.join("romfs.bin").is_file()) {
        return QuickCheck::new(false, PACKED_ROMFS);
    }
    if s.missing() == Some("exefs") {
        return QuickCheck::new(false, "Choose the exefs folder too.");
    }
    let main = s.exefs.as_ref().map(|e| e.join("main")).unwrap_or_default();
    if !main.is_file() {
        return QuickCheck::new(false, "The exefs folder has no main file: it is not the game's exefs.");
    }
    let Some(bid) = build_id_of(&main) else { return QuickCheck::new(false, format!("{} is not a game executable", main.display())) };
    let mut q = if bid.starts_with(SUPPORTED_BUILD_ID) {
        QuickCheck::new(true, format!("This is the version Triforce supports (build {}).", &bid[..8]))
    } else {
        QuickCheck::new(false, format!("This is build {}. Triforce supports build {}.", &bid[..8], SUPPORTED_BUILD_ID))
    };
    q.build_id = Some(bid);
    q
}

/// The module id of an NSO, plain or compressed (the header is the same): bytes 0x40..0x60 as hex; None when it is no NSO
/// (make_game.py build_id).
pub fn build_id_of(main: &Path) -> Option<String> {
    let mut f = std::fs::File::open(main).ok()?;
    let mut head = [0u8; 0x60];
    f.read_exact(&mut head).ok()?;
    if &head[0..4] != b"NSO0" {
        return None;
    }
    Some(head[0x40..0x60].iter().map(|b| format!("{b:02x}")).collect())
}

fn bad(text: impl Into<String>) -> anyhow::Error {
    anyhow::anyhow!(text.into())
}

/// The titles in a .nup's header, newest version first. Opened read-only, sharing reads: a .nup is never written. Layout
/// (nx2/nup.py): a 0x80-byte header ("NUP\x01", u64 file size at +0x40), then at 0x80 the TOC ("TOC\x01", u32 titles at +4),
/// the titles 0x40 each from 0xb0: u64 title id, u32 root, u32 exefs, u32 romfs, u32 version. A package shorter than its header
/// says is a download or copy that did not finish (nup.py says so too, but 30 minutes into a build it once did).
pub fn read_nup_titles(nup: &Path) -> Result<Vec<NupTitle>> {
    let mut f = std::fs::File::open(nup)?;
    let len = f.seek(std::io::SeekFrom::End(0))?;
    f.seek(std::io::SeekFrom::Start(0))?;
    let mut head = [0u8; 0x80];
    if f.read_exact(&mut head).is_err() {
        return Err(bad("the file is too short"));
    }
    if &head[0..4] != b"NUP\x01" {
        return Err(bad("not a NUP package"));
    }
    let size = i64::from_le_bytes(head[0x40..0x48].try_into().unwrap_or_default());
    if size > 0 && (len as i64) < size {
        return Err(bad(format!(
            "the .nup file is incomplete: it is {} MB, its header says {} MB. Download or copy it again (wait for the download to finish) and check that the drive had room",
            len >> 20,
            size >> 20
        )));
    }
    let mut t = [0u8; 0x30];
    if f.read_exact(&mut t).is_err() || &t[0..4] != b"TOC\x01" {
        return Err(bad("no table of contents"));
    }
    let count = u32::from_le_bytes(t[4..8].try_into().unwrap_or_default());
    if count == 0 || count > 64 {
        return Err(bad(format!("an odd number of titles ({count})")));
    }
    let mut titles = Vec::new();
    let mut rec = [0u8; 0x40];
    for _ in 0..count {
        if f.read_exact(&mut rec).is_err() {
            return Err(bad("the title table is cut off"));
        }
        let id = u64::from_le_bytes(rec[0..8].try_into().unwrap_or_default());
        let version = u32::from_le_bytes(rec[0x14..0x18].try_into().unwrap_or_default());
        titles.push(NupTitle { id: format!("{id:016x}"), version });
    }
    // (OrderByDescending: stable)
    titles.sort_by_key(|t| std::cmp::Reverse(t.version));
    Ok(titles)
}

/// The words the add screen shows for a bad check (old: the localized VersionBad when the text starts "This is build").
pub fn is_wrong_version(text: &str) -> bool {
    text.starts_with("This is build")
}

fn parse_build_id(text: &str) -> Option<String> {
    let re = Regex::new(r"build ([0-9a-f]{8})").ok()?;
    re.captures(text).map(|m| m[1].to_string())
}

/// The game files' intake.
pub struct GameIntake {
    ctx: TriforceContext,
}

impl GameIntake {
    /// The intake of a context.
    pub fn new(ctx: &TriforceContext) -> Self {
        Self { ctx: ctx.clone() }
    }

    /// The full check (old Runner.Check; make_game.py check): --check --nup f, or --check --exefs d --romfs d (the romfs too:
    /// NX2navi's packed romfs.bin is refused now, not after a 45-minute build). Without tools: tools_missing. Err only when
    /// cancelled.
    pub fn check(&self, s: &GameSource, cancel: &Cancel) -> Result<CheckResult> {
        let Some(tools) = Tools::new(&self.ctx).find() else {
            let mut r = CheckResult::new(false, "The Triforce tools are not here yet: they come with the first update check.", None);
            r.tools_missing = true;
            return Ok(r);
        };
        let mut args: Vec<String> = vec!["--check".into()];
        let p = |x: &Option<PathBuf>| x.as_ref().map(|p| p.to_string_lossy().into_owned()).unwrap_or_default();
        match s.kind {
            SourceKind::Nup => args.extend(["--nup".to_string(), p(&s.nup)]),
            SourceKind::Folders => args.extend(["--exefs".to_string(), p(&s.exefs), "--romfs".to_string(), p(&s.romfs)]),
        }
        let mut result = CheckResult::new(false, "The game files could not be read.", None);
        let mut cmd = build_runner::start_info(&self.ctx, &tools, &args, None, false);
        let mut child = match cmd.spawn() {
            Ok(c) => c,
            Err(_) => {
                if self.ctx.is_windows() && tools.root.join("python").is_dir() && !tools.root.join("python").join("python.exe").is_file() {
                    return Ok(CheckResult::new(
                        false,
                        "Triforce's own Python (tools\\python\\python.exe) is missing. Your antivirus probably removed it: restore it from \
                         quarantine, or start Triforce again to download the tools once more.",
                        None,
                    ));
                }
                return Ok(CheckResult::new(false, "Python was not found. Start Triforce again to download the Triforce tools.", None));
            }
        };
        drop(child.stdin.take());
        if let Some(mut e) = child.stderr.take() {
            std::thread::spawn(move || {
                let _ = std::io::copy(&mut e, &mut std::io::sink());
            });
        }
        let out = child.stdout.take();
        let child = Arc::new(Mutex::new(child));
        let killer = {
            let child = child.clone();
            let platform = self.ctx.platform().clone();
            cancel.register(move || {
                if let Ok(mut c) = child.lock() {
                    platform.kill_tree(&mut c);
                }
            })
        };
        if let Some(out) = out {
            for line in BufReader::new(out).lines() {
                let Ok(line) = line else { break };
                if cancel.is_cancelled() {
                    break;
                }
                match build_protocol::parse(&line) {
                    BuildEvent::Check { ok, text } => {
                        let bid = parse_build_id(&text);
                        result = CheckResult::new(ok, text, bid);
                    }
                    BuildEvent::Error(x) => result = CheckResult::new(false, x, None),
                    _ => {}
                }
            }
        }
        loop {
            if let Ok(mut c) = child.lock() {
                if let Ok(Some(_)) | Err(_) = c.try_wait() {
                    break;
                }
            }
            if cancel.is_cancelled() {
                if let Ok(mut c) = child.lock() {
                    self.ctx.platform().kill_tree(&mut c);
                }
                break;
            }
            std::thread::sleep(std::time::Duration::from_millis(20));
        }
        drop(killer);
        if cancel.is_cancelled() {
            return Err(Cancelled.into());
        }
        self.ctx.log().write(&format!("check {}: {}{}", args.join(" "), if result.ok { "OK " } else { "BAD " }, result.text));
        Ok(result)
    }

    /// Room where the game is built.
    pub fn space(&self, out_folder: &Path) -> SpaceInfo {
        SpaceInfo {
            disk: self.ctx.platform().disk(out_folder),
            free: self.ctx.free_bytes(out_folder),
            need_while_building: NEEDED_WHILE_BUILDING,
            need_after: NEEDED_AFTER,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn made_up_nup_and_nso() {
        let dir = std::env::temp_dir().join(format!("tf-intake-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        // (a made-up package: the header and two titles, nothing of any game)
        let mut b = vec![0u8; 0xb0 + 2 * 0x40];
        b[0..4].copy_from_slice(b"NUP\x01");
        let len = b.len() as i64;
        b[0x40..0x48].copy_from_slice(&len.to_le_bytes());
        b[0x80..0x84].copy_from_slice(b"TOC\x01");
        b[0x84..0x88].copy_from_slice(&2u32.to_le_bytes());
        b[0xb0..0xb8].copy_from_slice(&0x0400486024dec000u64.to_le_bytes());
        b[0xb0 + 0x14..0xb0 + 0x18].copy_from_slice(&0u32.to_le_bytes());
        b[0xf0..0xf8].copy_from_slice(&0x0400486024dec800u64.to_le_bytes());
        b[0xf0 + 0x14..0xf0 + 0x18].copy_from_slice(&65536u32.to_le_bytes());
        let nup = dir.join("game.nup");
        std::fs::write(&nup, &b).unwrap();
        let t = read_nup_titles(&nup).unwrap();
        assert_eq!(t[0], NupTitle { id: "0400486024dec800".into(), version: 65536 });
        let src = normalize(&nup.to_string_lossy(), None).unwrap();
        assert_eq!(src.kind, SourceKind::Nup);
        assert!(quick(&src).ok);
        std::fs::write(&nup, &b[..0x100]).unwrap();
        assert!(quick(&src).text.contains("incomplete"));

        let exefs = dir.join("exefs");
        std::fs::create_dir_all(&exefs).unwrap();
        std::fs::create_dir_all(dir.join("romfs")).unwrap();
        let mut nso = vec![0u8; 0x100];
        nso[0..4].copy_from_slice(b"NSO0");
        nso[0x40..0x44].copy_from_slice(&[0xe0, 0xf3, 0xcc, 0xfa]);
        std::fs::write(exefs.join("main"), &nso).unwrap();
        let src = normalize(&dir.join("romfs").to_string_lossy(), None).unwrap();
        assert_eq!(src.exefs.as_deref(), Some(exefs.as_path()));
        let q = quick(&src);
        assert!(q.ok && q.final_(), "{}", q.text);
        assert_eq!(q.text, "This is the version Triforce supports (build e0f3ccfa).");
        std::fs::write(dir.join("romfs").join("romfs.bin"), b"x").unwrap();
        assert_eq!(quick(&src).text, PACKED_ROMFS);
        assert_eq!(src.args()[0], "--romfs");
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn space_line() {
        let s = SpaceInfo { disk: "D:\\".into(), free: Some(212 << 30), need_while_building: NEEDED_WHILE_BUILDING, need_after: NEEDED_AFTER };
        assert_eq!(s.text(), "Takes 60 GB while building, about 24 GB after. 212 GB free on D:.");
        assert!(!s.too_little());
    }
}
