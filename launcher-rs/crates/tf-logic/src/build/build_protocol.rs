//! Ports `launcher/Logic/Build/BuildProtocol.cs`: make_game.py's lines (its docstring, nx2/make_game.py:12-25; research/02
//! 3.2, research/12 4.2), as typed events.
//!   @@stage <id> <text>      a step begins            @@progress <0..1>        how far that step is (at most 4 a second)
//!   @@plan <changed> <total> files the compile redoes  @@file <name> <s> <new|cached|again>   one module built
//!   @@eta <seconds>          the compile's time left   @@times <total> <compile> <previous|-1>  at the end
//!   @@check <ok|bad> <text>  (--check)                 @@done <folder>          finished: THE success signal, not the exit code
//!   @@error <text>           stopped
//! and two plain lines: "the shaders were not prepared now (<why>): ..." (NOT_PREPARED: left to the game's first start) and
//! "the build's steps: before the game files 0:41, read 1:32, ..." (each stage's time, make_game.py stage_times).

use std::sync::{Arc, OnceLock};

use chrono::{DateTime, Utc};
use regex::Regex;

/// Seconds by name, in the order they were first given (a C# Dictionary's order).
#[derive(Debug, Clone, Default, PartialEq)]
pub struct OrderedSeconds(pub Vec<(String, f64)>);

impl OrderedSeconds {
    /// A name's seconds.
    pub fn get(&self, name: &str) -> Option<f64> {
        self.0.iter().find(|(k, _)| k == name).map(|(_, v)| *v)
    }
    /// d[name] = seconds.
    pub fn set(&mut self, name: &str, seconds: f64) {
        match self.0.iter_mut().find(|(k, _)| k == name) {
            Some(e) => e.1 = seconds,
            None => self.0.push((name.to_string(), seconds)),
        }
    }
    /// How many names.
    pub fn len(&self) -> usize {
        self.0.len()
    }
    /// None at all?
    pub fn is_empty(&self) -> bool {
        self.0.is_empty()
    }
    /// The names and seconds in order.
    pub fn iter(&self) -> impl Iterator<Item = (&str, f64)> {
        self.0.iter().map(|(k, v)| (k.as_str(), *v))
    }
}

/// @@times: the build's total and compile seconds, and the previous build's total (None for -1).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct TimesLine {
    /// The build's seconds.
    pub total_seconds: i32,
    /// The compile's seconds.
    pub compile_seconds: i32,
    /// The previous build's seconds, when there was one.
    pub previous_seconds: Option<i32>,
}

/// One line of make_game.py's output, typed.
#[derive(Debug, Clone, PartialEq)]
pub enum BuildEvent {
    /// A step begins.
    Stage {
        /// Its id (BuildStages).
        id: String,
        /// Its words.
        text: String,
    },
    /// How far the step is, 0..1.
    Progress(f64),
    /// The files the compile redoes, of all.
    Plan {
        /// Redone.
        changed: i32,
        /// All.
        total: i32,
    },
    /// One module built.
    FileBuilt {
        /// Its name.
        name: String,
        /// Its seconds.
        seconds: f64,
        /// new, cached or again.
        how: String,
    },
    /// The compile's time left, in seconds.
    Eta(i32),
    /// The build's times, at its end.
    Times(TimesLine),
    /// Finished: the game folder.
    Done(String),
    /// Stopped: why.
    Error(String),
    /// --check's answer.
    Check {
        /// ok or bad.
        ok: bool,
        /// Its words.
        text: String,
    },
    /// The shaders were not prepared now: the game prepares them at its first start (the shader row says so).
    NotPrepared(String),
    /// make_game's own account of each stage's time ("read 1:32, lift 2:10, ...").
    StageTimes(OrderedSeconds),
    /// Any other line (the details drawer shows it).
    Plain(String),
}

/// A step of the build, in order, with the words the build screen shows (old Shell.cs Stages; DESIGN 6 Build).
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct BuildStage {
    /// Its id.
    pub id: &'static str,
    /// Its words.
    pub text: &'static str,
    /// Its share of a build without the shaders.
    pub weight: f64,
}

/// BuildStages: the steps of a build.
pub mod build_stages {
    use super::BuildStage;

    /// read, lift, compile, finish (make_game.py:1850, 1953, 2007, 2077) and shaders (the game's own --prepare-shaders,
    /// gpu/vk/vk_main.cpp:1153, which make_game runs at its end and passes its @@stage/@@progress on). Weight: a stage's share
    /// of a build without the shaders (make_game.py STAGE_SPAN: read 0-5 %, lift 5-25, compile 25-95, finish 95-100).
    pub const ALL: [BuildStage; 5] = [
        BuildStage { id: "read", text: "Reading your game files", weight: 0.05 },
        BuildStage { id: "lift", text: "Translating the game to PC code", weight: 0.20 },
        BuildStage { id: "compile", text: "Compiling", weight: 0.70 },
        BuildStage { id: "finish", text: "Putting the game folder together", weight: 0.05 },
        BuildStage { id: "shaders", text: "Preparing shaders for your graphics card", weight: 0.0 },
    ];

    /// The stage of an id.
    pub fn find(id: &str) -> Option<BuildStage> {
        ALL.iter().copied().find(|s| s.id == id)
    }

    /// Its place in ALL, -1 when none.
    pub fn index_of(id: &str) -> i32 {
        ALL.iter().position(|s| s.id == id).map(|i| i as i32).unwrap_or(-1)
    }
}

/// The line that says the shaders were left to the game's first start.
pub const NOT_PREPARED_START: &str = "the shaders were not prepared now";
const STEPS_START: &str = "the build's steps: ";

fn float(s: &str) -> Option<f64> {
    // (double.TryParse with NumberStyles.Float and the invariant culture: white space around, a sign, a point, an exponent)
    s.trim().parse::<f64>().ok()
}

fn int(s: &str) -> Option<i32> {
    s.trim().parse::<i32>().ok()
}

/// `rest.Substring(n)` counted in characters ("" past its end).
fn after(rest: &str, n: usize) -> &str {
    match rest.char_indices().nth(n) {
        Some((i, _)) => &rest[i..],
        None => "",
    }
}

/// One line of make_game.py's output as an event (plain text is Plain).
pub fn parse(line: &str) -> BuildEvent {
    if let Some(body) = line.strip_prefix("@@") {
        let (word, rest) = match body.find(' ') {
            Some(i) => (&body[..i], &body[i + 1..]),
            None => (body, ""),
        };
        let w: Vec<&str> = rest.split(' ').filter(|s| !s.is_empty()).collect();
        let w0 = w.first().copied().unwrap_or("");
        let w0n = w0.chars().count();
        let restn = rest.chars().count();
        match word {
            "stage" if !w.is_empty() => {
                return BuildEvent::Stage { id: w0.to_string(), text: if restn > w0n { after(rest, w0n).trim().to_string() } else { String::new() } };
            }
            "progress" if !w.is_empty() => {
                if let Some(f) = float(w0) {
                    return BuildEvent::Progress(f.clamp(0.0, 1.0));
                }
            }
            "plan" if w.len() == 2 => {
                if let (Some(c), Some(t)) = (int(w[0]), int(w[1])) {
                    return BuildEvent::Plan { changed: c, total: t };
                }
            }
            "file" if w.len() == 3 => {
                if let Some(s) = float(w[1]) {
                    return BuildEvent::FileBuilt { name: w[0].to_string(), seconds: s, how: w[2].to_string() };
                }
            }
            "eta" if !w.is_empty() => {
                if let Some(e) = float(w0) {
                    return BuildEvent::Eta(e.round_ties_even() as i32);
                }
            }
            "times" if w.len() == 3 => {
                if let (Some(tt), Some(cc), Some(pp)) = (float(w[0]), float(w[1]), float(w[2])) {
                    return BuildEvent::Times(TimesLine {
                        total_seconds: tt as i32,
                        compile_seconds: cc as i32,
                        previous_seconds: if pp < 0.0 { None } else { Some(pp as i32) },
                    });
                }
            }
            "done" => return BuildEvent::Done(rest.trim().to_string()),
            "error" => return BuildEvent::Error(rest.to_string()),
            "check" if !w.is_empty() && (w0 == "ok" || w0 == "bad") => {
                return BuildEvent::Check { ok: w0 == "ok", text: if restn > w0n { after(rest, w0n + 1).to_string() } else { String::new() } };
            }
            _ => {}
        }
        return BuildEvent::Plain(line.to_string());
    }
    if line.starts_with(NOT_PREPARED_START) {
        return BuildEvent::NotPrepared(line.to_string());
    }
    if let Some(steps) = line.strip_prefix(STEPS_START) {
        return BuildEvent::StageTimes(parse_steps(steps));
    }
    BuildEvent::Plain(line.to_string())
}

/// "before the game files 0:41, read 1:32, lift 2:10, compile 7:42, finish 1:17" (clock: m:ss or h:mm:ss).
pub fn parse_steps(text: &str) -> OrderedSeconds {
    static RE: OnceLock<Regex> = OnceLock::new();
    // ((Triforce, 11-26) digits 0-9, at most 9 of them in the first part: "x 99999999999:00" threw OverflowException in the
    // build's output reader, which ended the launcher)
    let re = RE.get_or_init(|| Regex::new(r"^(.*\S)\s+([0-9]{1,9}(?::[0-9]{1,2}){1,2})$").expect("a fixed pattern"));
    let mut d = OrderedSeconds::default();
    for part in text.split(", ") {
        let Some(m) = re.captures(part.trim()) else { continue };
        let secs = m[2].split(':').fold(0.0, |acc, x| acc * 60.0 + x.parse::<i64>().unwrap_or(0) as f64);
        d.set(&m[1], secs);
    }
    d
}

/// A clock (DateTime.UtcNow; a test gives its own).
pub type Clock = Arc<dyn Fn() -> DateTime<Utc> + Send + Sync>;

/// Seconds from a to b (negative when b is before a).
pub fn secs_between(a: DateTime<Utc>, b: DateTime<Utc>) -> f64 {
    let d = b - a;
    d.num_microseconds().map(|us| us as f64 / 1e6).unwrap_or_else(|| d.num_milliseconds() as f64 / 1e3)
}

const KEEP_SAMPLES: usize = 2000;

/// A listener of the tracker's events.
pub type EventHandler = Arc<dyn Fn(&BuildEvent) + Send + Sync>;
/// A listener of stage changes (the one that ended, the one that began).
pub type StageChangedHandler = Arc<dyn Fn(Option<&str>, &str) + Send + Sync>;

/// The build's state as its lines come (old Shell.cs Line/Ended; the Tk builder's parser): the stage it is in, that stage's
/// progress (and how it moved), when each stage began, the plan, the time left the compile said, the folder @@done named, the
/// last @@error. Fed line by line by BuildRunner, or by a test from a transcript.
pub struct BuildTracker {
    clock: Clock,
    /// When it began.
    pub started: DateTime<Utc>,
    /// The stage it is in.
    pub stage: Option<String>,
    /// That stage's progress.
    pub stage_progress: f64,
    /// When that stage began.
    pub stage_started: DateTime<Utc>,
    /// Each stage's seconds once the next began (the last one's at the end).
    pub stage_seconds: OrderedSeconds,
    /// The plan (changed, total).
    pub plan: Option<(i32, i32)>,
    /// Modules built (new or again).
    pub files_built: i32,
    /// The compile's time left.
    pub eta_seconds: Option<i32>,
    /// The @@times line.
    pub times: Option<TimesLine>,
    /// The folder @@done named.
    pub done_folder: Option<String>,
    /// The last @@error.
    pub error: Option<String>,
    /// The line that said the shaders were not prepared.
    pub not_prepared: Option<String>,
    /// make_game's own stage times.
    pub reported_steps: Option<OrderedSeconds>,
    recent: Vec<(DateTime<Utc>, f64)>,
    /// The time left last shown and when (build_clock::remaining's smoothing).
    pub(crate) shown: Option<(f64, DateTime<Utc>)>,
    ended: bool,
    events: Vec<EventHandler>,
    stage_changed: Vec<StageChangedHandler>,
}

impl Default for BuildTracker {
    fn default() -> Self {
        Self::new(None)
    }
}

impl BuildTracker {
    /// A tracker with a clock (None: the system's).
    pub fn new(clock: Option<Clock>) -> Self {
        let clock = clock.unwrap_or_else(|| Arc::new(Utc::now));
        let t = clock();
        Self {
            clock,
            started: t,
            stage: None,
            stage_progress: 0.0,
            stage_started: t,
            stage_seconds: OrderedSeconds::default(),
            plan: None,
            files_built: 0,
            eta_seconds: None,
            times: None,
            done_folder: None,
            error: None,
            not_prepared: None,
            reported_steps: None,
            recent: Vec::new(),
            shown: None,
            ended: false,
            events: Vec::new(),
            stage_changed: Vec::new(),
        }
    }

    /// Event += handler.
    pub fn on_event(&mut self, h: EventHandler) {
        self.events.push(h);
    }

    /// StageChanged += handler: a stage ended (its id) and the next began.
    pub fn on_stage_changed(&mut self, h: StageChangedHandler) {
        self.stage_changed.push(h);
    }

    /// One line.
    pub fn feed(&mut self, line: &str) -> BuildEvent {
        let e = parse(line);
        match &e {
            BuildEvent::Stage { id, .. } => {
                let t = self.now();
                if let Some(s) = self.stage.clone() {
                    if !self.ended {
                        let had = self.stage_seconds.get(&s).unwrap_or(0.0);
                        self.stage_seconds.set(&s, had + secs_between(self.stage_started, t));
                    }
                }
                let was = self.stage.take();
                self.stage = Some(id.clone());
                self.stage_started = t;
                self.stage_progress = 0.0;
                self.recent.clear();
                self.recent.push((t, 0.0));
                if id != "compile" {
                    self.eta_seconds = None;
                }
                for h in self.stage_changed.clone() {
                    h(was.as_deref(), id);
                }
            }
            BuildEvent::Progress(f) => {
                self.stage_progress = *f;
                if self.recent.is_empty() {
                    self.recent.push((self.stage_started, 0.0));
                }
                let last = self.recent.last().map(|r| r.1).unwrap_or(0.0);
                if *f < last {
                    // (it went back: start over)
                    self.recent.clear();
                    self.recent.push((self.now(), *f));
                } else if *f > last {
                    self.recent.push((self.now(), *f));
                }
                if self.recent.len() > KEEP_SAMPLES {
                    let cut = self.recent.len() - KEEP_SAMPLES / 2;
                    self.recent.drain(0..cut);
                }
            }
            BuildEvent::Plan { changed, total } => self.plan = Some((*changed, *total)),
            BuildEvent::FileBuilt { how, .. } if how == "new" || how == "again" => self.files_built += 1,
            BuildEvent::Eta(s) => self.eta_seconds = Some(*s),
            BuildEvent::Times(t) => self.times = Some(*t),
            BuildEvent::Done(d) => self.done_folder = Some(d.clone()),
            BuildEvent::Error(x) => self.error = Some(x.clone()),
            BuildEvent::NotPrepared(n) => self.not_prepared = Some(n.clone()),
            BuildEvent::StageTimes(s) => self.reported_steps = Some(s.clone()),
            _ => {}
        }
        for h in self.events.clone() {
            h(&e);
        }
        e
    }

    /// The last stage's time, at the build's end.
    pub fn end(&mut self) {
        if let Some(s) = self.stage.clone() {
            if !self.ended {
                let had = self.stage_seconds.get(&s).unwrap_or(0.0);
                let t = self.now();
                self.stage_seconds.set(&s, had + secs_between(self.stage_started, t));
            }
        }
        self.ended = true;
    }

    /// The time since it began.
    pub fn elapsed(&self) -> std::time::Duration {
        std::time::Duration::from_secs_f64(secs_between(self.started, self.now()).max(0.0))
    }

    /// The time in this stage.
    pub fn in_stage(&self) -> std::time::Duration {
        if self.stage.is_none() {
            return std::time::Duration::ZERO;
        }
        std::time::Duration::from_secs_f64(secs_between(self.stage_started, self.now()).max(0.0))
    }

    /// Its clock's time.
    pub fn now(&self) -> DateTime<Utc> {
        (self.clock)()
    }

    /// This stage's progress as it moved: (when, how far), from (the stage's start, 0), a sample each time it went up (the last
    /// 2000), for build_clock's rate over the last minutes.
    pub fn recent(&self) -> Vec<(DateTime<Utc>, f64)> {
        self.recent.clone()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn lines() {
        assert_eq!(parse("@@stage read Reading the game"), BuildEvent::Stage { id: "read".into(), text: "Reading the game".into() });
        assert_eq!(parse("@@stage read"), BuildEvent::Stage { id: "read".into(), text: "".into() });
        assert_eq!(parse("@@progress 1.5"), BuildEvent::Progress(1.0));
        assert_eq!(parse("@@progress x"), BuildEvent::Plain("@@progress x".into()));
        assert_eq!(parse("@@plan 3 10"), BuildEvent::Plan { changed: 3, total: 10 });
        assert_eq!(parse("@@file a.c 1.5 new"), BuildEvent::FileBuilt { name: "a.c".into(), seconds: 1.5, how: "new".into() });
        assert_eq!(parse("@@eta 2.5"), BuildEvent::Eta(2));
        assert_eq!(parse("@@eta 3.5"), BuildEvent::Eta(4));
        assert_eq!(parse("@@times 100 60 -1"), BuildEvent::Times(TimesLine { total_seconds: 100, compile_seconds: 60, previous_seconds: None }));
        assert_eq!(parse("@@done  C:\\g "), BuildEvent::Done("C:\\g".into()));
        assert_eq!(parse("@@error The disk is full."), BuildEvent::Error("The disk is full.".into()));
        assert_eq!(parse("@@check ok This is it"), BuildEvent::Check { ok: true, text: "This is it".into() });
        assert_eq!(parse("@@check ok"), BuildEvent::Check { ok: true, text: "".into() });
        assert!(matches!(parse("the shaders were not prepared now (x)"), BuildEvent::NotPrepared(_)));
        let BuildEvent::StageTimes(s) = parse("the build's steps: before the game files 0:41, read 1:32, compile 1:02:03, bad, x 99999999999:00") else {
            panic!()
        };
        assert_eq!(s.get("before the game files"), Some(41.0));
        assert_eq!(s.get("compile"), Some(3723.0));
        assert_eq!(s.len(), 3);
    }
}
