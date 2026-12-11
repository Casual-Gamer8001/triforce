//! Ports `launcher/LogicTests/Harness.cs`: the checks' helpers, a test root per check, a small HTTP server on 127.0.0.1, and
//! the fakes this program plays when a check starts it as another program (make_game.py, the game, a new launcher).

use std::collections::HashMap;
use std::fmt::Debug;
use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;

use anyhow::{anyhow, Result};
use tf_logic::build_info;
use tf_logic::TriforceContext;

/// A check that failed: its words.
#[derive(Debug)]
pub struct TestFailed(pub String);
impl std::fmt::Display for TestFailed {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.0)
    }
}
impl std::error::Error for TestFailed {}

pub fn check(ok: bool, what: impl AsRef<str>) -> Result<()> {
    if ok {
        Ok(())
    } else {
        Err(TestFailed(what.as_ref().to_string()).into())
    }
}

pub fn equal<T: PartialEq + Debug>(expected: T, actual: T, what: impl AsRef<str>) -> Result<()> {
    if expected == actual {
        Ok(())
    } else {
        Err(TestFailed(format!("{}: expected [{:?}], got [{:?}]", what.as_ref(), expected, actual)).into())
    }
}

/// The error of a step that had to fail, as the error type it had to fail with.
pub fn throws<E, T>(r: Result<T>, what: impl AsRef<str>) -> Result<E>
where
    E: std::error::Error + Send + Sync + 'static,
{
    match r {
        Ok(_) => Err(TestFailed(format!("{}: did not throw {}", what.as_ref(), std::any::type_name::<E>())).into()),
        Err(e) => e.downcast::<E>().map_err(|e| TestFailed(format!("{}: threw ({e:#}) instead of {}", what.as_ref(), std::any::type_name::<E>())).into()),
    }
}

/// The error of a step that had to fail, of any type (C#'s InvalidOperationException, IOException, ArgumentException).
pub fn throws_any<T>(r: Result<T>, what: impl AsRef<str>) -> Result<anyhow::Error> {
    match r {
        Ok(_) => Err(TestFailed(format!("{}: did not throw", what.as_ref())).into()),
        Err(e) => Ok(e),
    }
}

/// The folder every check's own folder is in (this process's).
pub fn base() -> PathBuf {
    std::env::temp_dir().join(format!("triforce-logictests-rs-{}", std::process::id()))
}

static N: AtomicUsize = AtomicUsize::new(0);

/// A fresh TRIFORCE_TEST_ROOT folder.
pub fn new_root(name: &str) -> PathBuf {
    let n = N.fetch_add(1, Ordering::SeqCst) + 1;
    let root = base().join(format!("{n:02}-{name}"));
    std::fs::create_dir_all(&root).expect("a test root");
    root
}

pub fn clean_up() {
    let _ = std::fs::remove_dir_all(base());
}

/// A context whose test root is root, as if the launcher ran as <root>\Programs\Triforce\TriforceSetup.exe (so nothing is
/// written beside the test program itself).
pub fn ctx(root: &Path) -> TriforceContext {
    ctx_with(root, None, &[])
}

/// ctx with its own executable and more of the environment.
pub fn ctx_with(root: &Path, self_path: Option<&Path>, env: &[(&str, &str)]) -> TriforceContext {
    let mut e: HashMap<String, Option<String>> = env.iter().map(|(k, v)| (k.to_string(), Some(v.to_string()))).collect();
    e.insert("TRIFORCE_TEST_ROOT".into(), Some(root.to_string_lossy().into_owned()));
    let me = self_path.map(Path::to_path_buf).unwrap_or_else(|| root.join("Programs").join("Triforce").join(build_info::SETUP_ASSET));
    TriforceContext::create(Some(e), Some(&me))
}

/// This test program copied where a fake python or a fake new launcher must run; exe_name names the copy.
pub fn copy_self(folder: &Path, exe_name: &str) {
    std::fs::create_dir_all(folder).expect("folder");
    let me = std::env::current_exe().expect("this program");
    std::fs::copy(&me, folder.join(exe_name)).expect("a copy of this program");
}

/// This program's bytes: served as the new TriforceSetup.exe.
pub fn self_bytes() -> Vec<u8> {
    std::fs::read(std::env::current_exe().expect("this program")).expect("its bytes")
}

pub fn write(path: &Path, text: &str) {
    if let Some(p) = path.parent() {
        std::fs::create_dir_all(p).expect("folder");
    }
    std::fs::write(path, text).expect("written");
}

pub fn read(path: &Path) -> String {
    std::fs::read_to_string(path).unwrap_or_default()
}

/// A save folder as the game writes one: option.sav, account.sav and slot_0N\progress.sav + caption.sav.
pub fn make_save(dir: &Path, marker: &str, slots: usize) {
    write(&dir.join("option.sav"), marker);
    write(&dir.join("account.sav"), marker);
    for i in 0..slots {
        write(&dir.join(format!("slot_0{i}")).join("progress.sav"), &format!("{marker}{i}"));
        write(&dir.join(format!("slot_0{i}")).join("caption.sav"), &format!("{marker}{i}"));
    }
}

pub fn s(p: &Path) -> String {
    p.to_string_lossy().into_owned()
}

// ---- a zip made in the test ----

/// A zip of (name, text) entries (a name ending in / is a folder).
pub fn zip(files: &[(&str, &str)]) -> Vec<u8> {
    let mut w = zip::ZipWriter::new(std::io::Cursor::new(Vec::new()));
    let o: zip::write::SimpleFileOptions = zip::write::SimpleFileOptions::default();
    for (name, text) in files {
        if name.ends_with('/') {
            w.add_directory(*name, o).expect("folder entry");
        } else {
            w.start_file(*name, o).expect("entry");
            w.write_all(text.as_bytes()).expect("its bytes");
        }
    }
    w.finish().expect("zip").into_inner()
}

// ---- FakeServer ----

type Route = (Vec<u8>, String, u16);

/// A small HTTP/1.1 server on 127.0.0.1 for the release check and the downloads: GET only, a strong ETag, Range ("bytes=N-")
/// answered with 206 and If-Range honoured, 404 for anything it does not have.
pub struct FakeServer {
    port: u16,
    routes: Arc<Mutex<HashMap<String, Route>>>,
    requests: Arc<AtomicUsize>,
    stop: Arc<AtomicBool>,
}

impl FakeServer {
    pub fn new() -> FakeServer {
        let listener = TcpListener::bind("127.0.0.1:0").expect("a port on 127.0.0.1");
        let port = listener.local_addr().expect("its port").port();
        let routes: Arc<Mutex<HashMap<String, Route>>> = Arc::default();
        let requests = Arc::new(AtomicUsize::new(0));
        let stop = Arc::new(AtomicBool::new(false));
        let (r, q, st) = (routes.clone(), requests.clone(), stop.clone());
        std::thread::spawn(move || {
            for c in listener.incoming() {
                if st.load(Ordering::SeqCst) {
                    return;
                }
                let Ok(c) = c else { continue };
                let (r, q) = (r.clone(), q.clone());
                std::thread::spawn(move || {
                    let _ = serve(c, &r, &q);
                });
            }
        });
        FakeServer { port, routes, requests, stop }
    }

    pub fn url(&self) -> String {
        format!("http://127.0.0.1:{}", self.port)
    }

    pub fn add(&self, path: &str, body: &[u8]) {
        self.add_as(path, body, "application/octet-stream", 200);
    }

    pub fn add_text(&self, path: &str, text: &str) {
        self.add_as(path, text.as_bytes(), "application/json", 200);
    }

    pub fn add_as(&self, path: &str, body: &[u8], kind: &str, status: u16) {
        self.routes.lock().unwrap().insert(path.to_string(), (body.to_vec(), kind.to_string(), status));
    }

    pub fn requests(&self) -> usize {
        self.requests.load(Ordering::SeqCst)
    }
}

impl Drop for FakeServer {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::SeqCst);
        let _ = TcpStream::connect(("127.0.0.1", self.port)); // (wakes the accept)
    }
}

fn serve(mut c: TcpStream, routes: &Mutex<HashMap<String, Route>>, requests: &AtomicUsize) -> std::io::Result<()> {
    c.set_read_timeout(Some(Duration::from_secs(10)))?;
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
    let path = lines[0].split(' ').nth(1).unwrap_or("").to_string();
    requests.fetch_add(1, Ordering::SeqCst);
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
    let r = routes.lock().unwrap().get(&path).cloned().unwrap_or_else(|| (b"not found".to_vec(), "text/plain".into(), 404));
    let etag = format!("\"v{}\"", r.0.len());
    let mut body = r.0.clone();
    let mut status = r.2;
    let mut extra = format!("ETag: {etag}\r\n");
    if from > 0 && status == 200 && if_range.as_deref().is_none_or(|i| i == etag) {
        if from as usize >= body.len() {
            status = 416;
            body.clear();
        } else {
            extra += &format!("Content-Range: bytes {}-{}/{}\r\n", from, r.0.len() - 1, r.0.len());
            body = r.0[from as usize..].to_vec();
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
    let header = format!("HTTP/1.1 {status} {text}\r\nContent-Type: {}\r\nContent-Length: {}\r\n{extra}Connection: close\r\n\r\n", r.1, body.len());
    c.write_all(header.as_bytes())?;
    c.write_all(&body)?;
    c.flush()
}

// ---- the fakes this program plays ----

/// make_game.py's lines as a build prints them (formats from nx2/make_game.py say(), build.py's @@plan/@@file/@@eta, and the
/// game's own "@@stage shaders" from gpu/vk/vk_main.cpp), {OUT} the game folder.
pub const TRANSCRIPT: &str = r"the Windows SDK is here: C:\Program Files (x86)\Windows Kits\10
@@stage read Reading your game files
@@progress 0.000
@@progress 0.500
@@progress 1.000
@@stage lift Translating the game to PC code
lift: 30211 functions
@@progress 0.300
@@stage compile Compiling
@@plan 12 579
@@file code_hot_0.c 41.2 new
@@file code_1.c 0.0 cached
@@file code_2.c 3.5 again
@@eta 300
@@progress 0.400
compiled in 790s
@@stage finish Putting the game folder together
the build took 0:41:00, compiled in 0:30:00 (the last one 0:45:00)
@@times 2460 1800 2700
the build's steps: before the game files 0:41, read 1:32, lift 2:10, compile 7:42, finish 1:17
@@stage shaders Preparing shaders
@@progress 0.500
@@progress 1.000
@@done {OUT}";

fn arg<'a>(a: &'a [String], name: &str) -> Option<&'a str> {
    let i = a.iter().position(|x| x == name)?;
    a.get(i + 1).map(String::as_str)
}

/// "python -I make_game.py ...": --check answers ok; a build plays the transcript and makes the folder (Triforce.exe and
/// triforce_version.txt), "@@error" for an --out with FAIL in it, and sits in its first stage for one with SLOW in it.
pub fn make_game(a: &[String]) -> i32 {
    if a.iter().any(|x| x == "--check") {
        println!("@@check ok This is the version Triforce supports (build e0f3ccfa).");
        return 0;
    }
    let out_dir = arg(a, "--out").or_else(|| arg(a, "--update")).unwrap_or("out").to_string();
    let work = arg(a, "--work").unwrap_or(".");
    let at = Path::new(work).parent().map(Path::to_path_buf).unwrap_or_default();
    let _ = std::fs::write(at.join("fake-make-game-args.txt"), a.join("\n"));
    let ms: u64 = std::env::var("TRIFORCE_FAKE_LINE_MS").ok().and_then(|v| v.parse().ok()).unwrap_or(15);
    for raw in TRANSCRIPT.split('\n') {
        let line = raw.trim_end_matches('\r').replace("{OUT}", &out_dir);
        if line.starts_with("@@done") {
            let _ = std::fs::create_dir_all(&out_dir);
            let _ = std::fs::write(Path::new(&out_dir).join("Triforce.exe"), "fake game");
            if !cfg!(windows) {
                // (Linux's game: the program beside image.bin)
                let _ = std::fs::write(Path::new(&out_dir).join("triforce"), "fake game");
                let _ = std::fs::write(Path::new(&out_dir).join("image.bin"), "fake image");
            }
            let builder = std::env::var("HOOKSHOT_BUILDER_EXE").unwrap_or_default();
            let _ = std::fs::write(Path::new(&out_dir).join("triforce_version.txt"), format!("version=v9.9.9\nbuilder={builder}\n"));
        }
        println!("{line}");
        let _ = std::io::stdout().flush();
        std::thread::sleep(Duration::from_millis(ms));
        if line.starts_with("@@stage read") && out_dir.contains("SLOW") {
            std::thread::sleep(Duration::from_secs(60));
            return 9;
        }
        if line.starts_with("@@stage compile") && out_dir.contains("FAIL") {
            eprintln!("clang: error: no space left on device");
            println!("@@error The disk is full.");
            return 1;
        }
    }
    0
}

/// The stand-in game's benchmark mode (copied in as Triforce.exe: "image.bin --romfs .. --user .."): "bench:" progress lines,
/// a save written into --user (to show the benchmark's copy takes it), then the results file (as host/ writes it), then it
/// ends. Frame rates by scene, x1.4 with an upscaler on in the options file beside the exe. TRIFORCE_FAKE_WINDOW_MS paces it.
pub fn fake_game(a: &[String]) -> i32 {
    let Some(results) = std::env::var("HOS_BENCHMARK").ok().filter(|r| !r.is_empty()) else { return 0 };
    let user = arg(a, "--user");
    let win: u64 = std::env::var("TRIFORCE_FAKE_WINDOW_MS").ok().and_then(|v| v.parse().ok()).unwrap_or(400);
    let me = std::env::current_exe().unwrap_or_default();
    let opts = tf_logic::benchmark::bench_ini::read(&me.parent().unwrap_or(Path::new(".")).join("triforce_options.ini"));
    let up = if opts.get("dlss").is_some_and(|u| *u != 0) { 1.4 } else { 1.0 };
    // ((Triforce, 12-07) the second version: rows set for the whole run (a follow-up run's), and the live tests. The Field
    // and the Market are the card's (faster with an upscaler, lower grass, thinner foliage); the Forest and the Lake the
    // processor's (nothing helps there but frame generation)
    let foliage = if opts.get("foliage").is_some_and(|f| *f != 0) { 1.12 } else { 1.0 };
    let fg = if opts.get("frame_generation_method").is_some_and(|f| *f != 0) { 1.8 } else { 1.0 };
    let trials: Vec<(String, Vec<(String, i32)>)> = std::env::var("HOS_BENCH_TRIALS")
        .unwrap_or_default()
        .split(';')
        .filter_map(|t| {
            let (name, sets) = t.split_once('|')?;
            let sets = sets.split(',').filter_map(|kv| kv.split_once('=').and_then(|(k, v)| Some((k.to_string(), v.parse().ok()?)))).collect();
            Some((name.to_string(), sets))
        })
        .collect();
    let effect = |sets: &[(String, i32)], gpu: bool| -> f64 {
        sets.iter()
            .map(|(k, v)| match (k.as_str(), gpu) {
                ("dlss", true) if *v != 0 => 1.35,
                ("resolution", true) if *v >= 2 => 1.2,
                ("grass_distance", true) if *v == 0 => 1.07,
                ("evil_hd", true) if *v == 1 => 0.85,
                ("shadow_resolution", true) if *v == 2 => 0.99,
                _ => 1.0,
            })
            .product()
    };
    let window = |fps: f64, gpu: bool| {
        let ms = 1000.0 / fps;
        format!(
            "\"fps\":{fps:.2},\"low1\":{:.2},\"frame_ms\":{ms:.3},\"gpu_ms\":{:.3},\"prep_ms\":{:.3},\"pipe_ms\":0.05,\"shader_ms\":0,\"frames\":{}",
            fps * 0.85,
            if gpu { ms * 0.95 } else { ms * 0.5 },
            if gpu { ms * 0.4 } else { ms * 0.85 },
            (fps * 4.0) as i64
        )
    };
    let sleep = |n: u64| std::thread::sleep(Duration::from_millis(win * n));
    eprintln!("bench: Loading your newest save");
    sleep(3);
    if let Some(user) = user {
        let _ = std::fs::create_dir_all(Path::new(user).join("save"));
        let _ = std::fs::write(Path::new(user).join("save").join("written-by-the-game.txt"), "x");
    }
    let scenes = [("Hyrule Field", 92.0, true), ("Castle Town Market", 71.0, true), ("Kokiri Forest", 118.0, false), ("Lake Hylia", 133.0, false)];
    let v2 = !trials.is_empty() || std::env::var("TRIFORCE_FAKE_V2").is_ok_and(|v| v == "1");
    let mut json = format!(
        "{{\"version\":{},\"stopped\":false,\"gpu\":\"Stand-in GPU\",{}\"scenes\":[",
        if v2 { 2 } else { 1 },
        if v2 { format!("\"gpu_time\":true,\"trials_asked\":{},", trials.len()) } else { String::new() }
    );
    for (i, (name, fps, gpu)) in scenes.iter().enumerate() {
        eprintln!("bench: Going to {name}");
        sleep(1);
        eprintln!("bench: Scene {} of {} · {name}", i + 1, scenes.len());
        sleep(3);
        let f = fps * up * fg * if *gpu { foliage } else { 1.0 };
        let ft: Vec<String> =
            (0..120).map(|k| format!("{:.2}", 1000.0 / f * (1.0 + 0.08 * (k as f64 / 5.0).sin() + if k % 37 == 0 { 0.6 } else { 0.0 }))).collect();
        let mut more = String::new();
        if v2 {
            // (the scene's own window: its split only, its avg and low1 as v1's)
            let ms = 1000.0 / f;
            more += &format!(
                ",\"frame_ms\":{ms:.3},\"gpu_ms\":{:.3},\"prep_ms\":{:.3},\"pipe_ms\":0.05,\"shader_ms\":0",
                if *gpu { ms * 0.95 } else { ms * 0.5 },
                if *gpu { ms * 0.4 } else { ms * 0.85 }
            );
        }
        if !trials.is_empty() {
            let still = f * 1.03;
            more += &format!(",\"still\":{{{}}},\"trials\":[", window(still, *gpu));
            for (k, (tname, sets)) in trials.iter().enumerate() {
                eprintln!("bench: Testing {tname}");
                let applied = !sets.iter().any(|(k, _)| k == "no_such_row");
                more += &format!(
                    "{}{{\"name\":\"{tname}\",{},\"applied\":{applied}}}",
                    if k > 0 { "," } else { "" },
                    window(still * effect(sets, *gpu), *gpu)
                );
            }
            more += "]";
        }
        json += &format!(
            "{}{{\"name\":\"{name}\",\"avg\":{:.1},\"low1\":{:.1},\"low01\":{:.1},\"frames\":{},\"seconds\":15,\"frametimes_ms\":[{}]{more}}}",
            if i > 0 { "," } else { "" },
            f,
            f * 0.84,
            f * 0.7,
            (f * 15.0) as i64,
            ft.join(",")
        );
    }
    json += "]}";
    let fresh = format!("{results}.new");
    let _ = std::fs::write(&fresh, json);
    let _ = std::fs::rename(&fresh, &results);
    eprintln!("bench: Finished");
    sleep(1);
    0
}

/// A new TriforceSetup.exe started by a self-update: "up" gives the sign its window is up and ends well, "fail" ends with an
/// error before it. Its arguments go to <root>\child-args.txt.
pub fn new_setup(mode: &str, args: &[String]) -> i32 {
    let root = std::env::var("TRIFORCE_TEST_ROOT").unwrap_or_default();
    let _ = std::fs::write(Path::new(&root).join("child-args.txt"), args.join("|"));
    if mode == "fail" {
        return 3;
    }
    let ctx = TriforceContext::create(None, None);
    tf_logic::startup::signal_up(&ctx);
    std::thread::sleep(Duration::from_millis(300));
    0
}

/// Waits for a condition up to a time (a check's own wait, as the C# awaits a Task with a timeout).
pub fn wait_for(limit: Duration, mut ok: impl FnMut() -> bool) -> bool {
    let until = std::time::Instant::now() + limit;
    while std::time::Instant::now() < until {
        if ok() {
            return true;
        }
        std::thread::sleep(Duration::from_millis(20));
    }
    ok()
}

/// Any error as the check's failure.
pub fn fail(what: impl Into<String>) -> anyhow::Error {
    anyhow!(TestFailed(what.into()))
}
