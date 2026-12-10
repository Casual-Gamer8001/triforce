//! Ports `launcher/Logic/Guard/Download.cs`: a file fetched over HTTP into place through <file>.part, and checked before it is
//! used (old Guard.cs Download).
//!
//! A download that was cut off (the connection, Cancel, the launcher closed) leaves its part file, and the next one goes on from
//! it with a Range request where the server answers those; a server that does not sends the whole file, and the part is written
//! over. A part is gone on from only as a part of the same file: <file>.part.of beside it names the address and the size it
//! was begun for and the server's mark for the file it sent (its ETag, else its date), which goes back with the request
//! (If-Range), so a file published again under the same address comes whole and is never joined to the beginning of the one
//! before. A part without that note, or from a server that marks its files in neither way, is fetched anew.
//!
//! The file gets its name only once it has the size the release lists (else the one the server names), and a server that names
//! another size than the release's is not believed before its first byte.
//!
//! The HTTP calls block (ureq); each runs on a thread of its own and is waited for here, so that Cancel and a server gone
//! silent are heard at once: a call or a read that waits on the network is left waiting, and its connection closed behind it.

use std::fmt;
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::sync::mpsc::{self, Receiver, RecvTimeoutError};
use std::time::{Duration, Instant};

use anyhow::{bail, Result};
use ureq::http::Response;
use ureq::Body;

use crate::build_info;
use crate::cancel::{Cancel, Cancelled};
use crate::guard::space::{CutOff, NoRoom};
use crate::paths;
use crate::triforce_context::TriforceContext;

/// How far a download is: 0..1 (0 while the size is unknown), the bytes there, the whole size (0 unknown).
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct DownloadProgress {
    /// 0..1.
    pub fraction: f64,
    /// The bytes there.
    pub bytes: i64,
    /// The whole size (0: unknown).
    pub total: i64,
}

/// HttpRequestException: the server could not be reached (status None), or answered with a status that is not a success.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct HttpRequestError {
    /// The status the server answered with; None when there was no answer.
    pub status: Option<u16>,
    /// What went wrong.
    pub message: String,
}

impl fmt::Display for HttpRequestError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.message)
    }
}
impl std::error::Error for HttpRequestError {}

impl HttpRequestError {
    /// A network failure (no answer).
    pub fn network(e: &ureq::Error) -> Self {
        Self { status: None, message: e.to_string() }
    }
}

/// EnsureSuccessStatusCode: Err(HttpRequestError) for a status outside 200..299.
pub fn ensure_success<B>(response: &Response<B>) -> Result<()> {
    let s = response.status();
    if s.is_success() {
        return Ok(());
    }
    Err(HttpRequestError {
        status: Some(s.as_u16()),
        message: format!("Response status code does not indicate success: {} ({}).", s.as_u16(), s.canonical_reason().unwrap_or("")),
    }
    .into())
}

/// The agent every release request goes through: no overall timeout (a 300 MB download takes what it takes; the release check
/// has its own 20 s), the launcher's User-Agent, statuses given back as they are (old Shell.cs Http); (Triforce) through the
/// system's proxy ([`system_proxy`]).
pub fn create_http() -> ureq::Agent {
    ureq::Agent::config_builder()
        .http_status_as_error(false)
        .user_agent(build_info::user_agent())
        .timeout_global(None)
        .proxy(system_proxy())
        .build()
        .into()
}

/// (Triforce) The proxy every download of the launcher's goes through (this file's agent and the Mods page's): one the
/// environment names (`ALL_PROXY`, `HTTPS_PROXY`, `HTTP_PROXY`, with `NO_PROXY`), as ureq reads it; else on Windows the
/// user's own proxy setting (Settings, Network, Proxy: the Internet Settings' `ProxyEnable`, `ProxyServer`,
/// `ProxyOverride`), which ureq does not read. A player who reaches GitHub only through a system proxy (common where GitHub
/// is blocked) could not download the tools, an update, a mod or a texture pack. (The game's build downloads its upscalers'
/// files with Python's urllib, which reads that setting itself.) A setup script (PAC) is not read: direct, as before. Read
/// once; None: direct.
pub fn system_proxy() -> Option<ureq::Proxy> {
    static PROXY: std::sync::OnceLock<Option<ureq::Proxy>> = std::sync::OnceLock::new();
    PROXY.get_or_init(|| ureq::Proxy::try_from_env().or_else(windows_setting)).clone()
}

#[cfg(windows)]
fn windows_setting() -> Option<ureq::Proxy> {
    use crate::platform::settings::reg::{read_dword, read_string, Root};
    const KEY: &str = r"Software\Microsoft\Windows\CurrentVersion\Internet Settings";
    let server = read_string(Root::CurrentUser, KEY, "ProxyServer");
    let proxy = windows_https_proxy(read_dword(Root::CurrentUser, KEY, "ProxyEnable"), server.as_deref())?;
    proxy_with_bypass(&proxy, read_string(Root::CurrentUser, KEY, "ProxyOverride").as_deref())
}

#[cfg(not(windows))]
fn windows_setting() -> Option<ureq::Proxy> {
    None
}

/// (Triforce) The proxy Windows' setting gives an HTTPS request (every download the launcher makes is one): `enable`
/// (`ProxyEnable`, 1 when on); `server` (`ProxyServer`: one `host:port` for every scheme, or per scheme,
/// `http=...;https=...;socks=...`: the https one). One for http alone leaves HTTPS direct, as Windows does; a SOCKS one too
/// here (Windows would use it for HTTPS, but this launcher's HTTP client speaks no SOCKS: direct, as before). None: direct.
pub fn windows_https_proxy(enable: Option<u32>, server: Option<&str>) -> Option<String> {
    let (Some(1), Some(server)) = (enable, server.map(str::trim)) else { return None };
    let per: Vec<(&str, &str)> = server
        .split(';')
        .filter_map(|p| p.split_once('='))
        .map(|(k, v)| (k.trim(), v.trim()))
        .filter(|(_, v)| !v.is_empty())
        .collect();
    if per.is_empty() {
        return Some(server.to_string()).filter(|s| !s.is_empty() && !s.contains(';') && !s.contains('='));
    }
    per.iter().find(|(k, _)| k.eq_ignore_ascii_case("https")).map(|(_, v)| v.to_string())
}

/// (Triforce) `ProxyOverride`'s rules (`;`-separated: a host, `*` for any characters, `<local>` for a name with no dot) as
/// ureq's NO_PROXY expressions, matched by the host: a host as it is, `*.example.com` or `*example.com` (a host ending so),
/// `10.*` (beginning so), `*` (every host). A rule with a `*` elsewhere, and `<local>`, have none: those hosts go through the
/// proxy (the launcher's are public names with dots)
pub fn bypass_rules(bypass: Option<&str>) -> Vec<String> {
    bypass
        .unwrap_or("")
        .split(';')
        .map(|r| r.trim().to_ascii_lowercase())
        .filter(|r| {
            let inner = r.trim_start_matches('*').trim_end_matches('*');
            !r.is_empty() && r != "<local>" && !inner.contains('*') && !(r.starts_with('*') && r.ends_with('*') && r.len() > 1)
        })
        .collect()
}

/// The proxy at `server` (`host:port`, with a scheme or not), its bypass rules ([`bypass_rules`]) not sent through it.
fn proxy_with_bypass(server: &str, bypass: Option<&str>) -> Option<ureq::Proxy> {
    let uri = if server.contains("://") { server.to_string() } else { format!("http://{server}") };
    let p = ureq::Proxy::new(&uri).ok()?;
    if !matches!(p.protocol(), ureq::ProxyProtocol::Http | ureq::ProxyProtocol::Https) {
        return None; // (no SOCKS here: see windows_https_proxy)
    }
    let mut b = ureq::Proxy::builder(p.protocol()).host(p.host()).port(p.port());
    if let Some(user) = p.username() {
        b = b.username(user);
    }
    if let Some(password) = p.password() {
        b = b.password(password);
    }
    for rule in bypass_rules(bypass) {
        b = b.no_proxy(&rule);
    }
    b.build().ok()
}

enum Waited<T> {
    Got(T),
    Stalled,
    Cancelled,
}

/// A value from a worker thread, waited for at most `stall` (None: as long as it takes), Cancel heard every 50 ms.
fn wait<T>(rx: &Receiver<T>, stall: Option<Duration>, cancel: &Cancel) -> Waited<T> {
    let until = stall.map(|s| Instant::now() + s);
    loop {
        if cancel.is_cancelled() {
            return Waited::Cancelled;
        }
        let step = match until {
            Some(u) => {
                let now = Instant::now();
                if now >= u {
                    return Waited::Stalled;
                }
                (u - now).min(Duration::from_millis(50))
            }
            None => Duration::from_millis(50),
        };
        match rx.recv_timeout(step) {
            Ok(v) => return Waited::Got(v),
            Err(RecvTimeoutError::Timeout) => {}
            Err(RecvTimeoutError::Disconnected) => return Waited::Stalled,
        }
    }
}

/// A GET on a thread of its own: its answer (any status), Err(Cancelled) on Cancel, Err(HttpRequestError) when the server
/// cannot be reached or does not answer within `timeout` (HttpClient.Timeout's words then).
pub fn get(http: &ureq::Agent, url: &str, headers: &[(&str, &str)], cancel: &Cancel, timeout: Option<Duration>) -> Result<Response<Body>> {
    let mut req = http.get(url);
    for (k, v) in headers {
        req = req.header(*k, *v);
    }
    let (tx, rx) = mpsc::channel();
    std::thread::spawn(move || {
        let _ = tx.send(req.call());
    });
    match wait(&rx, timeout, cancel) {
        Waited::Got(Ok(r)) => Ok(r),
        Waited::Got(Err(e)) => Err(HttpRequestError::network(&e).into()),
        Waited::Cancelled => Err(Cancelled.into()),
        Waited::Stalled => Err(HttpRequestError {
            status: None,
            message: format!(
                "The request was canceled due to the configured HttpClient.Timeout of {} seconds elapsing.",
                timeout.map(|t| t.as_secs()).unwrap_or(0)
            ),
        }
        .into()),
    }
}

/// ((Triforce, 11-26) A text answer (JSON) read whole, but no more than max bytes once unpacked: a compressed answer of a few
/// KB could unpack to gigabytes. UTF-8, as the JSON answers are.
/// ((Triforce, 12-06) The body is read on a thread of its own and waited for with Cancel heard, as the C#'s token covers the
/// read too: a server that sends its headers and then nothing no longer holds the caller (the release check's and OOTRR's
/// 20 s, Stop). The thread ends with the connection.)
pub fn text(response: Response<Body>, max: usize, cancel: &Cancel) -> Result<String> {
    if let Some(n) = header(&response, "Content-Length").and_then(|v| v.trim().parse::<u64>().ok()) {
        if n > max as u64 {
            bail!("The server's answer is {} bytes, more than the {} it can be.", n, max);
        }
    }
    let (tx, rx) = mpsc::channel();
    let stop = cancel.clone();
    std::thread::spawn(move || {
        let _ = tx.send(read_capped(response, max, &stop));
    });
    match wait(&rx, None, cancel) {
        Waited::Got(r) => r,
        Waited::Cancelled => Err(Cancelled.into()),
        Waited::Stalled => bail!("The server's answer could not be read."),
    }
}

fn read_capped(response: Response<Body>, max: usize, cancel: &Cancel) -> Result<String> {
    let mut reader = response.into_body().into_reader();
    let mut all = Vec::new();
    let mut buffer = vec![0u8; 81920];
    loop {
        cancel.check()?;
        let n = reader.read(&mut buffer)?;
        if n == 0 {
            break;
        }
        all.extend_from_slice(&buffer[..n]);
        if all.len() > max {
            bail!("The server's answer is more than the {} bytes it can be.", max);
        }
    }
    Ok(String::from_utf8_lossy(&all).into_owned())
}

/// A header of an answer, as text.
pub fn header<B>(response: &Response<B>, name: &str) -> Option<String> {
    response.headers().get(name).and_then(|v| v.to_str().ok()).map(str::to_string)
}

/// Content-Range: (from, length) with from None for "bytes */n" and length None for ".../*".
fn content_range<B>(response: &Response<B>) -> Option<(Option<i64>, Option<i64>)> {
    let v = header(response, "Content-Range")?;
    let rest = v.trim().strip_prefix("bytes")?.trim_start();
    let (range, length) = rest.split_once('/')?;
    let length = if length.trim() == "*" { None } else { Some(length.trim().parse::<i64>().ok()?) };
    let from = if range.trim() == "*" { None } else { Some(range.split_once('-')?.0.trim().parse::<i64>().ok()?) };
    Some((from, length))
}

/// The server's mark for the file it sends, to hand back with If-Range: a strong ETag, else the date it was last changed.
fn mark<B>(response: &Response<B>) -> String {
    if let Some(tag) = header(response, "ETag") {
        let t = tag.trim();
        if t.len() >= 2 && t.starts_with('"') && t.ends_with('"') {
            return t.to_string();
        }
    }
    if let Some(d) = header(response, "Last-Modified") {
        if let Some(r) = http_date(&d) {
            return r;
        }
    }
    String::new()
}

/// A date as HTTP writes it, in the "r" form (ddd, dd MMM yyyy HH:mm:ss GMT); None when it is no date.
fn http_date(s: &str) -> Option<String> {
    let d = chrono::DateTime::parse_from_rfc2822(s.trim()).ok()?;
    Some(d.with_timezone(&chrono::Utc).format("%a, %d %b %Y %H:%M:%S GMT").to_string())
}

/// RangeConditionHeaderValue.TryParse: an entity tag or a date, in its written form; None for anything else.
fn range_condition(s: &str) -> Option<String> {
    let t = s.trim();
    let tag = t.strip_prefix("W/").unwrap_or(t);
    if tag.len() >= 2 && tag.starts_with('"') && tag.ends_with('"') && !tag[1..tag.len() - 1].contains('"') {
        return Some(t.to_string());
    }
    http_date(t)
}

fn mb(bytes: i64) -> String {
    (bytes >> 20).to_string()
}

fn remove(file: &Path) {
    let _ = std::fs::remove_file(file);
}

fn plus(p: &Path, s: &str) -> PathBuf {
    let mut o = p.as_os_str().to_os_string();
    o.push(s);
    PathBuf::from(o)
}

/// Fetches files into place.
pub struct Downloader {
    ctx: TriforceContext,
    /// How long the server may send nothing before the download is given up (its part stays to be gone on from).
    pub stall: Duration,
}

impl Downloader {
    /// A downloader of a context (its test root, its free space, its platform's disk-full test).
    pub fn new(ctx: &TriforceContext) -> Self {
        Self { ctx: ctx.clone(), stall: Duration::from_secs(60) }
    }

    /// url to file, with progress. size is what the release lists for it, 0 when it lists none. most: when size is 0, the
    /// most the file may be (0: no limit); a server that offers or sends more is refused and nothing is kept. Only https.
    #[allow(clippy::too_many_arguments)]
    pub fn to_file(
        &self,
        http: &ureq::Agent,
        url: &str,
        file: &Path,
        size: i64,
        progress: Option<&dyn Fn(DownloadProgress)>,
        cancel: &Cancel,
        most: i64,
    ) -> Result<()> {
        let name = paths::file_name(file);
        // ((Triforce, 11-26) an address from a release feed or GameBanana's answer that is not https is not fetched: only the size
        // was checked after it, which anyone on the way could match. A test's own server (http://127.0.0.1) in test runs only)
        if !paths::starts_with_ignore_case(url, "https://") && !(self.ctx.test_root().is_some() && url.starts_with("http://127.0.0.1")) {
            bail!("Not downloaded: {} is offered over an address that is not https ({}).", name, url);
        }
        let part = plus(file, ".part");
        let note = plus(&part, ".of");
        let mut have: i64 = 0;
        let mut same: Option<String> = None;
        let forget = || {
            remove(&part);
            remove(&note);
        };
        let say = |f: f64, b: i64, t: i64| {
            if let Some(p) = progress {
                p(DownloadProgress { fraction: f, bytes: b, total: t });
            }
        };
        if let Some(dir) = paths::parent(&paths::full_path(file)?) {
            std::fs::create_dir_all(dir)?;
        }
        if part.is_file() {
            // (what the part is a part of: only the same address, size and mark are gone on from, and never a part as long as the file)
            let of = paths::read_lines(&note).unwrap_or_default();
            let length = std::fs::metadata(&part).map(|m| m.len() as i64).unwrap_or(0);
            let cond = of.get(2).and_then(|m| range_condition(m));
            if of.len() >= 3 && of[0] == url && of[1] == size.to_string() && cond.is_some() && length > 0 && (size <= 0 || length < size) {
                have = length;
                same = cond;
            } else {
                forget();
            }
        }

        let stall_secs = self.stall.as_secs();
        let mut again = false;
        loop {
            let mut headers: Vec<(&str, String)> = vec![("Accept-Encoding", "identity".into())];
            if have > 0 {
                headers.push(("Range", format!("bytes={have}-")));
                if let Some(s) = &same {
                    headers.push(("If-Range", s.clone()));
                }
            }
            let mut req = http.get(url);
            for (k, v) in &headers {
                req = req.header(*k, v.as_str());
            }
            let (tx, rx) = mpsc::channel();
            std::thread::spawn(move || {
                let _ = tx.send(req.call());
            });
            let response = match wait(&rx, Some(self.stall), cancel) {
                Waited::Got(Ok(r)) => r,
                Waited::Got(Err(e)) => return Err(HttpRequestError::network(&e).into()),
                Waited::Cancelled => return Err(Cancelled.into()),
                Waited::Stalled => {
                    return Err(CutOff(format!("The server did not answer for {stall_secs} seconds about {name}. Try again.")).into());
                }
            };
            let status = response.status().as_u16();
            let range = if status == 206 { content_range(&response) } else { None };
            let range_ok = matches!(range, Some((Some(from), _)) if from == have);
            // (416: the part is no part of what the server has now. A range other than the one asked for: not to be joined on.
            // Either way the whole file is asked for, once)
            if have > 0 && !again && (status == 416 || status == 206 && !range_ok) {
                forget();
                have = 0;
                again = true;
                continue;
            }
            ensure_success(&response)?;
            if status == 206 && (have == 0 || !range_ok) {
                bail!("The server sent a piece of {} that was not asked for.", name);
            }
            // (200 to a request for the rest: the server knows no ranges, or the file is another one now. The whole file comes)
            if status != 206 {
                have = 0;
            }

            // the whole file's size: the release's, which the server must not contradict; else the server's
            let length = header(&response, "Content-Length").and_then(|v| v.trim().parse::<i64>().ok());
            let told = if have > 0 { range.and_then(|r| r.1).or(length.map(|l| have + l)) } else { length };
            if size > 0 {
                if let Some(other) = told {
                    if other != size {
                        forget();
                        bail!("The server offers {} bytes as {}, and the release lists {}. Nothing was downloaded.", other, name, size);
                    }
                }
            }
            if size <= 0 && most > 0 {
                if let Some(offered) = told {
                    if offered > most {
                        forget();
                        bail!("The server offers {} MB as {}, more than the {} MB it can be. Nothing was downloaded.", mb(offered), name, mb(most));
                    }
                }
            }
            let total = if size > 0 { size } else { told.unwrap_or(0) };
            if total > 0 {
                if let Some(none) = self.ctx.space_problem(&name, total - have, file) {
                    return Err(NoRoom(none).into());
                }
            }
            if have == 0 {
                remove(&part);
                let _ = paths::write_lines(&note, &[url.to_string(), size.to_string(), mark(&response)]);
            }
            let frac = |have: i64| if total > 0 { (have as f64 / total as f64).min(1.0) } else { 0.0 };
            say(frac(have), have, total);

            // (the body read on a thread of its own, a piece at a time: what waits here hears Cancel and a silent server)
            let (ctx_tx, crx) = mpsc::sync_channel::<std::io::Result<Vec<u8>>>(4);
            let body = response.into_body();
            std::thread::spawn(move || {
                let mut reader = body.into_reader();
                loop {
                    let mut buf = vec![0u8; 1 << 20];
                    match reader.read(&mut buf) {
                        Ok(n) => {
                            buf.truncate(n);
                            let end = n == 0;
                            if ctx_tx.send(Ok(buf)).is_err() || end {
                                break;
                            }
                        }
                        Err(e) => {
                            let _ = ctx_tx.send(Err(e));
                            break;
                        }
                    }
                }
            });
            let mut too_much = false;
            {
                let mut to = std::fs::OpenOptions::new();
                if have > 0 {
                    to.append(true).create(true);
                } else {
                    to.write(true).create(true).truncate(true);
                }
                let mut to = to.open(&part)?;
                let mut shown: Option<Instant> = None;
                let r: Result<()> = (|| {
                    loop {
                        let n = match wait(&crx, Some(self.stall), cancel) {
                            Waited::Got(Ok(chunk)) => {
                                if chunk.is_empty() {
                                    return Ok(());
                                }
                                to.write_all(&chunk)?;
                                chunk.len() as i64
                            }
                            Waited::Got(Err(e)) => return Err(e.into()),
                            Waited::Cancelled => return Err(Cancelled.into()),
                            Waited::Stalled => return Err(StalledRead.into()),
                        };
                        have += n;
                        // (a server that sends more than the file would fill the disk)
                        if total > 0 && have > total || size <= 0 && most > 0 && have > most {
                            too_much = true;
                            return Ok(());
                        }
                        if shown.is_none_or(|s| s.elapsed() > Duration::from_millis(150)) {
                            shown = Some(Instant::now());
                            say(frac(have), have, total);
                        }
                    }
                })();
                if let Err(e) = r {
                    if cancel.is_cancelled() {
                        return Err(Cancelled.into());
                    }
                    let of = if total > 0 { format!(" of {}", mb(total)) } else { String::new() };
                    if e.downcast_ref::<StalledRead>().is_some() {
                        return Err(CutOff(format!(
                            "The download of {} stopped after {}{} MB: nothing more came for {} seconds. Try again: it goes on from there.",
                            name,
                            mb(have),
                            of,
                            stall_secs
                        ))
                        .into());
                    }
                    if self.ctx.platform().is_disk_full(&e) {
                        return Err(e);
                    }
                    return Err(WithInner {
                        outer: CutOff(format!("The download of {} was cut off after {}{} MB. Try again: it goes on from there.", name, mb(have), of)),
                        inner: e,
                    }
                    .into());
                }
            }
            if too_much {
                forget();
                bail!("The server sent more than the {} bytes of {}. Nothing of it was kept.", if total > 0 { total } else { most }, name);
            }
            if total > 0 && have < total {
                return Err(CutOff(format!(
                    "The download of {} ended early, after {} of {} MB. Try again: it goes on from there.",
                    name,
                    mb(have),
                    mb(total)
                ))
                .into());
            }
            break;
        }

        // (before it is used: what is on the disk is what was counted)
        let there = std::fs::metadata(&part).map(|m| m.len() as i64).unwrap_or(-1);
        if there != have {
            forget();
            bail!("{} is {} bytes on the disk where {} were downloaded. Nothing of it was kept.", name, there, have);
        }
        if file.is_file() {
            std::fs::remove_file(file)?;
        }
        std::fs::rename(&part, file)?;
        remove(&note);
        say(1.0, have, have);
        Ok(())
    }
}

/// The silent server's mark inside a read (turned into CutOff's sentence).
#[derive(Debug)]
struct StalledRead;
impl fmt::Display for StalledRead {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str("nothing more came")
    }
}
impl std::error::Error for StalledRead {}

/// A CutOff with its inner error (the C#'s `new CutOffException(message, inner)`): shown as its own message, the inner one
/// kept in the chain for is_disk_full and the log.
#[derive(Debug)]
pub struct WithInner {
    /// The CutOff.
    pub outer: CutOff,
    inner: anyhow::Error,
}
impl fmt::Display for WithInner {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        fmt::Display::fmt(&self.outer, f)
    }
}
impl std::error::Error for WithInner {
    fn source(&self) -> Option<&(dyn std::error::Error + 'static)> {
        Some(self.inner.as_ref())
    }
}

/// Is this error a CutOff (alone, or with an inner error)?
pub fn is_cut_off(e: &anyhow::Error) -> bool {
    e.downcast_ref::<CutOff>().is_some() || e.downcast_ref::<WithInner>().is_some()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn conditions() {
        assert_eq!(range_condition("\"v12\""), Some("\"v12\"".into()));
        assert_eq!(range_condition(""), None);
        assert_eq!(range_condition("Wed, 21 Oct 2015 07:28:00 GMT"), Some("Wed, 21 Oct 2015 07:28:00 GMT".into()));
        assert_eq!(range_condition("soon"), None);
    }

    #[test]
    fn windows_proxy_setting_as_windows_applies_it_to_https() {
        let w = |e: u32, s: &str| windows_https_proxy(Some(e), Some(s));
        // (off, or nothing named: direct)
        assert_eq!(w(0, "127.0.0.1:7890"), None);
        assert_eq!(windows_https_proxy(Some(1), None), None);
        assert_eq!(windows_https_proxy(None, Some("127.0.0.1:7890")), None);
        assert_eq!(w(1, ""), None);
        // (one for every scheme, as most proxy programs set it)
        assert_eq!(w(1, "127.0.0.1:7890").as_deref(), Some("127.0.0.1:7890"));
        // (per scheme: https; http alone, SOCKS (none here) or another scheme leave HTTPS direct)
        assert_eq!(w(1, "http=10.0.0.1:80;https=10.0.0.2:443").as_deref(), Some("10.0.0.2:443"));
        assert_eq!(w(1, "HTTP=10.0.0.1:80;HTTPS=10.0.0.2:443").as_deref(), Some("10.0.0.2:443"));
        assert_eq!(w(1, "http=10.0.0.1:80;socks=10.0.0.3:1080"), None);
        assert_eq!(w(1, "http=10.0.0.1:80"), None);
        assert_eq!(w(1, "ftp=a:1"), None);
    }

    #[test]
    fn windows_bypass_rules_as_the_hosts_they_match() {
        let p = proxy_with_bypass("127.0.0.1:7890", Some("localhost; GitHub.com;*.githubusercontent.com;10.*;<local>;a*b.com"))
            .expect("a proxy");
        assert_eq!((p.host(), p.port()), ("127.0.0.1", 7890));
        let skipped = |host: &str| p.is_no_proxy(&format!("https://{host}/x").parse::<ureq::http::Uri>().unwrap());
        assert!(skipped("localhost") && skipped("github.com") && skipped("GITHUB.COM"));
        assert!(skipped("raw.githubusercontent.com"));
        assert!(!skipped("githubusercontent.com.evil"));
        assert!(skipped("10.1.2.3") && !skipped("110.1.2.3"));
        assert!(!skipped("objects.githubusercontent.com.example"));
        assert!(!skipped("gamebanana.com"), "a host no rule names goes through the proxy");
        assert_eq!(bypass_rules(Some("<local>;a*b.com;*mid*;*")), vec!["*".to_string()], "no expression for these but *");
        assert!(proxy_with_bypass("socks://10.0.0.3:1080", None).is_none(), "no SOCKS here");
        let user = proxy_with_bypass("http://me:pw@proxy.lan:3128", None).expect("a proxy");
        assert_eq!((user.host(), user.port(), user.username(), user.password()), ("proxy.lan", 3128, Some("me"), Some("pw")));
    }
}
