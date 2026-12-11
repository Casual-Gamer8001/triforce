//! First run (the game handed over, the reveal), the build, home, update and Play (C#: App/Backend.Core.cs).
use super::ticker::Ticker;
use super::{h, Backend, Registry};
use crate::log;
use anyhow::Result;
use serde_json::{json, Value};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};
use tf_logic::build::build_protocol::{build_stages, BuildTracker};
use tf_logic::build::build_runner::{BuildRequest, BuildResult, BuildRunner};
use tf_logic::build::build_times::{build_clock, build_estimator, BuildEstimate, BuildHistory};
use tf_logic::game::{self, Game};
use tf_logic::game_intake::{self as game_intake, GameIntake, GameSource, SourceKind};
use tf_logic::gpu::{self as gpu, gpus, Dlss, GpuInfo};
use tf_logic::guard::download::{create_http, DownloadProgress};
use tf_logic::guard::report;
use tf_logic::guard::space::NotStarted;
use tf_logic::install::{Installer, Uninstaller};
use tf_logic::languages;
use tf_logic::launcher_color::LauncherColorChoice;
use tf_logic::release::Release;
use tf_logic::saves::{SaveSlot, Saves};
use tf_logic::tools::{Tools, ToolsInstaller, ToolsStep};
use tf_logic::updater::{CheckOutcome, Failure, SelfUpdateResult, Updater};
use tf_logic::{Cancel, Cancelled, TriforceContext};

type Retry = Arc<dyn Fn(&Arc<Backend>) -> Result<()> + Send + Sync>;

pub(crate) struct State {
    /// (C#: the one HttpClient, Downloader.CreateHttp: the release check, the tools and the launcher's own update)
    http: ureq::Agent,
    pub(crate) release: Mutex<Option<Release>>,
    check_failed: Mutex<Option<Failure>>,
    checking: AtomicBool,
    // first run
    source: Mutex<Option<GameSource>>,
    out_folder: Mutex<Option<PathBuf>>,
    // the working screen
    work_cancel: Mutex<Option<Cancel>>,
    // ((Triforce, 11-26) set from the click that starts a build, a rebuild or an update until it ends: each command runs
    // on a worker of its own, so a double click (or Enter held on Build the game) started two builds into one folder, and
    // Stop reached only one. Taken with take_work, before anything else is done)
    work_busy: AtomicBool,
    play_starting: AtomicBool,
    runner: Mutex<Option<Arc<BuildRunner>>>,
    /// "build" | "update"
    work_kind: Mutex<Option<&'static str>>,
    retry: Mutex<Option<Retry>>,
    log_out: Arc<Mutex<String>>,
    log_timer: Mutex<Option<Ticker>>,
    last_result: Mutex<Option<BuildResult>>,
    // ((Triforce) 11-19, ticket "this is what i get on the new launcher": a failure before the build itself (the tools'
    // download, the check) left no BuildResult, and Copy report said "stopped at its start after 0 s: no reason given";
    // the reason was in launcher.log only. Now the report says it, and setup.log has it too)
    last_failure: Mutex<Option<String>>,
    // the game
    game_pid: Mutex<Option<u32>>,
    running_timer: Mutex<Option<Ticker>>,
    /// (the page's Color scheme: what state.color sends)
    color_choice: LauncherColorChoice,
    /// (set once a 'color' that was not a #rrggbb is logged)
    color_refused: AtomicBool,
    /// ((Triforce, 11-30) "Play anyway" once this session: Play does not ask about the mods' build again)
    play_mods_anyway: AtomicBool,
    uninstall_key: Mutex<Option<String>>,
    dlss_key: Mutex<Option<String>>,
}

impl State {
    pub(crate) fn new(ctx: &TriforceContext) -> State {
        State {
            http: create_http(),
            release: Mutex::new(None),
            check_failed: Mutex::new(None),
            checking: AtomicBool::new(false),
            source: Mutex::new(None),
            out_folder: Mutex::new(None),
            work_cancel: Mutex::new(None),
            work_busy: AtomicBool::new(false),
            play_starting: AtomicBool::new(false),
            runner: Mutex::new(None),
            work_kind: Mutex::new(None),
            retry: Mutex::new(None),
            log_out: Arc::new(Mutex::new(String::new())),
            log_timer: Mutex::new(None),
            last_result: Mutex::new(None),
            last_failure: Mutex::new(None),
            game_pid: Mutex::new(None),
            running_timer: Mutex::new(None),
            color_choice: LauncherColorChoice::new(ctx.settings().clone()),
            color_refused: AtomicBool::new(false),
            play_mods_anyway: AtomicBool::new(false),
            uninstall_key: Mutex::new(None),
            dlss_key: Mutex::new(None),
        }
    }
}

fn lock<T>(m: &Mutex<T>) -> std::sync::MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

fn s<'a>(m: &'a Value, k: &str) -> Option<&'a str> {
    m.get(k).and_then(|v| v.as_str())
}

impl Backend {
    fn take_work(&self) -> bool {
        self.core.work_busy.compare_exchange(false, true, Ordering::SeqCst, Ordering::SeqCst).is_ok()
    }

    fn free_work(&self) {
        self.core.work_busy.store(false, Ordering::SeqCst);
    }

    pub(crate) fn work_busy(&self) -> bool {
        self.core.work_busy.load(Ordering::SeqCst)
    }

    fn work_kind(&self) -> Option<&'static str> {
        *lock(&self.core.work_kind)
    }

    pub(crate) fn release(&self) -> Option<Release> {
        lock(&self.core.release).clone()
    }

    /// The page's Color scheme as state.color sends it (C#: colorChoice.Current) (for settings.rs)
    pub(crate) fn color_current(&self) -> String {
        self.core.color_choice.current()
    }

    /// The one-time key of the NVIDIA licence's question (C#: dlssKey) (for settings.rs)
    pub(crate) fn dlss_key(&self) -> &Mutex<Option<String>> {
        &self.core.dlss_key
    }

    /// The one-time key of the uninstall's question (C#: uninstallKey) (for settings.rs)
    pub(crate) fn uninstall_key(&self) -> &Mutex<Option<String>> {
        &self.core.uninstall_key
    }
}

pub(super) fn register(r: &mut Registry) {
    r.on_async("build", |b, _| build_first(b));
    r.on("stop", |b, _| {
        stop_work(b);
        Ok(())
    });
    r.on_async("retry", |b, _| {
        let retry = lock(&b.core.retry).clone();
        match retry {
            Some(f) => f(b),
            None => Ok(()),
        }
    });
    r.on("workback", |b, _| {
        stop_work(b);
        b.go(if b.work_kind() == Some("update") { "home" } else { "reveal" });
        Ok(())
    });
    r.on("play", |b, _| {
        play(b);
        Ok(())
    });
    // ((Triforce, 11-30) Play's question when the mods' code patches wait for a build: play_one)
    r.on("play.mods", |b, m| {
        match s(m, "id") {
            Some("build") => start_rebuild(b),
            Some("anyway") => {
                b.core.play_mods_anyway.store(true, Ordering::SeqCst);
                play(b);
            }
            _ => {}
        }
        Ok(())
    });
    r.on("playold", |b, _| {
        play(b);
        Ok(())
    });
    r.on("showgame", |b, _| {
        show_game(b);
        Ok(())
    });
    r.on_async("update", |b, _| update_now(b, b.start.args.update_folder.as_deref().map(PathBuf::from)));
    r.on("forget", |b, _| {
        *lock(&b.core.source) = None;
        b.use_media(b.game_dir().as_deref());
        Ok(())
    });
    r.on("choose", |b, m| {
        match s(m, "id") {
            Some("lang") => {
                let cur = b.ctx.settings().language().unwrap_or_else(|| languages::default(None).code.to_string());
                b.choice(
                    "Game language",
                    Some("The language the game's text and voices are in."),
                    "lang",
                    languages::ALL.iter().map(|l| {
                        let sub = (l.native_name != l.english_name).then(|| l.english_name.to_string());
                        (l.code.to_string(), l.native_name.to_string(), sub, l.code == cur)
                    }),
                    "Choose",
                    None,
                );
            }
            Some("folder") => b.pick_then(
                true,
                "Where should the game go?",
                |b, p| {
                    let name = p.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
                    let out = if name.eq_ignore_ascii_case("Triforce") { p.to_path_buf() } else { p.join("Triforce") };
                    *lock(&b.core.out_folder) = Some(out);
                    send_reveal(b);
                    Ok(())
                },
                "All files",
                "*.*",
            ),
            Some("dlss") => {
                let d = Dlss::new(&b.ctx);
                if d.chosen() {
                    d.turn_off()?;
                    send_reveal(b);
                } else {
                    let text = format!("<p>{}</p>", h(&d.license_text()).replace("\n\n", "</p><p>").replace('\n', "<br>"));
                    let key = ask_key(&b.core.dlss_key);
                    b.ask(
                        "NVIDIA DLSS",
                        &text,
                        "dlssanswer",
                        &[("no", "Leave it out", false), ("yes", gpu::ACCEPT_LABEL, true)],
                        Some(&key),
                    );
                }
            }
            _ => {}
        }
        Ok(())
    });
    // (only a language the game has: the code goes to the registry or builder.ini, which other programs read)
    r.on("lang", |b, m| {
        if let Some(l) = languages::find(s(m, "id")) {
            b.ctx.settings().set_language(Some(l.code))?;
            send_reveal(b);
        }
        Ok(())
    });
    r.on("dlssanswer", |b, m| {
        if s(m, "id") == Some("yes") && answered(&b.core.dlss_key, m) {
            Dlss::new(&b.ctx).accept()?;
        }
        send_reveal(b);
        Ok(())
    });
    r.on("screen", |b, m| {
        *lock(&b.page_screen) = s(m, "s").map(str::to_string);
        Ok(())
    });
    r.on("open", |b, m| {
        open_thing(b, s(m, "arg").unwrap_or(""));
        Ok(())
    });
    r.on("report", |b, _| {
        let details = lock(&b.core.runner).as_ref().map(|r| r.details()).unwrap_or_default();
        let report = report::for_build(
            &b.ctx,
            lock(&b.core.last_result).as_ref(),
            &details,
            Tools::new(&b.ctx).installed_version().as_deref(),
            lock(&b.core.last_failure).as_deref(),
        );
        b.copy(&report);
        Ok(())
    });
    r.on("sound", |b, m| {
        let st = b.ctx.settings();
        let num = |k: &str, d: f64| m.get(k).and_then(|v| v.as_f64()).unwrap_or(d);
        // (Math.Round: halves to even)
        st.set_music_volume(round_even(num("music", 0.4) * 100.0) as i32)?;
        st.set_sound_volume(round_even(num("sfx", 0.7) * 100.0) as i32)?;
        st.set_muted(m.get("muted").and_then(|v| v.as_bool()).unwrap_or(false))?;
        Ok(())
    });
    // (the page's Color scheme row: color_arrived takes the color as the message arrives; this keeps the newest one)
    r.on("color", |b, _| {
        b.core.color_choice.keep();
        Ok(())
    });
    r.on("closeanswer", |b, m| {
        if s(m, "id") == Some("yes") {
            stop_everything(b);
            b.host.close();
        }
        Ok(())
    });
    r.on("uninstallanswer", |b, m| {
        if s(m, "id") != Some("yes") {
            b.host.close();
            return Ok(());
        }
        if !answered(&b.core.uninstall_key, m) {
            return Ok(());
        }
        Uninstaller::new(&b.ctx).run();
        b.host.close();
        Ok(())
    });
}

/// After the Backend is made: the platform's notices go to the window (C#: RegisterCore's NotificationRequested).
pub(super) fn started(b: &Arc<Backend>) {
    let host = b.host.clone();
    b.ctx.platform().on_notification_requested(Arc::new(move |n| {
        log::write(&format!("notice: {} · {}", n.title, n.text));
        host.attention(&n.title, &n.text);
    }));
}

/// Math.Round(x): to the nearest, halves to even.
fn round_even(x: f64) -> f64 {
    let r = x.round();
    if (x - x.trunc()).abs() == 0.5 && r % 2.0 != 0.0 {
        r - x.signum()
    } else {
        r
    }
}

/// The page's 'color', called by on_message as it arrives, before its handler goes to a worker: only a "#rrggbb" is taken
/// (the color state.color sends from then on, also when nothing is written); anything else is left out, with one log line
/// a run.
pub(super) fn color_arrived(b: &Backend, m: &Value) {
    if b.core.color_choice.take(Some(m)).is_some() || b.core.color_refused.swap(true, Ordering::SeqCst) {
        return;
    }
    let what = m.get("hex").map(|v| v.to_string()).unwrap_or_else(|| "(none)".to_string());
    let shown = if what.chars().count() > 40 { format!("{}...", what.chars().take(40).collect::<String>()) } else { what };
    log::write(&format!("color: not a #rrggbb, left out: {shown}"));
}

// ---------------- start ----------------
pub(super) fn on_ready(b: &Arc<Backend>) -> Result<()> {
    // ((Triforce, 12-05) season: the page's seasonal look, Christmas by the date or TRIFORCE_SEASON (tf_logic::season)
    // ((Triforce, 12-06) "vr": this launcher has the VR tab's commands (the C# one, which serves the same page, has none)
    b.send(json!({"t": "hello", "chrome": b.custom_chrome(), "os": if cfg!(windows) { "windows" } else { "linux" }, "season": tf_logic::season::now(), "vr": cfg!(windows)}));
    let st = b.ctx.settings();
    let mut state = json!({
        "sound": {"music": st.music_volume() as f64 / 100.0, "sfx": st.sound_volume() as f64 / 100.0, "muted": st.muted()},
        "color": b.core.color_choice.current(),
    });
    b.add_settings_state(&mut state);
    b.send_state(state);
    if b.start.signal_up_when_shown {
        tf_logic::startup::signal_up(&b.ctx);
    }
    if b.start.screen == tf_logic::startup::StartScreen::Uninstall {
        let plan = Uninstaller::new(&b.ctx).describe();
        let key = ask_key(&b.core.uninstall_key);
        b.ask(
            "Uninstall Triforce?",
            &format!("<p><b>Removes</b> {}</p><p><b>Keeps</b> {}</p>", h(&plan.removes.join(", ")), h(&plan.keeps.join(", "))),
            "uninstallanswer",
            &[("no", "Keep it", false), ("yes", "Uninstall", true)],
            Some(&key),
        );
        return Ok(());
    }
    match b.game_dir() {
        Some(game) => {
            b.use_media(Some(&game));
            refresh_home(b);
            let running = Game::new(&b.ctx).is_running(&game);
            b.go(if running { "playing" } else { "home" });
            if running {
                watch_game(b);
            }
        }
        None => {
            b.send_media();
            b.go("welcome");
            // testing: hand over a game as if dropped (test runs only)
            if b.ctx.test_root().is_some() {
                if let Some(ti) = b.ctx.env("TRIFORCE_TEST_INTAKE").filter(|t| !t.is_empty()) {
                    b.guarded("intake", move |b| intake(b, &ti));
                }
            }
        }
    }
    b.guarded("check", check_release);
    Ok(())
}

/// A Cancel that cancels itself after `d` (C#: new CancellationTokenSource(TimeSpan)).
fn cancel_after(d: Duration) -> Cancel {
    let c = Cancel::new();
    let timer = c.clone();
    std::thread::spawn(move || {
        std::thread::sleep(d);
        timer.cancel();
    });
    c
}

/// Asks the release server what is out (never blocks the window: home shows at once, the answer fills it in).
fn check_release(b: &Arc<Backend>) -> Result<()> {
    if b.core.checking.swap(true, Ordering::SeqCst) {
        return Ok(());
    }
    let got = Updater::new(&b.ctx).check(&b.core.http, &cancel_after(Duration::from_secs(20)));
    b.core.checking.store(false, Ordering::SeqCst);
    let (release, error) = match got {
        Ok(r) => (Some(r), None),
        Err(e) => (None, Some(e)),
    };
    if release.is_some() {
        *lock(&b.core.release) = release.clone();
    }
    let release = b.release();
    let d = Updater::new(&b.ctx).decide(&b.start.args, release.clone(), error.as_ref(), false);
    *lock(&b.core.check_failed) = d.failure.clone();
    log::write(&format!(
        "release check: {:?}{}{}",
        d.outcome,
        release.as_ref().map(|r| format!(" {}", r.tag)).unwrap_or_default(),
        d.failure.as_ref().map(|f| format!(" · {}", f.title)).unwrap_or_default()
    ));
    refresh_home(b);
    // Started to carry on an update (--merge after the launcher swapped itself, or --update from the game): do it now.
    if release.is_some() && b.game_dir().is_some() && (d.outcome == CheckOutcome::Merge || b.start.args.update_folder.is_some()) {
        update_now(b, b.start.args.update_folder.as_deref().map(PathBuf::from))?;
    }
    Ok(())
}

pub(super) fn request_close(b: &Arc<Backend>) {
    let building = lock(&b.core.runner).as_ref().is_some_and(|r| r.running()) || lock(&b.core.work_cancel).is_some();
    let buttons = [("no", "Keep going", true), ("yes", "Stop and close", false)];
    if building {
        let title = if b.work_kind() == Some("update") { "Close Triforce and stop the update?" } else { "Close Triforce and stop the build?" };
        b.ask(title, "<p>What is done so far is kept: next time it carries on from where it stopped.</p>", "closeanswer", &buttons, None);
    }
    // ((Triforce, 11-25) a randomizer seed being made, or OOTRR being downloaded: asked too. A seed stopped part way is
    // never one the game reads: it is built under a hidden name and named only when whole)
    else if let Some(seed) = b.rando_busy() {
        let (title, text) = if seed {
            ("Close Triforce and stop the seed?", "<p>The seed being made is not kept. Make it again any time.</p>")
        } else {
            ("Close Triforce and stop the randomizer's download?", "<p>It goes on from where it stopped next time.</p>")
        };
        b.ask(title, text, "closeanswer", &buttons, None);
    } else if b.vr_busy() {
        // ((Triforce, 12-06) the VR version being installed or updated: its build stops, what is done is kept)
        b.ask("Close Triforce and stop Triforce VR's install?", "<p>What is done so far is kept: next time it carries on from where it stopped.</p>", "closeanswer", &buttons, None);
    } else {
        b.host.close();
    }
}

pub(super) fn stop_everything(b: &Backend) {
    if let Some(c) = lock(&b.core.work_cancel).as_ref() {
        c.cancel();
    }
    if let Some(r) = lock(&b.core.runner).as_ref() {
        r.stop();
    }
    // (a seed being made: OOTRR is ended, its half-made folder taken away)
    b.rando_cancel();
    b.vr_cancel();   // ((Triforce, 12-06) the VR version's install or update
}

// ---------------- first run: the game handed over ----------------
fn file_name(path: &str) -> String {
    let p = Path::new(path.trim_end_matches(['\\', '/']));
    p.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_else(|| path.to_string())
}

pub(super) fn intake(b: &Arc<Backend>, path: &str) -> Result<()> {
    b.send(json!({"t": "check", "st": "checking", "name": file_name(path)}));
    let t0 = Instant::now();
    let mut bad: Option<String> = None;
    let mut got: Option<GameSource> = None;
    let prev = lock(&b.core.source).clone();
    let r = (|| -> Result<()> {
        let Some(s) = game_intake::normalize(path, prev.as_ref()) else {
            bad = Some(format!(
                "{} is not your game. Drop your .nup, or the folder with romfs and exefs in it.",
                file_name(path)
            ));
            return Ok(());
        };
        if s.kind == SourceKind::Folders {
            if let Some(miss) = s.missing() {
                bad = Some(format!(
                    "That folder has no {miss}. Drop the folder that holds both romfs and exefs, or drop the {miss} folder too."
                ));
                *lock(&b.core.source) = Some(s);
                return Ok(());
            }
        }
        let q = game_intake::quick(&s);
        if !q.ok {
            bad = Some(q.text);
            return Ok(());
        }
        if !q.final_() && Tools::new(&b.ctx).find().is_some() {
            let full = GameIntake::new(&b.ctx).check(&s, &Cancel::new())?;
            if !full.ok && !full.tools_missing {
                bad = Some(full.text);
                return Ok(());
            }
        }
        let art_from = if s.kind == SourceKind::Nup { s.nup.clone() } else { s.romfs.clone() };
        if !b.use_media(art_from.as_deref()) {
            log::write(&format!("intake: no art from {path} (the build can still go ahead)"));
        }
        got = Some(s);
        Ok(())
    })();
    if let Err(e) = r {
        bad = Some(e.to_string());
        log::write(&format!("intake: {e:?}"));
    }
    let shown = t0.elapsed();
    if shown < Duration::from_millis(700) {
        std::thread::sleep(Duration::from_millis(700) - shown);
    }
    if let Some(bad) = bad {
        b.send(json!({"t": "check", "st": "bad", "msg": bad}));
        return Ok(());
    }
    *lock(&b.core.source) = got;
    {
        let mut out = lock(&b.core.out_folder);
        if out.is_none() {
            *out = Some(b.ctx.settings().game_folder().map(PathBuf::from).unwrap_or_else(|| b.ctx.default_game_folder()));
        }
    }
    b.send(json!({"t": "check", "st": "idle"}));
    send_reveal(b);
    b.sfx("success");
    b.go("reveal");
    Ok(())
}

fn send_reveal(b: &Arc<Backend>) {
    let Some(source) = lock(&b.core.source).clone() else { return };
    let Some(out) = lock(&b.core.out_folder).clone() else { return };
    let lang = languages::find(b.ctx.settings().language().as_deref()).unwrap_or_else(|| languages::default(None));
    let space = GameIntake::new(&b.ctx).space(&out);
    let small = match space.free {
        Some(f) => format!(
            "{} GB while building · {} GB free on {}{}",
            space.need_while_building >> 30,
            f >> 30,
            space.disk,
            if space.too_little() { " · not enough" } else { "" }
        ),
        None => format!("{} GB while building, about {} GB after", space.need_while_building >> 30, space.need_after >> 30),
    };
    let mut rows = vec![
        json!({"label": "Language", "value": lang.native_name, "act": "lang"}),
        json!({"label": "Where it goes", "value": out.to_string_lossy(), "act": "folder", "bad": space.too_little(), "small": small}),
    ];
    let d = Dlss::new(&b.ctx);
    if d.available() {
        rows.push(json!({
            "label": "NVIDIA DLSS", "value": if d.chosen() { "Included" } else { "Not included" }, "act": "dlss",
            "actLabel": if d.chosen() { "Leave out" } else { "Include" },
        }));
    }
    let est = estimate(b, false);
    let what = match (&source.kind, &source.nup) {
        (SourceKind::Nup, Some(nup)) => {
            format!("{:.1} GB", std::fs::metadata(nup).map(|m| m.len()).unwrap_or(0) as f64 / 1e9)
        }
        _ => "romfs and exefs".to_string(),
    };
    b.send_state(json!({
        "reveal": {
            "found": format!("<b>&#9670; Your game is ready to build</b> <em>· {} · {}</em>", h(&source.display_name()), h(&what)),
            "rows": rows, "canBuild": !space.too_little(),
            "under": format!("{} on this PC, the tools included · you can keep using it meanwhile", est.text()),
        },
    }));
}

fn estimate(b: &Backend, update: bool) -> BuildEstimate {
    let cpus = std::thread::available_parallelism().map(|n| n.get()).unwrap_or(1);
    build_estimator::estimate(&BuildHistory::load(&b.ctx.work_folder()), update, cpus, main_gpu().map(|g| g.vendor), true)
}

/// The card the shaders are prepared for, read once a run (the steps list asks for it four times a second).
fn main_gpu() -> Option<GpuInfo> {
    static GPU: std::sync::OnceLock<Option<GpuInfo>> = std::sync::OnceLock::new();
    GPU.get_or_init(gpus::main).clone()
}

fn is_cancelled(e: &anyhow::Error) -> bool {
    e.downcast_ref::<Cancelled>().is_some()
}

// ---------------- the build (first run) ----------------
fn build_first(b: &Arc<Backend>) -> Result<()> {
    if lock(&b.core.source).is_none() {
        b.go("welcome");
        return Ok(());
    }
    if !b.take_work() {
        b.go("work");
        return Ok(());
    }
    let r = build_first_one(b);
    b.free_work();
    r
}

fn build_first_one(b: &Arc<Backend>) -> Result<()> {
    let out = lock(&b.core.out_folder).clone().unwrap_or_else(|| b.ctx.default_game_folder());
    let space = GameIntake::new(&b.ctx).space(&out);
    if space.too_little() {
        b.toast(
            &format!("Not enough room on {}: the build needs {} GB free.", h(&space.disk), space.need_while_building >> 30),
            Some("error"),
        );
        return Ok(());
    }
    *lock(&b.core.retry) = Some(Arc::new(build_first));
    *lock(&b.core.work_kind) = Some("build");
    let cancel = Cancel::new();
    *lock(&b.core.work_cancel) = Some(cancel.clone());
    let r = (|| -> Result<()> {
        // 1. installed (Windows: the launcher copies itself to its folder, the Apps list, the shortcuts)
        if b.ctx.is_windows() && b.ctx.installed_dir().is_none() {
            let inst = Installer::new(&b.ctx);
            inst.run(&inst.default_dir(), true, true)?;
        }
        // 2. the tools
        ensure_tools(b, &cancel)?;
        // 3. the build
        let lang = languages::find(b.ctx.settings().language().as_deref()).unwrap_or_else(|| languages::default(None)).code;
        let source = lock(&b.core.source).clone().ok_or_else(|| anyhow::anyhow!("no game"))?;
        run_build(b, BuildRequest::new(source, &out, lang), &cancel)
    })();
    match r {
        Ok(()) => {}
        Err(e) if is_cancelled(&e) => work_stopped(b),
        Err(e) => work_failed(b, "The build stopped", &Failure::of(&e, false).note, Some(&e)),
    }
    *lock(&b.core.work_cancel) = None;
    Ok(())
}

/// Settings: Build the game again (the folder it is in now, same language, mods on).
pub(crate) fn start_rebuild(b: &Arc<Backend>) {
    let Some(g) = b.game_dir() else {
        b.go("welcome");
        return;
    };
    if !b.take_work() {
        b.go("work");
        return;
    }
    b.guarded("rebuild", move |b| {
        *lock(&b.core.retry) = Some(Arc::new(|b| {
            start_rebuild(b);
            Ok(())
        }));
        *lock(&b.core.work_kind) = Some("update");
        let cancel = Cancel::new();
        *lock(&b.core.work_cancel) = Some(cancel.clone());
        let r = ensure_tools(b, &cancel).and_then(|_| run_build(b, BuildRequest::update(&g), &cancel));
        match r {
            Ok(()) => {}
            Err(e) if is_cancelled(&e) => work_stopped(b),
            Err(e) => work_failed(b, "The build stopped", &Failure::of(&e, false).note, Some(&e)),
        }
        *lock(&b.core.work_cancel) = None;
        b.free_work();
        Ok(())
    });
}

fn ensure_tools(b: &Arc<Backend>, cancel: &Cancel) -> Result<()> {
    if b.release().is_none() {
        match Updater::new(&b.ctx).check(&b.core.http, cancel) {
            Ok(r) => *lock(&b.core.release) = Some(r),
            // offline, but tools are here: build with them
            Err(_) if Tools::new(&b.ctx).find().is_some() => return Ok(()),
            Err(e) => return Err(e),
        }
    }
    let mut ti = ToolsInstaller::new(&b.ctx, None);
    let Some(rel) = b.release() else { return Ok(()) };
    if !ti.needed(&rel) && Tools::new(&b.ctx).find().is_some() {
        return Ok(());
    }
    let mb = (if rel.tools_size > 0 { rel.tools_size } else { rel.tools_code_size + rel.tools_base_size }) >> 20;
    let eb = if b.work_kind() == Some("update") { format!("Updating to {}", rel.tag) } else { "Building your game".to_string() };
    let show = {
        let (b, eb) = (b.clone(), eb.clone());
        move |step: ToolsStep, f: f64| {
            let title = if step == ToolsStep::Unpack { "Unpacking Triforce's tools" } else { "Downloading Triforce's tools" };
            work_screen(&b, &eb, title, f * 0.08, steps(&b, Some((step, f, mb)), None), "Keep this window open; you can minimize it.", true, None);
        }
    };
    let last_push = Mutex::new(None::<Instant>);
    let show2 = show.clone();
    ti.on_progress(Arc::new(move |p| {
        let mut last = lock(&last_push);
        if last.is_some_and(|t| t.elapsed() < Duration::from_millis(200)) && p.step != ToolsStep::Done {
            return;
        }
        *last = Some(Instant::now());
        show2(p.step, p.fraction);
    }));
    show(ToolsStep::Download, 0.0);
    b.go("work");
    ti.update(&b.core.http, &rel, cancel)?;
    b.sfx("success");
    Ok(())
}

fn run_build(b: &Arc<Backend>, req: BuildRequest, cancel: &Cancel) -> Result<()> {
    let r = Arc::new(BuildRunner::new(&b.ctx));
    *lock(&b.core.runner) = Some(r.clone());
    let est = estimate(b, req.is_update());
    start_log(b);
    let log_out = b.core.log_out.clone();
    r.on_line(Arc::new(move |l: &str| {
        let mut o = lock(&log_out);
        o.push_str(l);
        o.push_str(if cfg!(windows) { "\r\n" } else { "\n" });
    }));
    let release = b.release();
    let eb = if req.is_update() {
        match (&release, b.work_kind()) {
            (Some(rel), Some("update")) => format!("Updating to {}", rel.tag),
            _ => "Building your game again".to_string(),
        }
    } else {
        "Building your game".to_string()
    };
    // (the lines come on two threads, the tick on a third: one at a time)
    struct Pusher {
        last: Option<Instant>,
        ticking: bool,
    }
    let gate = Arc::new(Mutex::new(Pusher { last: None, ticking: true }));
    let is_update = req.is_update();
    let push = {
        let (b, r, gate, eb, est) = (b.clone(), r.clone(), gate.clone(), eb.clone(), est.clone());
        Arc::new(move |force: bool| {
            let mut g = lock(&gate);
            if !force && g.last.is_some_and(|t| t.elapsed() < Duration::from_millis(250)) {
                return;
            }
            g.last = Some(Instant::now());
            let e = r.estimate().unwrap_or_else(|| est.clone());
            // (the runner's tracker, under its lock: the lines' handlers run outside it)
            let (left, frac, list) =
                r.with_tracker(|tr| (build_clock::remaining(&e, tr), fraction(&e, tr), steps(&b, None, Some((&e, &*tr)))));
            let path: Option<&[(&str, &str)]> =
                if is_update { None } else { Some(&[("Your game", "done"), ("Build", "now"), ("Play", "")]) };
            work_screen(
                &b,
                &eb,
                &build_clock::left_text(left),
                0.08 + 0.92 * frac,
                list,
                "Keep this window open; you can minimize it. You get a notice when the game is ready.",
                true,
                path,
            );
        })
    };
    {
        let p = push.clone();
        r.on_event(Arc::new(move |_| p(false)));
        let p = push.clone();
        r.on_stage_changed(Arc::new(move |_, _| p(true)));
    }
    push(true);
    b.go("work");
    *lock(&b.core.last_failure) = None;
    // (a step can take minutes with no line: the time left counts down, or holds, every second all the same)
    let tick = {
        let (gate, p) = (gate.clone(), push.clone());
        Ticker::start(Duration::from_secs(1), Duration::from_secs(1), move || {
            if lock(&gate).ticking {
                p(false);
            }
        })
    };
    let res = r.run(&req, cancel);
    lock(&gate).ticking = false;
    drop(tick);
    *lock(&b.core.last_result) = Some(res.clone());
    push(true);
    flush_log(b);
    *lock(&b.core.log_timer) = None;
    if res.cancelled {
        work_stopped(b);
        return Ok(());
    }
    if !res.success {
        let why = res.failure.clone().unwrap_or_else(|| "It ended without saying why.".to_string());
        work_failed(b, "The build stopped", &why, None);
        return Ok(());
    }
    // done
    if let Some(folder) = &res.folder {
        b.ctx.settings().set_game_folder(Some(folder))?;
        b.use_media(Some(Path::new(folder)));
    }
    let took = build_clock::span(res.elapsed);
    let lead = if res.shaders_not_prepared.is_some() {
        "The shaders get prepared the first time you play."
    } else {
        "Shaders ready for your graphics card · your controller works out of the box"
    };
    let folder = res.folder.clone();
    b.send_state(json!({"done": {
        "eb": format!("{}{took}", if is_update { "Built again in " } else { "Built in " }),
        "lead": format!("In {} · {lead}", short_path(folder.as_deref())),
    }}));
    refresh_home(b);
    if is_update {
        b.go("home");
        let what = match (&release, b.work_kind()) {
            (Some(rel), Some("update")) => format!("Updated to {}", h(&rel.tag)),
            _ => "Built again".to_string(),
        };
        b.toast(&format!("<b>&#9670;</b> {what} · your saves, mods and shaders stayed"), Some("success"));
    } else {
        b.go("done");
    }
    Ok(())
}

fn fraction(e: &BuildEstimate, t: &BuildTracker) -> f64 {
    if t.done_folder.is_some() {
        return 1.0;
    }
    let (mut total, mut done) = (0.0, 0.0);
    let stages: Vec<&str> = build_stages::ALL.iter().map(|s| s.id).collect();
    let at = t.stage.as_deref().and_then(|cur| stages.iter().position(|s| *s == cur));
    for (i, id) in stages.iter().enumerate() {
        let mid = e.of(id).map(|s| s.mid().as_secs_f64()).unwrap_or(0.0);
        total += mid;
        match at {
            Some(a) if i < a => done += mid,
            Some(a) if i == a => done += mid * t.stage_progress.clamp(0.0, 1.0),
            _ => {}
        }
    }
    if total > 0.0 {
        (done / total).clamp(0.0, 1.0)
    } else {
        0.0
    }
}

/// The steps list: the tools download (when it happens), then the build's stages, each done / now / to come with its time.
fn steps(b: &Backend, tools: Option<(ToolsStep, f64, i64)>, build: Option<(&BuildEstimate, &BuildTracker)>) -> Vec<Value> {
    let mut a = Vec::new();
    if let Some((step, frac, mb)) = tools {
        let right = if step == ToolsStep::Unpack {
            "unpacking".to_string()
        } else if mb > 0 {
            format!("{} of {mb} MB", (frac * mb as f64) as i64)
        } else {
            "now".to_string()
        };
        a.push(json!({"name": "Downloading Triforce's tools", "st": "n", "right": right}));
    }
    let stages = build_stages::ALL;
    let at = build.and_then(|(_, tr)| tr.stage.as_deref()).and_then(|cur| stages.iter().position(|s| s.id == cur));
    let fallback;
    let est = match build {
        Some((e, _)) => e,
        None => {
            fallback = estimate(b, false);
            &fallback
        }
    };
    let gpu = main_gpu();
    for (i, s) in stages.iter().enumerate() {
        if s.id == "finish" {
            continue; // (seconds: folded into Compiling for the player)
        }
        let e = est.of(s.id);
        let about = || e.map(|e| build_clock::about(e.low, e.high)).unwrap_or_default();
        let (st, mut right) = match build {
            None => ("", about()),
            Some((_, tr)) if at.is_some_and(|a| i < a) || tr.done_folder.is_some() => (
                "d",
                tr.stage_seconds.get(s.id).map(|sec| build_clock::span(Duration::from_secs_f64(sec))).unwrap_or_else(|| "done".to_string()),
            ),
            Some((_, tr)) if at == Some(i) => {
                let p = tr.stage_progress;
                let right = match (&tr.plan, s.id) {
                    (Some((changed, _)), "compile") => format!("{} of {changed} files", tr.files_built),
                    _ if p > 0.0 => format!("{} %", (p * 100.0) as i32),
                    _ => "now".to_string(),
                };
                ("n", right)
            }
            Some(_) => ("", about()),
        };
        if s.id == "shaders" && st.is_empty() && !right.is_empty() {
            if let Some(g) = &gpu {
                right.push_str(&format!(" on {}", g.name));
            }
        }
        a.push(json!({"name": s.text, "st": st, "right": right}));
    }
    a
}

#[allow(clippy::too_many_arguments)]
fn work_screen(
    b: &Backend,
    eb: &str,
    title: &str,
    frac: f64,
    steps: Vec<Value>,
    note: &str,
    can_stop: bool,
    path: Option<&[(&str, &str)]>,
) {
    let p: Vec<Value> = path.unwrap_or(&[]).iter().map(|(n, st)| json!({"name": n, "st": st})).collect();
    let kind = b.work_kind();
    b.send(json!({
        "t": "work", "kind": kind, "eb": eb, "title": title, "lead": "", "frac": frac.clamp(0.0, 1.0), "steps": steps,
        "note": note, "canStop": can_stop, "error": null, "path": p,
        "stopTitle": if kind == Some("update") { "Stop the update?" } else { "Stop the build?" },
        "stopText": "What is done so far is kept, so it carries on from here next time.",
    }));
}

fn work_failed(b: &Backend, title: &str, text: &str, e: Option<&anyhow::Error>) {
    if let Some(e) = e {
        log::write(&format!("work failed: {e:?}"));
    }
    let failure = format!("{title}: {text}{}", e.map(|e| format!(" ({}: {e})", error_type(e))).unwrap_or_default());
    *lock(&b.core.last_failure) = Some(failure.clone());
    *lock(&b.core.last_result) = None;
    b.ctx.log().write(&format!("work failed: {failure}"));
    flush_log(b);
    b.send(json!({
        "t": "work", "eb": if b.work_kind() == Some("update") { "Updating" } else { "Building your game" }, "title": title,
        "lead": text, "error": {"msg": text}, "retry": "Try again", "canStop": false, "path": [],
    }));
    b.go("work");
}

/// The error's kind for the report (C#: e.GetType().Name): its outermost context's type.
fn error_type(e: &anyhow::Error) -> &'static str {
    if e.downcast_ref::<std::io::Error>().is_some() {
        "IOException"
    } else {
        "Exception"
    }
}

fn work_stopped(b: &Backend) {
    flush_log(b);
    let update = b.work_kind() == Some("update");
    b.toast(
        if update { "Update stopped · it carries on from here next time" } else { "Build stopped · it carries on from here next time" },
        None,
    );
    b.go(if update || b.game_dir().is_some() { "home" } else { "reveal" });
}

fn stop_work(b: &Backend) {
    if let Some(c) = lock(&b.core.work_cancel).as_ref() {
        c.cancel();
    }
    if let Some(r) = lock(&b.core.runner).as_ref() {
        r.stop();
    }
}

fn start_log(b: &Arc<Backend>) {
    lock(&b.core.log_out).clear();
    let w = Arc::downgrade(b);
    *lock(&b.core.log_timer) = Some(Ticker::start(Duration::from_millis(300), Duration::from_millis(300), move || {
        if let Some(b) = w.upgrade() {
            flush_log(&b);
        }
    }));
}

fn flush_log(b: &Backend) {
    let text = {
        let mut o = lock(&b.core.log_out);
        if o.is_empty() {
            return;
        }
        std::mem::take(&mut *o)
    };
    let lines: Vec<&str> = text.split('\n').filter(|l| !l.is_empty()).map(|l| l.trim_end_matches('\r')).collect();
    b.send(json!({"t": "log", "lines": lines}));
}

// ---------------- update ----------------
fn update_now(b: &Arc<Backend>, folder: Option<PathBuf>) -> Result<()> {
    if !b.take_work() {
        b.go("work");
        return Ok(());
    }
    let r = update_now_one(b, folder);
    b.free_work();
    r
}

fn update_now_one(b: &Arc<Backend>, folder: Option<PathBuf>) -> Result<()> {
    if b.release().is_none() {
        check_release(b)?;
    }
    let Some(rel) = b.release() else {
        b.toast("Could not reach the update server. You can still play.", Some("error"));
        return Ok(());
    };
    let up = Updater::new(&b.ctx);
    let plan = up.plan(&b.start.args, &rel);
    {
        let folder = folder.clone();
        *lock(&b.core.retry) = Some(Arc::new(move |b| update_now(b, folder.clone())));
    }
    *lock(&b.core.work_kind) = Some("update");
    let cancel = Cancel::new();
    *lock(&b.core.work_cancel) = Some(cancel.clone());
    let r = (|| -> Result<()> {
        if plan.self_update {
            let eb = format!("Updating to {}", rel.tag);
            work_screen(b, &eb, "Downloading the new launcher", 0.0, vec![], "Your saves, mods and shaders stay.", false, None);
            b.go("work");
            let progress = |p: DownloadProgress| {
                work_screen(b, &eb, "Downloading the new launcher", p.fraction * 0.1, vec![], "Your saves, mods and shaders stay.", false, None)
            };
            let hide = || b.host.minimize();
            let r = up.self_update(&b.core.http, &rel, &b.start.args, b.start.lock.as_ref(), Some(&progress), Some(&hide), &cancel)?;
            if r == SelfUpdateResult::CloseNow {
                b.host.close();
                return Ok(());
            }
        }
        if plan.tools {
            ensure_tools(b, &cancel)?;
        }
        match up.rebuild_folder_now(&b.start.args).map(PathBuf::from).or(folder.clone()) {
            Some(again) => run_build(b, BuildRequest::update(&again), &cancel)?,
            None => {
                refresh_home(b);
                b.go("home");
                b.toast(&format!("<b>&#9670;</b> Updated to {}", h(&rel.tag)), Some("success"));
            }
        }
        Ok(())
    })();
    match r {
        Ok(()) => {}
        Err(e) if e.downcast_ref::<NotStarted>().is_some() => {
            b.host.activate();
            work_failed(b, "The new launcher did not start", &e.to_string(), None);
        }
        Err(e) if is_cancelled(&e) => work_stopped(b),
        Err(e) => work_failed(b, "The update stopped", &Failure::of(&e, false).note, Some(&e)),
    }
    *lock(&b.core.work_cancel) = None;
    Ok(())
}

// ---------------- home ----------------
/// Sends the home, the pill and the files strip as they are now (after a build, an import, the release check...).
pub(crate) fn refresh_home(b: &Arc<Backend>) {
    let g = b.game_dir();
    let mut files = Vec::new();
    let running = g.as_ref().is_some_and(|g| Game::new(&b.ctx).is_running(g));
    if let Some(g) = &g {
        let mut slots: Vec<SaveSlot> = Saves::new(&b.ctx).slots(g).into_iter().filter(|s| s.used && s.caption.is_some()).collect();
        slots.sort_by_key(|s| std::cmp::Reverse(s.written));
        for (i, s) in slots.iter().enumerate() {
            files.push(json!({
                "slot": s.file_number(), "label": format!("File {}", s.file_number()), "place": null, "pic": save_pic_url(s), "last": i == 0,
                "when": when(local(s.written), false), "meta": format!("Saved {}", when(local(s.written), true)), "time": "",
            }));
        }
    }
    let built = g.as_ref().and_then(|g| game::built_version(g));
    let built_short = built.as_deref().map(|v| v.trim_start_matches('v').to_string());
    let release = b.release();
    let us = release.as_ref().map(|r| Updater::new(&b.ctx).state(Some(r)));
    let check_failed = lock(&b.core.check_failed).is_some();
    let mut links = Vec::new();
    let (mut home, mut pill);
    match (g.as_ref(), us.as_ref().filter(|u| u.any()).zip(release.as_ref())) {
        (None, _) => {
            home = json!({"mode": "missing", "eb": "Needs attention", "title": "No game built yet", "meta": "Add your game to build it", "button": "Add your game", "act": "go:welcome"});
            pill = json!({"text": "Not built", "dot": "amber"});
        }
        (Some(_), Some((us, rel))) => {
            let mb = ((if us.launcher_newer { rel.setup_size } else { 0 })
                + (if us.tools_newer { rel.tools_size.max(rel.tools_code_size) } else { 0 }))
                >> 20;
            home = json!({
                "mode": "update", "eb": "An update is ready", "title": format!("Version {}", rel.tag.trim_start_matches('v')),
                "meta": format!("{}{} · your saves and mods stay", if mb > 0 { format!("{mb} MB download · ") } else { String::new() }, estimate(b, true).text()),
                "button": "Update", "act": "update",
            });
            links.push(json!({"html": format!("<b>Play {} first</b>", h(built_short.as_deref().unwrap_or("it"))), "act": "playold"}));
            links.push(json!({"html": "See all changes", "act": "open:changes"}));
            pill = json!({"text": "Update ready", "dot": "amber", "act": "update"});
        }
        (Some(g), None) => {
            home = json!({
                "mode": if files.is_empty() { "nosave" } else { "ready" }, "eb": "Ready to play", "title": "Ocarina of Time",
                "meta": format!("Version {}", built_short.as_deref().unwrap_or("?")), "button": "Play", "act": "play",
            });
            let state = if check_failed { "offline" } else if release.is_some() { "up to date" } else { "checking" };
            links.push(json!({"html": format!("Version {} · <b>{state}</b>", h(built_short.as_deref().unwrap_or("?")))}));
            links.push(json!({"html": h(&g.to_string_lossy()), "act": "open:game"}));
            pill = if check_failed {
                json!({"text": "Offline", "dot": "grey"})
            } else {
                let text = match (&release, &built_short) {
                    (Some(_), v) => format!("Up to date · {}", v.as_deref().unwrap_or("")),
                    (None, v) => v.clone().unwrap_or_default(),
                };
                json!({"text": text, "dot": ""})
            };
        }
    }
    if running {
        home["button"] = "Running".into();
        home["off"] = true.into();
        pill = json!({"text": "Playing", "dot": "blue"});
    }
    // ((Triforce, 11-25) a randomizer seed that is on, said where Play is, whatever else the screen says: a save of the
    // plain game does not match it)
    if let Some(seed) = g.as_ref().and_then(|g| b.rando_seed_on(g)) {
        links.push(json!({"html": format!("<b>&#9670; Randomizer seed {}</b> is on", h(&seed)), "act": "go:rando"}));
    }
    home["links"] = links.into();
    if let Some((rel, new_in)) = release.as_ref().map(|r| (r, r.new_in())).filter(|(_, n)| !n.is_empty()) {
        let items: Vec<Value> = new_in.iter().map(|n| json!({"b": n.title, "p": n.text})).collect();
        home["news"] = json!({"title": format!("New in {}", rel.tag.trim_start_matches('v')), "items": items, "more": rel.page_url.is_some()});
    }
    let mut state = json!({"files": files, "home": home, "pill": pill});
    b.add_settings_state(&mut state);
    b.send_state(state);
}

/// A folder as a player reads it: short ones whole, long ones as the drive, …, and the last two parts.
pub fn short_path(p: Option<&str>) -> String {
    let Some(p) = p.filter(|p| p.chars().count() > 44) else { return p.unwrap_or("").to_string() };
    let sep = std::path::MAIN_SEPARATOR;
    let parts: Vec<&str> = p.split(sep).filter(|s| !s.is_empty()).collect();
    if parts.len() < 4 {
        return p.to_string();
    }
    format!("{}{sep}…{sep}{}{sep}{}", parts[0], parts[parts.len() - 2], parts[parts.len() - 1])
}

fn when(t: Option<chrono::DateTime<chrono::Local>>, with_time: bool) -> String {
    let Some(w) = t else { return String::new() };
    let now = chrono::Local::now();
    let d = (now.date_naive() - w.date_naive()).num_days();
    let day = if d < 1 {
        "today".to_string()
    } else if d < 2 {
        "yesterday".to_string()
    } else if chrono::Datelike::year(&w) == chrono::Datelike::year(&now) {
        w.format("%-d %b").to_string()
    } else {
        w.format("%-d %b %Y").to_string()
    };
    if with_time && d < 2 {
        format!("{day}, {}", w.format("%H:%M"))
    } else {
        day
    }
}

// ---------------- Play ----------------
fn play(b: &Arc<Backend>) {
    // ((Triforce, 11-26) one start at a time: two clicks on Play started two games before the first was seen running)
    if b.core.play_starting.swap(true, Ordering::SeqCst) {
        return;
    }
    play_one(b);
    b.core.play_starting.store(false, Ordering::SeqCst);
}

fn play_one(b: &Arc<Backend>) {
    let Some(g) = b.game_dir() else {
        b.go("welcome");
        return;
    };
    if b.work_busy() {
        b.go("work"); // (a build or an update is writing the game folder)
        return;
    }
    let game = Game::new(&b.ctx);
    if game.is_running(&g) {
        b.go("playing");
        show_game(b);
        return;
    }
    // ((Triforce, 11-30) #bug-tracker: crashes at the start or the first load (guest 0x1, 0x10 writes) whose logs say "mods:
    // N code patches wait for a build": a mod with code patches was added, removed or switched since the game was built, so
    // its game files and the code built in no longer match. The Mods page said so; Play did not. Asked once a session:
    // Build now, or Play anyway)
    if !b.core.play_mods_anyway.load(Ordering::SeqCst) && b.safe_needs_rebuild(&g) {
        b.ask(
            "Your mods need a build",
            &format!(
                "<p>A mod with code patches was added, removed or switched on or off since the game was built. Until the game is built \
                 again its code and that mod's files don't match, and the game can crash at the start or when a save loads.</p>\
                 <p>Building again takes <b>{}</b>. Your saves and mods stay.</p>",
                h(&b.rebuild_time())
            ),
            "play.mods",
            &[("anyway", "Play anyway", false), ("build", "Build now", true)],
            None,
        );
        return;
    }
    b.link_colors().follow(&g); // ((Triforce, 12-05) Linkle's colours as her mod is, whatever changed the mods folder since)
    match game.play(&g) {
        Some(child) => *lock(&b.core.game_pid) = Some(child.id()),
        None => {
            b.toast("The game would not start. Settings, Build the game again, repairs a broken game folder.", Some("error"));
            return;
        }
    }
    log::write(&format!("play {}", g.display()));
    b.go("playing");
    refresh_home(b);
    watch_game(b);
}

fn watch_game(b: &Arc<Backend>) {
    let w = Arc::downgrade(b);
    let t = Ticker::start(Duration::from_secs(3), Duration::from_secs(2), move || {
        let Some(b) = w.upgrade() else { return };
        if b.game_dir().is_some_and(|g| Game::new(&b.ctx).is_running(&g)) {
            return;
        }
        if let Some(t) = lock(&b.core.running_timer).take() {
            t.stop();
        }
        log::write("the game ended");
        refresh_home(&b);
        b.go("home");
        b.host.activate();
    });
    *lock(&b.core.running_timer) = Some(t);
}

fn show_game(b: &Backend) {
    #[cfg(windows)]
    {
        let pid = *lock(&b.core.game_pid);
        let game = Game::new(&b.ctx);
        let names = game.process_names();
        let pids: Vec<u32> = pid.into_iter().chain(b.ctx.platform().find_processes(&names).into_iter().map(|p| p.id)).collect();
        for pid in pids {
            if let Some(hwnd) = main_window_of(pid) {
                use windows_sys::Win32::UI::WindowsAndMessaging::{SetForegroundWindow, ShowWindow, SW_RESTORE};
                unsafe {
                    ShowWindow(hwnd, SW_RESTORE);
                    SetForegroundWindow(hwnd);
                }
                return;
            }
        }
    }
    #[cfg(unix)]
    let _ = b;
}

/// The process's main window (Process.MainWindowHandle: its first visible top-level window that has no owner).
#[cfg(windows)]
fn main_window_of(pid: u32) -> Option<windows_sys::Win32::Foundation::HWND> {
    use windows_sys::Win32::Foundation::{HWND, LPARAM};
    use windows_sys::Win32::UI::WindowsAndMessaging::{EnumWindows, GetWindow, GetWindowThreadProcessId, IsWindowVisible, GW_OWNER};
    struct Find {
        pid: u32,
        found: HWND,
    }
    unsafe extern "system" fn each(h: HWND, l: LPARAM) -> i32 {
        unsafe {
            let f = &mut *(l as *mut Find);
            let mut p = 0u32;
            GetWindowThreadProcessId(h, &mut p);
            if p == f.pid && IsWindowVisible(h) != 0 && GetWindow(h, GW_OWNER).is_null() {
                f.found = h;
                return 0;
            }
            1
        }
    }
    let mut f = Find { pid, found: std::ptr::null_mut() };
    unsafe { EnumWindows(Some(each), &mut f as *mut Find as LPARAM) };
    (!f.found.is_null()).then_some(f.found)
}

// ---------------- answers ----------------
// ((Triforce, 11-26) the questions whose yes cannot be undone (uninstall, the NVIDIA licence) carry a key of their own, made
// when they are asked and good once: a 'yes' the page sends without the question shown (a script that got into the page)
// does nothing. As saves.confirm does)
pub(crate) fn ask_key(slot: &Mutex<Option<String>>) -> String {
    let mut bytes = [0u8; 16];
    getrandom::getrandom(&mut bytes).expect("the system's random numbers");
    let key: String = bytes.iter().map(|b| format!("{b:02X}")).collect();
    *lock(slot) = Some(key.clone());
    key
}

pub(crate) fn answered(slot: &Mutex<Option<String>>, m: &Value) -> bool {
    let want = lock(slot).take();
    let got = m.get("ctx").and_then(|v| v.as_str());
    want.is_some() && got == want.as_deref()
}

// ---------------- links ----------------
fn open_thing(b: &Arc<Backend>, what: &str) {
    let url = match what {
        "help" => Some(tf_logic::build_info::HOME.to_string()),
        "changes" => Some(b.release().and_then(|r| r.page_url).unwrap_or_else(|| tf_logic::build_info::HOME.to_string())),
        "linkle" => Some(tf_features::character::linkle::PAGE.to_string()),
        w if w.starts_with("https://") => Some(w.to_string()),
        _ => None,
    };
    // (through open_link: https only, whatever the release feed or the page says; a test run opens nothing)
    if let Some(url) = url {
        b.open_link(&url);
        return;
    }
    let folder = match what {
        "game" => b.game_dir(),
        "log" => Some(b.ctx.work_folder()),
        "backups" => Some(b.ctx.save_backups_folder()),
        _ => None,
    };
    if let Some(f) = folder.filter(|f| f.is_dir()) {
        b.ctx.platform().open_folder(&f);
    }
}

impl Backend {
    /// The picture in save file `slot` (1..6) of the built game: the game's own caption.sav.
    pub(crate) fn save_picture(&self, slot: i32) -> Option<Vec<u8>> {
        let g = self.game_dir()?;
        let s = Saves::new(&self.ctx).slots(&g).into_iter().find(|x| x.file_number() == slot)?;
        tf_gamefiles::caption::jpeg_from_file(s.caption.as_ref()?).ok().flatten()
    }
}

/// A file time as the local time the C# read (File.GetLastWriteTime).
pub(crate) fn local(t: Option<std::time::SystemTime>) -> Option<chrono::DateTime<chrono::Local>> {
    t.map(chrono::DateTime::<chrono::Local>::from)
}

/// .NET's DateTime.Ticks (100 ns since 0001-01-01) of a local time, as the C# put in the picture's address.
fn ticks(t: Option<chrono::DateTime<chrono::Local>>) -> i64 {
    t.map(|t| {
        let naive = t.naive_local();
        let unix_100ns = naive.and_utc().timestamp() * 10_000_000 + (naive.and_utc().timestamp_subsec_nanos() / 100) as i64;
        unix_100ns + 621_355_968_000_000_000
    })
    .unwrap_or(0)
}

/// The page's address of a slot's picture (changes when the save does, so the page loads the new one).
pub fn save_pic_url(s: &SaveSlot) -> String {
    format!("img/save{}.jpg?v={}", s.file_number(), ticks(local(s.written)))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn paths_are_shortened_as_the_csharp_did() {
        assert_eq!(short_path(None), "");
        assert_eq!(short_path(Some("C:\\Games\\Triforce")), "C:\\Games\\Triforce");
        let sep = std::path::MAIN_SEPARATOR;
        let long = ["C:", "Users", "someone", "Games", "Library", "More", "Folders", "Triforce"].join(&sep.to_string());
        assert!(long.len() > 44);
        assert_eq!(short_path(Some(&long)), format!("C:{sep}…{sep}Folders{sep}Triforce"));
    }

    #[test]
    fn rounding_and_ticks() {
        assert_eq!(round_even(40.0), 40.0);
        assert_eq!(round_even(42.5), 42.0);
        assert_eq!(round_even(43.5), 44.0);
        assert_eq!(round_even(69.99999), 70.0);
        // (2000-01-01 00:00 local: .NET ticks 630822816000000000)
        let t = chrono::NaiveDate::from_ymd_opt(2000, 1, 1).unwrap().and_hms_opt(0, 0, 0).unwrap();
        let local = chrono::TimeZone::from_local_datetime(&chrono::Local, &t).single();
        assert_eq!(ticks(local), 630_822_816_000_000_000);
    }

    #[test]
    fn a_question_is_answered_once_with_its_key() {
        let slot = Mutex::new(None);
        let key = ask_key(&slot);
        assert_eq!(key.len(), 32);
        assert!(!answered(&slot, &json!({"ctx": "nope"})), "a wrong key, and the key is gone");
        let key = ask_key(&slot);
        assert!(answered(&slot, &json!({"ctx": key})));
        assert!(!answered(&slot, &json!({"ctx": key})), "good once");
    }
}
