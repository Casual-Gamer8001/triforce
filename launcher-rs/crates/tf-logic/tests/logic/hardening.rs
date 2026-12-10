//! Ports the parts of `launcher/LogicTests/Tests.Hardening.cs` that test tf-logic: what a crafted or damaged input, a server
//! that sends more than it says, or a name the launcher did not expect now does. Not here: the randomizer's OOTRR folder and the
//! texture pack's Remove (tf-features), and HardeningParsers (tf-gamefiles: Core/GameFiles).

use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use anyhow::Result;
use tf_logic::benchmark::{bench_ini, Benchmark};
use tf_logic::build::build_protocol;
use tf_logic::guard::download::{self, Downloader};
use tf_logic::guard::partial;
use tf_logic::install;
use tf_logic::mods::mods;
use tf_logic::release::release_notes;
use tf_logic::Cancel;

use crate::harness::*;

fn plus(p: &Path, s: &str) -> PathBuf {
    let mut o = p.as_os_str().to_os_string();
    o.push(s);
    o.into()
}

// ---------------- names and numbers from folders and output ----------------

pub fn hardening_names() -> Result<()> {
    // (a mods folder whose number is in another script's digits: a name, not a crash that empties the Mods page)
    let full_width = "\u{FF10}\u{FF11}-Skins";
    let (_, num, name) = mods::parse(full_width);
    equal(None, num, "full-width digits are no number")?;
    equal(full_width.to_string(), name, "the name whole")?;
    equal(Some(1), mods::parse("-01-Skins").1, "ASCII digits still are")?;
    // (the build's step times: a number too large for an int is no time, not an exception in the output reader)
    let steps = build_protocol::parse_steps("x 99999999999:00, read 1:32");
    check(steps.get("x").is_none() && steps.get("read") == Some(92.0), "an overlong number left out, the rest read")?;
    // (the benchmark's verdict is HTML on the page: a place's name from the results file is encoded)
    check(Benchmark::skipped_note(&["<img src=x>".to_string()]).contains("&lt;img src=x&gt;"), "a place's name encoded")?;
    // (release notes: a long line of [ no longer takes quadratic time)
    let sw = Instant::now();
    release_notes::plain(&"[".repeat(60000));
    check(sw.elapsed() < Duration::from_secs(2), format!("a long line of [ read in {} ms", sw.elapsed().as_millis()))?;
    // (names only the launcher makes beside a save folder: a player's own "<save>.old" is never taken for its)
    check(partial::SUFFIX == ".triforce-partial" && partial::ASIDE == ".triforce-old", "the launcher's own names")?;
    check(install::OWN_FOLDERS.contains(&install::RANDOMIZER_WORK_FOLDER), "the randomizer's folder goes with an uninstall")
}

// ---------------- downloads ----------------

pub fn hardening_downloads() -> Result<()> {
    let s = FakeServer::new();
    let root = new_root("hardening-downloads");
    let c = ctx(&root);
    let http = download::create_http();
    let d = Downloader::new(&c);
    let none = Cancel::new();
    // (an address that is not https is not fetched; a test's own 127.0.0.1 server only in a test run)
    let plain = root.join("plain.bin");
    throws_any(d.to_file(&http, "http://example.invalid/x.zip", &plain, 0, None, &none, 0), "plain http refused")?;
    equal(0, s.requests(), "nothing asked of any server")?;
    // (no size listed: the most it may be; a server that offers more is refused, nothing kept)
    s.add("/big", &vec![0u8; 100_000]);
    let big = root.join("big.bin");
    let url = format!("{}/big", s.url());
    let e = throws_any(d.to_file(&http, &url, &big, 0, None, &none, 50_000), "more than the most")?;
    check(format!("{e:#}").contains("more than"), format!("said: {e:#}"))?;
    check(!big.exists() && !plus(&big, ".part").exists(), "nothing of it kept")?;
    d.to_file(&http, &url, &big, 0, None, &none, 200_000)?;
    equal(100_000, std::fs::metadata(&big)?.len(), "within the most: downloaded")?;
    // (a JSON answer read whole, but no more than its limit once unpacked)
    s.add("/answer-big", &vec![b' '; 5000]);
    let over = download::get(&http, &format!("{}/answer-big", s.url()), &[], &none, None)?;
    throws_any(download::text(over, 4000, &none), "an answer over its limit")?;
    s.add_text("/answer", "{\"a\":1}");
    let within = download::get(&http, &format!("{}/answer", s.url()), &[], &none, None)?;
    equal("{\"a\":1}".to_string(), download::text(within, 4000, &none)?, "an answer within it")?;
    // ((12-06) a server that sends its headers and a little, then nothing: the read ends at Cancel, not with the connection)
    let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
    let port = listener.local_addr()?.port();
    std::thread::spawn(move || {
        if let Ok((mut sock, _)) = listener.accept() {
            use std::io::{Read, Write};
            let mut req = [0u8; 2048];
            let _ = sock.read(&mut req);
            let _ = sock.write_all(b"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 100\r\n\r\n{\"a\":");
            let _ = sock.flush();
            std::thread::sleep(std::time::Duration::from_secs(15));
        }
    });
    let late = download::get(&http, &format!("http://127.0.0.1:{port}/stall"), &[], &none, None)?;
    let stop = Cancel::new();
    {
        let stop = stop.clone();
        std::thread::spawn(move || {
            std::thread::sleep(std::time::Duration::from_millis(300));
            stop.cancel();
        });
    }
    let t0 = std::time::Instant::now();
    let e = throws_any(download::text(late, 4000, &stop), "a stalled answer")?;
    check(tf_logic::cancel::is_cancelled(&e), format!("ended as cancelled: {e:#}"))?;
    check(t0.elapsed() < std::time::Duration::from_secs(3), format!("at once after Cancel, not with the connection ({:?})", t0.elapsed()))
}

// ---------------- files the launcher changes ----------------

pub fn hardening_files() -> Result<()> {
    let root = new_root("hardening-files");
    // (the benchmark's settings: every line of a key set, the file's bytes and line ends kept)
    let ini = root.join("triforce_options.ini");
    std::fs::write(&ini, b"a=1\r\nb=2\r\na=3\r\nname=caf\xe9\r\n")?;
    bench_ini::set(&ini, &[("a", 9), ("c", 4)])?;
    equal(b"a=9\r\nb=2\r\na=9\r\nname=caf\xe9\r\nc=4\r\n".to_vec(), std::fs::read(&ini)?, "both a lines, CRLF and the byte 0xE9 kept, c added")?;
    let back = root.join("backup.ini");
    write(&back, "x=1\n");
    bench_ini::restore(&back, &ini)?;
    check(read(&ini) == "x=1\n" && !plus(&ini, ".new").exists(), "put back in one step")
}
