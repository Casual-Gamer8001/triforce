//! Ports `launcher/Logic/Release.cs`: what the newest release offers (old Setup.cs Release): Forgejo's release list at
//! triforceproject.com, newest first, pre-releases included, with GitHub's field names. TRIFORCE_RELEASE_API replaces the
//! address (testing against a local copy).

use std::sync::OnceLock;
use std::time::Duration;

use anyhow::Result;
use chrono::{DateTime, FixedOffset};
use regex::Regex;
use serde_json::Value;

use crate::build_info;
use crate::cancel::Cancel;
use crate::guard::download::{self, ensure_success};
use crate::guard::space::NoRelease;
use crate::html;
use crate::paths;
use crate::triforce_context::TriforceContext;

/// A file of a release.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ReleaseAsset {
    /// Its name.
    pub name: String,
    /// Its download address.
    pub url: Option<String>,
    /// Its size.
    pub size: i64,
}

/// One "New in <version>" item on Home: a title and one line (DESIGN 6 Home, 7).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct NewInItem {
    /// Its title.
    pub title: String,
    /// Its line.
    pub text: String,
}

/// A release.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct Release {
    /// Its tag (v0.9.2).
    pub tag: String,
    /// Its name.
    pub name: String,
    /// The release notes (Markdown).
    pub body: String,
    /// Is it a pre-release?
    pub prerelease: bool,
    /// When it was published.
    pub published: Option<DateTime<FixedOffset>>,
    /// The release's own page ("All changes").
    pub page_url: Option<String>,
    /// Its files.
    pub assets: Vec<ReleaseAsset>,
    /// TriforceSetup.exe.
    pub setup_url: Option<String>,
    /// Its size.
    pub setup_size: i64,
    /// Triforce-Tools.zip.
    pub tools_url: Option<String>,
    /// Its size.
    pub tools_size: i64,
    /// ((Triforce) the tools in parts, when the release has them: ToolsInstaller.) The code part.
    pub tools_code_url: Option<String>,
    /// Its size.
    pub tools_code_size: i64,
    /// The base part.
    pub tools_base_url: Option<String>,
    /// Its size.
    pub tools_base_size: i64,
    /// Linux: triforce-linux.txt when the release carries one (none does today: LinuxUpdate).
    pub linux_list_url: Option<String>,
    /// Linux: the AppImage (Triforce-<tag>[-linux-test]-x86_64.AppImage).
    pub linux_app_image_url: Option<String>,
    /// Its size.
    pub linux_app_image_size: i64,
}

fn str_of(o: &Value, name: &str) -> Option<String> {
    o.get(name).and_then(Value::as_str).map(str::to_string)
}

fn num_of(o: &Value, name: &str) -> i64 {
    o.get(name).and_then(Value::as_i64).unwrap_or(0)
}

/// DateTimeOffset.TryParse of the forms a release list writes (RFC 3339, with or without a zone).
fn parse_time(s: &str) -> Option<DateTime<FixedOffset>> {
    if let Ok(t) = DateTime::parse_from_rfc3339(s.trim()) {
        return Some(t);
    }
    let n = chrono::NaiveDateTime::parse_from_str(s.trim(), "%Y-%m-%dT%H:%M:%S%.f").ok()?;
    use chrono::TimeZone;
    chrono::Local.from_local_datetime(&n).earliest().map(|t| t.fixed_offset())
}

impl Release {
    /// The first three "New in" items of the notes (release_notes::new_in).
    pub fn new_in(&self) -> Vec<NewInItem> {
        release_notes::new_in(Some(&self.body), 3)
    }

    /// The release list's answer, read with a real JSON parser: a list of releases (the newest first) or one release. Each
    /// asset's object holds a nested "uploader" object, so nothing simpler than a parser reads it right (v0.1.0 found no
    /// assets). Asset names are matched without case.
    pub fn parse(json: &str) -> Result<Release> {
        let root: Value = serde_json::from_str(json)?;
        let mut r = Release::default();
        let release = match &root {
            Value::Array(a) => match a.first() {
                None => return Ok(r),
                Some(f) => f,
            },
            other => other,
        };
        if !release.is_object() {
            return Ok(r);
        }
        r.tag = str_of(release, "tag_name").unwrap_or_default();
        r.name = str_of(release, "name").unwrap_or_default();
        r.body = str_of(release, "body").unwrap_or_default();
        r.page_url = str_of(release, "html_url");
        r.prerelease = release.get("prerelease") == Some(&Value::Bool(true));
        r.published = str_of(release, "published_at").and_then(|w| parse_time(&w));
        if let Some(Value::Array(list)) = release.get("assets") {
            for f in list {
                if !f.is_object() {
                    continue;
                }
                let name = str_of(f, "name").unwrap_or_default();
                let link = str_of(f, "browser_download_url");
                let size = num_of(f, "size");
                r.assets.push(ReleaseAsset { name: name.clone(), url: link.clone(), size });
                let is = |n: &str| paths::eq_ignore_case(&name, n);
                if is(build_info::SETUP_ASSET) {
                    r.setup_url = link.clone();
                    r.setup_size = size;
                }
                if is(build_info::TOOLS_ASSET) {
                    r.tools_url = link.clone();
                    r.tools_size = size;
                }
                if is(build_info::TOOLS_CODE_ASSET) {
                    r.tools_code_url = link.clone();
                    r.tools_code_size = size;
                }
                if is(build_info::TOOLS_BASE_ASSET) {
                    r.tools_base_url = link.clone();
                    r.tools_base_size = size;
                }
                if is(build_info::LINUX_LIST_ASSET) {
                    r.linux_list_url = link.clone();
                }
                if paths::ends_with_ignore_case(&name, "-x86_64.AppImage") && paths::starts_with_ignore_case(&name, "Triforce") {
                    r.linux_app_image_url = link.clone();
                    r.linux_app_image_size = size;
                }
            }
        }
        Ok(r)
    }

    /// The address asked: TRIFORCE_RELEASE_API, else the release list.
    pub fn api_url(ctx: &TriforceContext) -> String {
        ctx.env("TRIFORCE_RELEASE_API").filter(|o| !o.is_empty()).unwrap_or_else(|| build_info::RELEASE_API.to_string())
    }

    /// The latest release (20 s for the answer). 404, an empty list or an empty tag: Err(NoRelease); another answer that is no
    /// success: Err(HttpRequestError).
    pub fn latest(ctx: &TriforceContext, http: &ureq::Agent, cancel: &Cancel) -> Result<Release> {
        let response = download::get(http, &Self::api_url(ctx), &[], cancel, Some(Duration::from_secs(20)))?;
        if response.status().as_u16() == 404 {
            return Err(NoRelease.into());
        }
        ensure_success(&response)?;
        let r = Self::parse(&download::text(response, 4 << 20, cancel)?)?;
        if r.tag.is_empty() {
            return Err(NoRelease.into()); // (an empty list: nothing published)
        }
        Ok(r)
    }
}

/// The release notes' "New in" items.
pub mod release_notes {
    use super::*;

    fn bold_item() -> &'static Regex {
        static R: OnceLock<Regex> = OnceLock::new();
        R.get_or_init(|| Regex::new(r"^\s*(?:[-*+]\s+)?\*\*(?P<t>.+?)\*\*\s*(?P<r>.*)$").unwrap())
    }

    fn bullet() -> &'static Regex {
        static R: OnceLock<Regex> = OnceLock::new();
        R.get_or_init(|| Regex::new(r"^\s*[-*+]\s+(?P<b>.+)$").unwrap())
    }

    /// The first items of the notes: lines that are "**Title.** One line" (bulleted or not), the release rule DESIGN 7 asks
    /// for; when the notes have fewer than that many, their first bullet lines instead (a bullet's own bold start is its
    /// title). Markdown is taken out of the words.
    pub fn new_in(notes: Option<&str>, count: usize) -> Vec<NewInItem> {
        let Some(notes) = notes.filter(|n| !n.trim().is_empty()) else { return Vec::new() };
        let notes = notes.replace('\r', "");
        let mut bold = Vec::new();
        let mut bullets = Vec::new();
        for line in notes.split('\n') {
            let t = line.trim_start();
            if t.starts_with('#') || t.starts_with('>') {
                continue;
            }
            if bold.len() < count {
                if let Some(m) = bold_item().captures(line) {
                    bold.push(NewInItem { title: title(&m["t"]), text: plain(&m["r"]) });
                }
            }
            if bullets.len() < count {
                if let Some(b) = bullet().captures(line) {
                    let text = &b["b"];
                    bullets.push(match bold_item().captures(text) {
                        Some(bm) => NewInItem { title: title(&bm["t"]), text: plain(&bm["r"]) },
                        None => NewInItem { title: plain(text), text: String::new() },
                    });
                }
            }
        }
        if bold.len() >= count {
            return bold;
        }
        if !bullets.is_empty() {
            bullets
        } else {
            bold
        }
    }

    fn title(t: &str) -> String {
        plain(t).trim_end_matches(['.', ':', ' ']).to_string()
    }

    /// Markdown out: [text](link) -> text, `code` -> code, ** and __ gone, &amp;amp; and the like read.
    pub fn plain(s: &str) -> String {
        // ((Triforce, 11-26) without backtracking: a long line of "[" took the regex quadratic time; Rust's regex never
        // backtracks)
        static LINK: OnceLock<Regex> = OnceLock::new();
        static SPACE: OnceLock<Regex> = OnceLock::new();
        let link = LINK.get_or_init(|| Regex::new(r"\[([^\]]*)\]\([^)]*\)").unwrap());
        let s = link.replace_all(s, "$1");
        let s = s.replace("**", "").replace("__", "").replace('`', "");
        let s = html::decode(&s);
        let space = SPACE.get_or_init(|| Regex::new(r"\s+").unwrap());
        space.replace_all(&s, " ").trim().to_string()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parse_list_and_assets() {
        let json = r#"[{"tag_name":"v0.9.2","name":"Triforce 0.9.2","body":"x","prerelease":true,"html_url":"https://p",
            "published_at":"2026-11-30T10:00:00Z",
            "assets":[{"name":"triforce-tools.ZIP","browser_download_url":"https://t","size":5,"uploader":{"id":1,"login":"a"}},
                      {"name":"Triforce-v0.9.2-x86_64.AppImage","browser_download_url":"https://a","size":7}]},
            {"tag_name":"v0.9.1"}]"#;
        let r = Release::parse(json).unwrap();
        assert_eq!(r.tag, "v0.9.2");
        assert!(r.prerelease);
        assert_eq!(r.assets.len(), 2);
        assert_eq!(r.linux_app_image_url.as_deref(), Some("https://a"));
        assert_eq!(r.linux_app_image_size, 7);
        assert!(r.published.is_some());
        assert_eq!(Release::parse("[]").unwrap().tag, "");
    }

    #[test]
    fn new_in_items() {
        let notes = "# v1\r\n**Faster builds.** The compile is [twice](https://x) as fast &amp; `quiet`.\n- **Mods:** sorted\n- plain bullet\n> quote";
        let items = release_notes::new_in(Some(notes), 3);
        assert_eq!(items[0], NewInItem { title: "Mods".into(), text: "sorted".into() });
        assert_eq!(items[1], NewInItem { title: "plain bullet".into(), text: "".into() });
        let one = release_notes::new_in(Some(notes), 1);
        assert_eq!(one, vec![NewInItem { title: "Faster builds".into(), text: "The compile is twice as fast & quiet.".into() }]);
    }
}
