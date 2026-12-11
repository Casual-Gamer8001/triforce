//! Ports `launcher/Logic/Game.cs`: a built game folder: its program, its version, Play, and whether it runs (old Shell.cs
//! GameExe/BuiltVersion/Play, builder/linux/linux_update.py game_exe/game_version, hookshot_builder.py play/add_to_menu,
//! hookshot-launch).

use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};

use anyhow::{bail, Result};

use crate::languages;
use crate::paths;
use crate::platform::linux_platform::LinuxPlatform;
use crate::triforce_context::TriforceContext;

/// What the launcher knows of a game folder.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GameInfo {
    /// The folder.
    pub folder: PathBuf,
    /// The game's program, None when there is none (no game here, or the folder is gone).
    pub exe: Option<PathBuf>,
    /// version= of triforce_version.txt (hookshot_version.txt in an older folder): the tools it was built with.
    pub version: Option<String>,
    /// builder= of that file: the launcher the game starts again for its own update offer.
    pub builder: Option<String>,
    /// The code line of language.txt.
    pub language: Option<String>,
    /// It keeps the game files an update builds from (.triforce_exefs and romfs).
    pub kept: bool,
    /// It was built with NVIDIA DLSS (an update keeps it).
    pub dlss: bool,
    /// The folder is there.
    pub exists: bool,
}

/// The names of the game's program on Windows (Hookshot's after Triforce's, for a folder that still has those).
pub const WINDOWS_EXES: [&str; 2] = ["Triforce.exe", "hookshot.exe"];
/// The names of the game's program on Linux.
pub const LINUX_NAMES: [&str; 2] = ["triforce", "hookshot"];
/// The window class the game names itself with on Linux (host/posix/display_sdl.c HOS_APP_ID).
pub const LINUX_APP_ID: &str = "io.github.NotRexed.Hookshot";

// (the variables the game must not see: make_game.py GAME_ENV_DROP + LD_LIBRARY_PATH, hookshot-launch, and what the
// launcher's own runtime adds (research/12 6))
const DROP_PREFIXES: [&str; 9] = ["HOOKSHOT_", "PYTHON", "APPDIR", "APPIMAGE", "ARGV0", "OWD", "DOTNET_", "WEBKIT_", "COREHOST_"];
const DROP_NAMES: [&str; 2] = ["LD_LIBRARY_PATH", "GDK_BACKEND"];

/// A game folder's services.
pub struct Game {
    ctx: TriforceContext,
}

/// "name=value" from a small text file, None when it is not there.
pub fn read_value(file: &Path, name: &str) -> Option<String> {
    let start = format!("{name}=");
    paths::read_lines(file).ok()?.into_iter().find(|l| l.starts_with(&start)).map(|l| l[start.len()..].trim().to_string())
}

fn version_value(folder: &Path, name: &str) -> Option<String> {
    read_value(&folder.join("triforce_version.txt"), name).or_else(|| read_value(&folder.join("hookshot_version.txt"), name))
}

/// The release a folder was built with (version= of triforce_version.txt, else hookshot_version.txt).
pub fn built_version(folder: &Path) -> Option<String> {
    version_value(folder, "version")
}

/// The language a folder was built in: the code line of its language.txt (make_game.py folder_language).
pub fn folder_language(folder: &Path) -> Option<String> {
    let lines = paths::read_lines(&folder.join("language.txt")).ok()?;
    lines.into_iter().map(|l| l.trim().to_string()).find(|l| !l.is_empty() && !l.starts_with('#') && languages::find(Some(l)).is_some())
}

/// Does the folder keep the game files an update builds from? (linux_update.game_version: .triforce_exefs or .hookshot_exefs,
/// and romfs)
pub fn kept_files(folder: &Path) -> bool {
    (folder.join(".triforce_exefs").is_dir() || folder.join(".hookshot_exefs").is_dir()) && folder.join("romfs").is_dir()
}

impl Game {
    /// The game services of a context.
    pub fn new(ctx: &TriforceContext) -> Self {
        Self { ctx: ctx.clone() }
    }

    /// Process names that are this game (Windows: without .exe).
    pub fn process_names(&self) -> Vec<&'static str> {
        if self.ctx.is_windows() {
            vec!["Triforce", "hookshot"]
        } else {
            LINUX_NAMES.to_vec()
        }
    }

    /// The game's program in a folder. Windows: Triforce.exe, else hookshot.exe (make_game puts the game straight in the
    /// folder). Linux: only with image.bin there; bin/triforce under the folder's launcher script first, then triforce in a
    /// folder built without one (beside image.bin that name is the launcher itself) (linux_update.game_exe).
    pub fn find_exe(&self, folder: Option<&Path>) -> Option<PathBuf> {
        let folder = folder.filter(|f| !f.as_os_str().is_empty())?;
        if self.ctx.is_windows() {
            return WINDOWS_EXES.iter().map(|n| folder.join(n)).find(|p| p.is_file());
        }
        if !folder.join("image.bin").is_file() {
            return None;
        }
        LINUX_NAMES.iter().map(|n| folder.join("bin").join(n)).find(|p| p.is_file()).or_else(|| LINUX_NAMES.iter().map(|n| folder.join(n)).find(|p| p.is_file()))
    }

    /// Was the folder built with NVIDIA DLSS? Windows: ngx\nvngx_dlss.dll. Linux: ngx/libnvidia-ngx-dlss.so* and NVIDIA's
    /// licence in the launcher's ngx-sdk (hookshot_builder.py folder_has_dlss).
    pub fn has_dlss(&self, folder: &Path) -> bool {
        if self.ctx.is_windows() {
            return folder.join("ngx").join("nvngx_dlss.dll").is_file();
        }
        let Ok(list) = std::fs::read_dir(folder.join("ngx")) else { return false };
        let any = list.flatten().any(|e| e.path().is_file() && e.file_name().to_string_lossy().starts_with("libnvidia-ngx-dlss.so"));
        any && self.ctx.ngx_sdk_folder().join("LICENSE.txt").is_file()
    }

    /// What the launcher knows of a folder.
    pub fn describe(&self, folder: &Path) -> GameInfo {
        GameInfo {
            folder: folder.to_path_buf(),
            exe: self.find_exe(Some(folder)),
            version: built_version(folder),
            builder: version_value(folder, "builder"),
            language: folder_language(folder),
            kept: kept_files(folder),
            dlss: self.has_dlss(folder),
            exists: folder.is_dir(),
        }
    }

    /// The game folder the launcher built last (GameFolder), when it still holds a game.
    pub fn current(&self) -> Option<PathBuf> {
        let g = PathBuf::from(self.ctx.settings().game_folder()?);
        self.find_exe(Some(&g)).map(|_| g)
    }

    /// Does this folder's game run? A program of the game's names whose exe is inside the folder (another folder's game is
    /// another game). One whose exe cannot be read counts, except in a test run, where only programs inside the test folder do
    /// (old Shell.Mods.cs GameRuns).
    pub fn is_running(&self, folder: &Path) -> bool {
        let names = self.process_names();
        for p in self.ctx.platform().find_processes(&names) {
            match &p.exe {
                None => {
                    if self.ctx.test_root().is_none() {
                        return true;
                    }
                }
                Some(exe) => {
                    if TriforceContext::inside(folder, exe) && self.ctx.test_root().is_none_or(|t| TriforceContext::inside(t, exe)) {
                        return true;
                    }
                }
            }
        }
        false
    }

    /// Is any Triforce game running (any folder)? The App mutes its sounds then (old Sound.cs).
    pub fn any_running(&self) -> bool {
        let names = self.process_names();
        self.ctx.platform().find_processes(&names).iter().any(|p| match self.ctx.test_root() {
            None => true,
            Some(t) => p.exe.as_ref().is_some_and(|e| TriforceContext::inside(t, e)),
        })
    }

    /// Starts the game in its folder (old Shell.cs Play; Linux hookshot_builder.py play / hookshot-launch), with
    /// HOOKSHOT_NO_UPDATE_CHECK=1: the launcher just asked about updates, and the game's own offer would ask again. Linux: the
    /// AppImage's variables dropped, a session of its own, its output nowhere. Refused in a test run outside the test folder.
    pub fn play(&self, folder: &Path) -> Option<Child> {
        let exe = self.find_exe(Some(folder))?;
        if !self.ctx.allowed_for_game(&exe) {
            self.ctx.log().write(&format!("not started (a test run starts only what is in its own folder): {}", exe.display()));
            return None;
        }
        let mut cmd = Command::new(&exe);
        cmd.current_dir(folder);
        if !self.ctx.is_windows() {
            for (key, _) in std::env::vars_os() {
                let k = key.to_string_lossy();
                if DROP_PREFIXES.iter().any(|p| k.starts_with(p)) || DROP_NAMES.contains(&k.as_ref()) {
                    cmd.env_remove(&key);
                }
            }
            cmd.stdout(Stdio::piped()).stderr(Stdio::piped()).stdin(Stdio::piped());
            // ((Triforce, 11-21) the game's log into triforce_log.txt all the same: with stderr a pipe the game kept it there,
            // and the pipe's lines are dropped below, so a session started with Play wrote no log (host/hos_main.c HOS_LOG_FILE)
            cmd.env("HOS_LOG_FILE", "1");
        }
        cmd.env("HOOKSHOT_NO_UPDATE_CHECK", "1");
        let started = if self.ctx.is_windows() { cmd.spawn().map_err(anyhow::Error::from) } else { self.ctx.platform().start_tree(&mut cmd) };
        let mut p = match started {
            Ok(p) => p,
            Err(e) => {
                self.ctx.log().write(&format!("the game did not start: {}: {}", exe.display(), e));
                return None;
            }
        };
        if !self.ctx.is_windows() {
            // (stdio to nowhere: read and dropped, so a full pipe never blocks the game)
            if let Some(mut o) = p.stdout.take() {
                std::thread::spawn(move || {
                    let _ = std::io::copy(&mut o, &mut std::io::sink());
                });
            }
            if let Some(mut e) = p.stderr.take() {
                std::thread::spawn(move || {
                    let _ = std::io::copy(&mut e, &mut std::io::sink());
                });
            }
            drop(p.stdin.take());
        }
        self.ctx.log().write(&format!("started the game: {}", exe.display()));
        Some(p)
    }

    /// Linux: an applications-menu entry that starts the game folder's launcher script (hookshot_builder.py add_to_menu),
    /// written after every good build. Its icon: the crest copied into the folder as hookshot.png.
    pub fn add_to_menu(&self, folder: &Path, icon_source: Option<&Path>) -> Result<()> {
        if self.ctx.is_windows() {
            return Ok(());
        }
        let f = folder.to_string_lossy();
        if f.contains(['\r', '\n', '\0']) {
            bail!("the game folder's name has a line break");
        }
        let icon = folder.join("hookshot.png");
        if let Some(src) = icon_source.filter(|s| s.is_file()) {
            std::fs::copy(src, &icon)?;
        }
        let Some(linux) = self.ctx.platform().as_any().downcast_ref::<LinuxPlatform>() else { return Ok(()) };
        let apps = linux.data_home().join("applications");
        self.ctx.require(&apps)?;
        std::fs::create_dir_all(&apps)?;
        let entry = LinuxPlatform::desktop_entry(
            "Triforce",
            "The Legend of Zelda: Ocarina of Time, built from your copy",
            &folder.join("triforce").to_string_lossy(),
            "",
            &f,
            &icon.to_string_lossy(),
            Some(LINUX_APP_ID),
        )?;
        std::fs::write(apps.join("triforce.desktop"), entry)?;
        Ok(())
    }
}
