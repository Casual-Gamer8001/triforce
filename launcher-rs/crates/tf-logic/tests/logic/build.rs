//! Ports `launcher/LogicTests/Tests.Build.cs`: make_game's protocol, the time estimates and the time left, the build runner
//! with a fake make_game, the game folder and the game files' intake. The C# read the owner's own built test game and a .nup;
//! here both are made up (a folder with a made-up exefs\main header, a .nup of a header alone: nothing of any game).

use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use anyhow::Result;
use chrono::{DateTime, TimeZone, Utc};
use serde_json::json;
use tf_logic::build::build_protocol::{self, BuildEvent, BuildTracker, Clock, OrderedSeconds, TimesLine};
use tf_logic::build::build_runner::{self, BuildRequest, BuildRunner};
use tf_logic::build::build_times::{build_clock, build_estimator, BuildEstimate, BuildHistory, StageEstimate, STAGES_FILE};
use tf_logic::game::Game;
use tf_logic::game_intake::{self, GameIntake, GameSource, SourceKind};
use tf_logic::gpu::{Dlss, GpuVendor};
use tf_logic::guard::report;
use tf_logic::platform::i_platform::LauncherNotification;
use tf_logic::{languages, Cancel, TriforceContext};

use crate::harness::*;

/// A clock a check moves by hand.
fn fake_clock(t: DateTime<Utc>) -> (Arc<Mutex<DateTime<Utc>>>, Clock) {
    let now = Arc::new(Mutex::new(t));
    let n = now.clone();
    (now, Arc::new(move || *n.lock().unwrap()))
}

fn set(now: &Mutex<DateTime<Utc>>, t: DateTime<Utc>) {
    *now.lock().unwrap() = t;
}

fn at(t0: DateTime<Utc>, secs: f64) -> DateTime<Utc> {
    t0 + chrono::Duration::milliseconds((secs * 1000.0).round() as i64)
}

fn secs(s: f64) -> Duration {
    Duration::from_secs_f64(s)
}

pub fn protocol() -> Result<()> {
    let t0 = Utc.with_ymd_and_hms(2026, 11, 19, 10, 0, 0).unwrap();
    let (now, clock) = fake_clock(t0);
    let mut tr = BuildTracker::new(Some(clock));
    let changes: Arc<Mutex<Vec<String>>> = Arc::default();
    let ch = changes.clone();
    tr.on_stage_changed(Arc::new(move |was: Option<&str>, to: &str| ch.lock().unwrap().push(format!("{}>{}", was.unwrap_or("-"), to))));
    let events: Arc<Mutex<Vec<BuildEvent>>> = Arc::default();
    let ev = events.clone();
    tr.on_event(Arc::new(move |e: &BuildEvent| ev.lock().unwrap().push(e.clone())));
    for raw in TRANSCRIPT.split('\n') {
        let t = *now.lock().unwrap() + chrono::Duration::seconds(10);
        set(&now, t);
        tr.feed(&raw.trim_end_matches('\r').replace("{OUT}", r"C:\Games\Triforce"));
    }
    tr.end();
    equal("->read|read>lift|lift>compile|compile>finish|finish>shaders".to_string(), changes.lock().unwrap().join("|"), "the stages in order")?;
    equal(Some((12, 579)), tr.plan, "@@plan")?;
    equal(2, tr.files_built, "@@file new + again")?;
    let events = events.lock().unwrap().clone();
    let etas: Vec<i32> = events.iter().filter_map(|e| if let BuildEvent::Eta(s) = e { Some(*s) } else { None }).collect();
    equal(vec![300], etas, "@@eta")?;
    equal(None, tr.eta_seconds, "the eta cleared when the compile ended")?;
    let times = tr.times.ok_or_else(|| fail("@@times"))?;
    equal(2460, times.total_seconds, "@@times total")?;
    equal(Some(2700), times.previous_seconds, "@@times previous")?;
    equal(Some(r"C:\Games\Triforce".to_string()), tr.done_folder.clone(), "@@done")?;
    let steps = tr.reported_steps.clone().ok_or_else(|| fail("the build's steps"))?;
    equal(Some(92.0), steps.get("read"), "make_game's own step times")?;
    equal(Some(77.0), steps.get("finish"), "finish 1:17")?;
    equal(Some(40.0), tr.stage_seconds.get("read"), "read: four lines of 10 s")?;
    check(tr.stage_seconds.get("shaders").is_some(), "the last stage's time at the end")?;
    equal(1.0, tr.stage_progress, "shader progress")?;
    check(events.iter().any(|e| matches!(e, BuildEvent::Plain(l) if l.starts_with("lift: "))), "plain lines are Plain")?;
    equal(
        BuildEvent::Check { ok: false, text: "This is build deadbeef. Triforce supports build e0f3ccfa.".into() },
        build_protocol::parse("@@check bad This is build deadbeef. Triforce supports build e0f3ccfa."),
        "@@check bad",
    )?;
    equal(
        BuildEvent::Error("The builder stopped on an error it did not expect: x".into()),
        build_protocol::parse("@@error The builder stopped on an error it did not expect: x"),
        "@@error",
    )?;
    equal(
        BuildEvent::Times(TimesLine { total_seconds: 10, compile_seconds: 5, previous_seconds: None }),
        build_protocol::parse("@@times 10 5 -1"),
        "@@times without a previous build",
    )?;
    check(
        matches!(
            build_protocol::parse("the shaders were not prepared now (\"Prepare shaders now\" is unticked): the game prepares them at its first start"),
            BuildEvent::NotPrepared(_)
        ),
        "NOT_PREPARED",
    )?;
    equal(BuildEvent::Progress(0.25), build_protocol::parse("@@progress 0.250"), "progress, invariant culture")?;
    check(matches!(build_protocol::parse("@@progress x"), BuildEvent::Plain(_)), "a bad number is a plain line")?;
    equal(Some(3723.0), build_protocol::parse_steps("compile 1:02:03").get("compile"), "h:mm:ss")
}

fn of(e: &BuildEstimate, stage: &str) -> Result<StageEstimate> {
    e.of(stage).cloned().ok_or_else(|| fail(format!("no {stage} in the estimate")))
}

pub fn estimates() -> Result<()> {
    let root = new_root("estimates");
    let none = build_estimator::estimate(&BuildHistory::load(&root.join("nothing")), false, 8, Some(GpuVendor::Nvidia), true);
    check(!none.measured, "no history: a stated range")?;
    equal(secs(1890.0), of(&none, "compile")?.low, "compile's share of the 8-thread range")?;
    check(none.text().contains(" to "), format!("a range in words: {}", none.text()))?;
    let amd = build_estimator::estimate(&BuildHistory::load(&root), false, 16, Some(GpuVendor::Amd), true);
    equal(Duration::from_secs(120 * 60), of(&amd, "shaders")?.high, "AMD's shader step up to 2 hours")?;
    let intel = build_estimator::estimate(&BuildHistory::load(&root), false, 12, Some(GpuVendor::Intel), true);
    equal(Duration::from_secs(240 * 60), of(&intel, "shaders")?.high, "Intel's shader step up to 4 hours (an A750: 4.3 h on v0.6.0)")?;
    let file = json!({
        "format": 1,
        "builds": [{ "when": "2026-11-18 21:00:00", "kind": "build", "modules": 579, "compiled": 579, "compile_seconds": 1800.0, "total_seconds": 2400.0 }],
        "seconds": {},
    });
    std::fs::write(root.join("build_times.json"), file.to_string())?;
    let h = BuildHistory::load(&root);
    equal(1, h.builds.len(), "build_times.json read")?;
    let est = build_estimator::estimate(&h, false, 8, Some(GpuVendor::Nvidia), true);
    check(est.measured, "measured from build_times.json")?;
    equal(secs(1800.0), of(&est, "compile")?.low, "the compile's own time")?;
    equal(100, of(&est, "read")?.low.as_secs_f64().round() as i64, "the rest split by the stages' weights (600 s * 5/30)")?;
    let stages = OrderedSeconds(vec![("read".into(), 90.0), ("lift".into(), 130.0), ("compile".into(), 1500.0), ("finish".into(), 70.0), ("shaders".into(), 600.0)]);
    BuildHistory::record_stages(&root, "build", &stages);
    let est2 = build_estimator::estimate(&BuildHistory::load(&root), false, 8, Some(GpuVendor::Nvidia), true);
    equal(secs(1500.0), of(&est2, "compile")?.low, "the stage record wins")?;
    equal(secs(600.0), of(&est2, "shaders")?.high, "the shader step measured too")?;
    let upd = build_estimator::estimate(&BuildHistory::load(&root), true, 8, Some(GpuVendor::Intel), true);
    equal(secs(600.0), of(&upd, "shaders")?.high, "an update with no update on record: the build's measured shader step, not the stated range")?;
    equal("About 40 minutes".to_string(), est2.text(), "one time in words")?;
    let mut tr = BuildTracker::default();
    tr.feed("@@stage compile Compiling");
    tr.feed("@@eta 300");
    let left = build_clock::remaining(&est2, &mut tr);
    equal(secs(300.0 + 70.0 + 600.0), left, "time left: the compile's eta, then finish and shaders")?;
    equal("About 16 minutes left".to_string(), build_clock::left_text(left), "in words")?;
    equal("Almost done".to_string(), build_clock::left_text(secs(20.0)), "under a minute")?;
    equal("1 h 5 min".to_string(), build_clock::span(Duration::from_secs(65 * 60)), "span")
}

fn one_stage(stage: &str, low: f64, high: f64, measured: bool) -> BuildEstimate {
    BuildEstimate { stages: vec![StageEstimate { stage: stage.into(), low: secs(low), high: secs(high), measured }], measured }
}

/// A stage run second by second on a fake clock: progress(t) said as the game says it (each time the tenth of a percent moves),
/// the shown time left asked each second as the App's tick does. The shown seconds at each second.
fn run_stage(est: &BuildEstimate, stage: &str, progress: impl Fn(f64) -> f64, seconds: usize) -> Vec<f64> {
    let t0 = Utc.with_ymd_and_hms(2026, 11, 22, 10, 0, 0).unwrap();
    let (now, clock) = fake_clock(t0);
    let mut tr = BuildTracker::new(Some(clock));
    tr.feed(&format!("@@stage {stage} x"));
    let mut shown = vec![0.0; seconds + 1];
    let mut said = 0.0;
    for (t, slot) in shown.iter_mut().enumerate() {
        set(&now, at(t0, t as f64));
        let p = (progress(t as f64).clamp(0.0, 1.0) * 1000.0).floor() / 1000.0;
        if p > said {
            said = p;
            tr.feed(&format!("@@progress {p:.3}"));
        }
        *slot = build_clock::remaining(est, &mut tr).as_secs_f64();
    }
    shown
}

fn slow_start(t: f64) -> f64 {
    if t < 3120.0 {
        0.14 * t / 3120.0
    } else {
        0.14 + 0.86 * (t - 3120.0) / 480.0
    }
}

pub fn eta_slow_start() -> Result<()> {
    // (an Intel-like shader step of an hour: the compute pipelines, the first 14 %, take 52 minutes; the rest 8. The rate since
    // the stage began said 4 hours and more there)
    for (est, what) in [(one_stage("shaders", 600.0, 2400.0, false), "the stated range"), (one_stage("shaders", 3600.0, 3600.0, true), "this PC's last time")] {
        let shown = run_stage(&est, "shaders", slow_start, 3600);
        for t in 300..=3600 {
            check(
                shown[t] < 90.0 * 60.0,
                format!("{what}: no hours after the first minutes ({} at {t} s)", build_clock::left_text(secs(shown[t]))),
            )?;
            check(shown[t] <= shown[t - 1] + 1.0, format!("{what}: never up by more than a second a second ({} to {} at {t} s)", shown[t - 1], shown[t]))?;
        }
        check(shown[3540] < 180.0, format!("{what}: near the end it says so: {}", shown[3540]))?;
    }
    // (this PC's own time knows the hour: it is told within a quarter of an hour all the way)
    let measured = run_stage(&one_stage("shaders", 3600.0, 3600.0, true), "shaders", slow_start, 3600);
    for t in (0..=3600).step_by(60) {
        check((measured[t] - (3600 - t) as f64).abs() < 15.0 * 60.0, format!("measured: {} at {t} s", measured[t]))?;
    }
    Ok(())
}

pub fn eta_stall() -> Result<()> {
    // (a 20 minute stage, steady, that sits 10 minutes on one item at 400 s)
    let p = |t: f64| {
        if t < 400.0 {
            t / 1200.0
        } else if t < 1000.0 {
            400.0 / 1200.0
        } else {
            (t - 600.0) / 1200.0
        }
    };
    let shown = run_stage(&one_stage("shaders", 1200.0, 1200.0, true), "shaders", p, 1800);
    let before = shown[400];
    let most = shown[400..1300].iter().cloned().fold(f64::MIN, f64::max);
    check(most - before <= 4.0 * 60.0, format!("the stall and the steps after it add at most 4 minutes: {before} to {most}"))?;
    let least = shown[400..1000].iter().cloned().fold(f64::MAX, f64::min);
    check(least >= before - 120.0, format!("it holds while nothing moves: {least}"))?;
    check((shown[1500] - 300.0).abs() < 120.0, format!("back on time once it moves again: {}", shown[1500]))?;
    check(shown[1790] < 60.0, format!("done at the end: {}", shown[1790]))
}

pub fn eta_steady() -> Result<()> {
    let shown = run_stage(&one_stage("shaders", 1200.0, 1200.0, true), "shaders", |t| t / 1200.0, 1200);
    let mut t = 60;
    while t + 60 <= 1200 {
        let fell = shown[t] - shown[t + 60];
        check(fell > 45.0 && fell < 75.0, format!("a minute a minute ({fell} s at {t} s)"))?;
        check((shown[t] - (1200 - t) as f64).abs() < 60.0, format!("on time: {} at {t} s", shown[t]))?;
        t += 60;
    }
    // (slower than the stated range said: the measured rate takes over and it is told right by the middle)
    let slow = run_stage(&one_stage("shaders", 600.0, 2400.0, false), "shaders", |t| t / 2400.0, 2400);
    for t in (1200..=2340).step_by(60) {
        let left = (2400 - t) as f64;
        check((slow[t] - left).abs() < 0.2 * left + 60.0, format!("slow but steady: {} at {t} s", slow[t]))?;
    }
    for t in 1..=2400 {
        check(slow[t] <= slow[t - 1] + 0.5, format!("never up by more than half a second a second at {t} s"))?;
    }
    Ok(())
}

pub fn eta_other_stages() -> Result<()> {
    let st = |id: &str, s: f64| StageEstimate { stage: id.into(), low: secs(s), high: secs(s), measured: true };
    let est = BuildEstimate { stages: vec![st("read", 90.0), st("lift", 130.0), st("compile", 1500.0), st("finish", 70.0), st("shaders", 600.0)], measured: true };
    let t0 = Utc.with_ymd_and_hms(2026, 11, 22, 10, 0, 0).unwrap();
    let (now, clock) = fake_clock(t0);
    let mut tr = BuildTracker::new(Some(clock.clone()));
    equal(secs(2390.0), build_clock::estimated(&est, &tr), "before the first stage: every stage")?;
    tr.feed("@@stage lift Translating");
    set(&now, at(t0, 30.0));
    equal(secs(100.0 + 1500.0 + 70.0 + 600.0), build_clock::estimated(&est, &tr), "no progress: its estimate less its time")?;
    equal(secs(100.0 + 1500.0 + 70.0 + 600.0), build_clock::remaining(&est, &mut tr), "shown as it is")?;
    set(&now, at(t0, 40.0));
    equal(secs(90.0 + 1500.0 + 70.0 + 600.0), build_clock::remaining(&est, &mut tr), "and counted down")?;
    set(&now, at(t0, 400.0));
    equal(secs(13.0 + 0.25 * 270.0 + 1500.0 + 70.0 + 600.0), build_clock::estimated(&est, &tr), "past its estimate: a tenth of it and a quarter of the time over")?;
    // (steady progress: by its rate)
    let mut lift = BuildTracker::new(Some(clock));
    set(&now, t0);
    lift.feed("@@stage lift Translating");
    for t in 1..=65 {
        set(&now, at(t0, t as f64));
        lift.feed(&format!("@@progress {:.3}", t as f64 / 130.0));
    }
    let e = build_clock::estimated(&est, &lift).as_secs_f64();
    check((e - (65.0 + 1500.0 + 70.0 + 600.0)).abs() < 3.0, format!("half way at its pace: {e}"))?;
    // (the compile by its @@eta, as before; the eta goes with the stage)
    lift.feed("@@stage compile Compiling");
    lift.feed("@@eta 300");
    equal(secs(300.0 + 70.0 + 600.0), build_clock::estimated(&est, &lift), "the compile's eta")?;
    lift.feed("@@stage finish Putting");
    equal(secs(70.0 + 600.0), build_clock::estimated(&est, &lift), "the eta ends with the compile")?;
    equal(1, lift.recent().len(), "a new stage starts its samples over")
}

// ---- the runner ----

/// A test root with fake tools: tools\nx2\make_game.py, and this program as the tools' python.
fn fake_tools(root: &Path) -> TriforceContext {
    let c = ctx(root);
    write(&c.tools_folder().join("nx2").join("make_game.py"), "# fake: the test program plays it");
    write(&c.tools_folder().join("version.txt"), "v9.9.9\n");
    if cfg!(windows) {
        copy_self(&c.tools_folder().join("python"), "python.exe");
    } else {
        copy_self(&c.tools_folder().join("python").join("bin"), "python3");
    }
    c
}

/// An exefs\main header: "NSO0" and a build id at 0x40 (nothing of the game's code).
fn nso_header(build_id_hex: &str) -> Vec<u8> {
    let mut main = vec![0u8; 0x60];
    main[0..4].copy_from_slice(b"NSO0");
    for (i, b) in (0..build_id_hex.len()).step_by(2).map(|i| u8::from_str_radix(&build_id_hex[i..i + 2], 16).unwrap_or(0)).enumerate() {
        main[0x40 + i] = b;
    }
    main
}

fn fake_source(root: &Path) -> Result<GameSource> {
    let src = root.join("dump");
    std::fs::create_dir_all(src.join("romfs"))?;
    std::fs::create_dir_all(src.join("exefs"))?;
    std::fs::write(src.join("exefs").join("main"), nso_header("e0f3ccfaf50065ae"))?;
    game_intake::normalize(&s(&src), None).ok_or_else(|| fail("the fake source"))
}

fn args_file(root: &Path) -> String {
    read(&root.join("fake-make-game-args.txt")).split('\n').collect::<Vec<_>>().join("|")
}

pub fn runner_done() -> Result<()> {
    let root = new_root("runner");
    let c = fake_tools(&root);
    let notes = Arc::new(AtomicUsize::new(0));
    let n = notes.clone();
    c.platform().on_notification_requested(Arc::new(move |_: &LauncherNotification| {
        n.fetch_add(1, Ordering::SeqCst);
    }));
    let src = fake_source(&root)?;
    let out_dir = root.join("Games").join("Triforce");
    let runner = BuildRunner::new(&c);
    let stages: Arc<Mutex<Vec<String>>> = Arc::default();
    let st = stages.clone();
    runner.on_stage_changed(Arc::new(move |_: Option<&str>, to: &str| st.lock().unwrap().push(to.to_string())));
    let lines = Arc::new(AtomicUsize::new(0));
    let l = lines.clone();
    runner.on_line(Arc::new(move |_: &str| {
        l.fetch_add(1, Ordering::SeqCst);
    }));
    let r = runner.run(&BuildRequest::new(src.clone(), &out_dir, "de"), &Cancel::new());
    check(r.success, format!("the build ended well: {:?} / {}", r.failure, runner.details()))?;
    equal(Some(s(&out_dir)), r.folder.clone(), "@@done's folder")?;
    equal("read,lift,compile,finish,shaders".to_string(), stages.lock().unwrap().join(","), "stage events")?;
    equal(Some(s(&out_dir)), c.settings().game_folder(), "GameFolder kept")?;
    equal(Some(format!("{}|", s(&out_dir))), c.settings().mods_built(), "the mods marked as built (none)")?;
    check(notes.load(Ordering::SeqCst) == 1, "a notification for the App")?;
    let fsr = if cfg!(windows) { "|--fsr" } else { "" };
    let work = s(&root.join("build"));
    let romfs = src.romfs.as_deref().map(s).unwrap_or_default();
    let exefs = src.exefs.as_deref().map(s).unwrap_or_default();
    equal(
        format!("--romfs|{romfs}|--exefs|{exefs}|--out|{}|--language|de{fsr}|--work|{work}", s(&out_dir)),
        args_file(&root),
        "make_game's arguments",
    )?;
    check(read(&out_dir.join("triforce_version.txt")).contains(&format!("builder={}", s(&c.builder_exe()))), "HOOKSHOT_BUILDER_EXE passed")?;
    check(read(&runner.log_file()).contains("@@progress 0.500"), "the log file keeps every line")?;
    check(!runner.details().contains("@@progress"), "the details leave progress out")?;
    check(c.work_folder().join(STAGES_FILE).is_file(), "stage times recorded")?;
    equal(Some(2460), r.times.map(|t| t.total_seconds), "times")?;
    check(lines.load(Ordering::SeqCst) > 20, "lines came")?;
    // (an update of the folder: --update, kind update)
    let u = BuildRunner::new(&c).run(&BuildRequest::update(&out_dir), &Cancel::new());
    check(u.success, format!("the update ended well: {:?}", u.failure))?;
    equal(format!("--update|{}{fsr}|--work|{work}", s(&out_dir)), args_file(&root), "update arguments")?;
    check(BuildHistory::load(&c.work_folder()).stages.iter().any(|s| s.kind == "update"), "an update's times kept as an update's")?;
    // (DLSS chosen: the licence's flags; the update of a folder built with DLSS keeps it)
    if cfg!(windows) {
        write(&out_dir.join("ngx").join("nvngx_dlss.dll"), "");
    } else {
        write(&out_dir.join("ngx").join("libnvidia-ngx-dlss.so.310.1.0"), "");
        write(&c.ngx_sdk_folder().join("LICENSE.txt"), "");
    }
    check(Dlss::new(&c).for_build(Some(&out_dir)) && c.settings().dlss(), "a folder built with DLSS is updated with it, and the choice kept")?;
    check(build_runner::arguments(&c, &BuildRequest::update(&out_dir), true)?.iter().any(|a| a == "--accept-nvidia-license"), "the licence flag")
}

pub fn runner_stop() -> Result<()> {
    let root = new_root("runnerstop");
    let c = fake_tools(&root);
    let runner = BuildRunner::new(&c);
    let reading = Arc::new(AtomicBool::new(false));
    let rd = reading.clone();
    runner.on_stage_changed(Arc::new(move |_: Option<&str>, to: &str| {
        if to == "read" {
            rd.store(true, Ordering::SeqCst);
        }
    }));
    let sw = Instant::now();
    let request = BuildRequest::new(fake_source(&root)?, &root.join("Games").join("SLOW"), "en-US");
    let run = {
        let r = runner.clone();
        std::thread::spawn(move || r.run(&request, &Cancel::new()))
    };
    wait_for(Duration::from_secs(20), || reading.load(Ordering::SeqCst));
    check(reading.load(Ordering::SeqCst), "the build reached its first stage")?;
    check(runner.running(), "running")?;
    runner.stop();
    let r = run.join().map_err(|_| fail("the build's thread"))?;
    check(r.cancelled && r.failure.as_deref() == Some("cancelled") && !r.success, format!("stopped: {:?}", r.failure))?;
    equal(Some("read".to_string()), r.stopped_at.clone(), "stopped in its first stage")?;
    check(sw.elapsed() < Duration::from_secs(30), "stopped at once, not after the fake's minute")?;
    let left: Vec<PathBuf> =
        c.platform().find_processes(&["python", "python3"]).into_iter().filter_map(|p| p.exe).filter(|e| e.starts_with(&root)).collect();
    check(left.is_empty(), format!("no fake make_game left running: {left:?}"))
}

pub fn runner_fail() -> Result<()> {
    let root = new_root("runnerfail");
    let c = fake_tools(&root);
    let runner = BuildRunner::new(&c);
    let r = runner.run(&BuildRequest::new(fake_source(&root)?, &root.join("Games").join("FAIL"), "en-US"), &Cancel::new());
    check(!r.success && !r.cancelled, "failed")?;
    equal(Some("The disk is full.".to_string()), r.failure.clone(), "@@error's text")?;
    equal(Some("compile".to_string()), r.stopped_at.clone(), "where")?;
    check(runner.details().contains("clang: error"), "stderr in the details")?;
    let rep = report::for_build(&c, Some(&r), &runner.details(), Some("v9.9.9"), None);
    check(rep.contains("The build stopped at \"Compiling\"") && rep.contains("---- the build's last lines ----"), "the report")?;
    let elsewhere = BuildRunner::new(&c).run(&BuildRequest::new(fake_source(&root)?, &std::env::temp_dir().join("not-in-root"), "en-US"), &Cancel::new());
    equal(Some(c.test_only()), elsewhere.failure, "a test run builds only inside its root")?;
    let no_tools = BuildRunner::new(&ctx(&new_root("runner-notools"))).run(&BuildRequest::update(&root.join("x")), &Cancel::new());
    check(no_tools.failure.as_deref().is_some_and(|f| f.contains("tools")), "no tools: said")
}

// ---- a made-up built game folder (the C# read the owner's D:\src\triforce-test-game) ----

/// A built game folder outside every check's test root: the game's program (a few bytes of text), triforce_version.txt, the
/// kept .triforce_exefs\main (a made-up header of the supported build) and romfs.
fn test_game() -> PathBuf {
    let g = base().join("made-up-test-game");
    if cfg!(windows) {
        write(&g.join("Triforce.exe"), "not a program");
    } else {
        write(&g.join("triforce"), "not a program");
        write(&g.join("image.bin"), "not an image");
    }
    write(&g.join("triforce_version.txt"), "version=v0.1.0\nbuilder=x\n");
    write(&g.join("language.txt"), "# the language the game was built in\nen-US\n");
    std::fs::create_dir_all(g.join(".triforce_exefs")).expect("folder");
    std::fs::write(g.join(".triforce_exefs").join("main"), nso_header("e0f3ccfaf50065ae00000000000000000000000000000000")).expect("main");
    std::fs::create_dir_all(g.join("romfs")).expect("romfs");
    g
}

pub fn game_folder() -> Result<()> {
    let c = ctx(&new_root("game"));
    let tg = test_game();
    let game = Game::new(&c);
    equal(Some(tg.join(if cfg!(windows) { "Triforce.exe" } else { "triforce" })), game.find_exe(Some(&tg)), "the game's program")?;
    let info = game.describe(&tg);
    equal(Some("v0.1.0".to_string()), info.version.clone(), "triforce_version.txt")?;
    check(info.kept, "keeps .triforce_exefs and romfs")?;
    check(!info.dlss, "no DLSS")?;
    check(info.language.as_deref().is_none_or(|l| languages::find(Some(l)).is_some()), "language.txt")?;
    check(!game.is_running(&tg), "not running (test root: only programs inside it count)")?;
    check(game.play(&tg).is_none(), "Play refused outside the test root")?;
    equal(None, game.find_exe(Some(&tg.join("romfs"))), "no game in romfs")
}

/// A made-up .nup: its header and title table alone (the base game's title id at version 0 and an update at v131072).
fn made_up_nup(path: &Path) -> Result<()> {
    let mut b = vec![0u8; 0xb0 + 2 * 0x40];
    b[0..4].copy_from_slice(b"NUP\x01");
    let len = b.len() as i64;
    b[0x40..0x48].copy_from_slice(&len.to_le_bytes());
    b[0x80..0x84].copy_from_slice(b"TOC\x01");
    b[0x84..0x88].copy_from_slice(&2u32.to_le_bytes());
    b[0xb0..0xb8].copy_from_slice(&0x0400486024dec000u64.to_le_bytes());
    b[0xb0 + 0x14..0xb0 + 0x18].copy_from_slice(&0u32.to_le_bytes());
    b[0xf0..0xf8].copy_from_slice(&0x0400486024dec800u64.to_le_bytes());
    b[0xf0 + 0x14..0xf0 + 0x18].copy_from_slice(&131072u32.to_le_bytes());
    std::fs::write(path, b)?;
    Ok(())
}

pub fn intake() -> Result<()> {
    let root = new_root("intake");
    let tg = test_game();
    let src = game_intake::normalize(&s(&tg), None).ok_or_else(|| fail("the game folder"))?;
    equal(SourceKind::Folders, src.kind, "a built game folder is a source")?;
    equal(Some(tg.join(".triforce_exefs")), src.exefs.clone(), "its kept exefs")?;
    let q = game_intake::quick(&src);
    check(q.ok && q.build_id.as_deref().is_some_and(|b| b.starts_with("e0f3ccfa")) && q.final_(), format!("the supported build, read without tools: {}", q.text))?;
    let via_romfs = game_intake::normalize(&s(&tg.join("romfs")), None).ok_or_else(|| fail("via romfs"))?;
    equal(src.exefs.clone(), via_romfs.exefs, "the romfs folder finds its exefs")?;
    let nup = root.join("made-up [0400486024dec000][v131072].nup");
    made_up_nup(&nup)?;
    let n = game_intake::normalize(&s(&nup), None).ok_or_else(|| fail("the .nup"))?;
    equal(SourceKind::Nup, n.kind, ".nup")?;
    let nq = game_intake::quick(&n);
    check(nq.ok && nq.titles.as_ref().is_some_and(|t| t.iter().any(|t| t.id == "0400486024dec000")), format!("the .nup's header reads: {}", nq.text))?;
    check(!nq.final_(), "a .nup still needs the tools' check")?;
    equal(Some(131072), nq.titles.as_ref().and_then(|t| t.first()).map(|t| t.version), "the newest title first")?;
    // (NX2navi's packed romfs)
    let navi = root.join("navi");
    write(&navi.join("romfs").join("romfs.bin"), "packed");
    std::fs::create_dir_all(navi.join("exefs"))?;
    std::fs::copy(tg.join(".triforce_exefs").join("main"), navi.join("exefs").join("main"))?;
    let navi_src = game_intake::normalize(&s(&navi), None).ok_or_else(|| fail("navi"))?;
    equal(game_intake::PACKED_ROMFS.to_string(), game_intake::quick(&navi_src).text, "packed romfs refused")?;
    // (another build)
    let other = root.join("other");
    std::fs::create_dir_all(other.join("romfs"))?;
    std::fs::create_dir_all(other.join("exefs"))?;
    std::fs::write(other.join("exefs").join("main"), nso_header("deadbeef"))?;
    let oq = game_intake::quick(&game_intake::normalize(&s(&other), None).ok_or_else(|| fail("other"))?);
    equal("This is build deadbeef. Triforce supports build e0f3ccfa.".to_string(), oq.text.clone(), "the wrong version, in make_game's words")?;
    check(game_intake::is_wrong_version(&oq.text), "said as the wrong version")?;
    let half = game_intake::normalize(&s(&other.join("romfs")), None).ok_or_else(|| fail("half"))?;
    check(half.complete(), "romfs with its exefs beside it")?;
    let lonely = root.join("lonely").join("romfs");
    std::fs::create_dir_all(&lonely)?;
    let l = game_intake::normalize(&s(&lonely), None).ok_or_else(|| fail("lonely"))?;
    equal(Some("exefs"), l.missing(), "the exefs is still to be chosen")?;
    equal(None, game_intake::normalize(&s(&root.join("nothing-here")), None), "nothing")?;
    let not_nup = root.join("x.nup");
    write(
        &not_nup,
        "not a package at all, longer than the header is......................................................................................................................",
    );
    check(!game_intake::quick(&game_intake::normalize(&s(&not_nup), None).ok_or_else(|| fail("x.nup"))?).ok, "a file that is no .nup")?;
    let space = GameIntake::new(&ctx(&root)).space(&root);
    check(space.free.is_some_and(|f| f > 0) && space.text().starts_with("Takes 60 GB while building, about 24 GB after."), space.text())
}

pub fn intake_check() -> Result<()> {
    let root = new_root("intakecheck");
    let tg = test_game();
    let src = game_intake::normalize(&s(&tg), None).ok_or_else(|| fail("the game folder"))?;
    let no_tools = GameIntake::new(&ctx(&new_root("intake-notools"))).check(&src, &Cancel::new())?;
    check(no_tools.tools_missing && !no_tools.ok, "no tools: said so")?;
    let c = fake_tools(&root);
    let r = GameIntake::new(&c).check(&src, &Cancel::new())?;
    check(r.ok && r.build_id.as_deref() == Some("e0f3ccfa"), format!("make_game --check's @@check ok: {}", r.text))
}
