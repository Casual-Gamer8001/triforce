//! Ports `launcher/LogicTests/Tests.Release.cs`: the release check, downloads, the launcher replacing itself, the start's
//! decision, the tools.

use std::cell::Cell;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicI64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;

use anyhow::Result;
use sha2::{Digest, Sha256};
use tf_logic::build_info;
use tf_logic::guard::download::{self, Downloader, HttpRequestError};
use tf_logic::guard::instance::InstanceLock;
use tf_logic::guard::space::{NoRelease, NotStarted};
use tf_logic::release::{release_notes, Release};
use tf_logic::startup::StartArgs;
use tf_logic::tools::{self, Tools, ToolsInstaller, ToolsProgress, ToolsStep};
use tf_logic::updater::{CheckOutcome, FailureKind, SelfUpdateResult, Updater};
use tf_logic::{Cancel, Cancelled, TriforceContext};

use crate::harness::*;

const NOTES: &str = "Triforce v0.5.2 brings these:\n\n**Faster updates.** The tools come in two parts now.\n* **Mods page.** GameBanana's mods in the launcher, with `kits`.\n\
**A new look.** The launcher is [rebuilt](https://example.invalid).\n**A fourth one.** Not shown.\n\n## Fixes\n* one\n";

/// A Forgejo answer: a list of one release whose assets each carry a nested uploader object.
fn release_json(server: &str, tag: &str, assets: &[(&str, usize)], body: &str) -> String {
    let list: Vec<String> = assets
        .iter()
        .enumerate()
        .map(|(i, (name, size))| {
            format!(
                "{{\"id\":{},\"name\":\"{name}\",\"size\":{size},\"download_count\":3,\"uploader\":{{\"id\":1,\"login\":\"triforce\",\"assets\":[]}},\"browser_download_url\":\"{server}/assets/{name}\"}}",
                100 + i
            )
        })
        .collect();
    format!(
        "[{{\"id\":17,\"tag_name\":\"{tag}\",\"name\":\"Triforce {tag}\",\"prerelease\":true,\"html_url\":\"{server}/release\",\"published_at\":\"2026-11-19T10:00:00Z\",\"body\":{},\"assets\":[{}]}}]",
        serde_json::to_string(body).unwrap_or_default(),
        list.join(",")
    )
}

fn plus(p: &Path, s: &str) -> PathBuf {
    let mut o = p.as_os_str().to_os_string();
    o.push(s);
    o.into()
}

pub fn release_check() -> Result<()> {
    let s = FakeServer::new();
    let root = new_root("release");
    let setup = b"new setup";
    s.add_text(
        "/api/releases",
        &release_json(
            &s.url(),
            "v0.5.2",
            &[
                ("TriforceSetup.exe", setup.len()),
                ("triforce-tools.ZIP", 1234),
                ("Triforce-Tools-code.zip", 12),
                ("Triforce-Tools-base.zip", 34),
                ("Triforce-v0.5.2-linux-test-x86_64.AppImage", 99),
                ("other.txt", 1),
            ],
            NOTES,
        ),
    );
    let api = format!("{}/api/releases", s.url());
    let c = ctx_with(&root, None, &[("TRIFORCE_RELEASE_API", &api)]);
    let http = download::create_http();
    let r = Updater::new(&c).check(&http, &Cancel::new())?;
    equal("v0.5.2", r.tag.as_str(), "tag")?;
    equal(Some(format!("{}/assets/TriforceSetup.exe", s.url())), r.setup_url.clone(), "setup url")?;
    equal(setup.len() as i64, r.setup_size, "setup size")?;
    equal(1234, r.tools_size, "tools matched without case")?;
    check(r.tools_code_url.is_some() && r.tools_base_size == 34, "parts")?;
    check(r.linux_app_image_url.is_some() && r.linux_list_url.is_none(), "the AppImage; no linux list (none published)")?;
    check(r.prerelease && r.page_url == Some(format!("{}/release", s.url())), "page and prerelease")?;
    let new_in = r.new_in();
    equal(3, new_in.len(), "three New in items")?;
    equal("Faster updates", new_in[0].title.as_str(), "title without its dot")?;
    equal("The tools come in two parts now.", new_in[0].text.as_str(), "its line")?;
    equal("GameBanana's mods in the launcher, with kits.", new_in[1].text.as_str(), "markdown out")?;
    equal("The launcher is rebuilt.", new_in[2].text.as_str(), "link text kept")?;
    let bullets = release_notes::new_in(Some("Intro\n\n* First fix\n* **Second.** two\n- third\n- fourth"), 3);
    equal("First fix|Second|third".to_string(), bullets.iter().map(|b| b.title.as_str()).collect::<Vec<_>>().join("|"), "fallback: the first bullets")?;
    // (404: no release yet)
    let missing = format!("{}/missing", s.url());
    let none = ctx_with(&root, None, &[("TRIFORCE_RELEASE_API", &missing)]);
    throws::<NoRelease, _>(Release::latest(&none, &http, &Cancel::new()), "404")?;
    s.add_text("/empty", "[]");
    let empty_url = format!("{}/empty", s.url());
    let empty = ctx_with(&root, None, &[("TRIFORCE_RELEASE_API", &empty_url)]);
    throws::<NoRelease, _>(Release::latest(&empty, &http, &Cancel::new()), "an empty list")?;
    let single = Release::parse("{\"tag_name\":\"v1\",\"assets\":[]}")?;
    equal("v1", single.tag.as_str(), "a single release object")
}

/// Bytes that do not repeat (a xorshift; the C# takes random ones).
fn noise(n: usize) -> Vec<u8> {
    let mut x: u64 = 0x9E37_79B9_7F4A_7C15 ^ std::process::id() as u64;
    (0..n)
        .map(|_| {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            (x >> 24) as u8
        })
        .collect()
}

pub fn download_resume() -> Result<()> {
    let s = FakeServer::new();
    let root = new_root("download");
    let c = ctx(&root);
    let data = noise(3_000_000);
    s.add("/assets/big.bin", &data);
    let http = download::create_http();
    let url = format!("{}/assets/big.bin", s.url());
    let file = root.join("downloads").join("big.bin");
    let seen: Mutex<Vec<(f64, i64)>> = Mutex::new(Vec::new());
    Downloader::new(&c).to_file(&http, &url, &file, data.len() as i64, Some(&|p| seen.lock().unwrap().push((p.fraction, p.bytes))), &Cancel::new(), 0)?;
    check(std::fs::read(&file)? == data, "the file whole")?;
    let seen = seen.into_inner().unwrap();
    check(seen.last().is_some_and(|p| p.0 == 1.0), "progress to 1")?;
    check(!plus(&file, ".part").exists() && !plus(&file, ".part.of").exists(), "no part left")?;
    // (the size the release lists is not what the server sends: refused before a byte is kept)
    let bad = root.join("downloads").join("bad.bin");
    throws_any(Downloader::new(&c).to_file(&http, &url, &bad, data.len() as i64 + 5, None, &Cancel::new(), 0), "a size that contradicts the release")?;
    check(!bad.exists(), "nothing kept")?;
    // (a part from a cut download goes on from where it stopped: Range + If-Range)
    let resumed = root.join("downloads").join("resumed.bin");
    std::fs::write(plus(&resumed, ".part"), &data[..1_000_000])?;
    std::fs::write(plus(&resumed, ".part.of"), format!("{url}\r\n{}\r\n\"v{}\"\r\n", data.len(), data.len()))?;
    let first = AtomicI64::new(-1);
    Downloader::new(&c).to_file(
        &http,
        &url,
        &resumed,
        data.len() as i64,
        Some(&|p| {
            let _ = first.compare_exchange(-1, p.bytes, Ordering::SeqCst, Ordering::SeqCst);
        }),
        &Cancel::new(),
        0,
    )?;
    check(std::fs::read(&resumed)? == data, "resumed file whole")?;
    equal(1_000_000, first.load(Ordering::SeqCst), "it went on from the part")?;
    // (a part whose note names another address is fetched anew)
    let other = root.join("downloads").join("other.bin");
    std::fs::write(plus(&other, ".part"), [1u8, 2, 3])?;
    std::fs::write(plus(&other, ".part.of"), format!("https://elsewhere.invalid/x\r\n{}\r\n\"x\"\r\n", data.len()))?;
    Downloader::new(&c).to_file(&http, &url, &other, data.len() as i64, None, &Cancel::new(), 0)?;
    check(std::fs::read(&other)? == data, "a foreign part was not joined on")
}

/// An installed launcher in a test root: a TriforceSetup.exe that says "OLD", registered as installed.
fn installed_root(name: &str) -> Result<(TriforceContext, PathBuf, PathBuf)> {
    let root = new_root(name);
    let dir = root.join("Programs").join("Triforce");
    write(&dir.join(build_info::SETUP_ASSET), "OLD");
    let c = ctx_with(&root, Some(&dir.join(build_info::SETUP_ASSET)), &[]);
    c.platform().settings().set_uninstall("InstallLocation", &s(&dir))?;
    Ok((c, dir, root))
}

fn serve_new_setup(s: &FakeServer, tag: &str) -> Result<Release> {
    let bytes = self_bytes();
    s.add("/assets/TriforceSetup.exe", &bytes);
    let json = release_json(&s.url(), tag, &[("TriforceSetup.exe", bytes.len())], NOTES);
    s.add_text("/api", &json);
    Release::parse(&json)
}

/// The child's environment set for a check, and taken away again however it ends.
fn with_child<T>(root: &Path, mode: &str, f: impl FnOnce() -> Result<T>) -> Result<T> {
    std::env::set_var("TRIFORCE_TEST_ROOT", root);
    std::env::set_var("LOGICTESTS_CHILD", mode);
    let r = f();
    std::env::remove_var("LOGICTESTS_CHILD");
    std::env::remove_var("TRIFORCE_TEST_ROOT");
    r
}

pub fn self_swap_up() -> Result<()> {
    if !cfg!(windows) {
        return Ok(()); // (the sign is a named event: Windows)
    }
    let s = FakeServer::new();
    let (c, dir, root) = installed_root("selfswap-up")?;
    let r = serve_new_setup(&s, "v9.0.0")?;
    let held = InstanceLock::try_take(&dir, Some(&root)).ok_or_else(|| fail("the lock"))?;
    let hidden = AtomicBool::new(false);
    with_child(&root, "up", || {
        let http = download::create_http();
        let mut u = Updater::new(&c);
        u.handover_limit = Duration::from_secs(20);
        let result = u.self_update(&http, &r, &StartArgs::default(), Some(&held), None, Some(&|| hidden.store(true, Ordering::SeqCst)), &Cancel::new())?;
        equal(SelfUpdateResult::CloseNow, result, "the old one closes")?;
        check(hidden.load(Ordering::SeqCst), "the window was hidden while it waited")?;
        check(std::fs::read(dir.join(build_info::SETUP_ASSET))? == self_bytes(), "the new exe under the name")?;
        equal("OLD".to_string(), read(&dir.join("TriforceSetup.old.exe")), "the running one stepped aside")?;
        check(!dir.join("TriforceSetup.new.exe").exists(), "no .new left")?;
        equal("--relaunched|--merge".to_string(), read(&root.join("child-args.txt")), "started as an old Setup starts it")?;
        check(c.log().read_all().contains("its window is up"), format!("it gave its sign: {}", c.log().read_all()))?;
        equal(None, c.settings().setup_skip(), "nothing skipped")
    })
}

pub fn self_swap_fails() -> Result<()> {
    if !cfg!(windows) {
        return Ok(());
    }
    let s = FakeServer::new();
    let (c, dir, root) = installed_root("selfswap-fail")?;
    let r = serve_new_setup(&s, "v9.0.1")?;
    let held = InstanceLock::try_take(&dir, Some(&root)).ok_or_else(|| fail("the lock"))?;
    with_child(&root, "fail", || {
        let http = download::create_http();
        let mut u = Updater::new(&c);
        u.handover_limit = Duration::from_secs(20);
        let args = StartArgs { update_folder: Some(r"C:\G".into()), merge: true, ..Default::default() };
        let e = throws::<NotStarted, _>(u.self_update(&http, &r, &args, Some(&held), None, None, &Cancel::new()), "a new launcher that fails")?;
        check(e.0.contains("is back in its place"), e.0.clone())?;
        equal("OLD".to_string(), read(&dir.join(build_info::SETUP_ASSET)), "the old exe back under the name")?;
        equal(Some("v9.0.1".to_string()), c.settings().setup_skip(), "that tag is skipped from now on")?;
        check(held.held(), "the lock taken again")?;
        equal("--update|C:\\G|--relaunched".to_string(), read(&root.join("child-args.txt")), "the game's folder passed on")?;
        check(!Updater::new(&c).launcher_newer(&r), "a skipped (or dev) launcher is not newer")
    })
}

pub fn decide() -> Result<()> {
    let root = new_root("decide");
    let c = ctx(&root);
    let u = Updater::new(&c);
    let r = Release { tag: "v0.5.2".into(), setup_url: Some("x".into()), tools_url: Some("y".into()), ..Default::default() };
    let none = StartArgs::default();
    let offline: anyhow::Error = HttpRequestError { status: None, message: "x".into() }.into();
    let cancelled: anyhow::Error = Cancelled.into();
    // (Linux: the AppImage carries the tools, so they count as here and the start goes home, as Updater.cs's !ctx.IsWindows)
    let first = if c.is_windows() { CheckOutcome::Merge } else { CheckOutcome::Home };
    equal(first, u.decide(&none, Some(r.clone()), None, false).outcome, "first start, nothing here: the tools come at once (Windows)")?;
    equal(CheckOutcome::Failed, u.decide(&none, None, Some(&offline), false).outcome, "offline with nothing")?;
    equal(Some(FailureKind::Offline), u.decide(&none, None, Some(&offline), false).failure.map(|f| f.kind), "said as offline")?;
    equal(Some(FailureKind::Cancelled), u.decide(&none, None, Some(&cancelled), true).failure.map(|f| f.kind), "cancelled")?;
    // (tools here)
    write(&c.tools_folder().join("nx2").join("make_game.py"), "");
    write(&c.tools_folder().join("version.txt"), "v0.5.1\n");
    equal(CheckOutcome::Home, u.decide(&none, Some(r.clone()), None, false).outcome, "with tools: Home")?;
    let merge = StartArgs { merge: true, ..Default::default() };
    equal(CheckOutcome::Merge, u.decide(&merge, Some(r.clone()), None, false).outcome, "--merge: carries on")?;
    equal(CheckOutcome::HomeOffline, u.decide(&none, None, Some(&offline), false).outcome, "offline with tools: Home")?;
    check(u.tools_newer(&r), "tools v0.5.1 behind v0.5.2")?;
    let game = root.join("Games").join("Triforce");
    write(&game.join(if cfg!(windows) { "Triforce.exe" } else { "triforce" }), "");
    if !cfg!(windows) {
        write(&game.join("image.bin"), "");
    }
    write(&game.join("triforce_version.txt"), "version=v0.5.0\n");
    c.settings().set_game_folder(Some(&s(&game)))?;
    let st = u.state(Some(&r));
    check(st.tools_newer && st.game_behind && !st.launcher_newer && st.any(), "home's update state (a dev launcher never replaces itself)")?;
    if cfg!(windows) {
        let plan = u.plan(&merge, &r);
        check(plan.tools && plan.rebuild_folder == Some(s(&game)) && !plan.self_update, "merge plan: tools, then the game rebuilt")?;
    }
    Ok(())
}

// ---- tools ----

fn sha(text: &str) -> String {
    Sha256::digest(text.as_bytes()).iter().map(|b| format!("{b:02x}")).collect()
}

fn base_list(files: &[(&str, &str)]) -> String {
    let mut s = format!("triforce-tools-base\t1\nid\t{}\ndir\tpython\n", sha("base"));
    for (path, text) in files {
        s += &format!("file\t{}\t{}\t{path}\n", text.len(), sha(text));
    }
    s
}

pub fn tools_unpack() -> Result<()> {
    let root = new_root("tools");
    let c = ctx(&root);
    let t = Tools::new(&c);
    let zip_file = root.join("t.zip");
    let list = base_list(&[("python/python.exe", "py")]);
    std::fs::write(
        &zip_file,
        zip(&[("tools/nx2/make_game.py", "print('x')"), ("tools/python/python.exe", "py"), ("tools/scripts/", ""), ("tools/base.list", &list)]),
    )?;
    std::fs::create_dir_all(plus(&t.folder(), ".part"))?; // (left by a cut-off unpacking)
    t.sweep();
    check(!plus(&t.folder(), ".part").exists(), "sweep")?;
    let last = Cell::new(-1.0);
    t.unpack(&zip_file, "v0.5.2", Some(&|f| last.set(f)))?;
    equal(Some("v0.5.2".to_string()), t.installed_version(), "version.txt written")?;
    equal(1.0, last.get(), "progress to 1")?;
    check(t.folder().join("nx2").join("make_game.py").is_file() && t.folder().join("scripts").is_dir(), "the prefix tools/ stripped")?;
    equal(sha("base"), read(&t.folder().join(tools::BASE_HAVE)).trim().to_string(), "base.have from the whole zip's list")?;
    if cfg!(windows) {
        let found = t.find().ok_or_else(|| fail("the tools found"))?;
        equal(t.folder().join("python").join("python.exe"), found.python, "its own python")?;
    }
    // (unsafe names: the whole zip refused, the tools there kept)
    for bad in ["tools/../evil.txt", "tools/CON.txt", "tools/a:b", "tools/name. "] {
        std::fs::write(&zip_file, zip(&[("tools/nx2/make_game.py", "x"), (bad, "x")]))?;
        throws_any(t.unpack(&zip_file, "v9", None), format!("refused: {bad}"))?;
        equal(Some("v0.5.2".to_string()), t.installed_version(), format!("the tools there kept after {bad}"))?;
    }
    // (no tools in a test root without its own: never the development checkout above the test program)
    check(Tools::new(&ctx(&new_root("notools"))).find().is_none(), "no dev-checkout fallback in a test run")
}

pub fn tools_parts() -> Result<()> {
    check(tools::parse_base_list("triforce-tools-base\t1\nid\tabc\n").is_none(), "a short id is no list")?;
    let odd = format!("triforce-tools-base\t1\nid\t{}\ndir\tpython\nfile\t1\t{}\ta\nwhat\tnow\n", sha("x"), sha("a"));
    check(tools::parse_base_list(&odd).is_none(), "an unknown line")?;
    let root = new_root("parts");
    let c = ctx(&root);
    let t = Tools::new(&c);
    let list = base_list(&[("python/python.exe", "py"), ("python/lib.txt", "library")]);
    let b = tools::parse_base_list(&list).ok_or_else(|| fail("the list"))?;
    equal(2, b.files.len(), "two base files")?;
    // (tools here with that base)
    write(&t.folder().join("python").join("python.exe"), "py");
    write(&t.folder().join("python").join("lib.txt"), "library");
    write(&t.folder().join("nx2").join("make_game.py"), "old");
    write(&t.folder().join("version.txt"), "v0.5.1");
    check(tools::has_base(&b, &t.folder(), None)?, "the base is here (sha read)")?;
    equal(b.id.clone(), read(&t.folder().join(tools::BASE_HAVE)).trim().to_string(), "base.have remembered")?;
    let code = root.join("code.zip");
    std::fs::write(&code, zip(&[("tools/nx2/make_game.py", "new"), ("tools/base.list", &list)]))?;
    equal(Some(b.id.clone()), tools::base_list_in(&code)?.map(|l| l.id), "the code zip's list")?;
    t.unpack_parts(&code, None, &b, "v0.5.2", None)?;
    equal(Some("v0.5.2".to_string()), t.installed_version(), "new version")?;
    equal("new".to_string(), read(&t.folder().join("nx2").join("make_game.py")), "new code")?;
    equal("library".to_string(), read(&t.folder().join("python").join("lib.txt")), "the base moved over")?;
    write(&t.folder().join("python").join("lib.txt"), "changed!");
    check(!tools::has_base(&b, &t.folder(), None)?, "a changed base file (other size) is not the base")?;

    // (11-21, ticket "Every tools update re-downloads the whole base": Python rewrites its bytecode caches as it runs, and
    // their sizes in base.list made every update fetch the base again)
    let root2 = new_root("parts-pyc");
    let t2 = Tools::new(&ctx(&root2));
    let list2 = base_list(&[("python/python.exe", "py"), ("python/Lib/__pycache__/os.cpython-314.pyc", "packed bytes")]);
    let b2 = tools::parse_base_list(&list2).ok_or_else(|| fail("the list"))?;
    let pyc = t2.folder().join("python").join("Lib").join("__pycache__").join("os.cpython-314.pyc");
    write(&t2.folder().join("python").join("python.exe"), "py");
    write(&pyc, "rewritten by python, longer");
    check(tools::has_base(&b2, &t2.folder(), None)?, "a bytecode cache Python rewrote is still the base")?;
    std::fs::remove_file(&pyc)?;
    std::fs::remove_file(t2.folder().join(tools::BASE_HAVE))?;
    check(tools::has_base(&b2, &t2.folder(), None)?, "and one missing (Python makes it again)")?;
    write(&t2.folder().join("python").join("python.exe"), "other");
    std::fs::remove_file(t2.folder().join(tools::BASE_HAVE))?;
    check(!tools::has_base(&b2, &t2.folder(), None)?, "a real base file changed still is not")?;
    check(tools::regenerated(r"python\Lib\x\__pycache__\a.pyc") && !tools::regenerated("python/Lib/os.py"), "what counts as rewritten")?;

    // (11-22, v0.7.0's update stop "The tools' base lacks python/Lib/.../__pycache__/...pyc (or it has another size)": has_base
    // kept a base whose caches Python had rewritten, and unpack_parts' last look then wanted them at their packed sizes)
    let root3 = new_root("parts-pyc-unpack");
    let t3 = Tools::new(&ctx(&root3));
    let list3 = base_list(&[
        ("python/python.exe", "py"),
        ("python/Lib/__pycache__/os.cpython-314.pyc", "packed bytes"),
        ("python/Lib/__pycache__/gone.cpython-314.pyc", "packed"),
    ]);
    let b3 = tools::parse_base_list(&list3).ok_or_else(|| fail("the list"))?;
    let pyc3 = t3.folder().join("python").join("Lib").join("__pycache__").join("os.cpython-314.pyc");
    write(&t3.folder().join("python").join("python.exe"), "py");
    write(&pyc3, "rewritten by python, longer");
    write(&t3.folder().join("version.txt"), "v0.6.0");
    check(tools::has_base(&b3, &t3.folder(), None)?, "the kept base with rewritten and missing caches")?;
    let code3 = root3.join("code.zip");
    std::fs::write(&code3, zip(&[("tools/nx2/make_game.py", "new"), ("tools/base.list", &list3)]))?;
    t3.unpack_parts(&code3, None, &b3, "v0.7.0", None)?;
    equal(Some("v0.7.0".to_string()), t3.installed_version(), "a code part over a base whose caches Python rewrote")?;
    equal("rewritten by python, longer".to_string(), read(&pyc3), "its caches kept as they were")
}

pub fn tools_update() -> Result<()> {
    if !cfg!(windows) {
        return Ok(()); // (Linux's tools come with the AppImage)
    }
    let s = FakeServer::new();
    let root = new_root("toolsupdate");
    let z = zip(&[("tools/nx2/make_game.py", "print('x')"), ("tools/python/python.exe", "py")]);
    s.add("/assets/Triforce-Tools.zip", &z);
    let r = Release::parse(&release_json(&s.url(), "v0.5.2", &[("Triforce-Tools.zip", z.len())], NOTES))?;
    let c = ctx(&root);
    let mut inst = ToolsInstaller::new(&c, None);
    let steps: Arc<Mutex<Vec<ToolsStep>>> = Arc::default();
    let st = steps.clone();
    inst.on_progress(Arc::new(move |p: &ToolsProgress| st.lock().unwrap().push(p.step)));
    check(inst.needed(&r), "no tools: needed")?;
    let http = download::create_http();
    inst.update(&http, &r, &Cancel::new())?;
    equal(Some("v0.5.2".to_string()), Tools::new(&c).installed_version(), "tools installed")?;
    let seen = steps.lock().unwrap().clone();
    check(
        seen.contains(&ToolsStep::Download) && seen.contains(&ToolsStep::Unpack) && seen.last() == Some(&ToolsStep::Done),
        format!("progress steps: {seen:?}"),
    )?;
    let left = std::fs::read_dir(c.downloads_folder()).map(|d| d.flatten().filter(|e| e.path().is_file()).count()).unwrap_or(0);
    equal(0, left, "the download cache emptied")?;
    check(!inst.needed(&r), "up to date now")?;
    let n = s.requests();
    inst.update(&http, &r, &Cancel::new())?;
    equal(n, s.requests(), "nothing fetched when up to date")
}
