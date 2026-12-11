//! launcher/LogicTests/Tests.Randomizer.cs: OOTRR's settings, its download, seeds made, switched and removed, and what fails.
//!
//! The stand-in for OOTRR's program (C#'s FakeOotrr) is this test program itself: copied into a test root as ootrr.exe, it
//! answers as OOTRR 0.9.0 does (settings-dump, its --decode, generate and build), and writes what it was asked to
//! ootrr-calls.txt beside itself (one line a run, the arguments between U+001F). A seed text "fail" makes generate fail; "slow"
//! makes build wait (to be stopped), a file of its build held open; fake-schema.json beside it is another OOTRR's
//! settings-dump. So the program runs as `harness = false` (Cargo.toml): its
//! main is the fake when its name is ootrr, else a small runner of the checks below (a name given on the command line runs the
//! checks whose names hold it). RandoRealOotrr (the real program on the real romfs) is not ported: these checks never run OOTRR
//! itself nor read the game's files.

#[path = "../common/mod.rs"]
mod common;

use std::panic::AssertUnwindSafe;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};

use common::{ctx, ctx_with, new_root, zip_texts, FakeServer, TempRoot};
use serde_json::{json, Value};
use sha2::{Digest, Sha256};
use tf_features::randomizer::{
    JsonObject, Ootrr, OotrrAsset, OotrrError, OotrrFile, OotrrPin, OotrrRelease, OotrrRun, OotrrUpdates, RandoChoices,
    RandoCosmetics, RandoSchema, RandoState, Randomizer,
};
use tf_features::randomizer::randomizer::{MAKING, MARKER, MAX_SEED, SEED_DETAILS, WORK_FOLDER};
use tf_logic::cancel::{self, Cancel};
use tf_logic::guard::download;
use tf_logic::mods::mod_manager::{self, ModManager};
use tf_logic::mods::mods;
use tf_logic::platform::settings::setting_names;
use tf_logic::TriforceContext;

// ---------------- the stand-in for OOTRR ----------------

const SCHEMA: &str = r#"
{"schema_version":1,"string_prefix":"OOTRR1-",
 "groups":[{"id":"world","label":"World","tip":"How the world starts."},{"id":"goal","label":"Goals","tip":""},{"id":"starting","label":"Starting items","tip":""}],
 "settings":[
  {"id":"open_forest","num":3,"label":"Kokiri Forest","group":"world","kind":"choice","tag":"common","tip":"t","default":"closed","choices":[{"id":"open","label":"Open"},{"id":"closed","label":"Closed"}],"deps":[]},
  {"id":"open_kakariko","num":4,"label":"Kakariko Gate","group":"world","kind":"choice","tag":"common","tip":"t","default":"closed","choices":[{"id":"open","label":"Open"},{"id":"closed","label":"Closed"}],"deps":[{"on":"open_forest","is":"open"}],"disabled":"closed"},
  {"id":"open_door_of_time","num":5,"label":"Door of Time (old)","group":"world","kind":"toggle","tag":"common","tip":"t","default":false,"deps":[],"legacy":true},
  {"id":"starting_age","num":2,"label":"Starting Age","group":"world","kind":"choice","tag":"core","tip":"t","default":"child","choices":[{"id":"child","label":"Child"},{"id":"adult","label":"Adult"}],"deps":[],"unsupported":true},
  {"id":"bridge","num":24,"label":"Rainbow Bridge","group":"goal","kind":"choice","tag":"core","tip":"t","default":"vanilla","choices":[{"id":"open","label":"Open"},{"id":"vanilla","label":"Vanilla"},{"id":"dungeons","label":"Rewards"},{"id":"tokens","label":"Tokens"}],"deps":[]},
  {"id":"bridge_rewards","num":27,"label":"Rewards for the bridge","group":"goal","kind":"number","tag":"common","tip":"t","default":9,"min":0,"max":9,"deps":[{"on":"bridge","is":"dungeons"}]},
  {"id":"skip_ganon_trials","num":30,"label":"Skip trials","group":"goal","kind":"toggle","tag":"common","tip":"t","default":false,"deps":[]},
  {"id":"trials","num":31,"label":"Trials","group":"goal","kind":"number","tag":"common","tip":"t","default":6,"min":0,"max":6,"deps":[{"on":"skip_ganon_trials","is":false}]},
  {"id":"triforce_count","num":33,"label":"Pieces","group":"goal","kind":"number","tag":"common","tip":"t","default":30,"min":1,"max":999,"deps":[]},
  {"id":"triforce_goal","num":34,"label":"Pieces needed","group":"goal","kind":"number","tag":"common","tip":"t","default":20,"min":1,"max":999,"max_by":"triforce_count","deps":[]},
  {"id":"door_song","num":134,"label":"Door song","group":"world","kind":"toggle","tag":"common","tip":"t","default":true,"deps":[{"on":"bridge","not":"open"},{"on":"bridge","not":"tokens"}]},
  {"id":"early_beds","num":77,"label":"Beds","group":"world","kind":"toggle","tag":"common","tip":"t","default":false,"deps":[{"on":"bridge","in":["vanilla","dungeons"]}]},
  {"id":"enemy_health","num":110,"label":"Enemy health","group":"goal","kind":"number","tag":"common","tip":"t","default":100,"min":50,"max":500,"step":10,"times":100,"deps":[]},
  {"id":"starting_items","num":36,"label":"Starting items","group":"starting","kind":"multi","tag":"common","tip":"t","default":[],"choices":[{"id":"ocarina","label":"Ocarina"},{"id":"bow","label":"Bow"},{"id":"hookshot","label":"Hookshot"},{"id":"hover_boots","label":"Hover Boots"}],"deps":[]},
  {"id":"disabled_locations","num":13,"label":"Excluded","group":"starting","kind":"list","tag":"core","tip":"t","default":[],"max_items":2,"deps":[]}
 ],
 "menu":[{"id":"win","label":"Logic","sections":[{"label":"Goal","items":[{"id":"bridge","view":{"label":"Bridge","opts":[{"label":"Open","ours":"open","live":false},{"label":"Vanilla","ours":"vanilla","live":true},{"label":"Trigger-Dungeons","ours":"","live":false}],"kind":"pick"}},{"stub":"Win Condition","kind":"choice"}]}]}],
 "presets":[{"id":"default","name":"Default","tip":"d","order":0,"settings":{}},{"id":"easy","name":"Easy","tip":"e","order":10,"settings":{"open_forest":"open","open_kakariko":"open","bridge":"dungeons","bridge_rewards":3,"skip_ganon_trials":true}},
            {"id":"open_world","name":"Open world","tip":"o","order":20,"settings":{"open_forest":"open","bridge":"open"}}]}
"#;

/// OOTRR 0.9.0's answers, as the C#'s FakeOotrr.Run gives them.
fn fake_ootrr(a: &[String]) -> i32 {
    use std::io::Write;
    let me = std::env::current_exe().expect("this program");
    let dir = me.parent().expect("its folder");
    // ((Triforce, 12-05) the Character page's apply runs two builds at once: the second waits for the first's line)
    for tries in 0.. {
        let line = format!("{}\n", a.join("\u{1f}"));
        match std::fs::OpenOptions::new().create(true).append(true).open(dir.join("ootrr-calls.txt")).and_then(|mut f| f.write_all(line.as_bytes())) {
            Ok(()) => break,
            Err(_) if tries < 50 => std::thread::sleep(std::time::Duration::from_millis(20)),
            Err(_) => break,
        }
    }
    let arg = |i: usize| a.get(i).map(String::as_str).unwrap_or("");
    match arg(0) {
        "settings-dump" if arg(1) == "--decode" => {
            if !arg(2).starts_with("OOTRR1-") {
                eprintln!("error: format: settings string has a bad length or stray bits");
                return 1;
            }
            println!(r#"{{"settings":{{"open_forest":"open","bridge":"tokens","made_up":1,"trials":99}},"warnings":["one setting was dropped"]}}"#);
            0
        }
        "settings-dump" => {
            // ((Triforce, 12-05) a test's own dump beside the program: another OOTRR's schema)
            match std::fs::read_to_string(dir.join("fake-schema.json")) {
                Ok(own) => println!("{own}"),
                Err(_) => println!("{}", SCHEMA.replace('\n', " ")),
            }
            0
        }
        "generate" => {
            let seed = arg(2);
            if seed == "fail" {
                eprintln!("warning: something");
                eprintln!("error: no placement could be found");
                return 1;
            }
            let settings = std::fs::read_to_string(arg(1)).unwrap_or_default();
            let v: Value = serde_json::from_str(&settings).unwrap_or(Value::Null);
            if v.get("bridge").and_then(Value::as_str) == Some("tokens") {
                eprintln!("error: bridge is tokens, which this build cannot apply yet (only vanilla and dungeons work)");
                return 1;
            }
            let file = format!(
                "{{\"format\":\"ootrr-seed\",\"version\":1,\"generator\":\"ootrr-core fake\",\"seed\":{},\"settings\":\"OOTRR1-FAKE{}\",\"placements\":{{}}}}",
                serde_json::to_string(seed).unwrap(),
                settings.encode_utf16().count()
            );
            std::fs::write(arg(3), file).unwrap();
            if arg(4) == "--spoiler" {
                std::fs::write(arg(5), format!("Spoiler of {seed}\n")).unwrap();
            }
            println!("Chest shuffle slice, seed \"{seed}\"");
            println!("seed file: {}", arg(3));
            0
        }
        "build" => {
            let v: Value = serde_json::from_str(&std::fs::read_to_string(arg(1)).unwrap_or_default()).unwrap_or(Value::Null);
            let seed = v.get("seed").and_then(Value::as_str).unwrap_or("").to_string();
            let root = Path::new(arg(3)).join(arg(4));
            std::fs::create_dir_all(root.join("romfs").join("Event").join("EventFlow")).unwrap();
            std::fs::create_dir_all(root.join("exefs")).unwrap();
            if seed == "slowkids" {
                // ((12-06) a program of its own that holds a file of the build open: Stop must end it too, as Kill(true))
                let held = root.join("romfs").join("kid.bin");
                #[allow(clippy::zombie_processes)] // (never waited for: Stop is what ends it)
                let _kid = std::process::Command::new(&me).args(["hold", &held.to_string_lossy()]).spawn().expect("the child");
                while !held.exists() {
                    std::thread::sleep(std::time::Duration::from_millis(20));
                }
                println!("Writing flows");
                let _ = std::io::stdout().flush();
                std::thread::sleep(std::time::Duration::from_secs(30));
            }
            if seed == "slow" {
                // (a file it writes, held open as a real build's would be, while it waits to be stopped)
                let _held = hold(&root.join("romfs").join("held.bin"));
                println!("Writing flows");
                let _ = std::io::stdout().flush();
                std::thread::sleep(std::time::Duration::from_secs(30));
            }
            println!("Writing flows");
            std::fs::write(root.join("romfs").join("Event").join("EventFlow").join("Dm_Kokiri_0000.bfevfl.zs"), format!("flow of {seed}")).unwrap();
            std::fs::write(root.join("romfs").join("Event").join("x.txt"), "x").unwrap();
            // ((Triforce, 12-05) as OOTRR 0.9's build: the other mods that are on (not - _ or . in front, with a romfs) are
            // merged into the seed unless their mod.json says they are a seed (merged.txt lists them here); its own mod.json;
            // a zip of the mod beside it)
            let mut merged = Vec::new();
            for d in std::fs::read_dir(arg(3)).unwrap().flatten() {
                let name = d.file_name().to_string_lossy().into_owned();
                let p = d.path();
                if !p.is_dir() || name == arg(4) || name.starts_with(['-', '_', '.']) || !p.join("romfs").is_dir() {
                    continue;
                }
                if std::fs::read_to_string(p.join("mod.json")).is_ok_and(|t| t.contains("OOTRR randomizer seed")) {
                    continue;
                }
                merged.push(format!("{name}\n"));
            }
            std::fs::write(root.join("merged.txt"), merged.concat()).unwrap();
            std::fs::write(
                root.join("mod.json"),
                format!(r#"{{"id":"local/x","name":"x","version":"fake","details":"OOTRR randomizer seed {seed}, built with OOTRR fake."}}"#),
            )
            .unwrap();
            let mut zip = root.as_os_str().to_owned();
            zip.push(".zip");
            std::fs::write(zip, "zip of the mod").unwrap();
            println!("changed 3 of 4 placed chests");
            0
        }
        "hold" => {
            // (the child of "slowkids": its pid beside the program, its file held, until it is stopped)
            let _held = hold(Path::new(arg(1)));
            let _ = std::fs::write(dir.join("kid.pid"), std::process::id().to_string());
            std::thread::sleep(std::time::Duration::from_secs(30));
            0
        }
        other => {
            eprintln!("error: unknown command {other}");
            2
        }
    }
}

/// A file made and held open, shared with no one (FileShare.None) where the system allows it.
fn hold(p: &Path) -> std::fs::File {
    let mut o = std::fs::OpenOptions::new();
    o.write(true).create(true).truncate(true);
    #[cfg(windows)]
    {
        use std::os::windows::fs::OpenOptionsExt;
        o.share_mode(0);
    }
    o.open(p).expect("the held file")
}

/// Is the process still running (a few seconds' grace: a killed process takes a moment to go)?
fn process_alive(pid: u32) -> bool {
    for _ in 0..50 {
        #[cfg(unix)]
        let alive = std::fs::read_to_string(format!("/proc/{pid}/stat")).map(|s| !s.contains(") Z ")).unwrap_or(false);
        #[cfg(windows)]
        let alive = std::process::Command::new("tasklist")
            .args(["/FI", &format!("PID eq {pid}"), "/NH"])
            .output()
            .map(|o| String::from_utf8_lossy(&o.stdout).contains(&pid.to_string()))
            .unwrap_or(false);
        if !alive {
            return false;
        }
        std::thread::sleep(std::time::Duration::from_millis(100));
    }
    true
}

/// This program copied into dir under name: the stand-in OOTRR (CopySelf).
fn copy_self(dir: &Path, name: &str) -> PathBuf {
    std::fs::create_dir_all(dir).unwrap();
    let to = dir.join(name);
    std::fs::copy(std::env::current_exe().unwrap(), &to).unwrap();
    to
}

// ---------------- the runner ----------------

fn main() {
    let me = std::env::current_exe().expect("this program");
    let stem = me.file_stem().map(|s| s.to_string_lossy().to_lowercase()).unwrap_or_default();
    let args: Vec<String> = std::env::args().skip(1).collect();
    if stem == "ootrr" {
        std::process::exit(fake_ootrr(&args));
    }
    let checks: &[(&str, fn())] = &[
        ("rando_schema_rules", rando_schema_rules),
        ("rando_names", rando_names),
        ("rando_install", rando_install),
        ("rando_seeds", rando_seeds),
        ("rando_failures", rando_failures),
        ("hardening_names", hardening_names),
        ("rando_update_rules", rando_update_rules),
        ("rando_update", rando_update),
    ];
    let filters: Vec<&String> = args.iter().filter(|a| !a.starts_with('-')).collect();
    if args.iter().any(|a| a == "--list") {
        for (name, _) in checks {
            println!("{name}: test");
        }
        return;
    }
    let mut failed = Vec::new();
    let mut ran = 0;
    for (name, f) in checks {
        if !filters.is_empty() && !filters.iter().any(|x| name.contains(x.as_str())) {
            continue;
        }
        ran += 1;
        match std::panic::catch_unwind(AssertUnwindSafe(f)) {
            Ok(()) => println!("test {name} ... ok"),
            Err(_) => {
                println!("test {name} ... FAILED");
                failed.push(*name);
            }
        }
    }
    println!();
    if failed.is_empty() {
        println!("test result: ok. {ran} passed; 0 failed");
    } else {
        println!("test result: FAILED. {} passed; {} failed: {}", ran - failed.len(), failed.len(), failed.join(", "));
        std::process::exit(101);
    }
}

// ---------------- helpers ----------------

fn schema() -> RandoSchema {
    RandoSchema::parse(SCHEMA).unwrap()
}

fn s_of(o: &JsonObject, k: &str) -> String {
    match o.get(k) {
        Some(Value::String(s)) => s.clone(),
        Some(v) => v.to_string(),
        None => panic!("no {k}"),
    }
}

fn js(v: &Value) -> String {
    serde_json::to_string(v).unwrap()
}

fn ootrr_error(e: &anyhow::Error) -> &OotrrError {
    e.downcast_ref::<OotrrError>().unwrap_or_else(|| panic!("an OotrrError: {e:#}"))
}

fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

// ---------------- the settings ----------------

fn rando_schema_rules() {
    let s = schema();
    assert_eq!(3, s.groups.len(), "groups");
    assert_eq!("OOTRR1-", s.string_prefix, "the settings strings' prefix");
    assert_eq!(3, s.presets.len(), "presets");
    let mut d = s.defaults();
    assert_eq!("closed", s_of(&d, "open_forest"), "a choice's default");
    assert_eq!(0, s.for_ootrr(&d).len(), "the defaults: nothing to tell OOTRR");

    // (dependencies: is, not, in; a held value; hidden)
    let kak = s.find("open_kakariko").unwrap();
    assert_eq!(RandoState::Held, s.state_of(kak, &d), "the gate is held while the forest is closed");
    d.insert("open_kakariko".into(), json!("open"));
    assert_eq!("closed", s_of(&s.effective(&d), "open_kakariko"), "a held setting takes its held value");
    assert_eq!(0, s.for_ootrr(&d).len(), "a held value that is the default is not told");
    d.insert("open_forest".into(), json!("open"));
    assert_eq!(RandoState::Open, s.state_of(kak, &d), "open forest: the gate opens up");
    assert_eq!("open", s_of(&s.for_ootrr(&d), "open_kakariko"), "and its value goes to OOTRR");
    assert_eq!(RandoState::Hidden, s.state_of(s.find("bridge_rewards").unwrap(), &d), "a failed dependency, no held value: left out");
    d.insert("bridge".into(), json!("tokens"));
    assert_eq!(RandoState::Hidden, s.state_of(s.find("door_song").unwrap(), &d), "not: tokens is one of the values it must not have");
    assert_eq!(RandoState::Hidden, s.state_of(s.find("early_beds").unwrap(), &d), "in: tokens is not one of its values");
    d.insert("bridge".into(), json!("dungeons"));
    assert_eq!(RandoState::Open, s.state_of(s.find("door_song").unwrap(), &d), "not, met");
    assert_eq!(RandoState::Open, s.state_of(s.find("early_beds").unwrap(), &d), "in, met");

    // (values as each kind takes them)
    let fo = s.find("open_forest").unwrap();
    assert!(RandoSchema::clean(fo, Some(&json!("nope"))).is_none(), "a choice that is not one is refused");
    assert!(RandoSchema::clean(s.find("skip_ganon_trials").unwrap(), Some(&json!("true"))).is_none(), "a toggle takes true or false only");
    let hp = s.find("enemy_health").unwrap();
    let parse = |t: &str| -> Value { serde_json::from_str(t).unwrap() };
    assert_eq!("120", js(&RandoSchema::clean(hp, Some(&parse("120"))).unwrap()), "a number in range and step");
    assert_eq!("120", js(&RandoSchema::clean(hp, Some(&parse("120.0"))).unwrap()), "a whole number written as 120.0");
    assert!(RandoSchema::clean(hp, Some(&parse("125"))).is_none(), "off its step");
    assert!(RandoSchema::clean(hp, Some(&parse("510"))).is_none(), "above its range");
    let multi = s.find("starting_items").unwrap();
    assert_eq!(
        r#"["ocarina","bow"]"#,
        js(&RandoSchema::clean(multi, Some(&parse(r#"["bow","ocarina","bow"]"#))).unwrap()),
        "multi: in OOTRR's order, each once"
    );
    assert!(RandoSchema::clean(multi, Some(&parse(r#"["bow","sword"]"#))).is_none(), "multi: an item it does not have is refused");
    let list = s.find("disabled_locations").unwrap();
    assert!(RandoSchema::clean(list, Some(&parse(r#"["a","b","c"]"#))).is_none(), "a list longer than its most");
    assert_eq!("Ocarina, Bow", RandoSchema::show(multi, Some(&parse(r#"["ocarina","bow"]"#))), "multi shown by its labels");
    assert_eq!("None", RandoSchema::show(multi, Some(&json!([]))), "an empty multi");
    assert_eq!(
        "Ocarina, Bow and 2 more",
        RandoSchema::show(multi, Some(&parse(r#"["ocarina","bow","hookshot","hover_boots"]"#))),
        "a long multi"
    );
    assert_eq!(100, hp.times, "a multiple's times");
    assert_eq!("1.5\u{d7}", RandoSchema::show(hp, Some(&parse("150"))), "a multiple shown as one");
    assert_eq!("1\u{d7}", RandoSchema::show(hp, Some(&parse("100"))), "a whole multiple");
    assert_eq!("6", RandoSchema::show(s.find("trials").unwrap(), Some(&parse("6"))), "a plain number");

    // (max_by: no higher than another setting; a value above it comes down to it, and goes back up with it)
    let goal = s.find("triforce_goal").unwrap();
    d.insert("triforce_count".into(), json!(12));
    assert_eq!(12, s.max_of(goal, &d), "max_by caps the most");
    assert_eq!("12", js(&s.effective(&d)["triforce_goal"]), "the default 20, above 12: 12");
    assert_eq!("12", js(&s.for_ootrr(&d)["triforce_goal"]), "and that is what OOTRR is told");
    d.insert("triforce_count".into(), json!(40));
    assert_eq!("20", js(&s.effective(&d)["triforce_goal"]), "the value kept, once the other is higher again");
    assert_eq!(120, RandoSchema::snap(hp, 125), "a number brought onto its step, down");
    assert_eq!(50, RandoSchema::snap(hp, 40), "never below its least");

    // (presets and a saved map read back)
    let mut easy = s.with_preset("easy").unwrap();
    assert_eq!(Some("easy".to_string()), s.preset_of(&easy), "a preset's values are that preset");
    assert_eq!(Some("default".to_string()), s.preset_of(&s.defaults()), "the defaults are Default");
    easy.insert("trials".into(), json!(3)); // (a setting that is hidden under easy: held values decide, so it is still Easy)
    assert_eq!(Some("easy".to_string()), s.preset_of(&easy), "a change that the preset hides does not leave it");
    easy.insert("open_forest".into(), json!("closed"));
    assert_eq!(None, s.preset_of(&easy), "a change it shows: Custom");
    let saved = parse(r#"{"open_forest":"open","not_there":1,"trials":99,"open_door_of_time":true}"#);
    let adopted = s.adopt(saved.as_object());
    assert_eq!("open", s_of(&adopted, "open_forest"), "a saved value kept");
    assert_eq!("6", js(&adopted["trials"]), "a saved value it would refuse: the default");
    assert!(!adopted.contains_key("not_there"), "a setting it does not know is dropped");
    assert!(!s.for_ootrr(&adopted).contains_key("open_door_of_time"), "a legacy setting is never told");
    assert!(RandoSchema::parse(r#"{"groups":[]}"#).is_err(), "a dump without settings");

    // (an option OOTRR's menu marks as not live: refused, and a preset that asks for it gets the default there, said)
    let bridge = s.find("bridge").unwrap();
    assert!(
        !bridge.is_live("open") && bridge.is_live("vanilla") && bridge.is_live("dungeons"),
        "the menu's live flags (an option with no value of OOTRR's is no choice)"
    );
    assert!(RandoSchema::clean(bridge, Some(&json!("open"))).is_none(), "a value the build cannot apply yet is refused");
    let ow = s.with_preset("open_world").unwrap();
    assert_eq!("vanilla", s_of(&ow, "bridge"), "the preset's not-live value: the default");
    assert_eq!("open", s_of(&ow, "open_forest"), "its other values kept");
    let gaps = s.gaps(&s.preset("open_world").unwrap().settings);
    assert!(
        gaps.len() == 1 && gaps[0] == ("Rainbow Bridge".to_string(), "Open".to_string(), "Vanilla".to_string()),
        "said: {gaps:?}"
    );

    // (OOTRR's refusals in the settings' own words)
    assert_eq!(
        "Rainbow Bridge is Open, which this build cannot apply yet (only Vanilla, Rewards and Tokens work)",
        Randomizer::friendly(&s, "bridge is open, which this build cannot apply yet (only vanilla, dungeons and tokens work)"),
        "a list of choices"
    );
    assert_eq!(
        "Rainbow Bridge is Open, which this build cannot apply yet (only Vanilla works)",
        Randomizer::friendly(&s, "bridge is open, which this build cannot apply yet (only vanilla works)"),
        "one choice"
    );
    assert_eq!("something else entirely", Randomizer::friendly(&s, "something else entirely"), "a message it does not know stays");
}

fn rando_names() {
    assert_eq!("~Randomizer K7QW2MPA", Randomizer::folder_name("K7QW2MPA"), "a plain seed");
    assert_eq!("~Randomizer my seed for Saturday", Randomizer::folder_name("  my_seed.for Saturday "), "space, _ and . become spaces");
    assert_eq!("~Randomizer a-b-c", Randomizer::folder_name("a/b\\c"), "path characters cannot leave the folder");
    assert_eq!("~Randomizer seed", Randomizer::folder_name("::"), "nothing left: seed");
    assert!(Randomizer::folder_name(&"x".repeat(300)).encode_utf16().count() <= 60, "a long seed is cut");
    assert!(!Randomizer::folder_name("../../x").contains(".."), "no .. in a name");
    let root = new_root("rando-names");
    std::fs::create_dir_all(root.join("-Randomizer x")).unwrap();
    assert_eq!("Randomizer x 2", Randomizer::free_name(&root, "Randomizer x"), "a name an off folder has is taken");
    let r = Randomizer::random_seed();
    assert!(r.len() == 8 && r.chars().all(|c| c.is_ascii_uppercase() || c.is_ascii_digit()), "a random seed: eight letters and digits: {r}");
    let o = Ootrr::new(&ctx(&root), None, None);
    let exe = o.exe_name();
    assert_eq!(Some(exe.to_string()), o.kept_name(&format!("OOTRR-0.8.2-windows-x64-portable/{exe}")), "the program, one folder down");
    assert_eq!(Some("LICENSE".to_string()), o.kept_name("OOTRR-0.8.2-windows-x64-portable/LICENSE"), "its licence");
    assert_eq!(None, o.kept_name(&format!("OOTRR/../{exe}")), "a name that climbs out");
    assert_eq!(None, o.kept_name(&format!("a/b/c/{exe}")), "too deep");
    assert_eq!(None, o.kept_name("OOTRR/evil.dll"), "anything else");
    assert_eq!(
        "The randomizer stopped: no placement could be found",
        Ootrr::error_of(&OotrrRun { exit: 1, out: String::new(), err: "warning: x\nerror: no placement could be found\n".into() }),
        "an error line, warnings skipped"
    );
}

/// Tests.Hardening.cs: OOTRR lives in the randomizer's folder (which the uninstall takes away), not in tools (which a tools
/// update replaces whole).
fn hardening_names() {
    assert!(tf_logic::install::OWN_FOLDERS.contains(&WORK_FOLDER), "the randomizer's folder goes with an uninstall");
    let root = new_root("hardening-names");
    let c = ctx(&root);
    let folder = Ootrr::new(&c, None, None).folder();
    assert!(
        tf_logic::paths::starts_with_ignore_case(&folder.to_string_lossy(), &c.home().join(WORK_FOLDER).to_string_lossy()),
        "OOTRR lives in the randomizer's folder, not in tools: {}",
        folder.display()
    );
}

// ---------------- installing ----------------

fn tar_gz(files: &[(&str, &str)]) -> Vec<u8> {
    let gz = flate2::write::GzEncoder::new(Vec::new(), flate2::Compression::fast());
    let mut tar = tar::Builder::new(gz);
    for (name, text) in files {
        let mut h = tar::Header::new_gnu();
        h.set_size(text.len() as u64);
        h.set_mode(0o755);
        h.set_entry_type(tar::EntryType::Regular);
        tar.append_data(&mut h, name, text.as_bytes()).unwrap();
    }
    tar.into_inner().unwrap().finish().unwrap()
}

fn rando_install() {
    let server = FakeServer::new();
    let root = new_root("rando-install");
    let rel = format!("{}/rel", server.url());
    let ctx = ctx_with(&root, &[("TRIFORCE_OOTRR_URL", Some(&rel))]);
    let http = download::create_http();
    let cancel = Cancel::new();

    // (a zip as the Windows release is: one folder, the program and its papers; plus names that must not come out)
    let exe = if ctx.is_windows() { "ootrr.exe" } else { "ootrr" };
    let top = "OOTRR-0.8.2-windows-x64-portable/";
    let zip = zip_texts(&[
        (&format!("{top}{exe}"), "PROGRAM"),
        (&format!("{top}LICENSE"), "GPL"),
        (&format!("{top}README.md"), "readme"),
        ("../outside.txt", "no"),
        (&format!("../{exe}"), "CLIMBED"),
        (&format!("x/../../{exe}"), "CLIMBED"),
        (&format!("{top}data/cache.bin"), "no"),
    ]);
    let f = OotrrFile::new("OOTRR-test.zip", zip.len() as i64, hex(&Sha256::digest(&zip)));
    server.add("/rel/OOTRR-test.zip", &zip);
    let o = Ootrr::new(&ctx, None, Some(f.clone()));
    assert!(!o.have(), "nothing yet");
    o.install(&http, None, &cancel).unwrap();
    assert!(o.have(), "installed");
    assert_eq!("PROGRAM", std::fs::read_to_string(o.folder().join(exe)).unwrap(), "the program");
    assert!(o.folder().join("LICENSE").is_file() && o.folder().join("portable.txt").is_file(), "its licence, and portable.txt written");
    assert!(!root.join("outside.txt").exists() && !o.folder().join("cache.bin").exists(), "nothing else came out");
    let up = o.folder().parent().unwrap().to_path_buf();
    assert!(
        // (is_file: on Linux the program is "ootrr", the name of the versions' folder itself)
        !up.join(exe).is_file() && !up.parent().unwrap().join(exe).is_file(),
        "a program named with .. lands nowhere: not above the folder"
    );
    assert!(!ctx.downloads_folder().join("ootrr").join("OOTRR-test.zip").exists(), "the download is deleted once unpacked");
    let seen = server.requests();
    o.install(&http, None, &cancel).unwrap();
    assert_eq!(seen, server.requests(), "installed: no second download");
    // (a program in the folder that is not the pinned release's is not run)
    let other = OotrrFile { sha256: "0".repeat(64), ..f.clone() };
    assert!(!Ootrr::new(&ctx, None, Some(other)).have(), "another pin: not the program it expects");
    o.remove().unwrap();
    assert!(!o.have() && !o.folder().exists(), "removed");

    // (a file whose hash is wrong: deleted, nothing unpacked)
    let bad = OotrrFile::new("OOTRR-bad.zip", zip.len() as i64, "a".repeat(64));
    server.add("/rel/OOTRR-bad.zip", &zip);
    let ob = Ootrr::new(&ctx, None, Some(bad));
    let e = ob.install(&http, None, &cancel).expect_err("a wrong hash");
    assert!(ootrr_error(&e).message.contains("SHA-256"), "it says why: {e}");
    assert!(
        !ctx.downloads_folder().join("ootrr").join("OOTRR-bad.zip").exists() && !ob.have() && !ob.folder().exists(),
        "nothing kept"
    );

    // (the Linux release, a .tar.gz: the program by its name on this system)
    let lt = "OOTRR-0.8.2-linux-x86_64/";
    let tgz = tar_gz(&[(&format!("{lt}{exe}"), "PROGRAM2"), (&format!("{lt}NOTICE"), "n"), (&format!("{lt}install.sh"), "no")]);
    let ft = OotrrFile::new("OOTRR-test.tar.gz", tgz.len() as i64, hex(&Sha256::digest(&tgz)));
    server.add("/rel/OOTRR-test.tar.gz", &tgz);
    let ot = Ootrr::new(&ctx, None, Some(ft));
    ot.install(&http, None, &cancel).unwrap();
    assert_eq!("PROGRAM2", std::fs::read_to_string(ot.folder().join(exe)).unwrap(), "the program out of the tar");
    assert!(ot.folder().join("NOTICE").is_file() && !ot.folder().join("install.sh").exists(), "only the kept files");
}

// ---------------- seeds ----------------

struct Setup {
    _root: TempRoot,
    ctx: TriforceContext,
    game: PathBuf,
    r: Randomizer,
    calls: PathBuf,
}

fn manager(ctx: &TriforceContext, runs: bool) -> ModManager {
    let mut mm = ModManager::new(ctx);
    mm.game_runs = Arc::new(move |_: &Path| runs);
    mm
}

/// A test root with a built game folder (its romfs folders) and the stand-in OOTRR; the randomizer for it.
fn rando_setup(name: &str) -> Setup {
    let root = new_root(name);
    let tool = root.join("fake-ootrr");
    let exe = copy_self(&tool, "ootrr.exe");
    let game = root.join("game");
    for d in ["Pack", "Banc", "Event", "System"] {
        std::fs::create_dir_all(game.join("romfs").join(d)).unwrap();
    }
    let ctx = ctx_with(&root, &[("TRIFORCE_OOTRR_EXE", Some(&exe.to_string_lossy()))]);
    let r = Randomizer::new(&ctx, None, Some(manager(&ctx, false)));
    Setup { _root: root, ctx, game, r, calls: tool.join("ootrr-calls.txt") }
}

fn rando_seeds() {
    let Setup { _root, ctx, game, r, calls } = rando_setup("rando-seeds");
    let cancel = Cancel::new();
    let s = r.schema(&cancel).unwrap();
    assert_eq!(15, s.settings.len(), "the settings, from the program's settings-dump");
    let mut values = s.with_preset("easy").unwrap();
    values.insert("starting_items".into(), json!(["hookshot"]));
    let lines: Mutex<Vec<String>> = Mutex::new(Vec::new());
    let on_line = |l: &str| lines.lock().unwrap().push(l.to_string());
    // (what a stopped build left: taken away by the next seed; never read by the game or listed)
    let mods_dir = game.join("mods");
    let left = mods_dir.join(format!("{MAKING}old1")).join("romfs").join("Event");
    std::fs::create_dir_all(&left).unwrap();
    std::fs::write(left.join("half.txt"), "half").unwrap();
    assert!(r.manager().list_game(&game, true).iter().all(|m| !m.path.contains(MAKING)), "a build folder is no mod");
    let made = r
        .make(&game, &s, &values, "Saturday race!", &RandoCosmetics::new("grouped", "off", "random", false), Some(&on_line), &cancel, Some("Easy"))
        .unwrap();
    let making = |dir: &Path| std::fs::read_dir(dir).unwrap().flatten().any(|e| e.file_name().to_string_lossy().starts_with(MAKING));
    assert!(!making(&mods_dir), "no build folder left, the old one taken away");
    assert_eq!("Easy", made.seed.preset, "the preset it went by, kept");
    let folder = mods_dir.join("~Randomizer Saturday race!");
    assert_eq!(folder, Path::new(&made.seed.mod_.path), "the seed's folder");
    assert!(made.seed.mod_.on, "on");
    assert_eq!(
        "flow of Saturday race!",
        std::fs::read_to_string(folder.join("romfs").join("Event").join("EventFlow").join("Dm_Kokiri_0000.bfevfl.zs")).unwrap(),
        "the seed's game files"
    );
    assert!(!folder.join("exefs").exists(), "the build's empty exefs is not kept");
    assert!(
        made.seed.seed_file().is_file() && std::fs::read_to_string(made.seed.spoiler()).unwrap() == "Spoiler of Saturday race!\n",
        "the seed file and spoiler beside it"
    );
    assert_eq!("OOTRR1-FAKE", &made.seed.settings[..11], "the settings string, from the seed file");
    let sent: Value = serde_json::from_str(&std::fs::read_to_string(made.seed.files().join("settings.json")).unwrap()).unwrap();
    let sent = sent.as_object().unwrap();
    assert_eq!("open", s_of(sent, "open_forest"), "the preset's values went to generate");
    assert_eq!(r#"["hookshot"]"#, js(&sent["starting_items"]), "and the changed one");
    assert!(!sent.contains_key("trials") && !sent.contains_key("triforce_count"), "only what differs from the defaults");
    {
        let l = lines.lock().unwrap();
        assert!(l.iter().any(|x| x == "Placing the items") && l.iter().any(|x| x == "changed 3 of 4 placed chests"), "progress lines: {l:?}");
    }
    let all_calls = std::fs::read_to_string(&calls).unwrap();
    let build: Vec<&str> = all_calls.lines().map(|l| l.split('\u{1f}').collect::<Vec<_>>()).rfind(|a| a[0] == "build").unwrap();
    assert_eq!(game.join("romfs").to_string_lossy(), build[2], "built from the game folder's romfs");
    assert_eq!(mods_dir.to_string_lossy(), build[3], "into its mods folder");
    assert!(build[4].starts_with(MAKING), "under a hidden name first: {}", build[4]);
    let opt = build[5..].join(" ");
    assert!(
        opt.contains("--host nx2navi") && opt.contains("--music grouped") && opt.contains("--colors random") && opt.contains("--no-title-logo"),
        "host and cosmetics: {opt}"
    );
    assert_eq!(
        Some("Randomizer \u{b7} Saturday race!".to_string()),
        mod_manager::read_info(&folder).and_then(|i| i.name),
        "its name on the Mods page"
    );
    let work = ctx.home().join("randomizer").join("work");
    assert!(!work.exists() || std::fs::read_dir(&work).unwrap().next().is_none(), "the work folder is cleaned");

    // ((Triforce, 12-05) OOTRR 0.9's zip of the mod, written beside it in the mods folder: taken away)
    let loose: Vec<String> = std::fs::read_dir(&mods_dir)
        .unwrap()
        .flatten()
        .filter(|e| e.path().is_file())
        .map(|e| e.file_name().to_string_lossy().into_owned())
        .collect();
    assert!(loose.is_empty(), "no zip (or anything else) left beside the seed: {}", loose.join(", "));
    assert_eq!(
        Some(format!("OOTRR {}", Ootrr::BUILTIN)),
        mod_manager::read_info(&folder).and_then(|i| i.author),
        "the OOTRR in use, as its author"
    );
    assert_eq!(Ootrr::BUILTIN, made.seed.version, "and as the version the seed keeps");
    // (a seed made with an older OOTRR has no mod.json: OOTRR 0.9 would merge it, on, into the next seed. It gets one first)
    std::fs::remove_file(folder.join("mod.json")).unwrap();

    // ((Triforce, 12-08) the Character page's colours, on while a seed is made, are not merged into it (OOTRR merged them and the
    // seed's copy then won over later colours), and are back in place after; one left aside by a build the launcher did not
    // live through goes back at the next left_overs)
    let colors = mods_dir.join("~Link colors").join("romfs").join("Tex");
    std::fs::create_dir_all(&colors).unwrap();
    std::fs::write(colors.join("Mt_Vest_Player_Child_Alb.bntx.zs"), "dyed").unwrap();
    // (a second seed: on, the first off; the same seed again gets a folder of its own)
    let second = r.make(&game, &s, &s.defaults(), "Saturday race!", &RandoCosmetics::default(), None, &cancel, None).unwrap();
    assert!(colors.join("Mt_Vest_Player_Child_Alb.bntx.zs").is_file(), "the colours back in the mods folder after the build");
    let aside_left =
        std::fs::read_dir(&game).unwrap().flatten().any(|e| e.file_name().to_string_lossy().starts_with(".colors-aside-"));
    assert!(!aside_left, "no colours' aside folder left after the build");
    let stray = game.join(".colors-aside-test").join("~Linkle colors").join("romfs");
    std::fs::create_dir_all(&stray).unwrap();
    r.left_overs(&mods_dir);
    assert!(mods_dir.join("~Linkle colors").join("romfs").is_dir(), "a folder left aside is put back");
    assert!(!game.join(".colors-aside-test").exists(), "and its aside folder taken away");
    std::fs::remove_dir_all(mods_dir.join("~Linkle colors")).unwrap();
    std::fs::remove_dir_all(mods_dir.join("~Link colors")).unwrap();
    assert_eq!("~Randomizer Saturday race! 2", second.seed.mod_.name, "the same seed's second folder");
    assert_eq!(
        "",
        std::fs::read_to_string(Path::new(&second.seed.mod_.path).join("merged.txt")).unwrap().trim(),
        "the seed that was on is not merged into the new one"
    );
    assert!(
        std::fs::read_to_string(mods_dir.join("-~Randomizer Saturday race!").join("mod.json")).unwrap().contains(SEED_DETAILS),
        "the older seed marked as a seed, in OOTRR's words"
    );
    let seeds = r.seeds(&game);
    assert_eq!(2, seeds.len(), "two seeds");
    assert_eq!(1, seeds.iter().filter(|x| x.mod_.on).count(), "one on");
    assert_eq!("~Randomizer Saturday race! 2", seeds.iter().find(|x| x.mod_.on).unwrap().mod_.name, "the new one");
    assert!(mods_dir.join("-~Randomizer Saturday race!").is_dir(), "the first switched off by its folder's name");
    r.use_(&game, seeds.iter().find(|x| !x.mod_.on).unwrap()).unwrap();
    let on_name = |r: &Randomizer| r.seeds(&game).into_iter().find(|x| x.mod_.on).map(|x| x.mod_.name);
    assert_eq!(Some("~Randomizer Saturday race!".to_string()), on_name(&r), "use: that one on, the other off");
    r.off(&game).unwrap();
    assert!(r.seeds(&game).iter().all(|x| !x.mod_.on), "off: every seed off");
    let two = r.seeds(&game).into_iter().find(|x| x.mod_.name == "~Randomizer Saturday race! 2").unwrap();
    r.remove(&game, &two).unwrap();
    assert_eq!(1, r.seeds(&game).len(), "removed");
    assert!(std::fs::read_dir(mods_dir.join(mods::REMOVED)).unwrap().flatten().any(|e| e.path().is_dir()), "into mods\\.removed");

    // (another mod that is on and carries one of the seed's files: the seed sorts after it and wins, unnumbered names after
    // "Randomizer" included (11-30, ticket 1576351134820470917: "Song of Time Age Swap" took the seed's event tables, its chests
    // stayed shut)
    let only = r.seeds(&game).into_iter().next().unwrap();
    r.use_(&game, &only).unwrap();
    let other = mods_dir.join("Song of Time Age Swap").join("romfs").join("RSDB");
    std::fs::create_dir_all(&other).unwrap();
    std::fs::write(other.join("EventSetting.Product.111.rstbl.byml.zs"), "other").unwrap();
    let the_seed = r.seeds(&game).into_iter().next().unwrap();
    let seed_rsdb = Path::new(&the_seed.mod_.path).join("romfs").join("RSDB");
    std::fs::create_dir_all(&seed_rsdb).unwrap();
    std::fs::write(seed_rsdb.join("EventSetting.Product.111.rstbl.byml.zs"), "seed's").unwrap();
    let rel = r.seeds(&game).into_iter().next().unwrap().mod_.rel;
    let shared = r.shared(&game, &rel);
    assert!(shared.len() == 1 && shared[0].0 == "Song of Time Age Swap" && !shared[0].2, "the seed wins its event table: {shared:?}");
    assert_eq!(
        "seed's",
        std::fs::read_to_string(r.manager().romfs_file(&game, "RSDB/EventSetting.Product.111.rstbl.byml.zs").unwrap()).unwrap(),
        "the file the game takes is the seed's"
    );
    // (a mod whose name sorts after ~ still can: that is said)
    let after = mods_dir.join("\u{dc}ber grass").join("romfs").join("Event").join("EventFlow");
    std::fs::create_dir_all(&after).unwrap();
    std::fs::write(after.join("Dm_Kokiri_0000.bfevfl.zs"), "other").unwrap();
    let rel = r.seeds(&game).into_iter().next().unwrap().mod_.rel;
    let shared = r.shared(&game, &rel);
    assert!(shared.iter().any(|x| x.0 == "\u{dc}ber grass" && x.2), "the other mod that wins a file: {shared:?}");
    std::fs::remove_dir_all(mods_dir.join("\u{dc}ber grass")).unwrap();
    std::fs::remove_dir_all(mods_dir.join("Song of Time Age Swap")).unwrap();

    // (a seed made before 11-30, "Randomizer <seed>": switched on, it gets the ~; one numbered on the Mods page keeps its place)
    assert_eq!(Some("~Randomizer Old".to_string()), Randomizer::on_name("-Randomizer Old"), "an old seed's folder");
    assert_eq!(None, Randomizer::on_name("-~Randomizer New"), "a new one keeps its name");
    assert_eq!(None, Randomizer::on_name("-04-Randomizer Ordered"), "a numbered one keeps its name");
    assert_eq!(None, Randomizer::on_name("-Tall grass"), "not a seed's name");
    let old_seed = mods_dir.join("-Randomizer Old");
    std::fs::create_dir_all(old_seed.join("romfs").join("Event")).unwrap();
    std::fs::write(old_seed.join("romfs").join("Event").join("x.zs"), "old").unwrap();
    std::fs::write(old_seed.join(MARKER), r#"{"seed":"Old"}"#).unwrap();
    let old = r.seeds(&game).into_iter().find(|x| x.seed == "Old").unwrap();
    let on_old = r.use_(&game, &old).unwrap();
    assert_eq!(mods_dir.join("~Randomizer Old"), on_old, "the old seed switched on under the ~ name");
    assert_eq!("Old", r.seeds(&game).into_iter().find(|x| x.mod_.on).unwrap().seed, "and it is the one on");
    let not_old = r.seeds(&game).into_iter().find(|x| x.seed != "Old").unwrap();
    r.use_(&game, &not_old).unwrap();
    let old = r.seeds(&game).into_iter().find(|x| x.seed == "Old").unwrap();
    r.remove(&game, &old).unwrap();

    // (a seed whose other seed cannot be switched off: it is made, and stays off; never two seeds on)
    let on_now = r.seeds(&game).into_iter().find(|x| x.mod_.on).unwrap();
    let blocker = mods_dir.join(format!("-{}", on_now.mod_.folder)); // (where switching it off would rename it to)
    std::fs::create_dir_all(&blocker).unwrap();
    let e = r.make(&game, &s, &s.defaults(), "Sunday", &RandoCosmetics::default(), None, &cancel, None).expect_err("the other seed cannot be switched off");
    let stuck = ootrr_error(&e);
    assert!(stuck.message.starts_with("Seed Sunday is made, but it stays off: "), "said: {}", stuck.message);
    assert_eq!(1, r.seeds(&game).iter().filter(|x| x.mod_.on).count(), "still one seed on");
    let sunday = r.seeds(&game).into_iter().find(|x| x.seed == "Sunday").unwrap();
    assert!(!sunday.mod_.on && sunday.mod_.folder == "-~Randomizer Sunday", "the new one is there, off: {}", sunday.mod_.folder);
    std::fs::remove_dir(&blocker).unwrap();
    r.use_(&game, &sunday).unwrap();
    assert_eq!("Sunday", r.seeds(&game).into_iter().find(|x| x.mod_.on).unwrap().seed, "and can be switched on once that is fixed");

    // (a seed's file is anyone's to write: its cosmetics are only ever the known ones, its texts kept short)
    let sunday = r.seeds(&game).into_iter().find(|x| x.seed == "Sunday").unwrap();
    let marker = Path::new(&sunday.mod_.path).join(MARKER);
    std::fs::write(
        &marker,
        format!(r#"{{"seed":"Sunday","music":"<img src=x onerror=alert(1)>","colors":"random","preset":"{}"}}"#, "p".repeat(500)),
    )
    .unwrap();
    let junk = r.seeds(&game).into_iter().find(|x| x.seed == "Sunday").unwrap();
    assert_eq!("off", junk.cosmetics.music, "an unknown music value: off");
    assert_eq!("random", junk.cosmetics.colors, "a known one kept");
    assert!(junk.preset.encode_utf16().count() <= 80, "a long preset name cut");
    std::fs::write(&marker, r#"["not an object"]"#).unwrap();
    assert!(r.seeds(&game).iter().all(|x| x.seed != "Sunday"), "a seed file that is no object: not listed as a seed");

    // (the kept choices)
    r.save_choices(&RandoChoices {
        values: Some(s.for_ootrr(&values)),
        seed: "abc".into(),
        cosmetics: RandoCosmetics::new("anywhere", "grouped", "random", false),
    });
    let back = r.load_choices();
    assert_eq!("abc", back.seed, "the seed text kept");
    assert_eq!(RandoCosmetics::new("anywhere", "grouped", "random", false), back.cosmetics, "the cosmetics kept");
    assert_eq!("open", s_of(&s.adopt(back.values.as_ref()), "open_forest"), "the values kept");
    let choices = ctx.home().join(WORK_FOLDER).join("choices.json");
    assert!(choices.is_file(), "kept in the launcher's randomizer folder (which the uninstall takes away)");
    for bad in ["[1,2]", "\"text\"", "5", r#"{"cosmetics":[1],"seed":5,"values":"x"}"#, r#"{"seed":"two\nlines"}"#, "{broken"] {
        std::fs::write(&choices, bad).unwrap();
        let b = r.load_choices();
        assert!(
            b.seed.is_empty() && b.values.is_none() && b.cosmetics == RandoCosmetics::default(),
            "a choices file that is not one: the defaults ({bad})"
        );
    }
    assert!(tf_logic::install::OWN_FOLDERS.contains(&WORK_FOLDER), "the uninstall takes the randomizer's folder away");
}

fn rando_failures() {
    let Setup { _root, ctx: _, game, r, calls: _ } = rando_setup("rando-fail");
    let root = game.parent().unwrap().to_path_buf();
    let mods_dir = game.join("mods");
    let cancel = Cancel::new();
    let s = r.schema(&cancel).unwrap();
    let e = r.make(&game, &s, &s.defaults(), "fail", &RandoCosmetics::default(), None, &cancel, None).expect_err("generate fails");
    assert_eq!("The randomizer stopped: no placement could be found", ootrr_error(&e).message, "OOTRR's own error");
    assert!(!mods_dir.join(Randomizer::folder_name("fail")).exists(), "no folder left");

    // (stopped while the build writes, a file of its own held open: the program is gone before its folder is taken away)
    let stop = Cancel::new();
    let on_line = |l: &str| {
        if l == "Writing flows" {
            stop.cancel();
        }
    };
    let e = r.make(&game, &s, &s.defaults(), "slow", &RandoCosmetics::default(), Some(&on_line), &stop, None).expect_err("stopped part way");
    assert!(cancel::is_cancelled(&e), "stopped part way: {e:#}");
    assert!(
        !mods_dir.join(Randomizer::folder_name("slow")).exists() && !mods_dir.join(format!("-{}", Randomizer::folder_name("slow"))).exists(),
        "a stopped build leaves no half-made seed"
    );
    let making = std::fs::read_dir(&mods_dir).map(|d| d.flatten().any(|e| e.file_name().to_string_lossy().starts_with(MAKING))).unwrap_or(false);
    assert!(!making, "nor its build folder (the file it held let go)");
    // ((12-06) a program OOTRR started is stopped with it (Kill(true)): nothing of the build left, the child gone)
    let stop = Cancel::new();
    let on_line = |l: &str| {
        if l == "Writing flows" {
            stop.cancel();
        }
    };
    let e = r.make(&game, &s, &s.defaults(), "slowkids", &RandoCosmetics::default(), Some(&on_line), &stop, None).expect_err("stopped");
    assert!(cancel::is_cancelled(&e), "stopped: {e:#}");
    let making = std::fs::read_dir(&mods_dir).map(|d| d.flatten().any(|e| e.file_name().to_string_lossy().starts_with(MAKING))).unwrap_or(false);
    assert!(!making, "its build folder taken away: the child's file let go too");
    let kid_pid = r.tool().exe().and_then(|x| std::fs::read_to_string(x.with_file_name("kid.pid")).ok()).unwrap_or_default();
    assert!(!kid_pid.is_empty(), "the child said who it was");
    assert!(!process_alive(kid_pid.trim().parse().unwrap()), "the child is gone with OOTRR");
    let e = r.make(&game, &s, &s.defaults(), "two\nlines", &RandoCosmetics::default(), None, &cancel, None).expect_err("a line break");
    ootrr_error(&e);
    let e = r.make(&game, &s, &s.defaults(), &"x".repeat(MAX_SEED + 1), &RandoCosmetics::default(), None, &cancel, None).expect_err("too long");
    ootrr_error(&e);
    let tool_exe = r.tool().exe().expect("the stand-in").to_string_lossy().into_owned();
    let full = ctx_with(&root, &[("TRIFORCE_OOTRR_EXE", Some(&tool_exe))]);
    full.set_free_bytes(Arc::new(|_: &Path| Some(10i64 << 20)));
    let cramped = Randomizer::new(&full, None, Some(manager(&full, false)));
    let e = cramped.make(&game, &s, &s.defaults(), "room", &RandoCosmetics::default(), None, &cancel, None).expect_err("a disk without room");
    let room = ootrr_error(&e);
    assert!(
        !room.message.is_empty() && !mods_dir.join(Randomizer::folder_name("room")).exists(),
        "refused before anything is written: {}",
        room.message
    );

    // (the check before a seed: what OOTRR refuses, in the settings' words; nothing written in the mods folder)
    let mut refused = s.defaults();
    refused.insert("bridge".into(), json!("tokens"));
    let says = "Rainbow Bridge is Tokens, which this build cannot apply yet (only Vanilla and Rewards work)";
    assert_eq!(Some(says.to_string()), r.check(&s, &refused, &cancel).unwrap(), "refused");
    assert_eq!(None, r.check(&s, &s.defaults(), &cancel).unwrap(), "the defaults can be made");
    assert!(!mods_dir.exists() || std::fs::read_dir(&mods_dir).unwrap().next().is_none(), "the check writes no seed");

    // (a program that cannot be started is no answer about the settings: it fails, and is asked again next time)
    let not_yet = root.join("not-yet").join("ootrr.exe");
    let nctx = ctx_with(&root, &[("TRIFORCE_OOTRR_EXE", Some(&not_yet.to_string_lossy()))]);
    let nr = Randomizer::new(&nctx, None, Some(manager(&nctx, false)));
    let e = nr.check(&s, &refused, &cancel).expect_err("no program");
    assert!(ootrr_error(&e).exit.is_none(), "not a refusal of OOTRR's");
    std::fs::create_dir_all(not_yet.parent().unwrap()).unwrap();
    std::fs::write(&not_yet, "not a program").unwrap();
    let e = nr.check(&s, &refused, &cancel).expect_err("a program that cannot be started");
    let bad = ootrr_error(&e);
    assert!(bad.exit.is_none() && bad.message.starts_with("The randomizer could not be started"), "said: {}", bad.message);
    copy_self(not_yet.parent().unwrap(), "ootrr.exe");
    assert_eq!(Some(says.to_string()), nr.check(&s, &refused, &cancel).unwrap(), "asked again: OOTRR's answer");

    let (values, warnings) = r.decode(&s, "OOTRR1-ABC", &cancel).unwrap();
    assert_eq!("tokens", s_of(&values, "bridge"), "a settings string read by OOTRR");
    assert_eq!("6", js(&values["trials"]), "a value it would refuse: the default");
    assert_eq!(2, warnings.len(), "its warning, and the value it would refuse: {}", warnings.join(" | "));
    assert!(warnings[1].starts_with("Trials: 99 cannot be used"), "which one: {}", warnings[1]);
    ootrr_error(&r.decode(&s, "hello there", &cancel).expect_err("not a settings string"));
    let nope = r.decode(&s, "NOPE", &cancel).expect_err("OOTRR refuses it");
    // ((Triforce, 12-05) a string OOTRR will not read (often one from another OOTRR version): said so, with its words)
    let nope = &ootrr_error(&nope).message;
    assert!(
        nope.starts_with(&format!(
            "OOTRR {} could not read that settings string (format: settings string has a bad length or stray bits)",
            Ootrr::BUILTIN
        )) && nope.contains("another OOTRR version"),
        "said: {nope}"
    );

    let rctx = ctx_with(&root, &[("TRIFORCE_OOTRR_EXE", Some(&tool_exe))]);
    let running = Randomizer::new(&rctx, None, Some(manager(&ctx(&root), true)));
    ootrr_error(&running.make(&game, &s, &s.defaults(), "x", &RandoCosmetics::default(), None, &cancel, None).expect_err("the game runs"));
    std::fs::remove_dir(game.join("romfs").join("Banc")).unwrap();
    let e = r.make(&game, &s, &s.defaults(), "x", &RandoCosmetics::default(), None, &cancel, None).expect_err("no complete romfs");
    assert!(ootrr_error(&e).message.contains("romfs"), "it says so");
}

// ---------------- ((Triforce, 12-05) OOTRR's own updates ----------------

/// OOTRR 0.9.0's SHA256SUMS.txt, as its release carries it.
const SUMS_090: &str = "e113689ee7619a2aaf1c7b0f60e26e02f4fb2edeced2ac060de5ee5340e329b0  OOTRR-0.9.0-linux-amd64.deb
cf19121c0fd55cf538c5e24b3170ec1d91a413dcf33925c67a46dcbf1d41e8e7  OOTRR-0.9.0-linux-x86_64.tar.gz
98df28a659f2d626b7043c2ca84f7bdcf410d041adf045ba934c7abda2988cc7  OOTRR-0.9.0-macos-universal.pkg
3bbf4adaf8c746592e28acfd32f15448830ead923f1e1a9c2a087e2face46f1d  OOTRR-0.9.0-windows-x64-portable.zip
9009ea655487510e96e296cc8389087719b02cbb6a93329f311d1fec4d50a58a  OOTRR-0.9.0-windows-x64-setup.exe

";

fn a(name: &str) -> OotrrAsset {
    OotrrAsset::new(name, 100, None)
}

fn rando_update_rules() {
    let cmp = |x: &str, y: &str| Ootrr::compare_versions(Some(x), Some(y));
    // (versions: number by number, a v in front taken; anything else is no version)
    assert!(cmp("0.10.0", "0.9.0") > 0, "0.10.0 is newer than 0.9.0 (numbers, not text)");
    assert!(cmp("0.9.0", "0.10.0") < 0, "and 0.9.0 older");
    assert_eq!(0, cmp("v0.9.0", "0.9.0"), "a v in front");
    assert_eq!(0, cmp("1.0", "1.0.0"), "1.0 is 1.0.0");
    assert!(cmp("0.9.1", "0.9.0") > 0 && cmp("1.0.0", "0.99.99") > 0, "the first number that differs decides");
    for bad in ["0.9.0-rc1", "nightly-123", "", "v", "0..9", "0.9.0.1.2", "../0.9"] {
        assert!(Ootrr::parse_version(Some(bad)).is_none(), "no version: {bad}");
    }
    assert!(cmp("0.9.0", "nightly") > 0, "a version is newer than no version");
    assert_eq!(Some(vec![0, 10, 0]), Ootrr::parse_version(Some("v0.10.0")), "the numbers");

    // (SHA256SUMS.txt as sha256sum writes it, OOTRR's own)
    let sums = OotrrUpdates::parse_sums(SUMS_090);
    assert_eq!(5, sums.len(), "five files");
    assert_eq!(Ootrr::windows().sha256, sums["OOTRR-0.9.0-windows-x64-portable.zip"], "the built-in Windows pin is its release's sum");
    assert_eq!(Ootrr::linux().sha256, sums["OOTRR-0.9.0-linux-x86_64.tar.gz"], "and the Linux one");
    let odd = OotrrUpdates::parse_sums(&format!(
        "# a comment\r\n{} *bin.zip\r\n{}  ./dot.zip\nnot a line\n{}  twice.zip\n{}  twice.zip\n{}  short.zip\n",
        "A".repeat(64),
        "b".repeat(64),
        "c".repeat(64),
        "d".repeat(64),
        "e".repeat(63)
    ));
    assert_eq!("a".repeat(64), odd["bin.zip"], "the binary mark, and upper case read as lower");
    assert_eq!("b".repeat(64), odd["dot.zip"], "./ in front");
    assert!(
        !odd.contains_key("twice.zip") && !odd.contains_key("short.zip") && odd.len() == 2,
        "a file with two sums, and a sum too short: left out"
    );

    // (the file for each system, by its name)
    let assets = [
        a("OOTRR-0.9.0-linux-amd64.deb"),
        a("OOTRR-0.9.0-linux-x86_64.tar.gz"),
        a("OOTRR-0.9.0-macos-universal.pkg"),
        a("OOTRR-0.9.0-windows-x64-portable.zip"),
        a("OOTRR-0.9.0-windows-x64-setup.exe"),
        a("SHA256SUMS.txt"),
    ];
    let pick = |list: &[OotrrAsset], windows: bool| OotrrUpdates::pick(list, windows).map(|x| x.name.clone());
    assert_eq!(Some("OOTRR-0.9.0-windows-x64-portable.zip".to_string()), pick(&assets, true), "Windows: the portable zip");
    assert_eq!(Some("OOTRR-0.9.0-linux-x86_64.tar.gz".to_string()), pick(&assets, false), "Linux: the tar.gz");
    assert_eq!(
        Some("OOTRR-1.0.0-windows-x64.zip".to_string()),
        pick(&[a("OOTRR-1.0.0-windows-x64-setup.exe"), a("OOTRR-1.0.0-windows-x64.zip")], true),
        "no portable zip: the plain one"
    );
    assert_eq!(None, pick(&[a("OOTRR-1.0.0-windows-x64-setup.exe"), a("OOTRR-1.0.0-linux-amd64.deb")], true), "only an installer: none");
    assert_eq!(None, pick(&[a("a-windows-x64-portable.zip"), a("b-windows-x64-portable.zip")], true), "two that fit: none");
    assert_eq!(None, pick(&[], false), "nothing");

    // (GitHub's answer: the tag, pre-release and draft, each file with its size and digest)
    let json = format!(
        r#"{{"tag_name":"v0.10.0","prerelease":false,"draft":false,"assets":[{{"name":"OOTRR-0.10.0-windows-x64-portable.zip","size":6407550,"digest":"sha256:{}","uploader":{{"login":"x"}}}},{{"name":"../evil.zip","size":1}},{{"name":"OOTRR-0.10.0-linux-x86_64.tar.gz","size":5}}]}}"#,
        "F".repeat(64)
    );
    let rel = OotrrUpdates::parse_release(&json).unwrap();
    assert_eq!("0.10.0", rel.version, "the version, from the tag");
    assert_eq!("v0.10.0", rel.tag, "the tag");
    assert!(!rel.prerelease, "a release");
    assert_eq!(2, rel.assets.len(), "its files (a name with a path left out)");
    assert_eq!(Some("f".repeat(64)), rel.assets[0].sha256, "GitHub's digest");
    assert_eq!(6407550, rel.assets[0].size, "its size");
    assert_eq!(None, rel.assets[1].sha256, "no digest");
    assert!(OotrrUpdates::parse_release(&json.replace(r#""prerelease":false"#, r#""prerelease":true"#)).unwrap().prerelease, "a pre-release");
    assert!(OotrrUpdates::parse_release(&json.replace(r#""draft":false"#, r#""draft":true"#)).unwrap().prerelease, "a draft counts as one");
    assert_eq!(None, OotrrUpdates::parse_release(&json.replace("v0.10.0", "nightly-2026-12-04")), "a tag that is no version");
    assert_eq!(None, OotrrUpdates::parse_release(r#"{"message":"Not Found"}"#), "no release");
    assert_eq!(None, OotrrUpdates::parse_release("<html>"), "not JSON");
    assert_eq!(Some("0.10.0"), OotrrUpdates::newer(Some(&rel), "0.9.0").map(|r| r.version.as_str()), "newer than the one in use: offered");
    assert_eq!(None, OotrrUpdates::newer(Some(&rel), "0.10.0"), "the same: not offered");
    assert_eq!(None, OotrrUpdates::newer(Some(&rel), "0.11.0"), "older: not offered");
    let pre = OotrrRelease { prerelease: true, ..rel.clone() };
    assert_eq!(None, OotrrUpdates::newer(Some(&pre), "0.9.0"), "a pre-release: never offered");

    // (the kept line: read back, or nothing)
    let pin = OotrrPin::new("0.10.0", "v0.10.0", OotrrFile::new("OOTRR-0.10.0-windows-x64-portable.zip", 6407550, "a".repeat(64)));
    assert_eq!(Some(pin.clone()), OotrrPin::parse(Some(&pin.to_setting())), "kept and read back");
    let line = pin.to_setting();
    for bad in [
        String::new(),
        "0.10.0".to_string(),
        line.replace("6407550", "-1"),
        line.replace("0.10.0|v0.10.0", "x|vx"),
        line.replace("|v0.10.0|", "|v0.11.0|"),
        line.replace("OOTRR-0.10.0", "../OOTRR"),
        format!("{line}|more"),
    ] {
        assert!(OotrrPin::parse(Some(&bad)).is_none(), "not a kept release: {bad}");
    }
}

/// A SHA256SUMS.txt line for a file (its name, its right sum) as a check wants it.
type SumsLine = dyn Fn(&str, &str) -> String;

/// A fake OOTRR release on the test server: its zip (the program and its papers, one folder down) for Windows, its tar.gz for
/// Linux, its SHA256SUMS.txt (sums: what it says for this system's file; None: the right ones) and GitHub's answer for it as
/// the latest.
fn fake_release(server: &FakeServer, version: &str, prerelease: bool, sums: Option<&SumsLine>) {
    let top = format!("OOTRR-{version}-windows-x64-portable/");
    let program = format!("PROGRAM {version}");
    let zip = zip_texts(&[
        (&format!("{top}ootrr.exe"), &program),
        (&format!("{top}LICENSE"), "GPL"),
        (&format!("{top}portable.txt"), "portable"),
        (&format!("{top}data/cache.bin"), "no"),
    ]);
    let lt = format!("ootrr-{version}-linux-x86_64/");
    let tgz = tar_gz(&[(&format!("{lt}ootrr"), &program), (&format!("{lt}install.sh"), "no")]);
    let sha = |b: &[u8]| hex(&Sha256::digest(b));
    let (zn, tn) = (format!("OOTRR-{version}-windows-x64-portable.zip"), format!("OOTRR-{version}-linux-x86_64.tar.gz"));
    server.add(&format!("/rel/{zn}"), &zip);
    server.add(&format!("/rel/{tn}"), &tgz);
    // (the C# check's sums replace the zip's line: here this system's file's, so the check is the same on Linux)
    let mine = if cfg!(windows) { zn.as_str() } else { tn.as_str() };
    let line = |name: &str, b: &[u8]| match sums {
        Some(f) if name == mine => f(name, &sha(b)),
        _ => format!("{}  {name}", sha(b)),
    };
    let text = format!("{}\n{}\n{}  OOTRR-{version}-windows-x64-setup.exe\n", line(&zn, &zip), line(&tn, &tgz), "0".repeat(64));
    server.add_with("/rel/SHA256SUMS.txt", text.as_bytes(), "text/plain", 200);
    server.add_text(
        "/api/latest",
        &format!(
            r#"{{"tag_name":"v{version}","prerelease":{prerelease},"assets":[{{"name":"{zn}","size":{}}},{{"name":"{tn}","size":{}}},{{"name":"OOTRR-{version}-windows-x64-setup.exe","size":9}},{{"name":"SHA256SUMS.txt","size":{}}}]}}"#,
            zip.len(),
            tgz.len(),
            text.len()
        ),
    );
}

fn days(d: f64) -> chrono::Duration {
    chrono::Duration::milliseconds((d * 86_400_000.0) as i64)
}

fn rando_update() {
    let server = FakeServer::new();
    let root = new_root("rando-update");
    // (the stand-in program answers for the new release: the program unpacked from the fake zip is only its text. Beside it,
    // fake-schema.json is the settings-dump of another OOTRR)
    let fake = root.join("fake-ootrr");
    let fake_exe = copy_self(&fake, "ootrr.exe").to_string_lossy().into_owned();
    let rel = format!("{}/rel", server.url());
    let api = format!("{}/api/latest", server.url());
    let env = [("TRIFORCE_OOTRR_URL", Some(rel.as_str())), ("TRIFORCE_OOTRR_RELEASE_API", Some(api.as_str())), ("TRIFORCE_OOTRR_EXE", Some(fake_exe.as_str()))];
    let ctx = ctx_with(&root, &env);
    let http = download::create_http();
    let cancel = Cancel::new();
    let up = OotrrUpdates::new(&ctx, None);
    assert_eq!(Ootrr::BUILTIN, Ootrr::in_use(&ctx).version, "a fresh install: the built-in OOTRR");
    assert_eq!(Ootrr::BUILTIN, Ootrr::new(&ctx, None, None).version(), "and the program is that one");
    let now = chrono::Utc::now;
    assert!(up.due(now()), "never asked: the page asks");

    // (a pre-release is the latest: never offered; asked once a day)
    fake_release(&server, "0.9.5", true, None);
    let pre = up.check(&http, &cancel).unwrap();
    assert!(pre.prerelease && OotrrUpdates::newer(Some(&pre), Ootrr::BUILTIN).is_none(), "a pre-release is not offered");
    assert!(!up.due(now()) && up.due(now() + days(1.01)), "asked: not again for a day");
    assert_eq!(Some("0.9.5".to_string()), up.cached().latest.map(|r| r.version), "the answer kept");
    ootrr_error(&up.update(&http, &pre, None, None, &cancel).expect_err("a pre-release is not taken either"));

    // (GitHub's limit, an answer that is not one, no connection: said plainly, nothing changed)
    server.add_with("/api/latest", br#"{"message":"API rate limit exceeded"}"#, "application/json", 403);
    server.header("/api/latest", "X-RateLimit-Remaining", "0");
    server.header("/api/latest", "X-RateLimit-Reset", &(now() + chrono::Duration::minutes(30)).timestamp().to_string());
    let e = up.check(&http, &cancel).expect_err("GitHub's rate limit");
    let limit = &ootrr_error(&e).message;
    assert!(limit.contains("rate limit") && limit.contains("Try again after"), "said: {limit}");
    assert!(!up.due(now()) && up.due(now() + days(1.01)), "a check that failed after one that worked: the day still counts");
    server.add_with("/api/latest", br#"{"message":"slow down"}"#, "application/json", 429);
    let e = up.check(&http, &cancel).expect_err("429");
    assert!(ootrr_error(&e).message.contains("rate limit"), "429 is the limit too");
    server.add_with("/api/latest", b"<html>", "text/html", 200);
    let e = up.check(&http, &cancel).expect_err("not JSON");
    assert!(ootrr_error(&e).message.contains("could not be read"), "an answer that is no release");
    let offline_root = new_root("rando-update-offline");
    let offline_env = [env[0], ("TRIFORCE_OOTRR_RELEASE_API", Some("http://127.0.0.1:1/latest")), env[2]];
    let offline = OotrrUpdates::new(&ctx_with(&offline_root, &offline_env), None);
    let e = offline.check(&http, &cancel).expect_err("no connection");
    let off = &ootrr_error(&e).message;
    assert!(off.contains("are you online"), "said: {off}");
    assert!(
        !offline.due(now()) && offline.due(now() + days(1.01 / 24.0)),
        "never checked, and that failed: again in an hour, not at once"
    );
    assert_eq!(Ootrr::BUILTIN, Ootrr::in_use(&ctx).version, "still the built-in one");

    // (a release whose file is not what its SHA256SUMS.txt says: refused, deleted, nothing installed)
    let downloads = ctx.downloads_folder().join("ootrr");
    let empty = |d: &Path| !d.exists() || std::fs::read_dir(d).unwrap().next().is_none();
    fake_release(&server, "0.10.0", false, Some(&|name: &str, _: &str| format!("{}  {name}", "a".repeat(64))));
    let r10 = up.check(&http, &cancel).unwrap();
    assert_eq!(
        Some("0.10.0"),
        OotrrUpdates::newer(Some(&r10), &Ootrr::in_use(&ctx).version).map(|r| r.version.as_str()),
        "0.10.0 is offered over 0.9.0"
    );
    let e = up.update(&http, &r10, None, None, &cancel).expect_err("a bad hash");
    let bad = &ootrr_error(&e).message;
    assert!(bad.contains("SHA-256"), "said: {bad}");
    let mut dot_new = Ootrr::folder_of(&ctx, "0.10.0").into_os_string();
    dot_new.push(".new");
    assert!(
        !Ootrr::folder_of(&ctx, "0.10.0").exists() && !Path::new(&dot_new).exists() && empty(&downloads),
        "nothing kept of it"
    );
    assert_eq!(None, Ootrr::remembered(&ctx), "nothing remembered");
    assert_eq!(Ootrr::BUILTIN, Ootrr::new(&ctx, None, None).version(), "the old one stays");

    // (GitHub's digest and the sums disagree; the sums do not list the file; the release has no file for this system)
    fake_release(&server, "0.10.0", false, None);
    let digest = OotrrRelease {
        assets: r10.assets.iter().map(|x| OotrrAsset { sha256: Some("b".repeat(64)), ..x.clone() }).collect(),
        ..r10.clone()
    };
    let e = up.update(&http, &digest, None, None, &cancel).expect_err("digests");
    assert!(ootrr_error(&e).message.contains("two different checksums"), "GitHub's digest counts");
    fake_release(&server, "0.10.0", false, Some(&|_: &str, _: &str| String::new()));
    let e = up.update(&http, &r10, None, None, &cancel).expect_err("not in the sums");
    assert!(ootrr_error(&e).message.contains("lists no checksum"), "a file the sums do not list");
    let mac = OotrrRelease { assets: vec![a("OOTRR-0.10.0-macos-universal.pkg")], ..r10.clone() };
    let e = up.update(&http, &mac, None, None, &cancel).expect_err("no file");
    assert!(ootrr_error(&e).message.contains("has no download for"), "no file for this system");

    // (a release whose settings this launcher cannot read: unpacked, tried, taken away again; the old one stays)
    fake_release(&server, "0.10.0", false, None);
    let own_schema = fake.join("fake-schema.json");
    std::fs::write(&own_schema, SCHEMA.replace(r#""schema_version":1"#, r#""schema_version":2"#).replace('\n', " ")).unwrap();
    let steps: Mutex<Vec<String>> = Mutex::new(Vec::new());
    let on_step = |s: &str| steps.lock().unwrap().push(s.to_string());
    let e = up.update(&http, &r10, None, Some(&on_step), &cancel).expect_err("a schema it cannot read");
    let schema_says = &ootrr_error(&e).message;
    assert!(schema_says.contains("settings schema is 2") && schema_says.contains("taken away again"), "said: {schema_says}");
    {
        let steps = steps.lock().unwrap();
        assert!(steps.iter().any(|s| s == "Downloading") && steps.iter().any(|s| s == "Trying it"), "it was downloaded and tried: {}", steps.join(", "));
    }
    assert!(!Ootrr::folder_of(&ctx, "0.10.0").exists(), "its folder gone");
    assert_eq!(None, Ootrr::remembered(&ctx), "not remembered");
    assert_eq!(Ootrr::BUILTIN, Ootrr::new(&ctx, None, None).version(), "the old one stays in use");
    std::fs::write(&own_schema, r#"{"schema_version":1}"#).unwrap();
    let e = up.update(&http, &r10, None, None, &cancel).expect_err("no settings");
    assert!(ootrr_error(&e).message.contains("could not be read by this launcher"), "a dump without settings");
    std::fs::remove_file(&own_schema).unwrap();

    // (the update: downloaded, checked, unpacked as the built-in one is, tried, remembered)
    let fracs: Mutex<Vec<f64>> = Mutex::new(Vec::new());
    let on_progress = |p: download::DownloadProgress| fracs.lock().unwrap().push(p.fraction);
    let pin = up.update(&http, &r10, Some(&on_progress), None, &cancel).unwrap();
    assert_eq!("0.10.0", pin.version, "updated");
    assert_eq!(Some(pin.clone()), Ootrr::remembered(&ctx), "remembered in the launcher's settings");
    let now_tool = Ootrr::new(&ctx, None, None);
    assert_eq!("0.10.0", now_tool.version(), "the program in use is the new one");
    assert!(
        now_tool.installed()
            && std::fs::read_to_string(now_tool.folder().join(now_tool.exe_name())).unwrap().starts_with("PROGRAM 0.10.0"),
        "unpacked into its own folder"
    );
    assert!(!now_tool.folder().join("cache.bin").exists(), "only the program's own files");
    {
        let fracs = fracs.lock().unwrap();
        assert!(!fracs.is_empty() && fracs[fracs.len() - 1] == 1.0, "its download's progress: {fracs:?}");
    }
    assert!(empty(&downloads), "the download is gone once unpacked");
    assert_eq!(None, OotrrUpdates::newer(Some(&r10), now_tool.version()), "nothing newer to offer now");
    let calls = std::fs::read_to_string(fake.join("ootrr-calls.txt")).unwrap();
    assert!(calls.lines().any(|l| l.starts_with("generate\u{1f}")), "a seed tried with its defaults");

    // (the launcher started again: the remembered one is used; a seed made now keeps its version)
    let again = ctx_with(&root, &env);
    assert_eq!("0.10.0", Ootrr::in_use(&again).version, "after a restart: still 0.10.0");
    assert!(Ootrr::new(&again, None, None).installed(), "and its program is there");
    let game = root.join("game");
    for d in ["Pack", "Banc", "Event", "System"] {
        std::fs::create_dir_all(game.join("romfs").join(d)).unwrap();
    }
    let rr = Randomizer::new(&again, None, Some(manager(&again, false)));
    let sch = rr.schema(&cancel).unwrap();
    let made = rr.make(&game, &sch, &sch.defaults(), "after", &RandoCosmetics::default(), None, &cancel, None).unwrap();
    assert_eq!("0.10.0", made.seed.version, "a seed made now says 0.10.0");
    let marker = Path::new(&made.seed.mod_.path).join(MARKER);
    std::fs::write(&marker, std::fs::read_to_string(&marker).unwrap().replace("0.10.0", "0.8.2")).unwrap();
    let seeds = rr.seeds(&game);
    assert!(seeds.len() == 1 && seeds[0].version == "0.8.2", "a seed made before keeps the version it was made with");

    // (a newer Triforce brings a built-in OOTRR newer than the one remembered: the built-in one; a kept line that is no
    // release: the built-in one)
    let older = OotrrPin { version: "0.8.9".into(), tag: "v0.8.9".into(), ..pin.clone() };
    Ootrr::remember(&again, Some(&older)).unwrap();
    assert_eq!(Ootrr::BUILTIN, Ootrr::in_use(&again).version, "an older remembered one gives way to the built-in one");
    again.settings().set(setting_names::OOTRR, &format!("0.99.0|v0.99.0|../../evil.exe|5|{}", "a".repeat(64))).unwrap();
    assert_eq!(Ootrr::BUILTIN, Ootrr::in_use(&again).version, "a kept line that is not one: the built-in one");
    Ootrr::remember(&again, Some(&pin)).unwrap();

    // (back to the built-in one: forgotten, its folder gone)
    OotrrUpdates::new(&again, None).use_builtin().unwrap();
    assert_eq!(None, Ootrr::remembered(&again), "forgotten");
    assert_eq!(Ootrr::BUILTIN, Ootrr::new(&again, None, None).version(), "the built-in one in use");
    assert!(!Ootrr::folder_of(&again, "0.10.0").exists(), "the updated one's folder taken away");
}
