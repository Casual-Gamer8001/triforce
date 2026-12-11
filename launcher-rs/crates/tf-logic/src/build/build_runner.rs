//! Ports `launcher/Logic/Build/BuildRunner.cs`: nx2/make_game.py as a child process (old Setup.cs Runner, Shell.cs
//! Run/Line/Ended; hookshot_builder.py start_make/on_exit):
//!   `<python> -I <tools>\nx2\make_game.py <args>`   cwd `<tools>`, stdout+stderr UTF-8, normal priority (below normal on
//!                                                  Windows only with HOOKSHOT_LOW_PRIORITY=1)
//!   env: PYTHONIOENCODING=utf-8, HOOKSHOT_BUILDER_EXE (written into the game folder's builder= line), HOOKSHOT_NGX_SDK when
//!        DLSS is on, EMSDK / RX_CPM / WGPU_NATIVE / HOOKSHOT_MINGW for tool folders that exist (Windows); Linux: DLSS on drops
//!        HOOKSHOT_VK_PREBUILT (the Vulkan back end is compiled with NGX), DLSS off drops HOOKSHOT_NGX_SDK;
//!        HOOKSHOT_NATIVE_TOOL = triforce-tool beside the launcher's exe when it is there and the variable is not set already
//!        (a set one, "0" included, is passed through unchanged)
//! Success is the @@done line (and the game's program in that folder), never the exit code alone. Stop kills the whole tree.

use std::fs::File;
use std::io::{BufRead, BufReader, Read, Write};
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, MutexGuard};
use std::time::{Duration, Instant};

use anyhow::{bail, Result};

use crate::build::build_protocol::{BuildEvent, BuildTracker, OrderedSeconds, TimesLine};
use crate::build::build_times::{build_clock, build_estimator, BuildEstimate, BuildHistory};
use crate::cancel::Cancel;
use crate::game::Game;
use crate::game_intake::GameSource;
use crate::gpu::{gpus, Dlss};
use crate::languages;
use crate::mods::mod_manager::ModManager;
use crate::paths;
use crate::tools::{ToolSet, Tools};
use crate::triforce_context::TriforceContext;

/// What to build: a new game folder from a source, or an existing folder again (an update, a mods rebuild).
#[derive(Debug, Clone, PartialEq)]
pub struct BuildRequest {
    /// The game files (a new build).
    pub source: Option<GameSource>,
    /// The game folder to build (a new build).
    pub out_folder: Option<PathBuf>,
    /// A language code (languages); an update keeps the folder's own (make_game reads its language.txt).
    pub language: String,
    /// The folder to build again (an update).
    pub update_folder: Option<PathBuf>,
    /// NVIDIA DLSS: None decides as the old Setup did (the setting, or a folder built with it, Dlss::for_build).
    pub dlss: Option<bool>,
    /// Linux "Prepare shaders now" (unticked: --no-prepare-shaders). Windows always prepares them.
    pub prepare_shaders: bool,
    /// More arguments for make_game.py.
    pub extra_args: Vec<String>,
    /// ((Triforce, 12-06) the VR tab) Another source tree's make_game.py, run from that folder with the installed tools'
    /// Python, compiler and libraries (None: the tools' own).
    pub source_root: Option<PathBuf>,
    /// Its own work folder: make_game's --work, and where this build's log and times are kept (None: the PC's build folder).
    pub work_folder: Option<PathBuf>,
    /// A build of another version beside the main game (the VR tab's): when it ends well nothing of the main game's is
    /// touched (GameFolder, the mods' mark, the shell icons, the menu entry); only the notification.
    pub side: bool,
}

impl Default for BuildRequest {
    fn default() -> Self {
        Self {
            source: None,
            out_folder: None,
            language: "en-US".into(),
            update_folder: None,
            dlss: None,
            prepare_shaders: true,
            extra_args: Vec::new(),
            source_root: None,
            work_folder: None,
            side: false,
        }
    }
}

impl BuildRequest {
    /// A new game folder from a source.
    pub fn new(source: GameSource, out_folder: &Path, language: &str) -> Self {
        Self { source: Some(source), out_folder: Some(out_folder.to_path_buf()), language: language.to_string(), ..Default::default() }
    }

    /// An existing folder built again.
    pub fn update(folder: &Path) -> Self {
        Self { update_folder: Some(folder.to_path_buf()), ..Default::default() }
    }

    /// Is it an update?
    pub fn is_update(&self) -> bool {
        self.update_folder.is_some()
    }
}

/// How a build ended.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct BuildResult {
    /// It ended well (@@done and a game in that folder).
    pub success: bool,
    /// It was stopped.
    pub cancelled: bool,
    /// The game folder @@done named.
    pub folder: Option<String>,
    /// Why it stopped, in one sentence: @@error's text, or the runner's own.
    pub failure: Option<String>,
    /// make_game's exit code.
    pub exit_code: Option<i32>,
    /// How long it ran.
    pub elapsed: Duration,
    /// The stage it was in when it stopped.
    pub stopped_at: Option<String>,
    /// "make_game.py <args> (tools <root>)" for the log and the report.
    pub command_line: Option<String>,
    /// The folder it built (or would have).
    pub out_folder: Option<String>,
    /// The @@times line.
    pub times: Option<TimesLine>,
    /// The shaders were left to the game's first start (the line that said so).
    pub shaders_not_prepared: Option<String>,
    /// The build's own log (launcher-build.log), when it could be written.
    pub log_file: Option<PathBuf>,
}

/// A listener of every line make_game prints.
pub type LineHandler = Arc<dyn Fn(&str) + Send + Sync>;
/// A listener of every line as a typed event.
pub type EventHandler = Arc<dyn Fn(&BuildEvent) + Send + Sync>;
/// A listener of stage changes: (the stage that ended, the one that began).
pub type StageChangedHandler = Arc<dyn Fn(Option<&str>, &str) + Send + Sync>;

/// make_game.py's arguments for a request (old Shell.cs StartBuild/Run): the source, --out, --language; or --update;
/// --no-prepare-shaders (Linux, unticked); --fetch-ngx-sdk --accept-nvidia-license with DLSS; --fsr unless --fsr/--no-fsr is
/// there (Windows: FSR 4 in every build); in a test run --work <root>\build.
pub fn arguments(ctx: &TriforceContext, r: &BuildRequest, dlss: bool) -> Result<Vec<String>> {
    let mut a: Vec<String> = Vec::new();
    if let Some(u) = &r.update_folder {
        a.extend(["--update".to_string(), u.to_string_lossy().into_owned()]);
    } else {
        let (Some(source), Some(out)) = (&r.source, &r.out_folder) else { bail!("A new build needs the game files and a folder.") };
        a.extend(source.args());
        let code = languages::find(Some(&r.language)).map(|l| l.code).unwrap_or("en-US");
        a.extend(["--out".to_string(), out.to_string_lossy().into_owned(), "--language".to_string(), code.to_string()]);
    }
    a.extend(r.extra_args.iter().cloned());
    let has = |a: &[String], s: &str| a.iter().any(|x| x == s);
    if !r.prepare_shaders && !ctx.is_windows() && !has(&a, "--no-prepare-shaders") {
        a.push("--no-prepare-shaders".into());
    }
    if dlss && !has(&a, "--fetch-ngx-sdk") {
        a.extend(["--fetch-ngx-sdk".to_string(), "--accept-nvidia-license".to_string()]);
    }
    // (11-15: AMD FSR 4 in every build: its code built in and AMD's two signed libraries fetched beside the game: make_game --fsr)
    if ctx.is_windows() && !has(&a, "--fsr") && !has(&a, "--no-fsr") {
        a.push("--fsr".into());
    }
    // (a test run works in its own build folder, the one its uninstall removes. Left to itself make_game.py works in the PC's
    // real one and begins by stopping whatever build runs there)
    if let Some(w) = &r.work_folder {
        if !has(&a, "--work") {
            a.extend(["--work".to_string(), w.to_string_lossy().into_owned()]);
        }
    }
    if let Some(root) = ctx.test_root() {
        if !has(&a, "--work") {
            a.extend(["--work".to_string(), root.join("build").to_string_lossy().into_owned()]);
        }
    }
    Ok(a)
}

/// The process: python -I make_game.py args, in the tools folder, with the build's environment (stdin, stdout and stderr
/// piped; no window on Windows).
pub fn start_info(ctx: &TriforceContext, tools: &ToolSet, args: &[String], ngx_sdk: Option<&Path>, dlss: bool) -> Command {
    start_info_from(ctx, tools, None, args, ngx_sdk, dlss)
}

/// ((Triforce, 12-06) the VR tab) start_info for another source tree: its make_game.py, in its folder; the Python and the
/// compiler and libraries (llvm-mingw, cpm, wgpu-native) still the installed tools'.
pub fn start_info_from(ctx: &TriforceContext, tools: &ToolSet, source: Option<&Path>, args: &[String], ngx_sdk: Option<&Path>, dlss: bool) -> Command {
    let mut si = Command::new(&tools.python);
    let root = source.unwrap_or(&tools.root);
    si.current_dir(root).stdin(Stdio::piped()).stdout(Stdio::piped()).stderr(Stdio::piped());
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        si.creation_flags(crate::platform::windows_platform::CREATE_NO_WINDOW);
    }
    si.arg("-I").arg(root.join("nx2").join("make_game.py"));
    si.args(args);
    si.env("PYTHONIOENCODING", "utf-8");
    // (written into the game folder: the game starts the launcher again from here to update, host/hos_update.c)
    if ctx.is_windows() || std::env::var_os("HOOKSHOT_BUILDER_EXE").is_none_or(|v| v.is_empty()) {
        si.env("HOOKSHOT_BUILDER_EXE", ctx.builder_exe());
    }
    if let (true, Some(n)) = (dlss, ngx_sdk) {
        si.env("HOOKSHOT_NGX_SDK", n);
    }
    if ctx.is_windows() {
        for (name, folder) in [("EMSDK", "emsdk"), ("RX_CPM", "cpm"), ("WGPU_NATIVE", "wgpu-native"), ("HOOKSHOT_MINGW", "llvm-mingw")] {
            let path = tools.root.join(folder);
            if path.is_dir() {
                si.env(name, path);
            }
        }
    } else if dlss {
        si.env_remove("HOOKSHOT_VK_PREBUILT"); // (build.py compiles hookshot_vk.so with NGX)
    } else {
        si.env_remove("HOOKSHOT_NGX_SDK"); // (one set in the shell is not passed on when unticked)
    }
    // (Triforce, 12-05) the romfs folder mirrored by triforce-tool on every thread: nx2/make_game.py native_tool;
    // docs/rust-launcher.md S2
    match ctx.env(NATIVE_TOOL_VAR) {
        Some(set) => {
            si.env(NATIVE_TOOL_VAR, set);
        }
        None => {
            if let Some(tool) = native_tool(ctx) {
                si.env(NATIVE_TOOL_VAR, tool);
            }
        }
    }
    si
}

/// The variable that names triforce-tool to make_game.py.
pub const NATIVE_TOOL_VAR: &str = "HOOKSHOT_NATIVE_TOOL";

/// triforce-tool beside the launcher's own exe (triforce-tool.exe on Windows), when it is there.
pub fn native_tool(ctx: &TriforceContext) -> Option<PathBuf> {
    let tool = ctx.self_dir().join(if ctx.is_windows() { "triforce-tool.exe" } else { "triforce-tool" });
    tool.is_file().then_some(tool)
}

/// Reads a child's output line by line as .NET's ReadLine did: UTF-8 with bad bytes replaced, "\n", "\r\n" or "\r" ending a
/// line, the last line without an end given too.
pub fn read_lines(reader: impl Read, mut each: impl FnMut(String)) {
    let mut r = BufReader::new(reader);
    let mut buf: Vec<u8> = Vec::new();
    let mut cr = false;
    loop {
        let chunk = match r.fill_buf() {
            Ok([]) => break,
            Ok(c) => c,
            Err(e) if e.kind() == std::io::ErrorKind::Interrupted => continue,
            Err(_) => break,
        };
        let n = chunk.len();
        for &b in chunk {
            if cr {
                cr = false;
                if b == b'\n' {
                    continue;
                }
            }
            match b {
                b'\n' => each(String::from_utf8_lossy(&std::mem::take(&mut buf)).into_owned()),
                b'\r' => {
                    each(String::from_utf8_lossy(&std::mem::take(&mut buf)).into_owned());
                    cr = true;
                }
                _ => buf.push(b),
            }
        }
        r.consume(n);
    }
    if !buf.is_empty() {
        each(String::from_utf8_lossy(&buf).into_owned());
    }
}

struct Details {
    text: String,
    lines: usize,
}

struct State {
    tracker: BuildTracker,
    estimate: Option<BuildEstimate>,
    details: Details,
    log: Option<File>,
}

struct Shared {
    ctx: TriforceContext,
    process: Mutex<Option<Child>>,
    cancelled: AtomicBool,
    state: Mutex<State>,
    line: Mutex<Vec<LineHandler>>,
    event: Mutex<Vec<EventHandler>>,
    stage_changed: Mutex<Vec<StageChangedHandler>>,
}

/// Runs make_game.py and follows it. Clone it to stop it from another thread (the clones are the same runner).
#[derive(Clone)]
pub struct BuildRunner(Arc<Shared>);

fn lock<T>(m: &Mutex<T>) -> MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|p| p.into_inner())
}

impl BuildRunner {
    /// A runner for a context.
    pub fn new(ctx: &TriforceContext) -> Self {
        Self(Arc::new(Shared {
            ctx: ctx.clone(),
            process: Mutex::new(None),
            cancelled: AtomicBool::new(false),
            state: Mutex::new(State { tracker: BuildTracker::new(None), estimate: None, details: Details { text: String::new(), lines: 0 }, log: None }),
            line: Mutex::new(Vec::new()),
            event: Mutex::new(Vec::new()),
            stage_changed: Mutex::new(Vec::new()),
        }))
    }

    /// Line += handler: every line make_game prints, as it comes (stdout and stderr; called on the reading threads).
    pub fn on_line(&self, h: LineHandler) {
        lock(&self.0.line).push(h);
    }

    /// Event += handler: every line as a typed event.
    pub fn on_event(&self, h: EventHandler) {
        lock(&self.0.event).push(h);
    }

    /// StageChanged += handler: a stage began (the one before ended): the App moves its rows and plays the step sound.
    pub fn on_stage_changed(&self, h: StageChangedHandler) {
        lock(&self.0.stage_changed).push(h);
    }

    /// Runs f with the build's state while it runs (the tracker: stage, progress, eta...), under the runner's lock: keep f short.
    pub fn with_tracker<R>(&self, f: impl FnOnce(&mut BuildTracker) -> R) -> R {
        f(&mut lock(&self.0.state).tracker)
    }

    /// The time estimate this build started with (build_estimator), for build_clock::remaining.
    pub fn estimate(&self) -> Option<BuildEstimate> {
        lock(&self.0.state).estimate.clone()
    }

    /// The time left now (build_clock::remaining with this build's estimate and tracker); None before a build began.
    pub fn remaining(&self) -> Option<Duration> {
        let mut s = lock(&self.0.state);
        let st = &mut *s;
        let e = st.estimate.as_ref()?;
        Some(build_clock::remaining(e, &mut st.tracker))
    }

    /// Is make_game running?
    pub fn running(&self) -> bool {
        lock(&self.0.process).as_mut().is_some_and(|p| matches!(p.try_wait(), Ok(None)))
    }

    /// All the lines so far but @@progress (the details drawer; the report's "build's last lines"). Cut in half past 4000
    /// lines, as the old details box was.
    pub fn details(&self) -> String {
        lock(&self.0.state).details.text.clone()
    }

    /// Every line of the build, @@progress too, in <work>\launcher-build.log (the one before as launcher-build.old.log): the
    /// build's own words kept for a bug report.
    pub fn log_file(&self) -> PathBuf {
        self.0.ctx.work_folder().join("launcher-build.log")
    }

    fn take(&self, l: &str) {
        // ((Triforce, 11-26) a line that cannot be read, or a handler that throws, is logged: thrown in stderr's reader it
        // ended the launcher, and in stdout's it was taken for a build that could not start while the build ran on unseen)
        let r = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| self.take_one(l)));
        if let Err(p) = r {
            let msg = p.downcast_ref::<&str>().map(|s| s.to_string()).or_else(|| p.downcast_ref::<String>().cloned()).unwrap_or_default();
            let cut: String = l.chars().take(200).collect();
            self.0.ctx.log().write(&format!("build: a line of its output was not taken (panic: {msg}): {cut}"));
        }
    }

    fn take_one(&self, l: &str) {
        let (e, was) = {
            let mut s = lock(&self.0.state);
            if let Some(f) = s.log.as_mut() {
                let _ = f.write_all(format!("{l}{}", paths::NEWLINE).as_bytes());
            }
            let was = s.tracker.stage.clone();
            let e = s.tracker.feed(l);
            if !l.starts_with("@@progress") {
                let d = &mut s.details;
                d.text.push_str(l);
                d.text.push('\n');
                d.lines += 1;
                if d.lines > 4000 {
                    let mut half = d.text.len() / 2;
                    while !d.text.is_char_boundary(half) {
                        half += 1;
                    }
                    d.text.drain(..half);
                    d.lines = d.text.matches('\n').count();
                }
            }
            (e, was)
        };
        if let BuildEvent::Stage { id, .. } = &e {
            for h in lock(&self.0.stage_changed).clone() {
                h(was.as_deref(), id);
            }
        }
        for h in lock(&self.0.event).clone() {
            h(&e);
        }
        for h in lock(&self.0.line).clone() {
            h(l);
        }
    }

    /// Runs the build to its end (blocking; run it on a thread of its own). Never fails for the build's own failures: the
    /// result says what happened. The cancel stops it as stop() does.
    pub fn run(&self, request: &BuildRequest, cancel: &Cancel) -> BuildResult {
        let ctx = &self.0.ctx;
        let sw = Instant::now();
        let Some(tools) = Tools::new(ctx).find() else {
            return BuildResult { failure: Some("The Triforce tools are not here: start Triforce again to download them.".into()), elapsed: sw.elapsed(), ..Default::default() };
        };
        // (a test run builds and updates game folders only inside its own folder)
        let target = request.update_folder.clone().or_else(|| request.out_folder.clone());
        if let Some(t) = &target {
            if !ctx.allowed(t) {
                return BuildResult { failure: Some(ctx.test_only()), elapsed: sw.elapsed(), out_folder: Some(t.to_string_lossy().into_owned()), ..Default::default() };
            }
        }
        let target = target.map(|t| t.to_string_lossy().into_owned());
        let dlss = request.dlss.unwrap_or_else(|| Dlss::new(ctx).for_build(request.update_folder.as_deref()));
        let args = match arguments(ctx, request, dlss) {
            Ok(a) => a,
            Err(e) => return BuildResult { failure: Some(e.to_string()), elapsed: sw.elapsed(), out_folder: target, ..Default::default() },
        };
        let line = match &request.source_root {
            Some(src) => format!("make_game.py {} (source {}, tools {})", args.join(" "), src.display(), tools.root.display()),
            None => format!("make_game.py {} (tools {})", args.join(" "), tools.root.display()),
        };
        ctx.log().write(&format!("build: {line}"));
        let work = request.work_folder.clone().unwrap_or_else(|| ctx.work_folder());
        let history = BuildHistory::load(&work);
        let threads = std::thread::available_parallelism().map(|n| n.get()).unwrap_or(1);
        let estimate = build_estimator::estimate(&history, request.is_update(), threads, gpus::main().map(|g| g.vendor), ctx.is_windows() || request.prepare_shaders);
        self.0.cancelled.store(false, Ordering::SeqCst);
        {
            let mut s = lock(&self.0.state);
            s.estimate = Some(estimate);
            s.tracker = BuildTracker::new(None);
            s.details = Details { text: String::new(), lines: 0 };
            s.log = None;
        }

        let log_file = work.join("launcher-build.log");
        let log = (|| -> Result<File> {
            std::fs::create_dir_all(&work)?;
            if log_file.is_file() {
                paths::move_over(&log_file, &work.join("launcher-build.old.log"))?;
            }
            let mut f = File::create(&log_file)?;
            f.write_all(format!("# {}  {}{}", chrono::Local::now().format("%Y-%m-%d %H:%M:%S"), line, paths::NEWLINE).as_bytes())?;
            Ok(f)
        })()
        .ok();
        let had_log = log.is_some();
        lock(&self.0.state).log = log;

        let mut code: Option<i32> = None;
        let mut failure: Option<String> = None;
        let started = (|| -> Result<()> {
            let mut si = start_info_from(ctx, &tools, request.source_root.as_deref(), &args, Some(&ctx.ngx_sdk_folder()), dlss);
            let mut p = ctx.platform().start_tree(&mut si)?;
            // (Triforce, 11-22, the performance audit's OS-57, after Source A's) The build tools run at normal priority; below
            // normal, as every build was before, only with HOOKSHOT_LOW_PRIORITY=1. Source A's reason, a report it did not
            // measure: below normal, Windows kept the steps that are one process (the read, the lift) on a hybrid Intel CPU's
            // efficiency cores while the performance cores idled.
            if std::env::var("HOOKSHOT_LOW_PRIORITY").as_deref() == Ok("1") && ctx.is_windows() {
                below_normal(&p);
            }
            drop(p.stdin.take());
            let out = p.stdout.take();
            let err = p.stderr.take();
            *lock(&self.0.process) = Some(p);
            let reader = err.map(|err| {
                let me = self.clone();
                std::thread::spawn(move || read_lines(err, |l| me.take(&l)))
            });
            {
                let me = self.clone();
                let _stop = cancel.register(move || me.stop());
                if let Some(out) = out {
                    read_lines(out, |l| self.take(&l));
                }
                loop {
                    {
                        let mut g = lock(&self.0.process);
                        match g.as_mut().map(|p| p.try_wait()) {
                            Some(Ok(Some(status))) => {
                                code = status.code();
                                break;
                            }
                            Some(Ok(None)) => {}
                            Some(Err(e)) => return Err(e.into()),
                            None => break,
                        }
                    }
                    std::thread::sleep(Duration::from_millis(20));
                }
                // (the stderr reader drains)
                if let Some(r) = reader {
                    let _ = r.join();
                }
            }
            Ok(())
        })();
        if let Err(e) = started {
            failure = Some(format!("The build tools could not start: {e}"));
        }
        *lock(&self.0.process) = None;
        let (done, stage, times, not_prepared, error) = {
            let mut s = lock(&self.0.state);
            s.log = None;
            s.tracker.end();
            let t = &s.tracker;
            (t.done_folder.clone(), t.stage.clone(), t.times, t.not_prepared.clone(), t.error.clone())
        };
        let elapsed = sw.elapsed();
        let cancelled = self.0.cancelled.load(Ordering::SeqCst);

        let done = done.filter(|d| !d.is_empty());
        let ok = failure.is_none() && !cancelled && done.as_ref().is_some_and(|d| Game::new(ctx).find_exe(Some(Path::new(d))).is_some());
        if !ok && failure.is_none() {
            failure = Some(if cancelled {
                "cancelled".into()
            } else if let Some(d) = &done {
                format!("The build said it finished, but there is no game in {d}.")
            } else if code == Some(0) {
                "The build stopped.".into()
            } else {
                error.unwrap_or_else(|| "The build tools stopped without saying why. See the details.".into())
            });
        }
        let result = BuildResult {
            success: ok,
            cancelled,
            folder: if ok { done.clone() } else { None },
            failure: if ok { None } else { failure.clone() },
            exit_code: code,
            elapsed,
            stopped_at: if ok { None } else { stage },
            command_line: Some(line),
            out_folder: target,
            times,
            shaders_not_prepared: not_prepared,
            log_file: if had_log { Some(log_file) } else { None },
        };
        let said = if ok { format!("done, {}", done.as_deref().unwrap_or("")) } else { failure.unwrap_or_default() };
        ctx.log().write(&format!("build ended: {} after {}", said, build_clock::span(elapsed)));
        if ok {
            if let Some(d) = &done {
                if request.side {
                    // ((Triforce, 12-06) another version's folder: the main game's settings and marks stay as they are)
                    let st = lock(&self.0.state).tracker.stage_seconds.clone();
                    if !st.is_empty() {
                        BuildHistory::record_stages(&work, if request.is_update() { "update" } else { "build" }, &st);
                    }
                    ctx.platform().notify("Your game is ready", "Triforce built it. Press Play.");
                } else {
                    self.finished(d, request);
                }
            }
        }
        result
    }

    /// A build that ended well (old Shell.cs Ended): GameFolder = the @@done folder, the mods' code marked as built, the stage
    /// times kept, Linux's menu entry written, and a notification (the App shows it when its window is not in front).
    fn finished(&self, folder: &str, request: &BuildRequest) {
        let ctx = &self.0.ctx;
        if let Err(e) = ctx.settings().set_game_folder(Some(folder)) {
            ctx.log().write(&format!("settings: GameFolder could not be kept: {e}"));
        }
        if request.is_update() {
            crate::shell_icons::after_update_build(ctx); // ((Triforce, 12-05) the game's exe has its release's crest)
        }
        if let Err(e) = ModManager::new(ctx).mark_built(Path::new(folder)) {
            ctx.log().write(&format!("mods: the build's mark could not be kept: {e}"));
        }
        let stages: Option<OrderedSeconds> = {
            let s = lock(&self.0.state);
            if !s.tracker.stage_seconds.is_empty() {
                Some(s.tracker.stage_seconds.clone())
            } else {
                s.tracker.reported_steps.clone()
            }
        };
        if let Some(st) = stages.filter(|s| !s.is_empty()) {
            BuildHistory::record_stages(&ctx.work_folder(), if request.is_update() { "update" } else { "build" }, &st);
        }
        if !ctx.is_windows() {
            let crest = Tools::new(ctx).find().map(|t| t.root.join("assets").join("triforce.png"));
            if let Err(e) = Game::new(ctx).add_to_menu(Path::new(folder), crest.as_deref()) {
                ctx.log().write(&format!("menu entry: {e}"));
            }
        }
        ctx.platform().notify("Your game is ready", if request.is_update() { "The update is done. Press Play." } else { "Triforce built your game. Press Play." });
    }

    /// Stop: the whole tree killed (taskkill /T /F; Linux the process group), waiting up to 5 s. The result says "cancelled".
    /// What is done is kept: a new build into the same folder reuses the unpacked game files, the translation and the objects.
    pub fn stop(&self) {
        self.0.cancelled.store(true, Ordering::SeqCst);
        let mut g = lock(&self.0.process);
        if let Some(p) = g.as_mut() {
            self.0.ctx.platform().kill_tree(p);
        }
    }
}

#[cfg(windows)]
fn below_normal(p: &Child) {
    use std::os::windows::io::AsRawHandle;
    use windows_sys::Win32::System::Threading::{SetPriorityClass, BELOW_NORMAL_PRIORITY_CLASS};
    // SAFETY: the child's own process handle, open while `p` lives.
    unsafe {
        SetPriorityClass(p.as_raw_handle() as _, BELOW_NORMAL_PRIORITY_CLASS);
    }
}

#[cfg(not(windows))]
fn below_normal(_p: &Child) {}

#[cfg(test)]
mod tests {
    use super::*;

    fn native_tool_env(present: bool, set: Option<&str>) -> Option<Option<String>> {
        let root = std::env::temp_dir().join(format!("tf-native-{}", uuid::Uuid::new_v4().simple()));
        std::fs::create_dir_all(&root).unwrap();
        let mut env = crate::platform::platform_base::EnvOverrides::new();
        env.insert("TRIFORCE_TEST_ROOT".into(), Some(root.to_string_lossy().into_owned()));
        env.insert(NATIVE_TOOL_VAR.into(), set.map(str::to_string));
        let ctx = TriforceContext::create(Some(env), Some(&root.join("TriforceSetup.exe")));
        let tool = root.join(if ctx.is_windows() { "triforce-tool.exe" } else { "triforce-tool" });
        if present {
            std::fs::write(&tool, b"").unwrap();
        }
        let tools = ToolSet { root: root.join("tools"), python: PathBuf::from("python") };
        let si = start_info(&ctx, &tools, &[], None, false);
        let got = si.get_envs().find(|(k, _)| *k == std::ffi::OsStr::new(NATIVE_TOOL_VAR)).map(|(_, v)| v.map(|v| v.to_string_lossy().into_owned()));
        let _ = std::fs::remove_dir_all(&root);
        if present && set.is_none() {
            assert_eq!(got, Some(Some(tool.to_string_lossy().into_owned())));
        }
        got
    }

    #[test]
    fn native_tool_beside_the_launcher() {
        // (there: named; not there: not named; one set already, "0" too: passed through as it is)
        assert!(native_tool_env(true, None).is_some());
        assert_eq!(native_tool_env(false, None), None);
        assert_eq!(native_tool_env(true, Some("0")), Some(Some("0".into())));
        assert_eq!(native_tool_env(false, Some("0")), Some(Some("0".into())));
    }

    #[test]
    fn lines_as_dotnet_reads_them() {
        let mut got = Vec::new();
        read_lines(&b"a\r\nb\nc\rd\xffe\n\nlast"[..], |l| got.push(l));
        assert_eq!(got, vec!["a", "b", "c", "d\u{fffd}e", "", "last"]);
    }
}
