//! Ports launcher/Logic/Mods/GameBanana.cs.
//! GameBanana's mods for this game (ported from the game's own Mods menu, gpu/vk/vk_mods.cpp; research/02 7.3):
//!   the section    https://gamebanana.com/apiv11/Game/26242/Subfeed?_sSort=default&_csvModelInclusions=Mod,Wip&_nPage=<n>
//!   a search       .../apiv11/Util/Search/Results?_sModelName=Mod&_idGameRow=26242&_sOrder=best_match&_nPage=<n>&_sSearchString=<q>
//!                  (+ the WiPs' first page, _sModelName=Wip: GameBanana's search takes one kind a request), and when the
//!                  whole-word search finds nothing, the section's name filter: Subfeed...&_nPage=<n>&_sName=<q> (3 letters at least)
//!   the details    .../apiv11/<Mod|Wip>/<id>/ProfilePage   (_aFiles[]: _idRow, _sFile, _sDescription, _sDownloadUrl, _nFilesize,
//!                  _tsDateAdded; _sText the description as HTML; _nDownloadCount)
//! Mods and WiPs: a WiP with files is often a mod all the same, and the online co-op kit is posted as one. A WiP with nothing to
//! download (_bHasFiles false) is left out; a record of another game (_aGame._idRow) too. A page that fails with cards already
//! listed is tried again after 2, 4 and 8 s (the first page's failure is shown at once, as in the game).
use std::io::Read;
use std::time::Duration;

use serde_json::Value;
use tf_logic::cancel::{Cancel, Cancelled};
use tf_logic::guard::download::{self, HttpRequestError};

use super::game_banana_installer::kits;
use crate::errors::{ArgumentError, InvalidDataError};

/// A card: one mod or WiP of the section.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct GbMod {
    /// GameBanana's id.
    pub id: i32,
    /// A work in progress (its ids are numbered apart from the mods').
    pub wip: bool,
    /// Its name.
    pub name: String,
    /// Who posted it.
    pub author: String,
    /// Its category.
    pub category: String,
    /// Its page on GameBanana.
    pub page: Option<String>,
    /// Its likes.
    pub likes: i32,
    /// Its views.
    pub views: i32,
    /// When it last changed (Unix seconds).
    pub updated: i64,
    /// Its picture's address.
    pub thumb_url: Option<String>,
}

impl GbMod {
    /// A program of its own (Kits): installed into kits\&lt;folder&gt; and started, not put in mods.
    pub fn is_kit(&self) -> bool {
        kits::find(self.wip, self.id).is_some()
    }
}

/// One file of a mod.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct GbFile {
    /// GameBanana's id.
    pub id: i32,
    /// Its name.
    pub name: String,
    /// Its description.
    pub description: String,
    /// Its download address.
    pub url: String,
    /// Its size as GameBanana lists it.
    pub bytes: i64,
    /// When it was added (Unix seconds).
    pub added: i64,
}

/// A mod's details: its description, downloads and files.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct GbDetails {
    /// GameBanana's id.
    pub id: i32,
    /// A work in progress.
    pub wip: bool,
    /// The description as plain text.
    pub text: String,
    /// Its downloads.
    pub downloads: i32,
    /// Its files (those with a download link).
    pub files: Vec<GbFile>,
}

impl GbDetails {
    /// The file to offer first: a kit's Windows file (Squadala posts a -windows and a -linux zip), else the first.
    pub fn default_file(&self, is_kit: bool) -> usize {
        if is_kit {
            let os = if cfg!(windows) { "windows" } else { "linux" };
            if let Some(k) = self.files.iter().position(|f| tf_logic::paths::contains_ignore_case(&f.name, os)) {
                return k;
            }
        }
        0
    }
}

/// One page of cards.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct GbPage {
    /// The cards.
    pub mods: Vec<GbMod>,
    /// Its number (1 first).
    pub page: i32,
    /// The records there are in all.
    pub total: i32,
    /// The last page.
    pub complete: bool,
    /// From the section's name filter (the next pages are asked there too).
    pub name_filter: bool,
}

/// GameBanana's game: The Legend of Zelda: Ocarina of Time (Switch 2).
pub const GAME_ID: i32 = 26242;
const API: &str = "https://gamebanana.com/apiv11";

/// GameBanana's API for this game.
pub struct GameBanana {
    http: ureq::Agent,
    /// The waits before a failed page is asked again (old: 2, 4, 8 s).
    pub retry_delays: Vec<Duration>,
}

/// An answer read whole, at most 8 MB.
const MAX_TEXT: usize = 8 << 20;

impl GameBanana {
    /// GameBanana's API through an agent (None: [`GameBanana::create`]'s).
    pub fn new(http: Option<ureq::Agent>) -> Self {
        Self {
            http: http.unwrap_or_else(Self::create),
            retry_delays: vec![Duration::from_secs(2), Duration::from_secs(4), Duration::from_secs(8)],
        }
    }

    /// The agent the Mods page asks GameBanana with: redirects followed (its /dl/ links send to its file server), 15 s to
    /// connect, no overall timeout, compressed answers unpacked, statuses given back as they are; (Triforce) through the
    /// system's proxy (tf_logic's download::system_proxy).
    pub fn create() -> ureq::Agent {
        ureq::Agent::config_builder()
            .proxy(tf_logic::guard::download::system_proxy())
            .http_status_as_error(false)
            .max_redirects(10)
            .timeout_global(None)
            .timeout_connect(Some(Duration::from_secs(15)))
            .user_agent(format!("Triforce-mod-browser/{}", tf_logic::build_info::VERSION))
            .accept("application/json, */*; q=0.8")
            .build()
            .into()
    }

    /// The section's page.
    pub fn list_url(page: i32) -> String {
        format!("{API}/Game/{GAME_ID}/Subfeed?_sSort=default&_csvModelInclusions=Mod,Wip&_nPage={page}")
    }

    /// A search's page (the mods' or the WiPs').
    pub fn search_url(wip: bool, page: i32, query: &str) -> String {
        format!(
            "{API}/Util/Search/Results?_sModelName={}&_idGameRow={GAME_ID}&_sOrder=best_match&_nPage={page}&_sSearchString={}",
            if wip { "Wip" } else { "Mod" },
            Self::url_encode(query)
        )
    }

    /// The section's name filter's page.
    pub fn name_filter_url(page: i32, query: &str) -> String {
        format!("{}&_sName={}", Self::list_url(page), Self::url_encode(query))
    }

    /// A mod's or WiP's details.
    pub fn profile_url(wip: bool, id: i32) -> String {
        format!("{API}/{}/{id}/ProfilePage", if wip { "Wip" } else { "Mod" })
    }

    /// A search's text in a URL: its UTF-8 bytes, letters, digits and - _ . ~ as they are, the rest %XX (sent in another code
    /// page GameBanana drops every filter, and &amp; or + cut or change the query).
    pub fn url_encode(s: &str) -> String {
        let mut o = String::new();
        for &b in s.as_bytes() {
            if b.is_ascii_alphanumeric() || matches!(b, b'-' | b'_' | b'.' | b'~') {
                o.push(b as char);
            } else {
                o.push_str(&format!("%{b:02X}"));
            }
        }
        o
    }

    fn get_text(&self, url: &str, cancel: &Cancel) -> anyhow::Result<String> {
        let r = download::get(&self.http, url, &[], cancel, None)?;
        let code = r.status().as_u16();
        if !r.status().is_success() {
            return Err(HttpRequestError { status: Some(code), message: format!("GameBanana answered {code}") }.into());
        }
        // ((Triforce, 11-26) at most 8 MB unpacked: the answers come compressed, and one of a few KB could unpack to gigabytes)
        download::text(r, MAX_TEXT, cancel)
    }

    fn get_with_retries(&self, url: &str, retry: bool, cancel: &Cancel) -> anyhow::Result<String> {
        let mut attempt = 0;
        loop {
            match self.get_text(url, cancel) {
                Ok(t) => return Ok(t),
                Err(_) if retry && attempt < self.retry_delays.len() && !cancel.is_cancelled() => {
                    if cancel.sleep(self.retry_delays[attempt]) {
                        return Err(Cancelled.into());
                    }
                    attempt += 1;
                }
                Err(e) => return Err(e),
            }
        }
    }

    /// One page of the section (15 records a page), newest activity first.
    pub fn list(&self, page: i32, cancel: &Cancel) -> anyhow::Result<GbPage> {
        Self::parse_page(&self.get_with_retries(&Self::list_url(page), page > 1, cancel)?, None, page, false)
    }

    /// A search: GameBanana's own (whole words, best matches first, the WiPs' first page with the mods' first); when that finds
    /// nothing on its first page and the text has 3 letters or more, the section's name filter (a part of a name: "majora",
    /// "zeld"). name_filter: ask the name filter's page directly (the next pages of a search that went there).
    pub fn search(&self, query: &str, page: i32, name_filter: bool, cancel: &Cancel) -> anyhow::Result<GbPage> {
        let query = query.trim();
        if name_filter {
            return Self::parse_page(&self.get_with_retries(&Self::name_filter_url(page, query), page > 1, cancel)?, None, page, true);
        }
        let mods = self.get_with_retries(&Self::search_url(false, page, query), page > 1, cancel)?;
        let mut wips = None;
        if page == 1 {
            // (the WiPs could not be read: the mods alone)
            match self.get_text(&Self::search_url(true, 1, query), cancel) {
                Ok(w) => wips = Some(w),
                Err(e) if cancel.is_cancelled() => return Err(e),
                Err(_) => {}
            }
        }
        let got = Self::parse_page(&mods, wips.as_deref(), page, false)?;
        if page == 1 && got.mods.is_empty() && got.complete && query.encode_utf16().count() >= 3 {
            return Self::parse_page(&self.get_with_retries(&Self::name_filter_url(1, query), false, cancel)?, None, 1, true);
        }
        Ok(got)
    }

    /// A page's records as cards: mods and WiPs only, a WiP with nothing to download left out, another game's records left out,
    /// the same mod once. Total and Complete from _aMetadata. An answer that is no JSON is an error; the WiPs' answer is then
    /// left out.
    pub fn parse_page(json: &str, wip_json: Option<&str>, page: i32, name_filter: bool) -> anyhow::Result<GbPage> {
        let doc: Value = serde_json::from_str(json)?;
        let wdoc: Option<Value> = wip_json.and_then(|w| serde_json::from_str(w).ok());
        let meta = get(Some(&doc), "_aMetadata");
        let mut total = num(meta, "_nRecordCount") as i32;
        if let Some(w) = &wdoc {
            total = total.wrapping_add(num(get(Some(w), "_aMetadata"), "_nRecordCount") as i32);
        }
        let complete = meta.and_then(Value::as_object).and_then(|m| m.get("_bIsComplete")) == Some(&Value::Bool(true));
        let mut records: Vec<&Value> = Vec::new();
        if let Some(Value::Array(a)) = get(Some(&doc), "_aRecords") {
            records.extend(a.iter());
        }
        if let Some(Value::Array(a)) = wdoc.as_ref().and_then(|w| get(Some(w), "_aRecords")) {
            records.extend(a.iter());
        }
        let mut list: Vec<GbMod> = Vec::new();
        for r in records {
            if !r.is_object() {
                continue;
            }
            let model = str_(Some(r), "_sModelName");
            if model != "Mod" && model != "Wip" {
                continue; // (the section's requests, questions and tools: not mods)
            }
            if model == "Wip" && r.get("_bHasFiles") == Some(&Value::Bool(false)) {
                continue;
            }
            if let Some(g) = get(Some(r), "_aGame").filter(|g| g.is_object()) {
                if num(Some(g), "_idRow") != GAME_ID as i64 {
                    continue;
                }
            }
            let id = num(Some(r), "_idRow") as i32;
            let wip = model == "Wip";
            if list.iter().any(|o| o.id == id && o.wip == wip) {
                continue;
            }
            let mut thumb = None;
            if let Some(Value::Array(imgs)) = get(get(Some(r), "_aPreviewMedia"), "_aImages") {
                if let Some(img) = imgs.first().filter(|i| i.is_object()) {
                    // (530 wide when GameBanana made that size: sharp in the details; the cards draw it smaller)
                    let f530 = str_(Some(img), "_sFile530");
                    let f220 = str_(Some(img), "_sFile220");
                    let file = if !f530.is_empty() {
                        f530
                    } else if !f220.is_empty() {
                        f220
                    } else {
                        str_(Some(img), "_sFile")
                    };
                    thumb = Some(format!("{}/{}", str_(Some(img), "_sBaseUrl"), file));
                }
            }
            let modified = num(Some(r), "_tsDateModified");
            let updated = if modified != 0 { modified } else { num(Some(r), "_tsDateAdded") };
            let page_url = str_(Some(r), "_sProfileUrl");
            list.push(GbMod {
                id,
                wip,
                name: str_(Some(r), "_sName"),
                author: str_(get(Some(r), "_aSubmitter"), "_sName"),
                category: str_(get(Some(r), "_aRootCategory"), "_sName"),
                page: (!page_url.is_empty()).then_some(page_url),
                likes: num(Some(r), "_nLikeCount") as i32,
                views: num(Some(r), "_nViewCount") as i32,
                updated,
                thumb_url: thumb,
            });
        }
        Ok(GbPage { mods: list, page, total, complete, name_filter })
    }

    /// A mod's details: its files (those with a download link), its description as plain text, its downloads.
    pub fn details(&self, id: i32, wip: bool, cancel: &Cancel) -> anyhow::Result<GbDetails> {
        let doc: Value = serde_json::from_str(&self.get_text(&Self::profile_url(wip, id), cancel)?)?;
        Ok(Self::parse_details(&doc, id, wip))
    }

    /// A ProfilePage answer as details.
    pub fn parse_details(j: &Value, id: i32, wip: bool) -> GbDetails {
        let mut files = Vec::new();
        if let Some(Value::Array(a)) = get(Some(j), "_aFiles") {
            for f in a {
                let url = str_(Some(f), "_sDownloadUrl");
                if !url.is_empty() {
                    files.push(GbFile {
                        id: num(Some(f), "_idRow") as i32,
                        name: str_(Some(f), "_sFile"),
                        description: str_(Some(f), "_sDescription"),
                        url,
                        bytes: num(Some(f), "_nFilesize"),
                        added: num(Some(f), "_tsDateAdded"),
                    });
                }
            }
        }
        GbDetails { id, wip, text: Self::plain(&str_(Some(j), "_sText")), downloads: num(Some(j), "_nDownloadCount") as i32, files }
    }

    /// A card's picture's bytes (at most 8 MB); the App decodes it.
    pub fn thumbnail(&self, url: &str, cancel: &Cancel) -> anyhow::Result<Vec<u8>> {
        if !url.starts_with("https://") {
            return Err(ArgumentError("not an https link".into()).into());
        }
        let r = download::get(&self.http, url, &[], cancel, None)?;
        download::ensure_success(&r)?;
        let mut s = r.into_body().into_reader();
        let mut m = Vec::new();
        let mut buf = vec![0u8; 1 << 16];
        loop {
            cancel.check()?;
            let n = s.read(&mut buf)?;
            if n == 0 {
                break;
            }
            m.extend_from_slice(&buf[..n]);
            if m.len() > 8 << 20 {
                return Err(InvalidDataError("the picture is larger than 8 MB".into()).into());
            }
        }
        Ok(m)
    }

    /// GameBanana's descriptions are HTML: the text alone, a line where a paragraph or a break was (vk_mods.cpp plain).
    pub fn plain(html: &str) -> String {
        const ENTS: [(&str, &str); 14] = [
            ("&amp;", "&"),
            ("&lt;", "<"),
            ("&gt;", ">"),
            ("&quot;", "\""),
            ("&#39;", "'"),
            ("&apos;", "'"),
            ("&nbsp;", " "),
            ("&rsquo;", "\u{2019}"),
            ("&lsquo;", "\u{2018}"),
            ("&ldquo;", "\u{201C}"),
            ("&rdquo;", "\u{201D}"),
            ("&hellip;", "..."),
            ("&mdash;", "\u{2014}"),
            ("&ndash;", "\u{2013}"),
        ];
        let mut o = String::new();
        let mut i = 0;
        while i < html.len() {
            let rest = &html[i..];
            if rest.starts_with('<') {
                let Some(end) = rest.find('>') else { break };
                let tag = rest[1..end].to_lowercase();
                if ["br", "/p", "/li", "/h", "/div"].iter().any(|t| tag.starts_with(t)) {
                    o.push('\n');
                } else if tag.starts_with("li") {
                    o.push_str("- ");
                }
                i += end + 1;
                continue;
            }
            if rest.starts_with('&') {
                if let Some((e, t)) = ENTS.iter().find(|(e, _)| rest.starts_with(e)) {
                    o.push_str(t);
                    i += e.len();
                    continue;
                }
            }
            let c = rest.chars().next().expect("a character");
            o.push(c);
            i += c.len_utf8();
        }
        // (runs of blank lines and spaces: one each)
        let mut tidy = String::new();
        let mut newlines = 0;
        let mut space = false;
        for ch in o.chars() {
            let c = if ch == '\r' || ch == '\t' { ' ' } else { ch };
            if c == '\n' {
                newlines += 1;
                if newlines <= 2 && !tidy.is_empty() {
                    tidy.push('\n');
                }
                space = false;
                continue;
            }
            if c == ' ' {
                if !space && !tidy.is_empty() && !tidy.ends_with('\n') {
                    tidy.push(' ');
                }
                space = true;
                continue;
            }
            newlines = 0;
            space = false;
            tidy.push(c);
        }
        let s = tidy.trim_end_matches(['\n', ' ']);
        if s.encode_utf16().count() > 1400 {
            // (Substring(0, 1400): 1400 UTF-16 units, a pair never cut in two)
            let mut n = 0;
            let mut cut = String::new();
            for c in s.chars() {
                n += c.len_utf16();
                if n > 1400 {
                    break;
                }
                cut.push(c);
            }
            cut + "..."
        } else {
            s.to_string()
        }
    }
}

/// A property of an object (anything else has none).
fn get<'a>(o: Option<&'a Value>, name: &str) -> Option<&'a Value> {
    o?.as_object()?.get(name)
}

/// A property as text: a string's, a number's as written, else "".
fn str_(o: Option<&Value>, name: &str) -> String {
    match get(o, name) {
        Some(Value::String(s)) => s.clone(),
        Some(Value::Number(n)) => n.to_string(),
        _ => String::new(),
    }
}

/// A property as a whole number: a number's (a fraction cut off), a string's that reads as one, else 0.
fn num(o: Option<&Value>, name: &str) -> i64 {
    match get(o, name) {
        Some(Value::Number(n)) => n.as_i64().unwrap_or_else(|| n.as_f64().map(|f| f as i64).unwrap_or(0)),
        Some(Value::String(s)) => s.trim().parse::<i64>().unwrap_or(0),
        _ => 0,
    }
}
