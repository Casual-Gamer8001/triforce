//! Ports `launcher/Logic/Platform/IPlatform.cs`: what differs between Windows and Linux, behind one face (DESIGN.md 8: "the
//! Windows-only parts behind an IPlatform"; research/02 section 11 lists each Windows mechanism and its Linux equivalent).
//! Everything else in tf-logic is plain Rust and the same on both.
//!
//! TRIFORCE_TEST_ROOT=<folder> keeps a whole install inside one folder on both systems: the settings are <root>\registry.txt,
//! the shortcuts, the build's work folder, the default game folder, the emulators' saves and Steam are folders inside it, and
//! nothing outside it is written (TriforceContext::allowed). A test run never reads or writes the real registry, the real
//! shortcuts, the real Steam or the real game.

use std::any::Any;
use std::path::{Path, PathBuf};
use std::process::{Child, Command};
use std::sync::Arc;

use crate::platform::platform_base::PlatformBase;
use crate::platform::settings::SettingsStore;

/// Where a shortcut to the launcher goes.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ShortcutPlace {
    /// Windows: the desktop's Triforce.lnk. Linux: ~/Desktop/triforce-launcher.desktop when there is a desktop folder.
    Desktop,
    /// Windows: Start menu\Programs\Triforce\Triforce.lnk. Linux: ~/.local/share/applications/triforce-launcher.desktop.
    StartMenu,
}

/// A shortcut's contents.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Shortcut {
    /// The program it starts.
    pub target: String,
    /// Its arguments ("" for none).
    pub arguments: String,
    /// The folder it starts in.
    pub working_directory: String,
    /// The file its icon is taken from.
    pub icon: String,
    /// Its tooltip (Windows) or Comment= (Linux).
    pub description: String,
    /// Its name (Linux Name=; "Triforce").
    pub name: String,
}

impl Shortcut {
    /// A shortcut named "Triforce" (the C# record's default name).
    pub fn new(target: impl Into<String>, arguments: impl Into<String>, working_directory: impl Into<String>, icon: impl Into<String>, description: impl Into<String>) -> Self {
        Self {
            target: target.into(),
            arguments: arguments.into(),
            working_directory: working_directory.into(),
            icon: icon.into(),
            description: description.into(),
            name: "Triforce".into(),
        }
    }
}

/// Something the App shows as a system notification (a build finished while the window was not in front, DESIGN 6).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LauncherNotification {
    /// Its title.
    pub title: String,
    /// Its line.
    pub text: String,
}

/// A running program: its process id, name and, when it can be read, the full path of its executable.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct RunningProcess {
    /// The process id.
    pub id: u32,
    /// The name it was looked for by.
    pub name: String,
    /// Its executable, when it can be read.
    pub exe: Option<PathBuf>,
}

/// A handler of [`LauncherNotification`]s (the App's toast).
pub type NotificationHandler = Arc<dyn Fn(&LauncherNotification) + Send + Sync>;

/// IPlatform: the services that differ between Windows and Linux. Held as `Arc<dyn Platform>`.
pub trait Platform: Send + Sync {
    /// What both platforms share (the environment, the test root, the notification handlers).
    fn base(&self) -> &PlatformBase;
    /// For a downcast to the concrete platform (the Linux menu entry needs LinuxPlatform's DataHome).
    fn as_any(&self) -> &dyn Any;

    /// Is this Windows?
    fn is_windows(&self) -> bool;
    /// TRIFORCE_TEST_ROOT, as a full path, or None.
    fn test_root(&self) -> Option<&Path> {
        self.base().test_root()
    }
    /// An environment variable as this context sees it (a test's own values first).
    fn env(&self, name: &str) -> Option<String> {
        self.base().env(name)
    }
    /// The settings: HKCU\Software\Triforce (Windows), ~/.config/triforce/builder.ini (Linux), registry.txt (test run).
    fn settings(&self) -> Arc<dyn SettingsStore>;

    // ---- paths ----
    /// Windows %LOCALAPPDATA%\Programs\Triforce; Linux the self-update root ${XDG_DATA_HOME}/triforce/builder.
    fn default_install_dir(&self) -> PathBuf;
    /// make_game.py's work folder (its default --work): build_times.json, objcache, ... (research/02 1.1, 12 section 2).
    fn work_folder(&self) -> PathBuf;
    /// Where a game is built when the player changes nothing (~/Games/Triforce).
    fn default_game_folder(&self) -> PathBuf;
    /// Where setup.log is written for an install folder (Windows: the folder itself; Linux ${XDG_STATE_HOME}/triforce).
    fn log_folder(&self, home: &Path) -> PathBuf;
    /// Where NVIDIA's DLSS SDK is fetched to: beside the tools, never inside them (an update replaces those whole).
    fn ngx_sdk_folder(&self, home: &Path) -> PathBuf;
    /// The save folder of a game folder: Windows <game>\user\save\<uid>; Linux <UserFolder>/save/<uid>.
    fn save_folder(&self, game: &Path, uid: &str) -> PathBuf;
    /// The game's user folder (its saves, their commits, its options): what --user names. Windows <game>\user; Linux
    /// ${XDG_DATA_HOME}/triforce/user, or the folder an older build used while the game has not moved it yet.
    fn user_folder(&self, game: &Path) -> PathBuf;
    /// The folders emulators keep their data in: (Roaming, Local) on Windows; (data, config) on Linux.
    fn emulator_data_roots(&self) -> (PathBuf, PathBuf);
    /// Steam folders to look in, in order (test run: <root>\Steam only).
    fn steam_roots(&self) -> Vec<PathBuf>;

    // ---- shortcuts and the shell ----
    /// Where the launcher's shortcut of that place is.
    fn shortcut_path(&self, place: ShortcutPlace) -> PathBuf;
    /// Makes the launcher's shortcut in that place.
    fn create_shortcut(&self, place: ShortcutPlace, shortcut: &Shortcut) -> anyhow::Result<()>;
    /// Removes the launcher's shortcuts (both places); quietly when one cannot be.
    fn remove_shortcuts(&self);
    /// ((Triforce, 12-05) Windows: the shell told these files' icons changed (SHCNE_UPDATEITEM each) and, with all, to show
    /// every icon afresh (SHCNE_ASSOCCHANGED): a shortcut to an exe whose icon changed in place kept the old one on the
    /// desktop. Nothing elsewhere, nor in a test run (shell_icons).
    fn icons_changed(&self, _paths: &[PathBuf], _all: bool) -> anyhow::Result<()> {
        Ok(())
    }
    /// Explorer / xdg-open on a folder. Not in a test run (nothing opens a window there).
    fn open_folder(&self, folder: &Path) {
        // (a test run opens no window: the old Setup skipped Explorer under a UI script too)
        if self.test_root().is_some() {
            return;
        }
        let _ = self.open_folder_now(folder);
    }
    /// The system's own opening of a folder (OpenFolder without its test-run rule).
    fn open_folder_now(&self, folder: &Path) -> anyhow::Result<()>;
    /// The App listens and shows it (a toast, a desktop notification): NotificationRequested.
    fn on_notification_requested(&self, handler: NotificationHandler) {
        self.base().add_notification_handler(handler);
    }
    /// Raises NotificationRequested.
    fn notify(&self, title: &str, text: &str) {
        self.base().notify(title, text);
    }

    // ---- processes ----
    /// Starts a program so that it and every program it starts can be stopped together (kill_tree). Linux: setsid, its own
    /// process group; Windows: as is (taskkill /T walks the tree).
    fn start_tree(&self, command: &mut Command) -> anyhow::Result<Child>;
    /// Stops a program and its children, waiting up to 5 s: taskkill /PID n /T /F; kill(-pgid, SIGTERM) then SIGKILL.
    fn kill_tree(&self, child: &mut Child);
    /// The running programs of these names (case-insensitive), with their executables where they can be read.
    fn find_processes(&self, names: &[&str]) -> Vec<RunningProcess>;

    // ---- disks ----
    /// Free bytes for this user on the disk of a folder (the nearest existing folder above it); None when unknown.
    fn free_bytes(&self, folder: &Path) -> Option<i64>;
    /// The disk as the player knows it: C:\ on Windows, the mount point on Linux.
    fn disk(&self, folder: &Path) -> String;
    /// Is this the error of a disk that filled while it was written to? (ERROR_DISK_FULL / ENOSPC, anywhere in its chain)
    fn is_disk_full(&self, e: &anyhow::Error) -> bool;
    /// from over to in one step (MoveFileExW REPLACE_EXISTING|WRITE_THROUGH; rename(2)).
    fn replace_file(&self, from: &Path, to: &Path) -> anyhow::Result<()>;
    /// Does a file have a second name (a hard link)? Writing one writes the other.
    fn has_other_name(&self, file: &Path) -> bool;
}
