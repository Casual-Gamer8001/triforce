//! Ports `launcher/Logic/Benchmark.cs`: "Find my best settings" (DESIGN 12): the game visits four places by itself, twice (the
//! player's settings uncapped, then with an upscaler), the frame rates are read from its results, and a small rule table says
//! what to change.
//!
//! Safety, in this order:
//!   * the saves: the game runs on a COPY of the game folder's user\ (--user <copy>), so whatever it writes goes there and the
//!     player's own saves are never touched (no switch in the game needed: the host takes --user, as the lab scripts use it);
//!   * the options file: triforce_options.ini (beside the game's exe, where the game reads it) is copied aside first and put
//!     back afterwards whatever happens; a "restore.txt" marker in the work folder lets the next launcher start put it back if
//!     this one was killed in the middle (restore_if_left);
//!   * the game: refused while the player's game runs; the benchmark's own game is closed at the end, and on Stop.
//!
//! The game's switches it uses are its own test hooks: HOS_OOT_CHEATS=1 (the teleports, "!cheat 1000+n" through
//! HOS_INPUT_LIVE, host/hos_main.c oot_destinations), HOS_OOT_PROTECT_HEARTS=1, HOS_INPUT_LIVE (presses: title, Continue,
//! Load). Blocking calls (threads, not async): run_once on a worker; Stop is the Cancel.

use std::collections::HashMap;
use std::fmt;
use std::io::Write;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::{Arc, Mutex, OnceLock};
use std::time::{Duration, Instant, SystemTime};

use anyhow::Result;
use serde_json::Value;

use crate::build::build_runner::read_lines;
use crate::cancel::{Cancel, Cancelled};
use crate::game::Game;
use crate::gpu::gpus;
use crate::paths;
use crate::saves::Saves;
use crate::triforce_context::TriforceContext;

/// BenchmarkException: a sentence for the player.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct BenchmarkException(pub String);
impl fmt::Display for BenchmarkException {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.0)
    }
}
impl std::error::Error for BenchmarkException {}

fn fail<T>(message: impl Into<String>) -> Result<T> {
    Err(BenchmarkException(message.into()).into())
}

/// A benchmark to run (the old interface).
#[derive(Debug, Clone, PartialEq)]
pub struct BenchmarkRequest {
    /// The game folder.
    pub game_folder: String,
    /// Try an upscaler too.
    pub try_upscaler: bool,
    /// The time at each place (None: the game's own).
    pub per_place: Option<Duration>,
}

impl BenchmarkRequest {
    /// A request for a game folder (an upscaler tried, the game's own time at each place).
    pub fn new(game_folder: impl Into<String>) -> Self {
        Self { game_folder: game_folder.into(), try_upscaler: true, per_place: None }
    }
}

/// Where it is: phase "boot" | "next" | "place" | "done" (run_once reports "run"); fraction of the whole run.
#[derive(Debug, Clone, PartialEq)]
pub struct BenchmarkProgress {
    /// The phase.
    pub phase: String,
    /// The place.
    pub place: String,
    /// The pass.
    pub pass: i32,
    /// Of how many passes.
    pub passes: i32,
    /// The fps there, when known.
    pub fps: Option<f64>,
    /// Of the whole run.
    pub fraction: f64,
    /// The line to show.
    pub text: String,
}

/// One place's measurement: average fps and the 1 % low (low_is_window: the game had no 1 % line, so it is the slowest 5 s
/// average).
#[derive(Debug, Clone, PartialEq, Default)]
pub struct PlaceResult {
    /// The place's name.
    pub place: String,
    /// Its average fps.
    pub average_fps: f64,
    /// Its 1 % low.
    pub one_percent_low: f64,
    /// The low is the slowest 5 s window.
    pub low_is_window: bool,
    /// Its 0.1 % low.
    pub low01: f64,
    /// Its frame times (ms).
    pub frame_times: Vec<f64>,
    /// ((Triforce) 11-22) the helper-thread test's two halves of this place (None: not tested).
    pub helpers: Option<HelperHalves>,
    /// ((Triforce, 12-07) results version 2) the panned window's time per frame, split: the graphics card's, the frame's
    /// preparation, the waits for shaders (None: an older game).
    pub split: Option<Window>,
    /// ((Triforce, 12-07) the still view's baseline the tests are measured against (None: no tests asked).
    pub still: Option<Window>,
    /// ((Triforce, 12-07) each live test on the same still view (bench_advice).
    pub trials: Vec<TrialWindow>,
    /// The longest frame (ms; 0 not known).
    pub max_ms: f64,
}

/// ((Triforce, 12-07) One measured window of the game's results v2: its frame rate and 1 % low, and its time per game frame
/// (ms): the whole frame, the graphics card busy, the processor preparing it (the replay recording and presenting), the
/// replay's waits for pipelines and for shader translations. -1: not known (no GPU timestamps; no frame in the window).
#[derive(Debug, Clone, PartialEq, Default)]
pub struct Window {
    /// Average fps.
    pub fps: f64,
    /// 1 % low.
    pub low1: f64,
    /// Time per frame (ms).
    pub frame_ms: f64,
    /// The graphics card's (ms).
    pub gpu_ms: f64,
    /// The processor's frame preparation (ms).
    pub prep_ms: f64,
    /// Waits for pipelines (ms).
    pub pipe_ms: f64,
    /// Waits for shader translations (ms).
    pub shader_ms: f64,
    /// Frames counted.
    pub frames: f64,
}

/// ((Triforce, 12-07) A live test's window: its name (as the launcher asked it), its figures, and whether the game took
/// its settings.
#[derive(Debug, Clone, PartialEq, Default)]
pub struct TrialWindow {
    /// The test's name.
    pub name: String,
    /// Its window.
    pub w: Window,
    /// The game took (some of) its settings.
    pub applied: bool,
    /// How many of its settings the game took (None: not said; -1 one was no row's key, -2 no answer in time).
    pub taken: Option<i32>,
    /// Its own baseline: the still view just before it, the test before it put back (None: an older game; the still view's).
    pub base: Option<Window>,
}

/// ((Triforce) 11-22) A place measured twice in a row by the helper-thread test (host/hos_bench.c HOS_BENCH_HELPERS): the replay
/// helper threads off and on, the tuner out of the way; on_first: the order (it turns from place to place).
#[derive(Debug, Clone, PartialEq, Default)]
pub struct HelperHalves {
    /// Off: average fps.
    pub off_fps: f64,
    /// Off: 1 % low.
    pub off_low: f64,
    /// On: average fps.
    pub on_fps: f64,
    /// On: 1 % low.
    pub on_low: f64,
    /// On was measured first.
    pub on_first: bool,
    /// Off: frame times.
    pub off_times: Vec<f64>,
    /// On: frame times.
    pub on_times: Vec<f64>,
}

impl HelperHalves {
    /// "on" faster by more than the margin: +1; slower by more: -1; else 0 (too close to tell).
    pub fn verdict(&self) -> i32 {
        if self.on_fps >= self.off_fps * HELPER_MARGIN {
            1
        } else if self.off_fps >= self.on_fps * HELPER_MARGIN {
            -1
        } else {
            0
        }
    }
}

/// One benchmark run as the game wrote it.
#[derive(Debug, Clone, PartialEq, Default)]
pub struct BenchRun {
    /// The places measured.
    pub scenes: Vec<PlaceResult>,
    /// The GPU the game ran on.
    pub gpu: Option<String>,
    /// The run was stopped.
    pub stopped: bool,
    /// The game's error.
    pub error: Option<String>,
    /// How long it took.
    pub took: Duration,
    /// ((Triforce, 11-19) the places the game would not take Link to, left out (host/hos_bench.c skip_scene).
    pub skipped: Vec<String>,
    /// ((Triforce) 11-22) the helper-thread test: None not asked for; 0 asked, but the game had no helper threads to test (a PC
    /// Automatic gives none); else the threads it tested.
    pub helper_threads: Option<i32>,
    /// ((Triforce, 12-07) the results' version (1: before the live tests).
    pub version: i32,
    /// ((Triforce, 12-07) the game had the graphics card's timings (None: an older game).
    pub gpu_time: Option<bool>,
    /// ((Triforce, 12-07) the live tests the game was asked for.
    pub trials_asked: i32,
}

/// ((Triforce, 12-07) What one run of the game measures: the upscaler pass of the first version, the helper-thread test, the
/// live tests (bench_advice::plan), rows set for the whole run (a restart setting's follow-up run: written into the options
/// file before the game starts), and the windows' lengths.
#[derive(Debug, Clone, Default)]
pub struct RunSpec {
    /// The first version's second pass: an upscaler at Quality.
    pub upscaler: Option<UpscalerPass>,
    /// The helper-thread test.
    pub helper_test: bool,
    /// The live tests (HOS_BENCH_TRIALS).
    pub trials: Vec<crate::bench_advice::Trial>,
    /// Rows set for the whole run, over the player's.
    pub keys: Vec<(String, i32)>,
    /// Each place's panned window (s; None: the game's own 15).
    pub seconds: Option<u32>,
    /// Each test's window (s).
    pub trial_seconds: Option<u32>,
    /// The game's log's name in the work folder ("run.log" when empty).
    pub log_name: String,
}

/// A setting the benchmark would change: its triforce_options.ini key, the menu's row name, the value now and the
/// recommended one (the App shows them with the menu's own labels).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SettingChange {
    /// The options file's key.
    pub key: String,
    /// The menu's row name.
    pub label: String,
    /// The value now.
    pub from: i32,
    /// The recommended value.
    pub to: i32,
}

impl SettingChange {
    fn new(key: &str, label: &str, from: i32, to: i32) -> Self {
        Self { key: key.into(), label: label.into(), from, to }
    }

    /// Does it change anything?
    pub fn changes(&self) -> bool {
        self.from != self.to
    }
}

/// A whole benchmark (the old interface).
#[derive(Debug, Clone, PartialEq)]
pub struct BenchmarkResult {
    /// The first pass.
    pub pass1: Vec<PlaceResult>,
    /// The second pass.
    pub pass2: Option<Vec<PlaceResult>>,
    /// Its upscaler's name.
    pub pass2_name: Option<String>,
    /// The settings recommended.
    pub recommended: Vec<SettingChange>,
    /// The verdict (HTML).
    pub summary: String,
    /// How long it took.
    pub took: Duration,
}

/// IBenchmarkRunner: a benchmark, and its recommendations applied.
pub trait BenchmarkRunner {
    /// One run, then the rules.
    fn run_benchmark(&self, request: &BenchmarkRequest, progress: Option<&dyn Fn(&BenchmarkProgress)>, cancel: &Cancel) -> Result<BenchmarkResult>;
    /// The recommended rows into the game folder's options file.
    fn apply(&self, game_folder: &Path, changes: &[SettingChange]) -> Result<()>;
}

/// A place of the tour, and its teleport.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct BenchPlace {
    /// Its name.
    pub name: &'static str,
    /// Its "!cheat" number.
    pub teleport: i32,
}

/// The tour (host/hos_main.c oot_destinations: 0 Kokiri Forest, 1 Hyrule Field, 3 Market, 7 Lake Hylia): open field, a crowd,
/// foliage, water.
pub const PLACES: [BenchPlace; 4] = [
    BenchPlace { name: "Hyrule Field", teleport: 1001 },
    BenchPlace { name: "Castle Town Market", teleport: 1003 },
    BenchPlace { name: "Kokiri Forest", teleport: 1000 },
    BenchPlace { name: "Lake Hylia", teleport: 1007 },
];

// the options file's keys (gpu/vk/vk_menu.cpp ini_key; values gpu/vk/vk_menu.h, upscaler_rows.h, fps_cap.h)
/// The frame rate cap's key.
pub const K_CAP: &str = "frame_rate_cap";
/// VSync's key.
pub const K_VSYNC: &str = "vsync";
/// The steady frame rate's key.
pub const K_STEADY: &str = "steady_frame_rate";
/// The Upscaler row's key.
pub const K_UPSCALER: &str = "dlss";
/// The render resolution's key.
pub const K_RESOLUTION: &str = "resolution";
/// Frame generation's key.
pub const K_FRAME_GEN: &str = "frame_generation_method";
// frame_rate_cap: 0 60, 1 90, 2 120, 3 144, 4 165, 5 240, 6 the monitor's, 7 uncapped. dlss (the Upscaler row): 0 the game's, 1
// DLSS, 3 FSR 3.1, 4 FSR 4. resolution: 3 = 67 % (Quality), 5 = 58 % (Balanced), 4 = 50 % (Performance). ((Triforce,
// options_version 8) steady_frame_rate is the saved value of the merged Frame pacing row, frame_generation_method of the Frame
// generation row (0 Off; PR 3 replaced frame_generation); the Quality preset is gone: the game drops its line)
const CAPS: [(i32, i32); 4] = [(0, 60), (2, 120), (3, 144), (5, 240)];
/// Upscaler: the game's.
pub const UP_GAME: i32 = 0;
/// Upscaler: DLSS.
pub const UP_DLSS: i32 = 1;
/// Upscaler: FSR 3.1.
pub const UP_FSR3: i32 = 3;
/// Resolution: Quality (67 %).
pub const RES_QUALITY: i32 = 3;
/// Resolution: Balanced (58 %).
pub const RES_BALANCED: i32 = 5;
/// The cap the benchmark runs with.
pub const CAP_UNCAPPED: i32 = 5;
/// Steady frame rate: Refresh steps (fps_cap.h: 0 Off, 1 Any rate, 2 Refresh steps).
pub const STEADY_REFRESH_STEPS: i32 = 2;
// ((Triforce) 11-22) the Debug tab's Replay helper threads row (gpu/vk/replay_threads.h): 0 Off, 1 to 7 a fixed count (n + 1
// threads), 8 Automatic, also when the file has no such line
/// The Replay helper threads row's key.
pub const K_HELPERS: &str = "replay_helper_threads";
/// Helper threads: Off.
pub const HELPERS_OFF: i32 = 0;
/// Helper threads: Automatic.
pub const HELPERS_AUTOMATIC: i32 = 8;
/// A place counts as faster one way only by more than this (the run-to-run spread of a place's average on a lab PC, about 3 %).
pub const HELPER_MARGIN: f64 = 1.03;

/// An upscaler for the second pass: its Upscaler row value and its name.
pub type UpscalerPass = (i32, String);

fn options_of(game: &Path) -> PathBuf {
    game.join("triforce_options.ini")
}

fn min_low(places: &[PlaceResult]) -> f64 {
    places.iter().map(|r| r.one_percent_low).fold(f64::INFINITY, f64::min)
}

/// A number as .NET's "0" writes it (rounded half away from zero).
fn f0(x: f64) -> String {
    format!("{:.0}", x.round())
}

/// WebUtility.HtmlEncode.
fn html(s: &str) -> String {
    crate::html::encode(s)
}

/// "Find my best settings".
pub struct Benchmark {
    ctx: TriforceContext,
}

impl Benchmark {
    /// The benchmark of a context.
    pub fn new(ctx: &TriforceContext) -> Self {
        Self { ctx: ctx.clone() }
    }

    /// <work>\benchmark.
    pub fn work_folder(&self) -> PathBuf {
        self.ctx.work_folder().join("benchmark")
    }

    fn marker(&self) -> PathBuf {
        self.work_folder().join("restore.txt")
    }

    /// Puts a player's options file back when a benchmark was cut off (the launcher killed in the middle). Call at start.
    pub fn restore_if_left(&self) {
        let marker = self.marker();
        let r = (|| -> Result<()> {
            if !marker.is_file() {
                return Ok(());
            }
            let lines = paths::read_lines(&marker)?;
            let target = lines.first();
            let backup = lines.get(1);
            if let Some(target) = target.filter(|t| self.ctx.allowed_for_game(Path::new(t))) {
                let t = Path::new(target);
                match backup.map(String::as_str) {
                    Some("none") => remove_if_there(t)?,
                    Some(b) if Path::new(b).is_file() => bench_ini::restore(Path::new(b), t)?,
                    _ => {}
                }
                self.ctx.log().write(&format!("benchmark: the options file put back after a cut-off run: {target}"));
            }
            remove_if_there(&marker)?;
            Ok(())
        })();
        if let Err(e) = r {
            self.ctx.log().write(&format!("benchmark: putting the options back: {}", message(&e)));
        }
    }

    /// What the second pass would use on this PC, or None (DLSS when the game was built with it on an NVIDIA card, else AMD
    /// FSR 3.1, which runs everywhere; none when the player already uses an upscaler).
    pub fn second_pass(&self, game: &Path, now: &HashMap<String, i32>) -> Option<UpscalerPass> {
        if now.get(K_UPSCALER).is_some_and(|u| *u != UP_GAME) {
            return None;
        }
        if gpus::has_nvidia() && Game::new(&self.ctx).has_dlss(game) {
            return Some((UP_DLSS, "NVIDIA DLSS".into()));
        }
        Some((UP_FSR3, "AMD FSR 3.1".into()))
    }

    /// Does this game have benchmark mode (a build from v0.5.2 on: host/ answers HOS_BENCHMARK)? Its exe names the switch;
    /// read once per exe file (size + time).
    pub fn supports(exe: &Path) -> bool {
        static CACHE: OnceLock<Mutex<HashMap<String, bool>>> = OnceLock::new();
        let Ok(meta) = std::fs::metadata(exe) else { return false };
        let ticks = meta.modified().ok().and_then(|t| t.duration_since(SystemTime::UNIX_EPOCH).ok()).map(|d| d.as_nanos()).unwrap_or(0);
        let key = format!("{}|{}|{}", exe.display(), meta.len(), ticks);
        let cache = CACHE.get_or_init(|| Mutex::new(HashMap::new()));
        if let Some(known) = cache.lock().unwrap_or_else(|p| p.into_inner()).get(&key) {
            return *known;
        }
        let Ok(found) = contains(exe, b"HOS_BENCHMARK") else { return false };
        cache.lock().unwrap_or_else(|p| p.into_inner()).insert(key, found);
        found
    }

    /// supports, or (tests) a test run told to take it as given (TRIFORCE_BENCH_ASSUME=1: the stand-in game).
    pub fn ready(&self, exe: &Path) -> bool {
        Self::supports(exe) || self.ctx.test_root().is_some() && self.ctx.env("TRIFORCE_BENCH_ASSUME").as_deref() == Some("1")
    }

    /// One benchmark run: the game in its benchmark mode (it loads the newest save by itself, visits the scenes with its own
    /// panel on screen, writes its results and quits). Settings for the run: the player's, uncapped and without VSync, plus
    /// `upscaler` at Quality when given. Stop: the Cancel (the game is closed and writes "stopped"; Err(Cancelled)). Blocks.
    pub fn run_once(
        &self,
        game: &Path,
        upscaler: Option<&UpscalerPass>,
        progress: Option<&dyn Fn(&BenchmarkProgress)>,
        cancel: &Cancel,
        helper_test: bool,
    ) -> Result<BenchRun> {
        let spec = RunSpec { upscaler: upscaler.cloned(), helper_test, ..Default::default() };
        self.run_with(game, &spec, progress, cancel)
    }

    /// ((Triforce, 12-07) Does this game take live tests (host/hos_bench.c answers HOS_BENCH_TRIALS: the benchmark's second
    /// version)? Read as `supports`; a test run with TRIFORCE_BENCH_ASSUME=1 takes it as given.
    pub fn takes_trials(&self, exe: &Path) -> bool {
        if self.ctx.test_root().is_some() && self.ctx.env("TRIFORCE_BENCH_ASSUME").as_deref() == Some("1") {
            return self.ctx.env("TRIFORCE_BENCH_V1").as_deref() != Some("1");
        }
        static CACHE: OnceLock<Mutex<HashMap<String, bool>>> = OnceLock::new();
        let Ok(meta) = std::fs::metadata(exe) else { return false };
        let ticks = meta.modified().ok().and_then(|t| t.duration_since(SystemTime::UNIX_EPOCH).ok()).map(|d| d.as_nanos()).unwrap_or(0);
        let key = format!("{}|{}|{}", exe.display(), meta.len(), ticks);
        let cache = CACHE.get_or_init(|| Mutex::new(HashMap::new()));
        if let Some(known) = cache.lock().unwrap_or_else(|p| p.into_inner()).get(&key) {
            return *known;
        }
        let Ok(found) = contains(exe, b"HOS_BENCH_TRIALS") else { return false };
        cache.lock().unwrap_or_else(|p| p.into_inner()).insert(key, found);
        found
    }

    /// One benchmark run as `spec` says (run_once's, with the live tests and rows set for the run). Blocks.
    pub fn run_with(&self, game: &Path, spec: &RunSpec, progress: Option<&dyn Fn(&BenchmarkProgress)>, cancel: &Cancel) -> Result<BenchRun> {
        let g = Game::new(&self.ctx);
        let Some(exe) = g.find_exe(Some(game)) else { return fail(format!("There is no built game in {}.", game.display())) };
        if !self.ready(&exe) {
            return fail("Your game was built before the benchmark existed: it comes with the next update.");
        }
        if g.is_running(game) {
            return fail("Close the game first: the benchmark starts it by itself.");
        }
        if Saves::new(&self.ctx).newest(game).is_none() {
            return fail("Play until your first save, then run it: the benchmark starts from your newest save.");
        }
        let ini = options_of(game);
        if !self.ctx.allowed_for_game(&ini) {
            return fail(self.ctx.test_only());
        }
        let work = self.work_folder();
        std::fs::create_dir_all(&work)?;
        self.restore_if_left();
        let user_copy = work.join("user");
        if user_copy.is_dir() {
            std::fs::remove_dir_all(&user_copy)?;
        }
        copy_user(&self.ctx.platform().user_folder(game), &user_copy)?; // ((Triforce) 11-19: on Linux it is outside the game folder)
        let backup = work.join("options.backup.ini");
        let had_options = ini.is_file();
        if had_options {
            std::fs::copy(&ini, &backup)?;
        }
        let marker = self.marker();
        let backup_line = if had_options { backup.to_string_lossy().into_owned() } else { "none".into() };
        std::fs::write(&marker, format!("{}{nl}{}{nl}", ini.display(), backup_line, nl = paths::NEWLINE))?;
        let results = work.join("results.json");
        remove_if_there(&results)?;
        let t0 = Instant::now();
        let run = self.run_game(game, &exe, &ini, &user_copy, &results, spec, progress, cancel, t0);
        // (whatever happened: the player's options back, the copy of the saves gone)
        let put_back = (|| -> Result<()> {
            if had_options {
                bench_ini::restore(&backup, &ini)?;
            } else {
                remove_if_there(&ini)?;
            }
            remove_if_there(&marker)?;
            Ok(())
        })();
        if let Err(e) = put_back {
            self.ctx.log().write(&format!("benchmark: putting the options back: {}", message(&e)));
        }
        let _ = std::fs::remove_dir_all(&user_copy);
        run
    }

    #[allow(clippy::too_many_arguments)]
    fn run_game(
        &self,
        game: &Path,
        exe: &Path,
        ini: &Path,
        user_copy: &Path,
        results: &Path,
        spec: &RunSpec,
        progress: Option<&dyn Fn(&BenchmarkProgress)>,
        cancel: &Cancel,
        t0: Instant,
    ) -> Result<BenchRun> {
        let (upscaler, helper_test) = (spec.upscaler.as_ref(), spec.helper_test);
        // ((Triforce, 12-07) the rows the run sets come first: a follow-up run's frame generation goes over the Off below
        // (bench_ini::set takes a key's first value))
        let mut keys: Vec<(&str, i32)> = spec.keys.iter().map(|(k, v)| (k.as_str(), *v)).collect();
        keys.extend([(K_CAP, CAP_UNCAPPED), (K_VSYNC, 0), (K_STEADY, 0), (K_FRAME_GEN, 0)]);
        if let Some((u, _)) = upscaler {
            keys.push((K_UPSCALER, *u));
            keys.push((K_RESOLUTION, RES_QUALITY));
        }
        // ((Triforce) 11-22) the helper-thread test needs the helper threads there: the row's fixed count as the player has it,
        // else Automatic's (its Off has none); the game holds them off and on itself, the tuner out of the way
        if helper_test && !bench_ini::read(ini).get(K_HELPERS).is_some_and(|h| (1..=7).contains(h)) {
            keys.push((K_HELPERS, HELPERS_AUTOMATIC));
        }
        // (each key once, its first value: a key missing from the file would be added at its end twice, and the game reads
        // the last)
        let mut seen: Vec<&str> = Vec::new();
        keys.retain(|(k, _)| {
            let first = !seen.contains(k);
            seen.push(k);
            first
        });
        bench_ini::set(ini, &keys)?;
        let mut si = Command::new(exe);
        si.current_dir(game).stdout(Stdio::piped()).stderr(Stdio::piped());
        si.arg(game.join("image.bin")).arg("--romfs").arg(game.join("romfs")).arg("--user").arg(user_copy);
        si.env("HOS_BENCHMARK", results);
        si.env("HOS_OOT_CHEATS", "1");
        si.env("HOS_OOT_PROTECT_HEARTS", "1");
        si.env("HOS_INPUT_SCRIPT_BACKGROUND", "1");
        si.env("HOOKSHOT_NO_UPDATE_CHECK", "1");
        if helper_test {
            si.env("HOS_BENCH_HELPERS", "1");
        }
        // ((Triforce, 12-07) the second version: the live tests, the windows' lengths, and Auto (this PC)'s tuning held still
        // (on, it would lower the rows in the middle of the run to hold the uncapped rate: vk_menu.cpp auto_tune_window)
        let live = crate::bench_advice::env_of(&spec.trials);
        if !live.is_empty() {
            si.env("HOS_BENCH_TRIALS", &live);
            si.env("HOS_BENCH_TRIAL_SECONDS", spec.trial_seconds.unwrap_or(crate::bench_advice::TRIAL_SECONDS).to_string());
        }
        if let Some(s) = spec.seconds {
            si.env("HOS_BENCH_SECONDS", s.to_string());
        }
        si.env("RX_VK_AUTO_TUNE", "0");
        if let Some(extra) = self.ctx.env("TRIFORCE_BENCH_GAME_ENV").filter(|e| !e.is_empty()) {
            // (tests: e.g. the stand-in game's speed)
            for kv in extra.split(';') {
                if let Some(i) = kv.find('=').filter(|i| *i > 0) {
                    si.env(&kv[..i], &kv[i + 1..]);
                }
            }
        }
        let log_name = if !spec.log_name.is_empty() {
            spec.log_name.as_str()
        } else if upscaler.is_none() {
            "run.log"
        } else {
            "run-upscaler.log"
        };
        let log_path = self.work_folder().join(log_name);
        let log = Arc::new(Mutex::new(std::fs::File::create(&log_path)?));
        let state: Arc<Mutex<Option<String>>> = Arc::new(Mutex::new(None));
        let mut p = si.spawn()?;
        game_job::tie(&p);
        let mut readers = Vec::new();
        let out: Vec<Box<dyn std::io::Read + Send>> = [
            p.stderr.take().map(|s| Box::new(s) as Box<dyn std::io::Read + Send>),
            p.stdout.take().map(|s| Box::new(s) as Box<dyn std::io::Read + Send>),
        ]
        .into_iter()
        .flatten()
        .collect();
        for stream in out {
            let (log, state) = (log.clone(), state.clone());
            readers.push(std::thread::spawn(move || {
                read_lines(stream, |l| {
                    {
                        let mut f = log.lock().unwrap_or_else(|p| p.into_inner());
                        let _ = write!(f, "{l}{}", paths::NEWLINE);
                    }
                    // the game's own progress lines ("bench: ..."), for the launcher's line while it runs
                    if let Some(at) = l.find("bench: ") {
                        *state.lock().unwrap_or_else(|p| p.into_inner()) = Some(l[at + 7..].trim().to_string());
                    }
                });
            }));
        }
        self.ctx.log().write(&format!(
            "benchmark: started the game in benchmark mode (pid {}){}{}",
            p.id(),
            upscaler.map(|(_, n)| format!(" with {n}")).unwrap_or_default(),
            if helper_test { ", with the helper-thread test" } else { "" }
        ));
        'run: while let Ok(None) = p.try_wait() {
            if let Some(progress) = progress {
                let s = state.lock().unwrap_or_else(|p| p.into_inner()).clone();
                progress(&BenchmarkProgress {
                    phase: "run".into(),
                    place: s.clone().unwrap_or_default(),
                    pass: 1,
                    passes: 1,
                    fps: None,
                    fraction: 0.0,
                    text: s.unwrap_or_else(|| "Starting the game".into()),
                });
            }
            let until = Instant::now() + Duration::from_millis(500);
            while Instant::now() < until {
                if cancel.is_cancelled() {
                    stop_game(&self.ctx, &mut p);
                    break 'run;
                }
                std::thread::sleep(Duration::from_millis(25));
            }
        }
        let until = Instant::now() + Duration::from_secs(20);
        let mut status = None;
        while Instant::now() < until {
            match p.try_wait() {
                Ok(Some(s)) => {
                    status = Some(s);
                    break;
                }
                Ok(None) => std::thread::sleep(Duration::from_millis(50)),
                Err(_) => break,
            }
        }
        drop(readers); // (not waited for, as the C# does not: a program the game started may hold its pipes)
        cancel.check()?;
        if !results.is_file() {
            let code = status.map(|s| format!(" (exit code {})", s.code().unwrap_or(-1))).unwrap_or_default();
            return fail(format!("The game closed without results{code}. Its log is in {}.", log_path.display()));
        }
        let run = Self::read_results(results, t0.elapsed())?;
        if run.stopped {
            return Err(Cancelled.into());
        }
        if run.scenes.is_empty() {
            return fail(run.error.clone().unwrap_or_else(|| "The benchmark measured nothing.".into()));
        }
        Ok(run)
    }

    /// The game's results file: {"version":1,"stopped":false,"gpu":..,"error":..,"scenes":[{name,avg,low1,low01,frames,
    /// seconds,frametimes_ms}]}.
    pub fn read_results(path: &Path, took: Duration) -> Result<BenchRun> {
        let r: Value = serde_json::from_str(&paths::read_text(path)?)?;
        let num = |o: &Value, k: &str| o.get(k).and_then(Value::as_f64).unwrap_or(0.0);
        let times = |o: &Value| -> Vec<f64> { o.get("frametimes_ms").and_then(Value::as_array).map(|a| a.iter().filter_map(Value::as_f64).collect()).unwrap_or_default() };
        // ((Triforce, 12-07) results v2: a window's figures; -1 where the game had none, absent in v1)
        let window = |o: &Value| -> Option<Window> {
            let has = |k: &str| o.get(k).and_then(Value::as_f64);
            let frame_ms = has("frame_ms")?;
            let or = |k: &str| has(k).unwrap_or(-1.0);
            Some(Window {
                fps: has("fps").or_else(|| has("avg")).unwrap_or(0.0),
                low1: or("low1"),
                frame_ms,
                gpu_ms: or("gpu_ms"),
                prep_ms: or("prep_ms"),
                pipe_ms: or("pipe_ms"),
                shader_ms: or("shader_ms"),
                frames: or("frames"),
            })
        };
        let mut scenes = Vec::new();
        for s in r.get("scenes").and_then(Value::as_array).into_iter().flatten() {
            let trials = s
                .get("trials")
                .and_then(Value::as_array)
                .into_iter()
                .flatten()
                .filter_map(|t| {
                    Some(TrialWindow {
                        name: t.get("name").and_then(Value::as_str)?.to_string(),
                        w: window(t)?,
                        applied: t.get("applied").and_then(Value::as_bool).unwrap_or(true),
                        taken: t.get("taken").and_then(Value::as_i64).and_then(|n| i32::try_from(n).ok()),
                        base: t.get("base").and_then(window),
                    })
                })
                .collect();
            let mut halves = None;
            if let Some(h) = s.get("helpers").filter(|h| h.is_object()) {
                if let (Some(off), Some(on)) = (h.get("off"), h.get("on")) {
                    halves = Some(HelperHalves {
                        off_fps: num(off, "avg"),
                        off_low: num(off, "low1"),
                        on_fps: num(on, "avg"),
                        on_low: num(on, "low1"),
                        on_first: h.get("first").and_then(Value::as_str) == Some("on"),
                        off_times: times(off),
                        on_times: times(on),
                    });
                }
            }
            scenes.push(PlaceResult {
                place: s.get("name").and_then(Value::as_str).unwrap_or("").to_string(),
                average_fps: num(s, "avg"),
                one_percent_low: num(s, "low1"),
                low_is_window: false,
                low01: num(s, "low01"),
                frame_times: times(s),
                helpers: halves,
                split: window(s),
                still: s.get("still").and_then(window),
                trials,
                max_ms: num(s, "max_ms"),
            });
        }
        let skipped = r
            .get("skipped")
            .and_then(Value::as_array)
            .map(|a| a.iter().filter_map(Value::as_str).filter(|n| !n.is_empty()).map(str::to_string).collect())
            .unwrap_or_default();
        let helper_threads = r.get("helper_test").and_then(|h| h.get("threads")).and_then(Value::as_i64).and_then(|n| i32::try_from(n).ok());
        Ok(BenchRun {
            scenes,
            gpu: r.get("gpu").and_then(Value::as_str).map(str::to_string),
            stopped: r.get("stopped") == Some(&Value::Bool(true)),
            error: r.get("error").and_then(Value::as_str).map(str::to_string),
            took,
            skipped,
            helper_threads,
            version: r.get("version").and_then(Value::as_i64).unwrap_or(1) as i32,
            gpu_time: r.get("gpu_time").and_then(Value::as_bool),
            trials_asked: r.get("trials_asked").and_then(Value::as_i64).unwrap_or(0) as i32,
        })
    }

    /// DESIGN 12's rules. now: the player's options; second: pass 2's upscaler.
    pub fn recommend(now: &HashMap<String, i32>, p1: &[PlaceResult], p2: Option<&[PlaceResult]>, second: Option<&UpscalerPass>, display_hz: i32) -> Vec<SettingChange> {
        let now_of = |k: &str, d: i32| now.get(k).copied().unwrap_or(d);
        let mut recs = Vec::new();
        let worst1 = min_low(p1);
        let use2 = match (p2, second) {
            (Some(p2), Some(_)) => min_low(p2) >= worst1 * 1.15,
            _ => false,
        };
        let chosen = if use2 { p2.unwrap_or(p1) } else { p1 };
        let worst_low = min_low(chosen);
        // the upscaler: the second pass's, when it raises the worst place's 1 % low by 15 % or more
        let up_now = now_of(K_UPSCALER, UP_GAME);
        recs.push(SettingChange::new(K_UPSCALER, "Upscaler", up_now, if use2 { second.map(|s| s.0).unwrap_or(up_now) } else { up_now }));
        if use2 {
            recs.push(SettingChange::new(K_RESOLUTION, "Render resolution", now_of(K_RESOLUTION, 1), if worst_low < 60.0 { RES_BALANCED } else { RES_QUALITY }));
        }
        // the frame rate cap: the highest the worst place's low stays above, never above the display's refresh
        let mut cap = 0;
        for (value, fps) in CAPS {
            if worst_low >= fps as f64 && (display_hz <= 0 || fps <= display_hz + 1) {
                cap = value;
            }
        }
        recs.push(SettingChange::new(K_CAP, "Game frame rate cap", now_of(K_CAP, 0), cap));
        // steady frame rate: on where the lows fall under 80 % of the average anywhere. ((Triforce) 11-19, ticket "screen
        // tearing": "Any rate" (1) held 36 fps on an RTX 2060 Max-Q's 60 Hz screen, frames shown for one refresh, then two:
        // uneven, seen as tearing. "Refresh steps" (2) holds rates that divide the refresh (60, 30), even on a screen without
        // G-Sync/FreeSync)
        let uneven = chosen.iter().any(|r| r.one_percent_low < r.average_fps * 0.8);
        let steady = now_of(K_STEADY, 0);
        recs.push(SettingChange::new(K_STEADY, "Steady frame rate", steady, if uneven { STEADY_REFRESH_STEPS } else { steady }));
        // frame generation: never turned on by this (DESIGN 12: only below 60 with DLSS-G / FSR 4 FG, not measured yet)
        let fg = now_of(K_FRAME_GEN, 0);
        recs.push(SettingChange::new(K_FRAME_GEN, "Frame generation", fg, fg));
        recs
    }

    /// ((Triforce) 11-22) The helper-thread test's suggestion for the Replay helper threads row, or None (not tested, or no
    /// place measured both ways): no place faster with them, Off; every place faster, the row as it is when it has them
    /// (Automatic or a fixed count), else Automatic; some faster and some not, Automatic, where the tuner decides as the game
    /// runs.
    pub fn recommend_helpers(now: &HashMap<String, i32>, places: &[PlaceResult]) -> Option<SettingChange> {
        let tested: Vec<i32> = places.iter().filter_map(|p| p.helpers.as_ref()).map(HelperHalves::verdict).collect();
        if tested.is_empty() {
            return None;
        }
        let from = now.get(K_HELPERS).copied().filter(|v| (0..=8).contains(v)).unwrap_or(HELPERS_AUTOMATIC);
        let to = if !tested.contains(&1) {
            HELPERS_OFF
        } else if tested.iter().all(|x| *x == 1) {
            if from == HELPERS_OFF {
                HELPERS_AUTOMATIC
            } else {
                from
            }
        } else {
            HELPERS_AUTOMATIC
        };
        Some(SettingChange::new(K_HELPERS, "Replay helper threads", from, to))
    }

    /// ((Triforce) 11-22) The places as they run with the row set to `row`: the "off" half's figures for Off, the faster half's
    /// otherwise (Automatic's tuner keeps the faster way; a fixed count does too).
    pub fn as_recommended(places: &[PlaceResult], row: i32) -> Vec<PlaceResult> {
        places
            .iter()
            .map(|p| match &p.helpers {
                None => p.clone(),
                Some(h) if row == HELPERS_OFF || h.off_fps >= h.on_fps => {
                    PlaceResult { average_fps: h.off_fps, one_percent_low: h.off_low, frame_times: h.off_times.clone(), ..p.clone() }
                }
                Some(h) => PlaceResult { average_fps: h.on_fps, one_percent_low: h.on_low, frame_times: h.on_times.clone(), ..p.clone() },
            })
            .collect()
    }

    /// ((Triforce) 11-22) the verdict's sentence for the helper-thread test ("" when it did not run).
    pub fn helper_note(run: &BenchRun) -> String {
        let Some(threads) = run.helper_threads else { return String::new() };
        if threads < 2 {
            return " The helper-thread test could not run: the game has no replay helper threads on this PC.".into();
        }
        let tested: Vec<&PlaceResult> = run.scenes.iter().filter(|p| p.helpers.is_some()).collect();
        if tested.is_empty() {
            return String::new();
        }
        // (.NET's "+0%;-0%;0%": a percent rounded half away from zero, a sign before it, "0%" when it rounds to nothing)
        let pct = |h: &HelperHalves| {
            let p = ((h.on_fps / h.off_fps - 1.0) * 100.0).round();
            if p == 0.0 {
                "0%".to_string()
            } else if p > 0.0 {
                format!("+{p}%")
            } else {
                format!("-{}%", -p)
            }
        };
        // ((Triforce, 11-26) the verdict is HTML on the page: the places' names, read from the game's results file, encoded)
        let with = |v: i32| -> Vec<String> {
            tested.iter().filter_map(|p| p.helpers.as_ref().filter(|h| h.verdict() == v).map(|h| format!("{} {}", html(&p.place), pct(h)))).collect()
        };
        let (faster, slower) = (with(1), with(-1));
        let s = format!(" With the {threads} replay helper threads on: ");
        if faster.len() == tested.len() {
            return format!("{s}faster everywhere ({}).", faster.join(", "));
        }
        if faster.is_empty() {
            let what = if slower.is_empty() { "no place more than 3 % apart".to_string() } else { format!("faster nowhere, slower in {}", slower.join(", ")) };
            return format!("{s}{what}, so they are better off.");
        }
        format!("{s}faster in {}, not elsewhere, so Automatic decides as you play.", faster.join(", "))
    }

    /// ((Triforce, 11-19) the verdict's note for places left out ("" when none).
    pub fn skipped_note(skipped: &[String]) -> String {
        if skipped.is_empty() {
            return String::new();
        }
        let names: Vec<String> = skipped.iter().map(|s| html(s)).collect();
        format!(
            " {}{} left out: the game would not take Link there from your save.",
            names.join(" and "),
            if skipped.len() == 1 { " was" } else { " were" }
        )
    }

    /// The verdict (HTML).
    pub fn summary(p1: &[PlaceResult], p2: Option<&[PlaceResult]>, second: Option<&str>) -> String {
        let w1 = min_low(p1);
        let mut s = if w1 >= 60.0 {
            format!("Your PC holds <b>above 60 fps everywhere</b> at your settings (the slowest place's low: {}).", f0(w1))
        } else {
            format!("At your settings the slowest place dips to {} fps.", f0(w1))
        };
        if let (Some(p2), Some(second)) = (p2, second) {
            let w2 = min_low(p2);
            s += &if w2 >= w1 * 1.15 {
                format!(" With {} the slowest place holds {}, so it is worth turning on.", html(second), f0(w2))
            } else {
                format!(" {} changed little here ({}), so it stays as it is.", html(second), f0(w2))
            };
        }
        s
    }

    /// The main display's refresh rate (Windows), 0 when not known.
    pub fn display_hz() -> i32 {
        #[cfg(windows)]
        {
            use windows_sys::Win32::Graphics::Gdi::{EnumDisplaySettingsW, DEVMODEW, ENUM_CURRENT_SETTINGS};
            let mut dm: DEVMODEW = unsafe { std::mem::zeroed() };
            dm.dmSize = std::mem::size_of::<DEVMODEW>() as u16;
            if unsafe { EnumDisplaySettingsW(std::ptr::null(), ENUM_CURRENT_SETTINGS, &mut dm) } != 0 {
                return dm.dmDisplayFrequency as i32;
            }
            0
        }
        #[cfg(not(windows))]
        {
            0
        }
    }

    /// Apply: the recommended rows into the game folder's options file (only those that change; every other line as it is).
    /// The caller refuses while the game runs.
    pub fn apply(&self, game_folder: &Path, changes: &[SettingChange]) -> Result<()> {
        let ini = options_of(game_folder);
        if !self.ctx.allowed_for_game(&ini) {
            return fail(self.ctx.test_only());
        }
        let keys: Vec<(&str, i32)> = changes.iter().filter(|c| c.changes()).map(|c| (c.key.as_str(), c.to)).collect();
        bench_ini::set(&ini, &keys)
    }
}

impl BenchmarkRunner for Benchmark {
    /// The old interface: one run, then the rules (the App runs the upscaler pass on its own, when asked).
    fn run_benchmark(&self, request: &BenchmarkRequest, progress: Option<&dyn Fn(&BenchmarkProgress)>, cancel: &Cancel) -> Result<BenchmarkResult> {
        let game = Path::new(&request.game_folder);
        let now = bench_ini::read(&options_of(game));
        let run = self.run_once(game, None, progress, cancel, false)?;
        let recs = Benchmark::recommend(&now, &run.scenes, None, None, Benchmark::display_hz());
        let summary = Benchmark::summary(&run.scenes, None, None) + &Benchmark::skipped_note(&run.skipped);
        Ok(BenchmarkResult { pass1: run.scenes, pass2: None, pass2_name: None, recommended: recs, summary, took: run.took })
    }

    fn apply(&self, game_folder: &Path, changes: &[SettingChange]) -> Result<()> {
        Benchmark::apply(self, game_folder, changes)
    }
}

fn message(e: &anyhow::Error) -> String {
    let m = e.to_string();
    m.find(" (os error ").map(|i| m[..i].to_string()).unwrap_or(m)
}

/// File.Delete: no error for a file that is not there.
fn remove_if_there(file: &Path) -> std::io::Result<()> {
    match std::fs::remove_file(file) {
        Err(e) if e.kind() != std::io::ErrorKind::NotFound => Err(e),
        _ => Ok(()),
    }
}

/// Does the file hold these bytes? Read in 4 MB pieces, the end of each kept for a needle across two.
fn contains(file: &Path, needle: &[u8]) -> std::io::Result<bool> {
    use std::io::Read;
    let mut f = std::fs::File::open(file)?;
    let mut buf = vec![0u8; 1 << 22];
    let keep = needle.len() - 1;
    let mut have = 0;
    loop {
        let got = f.read(&mut buf[have..])?;
        if got == 0 {
            return Ok(false);
        }
        let n = have + got;
        if buf[..n].windows(needle.len()).any(|w| w == needle) {
            return Ok(true);
        }
        have = keep.min(n);
        buf.copy_within(n - have..n, 0);
    }
}

/// The game's user folder copied for the run: not its temp, not save.lock.
fn copy_user(from: &Path, to: &Path) -> Result<()> {
    std::fs::create_dir_all(to)?;
    if !from.is_dir() {
        return Ok(());
    }
    let mut stack = vec![from.to_path_buf()];
    while let Some(dir) = stack.pop() {
        for e in std::fs::read_dir(&dir)? {
            let e = e?;
            let path = e.path();
            if e.file_type()?.is_dir() {
                stack.push(path);
                continue;
            }
            let rel = path.strip_prefix(from).unwrap_or(&path);
            let r = rel.to_string_lossy();
            if paths::starts_with_ignore_case(&r, "temp") || e.file_name().to_string_lossy().eq_ignore_ascii_case("save.lock") {
                continue;
            }
            let target = to.join(rel);
            if let Some(p) = target.parent() {
                std::fs::create_dir_all(p)?;
            }
            std::fs::copy(&path, &target)?;
        }
    }
    Ok(())
}

/// Stop: the game's window asked to close, then 15 s for it to end, then the game and its children ended (Process.Kill(true)).
fn stop_game(ctx: &TriforceContext, p: &mut std::process::Child) {
    if p.try_wait().ok().flatten().is_some() {
        return;
    }
    if close_main_window(p.id()) {
        let until = Instant::now() + Duration::from_secs(15);
        while Instant::now() < until {
            if p.try_wait().ok().flatten().is_some() {
                return;
            }
            std::thread::sleep(Duration::from_millis(50));
        }
    }
    ctx.platform().kill_tree(p);
}

/// Process.CloseMainWindow: WM_CLOSE to the process's first visible top-level window without an owner. False when it has
/// none (and on Linux, where .NET has none either).
fn close_main_window(pid: u32) -> bool {
    #[cfg(windows)]
    {
        use windows_sys::core::BOOL;
        use windows_sys::Win32::Foundation::{HWND, LPARAM};
        use windows_sys::Win32::UI::WindowsAndMessaging::{EnumWindows, GetWindow, GetWindowThreadProcessId, IsWindowVisible, PostMessageW, GW_OWNER, WM_CLOSE};
        struct Find {
            pid: u32,
            found: HWND,
        }
        unsafe extern "system" fn each(hwnd: HWND, l: LPARAM) -> BOOL {
            let f = unsafe { &mut *(l as *mut Find) };
            let mut owner = 0u32;
            unsafe { GetWindowThreadProcessId(hwnd, &mut owner) };
            if owner == f.pid && unsafe { IsWindowVisible(hwnd) } != 0 && unsafe { GetWindow(hwnd, GW_OWNER) }.is_null() {
                f.found = hwnd;
                return 0;
            }
            1
        }
        let mut f = Find { pid, found: std::ptr::null_mut() };
        unsafe { EnumWindows(Some(each), &mut f as *mut Find as LPARAM) };
        !f.found.is_null() && unsafe { PostMessageW(f.found, WM_CLOSE, 0, 0) } != 0
    }
    #[cfg(not(windows))]
    {
        let _ = pid;
        false
    }
}

/// Windows: a job object that kills what it holds when its last handle closes, so a game the benchmark started never outlives
/// the launcher (a crash, Task Manager). Elsewhere: nothing (Stop ends it).
mod game_job {
    /// The game tied to the launcher's job.
    pub fn tie(p: &std::process::Child) {
        #[cfg(windows)]
        {
            use std::os::windows::io::AsRawHandle;
            use std::sync::OnceLock;
            use windows_sys::Win32::System::JobObjects::{
                AssignProcessToJobObject, CreateJobObjectW, JobObjectExtendedLimitInformation, SetInformationJobObject, JOBOBJECT_EXTENDED_LIMIT_INFORMATION,
                JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE,
            };
            static JOB: OnceLock<usize> = OnceLock::new();
            let job = *JOB.get_or_init(|| unsafe {
                let job = CreateJobObjectW(std::ptr::null(), std::ptr::null());
                if job.is_null() {
                    return 0;
                }
                let mut info: JOBOBJECT_EXTENDED_LIMIT_INFORMATION = std::mem::zeroed();
                info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
                SetInformationJobObject(
                    job,
                    JobObjectExtendedLimitInformation,
                    &info as *const _ as *const core::ffi::c_void,
                    std::mem::size_of::<JOBOBJECT_EXTENDED_LIMIT_INFORMATION>() as u32,
                );
                job as usize
            });
            if job != 0 {
                unsafe { AssignProcessToJobObject(job as _, p.as_raw_handle() as _) };
            }
        }
        #[cfg(not(windows))]
        {
            let _ = p;
        }
    }
}

/// triforce_options.ini as plain key=value lines: read, and keys set in place (a missing key added at the end), the file
/// written whole beside and moved over it (as the game's own file_whole.h: a reader never meets half a file).
pub mod bench_ini {
    use std::collections::HashMap;
    use std::path::Path;

    use anyhow::Result;

    use crate::paths;

    fn plus(p: &Path, s: &str) -> std::path::PathBuf {
        let mut o = p.as_os_str().to_os_string();
        o.push(s);
        o.into()
    }

    /// The file's key=value lines with a whole number (the last line of a key wins); empty when there is no file.
    pub fn read(path: &Path) -> HashMap<String, i32> {
        let mut d = HashMap::new();
        let Ok(lines) = paths::read_lines(path) else { return d };
        for l in lines {
            if let Some(i) = l.find('=').filter(|i| *i > 0) {
                if let Ok(v) = l[i + 1..].trim().parse::<i32>() {
                    d.insert(l[..i].trim().to_string(), v);
                }
            }
        }
        d
    }

    /// ((Triforce, 11-26) Every line of a key set, not only the first: the game reads the last one, so with a key twice the
    /// value set was not the one used. The file's bytes kept as they are (Latin-1 round-trips every byte, as GameOptionsFile
    /// reads it) and its line ends too. Keys missing from the file are added at its end, in the order given.
    pub fn set(path: &Path, keys: &[(&str, i32)]) -> Result<()> {
        let text: String = match std::fs::read(path) {
            Ok(b) => b.iter().map(|&c| c as char).collect(),
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => String::new(),
            Err(e) => return Err(e.into()),
        };
        let nl = if text.contains("\r\n") { "\r\n" } else { "\n" };
        let mut lines: Vec<String> = if text.is_empty() { Vec::new() } else { text.replace("\r\n", "\n").split('\n').map(str::to_string).collect() };
        if lines.last().is_some_and(|l| l.is_empty()) {
            lines.pop();
        }
        let mut done: Vec<&str> = Vec::new();
        for line in lines.iter_mut() {
            let Some(i) = line.find('=').filter(|i| *i > 0) else { continue };
            let k = line[..i].trim().to_string();
            if let Some((key, v)) = keys.iter().find(|(key, _)| *key == k) {
                *line = format!("{k}={v}");
                done.push(key);
            }
        }
        for (k, v) in keys {
            if !done.contains(k) {
                lines.push(format!("{k}={v}"));
            }
        }
        let fresh = plus(path, ".new");
        let out = lines.join(nl) + nl;
        std::fs::write(&fresh, out.chars().map(|c| c as u32 as u8).collect::<Vec<u8>>())?;
        paths::move_over(&fresh, path)?;
        Ok(())
    }

    /// ((Triforce, 11-26) A backup put back in one step (through .new, then a move): a copy cut off half way left the options
    /// file half written.
    pub fn restore(backup: &Path, path: &Path) -> Result<()> {
        let fresh = plus(path, ".new");
        std::fs::copy(backup, &fresh)?;
        paths::move_over(&fresh, path)?;
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn place(name: &str, avg: f64, low: f64) -> PlaceResult {
        PlaceResult { place: name.into(), average_fps: avg, one_percent_low: low, ..Default::default() }
    }

    #[test]
    fn rules() {
        let now = HashMap::new();
        let p1 = vec![place("A", 100.0, 70.0), place("B", 90.0, 50.0)];
        let p2 = vec![place("A", 120.0, 100.0), place("B", 100.0, 85.0)];
        let second = (UP_FSR3, "AMD FSR 3.1".to_string());
        let recs = Benchmark::recommend(&now, &p1, Some(&p2), Some(&second), 144);
        let get = |k: &str| recs.iter().find(|r| r.key == k).unwrap().to;
        assert_eq!(get(K_UPSCALER), UP_FSR3);
        assert_eq!(get(K_RESOLUTION), RES_QUALITY);
        assert_eq!(get(K_CAP), 0);
        assert_eq!(get(K_STEADY), 0);
        let alone = Benchmark::recommend(&now, &p1, None, None, 0);
        assert_eq!(alone.iter().find(|r| r.key == K_STEADY).unwrap().to, STEADY_REFRESH_STEPS, "B's low under 80 % of its average");
        assert!(Benchmark::summary(&p1, Some(&p2), Some("AMD FSR 3.1")).contains("With AMD FSR 3.1 the slowest place holds 85, so it is worth turning on."));
        assert_eq!(Benchmark::summary(&[place("A", 61.0, 60.5)], None, None), "Your PC holds <b>above 60 fps everywhere</b> at your settings (the slowest place's low: 61).");
        assert_eq!(Benchmark::skipped_note(&["Lake <Hylia>".into()]), " Lake &lt;Hylia&gt; was left out: the game would not take Link there from your save.");
    }

    #[test]
    fn helpers() {
        let half = |off: f64, on: f64| HelperHalves { off_fps: off, off_low: off / 2.0, on_fps: on, on_low: on / 2.0, ..Default::default() };
        let mut a = place("A", 0.0, 0.0);
        a.helpers = Some(half(100.0, 110.0));
        let mut b = place("B", 0.0, 0.0);
        b.helpers = Some(half(100.0, 101.0));
        let both = vec![a.clone(), b.clone()];
        let now = HashMap::from([(K_HELPERS.to_string(), 3)]);
        assert_eq!(Benchmark::recommend_helpers(&now, &both).unwrap().to, HELPERS_AUTOMATIC);
        assert_eq!(Benchmark::recommend_helpers(&now, std::slice::from_ref(&a)).unwrap().to, 3);
        assert_eq!(Benchmark::recommend_helpers(&now, std::slice::from_ref(&b)).unwrap().to, HELPERS_OFF);
        assert!(Benchmark::recommend_helpers(&now, &[place("C", 1.0, 1.0)]).is_none());
        assert_eq!(Benchmark::as_recommended(&both, HELPERS_AUTOMATIC)[0].average_fps, 110.0);
        assert_eq!(Benchmark::as_recommended(&both, HELPERS_OFF)[0].average_fps, 100.0);
        let run = BenchRun { scenes: both, helper_threads: Some(3), ..Default::default() };
        assert_eq!(Benchmark::helper_note(&run), " With the 3 replay helper threads on: faster in A +10%, not elsewhere, so Automatic decides as you play.");
    }

    #[test]
    fn ini_and_results() {
        let dir = std::env::temp_dir().join(format!("tf-logic-bench-{}", uuid::Uuid::new_v4()));
        std::fs::create_dir_all(&dir).unwrap();
        let ini = dir.join("triforce_options.ini");
        std::fs::write(&ini, b"vsync=1\r\nname=\xe9t\xe9\r\nvsync = 2\r\n").unwrap();
        assert_eq!(bench_ini::read(&ini).get(K_VSYNC), Some(&2));
        bench_ini::set(&ini, &[(K_VSYNC, 0), (K_CAP, 5)]).unwrap();
        assert_eq!(std::fs::read(&ini).unwrap(), b"vsync=0\r\nname=\xe9t\xe9\r\nvsync=0\r\nframe_rate_cap=5\r\n");
        let results = dir.join("results.json");
        std::fs::write(
            &results,
            r#"{"version":1,"stopped":false,"gpu":"X","scenes":[{"name":"A","avg":90.5,"low1":60,"low01":50,"frametimes_ms":[11.1,12],
               "helpers":{"first":"on","off":{"avg":80,"low1":40},"on":{"avg":90,"low1":45,"frametimes_ms":[1]}}}],"skipped":["B",""],"helper_test":{"threads":3}}"#,
        )
        .unwrap();
        let run = Benchmark::read_results(&results, Duration::from_secs(1)).unwrap();
        assert_eq!(run.scenes[0].average_fps, 90.5);
        assert_eq!(run.scenes[0].frame_times, vec![11.1, 12.0]);
        let h = run.scenes[0].helpers.as_ref().unwrap();
        assert!(h.on_first && h.on_times == vec![1.0] && h.verdict() == 1);
        assert_eq!((run.gpu.as_deref(), run.skipped.clone(), run.helper_threads), (Some("X"), vec!["B".to_string()], Some(3)));
        assert!(run.scenes[0].split.is_none() && run.scenes[0].still.is_none() && run.version == 1 && run.gpu_time.is_none(), "v1: no split");
        // ((Triforce, 12-07) results v2: the windows' split, the still baseline and the tests)
        std::fs::write(
            &results,
            r#"{"version":2,"stopped":false,"gpu_time":true,"trials_asked":2,"scenes":[{"name":"A","avg":90,"low1":60,"low01":50,"max_ms":31.5,
               "frame_ms":11.1,"gpu_ms":10.2,"prep_ms":4.5,"pipe_ms":0.1,"shader_ms":-1,
               "still":{"fps":95,"low1":80,"frame_ms":10.5,"gpu_ms":9.9,"prep_ms":4,"pipe_ms":0,"shader_ms":0,"frames":380},
               "trials":[{"name":"DLSS","fps":120,"low1":99,"frame_ms":8.3,"gpu_ms":6,"prep_ms":4,"pipe_ms":0,"shader_ms":0,"frames":480,"applied":true},
                         {"name":"X","fps":95,"low1":80,"frame_ms":10.5,"gpu_ms":-1,"prep_ms":4,"pipe_ms":0,"shader_ms":0,"frames":380,"applied":false}]}]}"#,
        )
        .unwrap();
        let v2 = Benchmark::read_results(&results, Duration::ZERO).unwrap();
        let a = &v2.scenes[0];
        assert_eq!((v2.version, v2.gpu_time, v2.trials_asked, a.max_ms), (2, Some(true), 2, 31.5));
        assert_eq!(a.split.as_ref().map(|w| (w.fps, w.gpu_ms, w.shader_ms)), Some((90.0, 10.2, -1.0)), "the scene's own avg; -1 kept");
        assert_eq!(a.still.as_ref().map(|w| (w.fps, w.frames)), Some((95.0, 380.0)));
        assert_eq!(a.trials.iter().map(|t| (t.name.as_str(), t.w.fps, t.applied)).collect::<Vec<_>>(), [("DLSS", 120.0, true), ("X", 95.0, false)]);
        let _ = std::fs::remove_dir_all(&dir);
    }
}
