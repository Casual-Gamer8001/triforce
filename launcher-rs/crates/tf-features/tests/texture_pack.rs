//! launcher/LogicTests/Tests.TexturePack.cs (Evil HD's textures: the download into the game folder, from a server on 127.0.0.1)
//! and the texture pack's part of Tests.Hardening.cs (Remove takes the pack's own files only). TexturePackRealPack, the real pack
//! end to end, runs only with TEXPACK_E2E=&lt;its address&gt;.

mod common;

use std::path::Path;
use std::sync::Mutex;

use common::{ctx, ctx_with, new_root, zip_texts, FakeServer};
use sha2::{Digest, Sha256};
use tf_features::errors::{FormatError, InvalidDataError};
use tf_features::texture_pack::{TexturePack, TexturePackHave, TexturePackProgress, STATE_NAME};
use tf_logic::cancel::Cancel;
use tf_logic::guard::download::{self, HttpRequestError};

fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

/// A pack's manifest.json: its parts' names, zips and file counts.
fn pack_manifest(id: &str, parts: &[(&str, &[u8], i32)]) -> String {
    let ps: Vec<String> = parts
        .iter()
        .map(|(name, zip, files)| {
            format!(
                "{{\"name\":\"{name}\",\"size\":{},\"sha256\":\"{}\",\"files\":{files},\"unpacked\":{}}}",
                zip.len(),
                hex(&Sha256::digest(zip)),
                zip.len()
            )
        })
        .collect();
    let download: usize = parts.iter().map(|p| p.1.len()).sum();
    format!("{{\"id\":\"{id}\",\"textures\":3,\"files\":4,\"unpacked\":100,\"download\":{download},\"parts\":[{}]}}", ps.join(","))
}

#[test]
fn install() {
    let s = FakeServer::new();
    let root = new_root("texpack");
    let url = s.url();
    let ctx = ctx_with(&root, &[("TRIFORCE_TEXPACK_URL", Some(&url))]);
    let game = root.join("game");
    std::fs::create_dir_all(&game).unwrap();
    let p1 = zip_texts(&[("00000000000000a1.png", "one"), ("00000000000000a1_m1.png", "one-1")]);
    let p2 = zip_texts(&[("00000000000000b2.png", "two")]);
    let p3 = zip_texts(&[("00000000000000c3.png", "three")]);
    let json = pack_manifest("pack-1", &[("pack-1-01.zip", &p1, 2), ("pack-1-02.zip", &p2, 1), ("pack-1-03.zip", &p3, 1)]);
    s.add_text("/manifest.json", &json);
    s.add("/pack-1-01.zip", &p1);
    s.add("/pack-1-03.zip", &p3); // (part 2 not there yet: the install stops at it)
    let http = download::create_http();
    let cancel = Cancel::new();
    let tp = TexturePack::new(&ctx, None);
    assert_eq!(TexturePackHave::None, tp.have(&game, None), "nothing yet");
    let m = tp.manifest(&http, &cancel).unwrap();
    assert_eq!(3, m.parts.len(), "the manifest's parts");
    assert_eq!((p1.len() + p2.len() + p3.len()) as i64, tp.remaining(&game, &m), "all of it to download");
    let e = tp.install(&http, &game, &m, None, &cancel).expect_err("a missing part stops the install");
    assert!(e.downcast_ref::<HttpRequestError>().is_some(), "a missing part stops the install: {e}");
    assert_eq!(TexturePackHave::Partial, tp.have(&game, Some(&m)), "part 1 in: partial");
    let folder = TexturePack::folder(&game);
    assert_eq!("one", std::fs::read_to_string(folder.join("00000000000000a1.png")).unwrap(), "part 1's pictures unpacked");
    assert!(!ctx.downloads_folder().join("texpack").join("pack-1-01.zip").exists(), "a part's zip goes once it is unpacked");
    // (the part comes: the install goes on from it, part 1 not fetched again)
    s.add("/pack-1-02.zip", &p2);
    let asked = s.seen().iter().filter(|x| x.contains("pack-1-01.zip")).count();
    let seen: Mutex<Vec<TexturePackProgress>> = Mutex::new(Vec::new());
    let on = |p: TexturePackProgress| seen.lock().unwrap().push(p);
    tp.install(&http, &game, &m, Some(&on), &cancel).unwrap();
    assert_eq!(asked, s.seen().iter().filter(|x| x.contains("pack-1-01.zip")).count(), "part 1 not downloaded again");
    assert_eq!(TexturePackHave::Installed, tp.have(&game, Some(&m)), "every part in: installed");
    assert_eq!("three", std::fs::read_to_string(folder.join("00000000000000c3.png")).unwrap(), "the last part's pictures");
    let seen = seen.into_inner().unwrap();
    assert!(!seen.is_empty() && seen[seen.len() - 1].fraction == 1.0, "progress ends at 1");
    let half = std::fs::read_dir(&folder).unwrap().flatten().any(|e| e.file_name().to_string_lossy().ends_with(".new"));
    assert!(!half, "no half-written picture left");

    // (a part whose bytes are not the manifest's: refused, its zip deleted, the folder left as it was)
    let game2 = root.join("game2");
    std::fs::create_dir_all(&game2).unwrap();
    let good = zip_texts(&[("00000000000000d4.png", "four")]);
    let bad = pack_manifest("pack-2", &[("pack-2-01.zip", &good, 1)]);
    let mut hurt = good.clone();
    let mid = hurt.len() / 2;
    hurt[mid] ^= 0x5a; // (the same size, one byte changed: only the hash tells)
    s.add("/pack-2-01.zip", &hurt);
    let m2 = TexturePack::parse(&bad).unwrap();
    let e = tp.install(&http, &game2, &m2, None, &cancel).expect_err("a wrong hash");
    assert!(e.downcast_ref::<InvalidDataError>().is_some(), "a wrong hash: {e}");
    assert!(!ctx.downloads_folder().join("texpack").join("pack-2-01.zip").exists(), "the bad part is deleted, to be fetched anew");
    assert!(!TexturePack::folder(&game2).join("00000000000000d4.png").exists(), "nothing unpacked from it");

    // (a zip with a name a pack has not: nothing is written outside the folder)
    let game3 = root.join("game3");
    std::fs::create_dir_all(&game3).unwrap();
    let evil = zip_texts(&[("../escape.png", "x")]);
    s.add("/pack-3-01.zip", &evil);
    let m3 = TexturePack::parse(&pack_manifest("pack-3", &[("pack-3-01.zip", &evil, 1)])).unwrap();
    let e = tp.install(&http, &game3, &m3, None, &cancel).expect_err("a file a pack does not have");
    assert!(e.downcast_ref::<InvalidDataError>().is_some(), "a file a pack does not have: {e}");
    assert!(!game3.join("escape.png").exists(), "nothing escapes the folder");

    // (another pack in the folder is replaced; remove takes the folder away)
    let m4 = TexturePack::parse(&pack_manifest("pack-4", &[("pack-1-03.zip", &p3, 1)])).unwrap();
    tp.install(&http, &game, &m4, None, &cancel).unwrap();
    assert!(!folder.join("00000000000000a1.png").exists(), "the older pack's pictures go");
    assert_eq!(TexturePackHave::Installed, tp.have(&game, None), "the new pack installed");
    tp.remove(&game).unwrap();
    assert_eq!(TexturePackHave::None, tp.have(&game, None), "removed");
    let e = TexturePack::parse(r#"{"id":"x","parts":[]}"#).expect_err("a manifest with no parts");
    assert!(e.downcast_ref::<FormatError>().is_some(), "a manifest with no parts: {e}");
    let e = TexturePack::parse(&format!(r#"{{"id":"x","parts":[{{"name":"../a.zip","size":1,"sha256":"{}"}}]}}"#, "0".repeat(64)))
        .expect_err("a part named outside");
    assert!(e.downcast_ref::<FormatError>().is_some(), "a part named outside: {e}");
}

/// The real pack end to end, only with TEXPACK_E2E=&lt;its address&gt; (and TEXPACK_E2E_REF=&lt;a pack folder&gt; to compare a sample
/// with): installed into a test game folder, every file there, the sample's bytes the same. Skipped otherwise.
#[test]
fn real_pack() {
    let Some(url) = std::env::var("TEXPACK_E2E").ok().filter(|u| !u.is_empty()) else {
        eprintln!("skipped: TEXPACK_E2E not set");
        return;
    };
    let root = new_root("texpack-e2e");
    let ctx = ctx_with(&root, &[("TRIFORCE_TEXPACK_URL", Some(&url))]);
    let game = root.join("game");
    std::fs::create_dir_all(&game).unwrap();
    let http = download::create_http();
    let cancel = Cancel::new();
    let tp = TexturePack::new(&ctx, None);
    let m = tp.manifest(&http, &cancel).unwrap();
    let t0 = std::time::Instant::now();
    let last = Mutex::new(0);
    let on = |p: TexturePackProgress| {
        let mut l = last.lock().unwrap();
        if p.part != *l {
            *l = p.part;
            eprintln!("      {} ({}%)", p.text, (p.fraction * 100.0) as i32);
        }
    };
    tp.install(&http, &game, &m, Some(&on), &cancel).unwrap();
    eprintln!("      installed in {} s", t0.elapsed().as_secs());
    let mut files: Vec<_> = std::fs::read_dir(TexturePack::folder(&game))
        .unwrap()
        .flatten()
        .map(|e| e.path())
        .filter(|p| p.extension().is_some_and(|x| x == "png"))
        .collect();
    files.sort();
    assert_eq!(m.files as usize, files.len(), "every picture of the pack");
    assert_eq!(TexturePackHave::Installed, tp.have(&game, Some(&m)), "installed");
    if let Some(reference) = std::env::var("TEXPACK_E2E_REF").ok().filter(|r| !r.is_empty()) {
        for f in files.iter().step_by(997) {
            let name = f.file_name().unwrap();
            assert_eq!(std::fs::read(f).unwrap(), std::fs::read(Path::new(&reference).join(name)).unwrap(), "{name:?}: the same bytes");
        }
    }
}

/// Tests.Hardening.cs: the texture pack's remove takes its own pictures and list; what else a player keeps there stays.
#[test]
fn remove_keeps_the_players_files() {
    let root = new_root("hardening-files");
    let game = root.join("game");
    let pack = TexturePack::folder(&game);
    std::fs::create_dir_all(pack.join("mine")).unwrap();
    std::fs::write(pack.join("0123456789abcdef.png"), "p").unwrap();
    std::fs::write(pack.join("0123456789abcdef_m1.png.new"), "p").unwrap();
    std::fs::write(pack.join(STATE_NAME), "{}").unwrap();
    std::fs::write(pack.join("notes.txt"), "mine").unwrap();
    std::fs::write(pack.join("mine").join("x.png"), "mine").unwrap();
    TexturePack::new(&ctx(&root), None).remove(&game).unwrap();
    assert!(
        !pack.join("0123456789abcdef.png").exists() && !pack.join(STATE_NAME).exists() && !pack.join("0123456789abcdef_m1.png.new").exists(),
        "the pack's files gone"
    );
    assert!(pack.join("notes.txt").exists() && pack.join("mine").join("x.png").exists(), "the player's files kept");
    std::fs::remove_dir_all(pack.join("mine")).unwrap();
    std::fs::remove_file(pack.join("notes.txt")).unwrap();
    std::fs::write(pack.join("0123456789abcdef.png"), "p").unwrap();
    TexturePack::new(&ctx(&root), None).remove(&game).unwrap();
    assert!(!pack.exists(), "nothing else in it: the folder goes");
}
