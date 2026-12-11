//! Ports `launcher/Logic/Startup.cs`: the start of a launcher run: its arguments, the one-launcher-per-install lock, the
//! clean-up after a self-update, and which screen the App opens. This is the contract old installs update onto (research/02
//! 2.4 and 2.8; research/12 1.3):
//!   Windows   TriforceSetup.exe                                      (shortcut: the update check, then Home or the build)
//!             TriforceSetup.exe --relaunched --merge                 (an old Setup replaced itself with this exe)
//!             TriforceSetup.exe --update "<dir>" --relaunched        (the same, when the game had started the update)
//!             TriforceSetup.exe --update "<dir>" --tag "<tag>"       (the game's own update offer, host/hos_update.c)
//!             TriforceSetup.exe --merge                              (an install relaunching the installed copy)
//!             TriforceSetup.exe --uninstall [--quiet]                (the Apps list)
//!             TriforceSetup.exe --install-to <dir> [--no-desktop] [--no-startmenu]
//!   Linux     AppRun --launch <dir>                                  (the game folder's "triforce" script)
//!             AppRun --update <dir> [--tag T] [--fetched]            (the game, host/hos_update.c execl)
//!             AppRun                                                 (the menu entry)
//!   (AppRun keeps --cli, --play and "<dir>" for itself: they never start a window)
//! Unknown arguments are ignored, never fatal.

use std::path::{Path, PathBuf};
use std::time::Duration;

use anyhow::Result;

use crate::build_info;
use crate::game::Game;
use crate::guard::instance::{handover, InstanceLock};
use crate::install::Installer;
use crate::paths;
use crate::triforce_context::TriforceContext;

/// The arguments of a start, as the old Setup, the game and AppRun pass them.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct StartArgs {
    /// --relaunched: an old Setup replaced itself with this exe.
    pub relaunched: bool,
    /// Update & merge straight away: Setup itself, then the tools, then the game folder built again.
    pub merge: bool,
    /// --update <dir>: the game folder to build again (the game's offer; it also sets merge).
    pub update_folder: Option<String>,
    /// --tag <tag>: the release the game saw (the old Setup ignored it).
    pub tag: Option<String>,
    /// --uninstall.
    pub uninstall: bool,
    /// --quiet.
    pub quiet: bool,
    /// --install-to <dir>.
    pub install_to: Option<String>,
    /// --no-desktop.
    pub no_desktop: bool,
    /// --no-startmenu.
    pub no_start_menu: bool,
    /// Linux --launch <dir>: the game folder's launcher page (Play, and Update when a newer release is out).
    pub launch_folder: Option<String>,
    /// Linux --fetched: the builder re-executed itself after its own update.
    pub fetched: bool,
    /// Linux --play [dir] when it reaches the launcher at all (AppRun normally handles it): start the game, no window.
    pub play: bool,
    /// The folder of --play.
    pub play_folder: Option<String>,
    /// The arguments it did not know.
    pub unknown: Vec<String>,
}

impl StartArgs {
    /// Reads the arguments. A value with a quote in it is repaired: a folder that ends in a backslash, passed as
    /// --update "C:\Games\Triforce\" by a command line, reaches a program as `C:\Games\Triforce" --tag v0.5.2` (the \" is an
    /// escaped quote under the MSVC rules); the part after the quote is read as the arguments it was meant to be.
    pub fn parse<S: AsRef<str>>(raw: &[S]) -> StartArgs {
        let args = repair(raw);
        let mut a = StartArgs::default();
        let mut i = 0;
        let next = |i: &mut usize| -> Option<String> {
            if *i + 1 < args.len() && !args[*i + 1].starts_with("--") {
                *i += 1;
                Some(args[*i].clone())
            } else {
                None
            }
        };
        while i < args.len() {
            match args[i].as_str() {
                "--update" => {
                    if let Some(u) = next(&mut i) {
                        a.update_folder = Some(u);
                        a.merge = true;
                    }
                }
                "--tag" => a.tag = next(&mut i),
                "--merge" => a.merge = true,
                "--relaunched" => a.relaunched = true,
                "--uninstall" => a.uninstall = true,
                "--quiet" => a.quiet = true,
                "--install-to" => a.install_to = next(&mut i),
                "--no-desktop" => a.no_desktop = true,
                "--no-startmenu" => a.no_start_menu = true,
                "--launch" => a.launch_folder = next(&mut i),
                "--fetched" => a.fetched = true,
                "--play" => {
                    a.play = true;
                    a.play_folder = next(&mut i);
                }
                other => a.unknown.push(other.to_string()),
            }
            i += 1;
        }
        a
    }

    /// What a launcher passes on when it hands over to another copy (old Shell.cs Relaunch): --update "<dir>" when it had it,
    /// --relaunched after a self-update, --merge when merging without a folder named.
    pub fn pass_on(&self, after_self_update: bool) -> Vec<String> {
        let mut a = Vec::new();
        if let Some(u) = &self.update_folder {
            a.extend(["--update".to_string(), u.clone()]);
            if let Some(t) = &self.tag {
                a.extend(["--tag".to_string(), t.clone()]);
            }
        }
        if after_self_update {
            a.push("--relaunched".into());
        }
        if self.merge && self.update_folder.is_none() {
            a.push("--merge".into());
        }
        a
    }
}

fn repair<S: AsRef<str>>(raw: &[S]) -> Vec<String> {
    let mut o = Vec::new();
    for arg in raw {
        let arg = arg.as_ref();
        let Some(q) = arg.find('"') else {
            o.push(arg.to_string());
            continue;
        };
        // (what was meant: the value up to the quote, a backslash given back; the rest split as a command line would be)
        let mut value = arg[..q].to_string();
        if !value.is_empty() && !value.ends_with('\\') && !value.ends_with('/') && value.chars().count() >= 2 && value.chars().nth(1) == Some(':') {
            value.push('\\');
        }
        if !value.is_empty() {
            o.push(value);
        }
        for w in arg[q + 1..].split(' ').filter(|w| !w.is_empty()) {
            o.push(w.trim_matches('"').to_string());
        }
    }
    o
}

/// What the App opens.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum StartScreen {
    /// Nothing: the process ends with exit_code (another launcher is open, a silent install, the hand-over to the installed
    /// copy).
    Exit,
    /// The first run's Install page (Windows, not installed yet).
    Install,
    /// Ask the release server (Updater::check), then Updater::decide says Home, Merge or Failed.
    Check,
    /// Linux --launch <dir>: Home for that game folder (the check runs too, quietly).
    Launch,
    /// --uninstall: ask (unless quiet), then Uninstaller::run, then exit 0 (1 when the player says no).
    Uninstall,
}

/// What the start decided.
pub struct StartupResult {
    /// The arguments.
    pub args: StartArgs,
    /// The screen.
    pub screen: StartScreen,
    /// Set when screen is Exit: the process's exit code.
    pub exit_code: i32,
    /// A sentence for the player (only for a message box the App shows before it exits; never with --quiet).
    pub message: Option<String>,
    /// The install's lock, held for as long as the launcher runs: release it when the window has closed.
    pub lock: Option<InstanceLock>,
    /// The game folder this start is about (--update or --launch).
    pub game_folder: Option<String>,
    /// Call signal_up once the window is up (started by an old Setup that waits for that sign).
    pub signal_up_when_shown: bool,
}

impl StartupResult {
    fn exit(args: StartArgs, code: i32, message: Option<String>) -> Self {
        Self { args, screen: StartScreen::Exit, exit_code: code, message, lock: None, game_folder: None, signal_up_when_shown: false }
    }
}

/// The folder whose launcher this is: the install (or the folder it runs from) on Windows, the home on Linux.
fn home_of(ctx: &TriforceContext) -> PathBuf {
    if ctx.is_windows() {
        ctx.installed_dir().unwrap_or_else(|| ctx.self_dir())
    } else {
        ctx.home()
    }
}

/// The start: what runs before any window. Ordered as the old Program.Main and Shell.Begin. Err only when a silent install
/// (--install-to) fails.
pub fn run<S: AsRef<str>>(ctx: &TriforceContext, args: &[S]) -> Result<StartupResult> {
    let a = StartArgs::parse(args);
    let home = home_of(ctx);
    if !a.unknown.is_empty() {
        ctx.log().write(&format!("start: arguments not known, ignored: {}", a.unknown.join(" ")));
    }

    // (the Setup this one replaced still runs for a moment, until it has heard that this window is up: again once it is gone)
    remove_old(ctx);
    if a.relaunched {
        let c = ctx.clone();
        std::thread::spawn(move || {
            std::thread::sleep(Duration::from_millis(5000));
            remove_old(&c);
        });
    }

    if a.uninstall {
        // (not under a launcher that is open: its tools and its build's work folder would go while it uses them)
        let Some(l) = InstanceLock::try_take(&home, ctx.test_root()) else {
            ctx.log().write(&format!("not uninstalled: Triforce is open for {}", home.display()));
            InstanceLock::call_forward(&home, ctx.test_root());
            let quiet = a.quiet;
            return Ok(StartupResult::exit(a, 1, (!quiet).then(|| "Triforce is open. Close it, then uninstall again.".to_string())));
        };
        return Ok(StartupResult { args: a, screen: StartScreen::Uninstall, exit_code: 0, message: None, lock: Some(l), game_folder: None, signal_up_when_shown: false });
    }

    // (silent install: --install-to <folder> [--no-desktop] [--no-startmenu]; the installed launcher then starts as usual)
    if let Some(to) = &a.install_to {
        let exe = Installer::new(ctx).run(&paths::full_path(Path::new(to))?, !a.no_desktop, !a.no_start_menu)?;
        ctx.log().write(&format!("installed {} to {} (silent)", build_info::VERSION, paths::parent(&exe).map(|p| p.display().to_string()).unwrap_or_default()));
        if ctx.allowed(&exe) {
            drop(Installer::start(&exe, &[])?);
        }
        return Ok(StartupResult::exit(a, 0, None));
    }

    // (a second start for the same install must not fetch, build, update or convert saves beside the first: it asks the first
    // one's window to the front and ends; nobody to ask yet: the first is only just starting or closing, tried 30 times)
    let mut tries = 0;
    let held = loop {
        if let Some(l) = InstanceLock::try_take(&home, ctx.test_root()) {
            break l;
        }
        if InstanceLock::call_forward(&home, ctx.test_root()) {
            ctx.log().write(&format!("Triforce is already open for {}: its window was asked to the front, and this start ends", home.display()));
            return Ok(StartupResult::exit(a, 0, None));
        }
        if tries >= 30 {
            ctx.log().write(&format!("Triforce is already running for {} and does not answer: this start ends", home.display()));
            return Ok(StartupResult::exit(
                a,
                1,
                Some("Triforce is already running, but its window could not be brought to the front.\n\nClose it (in Task Manager: TriforceSetup.exe) and start Triforce again.".into()),
            ));
        }
        std::thread::sleep(Duration::from_millis(100));
        tries += 1;
    };

    let game_folder = a.update_folder.clone().or_else(|| a.launch_folder.clone());
    let relaunched = a.relaunched;
    let result = |args: StartArgs, screen: StartScreen, lock: InstanceLock| StartupResult {
        args,
        screen,
        exit_code: 0,
        message: None,
        lock: Some(lock),
        game_folder: game_folder.clone(),
        signal_up_when_shown: relaunched,
    };
    if !ctx.is_windows() {
        let launch = a.launch_folder.is_some() && a.update_folder.is_none();
        if launch {
            if let Some(f) = &a.launch_folder {
                use_launch_folder(ctx, f);
            }
        }
        return Ok(result(a, if launch { StartScreen::Launch } else { StartScreen::Check }, held));
    }

    // (TRIFORCE_DEV=1: run in place, without installing, for testing)
    if ctx.running_installed() || ctx.env("TRIFORCE_DEV").as_deref() == Some("1") {
        // ((Triforce, 12-05) once after the launcher changed: the shell shows its icon afresh, the desktop shortcut's too. Here,
        // not on a task: the notices are posted, not waited for, and the setting is written before anything else reads it)
        if ctx.running_installed() {
            crate::shell_icons::after_start(ctx);
        }
        return Ok(result(a, StartScreen::Check, held));
    }
    if let Some(dir) = ctx.installed_dir() {
        // (installed already: this download becomes the installed launcher, which then carries on with what it was asked)
        let handed = (|| -> Result<()> {
            let exe = Installer::new(ctx).run(&dir, ctx.settings().desktop(), ctx.settings().start_menu())?;
            held.release(); // (the launcher started here takes this install over: it must find the folder free)
            if !ctx.allowed(&exe) {
                anyhow::bail!("{}", ctx.test_only());
            }
            drop(Installer::start(&exe, &a.pass_on(false))?);
            Ok(())
        })();
        return Ok(match handed {
            Ok(()) => StartupResult::exit(a, 0, None),
            Err(e) => {
                ctx.log().write(&format!("the installed copy could not be replaced ({e}): this one carries on"));
                held.take_again();
                result(a, StartScreen::Check, held)
            }
        });
    }
    Ok(result(a, StartScreen::Install, held))
}

/// ((Triforce, 11-23, ticket "[Linux] Non-default dir for triforce not generating log files") Linux --launch <dir>: that folder
/// becomes the launcher's game folder (Settings GameFolder), as a build there makes it. The folder's own "triforce" script (its
/// menu entry, desktop shortcut and Steam shortcut) starts the launcher so, and the launcher read the folder and never used
/// it. Only a folder that holds a game. TRIFORCE_LAUNCH_SAVED_FOLDER=1: the saved folder stays, as before.
fn use_launch_folder(ctx: &TriforceContext, folder: &str) {
    if ctx.env("TRIFORCE_LAUNCH_SAVED_FOLDER").as_deref() == Some("1") {
        return;
    }
    let Ok(full) = paths::full_path(Path::new(folder)) else { return };
    if Game::new(ctx).find_exe(Some(&full)).is_none() {
        ctx.log().write(&format!("start: --launch {} holds no game: the saved game folder stays", full.display()));
        return;
    }
    let was = ctx.settings().game_folder();
    if was.as_ref().is_some_and(|w| TriforceContext::same_path(Path::new(w), &full)) {
        return;
    }
    let _ = ctx.settings().set_game_folder(Some(&full.to_string_lossy()));
    ctx.log().write(&format!("start: --launch {}: the game folder now (it was {})", full.display(), was.as_deref().unwrap_or("none")));
}

/// TriforceSetup.old.exe beside the install: the launcher a self-update replaced (it may still run for a few seconds).
pub fn remove_old(ctx: &TriforceContext) {
    let before = home_of(ctx).join("TriforceSetup.old.exe");
    if before.is_file() && ctx.allowed(&before) {
        let _ = std::fs::remove_file(&before);
    }
}

/// The sign an old Setup waits for after it replaced itself with this one: call once the window is up. Without it the old
/// one waits 30 s hidden, then quits.
pub fn signal_up(ctx: &TriforceContext) {
    handover::up(&home_of(ctx), ctx.test_root());
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn arguments() {
        let a = StartArgs::parse(&["--update", "C:\\Games\\Triforce\" --tag v0.5.2", "--weird"]);
        assert_eq!(a.update_folder.as_deref(), Some("C:\\Games\\Triforce\\"));
        assert_eq!(a.tag.as_deref(), Some("v0.5.2"));
        assert!(a.merge);
        assert_eq!(a.unknown, vec!["--weird"]);
        assert_eq!(a.pass_on(true), vec!["--update", "C:\\Games\\Triforce\\", "--tag", "v0.5.2", "--relaunched"]);
        let b = StartArgs::parse(&["--merge", "--play", "--quiet"]);
        assert!(b.play && b.play_folder.is_none() && b.quiet);
        assert_eq!(b.pass_on(false), vec!["--merge"]);
    }
}
