//! Ports `launcher/Logic/LinuxUpdate.cs`: Linux builder updates (builder/linux/linux_update.py; research/12 section 5).
//!
//! !!! BROKEN ON CURRENT RELEASES (research/12 5.4, verified from the release files 11-19): the parts self-update cannot work
//! today. The Forgejo releases carry only Triforce-Tools.zip, the Linux AppImage and TriforceSetup.exe: there is NO
//! triforce-linux.txt, so fetch_manifest gets a 404 and every "Update builder" ends in an error. Until the release process
//! publishes parts and the list to Forgejo, a Linux player updates by downloading the new AppImage
//! (Release::linux_app_image_url), which is what the launcher should offer. The parts INSTALLER (linux_update.install) is NOT
//! ported, as in the C#: TODO once the parts are published again.
//!
//! What is ported, as pure logic (with tests/test_linux_update.py's cases): the list's format, release_key, update_target,
//! choose_mode, tools_tag, game_version, and where the installed builder is (current, versions/<tag>/AppRun), which shipped
//! games (host/hos_update.c) and folder scripts (hookshot-folder) read.

use std::cmp::Ordering;
use std::fmt;
use std::path::{Path, PathBuf};

use anyhow::Result;

use crate::build_info;
use crate::cancel::Cancel;
use crate::guard::download::{self, HttpRequestError};
use crate::paths;
use crate::release::Release;
use crate::triforce_context::TriforceContext;

/// A part of the builder.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LinuxPart {
    /// Its SHA-256.
    pub sha: String,
    /// Its size.
    pub size: i64,
    /// Where it goes ("." the root).
    pub dest: String,
    /// Its address.
    pub url: String,
    /// The files it holds; None: a whole tree.
    pub files: Option<Vec<String>>,
}

/// The setup list of a release.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LinuxManifest {
    /// Its release.
    pub tag: String,
    /// Its parts.
    pub parts: Vec<LinuxPart>,
}

/// FormatException: a setup list that is not one.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct FormatException(pub String);
impl fmt::Display for FormatException {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.0)
    }
}
impl std::error::Error for FormatException {}

/// A version to compare (linux_update.release_key): the numbers, then a prerelease before its release, then commits after a
/// tag (or changes to it) after that tag and before the next.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ReleaseKey {
    /// Its numbers.
    pub numbers: Vec<i32>,
    /// Not a prerelease.
    pub released: bool,
    /// Commits after the tag, or changes to it.
    pub after: bool,
}

impl PartialOrd for ReleaseKey {
    fn partial_cmp(&self, other: &Self) -> Option<Ordering> {
        Some(self.cmp(other))
    }
}

impl Ord for ReleaseKey {
    fn cmp(&self, o: &Self) -> Ordering {
        for (a, b) in self.numbers.iter().zip(&o.numbers) {
            if a != b {
                return a.cmp(b);
            }
        }
        self.numbers.len().cmp(&o.numbers.len()).then(self.released.cmp(&o.released)).then(self.after.cmp(&o.after))
    }
}

/// The newest release's list (releases/latest).
pub const LATEST_LIST: &str = "https://git.triforceproject.com/triforce/downloads/releases/latest/download/triforce-linux.txt";

/// LATEST_LIST from build_info's parts (the constant above spells them out: checked by a test).
pub fn latest_list() -> String {
    format!("{}/releases/latest/download/{}", build_info::DOWNLOADS, build_info::LINUX_LIST_ASSET)
}

fn digits(s: &[u8], from: usize) -> usize {
    s[from.min(s.len())..].iter().take_while(|c| c.is_ascii_digit()).count()
}

/// A release tag (v2.0.5, v2.1.0-rc.1) or git describe's v2.0.5-3-g1a2b3c4[-dirty]; None for a build that names no release
/// (a bare commit, dev, nothing). (The C#'s pattern, read by hand: `^(?=v|\d+\.)v?(\d+(?:\.\d+)*)(?:-(?!\d+-g|dirty$)
/// ([0-9A-Za-z]+(?:\.[0-9A-Za-z]+)*))?(-\d+-g[0-9a-f]+)?(-dirty)?$`; a number too big for an int is none.)
pub fn key(tag: Option<&str>) -> Option<ReleaseKey> {
    let s = tag.unwrap_or("").trim();
    let b = s.as_bytes();
    let lead = digits(b, 0);
    if !(s.starts_with('v') || lead > 0 && b.get(lead) == Some(&b'.')) {
        return None;
    }
    let mut i = usize::from(s.starts_with('v'));
    let mut numbers = Vec::new();
    loop {
        let d = digits(b, i);
        if d == 0 {
            return None;
        }
        numbers.push(s[i..i + d].parse::<i32>().ok()?);
        i += d;
        if b.get(i) == Some(&b'.') && digits(b, i + 1) > 0 {
            i += 1;
        } else {
            break;
        }
    }
    let alnum = |c: &u8| c.is_ascii_alphanumeric();
    let mut released = true;
    if b.get(i) == Some(&b'-') {
        let r = &b[i + 1..];
        let d = digits(r, 0);
        let excluded = (d > 0 && r[d..].starts_with(b"-g")) || r == b"dirty";
        if !excluded {
            let mut j = 0;
            let mut ok = false;
            loop {
                let n = r[j..].iter().take_while(|c| alnum(c)).count();
                if n == 0 {
                    break;
                }
                ok = true;
                j += n;
                if r.get(j) == Some(&b'.') && r.get(j + 1).is_some_and(alnum) {
                    j += 1;
                } else {
                    break;
                }
            }
            if ok {
                released = false;
                i += 1 + j;
            }
        }
    }
    let mut after = false;
    if b.get(i) == Some(&b'-') {
        let r = &b[i + 1..];
        let d = digits(r, 0);
        if d > 0 && r[d..].starts_with(b"-g") {
            let h = r[d + 2..].iter().take_while(|c| c.is_ascii_digit() || (b'a'..=b'f').contains(c)).count();
            if h > 0 {
                after = true;
                i += 1 + d + 2 + h;
            }
        }
    }
    if &b[i..] == b"-dirty" {
        after = true;
        i += 6;
    }
    (i == b.len()).then_some(ReleaseKey { numbers, released, after })
}

/// The newest version this builder knows of: the latest release when it is newer than these tools, else the tools' own (issue
/// 902: a test build newer than the release is not taken back to it).
pub fn update_target(latest: Option<&str>, tools: Option<&str>) -> Option<String> {
    let (l, t) = (latest.filter(|s| !s.is_empty()), tools.filter(|s| !s.is_empty()));
    let (Some(l), Some(t)) = (l, t) else { return if latest.is_none_or(str::is_empty) { tools.map(str::to_string) } else { latest.map(str::to_string) } };
    match (key(Some(t)), key(Some(l))) {
        (Some(have), Some(out)) if out > have => Some(l.to_string()),
        _ => Some(t.to_string()),
    }
}

/// Is the release a newer builder than these tools?
pub fn builder_newer(latest: Option<&str>, tools: Option<&str>) -> bool {
    latest.is_some_and(|l| !l.is_empty()) && tools.is_some_and(|t| !t.is_empty()) && update_target(latest, tools).as_deref() != tools
}

/// What the builder's button does (choose_mode): "update-game" (an older game that still has its files), "up-to-date" (play),
/// "update-builder", or "build".
pub fn choose_mode(game: Option<&str>, tools: Option<&str>, latest: Option<&str>, source_picked: bool, kept: bool) -> &'static str {
    let target = update_target(latest, tools);
    let game = game.filter(|g| !g.is_empty());
    if kept && game.is_some() && target.as_deref().is_some_and(|t| !t.is_empty()) && game != target.as_deref() && !source_picked {
        return "update-game";
    }
    if game.is_some() && !source_picked {
        return "up-to-date";
    }
    if latest.is_some_and(|l| !l.is_empty()) && tools.is_some_and(|t| !t.is_empty()) && target.as_deref() != tools {
        return "update-builder";
    }
    "build"
}

fn bad(s: &str) -> anyhow::Error {
    FormatException(s.to_string()).into()
}

/// The setup list (parse_list). local: a list from this PC, whose parts may be file:// links; a downloaded one's are https.
/// Err(FormatException) for anything else.
pub fn parse_list(text: &str, local: bool) -> Result<LinuxManifest> {
    let mut tag = String::new();
    let mut parts: Vec<LinuxPart> = Vec::new();
    for raw in text.replace('\r', "").split('\n') {
        let line = raw.trim();
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        if let Some(t) = line.strip_prefix("tag ") {
            tag = t.trim().to_string();
        } else if line.starts_with("part ") {
            let bits: Vec<&str> = line.split(' ').collect();
            let size = bits.get(2).and_then(|s| s.parse::<i64>().ok());
            let (5, Some(size)) = (bits.len(), size) else { return Err(bad("a part line needs sha, size, directory and url")) };
            parts.push(LinuxPart { sha: bits[1].into(), size, dest: bits[3].into(), url: bits[4].into(), files: Some(Vec::new()) });
        } else if line == "tree" {
            let Some(p) = parts.last_mut() else { return Err(bad("tree with no part")) };
            p.files = None;
        } else if let Some(f) = line.strip_prefix("file ") {
            match parts.last_mut().and_then(|p| p.files.as_mut()) {
                Some(files) => files.push(f.trim().to_string()),
                None => return Err(bad("file with no part")),
            }
        } else {
            return Err(bad("unknown list line"));
        }
    }
    if tag.is_empty() || parts.is_empty() {
        return Err(bad("the setup list has no release"));
    }
    // (the tag names a folder under versions/ that an update removes and remakes, and a part's names are paths in it)
    let tag_ok = (1..=128).contains(&tag.len()) && tag.bytes().all(|c| c.is_ascii_alphanumeric() || b"._+-".contains(&c)) && tag != "." && tag != "..";
    if !tag_ok {
        return Err(bad("the setup list's tag is not a version name"));
    }
    for p in &parts {
        let sha_ok = p.sha.len() == 64 && p.sha.bytes().all(|c| c.is_ascii_digit() || (b'a'..=b'f').contains(&c));
        if !sha_ok || !(p.url.starts_with("https://") || local && p.url.starts_with("file://")) {
            return Err(bad("a part line has a bad checksum or link"));
        }
        if p.dest != "." {
            if let Some(why) = safe_name(&p.dest) {
                return Err(bad(why));
            }
        }
        for n in p.files.iter().flatten() {
            if let Some(why) = safe_name(n) {
                return Err(bad(why));
            }
        }
    }
    Ok(LinuxManifest { tag, parts })
}

/// A relative path that stays inside the folder it names a place in (linux_update._safe_name), None when it does.
fn safe_name(name: &str) -> Option<&'static str> {
    (name.is_empty() || name.starts_with('/') || name.split('/').any(|p| p == "..")).then_some("the zip has a path outside its folder")
}

/// The release these tools are, from VERSION or version.txt (tools_tag).
pub fn tools_tag(root: Option<&Path>) -> String {
    let Some(root) = root.filter(|r| !r.as_os_str().is_empty()) else { return String::new() };
    for rel in ["usr/share/hookshot/VERSION", "usr/share/hookshot/version.txt", "VERSION", "version.txt"] {
        let path = root.join(rel);
        if !path.is_file() {
            continue;
        }
        if let Some(line) = paths::first_line(&path).filter(|l| !l.is_empty()) {
            return line;
        }
    }
    String::new()
}

/// The builder an update installed: data_root/versions/<current>/AppRun, None when none (hookshot-folder installed()).
pub fn installed_app_run(data_root: &Path) -> Option<PathBuf> {
    let current = data_root.join("current");
    if !current.is_file() {
        return None;
    }
    let tag: String = paths::read_text(&current).ok()?.chars().filter(|c| !matches!(c, ' ' | '\r' | '\n')).collect();
    let run = data_root.join("versions").join(&tag).join("AppRun");
    (!tag.is_empty() && run.is_file()).then_some(run)
}

fn get_string(http: &ureq::Agent, url: &str, cancel: &Cancel) -> Result<String> {
    let r = download::get(http, url, &[], cancel, None)?;
    download::ensure_success(&r)?;
    download::text(r, 4 << 20, cancel)
}

/// The newest release's own list, by its tag (so a pre-release is found), else releases/latest (fetch_manifest).
/// HOOKSHOT_LINUX_LIST=<file> overrides. SEE THE NOTE AT THE TOP: no release has a list today.
pub fn fetch_manifest(ctx: &TriforceContext, http: &ureq::Agent, latest: Option<&Release>, cancel: &Cancel) -> Result<LinuxManifest> {
    if let Some(local) = ctx.env("HOOKSHOT_LINUX_LIST").filter(|l| !l.is_empty()) {
        return parse_list(&paths::read_text(Path::new(&local))?, true);
    }
    let tag = latest.map(|r| r.tag.clone()).unwrap_or_default();
    if let Some(listed) = latest.and_then(|r| r.linux_list_url.as_deref()).filter(|l| l.starts_with("https://")) {
        return parse_list(&get_string(http, listed, cancel)?, false);
    }
    if !tag.is_empty() && tag.chars().all(|c| c.is_alphanumeric() || "._-".contains(c)) {
        let url = format!("{}/releases/download/{}/{}", build_info::DOWNLOADS, tag, build_info::LINUX_LIST_ASSET);
        match get_string(http, &url, cancel) {
            Ok(text) => return parse_list(&text, false),
            Err(e) if e.downcast_ref::<HttpRequestError>().is_some() => {}
            Err(e) => return Err(e),
        }
    }
    parse_list(&get_string(http, &latest_list(), cancel)?, false)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn k(s: &str) -> Option<ReleaseKey> {
        key(Some(s))
    }

    #[test]
    fn keys() {
        assert_eq!(k("v2.0.5"), Some(ReleaseKey { numbers: vec![2, 0, 5], released: true, after: false }));
        assert_eq!(k("v2.1.0-rc.1"), Some(ReleaseKey { numbers: vec![2, 1, 0], released: false, after: false }));
        assert_eq!(k("v2.0.5-3-g1a2b3c4"), Some(ReleaseKey { numbers: vec![2, 0, 5], released: true, after: true }));
        assert_eq!(k("v2.0.5-dirty"), Some(ReleaseKey { numbers: vec![2, 0, 5], released: true, after: true }));
        assert_eq!(k("v2.0.5-rc.1-3-gabc-dirty"), Some(ReleaseKey { numbers: vec![2, 0, 5], released: false, after: true }));
        assert_eq!(k("2.0"), Some(ReleaseKey { numbers: vec![2, 0], released: true, after: false }));
        assert_eq!(k("2"), None);
        assert_eq!(k("dev"), None);
        assert_eq!(k("1a2b3c4"), None);
        assert_eq!(k(""), None);
        assert_eq!(k("v2.0.5-3-g"), None);
        assert!(k("v2.1.0-rc.1") < k("v2.1.0"));
        assert!(k("v2.1.0") < k("v2.1.0-1-gabc"));
        assert!(k("v2.1.0-1-gabc") < k("v2.1.1"));
        assert_eq!(update_target(Some("v2.1.0"), Some("v2.0.0")).as_deref(), Some("v2.1.0"));
        assert_eq!(update_target(Some("v2.0.0"), Some("v2.1.0-3-gabc")).as_deref(), Some("v2.1.0-3-gabc"));
        assert_eq!(update_target(None, Some("v1")).as_deref(), Some("v1"));
        assert!(builder_newer(Some("v2.1.0"), Some("v2.0.0")));
        assert!(!builder_newer(Some("v2.1.0"), Some("dev")));
        assert_eq!(choose_mode(Some("v1.0.0"), Some("v1.0.0"), Some("v1.1.0"), false, true), "update-game");
        assert_eq!(choose_mode(Some("v1.0.0"), Some("v1.0.0"), Some("v1.1.0"), false, false), "up-to-date");
        assert_eq!(choose_mode(None, Some("v1.0.0"), Some("v1.1.0"), false, false), "update-builder");
        assert_eq!(choose_mode(None, Some("v1.1.0"), Some("v1.1.0"), false, false), "build");
        assert_eq!(LATEST_LIST, latest_list());
    }

    #[test]
    fn lists() {
        let sha = "a".repeat(64);
        let text = format!("# list\ntag v1.0.0\npart {sha} 10 . https://x/a.zip\ntree\npart {sha} 5 usr/lib file:///tmp/b.zip\nfile x.so\n");
        let m = parse_list(&text, true).unwrap();
        assert_eq!(m.tag, "v1.0.0");
        assert_eq!(m.parts[0].files, None);
        assert_eq!(m.parts[1].files.as_deref(), Some(&["x.so".to_string()][..]));
        assert!(parse_list(&text, false).is_err());
        let e = parse_list("tag ..\n", true).unwrap_err();
        assert_eq!(e.to_string(), "the setup list has no release");
        assert!(parse_list(&text.replace("usr/lib", "../x"), true).is_err());
        assert!(parse_list("what\n", true).unwrap_err().downcast_ref::<FormatException>().is_some());
    }
}
