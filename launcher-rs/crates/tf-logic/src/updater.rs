//! Ports `launcher/Logic/Updater.cs`: every start, ask what is newest, then decide (old Shell.cs Gather, Merge, StartNewSetup;
//! research/02 2.3-2.4a).
//!   Merge = 1. the launcher itself (it restarts and carries on), 2. the tools, 3. the game folder built again.

use std::path::Path;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::Duration;

use anyhow::Result;

use crate::build_info;
use crate::cancel::{Cancel, Cancelled};
use crate::game::{self, Game};
use crate::guard::download::{DownloadProgress, Downloader, HttpRequestError};
use crate::guard::instance::{handover, InstanceLock};
use crate::guard::space::{CutOff, NoRelease, NoRoom, NotStarted};
use crate::install::Installer;
use crate::linux_update;
use crate::release::Release;
use crate::startup::StartArgs;
use crate::tools::Tools;
use crate::triforce_context::TriforceContext;

/// What the start page does once the check has answered.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum CheckOutcome {
    /// Update & merge now (a first start with no tools and no game, or --merge / --update).
    Merge,
    /// Home: an update may be offered there (Updater::state).
    Home,
    /// The check failed but there is something to play or build with: Home, offline.
    HomeOffline,
    /// The check failed and there is nothing: the failure screen (Try again).
    Failed,
}

/// The kinds of failure the start page tells apart.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FailureKind {
    /// The player stopped it.
    Cancelled,
    /// The site could not be reached.
    Offline,
    /// No room on the disk.
    NoRoom,
    /// A download stopped.
    CutOff,
    /// A new launcher could not start.
    NotStarted,
    /// No release yet.
    NoRelease,
    /// Anything else.
    Other,
}

/// A failure in the old words: a title and one plain sentence (old Shell.cs Failed).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Failure {
    /// Its kind.
    pub kind: FailureKind,
    /// Its title.
    pub title: String,
    /// Its sentence.
    pub note: String,
}

impl Failure {
    fn new(kind: FailureKind, title: &str, note: String) -> Self {
        Self { kind, title: title.to_string(), note }
    }

    /// The failure an error is (cancelled: the player stopped it).
    pub fn of(e: &anyhow::Error, cancelled: bool) -> Failure {
        // (C#: HttpRequestException, or a TaskCanceledException that is HttpClient's timeout; here both are HttpRequestError)
        let offline = e.downcast_ref::<HttpRequestError>().is_some() || e.downcast_ref::<ureq::Error>().is_some();
        if cancelled {
            return Failure::new(FailureKind::Cancelled, "Stopped", "Nothing was changed.".into());
        }
        if offline {
            return Failure::new(FailureKind::Offline, "The Triforce site could not be reached", "Check your internet connection, then try again.".into());
        }
        let m = e.to_string();
        if e.downcast_ref::<NoRoom>().is_some() {
            Failure::new(FailureKind::NoRoom, "Not enough room on the disk", m)
        } else if e.downcast_ref::<CutOff>().is_some() {
            Failure::new(FailureKind::CutOff, "The download stopped", m)
        } else if e.downcast_ref::<NotStarted>().is_some() {
            Failure::new(FailureKind::NotStarted, "The new launcher could not start", m)
        } else if e.downcast_ref::<NoRelease>().is_some() {
            Failure::new(FailureKind::NoRelease, "There is no Triforce release yet", m)
        } else {
            Failure::new(FailureKind::Other, "Something went wrong", m)
        }
    }
}

/// The name C# gave an error's type, for the log line (e.GetType().Name).
fn type_name(e: &anyhow::Error) -> &'static str {
    if e.downcast_ref::<HttpRequestError>().is_some() || e.downcast_ref::<ureq::Error>().is_some() {
        "HttpRequestException"
    } else if e.downcast_ref::<Cancelled>().is_some() {
        "OperationCanceledException"
    } else if e.downcast_ref::<NoRoom>().is_some() {
        "NoRoomException"
    } else if e.downcast_ref::<CutOff>().is_some() {
        "CutOffException"
    } else if e.downcast_ref::<NotStarted>().is_some() {
        "NotStartedException"
    } else if e.downcast_ref::<NoRelease>().is_some() {
        "NoReleaseException"
    } else if e.downcast_ref::<std::io::Error>().is_some() {
        "IOException"
    } else if e.downcast_ref::<serde_json::Error>().is_some() {
        "JsonException"
    } else {
        "InvalidOperationException"
    }
}

/// What the check decided.
#[derive(Debug, Clone, PartialEq)]
pub struct CheckDecision {
    /// What the start page does.
    pub outcome: CheckOutcome,
    /// The release, when the check answered.
    pub release: Option<Release>,
    /// The failure, when it did not.
    pub failure: Option<Failure>,
}

/// What Home shows about updates (old Shell.Home.cs: setupNewer || toolsNewer || gameBehind).
#[derive(Debug, Clone, PartialEq)]
pub struct UpdateState {
    /// A newer launcher is out.
    pub launcher_newer: bool,
    /// Other tools are out.
    pub tools_newer: bool,
    /// The game was built with other tools than the ones here.
    pub game_behind: bool,
    /// The game folder.
    pub game_folder: Option<String>,
    /// Its version.
    pub game_version: Option<String>,
    /// The tools' version.
    pub tools_version: Option<String>,
    /// The release.
    pub release: Option<Release>,
}

impl UpdateState {
    /// Is there anything to update?
    pub fn any(&self) -> bool {
        self.launcher_newer || self.tools_newer || self.game_behind
    }
}

/// The steps a Merge will take, in order.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MergePlan {
    /// The launcher replaces itself first.
    pub self_update: bool,
    /// The tools come.
    pub tools: bool,
    /// The folder built again, if any.
    pub rebuild_folder: Option<String>,
    /// No game anywhere: the build form.
    pub build_form: bool,
}

/// After the launcher replaced itself: close (the new one is up, or left to itself).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SelfUpdateResult {
    /// The App closes.
    CloseNow,
}

/// The update check and Update & merge.
pub struct Updater {
    ctx: TriforceContext,
    tools: Tools,
    game: Game,
    /// How long a new launcher has to give its sign (old: 30 s).
    pub handover_limit: Duration,
    session_ending: AtomicBool,
}

impl Updater {
    /// The updater of a context.
    pub fn new(ctx: &TriforceContext) -> Self {
        Self { ctx: ctx.clone(), tools: Tools::new(ctx), game: Game::new(ctx), handover_limit: Duration::from_secs(30), session_ending: AtomicBool::new(false) }
    }

    /// Set by the App when the OS is ending the session (a new launcher ended then says nothing about it).
    pub fn set_session_ending(&self, ending: bool) {
        self.session_ending.store(ending, Ordering::SeqCst);
    }

    /// Is the OS ending the session?
    pub fn session_ending(&self) -> bool {
        self.session_ending.load(Ordering::SeqCst)
    }

    /// Ask the release server what is newest (nothing downloaded yet), and log what it said.
    pub fn check(&self, http: &ureq::Agent, cancel: &Cancel) -> Result<Release> {
        let r = Release::latest(&self.ctx, http, cancel)?;
        let t = |b: bool| if b { "True" } else { "False" };
        self.ctx.log().write(&format!(
            "latest release {} (setup {}, tools {}); this launcher {}, tools {}",
            r.tag,
            t(r.setup_url.is_some()),
            t(r.tools_url.is_some()),
            build_info::VERSION,
            self.tools.installed_version().unwrap_or_else(|| "none".into())
        ));
        if self.ctx.settings().setup_skip().as_deref() == Some(r.tag.as_str()) {
            self.ctx.log().write(&format!("launcher {} is not fetched: it could not start on this PC (SetupSkip)", r.tag));
        }
        Ok(r)
    }

    fn has_game(&self) -> bool {
        self.game.current().is_some()
    }

    /// What the start does with the check's answer (old Shell.cs Gather): with nothing to play yet the tools come straight
    /// away; --merge carries on; else Home. A failure shows Home all the same when there is something to play or tools to
    /// build with.
    pub fn decide(&self, args: &StartArgs, release: Option<Release>, error: Option<&anyhow::Error>, cancelled: bool) -> CheckDecision {
        if let (Some(release), None) = (&release, error) {
            let tools_here = self.tools.installed_version().is_some() || !self.ctx.is_windows();
            let outcome = if !tools_here && !self.has_game() || args.merge { CheckOutcome::Merge } else { CheckOutcome::Home };
            return CheckDecision { outcome, release: Some(release.clone()), failure: None };
        }
        let none = anyhow::anyhow!("no answer");
        let e = error.unwrap_or(&none);
        self.ctx.log().write(&format!("update check failed: {}: {}", type_name(e), e));
        if !cancelled && (self.tools.installed_version().is_some() || self.has_game()) {
            return CheckDecision { outcome: CheckOutcome::HomeOffline, release: None, failure: Some(Failure::of(e, false)) };
        }
        CheckDecision { outcome: CheckOutcome::Failed, release: None, failure: Some(Failure::of(e, cancelled)) }
    }

    /// Is the release's launcher one to replace this one with? Not a dev build, not the same tag (plain string inequality: any
    /// other tag counts, even an older one), not one that could not start here (SetupSkip). Windows only: on Linux the launcher
    /// comes with the AppImage (linux_update).
    pub fn launcher_newer(&self, r: &Release) -> bool {
        self.ctx.is_windows()
            && !build_info::is_dev()
            && r.tag != build_info::VERSION
            && r.setup_url.is_some()
            && self.ctx.settings().setup_skip().as_deref() != Some(r.tag.as_str())
    }

    /// Are the release's tools other than the ones here (Linux: is its builder newer)?
    pub fn tools_newer(&self, r: &Release) -> bool {
        let installed = self.tools.installed_version();
        if self.ctx.is_windows() {
            installed.as_deref() != Some(r.tag.as_str())
        } else {
            linux_update::builder_newer(Some(&r.tag), installed.as_deref())
        }
    }

    /// The game is behind the tools: built with other tools than the ones here.
    pub fn game_behind(&self, folder: &Path) -> bool {
        let installed = self.tools.installed_version();
        self.game.find_exe(Some(folder)).is_some() && game::built_version(folder) != installed && installed.is_some()
    }

    /// What Home shows about updates.
    pub fn state(&self, r: Option<&Release>) -> UpdateState {
        let folder = self.game.current();
        UpdateState {
            launcher_newer: r.is_some_and(|r| self.launcher_newer(r)),
            tools_newer: r.is_some_and(|r| self.tools_newer(r)),
            game_behind: folder.as_deref().is_some_and(|f| self.game_behind(f)),
            game_folder: folder.as_ref().map(|f| f.to_string_lossy().into_owned()),
            game_version: folder.as_deref().and_then(game::built_version),
            tools_version: self.tools.installed_version(),
            release: r.cloned(),
        }
    }

    fn folder_of(&self, args: &StartArgs) -> Option<String> {
        args.update_folder.clone().or_else(|| self.ctx.settings().game_folder())
    }

    /// The steps of Update & merge for these arguments (old Shell.cs Merge): the launcher when not just relaunched and a newer
    /// one is out; the tools when theirs is another tag; then the folder the game's offer named (else the one built last) built
    /// again when its version is not the tools' (re-asked after the tools step: rebuild_folder_now).
    pub fn plan(&self, args: &StartArgs, r: &Release) -> MergePlan {
        let self_update = !args.relaunched && self.launcher_newer(r);
        let tools = self.ctx.is_windows() && self.tools.installed_version().as_deref() != Some(r.tag.as_str());
        let folder = self.rebuild_folder_now(args);
        let named = self.folder_of(args);
        let build_form = folder.is_none() && self.game.find_exe(named.as_deref().map(Path::new)).is_none();
        MergePlan { self_update, tools, rebuild_folder: folder, build_form }
    }

    /// Merge step 3: the folder to build again now (it has a game, its version is not the tools', and there are tools), or None.
    pub fn rebuild_folder_now(&self, args: &StartArgs) -> Option<String> {
        let folder = self.folder_of(args)?;
        let f = Path::new(&folder);
        let behind = self.game.find_exe(Some(f)).is_some() && game::built_version(f) != self.tools.installed_version() && self.tools.find().is_some();
        behind.then_some(folder)
    }

    /// Merge step 1, the launcher itself (research/02 2.4a): the release's TriforceSetup.exe downloaded to
    /// <install>\TriforceSetup.new.exe (checked against the listed size only), swapped in under the running one's name (this one
    /// runs on as TriforceSetup.old.exe), started with the same arguments plus --relaunched (and --merge), and watched for 30 s:
    ///   Up or Unclear: CloseNow (the App closes; the new one carries on with the merge).
    ///   Failed (it ended with an error before its sign): the lock taken again, the old exe put back under the name,
    ///   SetupSkip=tag, and NotStarted: the App shows its window again with that sentence.
    /// hide: called when the new one has been started (the App hides its window while it waits). Blocks: run it on a worker.
    #[allow(clippy::too_many_arguments)]
    pub fn self_update(
        &self,
        http: &ureq::Agent,
        r: &Release,
        args: &StartArgs,
        held: Option<&InstanceLock>,
        progress: Option<&dyn Fn(DownloadProgress)>,
        hide: Option<&dyn Fn()>,
        cancel: &Cancel,
    ) -> Result<SelfUpdateResult> {
        let Some(url) = &r.setup_url else {
            anyhow::bail!("The release {} has no {}.", r.tag, build_info::SETUP_ASSET);
        };
        let dir = self.ctx.installed_dir().unwrap_or_else(|| self.ctx.self_dir());
        let fresh = dir.join("TriforceSetup.new.exe");
        let self_path = dir.join(build_info::SETUP_ASSET);
        let old = dir.join("TriforceSetup.old.exe");
        self.ctx.require(&fresh)?;
        Downloader::new(&self.ctx).to_file(http, url, &fresh, r.setup_size, progress, cancel, 0)?;
        handover::swap(&fresh, &self_path, &old)?;
        self.ctx.log().write(&format!("launcher updated to {}, restarting", r.tag));
        let next = StartArgs { merge: true, ..args.clone() };
        let start_args = next.pass_on(true);

        let up = handover::expect(&dir, self.ctx.test_root());
        let mut why = String::new();
        if let Some(h) = held {
            h.release(); // (the launcher started here takes this install over: it must find the folder free)
        }
        let outcome = match Installer::start(&self_path, &start_args) {
            Err(e) => {
                why = e.to_string();
                handover::Outcome::Failed
            }
            Ok(mut started) => {
                let Some(up) = &up else {
                    return Ok(SelfUpdateResult::CloseNow); // (no sign can be waited for here: started and left to itself)
                };
                if let Some(hide) = hide {
                    hide();
                }
                let outcome = handover::watch(&mut started, Some(up), self.handover_limit);
                if outcome == handover::Outcome::Failed {
                    if let Ok(Some(status)) = started.try_wait() {
                        why = format!("it ended at once, with exit code 0x{:08X}", status.code().unwrap_or(0) as u32);
                    }
                }
                outcome
            }
        };
        #[cfg_attr(not(windows), allow(clippy::drop_non_drop))] // (Windows: the event handle closes here; Linux has none)
        drop(up);
        self.ctx.log().write(&format!(
            "launcher {} after the restart: {}",
            r.tag,
            match outcome {
                handover::Outcome::Up => "its window is up".to_string(),
                handover::Outcome::Failed => format!("it did not start ({why})"),
                handover::Outcome::Unclear => "no sign of its window, left to itself".to_string(),
            }
        ));
        // (when the OS ends the session the new launcher is ended like everything else, which says nothing about it. And when
        // another launcher has the folder by now, the new one started after all: the player started it again)
        if outcome != handover::Outcome::Failed || self.session_ending() || held.is_some_and(|h| !h.take_again()) {
            return Ok(SelfUpdateResult::CloseNow);
        }
        let back = handover::restore(self.ctx.platform().as_ref(), &old, &self_path, 20);
        let v = build_info::VERSION;
        self.ctx.log().write(&if back {
            format!("launcher {v} is back under its name, and {} will not be fetched again", r.tag)
        } else {
            format!("launcher {v} could not be put back under its name")
        });
        if back {
            if let Err(e) = self.ctx.settings().set_setup_skip(Some(&r.tag)) {
                self.ctx.log().write(&format!("SetupSkip could not be written: {e}"));
            }
        }
        Err(NotStarted(if back {
            format!("Triforce {} could not start on this PC ({why}), so {v} is back in its place. Try again goes on with this one.", r.tag)
        } else {
            format!(
                "Triforce {} could not start on this PC ({why}), and {v} could not be put back in its place. Keep this window open and download Triforce again from {}.",
                r.tag,
                build_info::HOME
            )
        })
        .into())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn failures() {
        let offline: anyhow::Error = HttpRequestError { status: None, message: "x".into() }.into();
        assert_eq!(Failure::of(&offline, false).kind, FailureKind::Offline);
        assert_eq!(Failure::of(&offline, true).kind, FailureKind::Cancelled);
        let room: anyhow::Error = NoRoom("no room".into()).into();
        let f = Failure::of(&room, false);
        assert_eq!((f.kind, f.title.as_str(), f.note.as_str()), (FailureKind::NoRoom, "Not enough room on the disk", "no room"));
        assert_eq!(Failure::of(&NoRelease.into(), false).kind, FailureKind::NoRelease);
        assert_eq!(Failure::of(&anyhow::anyhow!("odd"), false).kind, FailureKind::Other);
        assert_eq!(type_name(&offline), "HttpRequestException");
    }
}
