//! ((Triforce, 12-07) The benchmark's second version: what the run tests and what it recommends. The owner: "our benchmark
//! sucks. It doesn't actually help people at all. And the settings recommended usually dont help the user at all". The first
//! version measured the player's settings, then guessed from a rule table (an upscaler on when a second whole run was 15 %
//! faster, a cap from the lows, Steady frame rate from how uneven they were): nothing it said was measured to help.
//!
//! Now:
//!   * the player picks a goal first (Goal): a steady 60, a high refresh rate (their screen's), or the best picture that
//!     still holds 60;
//!   * the launcher plans the tests that goal needs from the player's own settings (plan): each a few settings the game
//!     switches LIVE in the same run, on a still camera, against a still baseline of the same view (host/hos_bench.c
//!     HOS_BENCH_TRIALS, the game's side, D:\src\priv\bench\SPEC.md);
//!   * the game says, for every place, how long a frame took on the graphics card, how long the processor took to prepare it
//!     and how long the replay waited for shaders being built (the renderer's own counters), so the launcher can say what
//!     limits each place (limit_of) instead of guessing;
//!   * only what measured faster by 5 % or more is recommended (Effect, Verdict), the least visible change first, and only as
//!     much as the goal needs (advise); each change shows what it measured;
//!   * the player applies all or some, and "Check it" runs the tour again with them, so the result is measured too;
//!   * settings that need a restart (Foliage, Texture detail, Frame generation) cannot be switched live: they are offered as a
//!     follow-up run of their own (followups), never claimed unmeasured.
//!
//! Pure functions over the game's results: tests/logic and the unit tests below run them without a game.

use std::collections::HashMap;

use crate::benchmark::{BenchRun, PlaceResult, SettingChange, TrialWindow, Window, K_CAP, K_FRAME_GEN, K_RESOLUTION, K_UPSCALER};

// the options file's keys (gpu/vk/vk_menu.cpp ini_key: a row's name lower-cased, spaces as '_')
/// Anti-aliasing's key.
pub const K_AA: &str = "anti-aliasing";
/// Grass distance's key.
pub const K_GRASS: &str = "grass_distance";
/// Shadow resolution's key.
pub const K_SHADOWS: &str = "shadow_resolution";
/// Evil HD's key.
pub const K_EVIL: &str = "evil_hd";
/// ReShade preset's key.
pub const K_RESHADE: &str = "reshade_preset";
/// Foliage's key (needs a restart).
pub const K_FOLIAGE: &str = "foliage";
/// Texture detail's key (needs a restart).
pub const K_TEX: &str = "texture_detail";
/// Auto (this PC)'s key: on, it re-tunes the rows below in play (vk_menu.cpp auto_row_set: changing one by hand turns it off).
pub const K_AUTO_PC: &str = "auto_pc";
/// The rows Auto (this PC) sets: a change to one of them turns it off, as the menu does.
pub const AUTO_ROWS: [&str; 5] = [K_UPSCALER, K_RESOLUTION, K_TEX, K_SHADOWS, K_GRASS];

// upscaler_rows.h: the Upscaler row's values (the launcher's own copy: tf-features has the menu's labels)
const GAME: i32 = 0;
const DLSS: i32 = 1;
const DLAA: i32 = 2;
const FSR3: i32 = 3;
const FSR4: i32 = 4;
const FSR4_AA: i32 = 5;
const FSR3_AA: i32 = 6;
const XESS: i32 = 8;
const XESS_AA: i32 = 9;
// the Render resolution row: 0 Auto (the game's dynamic), 1 100 %, 2 75 %, 3 67 % (Quality), 4 50 % (Performance), 5 58 %
// (Balanced), 6 33 %
const RES_AUTO: i32 = 0;
const RES_100: i32 = 1;
const RES_75: i32 = 2;
const RES_Q: i32 = 3;
const RES_P: i32 = 4;
const RES_B: i32 = 5;

/// The most tests the game takes in one run (host/hos_bench.c).
pub const MAX_TRIALS: usize = 8;
/// A test counts as faster only from this (the run-to-run spread of a still view's average on a lab PC is ~2-3 %).
pub const HELPS: f64 = 1.05;
/// Within this of the baseline a test changed nothing measurable.
pub const NOISE: f64 = 0.03;
/// The panned window of each place (s), and each still or test window (s): about 10 s a place before the tests.
pub const PLACE_SECONDS: u32 = 10;
/// Each test's window and its baseline's (s). ((Triforce, 12-07) the lab's still views agreed within 1 % from run to run at 4 s;
/// with a baseline before each test (A B A C) 3 s keeps a run near its first length)
pub const TRIAL_SECONDS: u32 = 3;
/// The frame rate caps the High refresh goal picks from (the Frame rate cap row's value, its fps).
const CAPS: [(i32, i32); 6] = [(0, 60), (1, 90), (2, 120), (3, 144), (4, 165), (5, 240)];

/// What the player wants from the benchmark.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Goal {
    /// A steady 60: every place's lows at 60 or above, capped at 60.
    Smooth60,
    /// The screen's refresh rate (120, 144, ...), as near as the PC can.
    HighRefresh,
    /// The best picture that still holds 60.
    Looks,
}

impl Goal {
    /// The page's id.
    pub fn id(self) -> &'static str {
        match self {
            Goal::Smooth60 => "smooth60",
            Goal::HighRefresh => "high",
            Goal::Looks => "looks",
        }
    }

    /// From the page's id.
    pub fn from_id(id: &str) -> Option<Goal> {
        match id {
            "smooth60" => Some(Goal::Smooth60),
            "high" => Some(Goal::HighRefresh),
            "looks" => Some(Goal::Looks),
            _ => None,
        }
    }

    /// The frame rate every place's 1 % low should reach: 60, or the screen's refresh (90 to 240; 120 when not known).
    pub fn target(self, display_hz: i32) -> f64 {
        match self {
            Goal::HighRefresh => high_target(display_hz) as f64,
            _ => 60.0,
        }
    }

    /// Its name on the page.
    pub fn name(self, display_hz: i32) -> String {
        match self {
            Goal::Smooth60 => "Smooth 60".into(),
            Goal::HighRefresh => format!("High refresh ({})", high_target(display_hz)),
            Goal::Looks => "Best looking at 60".into(),
        }
    }

    /// Does it lower settings for speed (else it raises them for the picture)?
    fn faster(self) -> bool {
        self != Goal::Looks
    }
}

/// The High refresh goal's frame rate: the screen's refresh rate between 90 and 240; 120 when not known or a 60 Hz screen.
pub fn high_target(display_hz: i32) -> i32 {
    if display_hz >= 85 {
        display_hz.min(240)
    } else {
        120
    }
}

/// What the launcher knows about the PC for the plan.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Pc {
    /// NVIDIA DLSS runs here (an NVIDIA card and a game built with it).
    pub dlss: bool,
    /// The main screen's refresh rate (0: not known).
    pub display_hz: i32,
}

/// One test: a few settings the game switches live (or, restart true, in a follow-up run of its own).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Trial {
    /// Its id on the page.
    pub id: String,
    /// Its name: the game's panel and results name it so (no '|', ';' or ',').
    pub name: String,
    /// Tests of one group set the same rows: at most one of them is picked.
    pub group: &'static str,
    /// The settings: options file keys and the rows' values.
    pub sets: Vec<(String, i32)>,
    /// It makes the picture better (it costs speed) rather than faster.
    pub prettier: bool,
    /// It needs a restart: a follow-up run, not a live test.
    pub restart: bool,
    /// For a faster test, how much of the picture it gives up (1 hardly seen, 2 seen, 3 clearly softer); for a prettier
    /// one, how much it adds (1 a little, 3 a lot). The plan takes the least visible changes first.
    pub look: i32,
    /// What it changes, in a few words.
    pub what: String,
}

fn trial(name: &str, group: &'static str, sets: &[(&str, i32)], prettier: bool, look: i32, what: &str) -> Trial {
    // (its words lower-cased and joined by '-': "render-resolution-75")
    let id = name.to_ascii_lowercase().split(|c: char| !c.is_ascii_alphanumeric()).filter(|w| !w.is_empty()).collect::<Vec<_>>().join("-");
    Trial {
        id,
        name: name.into(),
        group,
        sets: sets.iter().map(|(k, v)| (k.to_string(), *v)).collect(),
        prettier,
        restart: false,
        look,
        what: what.into(),
    }
}

/// upscaler_rows.h engine: an engine's native AA is the engine's.
fn engine(up: i32) -> i32 {
    match up {
        DLAA => DLSS,
        FSR4_AA => FSR4,
        FSR3_AA => FSR3,
        XESS_AA => XESS,
        _ => up,
    }
}

fn native_of(eng: i32) -> i32 {
    match eng {
        DLSS => DLAA,
        FSR4 => FSR4_AA,
        FSR3 => FSR3_AA,
        XESS => XESS_AA,
        e => e,
    }
}

fn full_scale(up: i32) -> bool {
    matches!(up, DLAA | FSR4_AA | FSR3_AA | XESS_AA)
}

fn engine_name(eng: i32) -> &'static str {
    match eng {
        DLSS => "NVIDIA DLSS",
        FSR3 => "AMD FSR 3.1",
        FSR4 => "AMD FSR 4",
        XESS => "Intel XeSS",
        _ => "The game's upscaler",
    }
}

fn native_name(eng: i32) -> &'static str {
    match eng {
        DLSS => "NVIDIA DLAA",
        FSR3 => "AMD FSR 3.1 Native AA",
        FSR4 => "AMD FSR 4 Native AA",
        XESS => "Intel XeSS Native AA",
        _ => "Native resolution",
    }
}

/// The tests for a goal, from the player's settings (`now`, the options file) and the PC: what could make it faster (the
/// upscaler or the render resolution a step lighter, and every heavier setting the player has on, back to the game's), and
/// for the best picture, what could make it look better. Only rows that apply live; at most MAX_TRIALS.
pub fn plan(goal: Goal, now: &HashMap<String, i32>, pc: Pc) -> Vec<Trial> {
    let get = |k: &str, d: i32| now.get(k).copied().unwrap_or(d);
    let (up, res, aa, grass, shadows, evil, reshade) =
        (get(K_UPSCALER, GAME), get(K_RESOLUTION, RES_AUTO), get(K_AA, 0), get(K_GRASS, 0), get(K_SHADOWS, 0), get(K_EVIL, 0), get(K_RESHADE, 0));
    let eng = engine(up);
    let temporal = matches!(eng, DLSS | FSR3 | FSR4 | XESS);
    let mut faster = Vec::new();
    // the 3D drawn smaller: an upscaler at Quality for the game's own, or a step down the engine's modes. ((Triforce, 12-07)
    // the Render resolution first, then the Upscaler: the game sets them as the menu's arrows do (upscaler_rows.h
    // step_engine), and an engine chosen at 100 % is its native AA (DLSS at 100 % is DLAA). The lab's first run sent
    // "dlss=1,resolution=3": the Upscaler's step from the game's own at 100 % gave DLAA, never DLSS, so the game refused it
    // and the test measured the game's own at 67 %, named DLSS Quality. At 67 % first, the Upscaler's step is DLSS Quality)
    if temporal {
        let (mode, look, name) = if full_scale(up) || res == RES_100 || res == RES_75 {
            (RES_Q, 1, "Quality")
        } else if res == RES_Q {
            (RES_B, 2, "Balanced")
        } else if res == RES_B {
            (RES_P, 3, "Performance")
        } else {
            (-1, 0, "")
        };
        if mode >= 0 {
            faster.push(trial(&format!("{} {name}", engine_name(eng)), "upscale", &[(K_RESOLUTION, mode), (K_UPSCALER, eng)], false, look, "draws the 3D smaller and upscales it"));
        }
    } else {
        if pc.dlss {
            faster.push(trial("NVIDIA DLSS Quality", "upscale", &[(K_RESOLUTION, RES_Q), (K_UPSCALER, DLSS)], false, 1, "draws the 3D at 67 % and upscales it with DLSS"));
        } else {
            faster.push(trial("AMD FSR 3.1 Quality", "upscale", &[(K_RESOLUTION, RES_Q), (K_UPSCALER, FSR3)], false, 2, "draws the 3D at 67 % and upscales it with FSR"));
        }
        if eng == GAME && res == RES_100 {
            faster.push(trial("Render resolution 75%", "upscale", &[(K_RESOLUTION, RES_75)], false, 2, "draws the 3D at 75 %"));
        } else if eng == GAME && res == RES_75 {
            faster.push(trial("Render resolution 67%", "upscale", &[(K_RESOLUTION, RES_Q)], false, 3, "draws the 3D at 67 %"));
        }
    }
    if evil == 1 {
        faster.push(trial("Evil HD off", "evil", &[(K_EVIL, 0)], false, 2, "turns off Evil HD's ambient occlusion, SMAA Ultra and 16x filtering"));
    }
    if aa == 3 && eng == GAME && evil == 0 {
        faster.push(trial("Anti-aliasing Game SMAA", "aa", &[(K_AA, 0)], false, 1, "the game's own SMAA in place of SMAA Ultra"));
    }
    if grass > 0 {
        faster.push(trial("Grass distance Game's", "grass", &[(K_GRASS, 0)], false, 1, "short grass drawn as far as the game's own"));
    }
    if shadows > 0 {
        faster.push(trial("Shadow resolution Game's", "shadows", &[(K_SHADOWS, 0)], false, 1, "the game's own sun shadows"));
    }
    if reshade != 0 {
        faster.push(trial("ReShade preset off", "reshade", &[(K_RESHADE, 0)], false, 3, "your ReShade look off"));
    }
    if goal.faster() {
        faster.truncate(MAX_TRIALS);
        return faster;
    }
    // the best picture: what could look better, then (for a PC under 60) what could make room for it
    let mut prettier = Vec::new();
    // (an engine's native AA as the menu reaches it: the game's own at 100 %, then the Upscaler's step to the engine)
    if eng == GAME || eng == 7 {
        if pc.dlss {
            prettier.push(trial("NVIDIA DLAA", "upscale", &[(K_RESOLUTION, RES_100), (K_UPSCALER, DLAA)], true, 3, "the 3D at full size, smoothed by DLSS"));
        }
        if res != RES_100 || eng == 7 {
            prettier.push(trial("Render resolution Native", "upscale", &[(K_UPSCALER, GAME), (K_RESOLUTION, RES_100)], true, 3, "the 3D at your screen's full size"));
        }
    } else if !full_scale(up) {
        prettier.push(trial(
            native_name(eng),
            "upscale",
            &[(K_UPSCALER, GAME), (K_RESOLUTION, RES_100), (K_UPSCALER, native_of(eng))],
            true,
            3,
            "the 3D at full size, smoothed by the upscaler",
        ));
    }
    if evil == 0 {
        prettier.push(trial("Evil HD", "evil", &[(K_EVIL, 1)], true, 3, "ambient occlusion, SMAA Ultra and 16x texture filtering"));
    }
    if shadows < 2 {
        prettier.push(trial("Shadow resolution Highest", "shadows", &[(K_SHADOWS, 2)], true, 1, "sharper sun shadows on fences, chains and leaves"));
    }
    if grass < 2 {
        prettier.push(trial("Grass distance 3x", "grass", &[(K_GRASS, 2)], true, 1, "short grass drawn three times as far"));
    }
    prettier.extend(faster.into_iter().filter(|f| f.group == "upscale" || f.group == "reshade"));
    prettier.truncate(MAX_TRIALS);
    prettier
}

/// HOS_BENCH_TRIALS: "<name>|<key>=<value>,...;..." (the live tests only).
pub fn env_of(trials: &[Trial]) -> String {
    trials
        .iter()
        .filter(|t| !t.restart)
        .take(MAX_TRIALS)
        .map(|t| format!("{}|{}", t.name, t.sets.iter().map(|(k, v)| format!("{k}={v}")).collect::<Vec<_>>().join(",")))
        .collect::<Vec<_>>()
        .join(";")
}

/// About how long a run takes (s): the game's start and the save, then each place (the trip, the panned window, the still
/// one, each test with its settling).
pub fn estimate_seconds(trials: usize, places: usize, helper_test: bool) -> u32 {
    // (the still view, then each test with its settling and put back, each after the first with its own baseline)
    let t = TRIAL_SECONDS as usize;
    let tests = if trials > 0 { 1 + t + trials * (3 + t) + (trials - 1) * t } else { 0 };
    let per = 7 + PLACE_SECONDS as usize * if helper_test { 2 } else { 1 } + tests;
    (30 + places * per) as u32
}

/// A window's frame rate with the waits for shaders being built taken out (the first time a view or a setting needs a
/// shader the replay waits for it once: a hitch the second visit has not, which would count against whichever window met
/// it). Only when the waits are worth it (3 % of the frame and more); else the window's own frame rate.
pub fn clean_fps(w: &Window) -> f64 {
    if w.frame_ms > 0.0 && w.pipe_ms >= 0.0 && w.shader_ms >= 0.0 {
        let waits = w.pipe_ms + w.shader_ms;
        if waits >= 0.03 * w.frame_ms {
            return 1000.0 / f64::max(w.frame_ms * 0.25, w.frame_ms - waits);
        }
    }
    if w.fps > 0.0 {
        w.fps
    } else if w.frame_ms > 0.0 {
        1000.0 / w.frame_ms
    } else {
        0.0
    }
}

/// What holds a place back.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Limit {
    /// The graphics card: it was busy nearly the whole frame.
    Gpu,
    /// The processor (the game's own work or preparing the frames): the card waited for it.
    Cpu,
    /// Not known (the game had no GPU timings, and no test told).
    Unknown,
}

impl Limit {
    /// The page's id.
    pub fn id(self) -> &'static str {
        match self {
            Limit::Gpu => "gpu",
            Limit::Cpu => "cpu",
            Limit::Unknown => "unknown",
        }
    }
}

/// A place's limit, and whether shaders being built cost it frames.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct PlaceLimit {
    /// What holds it back.
    pub limit: Limit,
    /// Waits for shaders being built took 5 % of its frame time or more (they go once the game's shader cache has them).
    pub shaders: bool,
    /// The graphics card's share of the frame (0..1; -1 not known).
    pub gpu_share: f64,
    /// The processor's frame preparation's share (0..1; -1 not known).
    pub prep_share: f64,
}

/// What limits a place: from its still view's per-frame times where they have the card's (else the panned window's); with
/// no GPU times, from the tests (a lighter upscale 10 % faster there: the card; tests that changed nothing: the processor).
/// Shaders being built: from the panned window, whose turn meets new views. ((Triforce, 12-07) the lab's first real run, RTX
/// 4070 SUPER: the panned window's average held its hitches (an 82 ms frame at Hyrule Field), and the card's share there came to
/// 78 %, "the processor", where DLSS was 13 % faster; on the still view the card was busy 89 % there and 66 % at the Market,
/// where DLSS gained 2 %: the still view agrees with the tests)
pub fn limit_of(p: &PlaceResult, gpu_time: bool, effects: &[Effect]) -> PlaceLimit {
    let ok = |w: &&Window| w.frame_ms > 0.0;
    let (split, still) = (p.split.as_ref().filter(ok), p.still.as_ref().filter(ok));
    let mut out = PlaceLimit { limit: Limit::Unknown, shaders: false, gpu_share: -1.0, prep_share: -1.0 };
    if let Some(w) = split.or(still) {
        if w.pipe_ms >= 0.0 && w.shader_ms >= 0.0 {
            out.shaders = (w.pipe_ms + w.shader_ms) >= 0.05 * w.frame_ms;
        }
    }
    if let Some(w) = still.filter(|w| w.gpu_ms > 0.0).or(split) {
        if w.prep_ms >= 0.0 {
            out.prep_share = (w.prep_ms / w.frame_ms).min(1.0);
        }
        if gpu_time && w.gpu_ms > 0.0 {
            out.gpu_share = (w.gpu_ms / w.frame_ms).min(1.0);
            out.limit = if out.gpu_share >= 0.8 { Limit::Gpu } else { Limit::Cpu };
        }
    }
    if out.limit == Limit::Unknown {
        let here: Vec<f64> = effects.iter().filter(|e| !e.trial.prettier && e.applied).filter_map(|e| e.ratio_at(&p.place)).collect();
        let upscale = effects.iter().filter(|e| !e.trial.prettier && e.trial.group == "upscale").filter_map(|e| e.ratio_at(&p.place)).fold(0.0, f64::max);
        if upscale >= 1.10 {
            out.limit = Limit::Gpu;
        } else if !here.is_empty() && here.iter().all(|r| *r < HELPS) {
            out.limit = Limit::Cpu;
        }
    }
    out
}

/// A test's measured effect at one place.
#[derive(Debug, Clone, PartialEq)]
pub struct PlaceEffect {
    /// The place.
    pub place: String,
    /// The test's frame rate over the baseline's (1.10: 10 % faster).
    pub ratio: f64,
}

/// What a test measured.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Verdict {
    /// Faster by 5 % or more: worth it for speed.
    Helps,
    /// Within the noise, or under 5 %: not worth the picture it costs.
    NoGain,
    /// Slower.
    Slower,
    /// A prettier test that costs nothing measurable.
    Free,
    /// A prettier test that costs frame rate (how much: Effect::mean).
    Costs,
    /// The game did not take its settings (an upscaler this PC does not have).
    NotTaken,
    /// Not measured (an older game, or a place left out).
    NotMeasured,
}

impl Verdict {
    /// The page's id.
    pub fn id(self) -> &'static str {
        match self {
            Verdict::Helps => "helps",
            Verdict::NoGain => "nogain",
            Verdict::Slower => "slower",
            Verdict::Free => "free",
            Verdict::Costs => "costs",
            Verdict::NotTaken => "nottaken",
            Verdict::NotMeasured => "none",
        }
    }
}

/// A test and what it measured at each place.
#[derive(Debug, Clone, PartialEq)]
pub struct Effect {
    /// The test.
    pub trial: Trial,
    /// Each place's ratio.
    pub places: Vec<PlaceEffect>,
    /// The places' ratios together (their geometric mean; 1 when none).
    pub mean: f64,
    /// The game took its settings.
    pub applied: bool,
    /// The verdict.
    pub verdict: Verdict,
}

impl Effect {
    /// Its ratio at a place.
    pub fn ratio_at(&self, place: &str) -> Option<f64> {
        self.places.iter().find(|p| p.place == place).map(|p| p.ratio)
    }

    /// Its percent ("+18%", "-4%", "0%").
    pub fn percent(&self) -> String {
        pct(self.mean)
    }
}

/// A ratio as a signed percent, rounded ("+18%", "-4%", "0%").
pub fn pct(ratio: f64) -> String {
    let p = ((ratio - 1.0) * 100.0).round();
    if p == 0.0 {
        "0%".into()
    } else if p > 0.0 {
        format!("+{p}%")
    } else {
        format!("-{}%", -p)
    }
}

fn geo_mean(r: &[f64]) -> f64 {
    if r.is_empty() {
        return 1.0;
    }
    (r.iter().map(|x| x.max(1e-6).ln()).sum::<f64>() / r.len() as f64).exp()
}

fn judge(t: &Trial, ratios: &[f64], slowest: Option<f64>, applied: bool) -> (f64, Verdict) {
    let mean = geo_mean(ratios);
    if ratios.is_empty() {
        return (mean, Verdict::NotMeasured);
    }
    if !applied {
        return (mean, Verdict::NotTaken);
    }
    let v = if t.prettier {
        if mean >= 1.0 - NOISE { Verdict::Free } else { Verdict::Costs }
    } else if mean >= HELPS || slowest.is_some_and(|s| s >= HELPS) && mean >= 1.0 + NOISE / 1.5 {
        Verdict::Helps
    } else if mean < 1.0 - NOISE {
        Verdict::Slower
    } else {
        Verdict::NoGain
    };
    (mean, v)
}

fn trial_window<'a>(p: &'a PlaceResult, name: &str) -> Option<&'a TrialWindow> {
    p.trials.iter().find(|t| t.name == name)
}

/// The live tests' effects: each place's test window against its still baseline.
pub fn effects(run: &BenchRun, trials: &[Trial]) -> Vec<Effect> {
    // (the slowest place by its still baseline: a test that lifts it by 5 % helps where it matters most)
    let slowest = run.scenes.iter().filter(|p| p.still.is_some()).min_by(|a, b| {
        let fa = a.still.as_ref().map(clean_fps).unwrap_or(0.0);
        let fb = b.still.as_ref().map(clean_fps).unwrap_or(0.0);
        fa.total_cmp(&fb)
    });
    trials
        .iter()
        .filter(|t| !t.restart)
        .map(|t| {
            let mut places = Vec::new();
            let mut applied = false;
            for p in &run.scenes {
                let (Some(base), Some(tw)) = (p.still.as_ref(), trial_window(p, &t.name)) else { continue };
                // ((Triforce, 12-07) taken only whole: a test the game took part of measured something else under its name
                // (the lab's first "DLSS Quality": the Upscaler refused, the resolution taken))
                applied |= tw.applied && tw.taken.is_none_or(|n| n >= t.sets.len() as i32);
                // ((Triforce, 12-07) against its own baseline, the still view just before it (A B A C), where the game has one
                let (b, f) = (clean_fps(tw.base.as_ref().unwrap_or(base)), clean_fps(&tw.w));
                if b > 0.0 && f > 0.0 {
                    places.push(PlaceEffect { place: p.place.clone(), ratio: f / b });
                }
            }
            let ratios: Vec<f64> = places.iter().map(|p| p.ratio).collect();
            let at_slowest = slowest.and_then(|s| places.iter().find(|p| p.place == s.place)).map(|p| p.ratio);
            let (mean, verdict) = judge(t, &ratios, at_slowest, applied);
            Effect { trial: t.clone(), places, mean, applied, verdict }
        })
        .collect()
}

/// A restart setting's effect, from a follow-up run with it against the first run's panned windows (the same scripted
/// turn at each place: comparable from run to run, a little noisier than the live tests).
pub fn followup_effect(first: &BenchRun, with: &BenchRun, trial: &Trial) -> Effect {
    let mut places = Vec::new();
    for p in &with.scenes {
        if let Some(b) = first.scenes.iter().find(|b| b.place == p.place) {
            let (bf, wf) = (window_fps(b), window_fps(p));
            if bf > 0.0 && wf > 0.0 {
                places.push(PlaceEffect { place: p.place.clone(), ratio: wf / bf });
            }
        }
    }
    let ratios: Vec<f64> = places.iter().map(|p| p.ratio).collect();
    let slowest = first.scenes.iter().min_by(|a, b| a.one_percent_low.total_cmp(&b.one_percent_low)).and_then(|s| places.iter().find(|p| p.place == s.place)).map(|p| p.ratio);
    let applied = !places.is_empty();
    let (mean, verdict) = judge(trial, &ratios, slowest, applied);
    Effect { trial: trial.clone(), places, mean, applied, verdict }
}

/// A place's panned window's frame rate, the shader waits out.
fn window_fps(p: &PlaceResult) -> f64 {
    match &p.split {
        Some(w) if w.frame_ms > 0.0 => clean_fps(&Window { fps: p.average_fps, ..w.clone() }),
        _ => p.average_fps,
    }
}

/// The restart settings worth a follow-up run for this goal: only where the live picks leave a place under the goal and
/// the setting could lift it (Foliage Reduced where the graphics card is the limit; Texture detail Reduced where frames
/// hitch with no shaders to blame; frame generation for the High refresh goal).
pub fn followups(goal: Goal, now: &HashMap<String, i32>, run: &BenchRun, limits: &[PlaceLimit], unmet: &[bool]) -> Vec<Trial> {
    let get = |k: &str, d: i32| now.get(k).copied().unwrap_or(d);
    let mut out = Vec::new();
    if goal == Goal::Looks || !unmet.iter().any(|u| *u) {
        return out;
    }
    let under = |f: &dyn Fn(usize) -> bool| unmet.iter().enumerate().any(|(i, u)| *u && f(i));
    let mut follow = |name: &str, group: &'static str, key: &str, value: i32, look: i32, what: &str| {
        let mut t = trial(name, group, &[(key, value)], false, look, what);
        t.restart = true;
        out.push(t);
    };
    if get(K_FOLIAGE, 0) == 0 && under(&|i| limits.get(i).is_some_and(|l| l.limit == Limit::Gpu)) {
        follow("Foliage Reduced", "foliage", K_FOLIAGE, 1, 2, "thins the grass, bushes, ferns and small stones");
    }
    let hitches = |i: usize| {
        run.scenes.get(i).is_some_and(|p| p.low01 > 0.0 && p.low01 < 0.5 * p.average_fps) && limits.get(i).is_some_and(|l| !l.shaders)
    };
    if get(K_TEX, 0) <= 1 && get(K_EVIL, 0) == 0 && under(&hitches) {
        follow("Texture detail Reduced", "texture", K_TEX, 2, 2, "keeps less texture detail in video memory");
    }
    if goal == Goal::HighRefresh && get(K_FRAME_GEN, 0) == 0 {
        follow("Frame generation", "framegen", K_FRAME_GEN, 2, 2, "makes a frame between each two of the game's (AMD FSR 3.1, any card)");
    }
    out
}

/// A place as the results show it.
#[derive(Debug, Clone, PartialEq)]
pub struct PlaceView {
    /// Its name.
    pub name: String,
    /// At the player's settings: average fps.
    pub fps: f64,
    /// At the player's settings: 1 % low.
    pub low: f64,
    /// With the picks (projected from the tests): average fps.
    pub fps_with: f64,
    /// With the picks: 1 % low.
    pub low_with: f64,
    /// What limits it.
    pub limit: PlaceLimit,
}

/// The benchmark's advice for a goal.
#[derive(Debug, Clone, PartialEq)]
pub struct Advice {
    /// The goal.
    pub goal: Goal,
    /// Its frame rate.
    pub target: f64,
    /// Every test measured, the live ones first.
    pub effects: Vec<Effect>,
    /// The tests picked (their ids).
    pub picks: Vec<String>,
    /// The places, now and with the picks.
    pub places: Vec<PlaceView>,
    /// The restart settings worth a follow-up run.
    pub followups: Vec<Trial>,
    /// The Frame rate cap for the goal (None: as it is).
    pub cap: Option<i32>,
    /// The verdict (HTML, the places' names encoded).
    pub verdict: String,
}

/// The places' 1 % lows and averages with these picks: each place's own figures times each picked test's ratio there (its
/// mean where it has none).
pub fn project(run: &BenchRun, effects: &[Effect], picks: &[String]) -> Vec<(f64, f64)> {
    run.scenes
        .iter()
        .map(|p| {
            let k: f64 = effects.iter().filter(|e| picks.contains(&e.trial.id)).map(|e| e.ratio_at(&p.place).unwrap_or(e.mean)).product();
            (p.average_fps * k, p.one_percent_low * k)
        })
        .collect()
}

/// The goal's met at a place: its 1 % low within 2 % of the goal (the lows of a 10 s window move that much run to run).
pub fn meets(low: f64, target: f64) -> bool {
    low >= target * 0.98
}

/// The picks for a goal: the tests that measured faster, the least visible first, taken until every place's low reaches
/// the goal (or none is left); for the best picture, then the prettier tests, the biggest look first, each taken only if
/// every place still holds 60 with it (one cheap enough to cost nothing measurable is always taken).
pub fn pick(goal: Goal, target: f64, run: &BenchRun, effects: &[Effect]) -> Vec<String> {
    let mut picks: Vec<String> = Vec::new();
    let mut groups: Vec<&str> = Vec::new();
    let lows = |picks: &[String]| project(run, effects, picks).into_iter().map(|(_, l)| l).collect::<Vec<f64>>();
    let all_meet = |l: &[f64]| !l.is_empty() && l.iter().all(|x| meets(*x, target));
    let mut faster: Vec<&Effect> = effects.iter().filter(|e| !e.trial.prettier && e.verdict == Verdict::Helps).collect();
    faster.sort_by(|a, b| a.trial.look.cmp(&b.trial.look).then(b.mean.total_cmp(&a.mean)));
    for e in faster {
        if all_meet(&lows(&picks)) {
            break;
        }
        if groups.contains(&e.trial.group) {
            continue;
        }
        picks.push(e.trial.id.clone());
        groups.push(e.trial.group);
    }
    if goal == Goal::Looks {
        let mut prettier: Vec<&Effect> = effects.iter().filter(|e| e.trial.prettier && matches!(e.verdict, Verdict::Free | Verdict::Costs)).collect();
        prettier.sort_by(|a, b| b.trial.look.cmp(&a.trial.look).then(b.mean.total_cmp(&a.mean)));
        for e in prettier {
            if groups.contains(&e.trial.group) {
                continue;
            }
            let mut with = picks.clone();
            with.push(e.trial.id.clone());
            if e.verdict == Verdict::Free || all_meet(&lows(&with)) {
                picks = with;
                groups.push(e.trial.group);
            }
        }
    }
    picks
}

/// The Frame rate cap for a goal: 60 for a steady 60 and the best picture; for a high refresh rate the highest step under
/// the screen's rate that every place's average holds (60 at the least). ((Triforce, 12-07) by the averages, not the 1 %
/// lows: the lab's RTX 4070 SUPER averaged 125 to 150 fps at every place, with 1 % lows of 73 to 98 from the turn's hitches,
/// and the lows' rule capped a 165 Hz screen at 60)
pub fn cap_for(goal: Goal, display_hz: i32, averages: &[f64]) -> i32 {
    if goal != Goal::HighRefresh {
        return 0;
    }
    let worst = averages.iter().copied().fold(f64::INFINITY, f64::min);
    let top = high_target(display_hz);
    let mut cap = 0;
    for (value, fps) in CAPS {
        if fps <= top && (worst.is_finite() && worst >= fps as f64 * 0.98) {
            cap = value;
        }
    }
    cap
}

/// The advice for a goal from a run with its tests (and any follow-up runs' effects).
pub fn advise(goal: Goal, pc: Pc, now: &HashMap<String, i32>, run: &BenchRun, trials: &[Trial], extra: &[Effect]) -> Advice {
    let target = goal.target(pc.display_hz);
    let mut fx = effects(run, trials);
    fx.extend(extra.iter().cloned());
    let picks = pick(goal, target, run, &fx);
    let proj = project(run, &fx, &picks);
    let gpu_time = run.gpu_time.unwrap_or(false);
    let limits: Vec<PlaceLimit> = run.scenes.iter().map(|p| limit_of(p, gpu_time, &fx)).collect();
    let places: Vec<PlaceView> = run
        .scenes
        .iter()
        .zip(proj.iter())
        .zip(limits.iter())
        .map(|((p, (f, l)), lim)| PlaceView { name: p.place.clone(), fps: p.average_fps, low: p.one_percent_low, fps_with: *f, low_with: *l, limit: *lim })
        .collect();
    let unmet: Vec<bool> = places.iter().map(|p| !meets(p.low_with, target)).collect();
    let tested: Vec<String> = extra.iter().map(|e| e.trial.id.clone()).collect();
    let follow = followups(goal, now, run, &limits, &unmet).into_iter().filter(|t| !tested.contains(&t.id)).collect();
    let averages: Vec<f64> = places.iter().map(|p| p.fps_with).collect();
    let cap = cap_for(goal, pc.display_hz, &averages);
    let mut verdict = verdict(goal, target, &places, &fx, &picks, run);
    if goal == Goal::HighRefresh && !places.is_empty() {
        let fps = CAPS.iter().find(|(v, _)| *v == cap).map(|(_, f)| *f).unwrap_or(60);
        let slowest = averages.iter().copied().fold(f64::INFINITY, f64::min);
        verdict += &format!(" The slowest place averages {:.0} fps{}, so the frame rate cap goes to {fps}.", slowest, if picks.is_empty() { "" } else { " with them" });
    }
    let cap = Some(cap);
    Advice { goal, target, effects: fx, picks, places, followups: follow, cap, verdict }
}

fn html(s: &str) -> String {
    crate::html::encode(s)
}

fn names(list: &[&str]) -> String {
    match list.len() {
        0 => String::new(),
        1 => html(list[0]),
        n => format!("{} and {}", list[..n - 1].iter().map(|s| html(s)).collect::<Vec<_>>().join(", "), html(list[n - 1])),
    }
}

fn verdict(goal: Goal, target: f64, places: &[PlaceView], fx: &[Effect], picks: &[String], run: &BenchRun) -> String {
    let t = target.round() as i64;
    if places.is_empty() {
        return "The benchmark measured nothing.".into();
    }
    if run.trials_asked > 0 && fx.iter().all(|e| e.verdict == Verdict::NotMeasured) {
        return "The tests did not run: the places were measured, but no setting was. Run it again.".into();
    }
    let now_ok: Vec<&str> = places.iter().filter(|p| meets(p.low, target)).map(|p| p.name.as_str()).collect();
    let with_ok = places.iter().filter(|p| meets(p.low_with, target)).count();
    let under: Vec<&PlaceView> = places.iter().filter(|p| !meets(p.low_with, target)).collect();
    let mut s = if now_ok.len() == places.len() {
        match goal {
            Goal::Looks if !picks.is_empty() => format!("Your PC holds <b>{t} everywhere</b> with room to spare, so the picks below make it look better and still hold {t}."),
            Goal::Looks => format!("Your PC holds <b>{t} everywhere</b>, but nothing that looks better kept it there."),
            _ => format!("Your PC already holds <b>{t} everywhere</b> at your settings: nothing needs lowering."),
        }
    } else if picks.is_empty() {
        format!("At your settings {} of {} places hold {t}, and no setting tested made them faster.", now_ok.len(), places.len())
    } else if under.is_empty() {
        format!("With the picks below every place should hold <b>{t}</b> (now {} of {}). <b>Apply and check</b> runs the tour again to prove it.", now_ok.len(), places.len())
    } else {
        format!("With the picks below {with_ok} of {} places should hold {t} (now {}).", places.len(), now_ok.len())
    };
    let cpu: Vec<&str> = under.iter().filter(|p| p.limit.limit == Limit::Cpu).map(|p| p.name.as_str()).collect();
    if !cpu.is_empty() {
        s += &format!(
            " {} {} held back by the processor: no picture setting changes that.",
            names(&cpu),
            if cpu.len() == 1 { "is" } else { "are" }
        );
    }
    let shaders: Vec<&str> = places.iter().filter(|p| p.limit.shaders).map(|p| p.name.as_str()).collect();
    if !shaders.is_empty() {
        s += &format!(" {} stuttered while shaders were built; that goes away as you play there.", names(&shaders));
    }
    // ((Triforce, 12-07) a test that measured slower is said as slower, with how much: the lab's RTX 4070 SUPER ran DLSS
    // Quality 14 % slower than the game's own at 100 %, which "no real gain" would have hidden)
    let slower: Vec<String> = fx
        .iter()
        .filter(|e| !e.trial.prettier && e.verdict == Verdict::Slower)
        .map(|e| format!("{} ({})", html(&e.trial.name), e.percent()))
        .collect();
    if !slower.is_empty() {
        s += &format!(" Slower on your PC: {}.", join(&slower));
    }
    let wasted: Vec<&str> = fx.iter().filter(|e| !e.trial.prettier && e.verdict == Verdict::NoGain).map(|e| e.trial.name.as_str()).collect();
    if !wasted.is_empty() && goal.faster() {
        s += &format!(" Not worth it here: {} (no real gain measured).", names(&wasted));
    }
    s
}

/// Already encoded parts as "a, b and c".
fn join(list: &[String]) -> String {
    match list.len() {
        0 => String::new(),
        1 => list[0].clone(),
        n => format!("{} and {}", list[..n - 1].join(", "), list[n - 1]),
    }
}

/// The rows to write for these picks: each picked test's settings, the goal's cap, and Auto (this PC) off when a row it
/// tunes changes (as the menu does: it would undo them in play). Against the player's values (`now`), only what changes.
pub fn changes_of(now: &HashMap<String, i32>, effects: &[Effect], picks: &[String], cap: Option<i32>) -> Vec<SettingChange> {
    let mut sets: Vec<(String, i32, String)> = Vec::new();
    for e in effects.iter().filter(|e| picks.contains(&e.trial.id)) {
        for (k, v) in &e.trial.sets {
            sets.retain(|(sk, _, _)| sk != k);
            sets.push((k.clone(), *v, label_of(k)));
        }
    }
    if let Some(c) = cap {
        sets.push((K_CAP.into(), c, "Frame rate cap".into()));
    }
    // (a row the file has no line for is at its default: 0 for every row the tests set, the cap's 60 too)
    let mut out: Vec<SettingChange> = sets
        .into_iter()
        .map(|(k, v, l)| SettingChange { from: now.get(&k).copied().unwrap_or(0), key: k, label: l, to: v })
        .filter(|c| c.changes())
        .collect();
    if now.get(K_AUTO_PC).copied().unwrap_or(0) == 1 && out.iter().any(|c| AUTO_ROWS.contains(&c.key.as_str())) {
        out.push(SettingChange { key: K_AUTO_PC.into(), label: "Auto (this PC)".into(), from: 1, to: 0 });
    }
    out
}

/// The menu's row name of a key the tests set.
pub fn label_of(key: &str) -> String {
    match key {
        K_UPSCALER => "Upscaler",
        K_RESOLUTION => "Render resolution",
        K_AA => "Anti-aliasing",
        K_GRASS => "Grass distance",
        K_SHADOWS => "Shadow resolution",
        K_EVIL => "Evil HD",
        K_RESHADE => "ReShade preset",
        K_FOLIAGE => "Foliage",
        K_TEX => "Texture detail",
        K_FRAME_GEN => "Frame generation",
        K_CAP => "Frame rate cap",
        K_AUTO_PC => "Auto (this PC)",
        k => k,
    }
    .to_string()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn w(fps: f64) -> Window {
        Window { fps, low1: fps * 0.8, frame_ms: 1000.0 / fps, gpu_ms: -1.0, prep_ms: -1.0, pipe_ms: 0.0, shader_ms: 0.0, frames: fps * 4.0 }
    }

    /// A place: its panned figures, a still baseline and each test's still fps.
    fn place(name: &str, avg: f64, low: f64, still: f64, tests: &[(&str, f64)]) -> PlaceResult {
        PlaceResult {
            place: name.into(),
            average_fps: avg,
            one_percent_low: low,
            still: Some(w(still)),
            trials: tests.iter().map(|(n, f)| TrialWindow { name: n.to_string(), w: w(*f), applied: true, taken: None, base: None }).collect(),
            ..Default::default()
        }
    }

    fn now(pairs: &[(&str, i32)]) -> HashMap<String, i32> {
        pairs.iter().map(|(k, v)| (k.to_string(), *v)).collect()
    }

    #[test]
    fn the_plan_follows_the_players_settings() {
        let pc = Pc { dlss: true, display_hz: 144 };
        let t = plan(Goal::Smooth60, &now(&[]), pc);
        assert_eq!(t.iter().map(|t| t.name.as_str()).collect::<Vec<_>>(), ["NVIDIA DLSS Quality"], "the defaults: only the upscaler");
        let heavy = now(&[(K_RESOLUTION, 1), (K_AA, 3), (K_GRASS, 3), (K_SHADOWS, 2), (K_RESHADE, 4)]);
        let names: Vec<String> = plan(Goal::Smooth60, &heavy, Pc { dlss: false, ..pc }).into_iter().map(|t| t.name).collect();
        assert_eq!(names, ["AMD FSR 3.1 Quality", "Render resolution 75%", "Anti-aliasing Game SMAA", "Grass distance Game's", "Shadow resolution Game's", "ReShade preset off"]);
        let on_dlss = plan(Goal::Smooth60, &now(&[(K_UPSCALER, DLSS), (K_RESOLUTION, RES_Q)]), pc);
        assert_eq!(on_dlss[0].sets, vec![(K_RESOLUTION.to_string(), RES_B), (K_UPSCALER.to_string(), DLSS)], "DLSS Quality: Balanced next, the resolution first");
        let looks: Vec<String> = plan(Goal::Looks, &now(&[]), pc).into_iter().map(|t| t.name).collect();
        assert_eq!(looks, ["NVIDIA DLAA", "Render resolution Native", "Evil HD", "Shadow resolution Highest", "Grass distance 3x", "NVIDIA DLSS Quality"]);
        assert_eq!(env_of(&plan(Goal::Smooth60, &now(&[(K_GRASS, 2)]), pc)), "NVIDIA DLSS Quality|resolution=3,dlss=1;Grass distance Game's|grass_distance=0");
        for g in [Goal::Smooth60, Goal::HighRefresh, Goal::Looks] {
            for t in plan(g, &heavy, pc) {
                assert!(!t.name.contains(['|', ';', ',']), "{} names a test the game can read", t.name);
            }
        }
    }

    #[test]
    fn only_measured_gains_are_picked_least_visible_first() {
        let names = ["NVIDIA DLSS Quality", "Grass distance Game's", "Shadow resolution Game's"];
        let trials: Vec<Trial> = plan(Goal::Smooth60, &now(&[(K_GRASS, 3), (K_SHADOWS, 2)]), Pc { dlss: true, display_hz: 60 });
        assert_eq!(trials.iter().map(|t| t.name.as_str()).collect::<Vec<_>>(), names);
        // the Field is the card's: DLSS +30 %, grass +8 %; the Market the processor's: nothing helps there
        let run = BenchRun {
            scenes: vec![
                place("Hyrule Field", 55.0, 45.0, 60.0, &[(names[0], 78.0), (names[1], 64.8), (names[2], 61.0)]),
                place("Castle Town Market", 70.0, 62.0, 80.0, &[(names[0], 80.5), (names[1], 80.0), (names[2], 79.0)]),
            ],
            gpu_time: Some(false),
            trials_asked: 3,
            ..Default::default()
        };
        let fx = effects(&run, &trials);
        assert_eq!(fx.iter().map(|e| e.verdict).collect::<Vec<_>>(), [Verdict::Helps, Verdict::Helps, Verdict::NoGain]);
        // the least visible first (all three hardly seen: the bigger gain first): DLSS lifts the Field's low to 58.5, short of
        // 60, so the grass too (63); the shadows measured nothing and are left out
        let picks = pick(Goal::Smooth60, 60.0, &run, &fx);
        assert_eq!(picks, vec![trials[0].id.clone(), trials[1].id.clone()], "{picks:?}");
        let a = advise(Goal::Smooth60, Pc { dlss: true, display_hz: 60 }, &now(&[(K_GRASS, 3), (K_SHADOWS, 2)]), &run, &trials, &[]);
        assert!(a.places.iter().all(|p| meets(p.low_with, 60.0)), "{:?}", a.places);
        assert!(a.verdict.contains("Not worth it here: Shadow resolution Game&#39;s") || a.verdict.contains("Not worth it here: Shadow resolution Game's"), "{}", a.verdict);
        assert_eq!(a.places[1].limit.limit, Limit::Cpu, "no test helped at the Market: the processor");
        assert_eq!(a.places[0].limit.limit, Limit::Gpu, "DLSS 30 % faster at the Field: the card");
        let ch = changes_of(&now(&[(K_GRASS, 3), (K_AUTO_PC, 1)]), &a.effects, &a.picks, a.cap);
        let keys: Vec<(&str, i32, i32)> = ch.iter().map(|c| (c.key.as_str(), c.from, c.to)).collect();
        assert_eq!(keys, [(K_RESOLUTION, 0, 3), (K_UPSCALER, 0, 1), (K_GRASS, 3, 0), (K_AUTO_PC, 1, 0)], "the cap at 60 already: not listed");
    }

    #[test]
    fn a_pc_at_the_goal_gets_nothing_lowered() {
        let trials = plan(Goal::Smooth60, &now(&[(K_GRASS, 3)]), Pc::default());
        let run = BenchRun { scenes: vec![place("Lake Hylia", 140.0, 110.0, 150.0, &[(&trials[0].name, 190.0), (&trials[1].name, 160.0)])], ..Default::default() };
        let a = advise(Goal::Smooth60, Pc::default(), &now(&[(K_GRASS, 3)]), &run, &trials, &[]);
        assert!(a.picks.is_empty(), "already at 60: {:?}", a.picks);
        assert!(a.verdict.contains("already holds <b>60 everywhere</b>"), "{}", a.verdict);
        // the same PC aiming at 144: the faster tests taken, and the cap the lows hold
        let hi = advise(Goal::HighRefresh, Pc { dlss: false, display_hz: 144 }, &now(&[(K_GRASS, 3)]), &run, &trials, &[]);
        assert_eq!(hi.picks.len(), 2, "{:?}", hi.picks);
        assert_eq!(hi.cap, Some(3), "the average 140 x 1.27 x 1.07 = 189: 144 holds (the screen's)");
        assert!(hi.verdict.contains("averages 189 fps with them, so the frame rate cap goes to 144"), "{}", hi.verdict);
    }

    #[test]
    fn the_best_picture_takes_what_still_holds_60() {
        let pc = Pc { dlss: true, display_hz: 60 };
        let trials = plan(Goal::Looks, &now(&[]), pc);
        let by = |n: &str| trials.iter().find(|t| t.name == n).unwrap().name.clone();
        let run = BenchRun {
            scenes: vec![place(
                "Kokiri Forest",
                90.0,
                75.0,
                95.0,
                &[(&by("NVIDIA DLAA"), 60.0), (&by("Render resolution Native"), 70.0), (&by("Evil HD"), 85.0), (&by("Shadow resolution Highest"), 94.0), (&by("Grass distance 3x"), 90.0)],
            )],
            ..Default::default()
        };
        let a = advise(Goal::Looks, pc, &now(&[]), &run, &trials, &[]);
        let picked: Vec<&str> = a.effects.iter().filter(|e| a.picks.contains(&e.trial.id)).map(|e| e.trial.name.as_str()).collect();
        // DLAA: 75 x 0.63 = 47, under 60; Native: 75 x 0.74 = 55, under; Evil HD 75 x .89 = 67 holds; shadows cost nothing; grass
        // with them: 67 x .99 x .95 = 63, holds
        assert_eq!(picked, ["Evil HD", "Shadow resolution Highest", "Grass distance 3x"]);
    }

    /// ((Triforce, 12-07) the lab's first run: "DLSS Quality" with its Upscaler refused and its resolution taken (taken 1 of
    /// 2) measured the game's own at 67 %: not DLSS, so not taken)
    #[test]
    fn a_test_taken_in_part_is_not_taken() {
        let pc = Pc { dlss: true, display_hz: 60 };
        let trials = plan(Goal::Smooth60, &now(&[(K_RESOLUTION, RES_100)]), pc);
        assert_eq!(env_of(&trials), "NVIDIA DLSS Quality|resolution=3,dlss=1;Render resolution 75%|resolution=2", "the resolution before the Upscaler");
        let mut p = place("Lake Hylia", 70.0, 50.0, 80.0, &[(&trials[0].name, 90.0), (&trials[1].name, 88.0)]);
        p.trials[0].taken = Some(1);
        p.trials[1].taken = Some(1);
        let fx = effects(&BenchRun { scenes: vec![p], ..Default::default() }, &trials);
        assert_eq!((fx[0].verdict, fx[1].verdict), (Verdict::NotTaken, Verdict::Helps));
        let looks = plan(Goal::Looks, &now(&[(K_UPSCALER, DLSS), (K_RESOLUTION, RES_Q)]), pc);
        assert_eq!(looks[0].sets, vec![(K_UPSCALER.into(), GAME), (K_RESOLUTION.into(), RES_100), (K_UPSCALER.into(), DLAA)], "DLAA as the arrows reach it");
        let a = changes_of(&now(&[(K_UPSCALER, DLSS), (K_RESOLUTION, RES_Q)]), &[Effect { trial: looks[0].clone(), places: vec![], mean: 1.0, applied: true, verdict: Verdict::Free }], &[looks[0].id.clone()], None);
        assert_eq!(a.iter().map(|c| (c.key.as_str(), c.to)).collect::<Vec<_>>(), [(K_RESOLUTION, RES_100), (K_UPSCALER, DLAA)], "written: its last value of each");
    }

    /// ((Triforce, 12-07) a test against its own baseline (the still view just before it), not the scene's first still view:
    /// the lab's "75 %" after DLSS was put back read 171 fps against a first still view of 179, its own baseline 166)
    #[test]
    fn a_test_is_measured_against_its_own_baseline() {
        let trials = plan(Goal::Smooth60, &now(&[(K_RESOLUTION, RES_100)]), Pc::default());
        let mut p = place("Kokiri Forest", 150.0, 100.0, 179.0, &[(&trials[0].name, 150.0), (&trials[1].name, 171.0)]);
        let fx = effects(&BenchRun { scenes: vec![p.clone()], ..Default::default() }, &trials);
        assert_eq!(fx[1].verdict, Verdict::Slower, "-4.5 % against the first still view");
        let a = advise(Goal::Smooth60, Pc::default(), &now(&[(K_RESOLUTION, RES_100)]), &BenchRun { scenes: vec![p.clone()], ..Default::default() }, &trials, &[]);
        assert!(a.verdict.contains("Slower on your PC: AMD FSR 3.1 Quality (-16%) and Render resolution 75% (-4%)."), "said as slower: {}", a.verdict);
        assert_eq!(trials[1].id, "render-resolution-75");
        p.trials[1].base = Some(w(160.0));
        let fx = effects(&BenchRun { scenes: vec![p], ..Default::default() }, &trials);
        assert_eq!((fx[1].verdict, fx[1].percent()), (Verdict::Helps, "+7%".to_string()), "against its own baseline");
        assert_eq!(estimate_seconds(2, 4, false), 30 + 4 * (7 + 10 + (1 + 3 + 2 * 6 + 3)), "the still view, two tests, one baseline");
    }

    #[test]
    fn shader_waits_are_kept_out_and_limits_read() {
        let mut stall = w(50.0);
        stall.pipe_ms = 4.0;
        assert!((clean_fps(&stall) - 1000.0 / 16.0).abs() < 1e-9, "20 ms with 4 of them waiting for shaders: 16 ms");
        assert_eq!(clean_fps(&w(50.0)), 50.0);
        let mut p = place("Market", 60.0, 50.0, 60.0, &[]);
        p.split = Some(Window { gpu_ms: 15.5, prep_ms: 6.0, pipe_ms: 0.2, shader_ms: 1.0, ..w(60.0) });
        let l = limit_of(&p, true, &[]);
        assert_eq!((l.limit, l.shaders), (Limit::Gpu, true));
        p.split = Some(Window { gpu_ms: 7.0, prep_ms: 14.0, ..w(60.0) });
        assert_eq!(limit_of(&p, true, &[]).limit, Limit::Cpu);
        assert_eq!(limit_of(&p, false, &[]).limit, Limit::Unknown, "no GPU times and no tests: not known");
        // (the lab's Hyrule Field, 12-07: panned 6.42 of 8.19 ms with the turn's hitches in it, still 6.11 of 6.87: the card's)
        p.split = Some(Window { frame_ms: 8.19, gpu_ms: 6.42, prep_ms: 5.11, ..w(122.0) });
        p.still = Some(Window { frame_ms: 6.87, gpu_ms: 6.11, prep_ms: 3.57, ..w(145.0) });
        let l = limit_of(&p, true, &[]);
        assert_eq!(l.limit, Limit::Gpu, "the still view's share: {}", l.gpu_share);
    }

    #[test]
    fn caps_and_restart_followups() {
        assert_eq!(cap_for(Goal::HighRefresh, 144, &[150.0, 130.0]), 2, "the averages hold 120, not 144");
        assert_eq!(cap_for(Goal::HighRefresh, 165, &[300.0]), 4);
        assert_eq!(cap_for(Goal::Smooth60, 144, &[30.0]), 0);
        assert_eq!(high_target(60), 120);
        let gpu = PlaceLimit { limit: Limit::Gpu, shaders: false, gpu_share: 0.95, prep_share: 0.3 };
        let run = BenchRun { scenes: vec![PlaceResult { place: "A".into(), average_fps: 50.0, one_percent_low: 40.0, low01: 20.0, ..Default::default() }], ..Default::default() };
        let f: Vec<String> = followups(Goal::HighRefresh, &now(&[]), &run, &[gpu], &[true]).into_iter().map(|t| t.name).collect();
        assert_eq!(f, ["Foliage Reduced", "Texture detail Reduced", "Frame generation"]);
        assert!(followups(Goal::Smooth60, &now(&[]), &run, &[gpu], &[false]).is_empty(), "the goal met: nothing to follow");
        let with = BenchRun { scenes: vec![PlaceResult { place: "A".into(), average_fps: 60.0, one_percent_low: 48.0, ..Default::default() }], ..Default::default() };
        let mut t = trial("Foliage Reduced", "foliage", &[(K_FOLIAGE, 1)], false, 2, "");
        t.restart = true;
        let e = followup_effect(&run, &with, &t);
        assert_eq!((e.verdict, e.percent()), (Verdict::Helps, "+20%".to_string()));
    }
}
