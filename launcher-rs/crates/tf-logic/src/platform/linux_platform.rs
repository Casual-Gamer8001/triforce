//! Ports `launcher/Logic/Platform/LinuxPlatform.cs`. Linux (the AppImage, the Steam Deck): the Tk builder's layout
//! (research/12 section 2) and the equivalents research/02 section 11 names for each Windows mechanism. Not run on the
//! owner's PC (Windows): every Linux path here is ported from the Python/shell it replaces and should be checked on a real
//! Linux machine or a Deck before release. It compiles on every system (a test builds it with a test root on Windows too);
//! the system calls are Unix only.

use std::any::Any;
use std::path::{Path, PathBuf};
use std::process::{Child, Command};
use std::sync::Arc;

use anyhow::{bail, Result};

use crate::paths;
use crate::platform::i_platform::{Platform, RunningProcess, Shortcut, ShortcutPlace};
use crate::platform::platform_base::{EnvOverrides, PlatformBase};
use crate::platform::settings::{IniSettingsStore, SettingsStore, TestRootSettingsStore};

/// Linux.
pub struct LinuxPlatform {
    base: PlatformBase,
    settings: Arc<dyn SettingsStore>,
}

impl LinuxPlatform {
    /// The platform with a test's own environment (None: the process's).
    pub fn new(env: Option<EnvOverrides>) -> Self {
        let base = PlatformBase::new(env);
        let mut p = Self { base, settings: Arc::new(TestRootSettingsStore::new(Path::new("."))) };
        p.settings = match p.base.test_root() {
            Some(t) => Arc::new(TestRootSettingsStore::new(t)),
            None => Arc::new(IniSettingsStore::new(&p.config_home().join("triforce").join("builder.ini"))),
        };
        p
    }

    fn home_dir(&self) -> PathBuf {
        if let Some(t) = self.test_root() {
            return t.to_path_buf();
        }
        // (Environment.GetFolderPath(UserProfile) is $HOME there too)
        PathBuf::from(self.env("HOME").unwrap_or_default())
    }

    // (XDG, honoured as the Tk builder does: config, data, cache; the game's own saves_dir takes XDG_DATA_HOME only when absolute)
    fn xdg(&self, name: &str, fallback: &str, test_sub: &str) -> PathBuf {
        if let Some(t) = self.test_root() {
            return t.join(test_sub);
        }
        match self.env(name) {
            Some(v) if !v.is_empty() && v.starts_with('/') => PathBuf::from(v),
            _ => self.home_dir().join(fallback),
        }
    }

    /// ${XDG_CONFIG_HOME:-~/.config} (test run: <root>/config).
    pub fn config_home(&self) -> PathBuf {
        self.xdg("XDG_CONFIG_HOME", ".config", "config")
    }
    /// ${XDG_DATA_HOME:-~/.local/share} (test run: <root>/data).
    pub fn data_home(&self) -> PathBuf {
        self.xdg("XDG_DATA_HOME", ".local/share", "data")
    }
    fn cache_home(&self) -> PathBuf {
        self.xdg("XDG_CACHE_HOME", ".cache", "cache")
    }
    fn state_home(&self) -> PathBuf {
        self.xdg("XDG_STATE_HOME", ".local/state", "state")
    }

    /// ((Triforce, 11-26) xdg-open from the system's folder when it is there: a bare name is looked up in the launcher's own
    /// folder and the current one first, where any program of that name would run.
    pub fn xdg_open() -> &'static str {
        if Path::new("/usr/bin/xdg-open").exists() {
            "/usr/bin/xdg-open"
        } else {
            "xdg-open"
        }
    }

    /// A desktop entry. Refuses CR, LF and NUL in any value (a line break would start another key: hookshot_builder.py
    /// add_to_menu).
    pub fn desktop_entry(name: &str, comment: &str, target: &str, arguments: &str, work_dir: &str, icon: &str, wm_class: Option<&str>) -> Result<String> {
        for v in [name, comment, target, arguments, work_dir, icon, wm_class.unwrap_or("")] {
            if v.contains(['\r', '\n', '\0']) {
                bail!("A path or name with a line break cannot go into a menu entry.");
            }
        }
        let exec = Self::desktop_exec(target) + &if arguments.is_empty() { String::new() } else { format!(" {arguments}") };
        Ok(format!(
            "[Desktop Entry]\nType=Application\nName={name}\nComment={comment}\nExec={exec}\nPath={work_dir}\nIcon={icon}\nCategories=Game;\nTerminal=false\n{}",
            wm_class.map(|w| format!("StartupWMClass={w}\n")).unwrap_or_default()
        ))
    }

    /// One Exec argument (hookshot_builder.py desktop_exec): a % is a field code, so it is doubled; inside the quotes the
    /// Desktop Entry spec wants " ` $ \ each preceded by a backslash, and every backslash written twice because the file's
    /// string escaping is applied first (so a literal backslash is four, and a dollar two backslashes and the dollar).
    pub fn desktop_exec(path: &str) -> String {
        let mut escaped = path.replace('\\', "\\\\\\\\");
        for c in ["\"", "`", "$"] {
            escaped = escaped.replace(c, &format!("\\\\{c}"));
        }
        format!("\"{}\"", escaped.replace('%', "%%"))
    }

    /// The mount points of this system (/proc/self/mounts, their \040-style escapes read).
    fn mount_points() -> Vec<String> {
        let Ok(text) = std::fs::read_to_string("/proc/self/mounts") else { return Vec::new() };
        text.lines()
            .filter_map(|l| l.split(' ').nth(1))
            .map(|m| {
                let mut out = String::new();
                let b = m.as_bytes();
                let mut i = 0;
                while i < b.len() {
                    if b[i] == b'\\' && i + 4 <= b.len() && b[i + 1..i + 4].iter().all(|c| (b'0'..=b'7').contains(c)) {
                        let v = (b[i + 1] - b'0') * 64 + (b[i + 2] - b'0') * 8 + (b[i + 3] - b'0');
                        out.push(v as char);
                        i += 4;
                    } else {
                        out.push(b[i] as char);
                        i += 1;
                    }
                }
                out
            })
            .collect()
    }
}

impl Platform for LinuxPlatform {
    fn base(&self) -> &PlatformBase {
        &self.base
    }
    fn as_any(&self) -> &dyn Any {
        self
    }
    fn is_windows(&self) -> bool {
        false
    }
    fn settings(&self) -> Arc<dyn SettingsStore> {
        self.settings.clone()
    }

    /// linux_update.data_root(): ${HOOKSHOT_BUILDER_HOME:-${XDG_DATA_HOME:-~/.local/share}}/triforce/builder: the
    /// self-update root (current, versions/<tag>), read by the game (host/hos_update.c) and the folder launcher.
    fn default_install_dir(&self) -> PathBuf {
        let b = if self.test_root().is_none() { self.env("HOOKSHOT_BUILDER_HOME").filter(|b| !b.is_empty()) } else { None };
        b.map(PathBuf::from).unwrap_or_else(|| self.data_home()).join("triforce").join("builder")
    }
    fn work_folder(&self) -> PathBuf {
        self.cache_home().join("triforce-build")
    }
    fn default_game_folder(&self) -> PathBuf {
        self.home_dir().join("Games").join("Triforce")
    }
    fn log_folder(&self, _home: &Path) -> PathBuf {
        self.state_home().join("triforce")
    }
    // (hookshot_builder.py ngx_sdk_dir: beside the builder's versions, kept across updates)
    fn ngx_sdk_folder(&self, _home: &Path) -> PathBuf {
        self.default_install_dir().join("ngx-sdk")
    }
    // (host/hos_main.c saves_dir: $XDG_DATA_HOME/triforce/user, outside the game folder so a rebuild keeps them)
    fn save_folder(&self, game: &Path, uid: &str) -> PathBuf {
        self.user_folder(game).join("save").join(uid)
    }
    /// ((Triforce) 11-19) $XDG_DATA_HOME/triforce/user. Until the game has started once on v0.5.3 or later, the saves are
    /// still where an older build kept them: $XDG_DATA_HOME/hookshot, or the game folder's user/. The first with a save folder.
    fn user_folder(&self, game: &Path) -> PathBuf {
        let now = self.data_home().join("triforce").join("user");
        for d in [now.clone(), self.data_home().join("hookshot"), game.join("user")] {
            if d.join("save").is_dir() {
                return d;
            }
        }
        now
    }
    fn emulator_data_roots(&self) -> (PathBuf, PathBuf) {
        (self.data_home(), self.config_home())
    }
    fn steam_roots(&self) -> Vec<PathBuf> {
        if let Some(t) = self.test_root() {
            return vec![t.join("Steam")];
        }
        // (research/12 section 6, guess-level: verify on a Deck. ~/.steam/steam is a link to the real folder)
        let h = self.home_dir();
        vec![h.join(".steam").join("steam"), h.join(".local").join("share").join("Steam"), h.join(".var/app/com.valvesoftware.Steam/.local/share/Steam")]
    }

    fn shortcut_path(&self, place: ShortcutPlace) -> PathBuf {
        match place {
            ShortcutPlace::Desktop => self.home_dir().join("Desktop").join("triforce-launcher.desktop"),
            ShortcutPlace::StartMenu => self.data_home().join("applications").join("triforce-launcher.desktop"),
        }
    }

    fn create_shortcut(&self, place: ShortcutPlace, s: &Shortcut) -> Result<()> {
        let file = self.shortcut_path(place);
        let dir = file.parent().map(Path::to_path_buf).unwrap_or_default();
        if place == ShortcutPlace::Desktop && !dir.is_dir() {
            return Ok(()); // (no desktop folder: none made)
        }
        std::fs::create_dir_all(&dir)?;
        let text = Self::desktop_entry(&s.name, &s.description, &s.target, &s.arguments, &s.working_directory, &s.icon, None)?;
        std::fs::write(&file, text)?;
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            let _ = std::fs::set_permissions(&file, std::fs::Permissions::from_mode(0o744));
        }
        Ok(())
    }

    fn remove_shortcuts(&self) {
        for p in [ShortcutPlace::Desktop, ShortcutPlace::StartMenu] {
            let f = self.shortcut_path(p);
            if f.is_file() {
                let _ = std::fs::remove_file(&f);
            }
        }
    }

    fn open_folder_now(&self, folder: &Path) -> Result<()> {
        Command::new(Self::xdg_open()).arg(folder).spawn()?;
        Ok(())
    }

    /// In a session of its own (setsid), so the program leads a process group of its own and Stop reaches the clang and lift
    /// workers too (research/12 4.6). The process id is the group's id.
    fn start_tree(&self, command: &mut Command) -> Result<Child> {
        let program = command.get_program().to_string_lossy().into_owned();
        #[cfg(unix)]
        {
            use std::os::unix::process::CommandExt;
            unsafe {
                command.pre_exec(|| {
                    libc::setsid();
                    Ok(())
                });
            }
        }
        command.spawn().map_err(|e| anyhow::anyhow!("{} did not start: {}", program, e))
    }

    /// kill(-pgid, SIGTERM), then SIGKILL after 5 s (the Tk builder's killpg; make_game reports an outside SIGTERM as "out of
    /// memory", but a Stop is told apart by the runner, which knows it asked).
    fn kill_tree(&self, child: &mut Child) {
        if let Ok(Some(_)) = child.try_wait() {
            return;
        }
        #[cfg(unix)]
        {
            let pid = child.id() as i32;
            unsafe {
                if libc::kill(-pid, libc::SIGTERM) != 0 {
                    libc::kill(pid, libc::SIGTERM);
                }
            }
            let until = std::time::Instant::now() + std::time::Duration::from_secs(5);
            while std::time::Instant::now() < until {
                if let Ok(Some(_)) = child.try_wait() {
                    return;
                }
                std::thread::sleep(std::time::Duration::from_millis(50));
            }
            unsafe {
                libc::kill(-pid, libc::SIGKILL);
            }
            let _ = child.kill();
        }
        #[cfg(not(unix))]
        {
            let _ = child.kill();
        }
    }

    /// /proc/<pid>/comm (the first 15 characters of the name) and /proc/<pid>/exe.
    fn find_processes(&self, names: &[&str]) -> Vec<RunningProcess> {
        let mut found = Vec::new();
        let Ok(dirs) = std::fs::read_dir("/proc") else { return found };
        for d in dirs.flatten() {
            let Ok(pid) = d.file_name().to_string_lossy().parse::<u32>() else { continue };
            let Ok(comm) = std::fs::read_to_string(d.path().join("comm")) else { continue };
            let comm = comm.trim().to_string();
            let exe = std::fs::read_link(d.path().join("exe")).ok();
            let exe_name = exe.as_ref().map(|e| paths::file_name(e));
            for n in names {
                let short: String = n.chars().take(15).collect();
                if paths::eq_ignore_case(&comm, &short) || exe_name.as_deref().is_some_and(|e| paths::eq_ignore_case(e, n)) {
                    found.push(RunningProcess { id: pid, name: n.to_string(), exe: exe.clone() });
                    break;
                }
            }
        }
        found
    }

    fn free_bytes(&self, folder: &Path) -> Option<i64> {
        let mut d = paths::full_path(folder).ok()?;
        loop {
            if d.is_dir() {
                #[cfg(unix)]
                {
                    use std::os::unix::ffi::OsStrExt;
                    let c = std::ffi::CString::new(d.as_os_str().as_bytes()).ok()?;
                    let mut s: libc::statvfs = unsafe { std::mem::zeroed() };
                    if unsafe { libc::statvfs(c.as_ptr(), &mut s) } != 0 {
                        return None;
                    }
                    let bytes = (s.f_bavail as u128) * (s.f_frsize as u128);
                    return Some(bytes.min(i64::MAX as u128) as i64);
                }
                #[cfg(not(unix))]
                {
                    return None;
                }
            }
            d = paths::parent(&d)?;
        }
    }

    /// The mount point that holds the folder (the longest one that is a prefix of it).
    fn disk(&self, folder: &Path) -> String {
        let Ok(full) = paths::full_path(folder) else { return folder.to_string_lossy().into_owned() };
        let full = format!("{}/", full.to_string_lossy());
        let mut best = "/".to_string();
        for m in Self::mount_points() {
            let root = format!("{}/", m.trim_end_matches('/'));
            if full.starts_with(&root) && root.len() > best.len() {
                best = m;
            }
        }
        best
    }

    fn is_disk_full(&self, e: &anyhow::Error) -> bool {
        e.chain().any(|c| {
            let Some(io) = c.downcast_ref::<std::io::Error>() else { return false };
            // (ENOSPC, EDQUOT, and the Windows codes .NET may map them to)
            if io.raw_os_error().is_some_and(|code| matches!(code, 28 | 122 | 112 | 39)) {
                return true;
            }
            let m = io.to_string();
            paths::contains_ignore_case(&m, "No space left") || paths::contains_ignore_case(&m, "quota")
        })
    }

    fn replace_file(&self, from: &Path, to: &Path) -> Result<()> {
        paths::move_over(from, to)?; // (rename(2): one step)
        Ok(())
    }

    /// st_nlink > 1 (lstat).
    fn has_other_name(&self, file: &Path) -> bool {
        #[cfg(unix)]
        {
            use std::os::unix::fs::MetadataExt;
            std::fs::symlink_metadata(file).map(|m| m.nlink() > 1).unwrap_or(false)
        }
        #[cfg(not(unix))]
        {
            let _ = file;
            false
        }
    }
}
