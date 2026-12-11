//! ((Triforce, 12-06) The VR tab: the VR version of Triforce that ParchmentWolf and its contributors publish (tf_features vr:
//! github.com/ParchmentWolf/triforce, branch vr-support), whole and as they publish it, built beside the main game into a
//! folder of its own and played from here. Install (or Update): the branch's newest commit asked of GitHub, its source
//! downloaded, Khronos's OpenXR loader downloaded and checked, and the VR game built from the main game's own files (the
//! romfs and exefs its folder keeps) with the installed tools, in its own work folder; nothing of the main game's changes.
//! Check for updates asks GitHub again (and the tab asks by itself when it opens, at most every 6 hours). Play in VR starts
//! the VR game with VR on. The tab shows only in this launcher (hello's "vr"): the C# one has none of these commands.
use super::ticker::Ticker;
use super::{h, Backend, Registry};
use crate::log;
use anyhow::Result;
use serde_json::{json, Value};
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, MutexGuard};
use std::time::{Duration, Instant};
use tf_features::vr::{self, Vr, VrSource};
use tf_logic::build::build_runner::{BuildRequest, BuildRunner};
use tf_logic::game::Game;
use tf_logic::game_intake;
use tf_logic::guard::download::{create_http, DownloadProgress};
use tf_logic::Cancel;

#[derive(Default)]
pub(crate) struct State {
    /// An install or an update runs (one at a time).
    busy: AtomicBool,
    /// What it does now and how far (0..1), for the tab.
    step: Mutex<(String, f64)>,
    cts: Mutex<Option<Cancel>>,
    runner: Mutex<Option<BuildRunner>>,
    /// How the last install or update ended badly ("" none).
    failure: Mutex<String>,
    checking: AtomicBool,
    check_error: Mutex<String>,
    /// The VR game started from here, and its watch.
    pid: Mutex<Option<u32>>,
    watch: Mutex<Option<Ticker>>,
    sent: Mutex<Option<Instant>>,
}

fn lock<T>(m: &Mutex<T>) -> MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

impl Backend {
    fn vr(&self) -> Vr {
        Vr::new(&self.ctx)
    }

    /// An install or an update of the VR version runs (the close question asks about it).
    pub(crate) fn vr_busy(&self) -> bool {
        self.vr_state.busy.load(Ordering::SeqCst)
    }

    /// Stops it (the build's tree ended; what is done is kept for next time).
    pub(crate) fn vr_cancel(&self) {
        if let Some(c) = lock(&self.vr_state.cts).as_ref() {
            c.cancel();
        }
        if let Some(r) = lock(&self.vr_state.runner).as_ref() {
            r.stop();
        }
    }
}

pub(super) fn register(r: &mut Registry) {
    r.on("vr.open", |b, _| {
        send_vr(b, true);
        if b.vr().due() && !b.vr_state.checking.load(Ordering::SeqCst) {
            let b = b.clone();
            std::thread::spawn(move || {
                let _ = check(&b);
            });
        }
        Ok(())
    });
    r.on_async("vr.check", |b, _| check(b));
    r.on("vr.install", |b, _| {
        if refused(b) {
            return Ok(());
        }
        let main = b.game_dir().filter(|g| Game::new(&b.ctx).find_exe(Some(g)).is_some());
        if main.is_none() {
            b.toast("Install the main game first: Triforce VR is built from its game files.", Some("error"));
            return Ok(());
        }
        let folder = b.vr().game_folder();
        b.ask(
            "Install Triforce VR?",
            &format!(
                "<p>Triforce downloads Triforce VR and builds it from your game's files into <b>{}</b>, beside your main \
                 game. It takes about as long as your first build did.</p><p>Your main game, its saves and its mods stay \
                 as they are. Triforce VR has its own saves and options.</p>",
                h(&folder.to_string_lossy())
            ),
            "vr.install.answer",
            &[("no", "Not now", false), ("go", "Install", true)],
            None,
        );
        Ok(())
    });
    r.on_async("vr.install.answer", |b, m| {
        if m.get("id").and_then(Value::as_str) == Some("go") {
            install(b, false)?;
        }
        Ok(())
    });
    r.on_async("vr.update", |b, _| install(b, true));
    r.on("vr.stop", |b, _| {
        b.vr_cancel();
        Ok(())
    });
    r.on_async("vr.play", |b, _| play(b));
    r.on("vr.folder", |b, _| {
        let f = b.vr().game_folder();
        if f.is_dir() {
            b.open_place(&f);
        }
        Ok(())
    });
    r.on("vr.page", |b, _| {
        b.open_link(vr::PAGE);
        Ok(())
    });
}

/// The tab's state: what is installed, the newest commit known, an install or update running, the VR game running.
fn state(b: &Backend) -> Value {
    let v = b.vr();
    let installed = v.installed();
    let latest = v.latest_known();
    let src = |s: &VrSource| json!({"sha": s.sha, "short": s.short(), "date": s.date, "message": s.message});
    let update = match (&installed, &latest) {
        (Some(i), Some((l, _))) => i.sha != l.sha,
        _ => false,
    };
    let (step, frac) = lock(&b.vr_state.step).clone();
    let running = v.exe().is_some() && Game::new(&b.ctx).is_running(&v.game_folder());
    let main_ready = b.game_dir().is_some_and(|g| Game::new(&b.ctx).find_exe(Some(&g)).is_some());
    json!({
        "installed": installed.as_ref().map(src),
        "latest": latest.as_ref().map(|(l, _)| src(l)),
        "checked": latest.as_ref().map(|(_, when)| when.clone()),
        "checking": b.vr_state.checking.load(Ordering::SeqCst),
        "checkError": lock(&b.vr_state.check_error).clone(),
        "update": update,
        "busy": b.vr_busy(),
        "step": step,
        "frac": frac,
        "failure": lock(&b.vr_state.failure).clone(),
        "running": running,
        "folder": v.game_folder().to_string_lossy(),
        "mainReady": main_ready,
        "repo": vr::REPO,
        "branch": vr::BRANCH,
    })
}

/// The tab's state to the page (force: now; else at most every 300 ms, for progress).
fn send_vr(b: &Backend, force: bool) {
    {
        let mut sent = lock(&b.vr_state.sent);
        if !force && sent.is_some_and(|t| t.elapsed() < Duration::from_millis(300)) {
            return;
        }
        *sent = Some(Instant::now());
    }
    b.send_state(json!({"vr": state(b)}));
}

fn set_step(b: &Backend, text: &str, frac: f64) {
    *lock(&b.vr_state.step) = (text.to_string(), frac.clamp(0.0, 1.0));
    send_vr(b, false);
}

/// Refused (and said) while the main game builds, the VR version installs, or the VR game runs.
fn refused(b: &Backend) -> bool {
    if b.work_busy() {
        b.toast("Wait for the main game's build to end.", Some("error"));
        return true;
    }
    if b.vr_busy() {
        return true;
    }
    let v = b.vr();
    if v.exe().is_some() && Game::new(&b.ctx).is_running(&v.game_folder()) {
        b.toast("Close Triforce VR first.", Some("error"));
        return true;
    }
    false
}

/// Check for updates: GitHub's newest commit of the branch, kept and shown.
fn check(b: &Arc<Backend>) -> Result<()> {
    if b.vr_state.checking.swap(true, Ordering::SeqCst) {
        return Ok(());
    }
    lock(&b.vr_state.check_error).clear();
    send_vr(b, true);
    let r = b.vr().check(&create_http(), &Cancel::none());
    if let Err(e) = &r {
        *lock(&b.vr_state.check_error) = e.to_string();
        log::write(&format!("vr: check: {e}"));
    }
    b.vr_state.checking.store(false, Ordering::SeqCst);
    send_vr(b, true);
    Ok(())
}

/// Install (or update, update true): the newest commit's source, the OpenXR loader, the build, the folder finished.
fn install(b: &Arc<Backend>, update: bool) -> Result<()> {
    if refused(b) || b.vr_state.busy.swap(true, Ordering::SeqCst) {
        return Ok(());
    }
    lock(&b.vr_state.failure).clear();
    let cancel = Cancel::new();
    *lock(&b.vr_state.cts) = Some(cancel.clone());
    set_step(b, "Asking GitHub for the newest Triforce VR...", 0.0);
    let r = install_steps(b, update, &cancel);
    *lock(&b.vr_state.cts) = None;
    *lock(&b.vr_state.runner) = None;
    match &r {
        Ok(true) => {
            set_step(b, "", 0.0);
            b.toast("Triforce VR is ready. Press Play in VR.", Some("success"));
        }
        Ok(false) => set_step(b, "", 0.0),
        Err(e) => {
            let stopped = tf_logic::cancel::is_cancelled(e) || cancel.is_cancelled();
            let said = if stopped { "Stopped. What was done is kept: Install goes on from there.".to_string() } else { e.to_string() };
            log::write(&format!("vr: install: {e}"));
            *lock(&b.vr_state.failure) = said;
            set_step(b, "", 0.0);
        }
    }
    b.vr_state.busy.store(false, Ordering::SeqCst);
    send_vr(b, true);
    Ok(())
}

/// The steps; Ok(true) built, Ok(false) nothing to do.
fn install_steps(b: &Arc<Backend>, update: bool, cancel: &Cancel) -> Result<bool> {
    let v = b.vr();
    let http = create_http();
    let latest = v.check(&http, cancel)?;
    let installed = v.installed();
    if update && installed.as_ref().is_some_and(|i| i.sha == latest.sha) {
        if v.exe().is_none() || v.loader_ok() {
            return Ok(false);
        }
        // (up to date, but its OpenXR loader is one the game cannot open: the right one put in)
        set_step(b, "Repairing the OpenXR loader...", 0.5);
        let loader = v.fetch_loader(&http, None, cancel)?;
        v.finish_folder(&loader)?;
        log::write(&format!("vr: the OpenXR loader in {} repaired", v.game_folder().display()));
        return Ok(true);
    }
    let progress = |what: &'static str, from: f64, to: f64| {
        let b = b.clone();
        move |p: DownloadProgress| {
            let f = if p.total > 0 { p.fraction } else { 0.0 };
            let mb = p.bytes as f64 / 1048576.0;
            set_step(&b, &format!("{what} ({mb:.1} MB)"), from + (to - from) * f);
        }
    };
    let p = progress("Downloading Triforce VR's source", 0.0, 0.04);
    let source = v.fetch_source(&http, &latest, Some(&p), cancel)?;
    let p = progress("Downloading the OpenXR loader", 0.04, 0.05);
    let loader = v.fetch_loader(&http, Some(&p), cancel)?;
    cancel.check()?;

    // (the build: a new folder from the main game's kept game files, or the VR folder again from its own)
    let folder = v.game_folder();
    let mut request = if v.exe().is_some() {
        BuildRequest::update(&folder)
    } else {
        let main = b.game_dir().ok_or_else(|| anyhow::anyhow!("Install the main game first: Triforce VR is built from its game files."))?;
        let Some(src) = game_intake::normalize(&main.to_string_lossy(), None) else {
            anyhow::bail!("The main game's folder keeps no game files to build from. Build the main game again, then try.");
        };
        let lang = b.ctx.settings().language().unwrap_or_else(|| "en-US".to_string());
        BuildRequest::new(src, &folder, &lang)
    };
    request.source_root = Some(source);
    request.work_folder = Some(v.work_folder());
    request.side = true;
    let runner = BuildRunner::new(&b.ctx);
    {
        let b2 = b.clone();
        let r2 = runner.clone();
        runner.on_event(Arc::new(move |_| {
            let (stage, frac) = r2.with_tracker(|t| (t.stage.clone(), t.stage_progress));
            let (name, at, span) = match stage.as_deref() {
                Some("read") => ("Reading the game files", 0.05, 0.05),
                Some("lift") => ("Translating the game's code", 0.10, 0.25),
                Some("compile") => ("Compiling", 0.35, 0.50),
                Some("finish") => ("Finishing", 0.85, 0.03),
                Some("shaders") => ("Preparing shaders", 0.88, 0.12),
                _ => ("Building Triforce VR", 0.05, 0.0),
            };
            set_step(&b2, &format!("{name}... {:.0}%", frac.clamp(0.0, 1.0) * 100.0), at + span * frac.clamp(0.0, 1.0));
        }));
    }
    *lock(&b.vr_state.runner) = Some(runner.clone());
    set_step(b, "Building Triforce VR...", 0.05);
    log::write(&format!("vr: building {} from {}", folder.display(), latest.short()));
    let result = runner.run(&request, cancel);
    if !result.success {
        let why = result.failure.unwrap_or_else(|| "The build stopped.".to_string());
        if result.cancelled {
            return Err(tf_logic::cancel::Cancelled.into());
        }
        let log = result.log_file.map(|l| format!(" The build's log: {}", l.display())).unwrap_or_default();
        anyhow::bail!("Triforce VR's build failed: {why}{log}");
    }
    if let Some(done) = result.folder.as_deref().map(PathBuf::from) {
        if done != folder {
            v.set_game_folder(&done)?;
        }
    }
    v.finish_folder(&loader)?;
    v.remember(&latest)?;
    v.tidy(&latest.sha);
    log::write(&format!("vr: {} built from {} ({})", v.game_folder().display(), latest.short(), latest.date));
    Ok(true)
}

/// The VR folder's OpenXR loader replaced by the desktop build (before 12-07 the launcher put in the Store build, which the
/// game cannot open: it started flat with "no OpenXR loader: VR off"). Downloads it when the kept one is wrong too.
fn repair_loader(b: &Arc<Backend>, v: &Vr) -> bool {
    if b.vr_state.busy.swap(true, Ordering::SeqCst) {
        return false;
    }
    set_step(b, "Repairing the OpenXR loader...", 0.5);
    let r = v.fetch_loader(&create_http(), None, &Cancel::new()).and_then(|loader| v.finish_folder(&loader));
    set_step(b, "", 0.0);
    b.vr_state.busy.store(false, Ordering::SeqCst);
    send_vr(b, true);
    match r {
        Ok(()) => {
            log::write(&format!("vr: the OpenXR loader in {} repaired", v.game_folder().display()));
            true
        }
        Err(e) => {
            log::write(&format!("vr: loader repair: {e}"));
            b.toast(&format!("Triforce VR's OpenXR loader could not be repaired: {e}"), Some("error"));
            false
        }
    }
}

/// Play in VR: the OpenXR loader repaired if it needs it, VR on in the VR game's options, the game started, watched until it
/// ends.
fn play(b: &Arc<Backend>) -> Result<()> {
    let v = b.vr();
    if v.exe().is_none() {
        b.toast("Install Triforce VR first.", Some("error"));
        return Ok(());
    }
    if b.vr_busy() {
        return Ok(());
    }
    let folder = v.game_folder();
    let game = Game::new(&b.ctx);
    if game.is_running(&folder) {
        return Ok(());
    }
    if b.game_dir().is_some_and(|g| game.is_running(&g)) {
        b.toast("Close the main game first: one game at a time.", Some("error"));
        return Ok(());
    }
    if !v.loader_ok() && !repair_loader(b, &v) {
        return Ok(());
    }
    v.vr_on()?;
    match game.play(&folder) {
        Some(child) => *lock(&b.vr_state.pid) = Some(child.id()),
        None => {
            b.toast("Triforce VR would not start. Install it again to repair it.", Some("error"));
            return Ok(());
        }
    }
    log::write(&format!("vr: play {}", folder.display()));
    let w = Arc::downgrade(b);
    let t = Ticker::start(Duration::from_secs(3), Duration::from_secs(2), move || {
        let Some(b) = w.upgrade() else { return };
        if Game::new(&b.ctx).is_running(&b.vr().game_folder()) {
            return;
        }
        if let Some(t) = lock(&b.vr_state.watch).take() {
            t.stop();
        }
        log::write("vr: the VR game ended");
        send_vr(&b, true);
    });
    if let Some(old) = lock(&b.vr_state.watch).replace(t) {
        old.stop();
    }
    send_vr(b, true);
    Ok(())
}
