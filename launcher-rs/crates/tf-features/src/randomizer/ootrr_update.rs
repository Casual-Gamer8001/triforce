//! Ports launcher/Logic/Randomizer/OotrrUpdate.cs.
//! ((Triforce, 12-05) The Randomizer page's Update button: OOTRR's newest release on GitHub, taken in place of the one in use, so
//! every player can move to a new OOTRR without waiting for a Triforce release (ootrr.rs keeps the built-in one as the fallback).
//!   the check    api.github.com/repos/ootrando/ootrr/releases/latest (TRIFORCE_OOTRR_RELEASE_API over it: a test's own
//!                server): the newest release that is no pre-release. When the page opens, at most once a day (and an hour after a
//!                check that failed); and when the player asks. randomizer\ootrr-latest.json keeps the answer.
//!   the update   the release's SHA256SUMS.txt; this system's file by its name (...-windows-x64-portable.zip, else
//!                ...-windows-x64.zip; ...-linux-x86_64.tar.gz) at the size GitHub lists and the SHA-256 the sums give (and GitHub's
//!                own digest, when it gives one, must say the same); downloaded and unpacked as Ootrr::install does the built-in
//!                one, into its own version's folder (a stopped download goes on from its .part). Then it is tried: its
//!                settings-dump must be a schema this launcher reads, and it must make a throwaway seed with its own defaults. A
//!                release that fails is taken away again and the one in use stays. Only then is it kept (setting_names::OOTRR).
//! Seeds made before keep the version they were made with (their triforce_rando.json says it): they are files, OOTRR is not run
//! to play them.
use std::collections::{HashMap, HashSet};
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, LazyLock};
use std::time::Duration;

use chrono::{DateTime, TimeZone, Utc};
use regex::Regex;
use serde_json::Value;
use tf_logic::cancel::{self, Cancel};
use tf_logic::guard::download::{self, DownloadProgress, Downloader, HttpRequestError};
use tf_logic::paths;
use tf_logic::TriforceContext;

use super::ootrr::{Ootrr, OotrrError, OotrrFile, OotrrPin};
use super::rando_schema::RandoSchema;
use super::randomizer::{Randomizer, WORK_FOLDER};
use crate::errors::FormatError;
use crate::json::{self, Escape};

/// A file of a release as GitHub lists it: its name, size and, when GitHub gives one, its SHA-256.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct OotrrAsset {
    /// Its name.
    pub name: String,
    /// Its size in bytes (0 when GitHub gives none).
    pub size: i64,
    /// GitHub's SHA-256 of it, lower-case hex.
    pub sha256: Option<String>,
}

impl OotrrAsset {
    /// A file as listed.
    pub fn new(name: impl Into<String>, size: i64, sha256: Option<&str>) -> Self {
        Self { name: name.into(), size, sha256: sha256.map(str::to_string) }
    }
}

/// A release of OOTRR as GitHub lists it: its version (the tag without its v), tag, whether it is a pre-release (or a draft),
/// and its files.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct OotrrRelease {
    /// Its version.
    pub version: String,
    /// Its tag.
    pub tag: String,
    /// A pre-release or a draft.
    pub prerelease: bool,
    /// Its files.
    pub assets: Vec<OotrrAsset>,
}

/// What the last check found (latest: None when none was made or read) and when.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct OotrrCheck {
    /// The newest release it found.
    pub latest: Option<OotrrRelease>,
    /// When GitHub last answered.
    pub checked: Option<DateTime<Utc>>,
    /// When GitHub was last asked.
    pub tried: Option<DateTime<Utc>>,
}

static HEX: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"^[0-9a-f]{64}$").expect("a regex"));
static SUM_LINE: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"^([0-9A-Fa-f]{64})\s+\*?(.+)$").expect("a regex"));

/// A string value (JsonValue.TryGetValue&lt;string&gt;): None for anything else.
fn str_of<'a>(n: &'a Value, key: &str) -> Option<&'a str> {
    n.get(key).and_then(Value::as_str)
}

fn flag(n: &Value, key: &str) -> bool {
    n.get(key).and_then(Value::as_bool) == Some(true)
}

/// DateTime.ToString("o") of a UTC time: 2026-12-05T14:30:00.1234567Z.
fn round_trip(d: &DateTime<Utc>) -> String {
    format!("{}.{:07}Z", d.format("%Y-%m-%dT%H:%M:%S"), d.timestamp_subsec_nanos() / 100)
}

/// DateTime.TryParse(text, RoundtripKind), to UTC: the "o" form (a time without a zone taken as UTC).
fn time_of(s: Option<&str>) -> Option<DateTime<Utc>> {
    let s = s?.trim();
    if let Ok(d) = DateTime::parse_from_rfc3339(s) {
        return Some(d.with_timezone(&Utc));
    }
    ["%Y-%m-%dT%H:%M:%S%.f", "%Y-%m-%d %H:%M:%S%.f"]
        .iter()
        .find_map(|f| chrono::NaiveDateTime::parse_from_str(s, f).ok())
        .map(|n| n.and_utc())
}

/// OOTRR's updates: the check and the update.
pub struct OotrrUpdates {
    ctx: TriforceContext,
    /// The downloads' stall (the Downloader given, or a new one's).
    stall: Duration,
}

impl OotrrUpdates {
    /// Where GitHub says which release is OOTRR's newest.
    pub const LATEST_API: &'static str = "https://api.github.com/repos/ootrando/ootrr/releases/latest";
    /// A release's checksums file.
    pub const SUMS_NAME: &'static str = "SHA256SUMS.txt";
    /// How often the page asks GitHub by itself.
    pub const EVERY: Duration = Duration::from_secs(24 * 3600);
    /// How long after a check that failed.
    pub const RETRY: Duration = Duration::from_secs(3600);

    /// The updates of a context; downloader: a test's own.
    pub fn new(ctx: &TriforceContext, downloader: Option<Downloader>) -> Self {
        let stall = downloader.map(|d| d.stall).unwrap_or_else(|| Downloader::new(ctx).stall);
        Self { ctx: ctx.clone(), stall }
    }

    fn downloader(&self) -> Downloader {
        let mut d = Downloader::new(&self.ctx);
        d.stall = self.stall;
        d
    }

    fn env(&self, name: &str) -> Option<String> {
        self.ctx.env(name).filter(|v| !v.is_empty()).map(|v| v.trim().to_string())
    }

    /// Where the newest release is asked for: TRIFORCE_OOTRR_RELEASE_API (a test's own answer), else GitHub's.
    pub fn api_url(&self) -> String {
        self.env("TRIFORCE_OOTRR_RELEASE_API").unwrap_or_else(|| Self::LATEST_API.to_string())
    }

    /// A release's SHA256SUMS.txt: beside its files (TRIFORCE_OOTRR_URL, as Ootrr::url).
    pub fn sums_url(&self, r: &OotrrRelease) -> String {
        let base = match self.env("TRIFORCE_OOTRR_URL") {
            Some(u) => u.trim_end_matches('/').to_string(),
            None => format!("{}/releases/download/{}", Ootrr::REPO, r.tag),
        };
        format!("{base}/{}", Self::SUMS_NAME)
    }

    fn cache_file(&self) -> PathBuf {
        self.ctx.home().join(WORK_FOLDER).join("ootrr-latest.json")
    }

    // ---------------- GitHub's answers, read ----------------

    /// A release from GitHub's answer (releases/latest: one release); None when it holds none, or its tag is no version (only
    /// plain numbers with dots are compared: Ootrr::parse_version).
    pub fn parse_release(json: &str) -> Option<OotrrRelease> {
        let root: Value = serde_json::from_str(json).ok()?;
        Self::release_of(&root)
    }

    fn release_of(root: &Value) -> Option<OotrrRelease> {
        let o = match root {
            Value::Array(list) => list.first()?,
            v => v,
        };
        if !o.is_object() {
            return None;
        }
        let tag = str_of(o, "tag_name").or_else(|| str_of(o, "tag"))?;
        Ootrr::parse_version(Some(tag))?;
        let mut assets = Vec::new();
        for a in o.get("assets").and_then(Value::as_array).map(Vec::as_slice).unwrap_or(&[]).iter().take(200) {
            let Some(name) = str_of(a, "name") else { continue };
            if !OotrrPin::good_name(Some(name)) {
                continue;
            }
            let size = a.get("size").and_then(Value::as_i64).unwrap_or(0);
            // (GitHub's own digest, "sha256:<hex>", on assets uploaded since mid 2025)
            let digest = str_of(a, "digest").or_else(|| str_of(a, "sha256")).map(|d| {
                let d = if d.get(..7).is_some_and(|p| p.eq_ignore_ascii_case("sha256:")) { &d[7..] } else { d };
                d.trim().to_lowercase()
            });
            assets.push(OotrrAsset { name: name.to_string(), size, sha256: digest.filter(|d| HEX.is_match(d)) });
        }
        let tag = tag.trim();
        Some(OotrrRelease {
            version: tag.trim_start_matches('v').to_string(),
            tag: tag.to_string(),
            prerelease: flag(o, "prerelease") || flag(o, "draft"),
            assets,
        })
    }

    /// A SHA256SUMS.txt ("&lt;sha256&gt;  &lt;file&gt;" lines, as sha256sum writes them): file -> SHA-256 in lower case. A file
    /// listed twice with two sums is left out: which one is meant cannot be known.
    pub fn parse_sums(text: &str) -> HashMap<String, String> {
        let mut o: HashMap<String, String> = HashMap::new();
        let mut twice = HashSet::new();
        for raw in text.split('\n') {
            let line = raw.trim();
            if line.is_empty() || line.starts_with('#') {
                continue;
            }
            let Some(m) = SUM_LINE.captures(line) else { continue };
            let mut name = m[2].trim();
            if let Some(rest) = name.strip_prefix("./") {
                name = rest;
            }
            let sum = m[1].to_ascii_lowercase();
            if o.get(name).is_some_and(|had| *had != sum) {
                twice.insert(name.to_string());
            }
            o.insert(name.to_string(), sum);
        }
        for t in twice {
            o.remove(&t);
        }
        o
    }

    /// This system's file of a release, by its name: Windows ...-windows-x64-portable.zip, else ...-windows-x64.zip (the program
    /// is the same, unpacked as ootrr.rs unpacks it); Linux ...-linux-x86_64.tar.gz. None when there is none, or two that fit.
    pub fn pick(assets: &[OotrrAsset], windows: bool) -> Option<&OotrrAsset> {
        let ends: &[&str] = if windows { &["-windows-x64-portable.zip", "-windows-x64.zip"] } else { &["-linux-x86_64.tar.gz"] };
        for end in ends {
            let hits: Vec<&OotrrAsset> = assets
                .iter()
                .filter(|a| a.name.to_lowercase().ends_with(end) && OotrrPin::good_name(Some(&a.name)))
                .collect();
            match hits.len() {
                1 => return Some(hits[0]),
                0 => {}
                _ => return None,
            }
        }
        None
    }

    /// The release to offer: the newest one when it is no pre-release and newer than the version in use; else None.
    pub fn newer<'a>(latest: Option<&'a OotrrRelease>, in_use: &str) -> Option<&'a OotrrRelease> {
        latest.filter(|r| !r.prerelease && Ootrr::compare_versions(Some(&r.version), Some(in_use)) > 0)
    }

    // ---------------- the check ----------------

    /// The last check, as kept (nothing kept: all None).
    pub fn cached(&self) -> OotrrCheck {
        let file = self.cache_file();
        if !file.is_file() {
            return OotrrCheck::default();
        }
        let Ok(text) = paths::read_text(&file) else { return OotrrCheck::default() };
        let Ok(o) = serde_json::from_str::<Value>(&text) else { return OotrrCheck::default() };
        if !o.is_object() {
            return OotrrCheck::default();
        }
        OotrrCheck {
            latest: o.get("release").filter(|r| r.is_object()).and_then(Self::release_of),
            checked: time_of(str_of(&o, "checked")),
            tried: time_of(str_of(&o, "tried")),
        }
    }

    fn keep(&self, c: &OotrrCheck) {
        let file = self.cache_file();
        if self.ctx.no_writes() || !self.ctx.allowed(&file) {
            return;
        }
        let mut o = serde_json::Map::new();
        o.insert("checked".into(), c.checked.as_ref().map(round_trip).into());
        o.insert("tried".into(), c.tried.as_ref().map(round_trip).into());
        if let Some(r) = &c.latest {
            let assets: Vec<Value> = r
                .assets
                .iter()
                .map(|a| {
                    let mut x = serde_json::Map::new();
                    x.insert("name".into(), a.name.clone().into());
                    x.insert("size".into(), a.size.into());
                    x.insert("digest".into(), a.sha256.as_ref().map(|h| format!("sha256:{h}")).into());
                    Value::Object(x)
                })
                .collect();
            let mut rel = serde_json::Map::new();
            rel.insert("tag_name".into(), r.tag.clone().into());
            rel.insert("prerelease".into(), r.prerelease.into());
            rel.insert("assets".into(), Value::Array(assets));
            o.insert("release".into(), Value::Object(rel));
        }
        let r = (|| -> std::io::Result<()> {
            if let Some(dir) = file.parent() {
                std::fs::create_dir_all(dir)?;
            }
            let mut tmp = file.as_os_str().to_owned();
            tmp.push(".new");
            std::fs::write(&tmp, json::write(&Value::Object(o), false, Escape::Default))?;
            std::fs::rename(&tmp, &file)
        })();
        if let Err(e) = r {
            self.ctx.log().write(&format!("randomizer: update check not kept: {e}"));
        }
    }

    /// Should the page ask GitHub by itself now? Not when it did within a day, nor within an hour of a check that failed.
    pub fn due(&self, now_utc: DateTime<Utc>) -> bool {
        let c = self.cached();
        let past = |d: DateTime<Utc>, wait: Duration| d > now_utc || (now_utc - d).to_std().is_ok_and(|x| x >= wait);
        c.checked.is_none_or(|d| past(d, Self::EVERY)) && c.tried.is_none_or(|t| past(t, Self::RETRY))
    }

    /// Asks GitHub for OOTRR's newest release and keeps the answer. Returns it (a pre-release too: newer leaves it out). An
    /// OotrrError in plain words when GitHub could not be asked or its answer read.
    pub fn check(&self, http: &ureq::Agent, cancel: &Cancel) -> anyhow::Result<OotrrRelease> {
        let before = self.cached();
        let now = Utc::now();
        self.keep(&OotrrCheck { tried: Some(now), ..before });
        let json = self.text(http, &self.api_url(), 1 << 20, "OOTRR's newest release", cancel)?;
        let r = Self::parse_release(&json)
            .ok_or_else(|| OotrrError::new("GitHub's answer about OOTRR's newest release could not be read."))?;
        self.keep(&OotrrCheck { latest: Some(r.clone()), checked: Some(now), tried: Some(now) });
        self.ctx.log().write(&format!(
            "randomizer: OOTRR's newest release is {}{}",
            r.tag,
            if r.prerelease { " (a pre-release)" } else { "" }
        ));
        Ok(r)
    }

    /// A text answer from GitHub (or a test's server), whole, in plain words when it does not come.
    fn text(&self, http: &ureq::Agent, url: &str, max: usize, what: &str, cancel: &Cancel) -> anyhow::Result<String> {
        if !paths::starts_with_ignore_case(url, "https://") && !(self.ctx.test_root().is_some() && url.starts_with("http://127.0.0.1")) {
            return Err(OotrrError::new(format!("Not asked: {what} is offered over an address that is not https ({url}).")).into());
        }
        // (20 seconds for the whole answer, or the caller's Stop: whichever comes first)
        let ask = Cancel::new();
        let _linked = cancel.register({
            let ask = ask.clone();
            move || ask.cancel()
        });
        let timed_out = Arc::new(AtomicBool::new(false));
        {
            let (ask, timed_out) = (ask.clone(), timed_out.clone());
            std::thread::spawn(move || {
                if !ask.sleep(Duration::from_secs(20)) {
                    timed_out.store(true, Ordering::SeqCst);
                    ask.cancel();
                }
            });
        }
        let r = (|| -> anyhow::Result<String> {
            let response = download::get(http, url, &[("Accept", "application/vnd.github+json")], &ask, None)?;
            if !response.status().is_success() {
                return Err(OotrrError::new(Self::refused(&response, what)).into());
            }
            download::text(response, max, &ask)
        })();
        // (the timer's wait ends with the answer)
        ask.cancel();
        let e = match r {
            Ok(t) => return Ok(t),
            Err(e) => e,
        };
        if e.downcast_ref::<OotrrError>().is_some() {
            return Err(e);
        }
        if cancel::is_cancelled(&e) {
            if cancel.is_cancelled() || !timed_out.load(Ordering::SeqCst) {
                return Err(e);
            }
            return Err(OotrrError::new(format!("GitHub did not answer within 20 seconds about {what}. Try again later.")).into());
        }
        if let Some(h) = e.downcast_ref::<HttpRequestError>() {
            return Err(OotrrError::new(format!("Triforce could not reach GitHub to ask for {what}: are you online? ({})", h.message)).into());
        }
        Err(OotrrError::new(format!("GitHub's answer about {what} was cut off or too long ({e}). Try again later.")).into())
    }

    /// Why GitHub said no, in plain words: its limit of questions an hour (a 403 or 429 that says so), nothing there, or another
    /// answer.
    fn refused<B>(response: &ureq::http::Response<B>, what: &str) -> String {
        let status = response.status();
        let code = status.as_u16();
        let header = |name: &str| download::header(response, name);
        if code == 429 || (code == 403 && (header("X-RateLimit-Remaining").as_deref() == Some("0") || header("Retry-After").is_some())) {
            let reset = header("X-RateLimit-Reset").and_then(|v| v.trim().parse::<i64>().ok()).filter(|r| *r > 0);
            let when = match reset.and_then(|r| chrono::Local.timestamp_opt(r, 0).single()) {
                Some(t) => format!(" Try again after {}.", t.format("%H:%M")),
                None => " Try again in an hour.".to_string(),
            };
            return format!(
                "GitHub turned the question away: it answers only so many from one connection each hour (its rate limit), and this one has had them.{when}"
            );
        }
        if code == 404 {
            return format!("GitHub has no {what} (it answered 404: not found).");
        }
        format!("GitHub answered {code} {} when asked for {what}. Try again later.", status.canonical_reason().unwrap_or(""))
    }

    // ---------------- the update ----------------

    /// Downloads, checks, unpacks and tries a release, and keeps it as the one in use. step: what it does now, for the page;
    /// progress: the download. An OotrrError in plain words (the version in use is then unchanged); a stopped download
    /// (Cancelled) leaves its .part to go on from next time.
    pub fn update(
        &self,
        http: &ureq::Agent,
        r: &OotrrRelease,
        progress: Option<&dyn Fn(DownloadProgress)>,
        step: Option<&dyn Fn(&str)>,
        cancel: &Cancel,
    ) -> anyhow::Result<OotrrPin> {
        let say = |s: &str| {
            if let Some(f) = step {
                f(s);
            }
        };
        let now = Ootrr::in_use(&self.ctx);
        if r.prerelease {
            return Err(OotrrError::new(format!("OOTRR {} is a pre-release: the launcher only takes OOTRR's releases.", r.version)).into());
        }
        if Ootrr::compare_versions(Some(&r.version), Some(&now.version)) <= 0 {
            return Err(OotrrError::new(format!("OOTRR {} is in use already, and {} is not newer.", now.version, r.version)).into());
        }
        if !OotrrPin::good_tag(Some(&r.tag), &r.version) {
            return Err(OotrrError::new(format!("OOTRR's release tag {} is not its version {}.", r.tag, r.version)).into());
        }
        let windows = self.ctx.is_windows();
        let system = if windows {
            "Windows (a file ending in -windows-x64-portable.zip)"
        } else {
            "Linux (a file ending in -linux-x86_64.tar.gz)"
        };
        let asset = Self::pick(&r.assets, windows)
            .ok_or_else(|| OotrrError::new(format!("OOTRR {} has no download for {system}.", r.version)))?;
        if asset.size <= 0 || asset.size > OotrrPin::MOST {
            return Err(OotrrError::new(format!(
                "GitHub lists {} at {} bytes, which cannot be OOTRR's program.",
                asset.name, asset.size
            ))
            .into());
        }
        say("Reading its checksums");
        let sums = Self::parse_sums(&self.text(
            http,
            &self.sums_url(r),
            64 << 10,
            &format!("OOTRR {}'s {}", r.version, Self::SUMS_NAME),
            cancel,
        )?);
        let Some(sha) = sums.get(&asset.name) else {
            return Err(OotrrError::new(format!(
                "OOTRR {}'s {} lists no checksum for {}, so the download could not be checked.",
                r.version,
                Self::SUMS_NAME,
                asset.name
            ))
            .into());
        };
        if asset.sha256.as_ref().is_some_and(|h| h != sha) {
            return Err(OotrrError::new(format!(
                "GitHub and OOTRR {}'s {} give {} two different checksums.",
                r.version,
                Self::SUMS_NAME,
                asset.name
            ))
            .into());
        }
        let pin = OotrrPin::new(r.version.clone(), r.tag.clone(), OotrrFile::new(asset.name.clone(), asset.size, sha.clone()));
        let tool = Ootrr::with_version(&self.ctx, Some(self.downloader()), Some(pin.file.clone()), Some(&pin.version), Some(&pin.tag));
        say("Downloading");
        tool.install(http, progress, cancel)?;
        say("Trying it");
        // (its own check folder: the page's own check may run meanwhile)
        let rando = Randomizer::new(&self.ctx, Some(tool), None).with_check_name("check-update");
        // (stopped, or anything else gone wrong while it is tried: it goes, as one that failed)
        let why = match self.try_(&rando, cancel) {
            Ok(why) => why,
            Err(e) => {
                self.take(rando.tool());
                return Err(e);
            }
        };
        if let Some(why) = why {
            self.take(rando.tool());
            return Err(OotrrError::new(format!("{why} It was taken away again.")).into());
        }
        Ootrr::remember(&self.ctx, Some(&pin))?;
        self.ctx.log().write(&format!("randomizer: OOTRR {} is in use from now on (it was {})", pin.version, now.version));
        self.tidy(&pin.version);
        Ok(pin)
    }

    /// What is wrong with a release just unpacked, or None: its settings must read (a schema_version this launcher reads,
    /// settings strings that start with OOTRR), and it must make a seed with its own defaults. (C#: TryAsync)
    fn try_(&self, rando: &Randomizer, cancel: &Cancel) -> anyhow::Result<Option<String>> {
        let v = rando.tool().version().to_string();
        let s: RandoSchema = match rando.schema(cancel) {
            Ok(s) => s,
            Err(e) => {
                if let Some(f) = e.downcast_ref::<FormatError>() {
                    return Ok(Some(format!("OOTRR {v}'s settings could not be read by this launcher ({f}).")));
                }
                if let Some(o) = e.downcast_ref::<OotrrError>() {
                    return Ok(Some(format!("OOTRR {v} did not answer as the launcher asks it to ({o}).")));
                }
                return Err(e);
            }
        };
        if s.version != RandoSchema::READABLE {
            return Ok(Some(format!(
                "OOTRR {v} describes its settings in a way this launcher cannot read yet (its settings schema is {}; this launcher reads {}): a Triforce update will bring it.",
                s.version,
                RandoSchema::READABLE
            )));
        }
        if !s.string_prefix.starts_with("OOTRR") {
            return Ok(Some(format!(
                "OOTRR {v}'s settings strings start with \"{}\", which this launcher does not know.",
                s.string_prefix
            )));
        }
        match rando.check(&s, &s.defaults(), cancel) {
            Ok(Some(says)) => Ok(Some(format!("OOTRR {v} could not make a seed with its own default settings ({says})."))),
            Ok(None) => Ok(None),
            Err(e) => match e.downcast_ref::<OotrrError>() {
                Some(o) => Ok(Some(format!("OOTRR {v} could not be run ({o})."))),
                None => Err(e),
            },
        }
    }

    fn take(&self, tool: &Ootrr) {
        if let Err(e) = tool.remove() {
            self.ctx.log().write(&format!("randomizer: OOTRR {}'s folder could not be taken away: {e}", tool.version()));
        }
    }

    /// Goes back to the built-in release: the kept one is forgotten (its folder goes).
    pub fn use_builtin(&self) -> anyhow::Result<()> {
        Ootrr::remember(&self.ctx, None)?;
        self.ctx.log().write(&format!("randomizer: the built-in OOTRR {} is in use again", Ootrr::BUILTIN));
        self.tidy(Ootrr::BUILTIN);
        Ok(())
    }

    /// Takes away the folders of OOTRR versions no longer used (not the built-in one, not keep) and what an unpack that was
    /// stopped left (*.new). A folder whose program still runs stays, for the next time.
    pub fn tidy(&self, keep: &str) {
        let root = self.ctx.home().join(WORK_FOLDER).join("ootrr");
        if !self.ctx.allowed(&root) || !root.is_dir() {
            return;
        }
        let Ok(list) = std::fs::read_dir(&root) else { return };
        for d in list.flatten() {
            if !d.file_type().is_ok_and(|t| t.is_dir()) {
                continue;
            }
            let name = d.file_name().to_string_lossy().into_owned();
            let stale = name.ends_with(".new") || (Ootrr::parse_version(Some(&name)).is_some() && name != Ootrr::BUILTIN && name != keep);
            if !stale {
                continue;
            }
            let p = d.path();
            match std::fs::remove_dir_all(&p) {
                Ok(()) => self.ctx.log().write(&format!("randomizer: {} taken away", p.display())),
                Err(e) => self.ctx.log().write(&format!("randomizer: {} stays for now: {e}", p.display())),
            }
        }
    }
}
