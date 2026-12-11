//! ((Triforce, 12-07) Lab: Hyrule Survivors through the launcher's own code (tf-features mods::hyrule_survivors): GameBanana
//! asked for Hyraald's newest installer, his installer and python.org's Python fetched, the mod built from a game folder's
//! romfs and put in its mods folder, as the Mods page's Get it does, without the launcher's window. A test run
//! (TRIFORCE_TEST_ROOT = <root>): it writes only inside root; <root>\game\romfs is the game files it reads (a link to a game
//! folder's romfs will do).
//!
//!   cargo run --release -p tf-features --example hs_try -- <root> [--again-off]
//!       --again-off   then switch it off and build it again: the update path (the folder keeps its place and stays off, the
//!                     one before goes to mods\.removed)
use std::collections::HashMap;
use std::path::PathBuf;
use std::time::Instant;

use tf_features::mods::{GameBanana, HyruleSurvivors};
use tf_logic::mods::mod_manager::ModManager;
use tf_logic::mods::mods;
use tf_logic::{Cancel, TriforceContext};

fn main() -> anyhow::Result<()> {
    let a: Vec<String> = std::env::args().skip(1).collect();
    let root = PathBuf::from(a.first().expect("the test root"));
    let game = root.join("game");
    let mut env: HashMap<String, Option<String>> = HashMap::new();
    env.insert("TRIFORCE_TEST_ROOT".into(), Some(root.to_string_lossy().into_owned()));
    // (the launcher's folder in the test root too: its hyrule-survivors and downloads folders are written there)
    let ctx = TriforceContext::create(Some(env), Some(&root.join("TriforceSetup.exe")));
    let hs = HyruleSurvivors::new(&ctx);
    let http = GameBanana::create();
    let rel = hs.check(&http, &Cancel::none())?;
    println!("GameBanana: {} ({}, file {}, {} bytes, added {})", rel.version, rel.file, rel.file_id, rel.bytes, rel.added);
    println!("home: {}", hs.home().display());
    let build = |label: &str| -> anyhow::Result<()> {
        let t0 = Instant::now();
        println!("--- {label}");
        let msg = hs.build(&http, &game, &rel, &|s| println!("  [{:>4} s] {}", s.seconds, s.text), &Cancel::new())?;
        println!("  {msg}  ({} s)", t0.elapsed().as_secs());
        let i = hs.installed(&game).expect("installed");
        println!(
            "  installed: version {} file {} on {} folders {:?} update {}",
            i.version,
            i.file_id,
            i.on,
            i.folders.iter().map(|f| tf_logic::paths::file_name(f)).collect::<Vec<_>>(),
            HyruleSurvivors::update_for(&i, &rel)
        );
        Ok(())
    };
    build("Get it")?;
    if a.iter().any(|x| x == "--again-off") {
        let m = hs.mods_of(&game);
        ModManager::new(&ctx).set_on(&mods::folder_of(&game), &m[0], false, None)?;
        println!("--- switched off: {:?}", hs.installed(&game).map(|i| (i.on, i.folders.clone())));
        build("Again (as an update)")?;
        let removed = mods::folder_of(&game).join(mods::REMOVED);
        println!("  mods\\.removed: {:?}", std::fs::read_dir(&removed).map(|d| d.flatten().map(|e| e.file_name()).collect::<Vec<_>>()).unwrap_or_default());
    }
    Ok(())
}
