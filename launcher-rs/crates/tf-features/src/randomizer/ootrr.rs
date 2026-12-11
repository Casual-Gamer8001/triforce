//! Ports launcher/Logic/Randomizer/Ootrr.cs.
//! (Triforce) OOTRR, the Ocarina of Time Remake Randomizer (github.com/ootrando/ootrr, GPL-3.0 as Triforce is), as the launcher's
//! Randomizer page uses it: one release of its command-line program, downloaded on first use and checked against the SHA-256 this
//! file names, then run for its settings (settings-dump), a seed (generate) and the seed's files (build, NX2navi's layout:
//! <game>\mods\<name>\romfs, which host/mods.c reads). Nothing of OOTRR is in Triforce's source or its release.
//!
//!   randomizer\ootrr\<version>\ootrr(.exe)   the program, with its LICENSE, NOTICE and README, and portable.txt (OOTRR keeps its
//!                                            caches in a data folder beside itself, not in the user's profile). Not in tools:
//!                                            an update of the tools replaces that folder whole (11-26)
//!   downloads\ootrr\<release file>      the release file while it downloads (Downloader: a stopped download goes on from its .part)
//!
//! A file whose hash is not the pinned one is deleted and never unpacked; only the program's own few files are taken out of it,
//! flat into the folder, so nothing in the archive can reach outside it. Another OOTRR release is another pin here.
//! ((Triforce, 12-05) The pin here is the built-in one: what a fresh install uses. The Randomizer page's Update button
//! (ootrr_update.rs) takes a newer release from GitHub, checked against its own SHA256SUMS.txt, and the launcher's settings keep
//! it (setting_names::OOTRR: version, tag, file, size, SHA-256): that one is used from then on, as long as it is newer than the
//! built-in one. Each version has its own folder, so a seed's work never runs on a program half replaced.)
use std::fmt;
use std::io::{BufRead, BufReader, Read};
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::{mpsc, LazyLock};
use std::time::Duration;

use regex::Regex;

use sha2::{Digest, Sha256};
use tf_logic::cancel::{Cancel, Cancelled};
use tf_logic::guard::download::{DownloadProgress, Downloader};
use tf_logic::platform::settings::setting_names;
use tf_logic::TriforceContext;

use super::randomizer::WORK_FOLDER;

/// One file of an OOTRR release for one system: its name, size and SHA-256 (from the release's SHA256SUMS.txt, which GitHub's
/// build attestation ties to the tagged source).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct OotrrFile {
    /// The release file's name.
    pub name: String,
    /// Its size in bytes.
    pub size: i64,
    /// Its SHA-256, lower-case hex.
    pub sha256: String,
}

impl OotrrFile {
    /// A release file.
    pub fn new(name: impl Into<String>, size: i64, sha256: impl Into<String>) -> Self {
        Self { name: name.into(), size, sha256: sha256.into() }
    }
}

/// ((Triforce, 12-05) A release of OOTRR the launcher runs: its version (0.9.0), its tag on GitHub (v0.9.0) and its file for
/// this system. Kept in the launcher's settings as one line, "version|tag|file|size|sha256".
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct OotrrPin {
    /// Its version.
    pub version: String,
    /// Its tag on GitHub.
    pub tag: String,
    /// Its file for this system.
    pub file: OotrrFile,
}

static PIN_NAME: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"^[A-Za-z0-9][A-Za-z0-9._-]{0,119}$").expect("a regex"));
static PIN_SHA: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"^[0-9a-f]{64}$").expect("a regex"));
// (the C#'s \d: here only 0-9, which int.Parse reads; another script's digits are no version rather than an exception)
static VERSION_TEXT: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"^v?([0-9]{1,6})(\.[0-9]{1,6}){0,3}$").expect("a regex"));

impl OotrrPin {
    /// The most a release file may be (OOTRR's are about 6 MB).
    pub const MOST: i64 = 256 << 20;

    /// A pin.
    pub fn new(version: impl Into<String>, tag: impl Into<String>, file: OotrrFile) -> Self {
        Self { version: version.into(), tag: tag.into(), file }
    }

    /// The line kept in the settings.
    pub fn to_setting(&self) -> String {
        [self.version.as_str(), &self.tag, &self.file.name, &self.file.size.to_string(), &self.file.sha256].join("|")
    }

    /// A kept line read back: None for anything that is not one (a hand-edited value, a cut-off one).
    pub fn parse(line: Option<&str>) -> Option<OotrrPin> {
        let p: Vec<&str> = line.unwrap_or("").split('|').collect();
        if p.len() != 5
            || Ootrr::parse_version(Some(p[0])).is_none()
            || !Self::good_tag(Some(p[1]), p[0])
            || !Self::good_name(Some(p[2]))
            || !PIN_SHA.is_match(p[4])
        {
            return None;
        }
        // (NumberStyles.None: digits only, no sign, no spaces)
        if p[3].is_empty() || !p[3].bytes().all(|b| b.is_ascii_digit()) {
            return None;
        }
        let size = p[3].parse::<i64>().ok()?;
        if size <= 0 || size > Self::MOST {
            return None;
        }
        Some(OotrrPin::new(p[0], p[1], OotrrFile::new(p[2], size, p[4])))
    }

    /// A file name as a release may carry it: letters, digits, . _ -, and never "..": it becomes a file in the downloads folder.
    pub fn good_name(name: Option<&str>) -> bool {
        name.is_some_and(|n| PIN_NAME.is_match(n) && !n.contains(".."))
    }

    /// A tag that is this version, with or without its v.
    pub fn good_tag(tag: Option<&str>, version: &str) -> bool {
        tag.is_some_and(|t| t == version || t.strip_prefix('v') == Some(version))
    }
}

/// What OOTRR said when it did not do what it was asked: a whole sentence for the page. (C#: OotrrException)
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct OotrrError {
    /// The sentence.
    pub message: String,
    /// The code the program ended with, when it ran and refused; None when it never ran (not installed, not started) or the
    /// launcher itself says no.
    pub exit: Option<i32>,
}

impl OotrrError {
    /// The launcher's own refusal (no exit code).
    pub fn new(message: impl Into<String>) -> Self {
        Self { message: message.into(), exit: None }
    }
}

impl fmt::Display for OotrrError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.message)
    }
}

impl std::error::Error for OotrrError {}

/// A run of the program: its exit code and everything it printed.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct OotrrRun {
    /// Its exit code.
    pub exit: i32,
    /// Its standard output.
    pub out: String,
    /// Its standard error.
    pub err: String,
}

/// The files the launcher takes out of a release (the program by its name on each system; the others as they are).
const KEEP: [&str; 4] = ["LICENSE", "NOTICE", "README.md", "portable.txt"];
const STAMP: &str = ".triforce-ootrr";
const NL: &str = if cfg!(windows) { "\r\n" } else { "\n" };

/// OOTRR's program: its release (the built-in one, or the one an update took), its download and its runs.
pub struct Ootrr {
    ctx: TriforceContext,
    downloader: Downloader,
    file: OotrrFile,
    version: String,
    tag: String,
}

impl Ootrr {
    /// The built-in release: what a fresh install uses, and what the launcher goes back to. To move to another: its version,
    /// and each file's size (GitHub's asset list) and SHA-256 (its SHA256SUMS.txt; check them with
    /// `gh attestation verify <file> --repo ootrando/ootrr`). ((Triforce, 12-05) 0.9.0, from 0.8.2: its settings-dump has the
    /// same schema (1) and string prefix (OOTRR1-); generate and build take what they took. Its build also merges the other mods
    /// that are on into the seed, leaving out the seeds it knows (Randomizer::mark_seeds), and writes a zip of the mod beside it,
    /// which the launcher takes away.)
    pub const BUILTIN: &'static str = "0.9.0";
    /// OOTRR's repository.
    pub const REPO: &'static str = "https://github.com/ootrando/ootrr";

    /// The built-in Windows release file.
    pub fn windows() -> OotrrFile {
        OotrrFile::new(
            "OOTRR-0.9.0-windows-x64-portable.zip",
            6407550,
            "3bbf4adaf8c746592e28acfd32f15448830ead923f1e1a9c2a087e2face46f1d",
        )
    }

    /// The built-in Linux release file.
    pub fn linux() -> OotrrFile {
        OotrrFile::new("OOTRR-0.9.0-linux-x86_64.tar.gz", 6268430, "cf19121c0fd55cf538c5e24b3170ec1d91a413dcf33925c67a46dcbf1d41e8e7")
    }

    /// The built-in release for a system.
    pub fn builtin_pin(windows: bool) -> OotrrPin {
        OotrrPin::new(Self::BUILTIN, format!("v{}", Self::BUILTIN), if windows { Self::windows() } else { Self::linux() })
    }

    /// file: the release file to fetch in place of the one in use for this system (a test's own), of the built-in version.
    /// Without a file: the release in use (in_use).
    pub fn new(ctx: &TriforceContext, downloader: Option<Downloader>, file: Option<OotrrFile>) -> Self {
        Self::with_version(ctx, downloader, file, None, None)
    }

    /// file: the release file to fetch in place of the one in use for this system (a test's own, or an update's), with its
    /// version (the built-in one when not named) and tag (v and the version when not named). Without a file: the release in
    /// use (in_use). (C#: the constructor's optional version and tag)
    pub fn with_version(
        ctx: &TriforceContext,
        downloader: Option<Downloader>,
        file: Option<OotrrFile>,
        version: Option<&str>,
        tag: Option<&str>,
    ) -> Self {
        let pin = match file {
            Some(file) => {
                let v = version.unwrap_or(Self::BUILTIN);
                OotrrPin::new(v, tag.map(str::to_string).unwrap_or_else(|| format!("v{v}")), file)
            }
            None => Self::in_use(ctx),
        };
        Self {
            ctx: ctx.clone(),
            downloader: downloader.unwrap_or_else(|| Downloader::new(ctx)),
            file: pin.file,
            version: pin.version,
            tag: pin.tag,
        }
    }

    /// The release file for this system.
    pub fn file(&self) -> OotrrFile {
        self.file.clone()
    }

    /// The version this program is (0.9.0): what a seed's marker and the page say.
    pub fn version(&self) -> &str {
        &self.version
    }

    /// Its tag on GitHub.
    pub fn tag(&self) -> &str {
        &self.tag
    }

    /// Its release: version, tag and file.
    pub fn pin(&self) -> OotrrPin {
        OotrrPin::new(self.version.clone(), self.tag.clone(), self.file.clone())
    }

    /// Is it the built-in release?
    pub fn is_builtin(&self) -> bool {
        self.version == Self::BUILTIN
    }

    /// The program's file name on this system.
    pub fn exe_name(&self) -> &'static str {
        if self.ctx.is_windows() {
            "ootrr.exe"
        } else {
            "ootrr"
        }
    }

    /// The program's folder: randomizer\ootrr\&lt;version&gt; in the launcher's folder.
    pub fn folder(&self) -> PathBuf {
        Self::folder_of(&self.ctx, &self.version)
    }

    /// A version's folder.
    pub fn folder_of(ctx: &TriforceContext, version: &str) -> PathBuf {
        ctx.home().join(WORK_FOLDER).join("ootrr").join(version)
    }

    /// Where the release file comes from: TRIFORCE_OOTRR_URL over GitHub's release page (a test's own server).
    pub fn url(&self) -> String {
        let base = match self.env("TRIFORCE_OOTRR_URL") {
            Some(u) => u.trim_end_matches('/').to_string(),
            None => format!("{}/releases/download/{}", Self::REPO, self.tag),
        };
        format!("{base}/{}", self.file.name)
    }

    fn env(&self, name: &str) -> Option<String> {
        self.ctx.env(name).filter(|v| !v.is_empty()).map(|v| v.trim().to_string())
    }

    // ---------------- which release ----------------

    /// ((Triforce, 12-05) The release kept by the Update button (the launcher's settings), when it reads as one; None when none
    /// is kept.
    pub fn remembered(ctx: &TriforceContext) -> Option<OotrrPin> {
        OotrrPin::parse(ctx.settings().get(setting_names::OOTRR).as_deref())
    }

    /// The release the launcher runs: the one the Update button kept when it is newer than the built-in one (a Triforce update
    /// that brings a newer one wins over an older one kept), else the built-in one.
    pub fn in_use(ctx: &TriforceContext) -> OotrrPin {
        match Self::remembered(ctx) {
            Some(r) if Self::compare_versions(Some(&r.version), Some(Self::BUILTIN)) > 0 => r,
            _ => Self::builtin_pin(ctx.is_windows()),
        }
    }

    /// Keeps a release as the one to run from now on (None: the built-in one again).
    pub fn remember(ctx: &TriforceContext, pin: Option<&OotrrPin>) -> anyhow::Result<()> {
        ctx.settings().set(setting_names::OOTRR, &pin.map(OotrrPin::to_setting).unwrap_or_default())
    }

    /// A version's numbers (0.10.0: 0, 10, 0; a v in front is taken), or None for one that is not plain numbers with dots
    /// (0.9.0-rc1, nightly-123: never an update).
    pub fn parse_version(text: Option<&str>) -> Option<Vec<i32>> {
        let text = text.unwrap_or("").trim();
        if !VERSION_TEXT.is_match(text) {
            return None;
        }
        text.trim_start_matches('v').split('.').map(|p| p.parse::<i32>().ok()).collect()
    }

    /// Which version is newer, number by number (0.10.0 is newer than 0.9.0; 1.0 and 1.0.0 are the same): above 0 when a is,
    /// below 0 when b is. One that is no version is older than any.
    pub fn compare_versions(a: Option<&str>, b: Option<&str>) -> i32 {
        let (x, y) = (Self::parse_version(a), Self::parse_version(b));
        let (Some(x), Some(y)) = (&x, &y) else {
            return i32::from(x.is_some()) - i32::from(y.is_some());
        };
        for i in 0..x.len().max(y.len()) {
            let d = x.get(i).copied().unwrap_or(0).cmp(&y.get(i).copied().unwrap_or(0));
            if d != std::cmp::Ordering::Equal {
                return d as i32;
            }
        }
        0
    }

    // ---------------- the program ----------------

    /// The program to run: TRIFORCE_OOTRR_EXE (a test's or a developer's own: in a test run or a local build only, as it runs
    /// any program), else the downloaded one. None before the download (or when the folder holds a program that is not the
    /// pinned release's).
    pub fn exe(&self) -> Option<PathBuf> {
        if let Some(own) = self.env("TRIFORCE_OOTRR_EXE") {
            if self.ctx.test_root().is_some() || tf_logic::build_info::is_dev() || self.ctx.env("TRIFORCE_DEV").as_deref() == Some("1") {
                let own = PathBuf::from(own);
                return own.is_file().then_some(own);
            }
        }
        self.installed().then(|| self.folder().join(self.exe_name()))
    }

    /// The program is there.
    pub fn have(&self) -> bool {
        self.exe().is_some()
    }

    /// ((Triforce, 12-05) Is this release's program in its folder, as unpacked from its checked file (whatever
    /// TRIFORCE_OOTRR_EXE says)?
    pub fn installed(&self) -> bool {
        self.folder().join(self.exe_name()).is_file() && self.read_stamp().as_deref() == Some(self.file.sha256.as_str())
    }

    fn read_stamp(&self) -> Option<String> {
        std::fs::read_to_string(self.folder().join(STAMP)).ok().map(|s| s.trim().to_string())
    }

    /// Downloads the pinned release file, checks its hash and unpacks the program. progress: 0..1 of the download.
    pub fn install(&self, http: &ureq::Agent, progress: Option<&dyn Fn(DownloadProgress)>, cancel: &Cancel) -> anyhow::Result<()> {
        if self.installed() {
            return Ok(());
        }
        let f = self.file();
        if !OotrrPin::good_name(Some(&f.name)) {
            return Err(OotrrError::new(format!(
                "The randomizer's release file has a name Triforce does not take: {}. Nothing was installed.",
                f.name
            ))
            .into());
        }
        let file = self.ctx.downloads_folder().join("ootrr").join(&f.name);
        let folder = self.folder();
        self.ctx.require(&file)?;
        self.ctx.require(&folder)?;
        self.downloader.to_file(http, &self.url(), &file, f.size, progress, cancel, 0)?;
        let hash = sha256_of(&file, cancel)?;
        if hash != f.sha256 {
            let _ = std::fs::remove_file(&file);
            return Err(OotrrError::new(format!(
                "The randomizer's download is not the file Triforce expects (its SHA-256 is {hash}). It was deleted and nothing was installed. Try again later."
            ))
            .into());
        }
        let mut temp = folder.as_os_str().to_owned();
        temp.push(".new");
        let temp = PathBuf::from(temp);
        if temp.is_dir() {
            std::fs::remove_dir_all(&temp)?;
        }
        std::fs::create_dir_all(&temp)?;
        let r = (|| -> anyhow::Result<()> {
            // ((Triforce, 12-05) an archive that does not unpack (its hash matched, so the release itself is broken): said plainly)
            let unpacked = if f.name.to_ascii_lowercase().ends_with(".zip") {
                self.unpack_zip(&file, &temp)
            } else {
                self.unpack_tar_gz(&file, &temp, cancel)
            };
            if let Err(e) = unpacked {
                if let Some(why) = invalid_data(&e) {
                    return Err(OotrrError::new(format!(
                        "The randomizer's download could not be unpacked ({why}). Nothing was installed."
                    ))
                    .into());
                }
                return Err(e);
            }
            if !temp.join(self.exe_name()).is_file() {
                return Err(OotrrError::new(format!("The randomizer's download holds no {}. Nothing was installed.", self.exe_name())).into());
            }
            // (portable: OOTRR keeps its caches in a data folder beside itself, so removing the folder removes all of it)
            let portable = temp.join("portable.txt");
            if !portable.is_file() {
                std::fs::write(&portable, "OOTRR portable (written by Triforce's launcher)\n")?;
            }
            std::fs::write(temp.join(STAMP), format!("{}\n", f.sha256))?;
            if folder.is_dir() {
                std::fs::remove_dir_all(&folder)?;
            }
            std::fs::rename(&temp, &folder)?;
            Ok(())
        })();
        if let Err(e) = r {
            let _ = std::fs::remove_dir_all(&temp);
            return Err(e);
        }
        let _ = std::fs::remove_file(&file);
        self.ctx.log().write(&format!("randomizer: OOTRR {} installed in {}", self.version, folder.display()));
        Ok(())
    }

    /// The name a release entry is taken out under (flat, in the folder), or None for an entry that is not kept.
    pub fn kept_name(&self, entry: &str) -> Option<String> {
        let name = entry.replace('\\', "/");
        let name = name.trim_end_matches('/');
        let depth = name.matches('/').count();
        if depth > 2 || name.split('/').any(|p| p == ".." || p == ".") {
            return None;
        }
        let leaf = &name[name.rfind('/').map(|i| i + 1).unwrap_or(0)..];
        if leaf == self.exe_name() {
            return Some(leaf.to_string());
        }
        KEEP.iter().find(|k| k.eq_ignore_ascii_case(leaf)).map(|k| k.to_string())
    }

    fn too_large() -> anyhow::Error {
        OotrrError::new("The randomizer's download holds a file far larger than the program. Nothing was installed.").into()
    }

    fn unpack_zip(&self, file: &Path, to: &Path) -> anyhow::Result<()> {
        let mut zip = zip::ZipArchive::new(std::fs::File::open(file)?)?;
        for i in 0..zip.len() {
            let mut e = zip.by_index(i)?;
            let full = e.name().to_string();
            if full.ends_with('/') {
                continue;
            }
            let Some(name) = self.kept_name(&full) else { continue };
            if e.size() > 256u64 << 20 {
                return Err(Self::too_large());
            }
            let mut o = std::fs::File::create(to.join(name))?;
            std::io::copy(&mut e, &mut o)?;
        }
        Ok(())
    }

    fn unpack_tar_gz(&self, file: &Path, to: &Path, cancel: &Cancel) -> anyhow::Result<()> {
        let gz = flate2::read::GzDecoder::new(std::fs::File::open(file)?);
        let mut tar = tar::Archive::new(gz);
        for e in tar.entries()? {
            cancel.check()?;
            let mut e = e?;
            if e.header().entry_type() != tar::EntryType::Regular {
                continue;
            }
            let entry = String::from_utf8_lossy(&e.path_bytes()).into_owned();
            let Some(name) = self.kept_name(&entry) else { continue };
            // (an entry with no data has no stream to copy: .NET's DataStream is null there)
            if e.size() == 0 {
                continue;
            }
            if e.size() > 256u64 << 20 {
                return Err(Self::too_large());
            }
            let path = to.join(&name);
            let mut o = std::fs::File::create(&path)?;
            std::io::copy(&mut e, &mut o)?;
            drop(o);
            #[cfg(unix)]
            if name == self.exe_name() {
                use std::os::unix::fs::PermissionsExt;
                std::fs::set_permissions(&path, std::fs::Permissions::from_mode(0o755))?;
            }
        }
        Ok(())
    }

    /// Removes the downloaded program (the folder of this version, its data folder with it).
    pub fn remove(&self) -> anyhow::Result<()> {
        let folder = self.folder();
        self.ctx.require(&folder)?;
        if folder.is_dir() {
            std::fs::remove_dir_all(&folder)?;
        }
        Ok(())
    }

    // ---------------- running it ----------------

    /// Runs the program with these arguments (each one whole, never through a shell) in its own folder. line: each line it
    /// prints, as it prints it. Cancelling ends it (Err(Cancelled)). An OotrrError when it is not there or ends with an error,
    /// with the error it printed.
    pub fn run<S: AsRef<std::ffi::OsStr>>(&self, args: &[S], line: Option<&dyn Fn(&str)>, cancel: &Cancel) -> anyhow::Result<OotrrRun> {
        let exe = self.exe().ok_or_else(|| OotrrError::new("The randomizer is not installed yet."))?;
        let full = tf_logic::paths::full_path(&exe).unwrap_or_else(|_| exe.clone());
        let mut cmd = Command::new(&exe);
        cmd.args(args).stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::piped());
        if let Some(dir) = full.parent() {
            cmd.current_dir(dir);
        }
        // (OOTRR's own update check and browser stay off: the launcher runs commands, never its web page)
        cmd.env("NO_COLOR", "1");
        #[cfg(windows)]
        {
            use std::os::windows::process::CommandExt;
            const CREATE_NO_WINDOW: u32 = 0x0800_0000;
            cmd.creation_flags(CREATE_NO_WINDOW);
        }
        // ((Triforce, 12-06) a process group of its own, so Stop ends what it started too: .NET's Kill(true) walks the tree)
        #[cfg(unix)]
        {
            use std::os::unix::process::CommandExt;
            cmd.process_group(0);
        }
        let mut p = cmd.spawn().map_err(|x| OotrrError::new(format!("The randomizer could not be started: {x}")))?;
        let (tx, rx) = mpsc::channel::<(bool, Option<String>)>();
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
                            if buf.last() == Some(&b'\n') {
                                buf.pop();
                            }
                            if buf.last() == Some(&b'\r') {
                                buf.pop();
                            }
                            let _ = tx.send((is_out, Some(String::from_utf8_lossy(&buf).into_owned())));
                        }
                    }
                }
                let _ = tx.send((is_out, None));
            }));
        }
        drop(tx);
        let (mut o, mut e) = (String::new(), String::new());
        let mut open = readers.len();
        let take = |is_out: bool, l: String, o: &mut String, e: &mut String| {
            if is_out {
                o.push_str(&l);
                o.push_str(NL);
                // (a line handler that panics is logged: it must not end the launcher)
                if let Some(f) = line {
                    if std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| f(&l))).is_err() {
                        self.ctx.log().write("randomizer: a line of its output was not taken: the handler failed");
                    }
                }
            } else {
                e.push_str(&l);
                e.push_str(NL);
            }
        };
        loop {
            if cancel.is_cancelled() {
                // (it is gone before the caller takes its folders away: a build still writing would keep files open in them;
                // its whole tree, as Kill(true))
                self.ctx.platform().kill_tree(&mut p);
                let _ = p.wait();
                return Err(Cancelled.into());
            }
            match rx.recv_timeout(Duration::from_millis(50)) {
                Ok((is_out, Some(l))) => take(is_out, l, &mut o, &mut e),
                Ok((_, None)) => open -= 1,
                Err(mpsc::RecvTimeoutError::Timeout) => {}
                Err(mpsc::RecvTimeoutError::Disconnected) => open = 0,
            }
            if open == 0 {
                break;
            }
        }
        // (the streams are closed: the program has ended or is ending)
        let status = loop {
            if let Some(s) = p.try_wait()? {
                break s;
            }
            if cancel.is_cancelled() {
                self.ctx.platform().kill_tree(&mut p);
                let _ = p.wait();
                return Err(Cancelled.into());
            }
            std::thread::sleep(Duration::from_millis(20));
        };
        for r in readers {
            let _ = r.join();
        }
        let run = OotrrRun { exit: exit_code(&status), out: o, err: e };
        if run.exit != 0 {
            return Err(OotrrError { message: Self::error_of(&run), exit: Some(run.exit) }.into());
        }
        Ok(run)
    }

    /// What a failed run says: its last line on the error stream that is not a warning, else on its output.
    pub fn error_of(run: &OotrrRun) -> String {
        fn last(text: &str, skip_warnings: bool) -> Option<String> {
            text.split('\n')
                .map(str::trim)
                .rfind(|l| !l.is_empty() && !(skip_warnings && l.get(..8).is_some_and(|p| p.eq_ignore_ascii_case("warning:"))))
                .map(str::to_string)
        }
        let mut why = last(&run.err, true).or_else(|| last(&run.out, false)).unwrap_or_else(|| format!("it ended with code {}", run.exit));
        if why.get(..6).is_some_and(|p| p.eq_ignore_ascii_case("error:")) {
            why = why[6..].trim().to_string();
        }
        format!("The randomizer stopped: {why}")
    }
}

/// InvalidDataException's message, when an unpack failed on the archive itself (a zip, gzip or tar that is not one), not on
/// the disk.
fn invalid_data(e: &anyhow::Error) -> Option<String> {
    for c in e.chain() {
        if let Some(z) = c.downcast_ref::<zip::result::ZipError>() {
            return match z {
                zip::result::ZipError::Io(io) => invalid_io(io),
                other => Some(other.to_string()),
            };
        }
        if let Some(io) = c.downcast_ref::<std::io::Error>() {
            return invalid_io(io);
        }
    }
    None
}

fn invalid_io(io: &std::io::Error) -> Option<String> {
    use std::io::ErrorKind::{InvalidData, InvalidInput, Other, UnexpectedEof};
    // (gzip and tar say a broken archive as these; a full disk or a refused file are other kinds, and stay what they are)
    matches!(io.kind(), InvalidData | InvalidInput | UnexpectedEof | Other).then(|| io.to_string())
}

fn sha256_of(file: &Path, cancel: &Cancel) -> anyhow::Result<String> {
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
    Ok(hex(&h.finalize()))
}

/// Lower-case hex (Convert.ToHexStringLower).
pub(crate) fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

/// A program's exit code as .NET's Process.ExitCode gives it: on Linux a program ended by a signal is 128 + the signal.
fn exit_code(status: &std::process::ExitStatus) -> i32 {
    #[cfg(unix)]
    {
        use std::os::unix::process::ExitStatusExt;
        if let Some(signal) = status.signal() {
            return 128 + signal;
        }
    }
    status.code().unwrap_or(-1)
}
