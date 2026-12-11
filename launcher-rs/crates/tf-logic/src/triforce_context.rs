//! Ports `launcher/Logic/TriforceContext.cs`: one launcher run's view of the PC: the platform, the settings, the log and where
//! Triforce is installed. Every service in tf-logic takes one; nothing keeps state in statics (a test makes as many contexts,
//! with as many test folders, as it likes, side by side). Cheap to clone: the clones share everything.

use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, RwLock};

use anyhow::{bail, Result};

use crate::build_info;
use crate::guard::space;
use crate::log::{Log, LogState};
use crate::paths;
use crate::platform::i_platform::Platform;
use crate::platform::platform_base::{self, EnvOverrides};
use crate::platform::settings::Settings;

/// Free bytes of the disk a folder is on.
pub type FreeBytesFn = Arc<dyn Fn(&Path) -> Option<i64> + Send + Sync>;

struct Inner {
    platform: Arc<dyn Platform>,
    settings: Settings,
    no_writes: Arc<AtomicBool>,
    self_path: PathBuf,
    free_bytes: RwLock<FreeBytesFn>,
    log: LogState,
}

/// One launcher run's view of the PC.
#[derive(Clone)]
pub struct TriforceContext(Arc<Inner>);

impl TriforceContext {
    /// A context on a platform; `self_path` is the running launcher's executable (None: this process's own).
    pub fn new(platform: Arc<dyn Platform>, self_path: Option<&Path>) -> Self {
        let own = std::env::current_exe().unwrap_or_else(|_| PathBuf::from(build_info::SETUP_ASSET));
        let self_path = paths::full_path_or_same(self_path.unwrap_or(&own));
        let no_writes = Arc::new(AtomicBool::new(false));
        let nw = no_writes.clone();
        let settings = Settings::new(platform.settings(), Arc::new(move || nw.load(Ordering::SeqCst)));
        let p = platform.clone();
        let free_bytes: FreeBytesFn = Arc::new(move |f: &Path| p.free_bytes(f));
        Self(Arc::new(Inner { platform, settings, no_writes, self_path, free_bytes: RwLock::new(free_bytes), log: LogState::default() }))
    }

    /// The context of this process: its platform, with the environment (or a test's own values over it).
    pub fn create(env: Option<EnvOverrides>, self_path: Option<&Path>) -> Self {
        Self::new(platform_base::create(env), self_path)
    }

    /// The platform.
    pub fn platform(&self) -> &Arc<dyn Platform> {
        &self.0.platform
    }
    /// The settings.
    pub fn settings(&self) -> &Settings {
        &self.0.settings
    }
    /// setup.log.
    pub fn log(&self) -> Log<'_> {
        Log::new(self)
    }
    pub(crate) fn log_state(&self) -> &LogState {
        &self.0.log
    }
    /// (old --snapshot) nothing is written to the settings or the log.
    pub fn no_writes(&self) -> bool {
        self.0.no_writes.load(Ordering::SeqCst)
    }
    /// Sets NoWrites.
    pub fn set_no_writes(&self, value: bool) {
        self.0.no_writes.store(value, Ordering::SeqCst);
    }
    /// The running launcher's executable; a test may name another.
    pub fn self_path(&self) -> &Path {
        &self.0.self_path
    }
    /// The folder of self_path.
    pub fn self_dir(&self) -> PathBuf {
        paths::parent(&self.0.self_path).unwrap_or_default()
    }
    /// Free bytes of the disk a folder is on (the platform's answer; a test puts its own here).
    pub fn free_bytes(&self, folder: &Path) -> Option<i64> {
        let f = self.0.free_bytes.read().map(|f| f.clone());
        match f {
            Ok(f) => f(folder),
            Err(_) => self.0.platform.free_bytes(folder),
        }
    }
    /// Puts a test's own free_bytes in place.
    pub fn set_free_bytes(&self, f: FreeBytesFn) {
        if let Ok(mut w) = self.0.free_bytes.write() {
            *w = f;
        }
    }

    /// TRIFORCE_TEST_ROOT, as a full path, or None.
    pub fn test_root(&self) -> Option<&Path> {
        self.0.platform.test_root()
    }
    /// An environment variable as this context sees it.
    pub fn env(&self, name: &str) -> Option<String> {
        self.0.platform.env(name)
    }
    /// Is this Windows?
    pub fn is_windows(&self) -> bool {
        self.0.platform.is_windows()
    }

    /// The install folder from the Apps-list entry, when Triforce is installed (only when its TriforceSetup.exe is there: old
    /// Setup.cs InstalledDir). Linux: none (the AppImage is wherever the player keeps it).
    pub fn installed_dir(&self) -> Option<PathBuf> {
        let d = self.0.platform.settings().get_uninstall("InstallLocation")?;
        let d = PathBuf::from(d);
        d.join(build_info::SETUP_ASSET).is_file().then_some(d)
    }

    /// The folder this launcher works in: tools\, downloads\, save-backups\, setup.log, TriforceSetup.old.exe. The install
    /// folder, else the folder it runs from (Windows); the self-update root ~/.local/share/triforce/builder (Linux).
    pub fn home(&self) -> PathBuf {
        self.installed_dir().unwrap_or_else(|| if self.is_windows() { self.self_dir() } else { self.0.platform.default_install_dir() })
    }

    /// Is this run the installed launcher (its folder is the install folder)?
    pub fn running_installed(&self) -> bool {
        self.installed_dir().is_some_and(|d| Self::same_path(&d, &self.self_dir()))
    }

    /// The same folder or file, however it was typed.
    pub fn same_path(a: &Path, b: &Path) -> bool {
        paths::same_path(a, b)
    }

    /// Is path the folder or inside it?
    pub fn inside(folder: &Path, path: &Path) -> bool {
        paths::inside(folder, path)
    }

    /// May this run write there? Always, except in a test run (TRIFORCE_TEST_ROOT), which installs, builds, copies saves and
    /// starts games only inside its own folder, whatever folder is typed or picked: so a look at the launcher cannot change the
    /// PC's real install, real game or real saves (old Setup.cs Install.Allowed).
    pub fn allowed(&self, path: &Path) -> bool {
        match self.test_root() {
            None => true,
            Some(t) => Self::inside(t, path),
        }
    }

    /// Playing and the game's own settings file: as allowed, and in a test run also inside the one game folder
    /// TRIFORCE_TEST_GAME names (the owner's try-it run: Play, the benchmark and the game's options file on his real game,
    /// while saves, mods, the install and everything else stay inside the test folder).
    pub fn allowed_for_game(&self, path: &Path) -> bool {
        if self.allowed(path) {
            return true;
        }
        match self.env("TRIFORCE_TEST_GAME") {
            Some(g) if !g.is_empty() => paths::full_path(Path::new(&g)).is_ok_and(|g| Self::inside(&g, path)),
            _ => false,
        }
    }

    /// The sentence a test run refuses with.
    pub fn test_only(&self) -> String {
        format!(
            "This is a test run of Triforce: it only writes inside its own folder, {}.",
            self.test_root().map(|t| t.display().to_string()).unwrap_or_default()
        )
    }

    /// Err(test_only) when a path is not allowed.
    pub fn require(&self, path: &Path) -> Result<()> {
        if !self.allowed(path) {
            bail!("{}", self.test_only());
        }
        Ok(())
    }

    // ---- folders the launcher keeps (old research/02 1.1) ----
    /// <home>\tools.
    pub fn tools_folder(&self) -> PathBuf {
        self.home().join("tools")
    }
    /// <home>\downloads.
    pub fn downloads_folder(&self) -> PathBuf {
        self.home().join("downloads")
    }
    /// <home>\save-backups.
    pub fn save_backups_folder(&self) -> PathBuf {
        self.home().join("save-backups")
    }
    /// Where NVIDIA's DLSS SDK is fetched to.
    pub fn ngx_sdk_folder(&self) -> PathBuf {
        self.0.platform.ngx_sdk_folder(&self.home())
    }
    /// make_game.py's work folder.
    pub fn work_folder(&self) -> PathBuf {
        self.0.platform.work_folder()
    }
    /// Where a game is built when the player changes nothing.
    pub fn default_game_folder(&self) -> PathBuf {
        self.0.platform.default_game_folder()
    }
    /// The launcher's exe in the install folder: what HOOKSHOT_BUILDER_EXE names, so every game folder's builder= line points
    /// back here (old Setup.cs Runner.Info). Linux: AppRun sets HOOKSHOT_BUILDER_EXE itself ($APPIMAGE or AppRun).
    pub fn builder_exe(&self) -> PathBuf {
        if self.is_windows() {
            match self.installed_dir() {
                Some(d) => d.join(build_info::SETUP_ASSET),
                None => self.0.self_path.clone(),
            }
        } else {
            self.env("HOOKSHOT_BUILDER_EXE").or_else(|| self.env("APPIMAGE")).map(PathBuf::from).unwrap_or_else(|| self.0.self_path.clone())
        }
    }

    /// The space a disk lacks for something, in the old words; None when there is room (or it is not known).
    pub fn space_problem(&self, what: &str, need: i64, folder: &Path) -> Option<String> {
        space::problem(what, need, self.free_bytes(folder), &self.0.platform.disk(folder))
    }
}
