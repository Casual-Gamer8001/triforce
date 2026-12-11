//! What the checks share (launcher/LogicTests/Harness.cs): test roots in the temp folder, a context whose test root is one, a
//! small HTTP server on 127.0.0.1, zips made in memory and mods made on disk.
#![allow(dead_code)]

use std::collections::HashMap;
use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream};
use std::ops::Deref;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};

use tf_logic::TriforceContext;

static N: AtomicUsize = AtomicUsize::new(0);

/// A fresh TRIFORCE_TEST_ROOT folder, taken away when dropped.
pub struct TempRoot(PathBuf);

impl Deref for TempRoot {
    type Target = Path;
    fn deref(&self) -> &Path {
        &self.0
    }
}

impl AsRef<Path> for TempRoot {
    fn as_ref(&self) -> &Path {
        &self.0
    }
}

impl Drop for TempRoot {
    fn drop(&mut self) {
        if std::env::var_os("TF_KEEP_TEST_ROOTS").is_none() {
            let _ = std::fs::remove_dir_all(&self.0);
        }
    }
}

impl TempRoot {
    /// The folder.
    pub fn path(&self) -> PathBuf {
        self.0.clone()
    }
}

/// A fresh test root under the temp folder: triforce-featuretests-&lt;pid&gt;\NN-name.
pub fn new_root(name: &str) -> TempRoot {
    let base = std::env::temp_dir().join(format!("triforce-featuretests-{}", std::process::id()));
    let n = N.fetch_add(1, Ordering::SeqCst) + 1;
    let root = base.join(format!("{n:02}-{name}"));
    let _ = std::fs::remove_dir_all(&root);
    std::fs::create_dir_all(&root).expect("a test root");
    // (the full path: the context reads the test root as one, and the checks compare paths with it)
    TempRoot(tf_logic::paths::full_path(&root).expect("a full path"))
}

/// A game folder in a test root of its own (both taken away when dropped).
pub struct GameFolder {
    _root: TempRoot,
    path: PathBuf,
}

impl Deref for GameFolder {
    type Target = Path;
    fn deref(&self) -> &Path {
        &self.path
    }
}

impl AsRef<Path> for GameFolder {
    fn as_ref(&self) -> &Path {
        &self.path
    }
}

/// A game folder (&lt;root&gt;\game) whose triforce_options.ini is content, written as Latin-1 (Tests.GameOptions.cs
/// NewGameFolder).
pub fn new_game_folder(name: &str, content: &str) -> GameFolder {
    let root = new_root(name);
    let game = root.join("game");
    std::fs::create_dir_all(&game).expect("the game folder");
    std::fs::write(game.join("triforce_options.ini"), latin1(content)).expect("the options file");
    GameFolder { _root: root, path: game }
}

/// A context whose test root is root, as if the launcher ran as &lt;root&gt;\Programs\Triforce\TriforceSetup.exe (so nothing is
/// written beside the test program itself); env: more of the environment as the context sees it.
pub fn ctx_with(root: &Path, env: &[(&str, Option<&str>)]) -> TriforceContext {
    let mut e: HashMap<String, Option<String>> = env.iter().map(|(k, v)| (k.to_string(), v.map(str::to_string))).collect();
    e.insert("TRIFORCE_TEST_ROOT".into(), Some(root.to_string_lossy().into_owned()));
    let me = root.join("Programs").join("Triforce").join(tf_logic::build_info::SETUP_ASSET);
    TriforceContext::create(Some(e), Some(&me))
}

/// A context whose test root is root.
pub fn ctx(root: &Path) -> TriforceContext {
    ctx_with(root, &[])
}

/// A file's text written as Latin-1 (each character one byte), as the C# checks' Encoding.Latin1 does.
pub fn latin1(text: &str) -> Vec<u8> {
    text.chars().map(|c| c as u32 as u8).collect()
}

/// A file's bytes as Latin-1 text.
pub fn from_latin1(b: &[u8]) -> String {
    b.iter().map(|&x| x as char).collect()
}

/// A file's text (UTF-8).
pub fn read(p: &Path) -> String {
    tf_logic::paths::read_text(p).unwrap_or_else(|e| panic!("{}: {e}", p.display()))
}

type Route = (Vec<u8>, String, u16);

struct ServerState {
    routes: Mutex<HashMap<String, Route>>,
    /// ((Triforce, 12-05) more header lines for a path's answers (GitHub's rate limit headers).
    headers: Mutex<HashMap<String, String>>,
    requests: AtomicUsize,
    seen: Mutex<Vec<String>>,
    stop: AtomicBool,
}

/// A small HTTP/1.1 server on 127.0.0.1 for the downloads: GET only, a strong ETag, Range ("bytes=N-") answered with 206 and
/// If-Range honoured, 404 for anything it does not have.
pub struct FakeServer {
    state: Arc<ServerState>,
    port: u16,
}

impl FakeServer {
    /// A server, listening.
    pub fn new() -> Self {
        let listener = TcpListener::bind("127.0.0.1:0").expect("a port");
        let port = listener.local_addr().expect("its address").port();
        let state = Arc::new(ServerState {
            routes: Mutex::new(HashMap::new()),
            headers: Mutex::new(HashMap::new()),
            requests: AtomicUsize::new(0),
            seen: Mutex::new(Vec::new()),
            stop: AtomicBool::new(false),
        });
        let st = state.clone();
        std::thread::spawn(move || {
            for c in listener.incoming() {
                if st.stop.load(Ordering::SeqCst) {
                    return;
                }
                let Ok(c) = c else { continue };
                let st = st.clone();
                std::thread::spawn(move || {
                    let _ = serve(&st, c);
                });
            }
        });
        Self { state, port }
    }

    /// Its address: http://127.0.0.1:&lt;port&gt;.
    pub fn url(&self) -> String {
        format!("http://127.0.0.1:{}", self.port)
    }

    /// A file it serves.
    pub fn add(&self, path: &str, body: &[u8]) {
        self.add_with(path, body, "application/octet-stream", 200);
    }

    /// A text it serves (JSON).
    pub fn add_text(&self, path: &str, text: &str) {
        self.add_with(path, text.as_bytes(), "application/json", 200);
    }

    /// An answer with its type and status.
    pub fn add_with(&self, path: &str, body: &[u8], kind: &str, status: u16) {
        self.state.routes.lock().unwrap().insert(path.to_string(), (body.to_vec(), kind.to_string(), status));
    }

    /// A header line more on a path's answers (each call adds one).
    pub fn header(&self, path: &str, name: &str, value: &str) {
        self.state.headers.lock().unwrap().entry(path.to_string()).or_default().push_str(&format!("{name}: {value}\r\n"));
    }

    /// How many requests it had.
    pub fn requests(&self) -> usize {
        self.state.requests.load(Ordering::SeqCst)
    }

    /// The paths it was asked for.
    pub fn seen(&self) -> Vec<String> {
        self.state.seen.lock().unwrap().clone()
    }
}

impl Drop for FakeServer {
    fn drop(&mut self) {
        self.state.stop.store(true, Ordering::SeqCst);
        let _ = TcpStream::connect(("127.0.0.1", self.port));
    }
}

fn serve(st: &ServerState, mut c: TcpStream) -> std::io::Result<()> {
    let mut head = Vec::new();
    let mut b = [0u8; 1];
    while !head.ends_with(b"\r\n\r\n") {
        if c.read(&mut b)? == 0 {
            return Ok(());
        }
        head.push(b[0]);
    }
    let head = String::from_utf8_lossy(&head).into_owned();
    let lines: Vec<&str> = head.split("\r\n").collect();
    let path = lines[0].split(' ').nth(1).unwrap_or("/").to_string();
    st.requests.fetch_add(1, Ordering::SeqCst);
    st.seen.lock().unwrap().push(path.clone());
    let mut from: i64 = -1;
    let mut if_range: Option<String> = None;
    for l in &lines[1..] {
        let low = l.to_ascii_lowercase();
        if low.starts_with("range: bytes=") {
            from = l[13..].trim_end_matches('-').parse().unwrap_or(-1);
        }
        if low.starts_with("if-range: ") {
            if_range = Some(l[10..].to_string());
        }
    }
    let r = st.routes.lock().unwrap().get(&path).cloned();
    let more = st.headers.lock().unwrap().get(&path).cloned().unwrap_or_default();
    let (full, kind, mut status) = r.unwrap_or_else(|| (b"not found".to_vec(), "text/plain".into(), 404));
    let etag = format!("\"v{}\"", full.len());
    let mut body = full.clone();
    let mut extra = format!("ETag: {etag}\r\n{more}");
    if from > 0 && status == 200 && if_range.as_deref().is_none_or(|i| i == etag) {
        if from as usize >= full.len() {
            status = 416;
            body.clear();
        } else {
            extra += &format!("Content-Range: bytes {from}-{}/{}\r\n", full.len() - 1, full.len());
            body = full[from as usize..].to_vec();
            status = 206;
        }
    }
    let text = match status {
        200 => "OK",
        206 => "Partial Content",
        404 => "Not Found",
        416 => "Range Not Satisfiable",
        _ => "Status",
    };
    let header = format!(
        "HTTP/1.1 {status} {text}\r\nContent-Type: {kind}\r\nContent-Length: {}\r\n{extra}Connection: close\r\n\r\n",
        body.len()
    );
    c.write_all(header.as_bytes())?;
    c.write_all(&body)?;
    c.flush()
}

/// A zip made in memory: (name, bytes) entries, deflated.
pub fn zip_bytes(entries: &[(&str, &[u8])]) -> Vec<u8> {
    let mut w = zip::ZipWriter::new(std::io::Cursor::new(Vec::new()));
    let o = zip::write::SimpleFileOptions::default().compression_method(zip::CompressionMethod::Deflated);
    for (name, data) in entries {
        w.start_file(*name, o).expect("an entry");
        w.write_all(data).expect("its bytes");
    }
    w.finish().expect("the zip").into_inner()
}

/// A zip of texts.
pub fn zip_texts(entries: &[(&str, &str)]) -> Vec<u8> {
    let e: Vec<(&str, &[u8])> = entries.iter().map(|(n, t)| (*n, t.as_bytes())).collect();
    zip_bytes(&e)
}

/// A mod folder in a mods folder, with its files (relative paths, "/" between folders).
pub fn make_mod(mods: &Path, folder: &str, files: &[(&str, &str)]) -> PathBuf {
    let dir = mods.join(folder);
    for (rel, text) in files {
        let p = dir.join(rel);
        std::fs::create_dir_all(p.parent().expect("a folder")).expect("its folder");
        std::fs::write(&p, text).expect("a file");
    }
    std::fs::create_dir_all(&dir).expect("the mod's folder");
    dir
}

/// This crate's repository: the folder above launcher-rs.
pub fn repo() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("..").join("..").join("..")
}
