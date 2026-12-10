//! Settings > Find my best settings. ((Triforce, 12-07) the second version, tf_logic::bench_advice: the owner, "our benchmark
//! sucks. It doesn't actually help people at all. And the settings recommended usually dont help the user at all")
//!
//! 1. The player picks a goal (the page's goal screen: Smooth 60, High refresh, Best looking at 60).
//! 2. The game runs its benchmark mode (it loads the newest save by itself, visits four places with its panel on screen):
//!    each place measured as it turns, then on a still view with the tests the goal needs switched live one by one
//!    (bench_advice::plan; tf_logic::benchmark::Benchmark::run_with).
//! 3. The results: what limits each place (the graphics card, the processor, shaders being built), every test with what it
//!    measured, the ones that helped picked (the least visible first, only as many as the goal needs), each place now and
//!    with the picks. The player applies all or some.
//! 4. "Apply and check" runs the tour again with them: the result is measured, not promised; "Put mine back" undoes it.
//! 5. Settings that need a restart (Foliage, Texture detail, Frame generation) are a follow-up run each, on request.
//!
//! An older game (no live tests) still gets its places measured and the goal's frame rate cap.
use super::core::save_pic_url;
use super::{h, Backend, Registry};
use crate::log;
use anyhow::Result;
use serde_json::{json, Value};
use std::collections::HashMap;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, OnceLock};
use std::time::{Duration, Instant};
use tf_features::game_options::game_options_schema as schema;
use tf_features::game_options::GameOptionValues;
use tf_logic::bench_advice::{self, Advice, Effect, Goal, Pc, Trial, Verdict};
use tf_logic::benchmark::{self, bench_ini, BenchRun, Benchmark, BenchmarkException, BenchmarkProgress, RunSpec, SettingChange};
use tf_logic::build::build_times::build_clock;
use tf_logic::game::Game;
use tf_logic::gpu::gpus;
use tf_logic::saves::Saves;
use tf_logic::{Cancel, Cancelled};

#[derive(Default)]
pub(crate) struct State {
    /// The run on its way (C#: benchCts).
    cancel: Mutex<Option<Cancel>>,
    runs: Mutex<Runs>,
    /// ((Triforce, 11-26) set while a run is on its way: two clicks on Start ran two, and the second backed up the options the
    /// first had already changed, so the player's own settings were not put back)
    busy: AtomicBool,
    /// (C#: RegisterBench's RestoreIfLeft, once)
    restored: OnceLock<()>,
}

/// The benchmark's last results, for the page and for Apply.
#[derive(Default)]
struct Runs {
    goal: Option<Goal>,
    pc: Pc,
    /// The options file when the run started (the tests were planned from it).
    now: HashMap<String, i32>,
    trials: Vec<Trial>,
    run: Option<BenchRun>,
    /// The follow-up runs' effects (restart settings).
    extra: Vec<Effect>,
    advice: Option<Advice>,
    /// The check run after Apply, the rows Apply wrote, and the tests the player had ticked.
    check: Option<BenchRun>,
    applied: Vec<SettingChange>,
    applied_picks: Vec<String>,
    /// The game took live tests (else an older game).
    v2: bool,
    last: Option<String>,
}

/// What a run is for.
#[derive(Clone)]
enum Kind {
    /// The first run, with its goal's tests.
    First { goal: Goal, helper_test: bool },
    /// A restart setting's follow-up run.
    Follow(Trial),
    /// The check run after Apply.
    Check,
}

fn lock<T>(m: &Mutex<T>) -> std::sync::MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

pub(super) fn register(r: &mut Registry) {
    r.on("bench", |b, _| {
        b.bench_restore_if_left();
        bench_goal(b);
        Ok(())
    });
    r.on_async("bench.go", |b, m| {
        let goal = m.get("goal").and_then(Value::as_str).and_then(Goal::from_id);
        let helper_test = m.get("helpers").and_then(Value::as_bool).unwrap_or(false);
        match goal {
            Some(goal) => run_bench(b, Kind::First { goal, helper_test }),
            None => Ok(()),
        }
    });
    r.on_async("bench.follow", |b, m| {
        let id = m.get("id").and_then(Value::as_str).unwrap_or("").to_string();
        let t = lock(&b.bench.runs).advice.as_ref().and_then(|a| a.followups.iter().find(|t| t.id == id).cloned());
        match t {
            Some(t) => run_bench(b, Kind::Follow(t)),
            None => Ok(()),
        }
    });
    r.on("benchstop", |b, _| {
        if let Some(c) = lock(&b.bench.cancel).as_ref() {
            c.cancel();
        }
        Ok(())
    });
    r.on_async("benchapply", |b, m| {
        let picks: Vec<String> = m.get("picks").and_then(Value::as_array).map(|a| a.iter().filter_map(Value::as_str).map(str::to_string).collect()).unwrap_or_default();
        let check = m.get("check").and_then(Value::as_bool).unwrap_or(false);
        apply_bench(b, &picks, check)
    });
    r.on("bench.undo", |b, _| undo_bench(b));
    r.on("bench.results", |b, _| send_bench_results(b));
}

impl Backend {
    /// A run cut off last time: the player's options back first (C#: RegisterBench's Benchmark.RestoreIfLeft, at the start).
    /// Once a run: Backend::new calls it (the first settings state and benchmark command call it too, and find it done).
    pub(crate) fn bench_restore_if_left(&self) {
        self.bench.restored.get_or_init(|| Benchmark::new(&self.ctx).restore_if_left());
    }

    /// The benchmark card's state for the Settings page (C#: BenchState).
    pub(crate) fn bench_state(&self) -> Value {
        self.bench_restore_if_left();
        let g = self.game_dir();
        let exe = g.as_deref().and_then(|g| Game::new(&self.ctx).find_exe(Some(g)));
        let ready = exe.as_ref().is_some_and(|e| Benchmark::new(&self.ctx).ready(e));
        let runs = lock(&self.bench.runs);
        let last = if !ready && g.is_some() {
            "Comes with the next update: your game was built before the benchmark existed.".to_string()
        } else {
            runs.last.clone().unwrap_or_else(|| "Not run yet on this PC".to_string())
        };
        json!({"available": g.is_some(), "ready": ready, "last": last, "results": runs.run.is_some()})
    }
}

fn pc_of(b: &Backend, g: &std::path::Path) -> Pc {
    Pc { dlss: gpus::has_nvidia() && Game::new(&b.ctx).has_dlss(g), display_hz: Benchmark::display_hz() }
}

fn options_now(g: &std::path::Path) -> HashMap<String, i32> {
    bench_ini::read(&g.join(schema::FILE_NAME))
}

/// "about 3 minutes" for a run of so many seconds.
fn about(seconds: u32) -> String {
    let m = (seconds as f64 / 60.0 * 2.0).round() / 2.0;
    if m <= 1.0 {
        "about a minute".into()
    } else if m.fract() != 0.0 {
        format!("about {}½ minutes", m.trunc())
    } else {
        format!("about {m} minutes")
    }
}

/// The goal screen: the three goals, what each does and about how long it takes on this PC.
fn bench_goal(b: &Arc<Backend>) {
    let Some(g) = b.game_dir() else {
        b.toast("Build the game first.", Some("error"));
        return;
    };
    if lock(&b.bench.cancel).is_some() {
        b.go("brun");
        return;
    }
    let bm = Benchmark::new(&b.ctx);
    let exe = Game::new(&b.ctx).find_exe(Some(g.as_path()));
    if !exe.as_ref().is_some_and(|e| bm.ready(e)) {
        b.toast("The benchmark comes with the next update: your game was built before it existed.", Some("error"));
        return;
    }
    let v2 = exe.as_ref().is_some_and(|e| bm.takes_trials(e));
    let pc = pc_of(b, &g);
    let now = options_now(&g);
    let goal = |goal: Goal, line: &str| {
        let n = if v2 { bench_advice::plan(goal, &now, pc).len() } else { 0 };
        json!({
            "id": goal.id(), "name": goal.name(pc.display_hz), "line": line,
            "est": about(bench_advice::estimate_seconds(n, benchmark::PLACES.len(), false)),
            "tests": n,
        })
    };
    let hz = pc.display_hz;
    let high_line = if hz >= 85 {
        format!("As near to your screen's {hz} Hz as your PC can go, everywhere. Lowers only what measured faster.")
    } else {
        "For a screen of 120 Hz and more. Yours runs at 60, so Smooth 60 is its best.".to_string()
    };
    let last = lock(&b.bench.runs).goal.map(|g| g.id());
    b.send(json!({
        "t": "bench", "phase": "goal",
        "goals": [
            goal(Goal::Smooth60, "Every place at 60 or above, as steady as your PC can hold it. Lowers only what measured faster."),
            goal(Goal::HighRefresh, &high_line),
            goal(Goal::Looks, "Turns up what your PC has room for, while every place still holds 60."),
        ],
        "high": hz >= 85,
        "pick": last.unwrap_or(if hz >= 85 { "high" } else { "smooth60" }),
        "v2": v2,
        "helpersEst": "about 1 minute more",
    }));
    b.go("bgoal");
}

fn run_bench(b: &Arc<Backend>, kind: Kind) -> Result<()> {
    b.bench_restore_if_left();
    let Some(g) = b.game_dir() else { return Ok(()) };
    if !matches!(kind, Kind::First { .. }) && lock(&b.bench.runs).run.is_none() {
        return Ok(());
    }
    if b.bench.busy.compare_exchange(false, true, Ordering::SeqCst, Ordering::SeqCst).is_err() {
        return Ok(());
    }
    // (C#: try/finally: free again whatever happens, a panic included)
    struct Free<'a>(&'a AtomicBool);
    impl Drop for Free<'_> {
        fn drop(&mut self) {
            self.0.store(false, Ordering::SeqCst);
        }
    }
    let _free = Free(&b.bench.busy);
    run_bench_one(b, &g, kind)
}

fn run_bench_one(b: &Arc<Backend>, g: &std::path::Path, kind: Kind) -> Result<()> {
    let bm = Benchmark::new(&b.ctx);
    let exe = Game::new(&b.ctx).find_exe(Some(g));
    let v2 = exe.as_ref().is_some_and(|e| bm.takes_trials(e));
    let pc = pc_of(b, g);
    let now = options_now(g);
    let (spec, pass, hint_tests) = match &kind {
        Kind::First { goal, helper_test } => {
            let trials = if v2 { bench_advice::plan(*goal, &now, pc) } else { Vec::new() };
            let n = trials.len();
            let spec = RunSpec { helper_test: *helper_test, trials, seconds: Some(bench_advice::PLACE_SECONDS), ..Default::default() };
            (spec, format!("{} · {}", goal.name(pc.display_hz), if n == 0 { "measuring your settings".to_string() } else { format!("{n} setting{} to test", if n == 1 { "" } else { "s" }) }), n)
        }
        Kind::Follow(t) => (
            RunSpec { keys: t.sets.clone(), seconds: Some(bench_advice::PLACE_SECONDS), log_name: "run-followup.log".into(), ..Default::default() },
            format!("Testing {} · it needs its own run", t.name),
            0,
        ),
        Kind::Check => (
            RunSpec { seconds: Some(bench_advice::PLACE_SECONDS), log_name: "run-check.log".into(), ..Default::default() },
            "Checking your new settings".to_string(),
            0,
        ),
    };
    let est = bench_advice::estimate_seconds(hint_tests, benchmark::PLACES.len(), spec.helper_test) as f64;
    let cancel = Cancel::new();
    *lock(&b.bench.cancel) = Some(cancel.clone());
    let pic = Saves::new(&b.ctx).newest(g).map(|newest| save_pic_url(&newest));
    let t0 = Instant::now();
    let hint = format!(
        "{}. The game shows where it is and the frame rate. Leave the controls alone; Esc in the game, or Stop here, ends it.",
        about(est as u32).replacen('a', "A", 1)
    );
    let running = |line: &str| {
        let took = t0.elapsed();
        b.send(json!({
            "t": "bench", "phase": "run",
            "pass": pass,
            "frac": f64::min(0.97, took.as_secs_f64() / est), "fps": null,
            "place": {"name": "Running in the game window", "img": pic},
            "line": format!("{line} · {}", build_clock::span(took)),
            "hint": hint,
        }));
    };
    running("Starting the game");
    // (C#: try/finally: the run is over whatever happens, a panic included, and the settings card shows it)
    struct Over<'a>(&'a Backend);
    impl Drop for Over<'_> {
        fn drop(&mut self) {
            *lock(&self.0.bench.cancel) = None;
            self.0.refresh_settings_state();
        }
    }
    let _over = Over(b);
    let last: Mutex<Option<Instant>> = Mutex::new(None);
    let progress = |p: &BenchmarkProgress| {
        {
            let mut last = lock(&last);
            if last.is_some_and(|t| t.elapsed() < Duration::from_millis(900)) {
                return;
            }
            *last = Some(Instant::now());
        }
        running(&bench_line(&p.text));
    };
    let done = (|| -> Result<()> {
        let run = bm.run_with(g, &spec, Some(&progress), &cancel)?;
        {
            let mut runs = lock(&b.bench.runs);
            match &kind {
                Kind::First { goal, .. } => {
                    *runs = Runs { goal: Some(*goal), pc, now: now.clone(), trials: spec.trials.clone(), v2, last: runs.last.take(), ..Default::default() };
                    runs.run = Some(run);
                }
                Kind::Follow(t) => {
                    if let Some(first) = runs.run.as_ref() {
                        let e = bench_advice::followup_effect(first, &run, t);
                        log::write(&format!("benchmark: {} measured {} ({:?})", t.name, e.percent(), e.verdict));
                        runs.extra.retain(|x| x.trial.id != t.id);
                        runs.extra.push(e);
                    }
                }
                Kind::Check => runs.check = Some(run),
            }
            runs.last = Some(format!("Last run {}", chrono::Local::now().format("%-d %b, %H:%M")));
            if !matches!(kind, Kind::Check) {
                readvise(&mut runs);
            }
        }
        send_bench_results(b)?;
        b.sfx("success");
        b.host.activate();
        Ok(())
    })();
    if let Err(e) = done {
        let had = lock(&b.bench.runs).run.is_some() && !matches!(kind, Kind::First { .. });
        b.send(json!({"t": "bench", "phase": "stopped", "back": if had { "bench" } else { "settings" }}));
        if e.downcast_ref::<Cancelled>().is_some() {
            b.toast("Benchmark stopped · your settings are as they were", None);
        } else if let Some(be) = e.downcast_ref::<BenchmarkException>() {
            b.toast(&h(&be.to_string()), Some("error"));
        } else {
            log::write(&format!("benchmark: {e:?}"));
            b.toast(&format!("The benchmark stopped: {}", h(&e.to_string())), Some("error"));
        }
        b.host.activate();
    }
    Ok(())
}

/// The advice again from the runs (after the first run, and after each follow-up run).
fn readvise(runs: &mut Runs) {
    let (Some(goal), Some(run)) = (runs.goal, runs.run.as_ref()) else { return };
    let a = bench_advice::advise(goal, runs.pc, &runs.now, run, &runs.trials, &runs.extra);
    log::write(&format!(
        "benchmark: {}: {}; picked {}",
        goal.id(),
        a.effects.iter().map(|e| format!("{} {} ({:?})", e.trial.name, e.percent(), e.verdict)).collect::<Vec<_>>().join(", "),
        if a.picks.is_empty() { "nothing".to_string() } else { a.picks.join(", ") }
    ));
    runs.advice = Some(a);
}

/// The game's progress lines in plain words ("boot", "scene 2/4 Castle Town Market", "teleport ..."): kept short.
fn bench_line(s: &str) -> String {
    let s = s.trim();
    if s.is_empty() {
        return "Starting the game".to_string();
    }
    // (70 of .NET's chars: UTF-16 units)
    let mut units = 0;
    for (i, c) in s.char_indices() {
        units += c.len_utf16();
        if units > 70 {
            return format!("{}…", &s[..i]);
        }
    }
    s.to_string()
}

/// A number as the C#'s JSON wrote a double: a whole one without ".0".
fn num(x: f64) -> Value {
    if x.fract() == 0.0 && x.abs() < 9.0e15 {
        json!(x as i64)
    } else {
        json!(x)
    }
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

/// A ratio to 3 places, for the page's sums.
fn r3(x: f64) -> Value {
    num((x * 1000.0).round() / 1000.0)
}

/// The helper-thread test as one of the results' tests (its suggestion, from tf_logic's rules), or None.
fn helper_test_row(now: &HashMap<String, i32>, run: &BenchRun) -> Option<(Value, SettingChange)> {
    let hc = Benchmark::recommend_helpers(now, &run.scenes)?;
    let ratios: Vec<(String, f64)> =
        run.scenes.iter().filter_map(|p| p.helpers.as_ref().filter(|h| h.off_fps > 0.0).map(|h| (p.place.clone(), h.on_fps / h.off_fps))).collect();
    let mean = if ratios.is_empty() { 1.0 } else { (ratios.iter().map(|(_, r)| r.ln()).sum::<f64>() / ratios.len() as f64).exp() };
    let row = json!({
        "id": "helpers", "name": "Replay helper threads", "what": "the replay's helper threads, off and on",
        "group": "helpers", "prettier": false, "restart": false,
        "verdict": if hc.changes() { "helps" } else { "nogain" },
        "pct": bench_advice::pct(mean), "mean": r3(mean),
        "places": ratios.iter().map(|(n, r)| json!({"name": n, "ratio": r3(*r), "pct": bench_advice::pct(*r)})).collect::<Vec<_>>(),
        "changes": [{"name": hc.label, "from": bench_label(&hc.key, hc.from, &[], false), "to": bench_label(&hc.key, hc.to, &[], true)}],
        "picked": hc.changes(),
        "note": Benchmark::helper_note(run).trim(),
        "fixed": true,
    });
    Some((row, hc))
}

fn send_bench_results(b: &Backend) -> Result<()> {
    let runs = lock(&b.bench.runs);
    let (Some(run), Some(goal)) = (runs.run.as_ref(), runs.goal) else { return Ok(()) };
    let Some(a) = runs.advice.as_ref() else { return Ok(()) };
    let hz = runs.pc.display_hz;
    let check = runs.check.as_ref();
    let places: Vec<Value> = a
        .places
        .iter()
        .zip(run.scenes.iter())
        .map(|(p, s)| {
            let after = check.and_then(|c| c.scenes.iter().find(|x| x.place == p.name));
            json!({
                "name": p.name,
                "fps": num(round_even(p.fps)), "low": num(round_even(p.low)),
                "fpsWith": num(round_even(p.fps_with)), "lowWith": num(round_even(p.low_with)),
                "limit": p.limit.limit.id(), "shaders": p.limit.shaders,
                "gpuShare": if p.limit.gpu_share >= 0.0 { num((p.limit.gpu_share * 100.0).round()) } else { Value::Null },
                "graph": graph(&s.frame_times),
                "after": after.map(|x| json!({"fps": num(round_even(x.average_fps)), "low": num(round_even(x.one_percent_low)), "graph": graph(&x.frame_times)})),
            })
        })
        .collect();
    let mut tests: Vec<Value> = a
        .effects
        .iter()
        .map(|e| {
            let changes = labelled(&runs.now, &e.trial.sets);
            json!({
                "id": e.trial.id, "name": e.trial.name, "what": e.trial.what, "group": e.trial.group,
                "prettier": e.trial.prettier, "restart": e.trial.restart, "look": e.trial.look,
                "verdict": e.verdict.id(), "pct": e.percent(), "mean": r3(e.mean),
                "places": e.places.iter().map(|p| json!({"name": p.place, "ratio": r3(p.ratio), "pct": bench_advice::pct(p.ratio)})).collect::<Vec<_>>(),
                "changes": changes,
                // (after Apply and check: what the player ticked and applied, not the suggestion)
                "picked": if check.is_some() { runs.applied_picks.contains(&e.trial.id) } else { a.picks.contains(&e.trial.id) },
                "pickable": matches!(e.verdict, Verdict::Helps | Verdict::Free | Verdict::Costs | Verdict::NoGain),
            })
        })
        .collect();
    if let Some((mut row, _)) = helper_test_row(&runs.now, run) {
        if check.is_some() {
            row["picked"] = json!(runs.applied_picks.iter().any(|p| p == "helpers"));
        }
        tests.push(row);
    }
    let follow: Vec<Value> = a
        .followups
        .iter()
        .map(|t| json!({"id": t.id, "name": t.name, "what": t.what, "est": about(bench_advice::estimate_seconds(0, benchmark::PLACES.len(), false))}))
        .collect();
    let cap_now = runs.now.get(benchmark::K_CAP).copied().unwrap_or(0);
    let cap = a.cap.map(|c| {
        json!({"name": "Frame rate cap", "from": bench_label(benchmark::K_CAP, cap_now, &[], false), "to": bench_label(benchmark::K_CAP, c, &[], true), "same": c == cap_now})
    });
    let gpu = run.gpu.clone().or_else(|| gpus::main().map(|g| g.name));
    let took = run.took + check.map(|c| c.took).unwrap_or(Duration::ZERO);
    let mut verdict = a.verdict.clone() + &Benchmark::skipped_note(&run.skipped);
    if !runs.v2 {
        verdict += " Your game is older than the setting tests: update it, and the benchmark also tells you which settings help.";
    }
    let checked = check.map(|c| check_verdict(a, c, goal));
    let auto = runs.now.get(bench_advice::K_AUTO_PC).copied().unwrap_or(0) == 1;
    b.send(json!({
        "t": "bench", "phase": "done",
        "goal": {"id": goal.id(), "name": goal.name(hz), "target": num(a.target)},
        "eb": format!("{} · {}{}", goal.name(hz), build_clock::span(took), gpu.map(|g| format!(" · {g}")).unwrap_or_default()),
        "verdict": verdict,
        "places": places, "tests": tests, "followups": follow, "cap": cap,
        "auto": auto,
        "v2": runs.v2,
        "checked": checked,
        "applied": !runs.applied.is_empty(),
    }));
    Ok(())
}

/// The check run's verdict (HTML): each place before and after, and the goal.
fn check_verdict(a: &Advice, c: &BenchRun, goal: Goal) -> Value {
    let t = a.target;
    let mut before_ok = 0;
    let mut after_ok = 0;
    let mut faster = 0;
    let mut slower = 0;
    for p in &a.places {
        let Some(x) = c.scenes.iter().find(|x| x.place == p.name) else { continue };
        before_ok += bench_advice::meets(p.low, t) as i32;
        after_ok += bench_advice::meets(x.one_percent_low, t) as i32;
        let r = x.average_fps / p.fps.max(0.01);
        if r >= 1.0 + bench_advice::NOISE {
            faster += 1;
        } else if r <= 1.0 - bench_advice::NOISE {
            slower += 1;
        }
    }
    let n = a.places.len();
    let tt = t.round() as i64;
    let worse = goal != Goal::Looks && slower > 0 && faster == 0;
    let text = if worse {
        "Measured with your new settings: slower than before. Put yours back with the button below.".to_string()
    } else if after_ok as usize == n {
        format!("Measured with your new settings: <b>every place holds {tt}</b> (before: {before_ok} of {n}).")
    } else {
        format!("Measured with your new settings: {after_ok} of {n} places hold {tt} (before: {before_ok}).")
    };
    json!({"text": text, "worse": worse})
}

/// A test's rows in the menu's words: name, the value now, the value it sets.
fn labelled(now: &HashMap<String, i32>, sets: &[(String, i32)]) -> Vec<Value> {
    // (a key a test sets twice, as the menu's arrows reach an engine's native AA: its last value, where its first stood)
    let mut last: Vec<(String, i32)> = Vec::new();
    for (k, v) in sets {
        match last.iter_mut().find(|(lk, _)| lk == k) {
            Some(e) => e.1 = *v,
            None => last.push((k.clone(), *v)),
        }
    }
    let all: Vec<SettingChange> = last
        .iter()
        .map(|(k, v)| SettingChange { key: k.clone(), label: bench_advice::label_of(k), from: now.get(k).copied().unwrap_or(0), to: *v })
        .collect();
    let up_now = now.get(benchmark::K_UPSCALER).copied().unwrap_or(0);
    all.iter()
        .filter(|c| c.changes())
        .map(|c| {
            // (the Render resolution's label follows the Upscaler: the test's own when it sets one)
            let ctx = |after: bool| -> Vec<SettingChange> {
                let up = all.iter().find(|u| u.key == benchmark::K_UPSCALER).map(|u| if after { u.to } else { u.from }).unwrap_or(up_now);
                vec![SettingChange { key: benchmark::K_UPSCALER.into(), label: String::new(), from: up, to: up }]
            };
            json!({"name": c.label, "from": bench_label(&c.key, c.from, &ctx(false), false), "to": bench_label(&c.key, c.to, &ctx(true), true)})
        })
        .collect()
}

/// A scene's frame times as a small graph's points (ms; at most 120).
fn graph(ft: &[f64]) -> Value {
    let mut a = Vec::new();
    if ft.is_empty() {
        return Value::Array(a);
    }
    let step = f64::max(1.0, ft.len() as f64 / 120.0);
    let mut i = 0.0;
    while i < ft.len() as f64 {
        // (Math.Round(x, 2): to even, on the hundredths)
        a.push(num(round_even(ft[i as usize] * 100.0) / 100.0));
        i += step;
    }
    Value::Array(a)
}

/// The rows for these picks: the tests' settings, the goal's cap, Auto (this PC) off when needed, the helper threads' row.
fn changes_for(runs: &Runs, now: &HashMap<String, i32>, picks: &[String]) -> Vec<SettingChange> {
    let Some(a) = runs.advice.as_ref() else { return Vec::new() };
    let mut out = bench_advice::changes_of(now, &a.effects, picks, a.cap);
    if picks.iter().any(|p| p == "helpers") {
        if let Some((_, hc)) = runs.run.as_ref().and_then(|r| helper_test_row(now, r)) {
            if hc.changes() {
                out.push(hc);
            }
        }
    }
    out
}

fn backup_of(b: &Backend) -> std::path::PathBuf {
    Benchmark::new(&b.ctx).work_folder().join("before-apply.ini")
}

fn apply_bench(b: &Arc<Backend>, picks: &[String], check: bool) -> Result<()> {
    let Some(g) = b.game_dir() else {
        b.go("settings");
        return Ok(());
    };
    if lock(&b.bench.runs).advice.is_none() {
        b.go("settings");
        return Ok(());
    }
    if Game::new(&b.ctx).is_running(&g) {
        b.toast("Close the game first: it keeps its own settings while it runs.", Some("error"));
        return Ok(());
    }
    if b.bench.busy.load(Ordering::SeqCst) {
        return Ok(());
    }
    // (against the options as they are now: the player may have changed one since the run)
    let now = options_now(&g);
    let changes = changes_for(&lock(&b.bench.runs), &now, picks);
    let ini = g.join(schema::FILE_NAME);
    let backup = backup_of(b);
    if let Some(p) = backup.parent() {
        std::fs::create_dir_all(p)?;
    }
    if ini.is_file() {
        std::fs::copy(&ini, &backup)?;
    } else {
        let _ = std::fs::remove_file(&backup);
    }
    Benchmark::new(&b.ctx).apply(&g, &changes)?;
    log::write(&format!("benchmark: applied {}", changes.iter().map(|c| format!("{}={}", c.key, c.to)).collect::<Vec<_>>().join(", ")));
    {
        let mut runs = lock(&b.bench.runs);
        runs.last = Some(format!("{} · applied", runs.last.as_deref().unwrap_or("Last run")));
        runs.applied = changes.clone();
        runs.applied_picks = picks.to_vec();
        runs.check = None;
    }
    b.refresh_settings_state();
    if check && !changes.is_empty() {
        return run_bench(b, Kind::Check);
    }
    b.go("settings");
    b.toast(
        if changes.is_empty() { "Nothing to change · your settings stay as they are" } else { "<b>&#9670;</b> Applied · the game uses them the next time you play" },
        Some("success"),
    );
    Ok(())
}

/// Put mine back: the options file as it was before Apply.
fn undo_bench(b: &Arc<Backend>) -> Result<()> {
    let Some(g) = b.game_dir() else { return Ok(()) };
    if Game::new(&b.ctx).is_running(&g) {
        b.toast("Close the game first: it keeps its own settings while it runs.", Some("error"));
        return Ok(());
    }
    let backup = backup_of(b);
    let ini = g.join(schema::FILE_NAME);
    if backup.is_file() {
        bench_ini::restore(&backup, &ini)?;
    } else if lock(&b.bench.runs).applied.is_empty() {
        return Ok(());
    } else {
        // (there was no options file before Apply: the rows it wrote go back to what they were)
        let undo: Vec<SettingChange> = lock(&b.bench.runs).applied.iter().map(|c| SettingChange { from: c.to, to: c.from, ..c.clone() }).collect();
        Benchmark::new(&b.ctx).apply(&g, &undo)?;
    }
    log::write("benchmark: the player's settings put back");
    {
        let mut runs = lock(&b.bench.runs);
        runs.applied.clear();
        runs.check = None;
        runs.last = Some(format!("{} · put back", runs.last.as_deref().unwrap_or("Last run").trim_end_matches(" · applied")));
    }
    b.refresh_settings_state();
    b.go("settings");
    b.toast("Your settings are back as they were", Some("success"));
    Ok(())
}

/// The menu's own words for the values the benchmark touches (tf_features::game_options::game_options_schema).
fn bench_label(key: &str, v: i32, all: &[SettingChange], after: bool) -> String {
    if key == benchmark::K_HELPERS {
        // ((Triforce) 11-22: the Debug tab's row, not one of the schema's; gpu/vk/vk_menu.cpp tx_replay_threads)
        return if v == benchmark::HELPERS_OFF {
            "Off".to_string()
        } else if (1..=7).contains(&v) {
            format!("Auto, {} threads", v + 1)
        } else {
            "Automatic".to_string()
        };
    }
    let Some(row) = schema::by_key(key) else {
        // ((Triforce, options_version 8) a merged row's part: Steady frame rate, Frame generation)
        return schema::part(key).map(|p| (p.label)(v)).unwrap_or_else(|| v.to_string());
    };
    if key == benchmark::K_RESOLUTION || key == bench_advice::K_AA {
        // (its label follows the Upscaler: "Quality (67%)" with DLSS / FSR, "67%" without; AA "DLSS's own" under DLSS)
        let up = all.iter().find(|c| c.key == benchmark::K_UPSCALER).map(|u| if after { u.to } else { u.from }).unwrap_or(0);
        return row.label_in(v, Some(&OneValue { key: benchmark::K_UPSCALER, value: up }));
    }
    row.label(v)
}

/// The options with one row set and every other at its default.
struct OneValue {
    key: &'static str,
    value: i32,
}

impl GameOptionValues for OneValue {
    fn get(&self, k: &str) -> i32 {
        if k == self.key {
            self.value
        } else {
            schema::by_key(k).map(|r| r.default()).unwrap_or(0)
        }
    }

    fn raw(&self, k: &str) -> Option<String> {
        (k == self.key).then(|| self.value.to_string())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn progress_lines_are_kept_short() {
        assert_eq!(bench_line(""), "Starting the game");
        assert_eq!(bench_line("  \t "), "Starting the game");
        assert_eq!(bench_line("  scene 2/4 Castle Town Market "), "scene 2/4 Castle Town Market");
        let long = "x".repeat(80);
        assert_eq!(bench_line(&long), format!("{}…", "x".repeat(70)));
        assert_eq!(bench_line(&"y".repeat(70)), "y".repeat(70));
        // (a character past the BMP is two of .NET's: cut before it when it would end past 70)
        let s = format!("{}🎮z", "a".repeat(69));
        assert_eq!(bench_line(&s), format!("{}…", "a".repeat(69)));
    }

    #[test]
    fn graphs_and_numbers_as_the_csharp_wrote_them() {
        assert_eq!(graph(&[]).to_string(), "[]");
        assert_eq!(graph(&[16.666, 17.0, 33.336]).to_string(), "[16.67,17,33.34]");
        // (33.335 is 33.33499.. as a double, but times 100 it is 3333.5 exactly, which goes to even: .NET's Math.Round(33.335, 2)
        // multiplies the same way and gives 33.34 too, asked of dotnet 10)
        assert_eq!(graph(&[33.335]).to_string(), "[33.34]");
        let many: Vec<f64> = (0..240).map(|i| i as f64).collect();
        let g = graph(&many);
        let a = g.as_array().unwrap();
        assert_eq!(a.len(), 120);
        assert_eq!(a[1], json!(2));
        assert_eq!(num(round_even(59.5)).to_string(), "60");
        assert_eq!(num(round_even(60.5)).to_string(), "60");
        assert_eq!(num(0.25).to_string(), "0.25");
    }

    #[test]
    fn helper_rows_are_labelled_as_the_debug_tab() {
        assert_eq!(bench_label(benchmark::K_HELPERS, benchmark::HELPERS_OFF, &[], false), "Off");
        assert_eq!(bench_label(benchmark::K_HELPERS, 3, &[], false), "Auto, 4 threads");
        assert_eq!(bench_label(benchmark::K_HELPERS, 8, &[], false), "Automatic");
        assert_eq!(bench_label("no_such_row", 42, &[], false), "42");
    }

    /// ((Triforce, 12-07) every key the tests set is a row of the game's options (or a merged row's part), so the labels and
    /// the game's live set (vk_menu.cpp, by ini_key) find it.
    #[test]
    fn the_tests_keys_are_the_menus() {
        for k in [
            benchmark::K_UPSCALER,
            benchmark::K_RESOLUTION,
            bench_advice::K_AA,
            bench_advice::K_GRASS,
            bench_advice::K_SHADOWS,
            bench_advice::K_EVIL,
            bench_advice::K_RESHADE,
            bench_advice::K_FOLIAGE,
            bench_advice::K_TEX,
            bench_advice::K_AUTO_PC,
            benchmark::K_CAP,
        ] {
            assert!(schema::by_key(k).is_some(), "{k} is a row's key");
        }
        assert!(schema::part(benchmark::K_FRAME_GEN).is_some());
        for (k, live) in [
            (benchmark::K_UPSCALER, true),
            (benchmark::K_RESOLUTION, true),
            (bench_advice::K_AA, true),
            (bench_advice::K_GRASS, true),
            (bench_advice::K_SHADOWS, true),
            (bench_advice::K_EVIL, true),
            (bench_advice::K_RESHADE, true),
            (bench_advice::K_FOLIAGE, false),
            (bench_advice::K_TEX, false),
        ] {
            assert_eq!(schema::by_key(k).map(|r| !r.restart), Some(live), "{k}: live {live}");
        }
        let now = HashMap::new();
        let rows = labelled(&now, &[(benchmark::K_UPSCALER.into(), 1), (benchmark::K_RESOLUTION.into(), 3)]);
        assert_eq!(rows[0]["to"], "NVIDIA DLSS");
        assert_eq!(rows[1]["to"], "Quality (67%)", "the resolution named by the test's own upscaler");
        assert_eq!(about(95), "about 1½ minutes");
        assert_eq!(about(200), "about 3½ minutes");
        assert_eq!(about(50), "about a minute");
    }
}
