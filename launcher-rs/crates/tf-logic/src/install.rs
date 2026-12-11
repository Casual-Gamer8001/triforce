//! Ports `launcher/Logic/Install.cs`: a per-user install, as the old Setup made it (research/02 1.1-1.5): the exe copied into
//! %LOCALAPPDATA%\Programs\Triforce, the Apps-list entry under HKCU, the shortcuts; and the uninstall that takes it away again
//! (game folders and saves stay).

use std::path::{Path, PathBuf};
use std::process::{Child, Command};

use anyhow::Result;

use crate::build_info;
use crate::guard::partial::Partial;
use crate::paths;
use crate::platform::i_platform::{Shortcut, ShortcutPlace};
use crate::triforce_context::TriforceContext;

/// The randomizer's own folder beside the launcher (tf-features' Randomizer.WorkFolder: its kept choices and work), which the
/// uninstall removes with the launcher's other folders.
pub const RANDOMIZER_WORK_FOLDER: &str = "randomizer";
/// ((Triforce, 12-07) Hyrule Survivors' folder beside the launcher (tf-features' hyrule_survivors: the Python and the installer of
/// Hyraald's that build it, their logs), which the uninstall removes with the launcher's other folders. The mod itself is in the
/// game's mods folder.
pub const HYRULE_SURVIVORS_FOLDER: &str = "hyrule-survivors";

/// Installs the launcher.
pub struct Installer {
    ctx: TriforceContext,
}

impl Installer {
    /// The installer of a context.
    pub fn new(ctx: &TriforceContext) -> Self {
        Self { ctx: ctx.clone() }
    }

    /// The folder an install goes to when the player changes nothing.
    pub fn default_dir(&self) -> PathBuf {
        self.ctx.platform().default_install_dir()
    }

    /// The line under the install folder (old Shell.cs InstallSpaceText): "about 2 GB", red (true) at 3 GiB free or less.
    pub fn space_line(&self, dir: &Path) -> (String, bool) {
        let disk = self.ctx.platform().disk(dir);
        match self.ctx.free_bytes(dir) {
            None => ("Triforce and its tools take about 2 GB.".into(), false),
            Some(free) => (format!("Triforce and its tools take about 2 GB. {} has {} GB free.", disk, free >> 30), free <= (3_i64 << 30)),
        }
    }

    /// Copies this exe into the folder, registers it in the Apps list and makes the shortcuts. Returns the installed exe.
    /// ("Triforce" opens the launcher, not the game: every start goes through the update question first, then Play.)
    pub fn run(&self, dir: &Path, desktop: bool, start_menu: bool) -> Result<PathBuf> {
        let ctx = &self.ctx;
        let dir = paths::full_path(dir)?;
        ctx.require(&dir)?;
        std::fs::create_dir_all(&dir)?;
        let mut exe = dir.join(build_info::SETUP_ASSET);
        if ctx.is_windows() {
            // ((Triforce) through <exe>.partial, renamed into place once complete: a copy cut off in the middle left a Setup
            // that does not start under the name every shortcut starts. Partial)
            if !TriforceContext::same_path(&exe, ctx.self_path()) {
                Partial::new(ctx.platform().clone()).copy_file(ctx.self_path(), &exe)?;
            }
            let s = ctx.platform().settings();
            if !ctx.no_writes() {
                let e = exe.to_string_lossy();
                s.set_uninstall("DisplayName", build_info::APP_NAME)?;
                s.set_uninstall("DisplayIcon", &format!("{e},0"))?;
                s.set_uninstall("DisplayVersion", build_info::VERSION)?;
                s.set_uninstall("Publisher", "Triforce")?;
                s.set_uninstall("InstallLocation", &dir.to_string_lossy())?;
                s.set_uninstall("UninstallString", &format!("\"{e}\" --uninstall"))?;
                s.set_uninstall("QuietUninstallString", &format!("\"{e}\" --uninstall --quiet"))?;
                s.set_uninstall("URLInfoAbout", build_info::HOME)?;
                s.set_uninstall_number("NoModify", 1)?;
                s.set_uninstall_number("NoRepair", 1)?;
            }
        } else {
            // (Linux: the AppImage stays where the player keeps it; only the menu entries are made)
            exe = ctx.env("APPIMAGE").map(PathBuf::from).unwrap_or_else(|| ctx.self_path().to_path_buf());
        }
        ctx.settings().set_desktop(desktop)?;
        ctx.settings().set_start_menu(start_menu)?;
        let e = exe.to_string_lossy().into_owned();
        let work = if ctx.is_windows() { dir.to_string_lossy().into_owned() } else { paths::parent(&exe).map(|p| p.to_string_lossy().into_owned()).unwrap_or_default() };
        let link = Shortcut::new(e.clone(), "", work, e, "Play Triforce");
        let made = (|| -> Result<()> {
            if start_menu {
                ctx.platform().create_shortcut(ShortcutPlace::StartMenu, &link)?;
            }
            if desktop {
                ctx.platform().create_shortcut(ShortcutPlace::Desktop, &link)?;
            }
            Ok(())
        })();
        if let Err(e) = made {
            ctx.log().write(&format!("shortcuts: {e}"));
        }
        ctx.log().write(&format!("installed {} to {}", build_info::VERSION, dir.display()));
        Ok(exe)
    }

    /// Starts a launcher exe with arguments (each one as is; quoted with the MSVC rules), in its own folder.
    pub fn start(exe: &Path, args: &[String]) -> Result<Child> {
        let mut si = Command::new(exe);
        si.args(args);
        if let Some(dir) = paths::parent(exe) {
            si.current_dir(dir);
        }
        Ok(si.spawn()?)
    }
}

/// What an uninstall removes and what it keeps, said before it is done (DESIGN 6 Settings: "says what goes and what stays").
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct UninstallPlan {
    /// What goes.
    pub removes: Vec<String>,
    /// What stays.
    pub keeps: Vec<String>,
}

/// Removes the launcher, its tools and the shortcuts (old Setup.cs Install.Uninstall). Game folders and saves are the player's
/// and stay. The question ("Remove Triforce and its tools from this PC?") is the App's; --quiet asks nothing.
pub struct Uninstaller {
    ctx: TriforceContext,
}

// ((Triforce, 11-21, ticket "Downloads folder got deleted while uninstalling the Triforce launcher") The uninstall took its folder
// away whole (rmdir /s), and that folder was the install folder or, for a Setup never installed, the folder it ran from: a
// TriforceSetup.exe run from Downloads took the player's whole Downloads folder with it. Now only the launcher's own entries go
// (OWN_FILES, and OWN_FOLDERS where the folder is the launcher's alone: dedicated), then the folder itself only if nothing else
// is left in it (rmdir without /s), and a Setup that is not the installed one removes nothing of its folder.

/// The launcher's own files in its folder (del patterns): its exe, the copies an update or a handover leaves
/// (TriforceSetup.old.exe, TriforceSetup.exe.partial), and its log.
pub const OWN_FILES: [&str; 4] = ["TriforceSetup*.exe", "TriforceSetup*.exe.*", "setup.log", "setup.log.*"];
/// The folders it makes there (TriforceContext tools_folder, downloads_folder, ngx_sdk_folder, the randomizer's work folder);
/// save-backups stays (saves). The seeds themselves are in the game's mods folder; so is Hyrule Survivors.
pub const OWN_FOLDERS: [&str; 5] = ["tools", "downloads", "ngx-sdk", RANDOMIZER_WORK_FOLDER, HYRULE_SURVIVORS_FOLDER];

/// Is dir a folder of the launcher's alone, where its folders' names (downloads, tools) can only be its own? The default
/// install folder, or one named Triforce that is not a drive's root, the account's folder or one above it, nor one of the
/// account's known folders. Elsewhere (a player who installed into Downloads, D:\Games or their own folder) its folders' names
/// may be the player's: only its files go there.
pub fn dedicated<S: AsRef<str>>(dir: &Path, default_dir: &Path, known: &[S]) -> bool {
    let Ok(f) = paths::full_path(dir) else { return false };
    let full = PathBuf::from(paths::trimmed(&f));
    if TriforceContext::same_path(&full, default_dir) {
        return true;
    }
    if let Some(root) = paths::root_of(&full) {
        if TriforceContext::same_path(&full, &root) {
            return false;
        }
    }
    for k in known {
        let k = k.as_ref();
        if !k.is_empty() && (TriforceContext::same_path(&full, Path::new(k)) || TriforceContext::inside(&full, Path::new(k))) {
            return false;
        }
    }
    paths::eq_ignore_case(&paths::file_name(&full), "Triforce")
}

/// The account's folders an install folder must never be (nor hold): its own, Desktop, Documents, Downloads and the other
/// known ones, AppData's roots, Program Files.
pub fn known_folders() -> Vec<String> {
    let mut out: Vec<String> = Vec::new();
    #[cfg(windows)]
    let profile = {
        use crate::platform::windows_platform::win::known_folder;
        use windows_sys::Win32::UI::Shell::*;
        for id in [
            &FOLDERID_Profile,
            &FOLDERID_Desktop,
            &FOLDERID_Documents,
            &FOLDERID_Music,
            &FOLDERID_Pictures,
            &FOLDERID_Videos,
            &FOLDERID_RoamingAppData,
            &FOLDERID_LocalAppData,
            &FOLDERID_ProgramFiles,
            &FOLDERID_ProgramFilesX86,
            &FOLDERID_Windows,
        ] {
            out.push(known_folder(id).to_string_lossy().into_owned());
        }
        known_folder(&FOLDERID_Profile).to_string_lossy().into_owned()
    };
    #[cfg(not(windows))]
    let profile = {
        // (.NET's answers on Linux: the account's folder for Documents, XDG's config and data for the AppData roots, none for
        // Program Files and Windows)
        let home = std::env::var("HOME").unwrap_or_default();
        let h = |s: &str| if home.is_empty() { String::new() } else { format!("{home}/{s}") };
        let xdg = |v: &str, d: &str| std::env::var(v).ok().filter(|x| !x.is_empty()).unwrap_or_else(|| h(d));
        out.extend([home.clone(), h("Desktop"), home.clone(), h("Music"), h("Pictures"), h("Videos"), xdg("XDG_CONFIG_HOME", ".config"), xdg("XDG_DATA_HOME", ".local/share")]);
        out.extend([String::new(), String::new(), String::new()]);
        home
    };
    if !profile.is_empty() {
        out.push(Path::new(&profile).join("Downloads").to_string_lossy().into_owned());
        out.push(Path::new(&profile).join("OneDrive").to_string_lossy().into_owned());
    }
    out
}

/// The short-lived cmd's line that removes the launcher from dir once this process is gone: its files, its folders where dir
/// is dedicated, then dir itself only when empty.
pub fn remove_command(dir: &Path, dedicated: bool) -> String {
    let d = paths::trimmed(&paths::full_path_or_same(dir));
    let join = |f: &str| Path::new(&d).join(f).to_string_lossy().into_owned();
    let mut line = "/c timeout /t 2 /nobreak >nul".to_string();
    for f in OWN_FILES {
        line += &format!(" & del /f /q \"{}\" 2>nul", join(f));
    }
    if dedicated {
        for f in OWN_FOLDERS {
            line += &format!(" & rmdir /s /q \"{}\" 2>nul", join(f));
        }
    }
    line + &format!(" & rmdir \"{d}\" 2>nul")
}

impl Uninstaller {
    /// The uninstaller of a context.
    pub fn new(ctx: &TriforceContext) -> Self {
        Self { ctx: ctx.clone() }
    }

    /// What goes and what stays.
    pub fn describe(&self) -> UninstallPlan {
        let ctx = &self.ctx;
        let dir = ctx.installed_dir();
        let mut removes = vec![
            match &dir {
                Some(d) => format!("Triforce and its tools ({})", d.display()),
                None => "Triforce's settings and Apps-list entry".to_string(),
            },
            "the shortcuts".to_string(),
            format!("the build's work folder and compile cache ({}, made again by a build)", ctx.work_folder().display()),
            "the launcher's settings".to_string(),
        ];
        if !ctx.is_windows() {
            removes[0] = format!("the launcher's updates and NVIDIA's SDK ({})", ctx.platform().default_install_dir().display());
        }
        let mut keeps = vec![
            format!("your game folders{}", ctx.settings().game_folder().map(|g| format!(" ({g})")).unwrap_or_default()),
            "your saves".to_string(),
        ];
        if ctx.is_windows() {
            match &dir {
                None => keeps.push(format!("this Setup file and everything beside it ({}): delete the file yourself", ctx.self_dir().display())),
                Some(d) if !dedicated(d, &ctx.platform().default_install_dir(), &known_folders()) => {
                    keeps.push(format!("everything in {} that is not Triforce's own files", d.display()))
                }
                _ => {}
            }
        }
        UninstallPlan { removes, keeps }
    }

    /// Does it. The launcher's own files go once this process is gone (Windows: a short-lived cmd waits 2 s, then removes
    /// them: remove_command; Linux: removed now, a running binary can be unlinked).
    pub fn run(&self) {
        let ctx = &self.ctx;
        // (the installed launcher's folder only: never the folder a Setup that is not installed runs from, Downloads)
        let dir = if ctx.is_windows() { ctx.installed_dir() } else { Some(ctx.home()) };
        ctx.log().write(&format!(
            "uninstall: {}",
            dir.as_ref().map(|d| d.display().to_string()).unwrap_or_else(|| format!("(not installed: nothing removed from {})", ctx.self_dir().display()))
        ));
        ctx.platform().remove_shortcuts();
        // (the build's work folder and compile cache, nx2/make_game.py --work: several GB, made again by a build)
        let work = ctx.work_folder();
        if work.is_dir() && ctx.allowed(&work) {
            let _ = std::fs::remove_dir_all(&work);
        }
        let s = ctx.platform().settings();
        s.remove_uninstall();
        s.remove_all();
        if ctx.is_windows() {
            // (this exe is running from the folder: a short-lived cmd removes it once we are gone)
            if let Some(dir) = dir.filter(|d| d.join(build_info::SETUP_ASSET).is_file() && ctx.allowed(d)) {
                let known = if ctx.test_root().is_some() { Vec::new() } else { known_folders() };
                let dedicated = dedicated(&dir, &ctx.platform().default_install_dir(), &known);
                ctx.log().write(&format!("uninstall: {}", if dedicated { "its files and folders" } else { "its files alone (the folder is not Triforce's alone)" }));
                let mut cmd = Command::new("cmd.exe");
                cmd.current_dir(std::env::temp_dir());
                #[cfg(windows)]
                {
                    use std::os::windows::process::CommandExt;
                    cmd.raw_arg(remove_command(&dir, dedicated)).creation_flags(crate::platform::windows_platform::CREATE_NO_WINDOW);
                }
                let _ = cmd.spawn();
            }
        } else {
            let root = ctx.platform().default_install_dir();
            if root.is_dir() && ctx.allowed(&root) {
                let _ = std::fs::remove_dir_all(&root);
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn dedicated_folders() {
        let base = std::env::temp_dir().join("tf-dedicated");
        let default = base.join("Programs").join("Triforce");
        let known = vec![base.join("Downloads").to_string_lossy().into_owned()];
        assert!(dedicated(&default, &default, &known));
        assert!(dedicated(&base.join("Games").join("triforce"), &default, &known));
        assert!(!dedicated(&base.join("Downloads"), &default, &known));
        // (a folder named Triforce inside a known one is the launcher's: only the known folder itself, or one holding it, is not)
        assert!(dedicated(&base.join("Downloads").join("Triforce"), &default, &known));
        assert!(!dedicated(&base, &default, &[base.join("x").to_string_lossy().into_owned()]));
        assert!(!dedicated(&base.join("Games"), &default, &known));
        let line = remove_command(&default, false);
        assert!(line.starts_with("/c timeout /t 2 /nobreak >nul & del /f /q "));
        assert!(!line.contains("rmdir /s"));
        assert!(remove_command(&default, true).contains("randomizer"));
    }
}
