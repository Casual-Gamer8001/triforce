//! Ports `launcher/Logic/Build/BuildTimes.cs`: how long a build takes on this PC (DESIGN 3 rule 4: "a wait never shows without
//! a time": this PC's own last build, or, with none, a stated range). make_game.py keeps <work>\build_times.json (format 1: the
//! last 20 builds' totals and compile times, each module's seconds; nx2/make_game.py:203-256): read here, never written
//! (make_game rewrites it whole and drops what it does not know). The time of each stage is not in it: the launcher keeps its
//! own record beside it, launcher_stages.json, from the @@stage lines' times of its builds that ended well (make_game's own
//! "the build's steps:" line when it said one).

use std::path::Path;
use std::time::Duration;

use chrono::NaiveDateTime;
use serde_json::{json, Value};

use crate::build::build_protocol::{build_stages, OrderedSeconds};
use crate::gpu::GpuVendor;
use crate::paths;

/// A build in build_times.json.
#[derive(Debug, Clone, PartialEq)]
pub struct PastBuild {
    /// When (None when it cannot be read).
    pub when: Option<NaiveDateTime>,
    /// build or update.
    pub kind: String,
    /// Its modules.
    pub modules: i32,
    /// The ones compiled.
    pub compiled: i32,
    /// The compile's seconds.
    pub compile_seconds: f64,
    /// The build's seconds.
    pub total_seconds: f64,
}

/// A build's stage times in launcher_stages.json.
#[derive(Debug, Clone, PartialEq)]
pub struct PastStages {
    /// When (None when it cannot be read).
    pub when: Option<NaiveDateTime>,
    /// build or update.
    pub kind: String,
    /// Each stage's seconds.
    pub seconds: OrderedSeconds,
}

/// A stage's time: a range, or one measured time.
#[derive(Debug, Clone, PartialEq)]
pub struct StageEstimate {
    /// The stage.
    pub stage: String,
    /// The least.
    pub low: Duration,
    /// The most.
    pub high: Duration,
    /// Measured on this PC.
    pub measured: bool,
}

impl StageEstimate {
    /// The middle.
    pub fn mid(&self) -> Duration {
        (self.low + self.high) / 2
    }
}

/// Each stage's time for a build.
#[derive(Debug, Clone, PartialEq)]
pub struct BuildEstimate {
    /// The stages, in order.
    pub stages: Vec<StageEstimate>,
    /// Measured on this PC.
    pub measured: bool,
}

impl BuildEstimate {
    /// The least.
    pub fn low(&self) -> Duration {
        self.stages.iter().map(|s| s.low).sum()
    }
    /// The most.
    pub fn high(&self) -> Duration {
        self.stages.iter().map(|s| s.high).sum()
    }
    /// A stage's.
    pub fn of(&self, stage: &str) -> Option<&StageEstimate> {
        self.stages.iter().find(|s| s.stage == stage)
    }
    /// "About 45 minutes" (measured) or "40 to 70 minutes" (a range).
    pub fn text(&self) -> String {
        build_clock::about(self.low(), self.high())
    }
}

/// build_times.json.
pub const TIMES_FILE: &str = "build_times.json";
/// launcher_stages.json.
pub const STAGES_FILE: &str = "launcher_stages.json";
const KEEP: usize = 20;

/// Both records of a work folder.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct BuildHistory {
    /// make_game's builds.
    pub builds: Vec<PastBuild>,
    /// The launcher's stage records.
    pub stages: Vec<PastStages>,
}

/// DateTime.TryParse of the dates these files hold.
fn parse_when(s: &str) -> Option<NaiveDateTime> {
    let s = s.trim();
    for f in ["%Y-%m-%d %H:%M:%S", "%Y-%m-%dT%H:%M:%S", "%Y-%m-%dT%H:%M:%S%.f", "%Y-%m-%d %H:%M:%S%.f"] {
        if let Ok(d) = NaiveDateTime::parse_from_str(s, f) {
            return Some(d);
        }
    }
    chrono::DateTime::parse_from_rfc3339(s).ok().map(|d| d.naive_local())
}

fn int(v: Option<&Value>) -> i32 {
    match v {
        Some(Value::Number(n)) => n.as_i64().map(|i| i as i32).or_else(|| n.as_f64().map(|f| f as i32)).unwrap_or(0),
        _ => 0,
    }
}

fn dbl(v: Option<&Value>) -> f64 {
    match v {
        Some(Value::Number(n)) => n.as_f64().unwrap_or(0.0),
        _ => 0.0,
    }
}

/// A string member: Ok(None) when missing or null, Err when of another kind (GetValue<string> threw, ending the read).
fn text_of(v: Option<&Value>) -> Result<Option<&str>, ()> {
    match v {
        None | Some(Value::Null) => Ok(None),
        Some(Value::String(s)) => Ok(Some(s)),
        _ => Err(()),
    }
}

fn format1(root: &Value) -> Option<&Vec<Value>> {
    if root.get("format").and_then(Value::as_i64) == Some(1) {
        root.get("builds").and_then(Value::as_array)
    } else {
        None
    }
}

/// A number as System.Text.Json writes a double: a whole one without ".0".
fn json_number(v: f64) -> Value {
    if v.is_finite() && v.fract() == 0.0 && v.abs() < 9.0e15 {
        Value::from(v as i64)
    } else {
        Value::from(v)
    }
}

impl BuildHistory {
    /// Both records of a work folder; empty ones when missing, half written, or of another format.
    pub fn load(work: &Path) -> BuildHistory {
        let mut builds = Vec::new();
        if let Some(root) = paths::read_text(&work.join(TIMES_FILE)).ok().and_then(|t| serde_json::from_str::<Value>(&t).ok()) {
            if let Some(list) = format1(&root) {
                for b in list.iter().filter_map(Value::as_object) {
                    let Some(total) = b.get("total_seconds").and_then(Value::as_f64) else { continue };
                    let Ok(when) = text_of(b.get("when")) else { break };
                    let Ok(kind) = text_of(b.get("kind")) else { break };
                    builds.push(PastBuild {
                        when: when.and_then(parse_when),
                        kind: kind.unwrap_or("build").to_string(),
                        modules: int(b.get("modules")),
                        compiled: int(b.get("compiled")),
                        compile_seconds: dbl(b.get("compile_seconds")),
                        total_seconds: total,
                    });
                }
            }
        }
        let mut stages = Vec::new();
        if let Some(root) = paths::read_text(&work.join(STAGES_FILE)).ok().and_then(|t| serde_json::from_str::<Value>(&t).ok()) {
            if let Some(list) = format1(&root) {
                for b in list.iter().filter_map(Value::as_object) {
                    let Some(secs) = b.get("seconds").and_then(Value::as_object) else { continue };
                    let Ok(when) = text_of(b.get("when")) else { break };
                    let Ok(kind) = text_of(b.get("kind")) else { break };
                    let mut s = OrderedSeconds::default();
                    for (k, v) in secs {
                        if !v.is_object() && !v.is_array() && !v.is_null() {
                            s.set(k, dbl(Some(v)));
                        }
                    }
                    stages.push(PastStages { when: when.and_then(parse_when), kind: kind.unwrap_or("build").to_string(), seconds: s });
                }
            }
        }
        BuildHistory { builds, stages }
    }

    /// One build's stage times, kept (the last 20), written whole through a .new file.
    pub fn record_stages(work: &Path, kind: &str, seconds: &OrderedSeconds) {
        let file = work.join(STAGES_FILE);
        let mut list: Vec<Value> = paths::read_text(&file)
            .ok()
            .and_then(|t| serde_json::from_str::<Value>(&t).ok())
            .and_then(|old| format1(&old).cloned())
            .unwrap_or_default();
        let mut secs = serde_json::Map::new();
        for (k, v) in seconds.iter() {
            secs.insert(k.to_string(), json_number((v * 10.0).round_ties_even() / 10.0));
        }
        list.push(json!({ "when": chrono::Local::now().format("%Y-%m-%d %H:%M:%S").to_string(), "kind": kind, "seconds": Value::Object(secs) }));
        while list.len() > KEEP {
            list.remove(0);
        }
        let _ = (|| -> std::io::Result<()> {
            std::fs::create_dir_all(work)?;
            let text = serde_json::to_string_pretty(&json!({ "format": 1, "builds": list })).unwrap_or_default() + "\n";
            let new = work.join(format!("{STAGES_FILE}.new"));
            std::fs::write(&new, text)?;
            paths::move_over(&new, &file)
        })();
    }
}

/// BuildEstimator: how long a build should take here.
pub mod build_estimator {
    use super::*;

    fn mins(m: u64) -> Duration {
        Duration::from_secs(m * 60)
    }

    /// A full build's range (read to finish, without the shaders) by the CPU's threads, for a PC with no build behind it. A
    /// STATED RANGE, not a measurement (DESIGN 3 rule 4): from the "about 45 minutes" the old Setup told everyone, widened by
    /// the CPU. Tune once players' build_times.json are seen.
    pub fn full_build_range(threads: usize) -> (Duration, Duration) {
        match threads {
            t if t >= 16 => (mins(25), mins(45)),
            t if t >= 12 => (mins(35), mins(60)),
            t if t >= 8 => (mins(45), mins(75)),
            t if t >= 6 => (mins(60), mins(100)),
            _ => (mins(80), mins(150)),
        }
    }

    /// The shader step by the graphics card, stated (research/02 3.2: "an hour or more on AMD GPUs"; DESIGN 6: "1 to 2 hours on
    /// an RX 6800 XT", "About 13 min on an RTX 4070").
    pub fn shader_range(gpu: Option<GpuVendor>) -> (Duration, Duration) {
        match gpu {
            Some(GpuVendor::Nvidia) => (mins(5), mins(20)),
            Some(GpuVendor::Amd) => (mins(30), mins(120)),
            // ((Triforce, 11-22) Intel's Arc cards: an A750's preparation took 4.3 h on v0.6.0 (#bug-tracker "Intel Arc A750
            // current state", 12 threads), an A770's 11 h; with the compute warm cut to the listed programs
            // (RX_VK_WARM_COMPUTES) a re-preparation is over an hour shorter. The 10 to 40 minutes before had the time left show
            // minutes for hours)
            Some(GpuVendor::Intel) => (mins(60), mins(240)),
            _ => (mins(10), mins(40)),
        }
    }

    fn exact(id: &str, seconds: f64) -> StageEstimate {
        let d = Duration::from_secs_f64(seconds.round_ties_even().max(0.0));
        StageEstimate { stage: id.to_string(), low: d, high: d, measured: true }
    }

    /// Each stage's time for a build (update: --update of a folder, mods rebuilds too). This PC's last build of that kind (its
    /// stage record; else build_times.json's total and compile, the rest split by the stages' weights), else the stated
    /// ranges. shaders: whether the shader step runs (Windows prepares them in every build; Linux unless unticked).
    pub fn estimate(history: &BuildHistory, update: bool, threads: usize, gpu: Option<GpuVendor>, shaders: bool) -> BuildEstimate {
        let kind = if update { "update" } else { "build" };
        let mut list = Vec::new();
        let stages = history.stages.iter().rev().find(|s| s.kind == kind).or(if update { None } else { history.stages.last() });
        let past = history.builds.iter().rev().find(|b| b.kind == kind).or(if update { None } else { history.builds.last() });
        let (mut low, high) = full_build_range(threads);
        if update {
            low = mins(5); // (an update compiles what changed; a new translation stamp makes it a whole compile)
        }
        let measured = stages.is_some() || past.is_some();
        let compile_weight = build_stages::find("compile").map(|s| s.weight).unwrap_or(0.7);
        for st in build_stages::ALL {
            if st.id == "shaders" {
                if !shaders {
                    continue;
                }
                if let Some(ss) = stages.and_then(|s| s.seconds.get("shaders")).filter(|&ss| ss > 0.0) {
                    list.push(exact(st.id, ss));
                    continue;
                }
                // ((Triforce, 11-22) an update with no update of its own on record: the shader step this PC measured in its last
                // build of any kind, before the stated range (an update after a full build prepares the same shaders)
                if let Some(any) = history.stages.iter().rev().find_map(|r| r.seconds.get("shaders").filter(|&a| a > 0.0)) {
                    list.push(exact(st.id, any));
                    continue;
                }
                let (sl, sh) = shader_range(gpu);
                list.push(StageEstimate { stage: st.id.to_string(), low: sl, high: sh, measured: false });
                continue;
            }
            if let Some(s) = stages.and_then(|s| s.seconds.get(st.id)) {
                list.push(exact(st.id, s));
                continue;
            }
            if let Some(p) = past {
                let rest = (p.total_seconds - p.compile_seconds).max(0.0);
                let secs = if st.id == "compile" { p.compile_seconds } else { rest * st.weight / (1.0 - compile_weight) };
                list.push(exact(st.id, secs));
                continue;
            }
            list.push(StageEstimate {
                stage: st.id.to_string(),
                low: Duration::from_secs_f64((low.as_secs_f64() * st.weight).round_ties_even()),
                high: Duration::from_secs_f64((high.as_secs_f64() * st.weight).round_ties_even()),
                measured: false,
            });
        }
        BuildEstimate { stages: list, measured }
    }
}

/// BuildClock: times in words, and the time left while a build runs.
pub mod build_clock {
    use std::time::Duration;

    use chrono::{DateTime, Utc};

    use super::BuildEstimate;
    use crate::build::build_protocol::{build_stages, secs_between, BuildTracker};

    /// The old Shell.cs Span: "1 h 5 min", "12 min", "40 s".
    pub fn span(t: Duration) -> String {
        let s = t.as_secs();
        if s >= 3600 {
            format!("{} h {} min", s / 3600, (s / 60) % 60)
        } else if s >= 60 {
            format!("{} min", (s / 60) % 60)
        } else {
            format!("{} s", s % 60)
        }
    }

    fn m(t: Duration) -> String {
        let minutes = t.as_secs_f64() / 60.0;
        if minutes < 90.0 {
            (minutes.round_ties_even() as i64).max(1).to_string()
        } else {
            let h = (t.as_secs_f64() / 3600.0 * 10.0).round_ties_even() / 10.0;
            format!("{h}")
        }
    }

    fn unit(t: Duration) -> &'static str {
        if t.as_secs_f64() / 60.0 < 90.0 {
            "minutes"
        } else {
            "hours"
        }
    }

    /// "About 45 minutes" for one time, "40 to 70 minutes" (or "1 to 2 hours") for a range.
    pub fn about(low: Duration, high: Duration) -> String {
        if (high.as_secs_f64() - low.as_secs_f64()).abs() / 60.0 < 2.0 {
            return format!("About {} {}", m(high), unit(high));
        }
        if unit(low) == unit(high) {
            format!("{} to {} {}", m(low), m(high), unit(high))
        } else {
            format!("{} {} to {} {}", m(low), unit(low), m(high), unit(high))
        }
    }

    const FALL_SECONDS: f64 = 15.0;
    const RISE_SECONDS: f64 = 30.0;
    const MAX_RISE: f64 = 0.5;

    /// The time left as shown: estimated, smoothed. Each call counts the shown time down by the time since the last one and
    /// moves it toward the new estimate: down within seconds (FallSeconds), up slowly (RiseSeconds) and never faster than half
    /// a second a second, so one odd moment never makes it jump. The first call of a build shows the estimate itself. Never
    /// below zero; "Almost done" is the App's words under a minute.
    pub fn remaining(estimate: &BuildEstimate, tracker: &mut BuildTracker) -> Duration {
        let raw = estimated(estimate, tracker).as_secs_f64();
        let now = tracker.now();
        let mut shown = raw;
        if let Some((was_secs, was_at)) = tracker.shown {
            let dt = secs_between(was_at, now).max(0.0);
            let counted = (was_secs - dt).max(0.0);
            shown = if raw < counted {
                counted + (raw - counted) * (1.0 - (-dt / FALL_SECONDS).exp())
            } else {
                (counted + (raw - counted) * (1.0 - (-dt / RISE_SECONDS).exp())).min(was_secs + MAX_RISE * dt)
            };
        }
        tracker.shown = Some((shown, now));
        Duration::from_secs_f64(shown.max(0.0))
    }

    /// The time left now, unsmoothed: the stages after this one by the estimate, and this one by @@eta (compile), else by
    /// stage_left. Never below zero.
    pub fn estimated(estimate: &BuildEstimate, tracker: &BuildTracker) -> Duration {
        let at = tracker.stage.as_deref().map(build_stages::index_of).unwrap_or(-1);
        let mut left = Duration::ZERO;
        for st in &estimate.stages {
            if build_stages::index_of(&st.stage) > at {
                left += st.mid();
            }
        }
        if at >= 0 {
            if let Some(cur) = tracker.stage.as_deref().and_then(|s| estimate.of(s)) {
                let here = match (tracker.stage.as_deref(), tracker.eta_seconds) {
                    (Some("compile"), Some(eta)) => eta as f64,
                    _ => stage_left(cur.mid(), &tracker.recent(), tracker.stage_started, tracker.now()).as_secs_f64(),
                };
                left += Duration::from_secs_f64(here.max(0.0));
            }
        }
        left
    }

    const WINDOW_SECONDS: f64 = 180.0;
    const TRUST_FROM: f64 = 0.3;

    fn prior(e: f64, run: f64) -> f64 {
        (e - run).max(0.1 * e + 0.25 * (run - e).max(0.0))
    }

    /// A stage's time left by its progress. The work per step is uneven (the shader step: on AMD and Intel cards the first part,
    /// the compute pipelines, can be most of its time; one slow shader holds it for minutes), so the rate since the stage began
    /// says hours where there is an hour. Instead:
    ///   the rate of the last WindowSeconds of progress, each wait between two steps counted as at most 4 times the usual one
    ///   (and at least half a minute), so one slow item is one step late, not a new pace;
    ///   blended with the estimate's own pace (what it leaves of the stage, at least a tenth of it, and past it a quarter of the
    ///   time over too), trusting the measured rate more as the stage goes (all of it from TrustFrom of the way);
    ///   reckoned at the last step: between steps it counts down for one usual wait, then holds, and after a long stall (2
    ///   minutes, or 4 waits) rises by a quarter of the time.
    /// No progress yet: the estimate less the time run (the same floor).
    pub fn stage_left(expected: Duration, samples: &[(DateTime<Utc>, f64)], began: DateTime<Utc>, now: DateTime<Utc>) -> Duration {
        let e = expected.as_secs_f64();
        if samples.len() < 2 || samples[samples.len() - 1].1 <= 0.0 {
            return Duration::from_secs_f64(prior(e, secs_between(began, now).max(0.0)).max(0.0));
        }
        let (last, p) = samples[samples.len() - 1];
        if p >= 1.0 {
            return Duration::ZERO;
        }
        let run = secs_between(began, last).max(0.0);
        let rate_here = (1.0 - p) / prior(e, run).max(1.0);
        let recent = recent_rate(samples);
        let w = if recent.is_none() { 0.0 } else { (p / TRUST_FROM).clamp(0.0, 1.0) };
        let rate = w * recent.map(|r| r.0).unwrap_or(0.0) + (1.0 - w) * rate_here;
        let at_step = (1.0 - p) / rate;
        let wait = recent.map(|r| r.1).unwrap_or(0.0);
        let stall = secs_between(last, now).max(0.0);
        let left = at_step - stall.min(wait) + 0.25 * (stall - 120f64.max(4.0 * wait)).max(0.0);
        Duration::from_secs_f64(if left.is_finite() { left.max(0.0) } else { 0.0 })
    }

    /// Progress a second over the last WindowSeconds (each wait capped), and the usual wait between steps (the median of the
    /// last 64); None with no step yet.
    fn recent_rate(s: &[(DateTime<Utc>, f64)]) -> Option<(f64, f64)> {
        if s.len() < 2 {
            return None;
        }
        let mut waits = Vec::new();
        let mut i = s.len() - 1;
        while i >= 1 && waits.len() < 64 {
            waits.push(secs_between(s[i - 1].0, s[i].0));
            i -= 1;
        }
        waits.sort_by(|a, b| a.partial_cmp(b).unwrap_or(std::cmp::Ordering::Equal));
        let usual = waits[waits.len() / 2];
        let cap = 30f64.max(4.0 * usual);
        let (mut span, mut moved) = (0.0, 0.0);
        let mut i = s.len() - 1;
        while i >= 1 && span < WINDOW_SECONDS {
            span += cap.min(secs_between(s[i - 1].0, s[i].0));
            moved += s[i].1 - s[i - 1].1;
            i -= 1;
        }
        if span <= 0.0 || moved <= 0.0 {
            None
        } else {
            Some((moved / span, usual))
        }
    }

    /// "About 31 minutes left"; "Almost done" under a minute (DESIGN 6 Build).
    pub fn left_text(left: Duration) -> String {
        let s = left.as_secs_f64();
        if s < 60.0 {
            "Almost done".to_string()
        } else if s / 60.0 < 90.0 {
            format!("About {} minutes left", (s / 60.0).round_ties_even() as i64)
        } else {
            let whole = left.as_secs();
            format!("About {} h {} min left", whole / 3600, (whole / 60) % 60)
        }
    }
}

#[cfg(test)]
mod tests {
    use super::build_clock::*;
    use super::*;

    #[test]
    fn words() {
        assert_eq!(span(Duration::from_secs(3900)), "1 h 5 min");
        assert_eq!(span(Duration::from_secs(720)), "12 min");
        assert_eq!(span(Duration::from_secs(40)), "40 s");
        assert_eq!(about(Duration::from_secs(45 * 60), Duration::from_secs(45 * 60)), "About 45 minutes");
        assert_eq!(about(Duration::from_secs(40 * 60), Duration::from_secs(70 * 60)), "40 to 70 minutes");
        assert_eq!(about(Duration::from_secs(60 * 60), Duration::from_secs(120 * 60)), "60 minutes to 2 hours");
        assert_eq!(about(Duration::from_secs(90 * 60), Duration::from_secs(150 * 60)), "1.5 to 2.5 hours");
        assert_eq!(left_text(Duration::from_secs(30)), "Almost done");
        assert_eq!(left_text(Duration::from_secs(31 * 60)), "About 31 minutes left");
        assert_eq!(left_text(Duration::from_secs(100 * 60)), "About 1 h 40 min left");
    }

    #[test]
    fn stated_and_measured() {
        let h = BuildHistory::default();
        let e = build_estimator::estimate(&h, false, 8, Some(GpuVendor::Nvidia), true);
        assert!(!e.measured);
        assert_eq!(e.of("compile").unwrap().high, Duration::from_secs((75.0 * 60.0 * 0.7) as u64));
        assert_eq!(e.of("shaders").unwrap().low, Duration::from_secs(300));
        let dir = std::env::temp_dir().join(format!("tf-times-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        let mut s = OrderedSeconds::default();
        s.set("read", 41.04);
        s.set("compile", 600.0);
        BuildHistory::record_stages(&dir, "build", &s);
        let text = std::fs::read_to_string(dir.join(STAGES_FILE)).unwrap();
        assert!(text.contains("\"compile\": 600") && !text.contains("600.0") && text.contains("\"read\": 41,") && text.ends_with("}\n"), "{text}");
        let h = BuildHistory::load(&dir);
        assert_eq!(h.stages.len(), 1);
        let e = build_estimator::estimate(&h, false, 8, None, false);
        assert!(e.measured);
        assert_eq!(e.of("read").unwrap().low, Duration::from_secs(41));
        assert!(e.of("shaders").is_none());
        let _ = std::fs::remove_dir_all(&dir);
    }
}
