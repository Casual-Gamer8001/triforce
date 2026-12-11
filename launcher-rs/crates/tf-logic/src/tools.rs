//! Ports `launcher/Logic/Tools.cs`: the Triforce tools beside the installed launcher: nx2/make_game.py and its own Python
//! (Windows: <install>\tools from Triforce-Tools.zip; Linux: the AppImage's usr/share/hookshot, HOOKSHOT_TOOLS). Old Setup.cs
//! Tools and Shell.cs Merge step 2.

use std::fs::File;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::sync::Arc;

use anyhow::{anyhow, bail, Result};
use sha2::{Digest, Sha256};

use crate::build_info;
use crate::cancel::Cancel;
use crate::guard::download::{DownloadProgress, Downloader};
use crate::guard::space::NoRoom;
use crate::mods::mods;
use crate::paths;
use crate::release::Release;
use crate::triforce_context::TriforceContext;

/// Where make_game.py is and the Python that runs it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ToolSet {
    /// The tools' folder (make_game's working folder).
    pub root: PathBuf,
    /// The Python (a full path, or a bare name looked up on PATH).
    pub python: PathBuf,
}

impl ToolSet {
    /// <root>/nx2/make_game.py.
    pub fn make_game(&self) -> PathBuf {
        self.root.join("nx2").join("make_game.py")
    }
}

/// A step of a tools update: what it does now and how far it is.
#[derive(Debug, Clone, PartialEq)]
pub struct ToolsProgress {
    /// The step.
    pub step: ToolsStep,
    /// 0..1.
    pub fraction: f64,
    /// Bytes there (downloads).
    pub bytes: i64,
    /// Bytes in all (downloads; 0 unknown).
    pub total: i64,
    /// What it does, for the player.
    pub text: String,
}

/// The steps of a tools update.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ToolsStep {
    /// Downloading the tools (whole, or their code part).
    Download,
    /// Checking the base of the tools there.
    CheckBase,
    /// Downloading the base part.
    DownloadBase,
    /// Unpacking.
    Unpack,
    /// Done.
    Done,
}

/// base.list: the base's list, in the code part and the whole zip.
pub const BASE_LIST: &str = "base.list";
/// base.have: the id of the base the tools here were found to hold whole.
pub const BASE_HAVE: &str = "base.have";

/// A file of a tools base.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct BaseFile {
    /// Its path (with /).
    pub path: String,
    /// Its size.
    pub size: i64,
    /// Its SHA-256 (lower-case hex).
    pub sha: String,
}

/// A tools base (the compiler, Python, the libraries: the folders that do not change between releases).
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Base {
    /// The SHA-256 of the list's dir and file lines.
    pub id: String,
    /// Its folders.
    pub dirs: Vec<String>,
    /// Its files.
    pub files: Vec<BaseFile>,
}

/// The tools of a context.
pub struct Tools {
    ctx: TriforceContext,
}

fn plus(p: &Path, s: &str) -> PathBuf {
    let mut o = p.as_os_str().to_os_string();
    o.push(s);
    PathBuf::from(o)
}

fn read_line(file: &Path) -> Option<String> {
    if file.is_file() {
        paths::first_line(file)
    } else {
        None
    }
}

/// A zip opened to read.
fn open_zip(zip: &Path) -> Result<zip::ZipArchive<File>> {
    Ok(zip::ZipArchive::new(File::open(zip)?)?)
}

/// What an archive's entries unpack to: their sizes, and 4 KB for each on top (a file takes whole clusters).
fn unpacked_bytes(z: &mut zip::ZipArchive<File>) -> Result<i64> {
    let mut bytes: i64 = 0;
    for i in 0..z.len() {
        bytes += z.by_index_raw(i)?.size() as i64;
    }
    Ok(bytes + z.len() as i64 * 4096)
}

/// An entry's time as the file's last write (ExtractToFile): the DOS time read as local time.
pub(crate) fn entry_time(t: Option<zip::DateTime>) -> Option<std::time::SystemTime> {
    use chrono::TimeZone;
    let t = t?;
    let n = chrono::NaiveDate::from_ymd_opt(t.year() as i32, t.month() as u32, t.day() as u32)?.and_hms_opt(t.hour() as u32, t.minute() as u32, t.second() as u32)?;
    chrono::Local.from_local_datetime(&n).earliest().map(std::time::SystemTime::from)
}

fn remove_dir(p: &Path) -> std::io::Result<()> {
    if p.is_dir() {
        std::fs::remove_dir_all(p)
    } else {
        Ok(())
    }
}

fn sha256_hex(file: &Path) -> Result<String> {
    let mut f = File::open(file)?;
    let mut h = Sha256::new();
    let mut buf = vec![0u8; 1 << 16];
    loop {
        let n = f.read(&mut buf)?;
        if n == 0 {
            break;
        }
        h.update(&buf[..n]);
    }
    Ok(h.finalize().iter().map(|b| format!("{b:02x}")).collect())
}

impl Tools {
    /// The tools of a context.
    pub fn new(ctx: &TriforceContext) -> Self {
        Self { ctx: ctx.clone() }
    }

    /// <install>\tools (tools.part and tools.old beside it during a swap).
    pub fn folder(&self) -> PathBuf {
        self.ctx.tools_folder()
    }

    /// The release these tools came from (tools\version.txt, Linux usr/share/hookshot/VERSION), None when there are none.
    pub fn installed_version(&self) -> Option<String> {
        let folder = self.folder();
        let v = folder.join("version.txt");
        if v.is_file() && folder.join("nx2").join("make_game.py").is_file() {
            return read_line(&v);
        }
        if !self.ctx.is_windows() {
            if let Some(t) = self.linux_tools() {
                for name in ["VERSION", "version.txt"] {
                    if let Some(tag) = read_line(&t.root.join(name)).filter(|s| !s.is_empty()) {
                        return Some(tag);
                    }
                }
            }
        }
        None
    }

    /// The tools to run make_game with, None when there are none. Windows: <install>\tools with its python\python.exe; else,
    /// in a local build outside a test run, a development checkout above the exe (TRIFORCE_PYTHON or "python"). Linux:
    /// HOOKSHOT_TOOLS, with HOOKSHOT_PYTHON or the image's usr/python/bin/python3.
    pub fn find(&self) -> Option<ToolSet> {
        let bundled = self.folder();
        if bundled.join("nx2").join("make_game.py").is_file() {
            // ((Triforce, 11-26) Windows: the tools' own Python, by its full path even when it is missing (antivirus: GameIntake
            // says so, and the start fails plainly). A bare "python" was looked up in the launcher's folder and the current
            // folder first, where any python.exe would have run, or found the Store's alias, which ran nothing)
            let py = if self.ctx.is_windows() { bundled.join("python").join("python.exe") } else { bundled.join("python").join("bin").join("python3") };
            let python = if py.is_file() || self.ctx.is_windows() { py } else { PathBuf::from("python3") };
            return Some(ToolSet { root: bundled, python });
        }
        if !self.ctx.is_windows() {
            if let Some(lt) = self.linux_tools() {
                return Some(lt);
            }
        }
        // (a development copy: the launcher run from inside a checkout uses its sources and the PC's Python. Never in a test
        // run, which has its own tools or none; ((Triforce, 11-26) and only for a local build or TRIFORCE_DEV=1: a release
        // looked in every folder above its own, up to the drive's root, where another account could have put an
        // nx2\make_game.py)
        if self.ctx.test_root().is_some() || !(build_info::is_dev() || self.ctx.env("TRIFORCE_DEV").as_deref() == Some("1")) {
            return None;
        }
        let mut d = Some(self.ctx.self_dir());
        while let Some(dir) = d {
            if dir.join("nx2").join("make_game.py").is_file() {
                let python = self.ctx.env("TRIFORCE_PYTHON").unwrap_or_else(|| if self.ctx.is_windows() { "python".into() } else { "python3".into() });
                return Some(ToolSet { root: dir, python: PathBuf::from(python) });
            }
            d = dir.parent().map(Path::to_path_buf);
        }
        None
    }

    /// Linux: the AppImage's tools (AppRun exports HOOKSHOT_TOOLS; research/12 1.3). Its Python: HOOKSHOT_PYTHON when AppRun
    /// exports it (research/12 4.1 asks for that), else <root>/usr/python/bin/python3 beside usr/share/hookshot.
    pub fn linux_tools(&self) -> Option<ToolSet> {
        let mut tools = self.ctx.env("HOOKSHOT_TOOLS").unwrap_or_default();
        if tools.is_empty() {
            if let Some(appdir) = self.ctx.env("APPDIR").filter(|a| !a.is_empty()) {
                tools = Path::new(&appdir).join("usr").join("share").join("hookshot").to_string_lossy().into_owned();
            }
        }
        if tools.is_empty() || !Path::new(&tools).join("nx2").join("make_game.py").is_file() {
            return None;
        }
        let mut py = self.ctx.env("HOOKSHOT_PYTHON").unwrap_or_default();
        if py.is_empty() {
            let full = paths::full_path_or_same(Path::new(&tools)).to_string_lossy().trim_end_matches('/').to_string();
            let root = Path::new(&full).parent().and_then(Path::parent).and_then(Path::parent).map(Path::to_path_buf);
            let guess = root.map(|r| r.join("usr").join("python").join("bin").join("python3"));
            py = match guess {
                Some(g) if g.is_file() => g.to_string_lossy().into_owned(),
                _ => "python3".into(),
            };
        }
        Some(ToolSet { root: PathBuf::from(tools), python: PathBuf::from(py) })
    }

    /// What an unpacking that was cut off left behind: a tools.part of up to a gigabyte that is never used and stood in the way
    /// of the next try's room, and a tools.old whose removal failed (the tools that were there are the rollback point).
    pub fn sweep(&self) {
        let folder = self.folder();
        let part = plus(&folder, ".part");
        let old = plus(&folder, ".old");
        let _ = remove_dir(&part);
        if !folder.is_dir() && old.is_dir() {
            let _ = std::fs::rename(&old, &folder);
        }
        if folder.is_dir() && old.is_dir() {
            let _ = std::fs::remove_dir_all(&old);
        }
    }

    /// Unpacks Triforce-Tools.zip as the tools folder (the old one replaced only once the new one is complete).
    pub fn unpack(&self, zip: &Path, tag: &str, progress: Option<&dyn Fn(f64)>) -> Result<()> {
        let target = self.folder();
        self.ctx.require(&target)?;
        let part = plus(&target, ".part");
        remove_dir(&part)?;
        let made = (|| -> Result<()> {
            {
                let mut z = open_zip(zip)?;
                // (room for all of it, asked before the first file: the zip says what each one unpacks to, and 4 KB are counted
                // for each on top, since a file takes whole clusters. The tools there now stay until the new ones are complete)
                let bytes = unpacked_bytes(&mut z)?;
                if let Some(none) = self.ctx.space_problem("the Triforce tools", bytes, &part) {
                    return Err(NoRoom(none).into());
                }
                std::fs::create_dir_all(&part)?;
                extract_checked(&mut z, &part, progress)?;
            }
            std::fs::write(part.join("version.txt"), format!("{tag}\n"))?;
            // ((Triforce) a whole zip's base is the one its list names: the next update keeps it without reading it again)
            if let Some(listed) = read_base_list(&part.join(BASE_LIST)) {
                std::fs::write(part.join(BASE_HAVE), format!("{}\n", listed.id))?;
            }
            Ok(())
        })();
        if let Err(e) = made {
            // (half a tools folder, a gigabyte of it, is of no use and stood in the way of the next try's room)
            let _ = remove_dir(&part);
            return Err(e);
        }
        swap_in(&part, &target, None)?;
        if let Some(p) = progress {
            p(1.0);
        }
        Ok(())
    }

    fn extract(&self, zip: &Path, folder: &Path, progress: Option<&dyn Fn(f64)>) -> Result<()> {
        let mut z = open_zip(zip)?;
        let bytes = unpacked_bytes(&mut z)?;
        if let Some(none) = self.ctx.space_problem("the Triforce tools", bytes, folder) {
            return Err(NoRoom(none).into());
        }
        extract_checked(&mut z, folder, progress)
    }

    /// The tools folder made again from a code zip and either a base zip (base_zip) or the base folders of the tools there now
    /// (base_zip None: has_base said they are b's). The old folder is replaced only once the new one is complete; what fails on
    /// the way puts the base folders back where they were.
    pub fn unpack_parts(&self, code_zip: &Path, base_zip: Option<&Path>, b: &Base, tag: &str, progress: Option<&dyn Fn(f64)>) -> Result<()> {
        let target = self.folder();
        self.ctx.require(&target)?;
        let part = plus(&target, ".part");
        remove_dir(&part)?;
        let moved: std::cell::RefCell<Vec<String>> = std::cell::RefCell::new(Vec::new());
        let put_back = || {
            for d in moved.borrow().iter() {
                if target.is_dir() && !target.join(d).is_dir() {
                    let _ = std::fs::rename(part.join(d), target.join(d));
                }
            }
        };
        let say = |f: f64| {
            if let Some(p) = progress {
                p(f);
            }
        };
        let made = (|| -> Result<()> {
            std::fs::create_dir_all(&part)?;
            let whole = base_zip.is_none();
            self.extract(code_zip, &part, Some(&|f: f64| say(if whole { f * 0.9 } else { f * 0.1 })))?;
            if let Some(bz) = base_zip {
                self.extract(bz, &part, Some(&|f: f64| say(0.1 + f * 0.8)))?;
            } else {
                for d in &b.dirs {
                    let into = part.join(d);
                    remove_dir(&into)?; // (a code zip has none of them; never mixed)
                    std::fs::rename(target.join(d), &into)?;
                    moved.borrow_mut().push(d.clone());
                }
            }
            for f in &b.files {
                // (the base whole in the new folder, whichever way it came. ((Triforce, 11-22, the v0.7.0 update stop "The tools'
                // base lacks python/Lib/.../__pycache__/...pyc") the bytecode caches as has_base takes them: rewritten by Python
                // as it runs, so kept bases have them at other sizes or not at all)
                if regenerated(&f.path) {
                    continue;
                }
                let len = std::fs::metadata(part.join(&f.path)).ok().filter(|m| m.is_file()).map(|m| m.len() as i64);
                if len != Some(f.size) {
                    bail!("The tools' base lacks {} (or it has another size): they were not changed.", f.path);
                }
            }
            std::fs::write(part.join("version.txt"), format!("{tag}\n"))?;
            std::fs::write(part.join(BASE_HAVE), format!("{}\n", b.id))?;
            Ok(())
        })();
        if let Err(e) = made {
            put_back();
            let _ = remove_dir(&part);
            return Err(e);
        }
        swap_in(&part, &target, Some(&put_back))?;
        say(1.0);
        Ok(())
    }
}

/// tools.part into tools' place: tools to tools.old, tools.part to tools; a failure puts the old folder back (a virus scanner
/// holding the new one left no tools folder at all, and the next start found no tools).
fn swap_in(part: &Path, target: &Path, put_back: Option<&dyn Fn()>) -> Result<()> {
    let old = plus(target, ".old");
    remove_dir(&old)?;
    if target.is_dir() {
        std::fs::rename(target, &old)?;
    }
    if let Err(e) = std::fs::rename(part, target) {
        if !target.is_dir() && old.is_dir() {
            let _ = std::fs::rename(&old, target);
        }
        if let Some(p) = put_back {
            p();
        }
        return Err(e.into());
    }
    let _ = remove_dir(&old);
    Ok(())
}

/// A tools zip's files into folder. The prefix tools/ is stripped when every entry has it (\ read as /). Every name is checked
/// before the first file is written, as a mod archive's are (mods::unsafe_): a device name, a colon, a name that ends in a dot
/// or a space, a path out of the folder. Such a zip is refused whole.
pub fn extract_checked(z: &mut zip::ZipArchive<File>, folder: &Path, progress: Option<&dyn Fn(f64)>) -> Result<()> {
    let mut names = Vec::with_capacity(z.len());
    for i in 0..z.len() {
        names.push(z.by_index_raw(i)?.name().replace('\\', "/"));
    }
    let prefix = if names.iter().all(|n| paths::starts_with_ignore_case(n, "tools/")) { "tools/".len() } else { 0 };
    for n in &names {
        let name: String = n.chars().skip(prefix).collect();
        if !name.is_empty() {
            if let Some(why) = mods::unsafe_(&name, true) {
                let shown = if name.chars().count() > 120 { format!("{}...", name.chars().take(117).collect::<String>()) } else { name.clone() };
                bail!("The tools' zip holds {} (\"{}\"): it was not unpacked.", why, shown);
            }
        }
    }
    let full = format!("{}{}", paths::full_path(folder)?.to_string_lossy(), std::path::MAIN_SEPARATOR);
    let count = names.len();
    for (i, n) in names.iter().enumerate() {
        let name: String = n.chars().skip(prefix).collect();
        if name.is_empty() {
            continue;
        }
        let dest = paths::full_path(&folder.join(&name))?;
        if !paths::path_starts_with(&dest.to_string_lossy(), &full) {
            continue; // (no paths out of the folder)
        }
        if name.ends_with('/') {
            std::fs::create_dir_all(&dest)?;
            continue;
        }
        if let Some(dir) = dest.parent() {
            std::fs::create_dir_all(dir)?;
        }
        let mut e = z.by_index(i)?;
        let time = entry_time(e.last_modified());
        let mut out = File::create(&dest)?;
        std::io::copy(&mut e, &mut out)?;
        if let Some(t) = time {
            let _ = out.set_modified(t);
        }
        if i & 15 == 0 {
            if let Some(p) = progress {
                p(i as f64 / count as f64);
            }
        }
    }
    Ok(())
}

/// A base list's text: "triforce-tools-base\t1", "id\t<sha256>", then "dir\t<name>" and "file\t<size>\t<sha256>\t<path>"
/// lines (paths with /). None when it is not one; an unknown line makes it none.
pub fn parse_base_list(text: &str) -> Option<Base> {
    let text = text.replace('\r', "");
    let lines: Vec<&str> = text.split('\n').collect();
    if lines.len() < 2 || lines[0].trim() != "triforce-tools-base\t1" {
        return None;
    }
    let mut b = Base::default();
    for line in &lines[1..] {
        let f: Vec<&str> = line.split('\t').collect();
        if f.len() == 2 && f[0] == "id" {
            b.id = f[1].trim().to_lowercase();
        } else if f.len() == 2 && f[0] == "dir" && !f[1].is_empty() && mods::unsafe_(f[1], true).is_none() && !f[1].contains('/') {
            b.dirs.push(f[1].to_string());
        } else if f.len() == 4 && f[0] == "file" && f[2].chars().count() == 64 && mods::unsafe_(f[3], true).is_none() {
            match f[1].trim().parse::<i64>() {
                Ok(size) => b.files.push(BaseFile { path: f[3].to_string(), size, sha: f[2].to_lowercase() }),
                Err(_) => return None,
            }
        } else if !line.is_empty() {
            return None; // (a line it does not know: another format, not guessed at)
        }
    }
    (b.id.chars().count() == 64 && !b.dirs.is_empty() && !b.files.is_empty()).then_some(b)
}

/// The base list in a file, None when there is none or it is not one.
pub fn read_base_list(path: &Path) -> Option<Base> {
    if !path.is_file() {
        return None;
    }
    parse_base_list(&paths::read_text(path).ok()?)
}

/// The base list in a code (or whole) zip, None when it has none.
pub fn base_list_in(zip: &Path) -> Result<Option<Base>> {
    let mut z = open_zip(zip)?;
    let mut at = None;
    for i in 0..z.len() {
        let n = z.by_index_raw(i)?.name().replace('\\', "/");
        if n == format!("tools/{BASE_LIST}") || n == BASE_LIST {
            at = Some(i);
            break;
        }
    }
    let Some(i) = at else { return Ok(None) };
    let mut bytes = Vec::new();
    z.by_index(i)?.read_to_end(&mut bytes)?;
    let text = String::from_utf8_lossy(&bytes);
    Ok(parse_base_list(text.strip_prefix('\u{feff}').unwrap_or(&text)))
}

/// ((Triforce, 11-21, ticket "Every tools update re-downloads the whole base, even when it didn't change") A file of the base
/// that the tools rewrite as they run: the bundled Python's bytecode caches (__pycache__\*.pyc), which Python writes again
/// whenever its sources are newer or the cache's interpreter differs. Not compared: one that is stale or missing is made again
/// by Python itself.
pub fn regenerated(path: &str) -> bool {
    let p = path.replace('\\', "/");
    paths::ends_with_ignore_case(&p, ".pyc") || paths::contains_ignore_case(&p, "/__pycache__/")
}

/// Whether the tools in folder hold base b whole (progress: 0..1 while it reads the files). Remembers a match in base.have.
pub fn has_base(b: &Base, folder: &Path, progress: Option<&dyn Fn(f64)>) -> Result<bool> {
    for d in &b.dirs {
        if !folder.join(d).is_dir() {
            return Ok(false);
        }
    }
    for f in &b.files {
        // (every file there, at its size: quick, and enough once base.have says the rest was read)
        if regenerated(&f.path) {
            continue;
        }
        match std::fs::metadata(folder.join(&f.path)) {
            Ok(m) if m.is_file() && m.len() as i64 == f.size => {}
            _ => return Ok(false),
        }
    }
    let have = folder.join(BASE_HAVE);
    let had = if have.is_file() { paths::read_text(&have).ok().map(|s| s.trim().to_string()) } else { None };
    if had.as_deref() == Some(b.id.as_str()) {
        return Ok(true);
    }
    let total = b.files.iter().map(|f| f.size).sum::<i64>().max(1);
    let mut done: i64 = 0;
    for f in &b.files {
        if regenerated(&f.path) {
            done += f.size;
            continue;
        }
        let got = sha256_hex(&folder.join(&f.path))?;
        if got != f.sha {
            return Ok(false);
        }
        done += f.size;
        if let Some(p) = progress {
            p(done as f64 / total as f64);
        }
    }
    let _ = std::fs::write(&have, format!("{}\n", b.id));
    Ok(true)
}

/// A listener of a tools update's steps.
pub type ToolsProgressHandler = Arc<dyn Fn(&ToolsProgress) + Send + Sync>;

/// Merge's step 2 (old Shell.cs Merge and ToolsInParts): the release's tools into <install>\tools, downloaded through
/// Downloader into <install>\downloads\Triforce-Tools-<tag>.zip with the sizes the release lists. Windows only: on Linux the
/// tools come with the AppImage.
pub struct ToolsInstaller {
    ctx: TriforceContext,
    tools: Tools,
    downloader: Downloader,
    progress: Vec<ToolsProgressHandler>,
}

/// What the tools take unpacked, until their zip is here to say it exactly: v0.4.0's Triforce-Tools.zip is 284 MB and unpacks
/// to 1.1 GB in 13,230 files, 3.9 times its size.
pub const UNPACKED_TIMES: i64 = 5;

/// A tag as a file name takes it: letters, digits, '.' and '-'.
pub fn safe_tag(tag: &str) -> String {
    tag.chars().filter(|c| c.is_alphanumeric() || *c == '.' || *c == '-').collect()
}

fn length(file: &Path) -> i64 {
    std::fs::metadata(file).ok().filter(|m| m.is_file()).map(|m| m.len() as i64).unwrap_or(0)
}

/// The downloads of this and other releases: parts nothing will go on from.
fn leavings(cache: &Path) {
    let Ok(list) = std::fs::read_dir(cache) else { return };
    for e in list.flatten() {
        if e.file_name().to_string_lossy().starts_with("Triforce-Tools-") && e.path().is_file() {
            let _ = std::fs::remove_file(e.path());
        }
    }
}

impl ToolsInstaller {
    /// An installer of a context (downloader None: a new one).
    pub fn new(ctx: &TriforceContext, downloader: Option<Downloader>) -> Self {
        Self { ctx: ctx.clone(), tools: Tools::new(ctx), downloader: downloader.unwrap_or_else(|| Downloader::new(ctx)), progress: Vec::new() }
    }

    /// Progress += handler.
    pub fn on_progress(&mut self, h: ToolsProgressHandler) {
        self.progress.push(h);
    }

    fn say(&self, step: ToolsStep, fraction: f64, bytes: i64, total: i64, text: &str) {
        let p = ToolsProgress { step, fraction, bytes, total, text: text.to_string() };
        for h in &self.progress {
            h(&p);
        }
    }

    /// Are the release's tools another than the ones here?
    pub fn needed(&self, r: &Release) -> bool {
        self.tools.installed_version().as_deref() != Some(r.tag.as_str())
    }

    /// The tools of release r, when the ones here are not its own. Parts when the tools are here and the release has its code
    /// and base apart (the code alone, the base only when the one here is not the release's); otherwise, or when the code part
    /// carries no base list, the whole zip. A zip that is there whole (by its size) is not fetched again.
    pub fn update(&self, http: &ureq::Agent, r: &Release, cancel: &Cancel) -> Result<()> {
        if !self.needed(r) {
            return Ok(());
        }
        let Some(tools_url) = r.tools_url.as_deref() else { bail!("The release {} has no {}.", r.tag, build_info::TOOLS_ASSET) };
        let have = self.tools.installed_version();
        let cache = self.ctx.downloads_folder();
        self.ctx.require(&cache)?;
        std::fs::create_dir_all(&cache)?;
        let zip = cache.join(format!("Triforce-Tools-{}.zip", safe_tag(&r.tag)));
        cancel.check()?;
        self.tools.sweep();
        let parts = match (&have, &r.tools_code_url, &r.tools_base_url) {
            (Some(h), Some(_), Some(_)) => self.in_parts(http, r, h, &cache, cancel)?,
            _ => false,
        };
        if !parts {
            let whole = r.tools_size > 0 && length(&zip) == r.tools_size;
            let unpacked = r.tools_size * UNPACKED_TIMES;
            if r.tools_size > 0 {
                let what = format!("the Triforce tools (a download of {} MB that unpacks to about {} MB)", r.tools_size >> 20, unpacked >> 20);
                let need = (if whole { 0 } else { (r.tools_size - length(&plus(&zip, ".part"))).max(0) }) + unpacked;
                if let Some(none) = self.ctx.space_problem(&what, need, &cache) {
                    return Err(NoRoom(none).into());
                }
            }
            let text = if have.is_none() { "Downloading Triforce's tools".to_string() } else { format!("Downloading the tools of {}", r.tag) };
            self.say(ToolsStep::Download, 0.0, 0, r.tools_size, &text);
            if !whole {
                let p = |p: DownloadProgress| self.say(ToolsStep::Download, p.fraction, p.bytes, p.total, &text);
                self.downloader.to_file(http, tools_url, &zip, r.tools_size, Some(&p), cancel, 0)?;
            } else {
                self.ctx.log().write(&format!("tools {}: the zip is here already, whole ({} bytes)", r.tag, r.tools_size));
            }
            self.say(ToolsStep::Unpack, 0.0, 0, 0, "Unpacking the tools");
            if let Err(e) = self.tools.unpack(&zip, &r.tag, Some(&|f| self.say(ToolsStep::Unpack, f, 0, 0, "Unpacking the tools"))) {
                // (a zip that does not unpack is fetched again at the next try, not tried again; one there was no room for is kept)
                if e.downcast_ref::<NoRoom>().is_none() && !self.ctx.platform().is_disk_full(&e) {
                    let _ = std::fs::remove_file(&zip);
                }
                return Err(e);
            }
            leavings(&cache);
            self.ctx.log().write(&format!("tools {} unpacked into {}", r.tag, self.tools.folder().display()));
        }
        self.say(ToolsStep::Done, 1.0, 0, 0, "The tools are ready");
        Ok(())
    }

    fn in_parts(&self, http: &ureq::Agent, r: &Release, _have: &str, cache: &Path, cancel: &Cancel) -> Result<bool> {
        let tag = safe_tag(&r.tag);
        let code = cache.join(format!("Triforce-Tools-code-{tag}.zip"));
        let base_zip = cache.join(format!("Triforce-Tools-base-{tag}.zip"));
        let text = format!("Downloading the new code of {}; the compiler and Python you have are kept", r.tag);
        self.say(ToolsStep::Download, 0.0, 0, r.tools_code_size, &text);
        if !(r.tools_code_size > 0 && length(&code) == r.tools_code_size) {
            let url = r.tools_code_url.as_deref().ok_or_else(|| anyhow!("no code part"))?;
            let p = |p: DownloadProgress| self.say(ToolsStep::Download, p.fraction, p.bytes, p.total, &text);
            self.downloader.to_file(http, url, &code, r.tools_code_size, Some(&p), cancel, 0)?;
        }
        cancel.check()?;
        let Some(b) = base_list_in(&code).ok().flatten() else {
            self.ctx.log().write(&format!("tools {}: the code part names no base: the whole zip instead", r.tag));
            let _ = std::fs::remove_file(&code);
            return Ok(false);
        };
        self.say(ToolsStep::CheckBase, 0.0, 0, 0, "Checking the tools you have");
        cancel.check()?;
        let keep = has_base(&b, &self.tools.folder(), Some(&|f| self.say(ToolsStep::CheckBase, f, 0, 0, "Checking the tools you have"))).unwrap_or(false);
        self.ctx.log().write(&format!(
            "tools {}: the base ({} files) {}",
            r.tag,
            b.files.len(),
            if keep { "is the one here: kept" } else { "is not the one here: fetched" }
        ));
        if !keep {
            let unpacked = r.tools_base_size * UNPACKED_TIMES;
            if r.tools_base_size > 0 {
                let what = format!("the Triforce tools (a download of {} MB that unpacks to about {} MB)", r.tools_base_size >> 20, unpacked >> 20);
                let need = (r.tools_base_size - length(&plus(&base_zip, ".part"))).max(0) + unpacked;
                if let Some(none) = self.ctx.space_problem(&what, need, cache) {
                    return Err(NoRoom(none).into());
                }
            }
            let bt = format!("Downloading the compiler and Python ({} MB)", r.tools_base_size >> 20);
            self.say(ToolsStep::DownloadBase, 0.0, 0, r.tools_base_size, &bt);
            if !(r.tools_base_size > 0 && length(&base_zip) == r.tools_base_size) {
                let url = r.tools_base_url.as_deref().ok_or_else(|| anyhow!("no base part"))?;
                let p = |p: DownloadProgress| self.say(ToolsStep::DownloadBase, p.fraction, p.bytes, p.total, &bt);
                self.downloader.to_file(http, url, &base_zip, r.tools_base_size, Some(&p), cancel, 0)?;
            }
        }
        self.say(ToolsStep::Unpack, 0.0, 0, 0, "Unpacking the tools");
        let unpacked = self.tools.unpack_parts(&code, if keep { None } else { Some(&base_zip) }, &b, &r.tag, Some(&|f| self.say(ToolsStep::Unpack, f, 0, 0, "Unpacking the tools")));
        if let Err(e) = unpacked {
            // (parts that do not unpack are fetched again at the next try, not tried again)
            if e.downcast_ref::<NoRoom>().is_none() && !self.ctx.platform().is_disk_full(&e) {
                let _ = std::fs::remove_file(&code);
                let _ = std::fs::remove_file(&base_zip);
            }
            return Err(e);
        }
        leavings(cache);
        self.ctx.log().write(&format!(
            "tools {} unpacked into {} from its parts ({})",
            r.tag,
            self.tools.folder().display(),
            if keep { "the base kept" } else { "the base fetched" }
        ));
        Ok(true)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn list(lines: &[&str]) -> String {
        lines.join("\n")
    }

    #[test]
    fn base_lists() {
        let id = "a".repeat(64);
        let sha = "B".repeat(64);
        let good = list(&["triforce-tools-base\t1", &format!("id\t{id}"), "dir\tpython", &format!("file\t12\t{sha}\tpython/python.exe"), ""]);
        let b = parse_base_list(&good).unwrap();
        assert_eq!(b.id, id);
        assert_eq!(b.dirs, vec!["python"]);
        assert_eq!(b.files, vec![BaseFile { path: "python/python.exe".into(), size: 12, sha: "b".repeat(64) }]);
        assert!(parse_base_list(&good.replace("triforce-tools-base\t1", "other\t1")).is_none());
        assert!(parse_base_list(&format!("{good}\nwhat\tis this")).is_none());
        assert!(parse_base_list(&good.replace("dir\tpython", "dir\ta/b")).is_none());
        assert!(regenerated("python\\Lib\\__pycache__\\x.cpython-312.pyc"));
        assert!(regenerated("a/b.PYC"));
        assert!(!regenerated("a/b.py"));
        assert_eq!(safe_tag("v0.9.2 (test)/x"), "v0.9.2testx");
    }
}
