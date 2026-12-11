//! Ports `launcher/LogicTests/Tests.Core.cs`: settings, the benchmark's rules, the color, startup, install and uninstall, the
//! report, languages. Checks of Windows' own paths, registry.txt and shortcuts run on Windows only, as the C# does.

use std::collections::HashMap;
use std::path::Path;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::Arc;
use std::time::Duration;

use anyhow::Result;
use serde_json::Value;
use tf_logic::bench_advice::{self, Goal, Limit, Pc, Verdict};
use tf_logic::benchmark::{self, BenchRun, Benchmark, HelperHalves, PlaceResult, RunSpec};
use tf_logic::build_info;
use tf_logic::guard::instance;
use tf_logic::guard::report;
use tf_logic::install::{self, Installer, Uninstaller};
use tf_logic::languages;
use tf_logic::launcher_color::{self, LauncherColorChoice};
use tf_logic::platform::linux_platform::LinuxPlatform;
use tf_logic::platform::settings::{setting_names, IniSettingsStore, Settings, SettingsStore};
use tf_logic::saves::Saves;
use tf_logic::startup::{self, StartArgs, StartScreen};
use tf_logic::{Cancel, Platform};

use crate::harness::*;

fn lines_of(path: &Path) -> Vec<String> {
    read(path).lines().map(str::to_string).collect()
}

// ---- settings ----

pub fn settings_test_root() -> Result<()> {
    if !cfg!(windows) {
        return Ok(()); // (registry.txt: Windows' values in a test run)
    }
    let root = new_root("settings");
    let c = ctx(&root);
    c.settings().set_game_folder(Some(r"D:\Games\Triforce"))?;
    c.settings().set_language(Some("de"))?;
    c.settings().set_dlss(true)?;
    c.settings().set("Language", "fr")?;
    c.platform().settings().set_uninstall("InstallLocation", &s(&root))?;
    c.platform().settings().set_uninstall_number("NoModify", 1)?;
    let again = ctx(&root);
    equal(Some(r"D:\Games\Triforce".to_string()), again.settings().game_folder(), "GameFolder read back")?;
    equal(Some("fr".to_string()), again.settings().language(), "the last value for a name wins")?;
    check(again.settings().dlss(), "Dlss read back")?;
    equal(40, again.settings().music_volume(), "music volume default")?;
    again.settings().set_music_volume(250)?;
    equal(100, ctx(&root).settings().music_volume(), "volume clamped")?;
    let lines = lines_of(&root.join("registry.txt"));
    check(lines.iter().any(|l| l == r"Software\Triforce\GameFolder=D:\Games\Triforce"), format!("the old Setup's line format: {}", lines.join(" / ")))?;
    check(lines.iter().any(|l| l == r"Software\Microsoft\Windows\CurrentVersion\Uninstall\Triforce\NoModify=1"), "uninstall entry lines")?;
    equal(1, lines.iter().filter(|l| l.starts_with(r"Software\Triforce\Language=")).count(), "one line per name after a write")?;
    again.platform().settings().remove_all();
    equal(None, ctx(&root).settings().language(), "settings removed")?;
    equal(Some(s(&root)), ctx(&root).platform().settings().get_uninstall("InstallLocation"), "uninstall entry kept until removed")?;
    let snap = ctx(&root);
    snap.set_no_writes(true);
    snap.settings().set_language(Some("ja"))?;
    equal(None, ctx(&root).settings().language(), "NoWrites writes nothing")
}

pub fn bench_skipped() -> Result<()> {
    let root = new_root("benchskip");
    let f = root.join("results.json");
    write(&f, "{\"version\":1,\"stopped\":false,\"scenes\":[{\"name\":\"Hyrule Field\",\"avg\":60,\"low1\":50,\"frametimes_ms\":[16.6]}],\"skipped\":[\"Lake Hylia\"],\"settings\":{}}");
    let run = Benchmark::read_results(&f, Duration::from_secs(1))?;
    equal(1, run.scenes.len(), "the measured place")?;
    equal(vec!["Lake Hylia".to_string()], run.skipped.clone(), "the place left out")?;
    check(Benchmark::skipped_note(&run.skipped).contains("Lake Hylia was left out"), "the verdict's note")?;
    equal(String::new(), Benchmark::skipped_note(&[]), "no note without one")?;
    write(&f, "{\"version\":1,\"stopped\":false,\"scenes\":[]}");
    equal(0, Benchmark::read_results(&f, Duration::ZERO)?.skipped.len(), "an older game's results: none")
}

fn p(name: &str, avg: f64, low: f64) -> PlaceResult {
    PlaceResult { place: name.into(), average_fps: avg, one_percent_low: low, ..Default::default() }
}

pub fn bench_helpers() -> Result<()> {
    let root = new_root("benchhelpers");
    let f = root.join("results.json");
    // (as host/hos_bench.c writes it with HOS_BENCH_HELPERS=1: the scene's own figures are the "off" half's)
    write(
        &f,
        &(String::from("{\"version\":1,\"stopped\":false,\"scenes\":[")
            + "{\"name\":\"Hyrule Field\",\"avg\":80.2,\"low1\":55,\"frametimes_ms\":[12.5],\"helpers\":{\"first\":\"off\","
            + "\"off\":{\"avg\":80.2,\"low1\":55,\"frametimes_ms\":[12.5]},\"on\":{\"avg\":75.3,\"low1\":52,\"frametimes_ms\":[13.3,13.4]}}},"
            + "{\"name\":\"Castle Town Market\",\"avg\":71.4,\"low1\":40,\"frametimes_ms\":[14],\"helpers\":{\"first\":\"on\","
            + "\"off\":{\"avg\":71.4,\"low1\":40,\"frametimes_ms\":[14]},\"on\":{\"avg\":64.4,\"low1\":36,\"frametimes_ms\":[15.5]}}}],"
            + "\"skipped\":[],\"helper_test\":{\"threads\":3},\"settings\":{}}"),
    );
    let run = Benchmark::read_results(&f, Duration::from_secs(1))?;
    equal(Some(3), run.helper_threads, "the threads tested")?;
    let field = run.scenes[0].helpers.clone();
    check(field.as_ref().is_some_and(|h| h.off_fps == 80.2 && h.on_fps == 75.3 && !h.on_first && h.on_times.len() == 2), "the Field's halves")?;
    check(run.scenes[1].helpers.as_ref().is_some_and(|h| h.on_first), "the order, turned in the second place")?;
    equal(-1, field.map(|h| h.verdict()).unwrap_or(0), "6 % slower with them: slower")?;
    // the suggestion: slower everywhere, Off; from Automatic (the file without the line is Automatic too)
    let none: HashMap<String, i32> = HashMap::new();
    let off = Benchmark::recommend_helpers(&none, &run.scenes).ok_or_else(|| fail("a suggestion"))?;
    check(off.key == benchmark::K_HELPERS && off.from == benchmark::HELPERS_AUTOMATIC && off.to == benchmark::HELPERS_OFF, "slower everywhere: Off")?;
    check(Benchmark::helper_note(&run).contains("faster nowhere"), "the verdict says so")?;
    let ph = |n: &str, off_fps: f64, on_fps: f64| PlaceResult {
        helpers: Some(HelperHalves { off_fps, off_low: off_fps * 0.8, on_fps, on_low: on_fps * 0.8, on_first: false, ..Default::default() }),
        ..p(n, off_fps, off_fps * 0.8)
    };
    let row = |v: i32| HashMap::from([(benchmark::K_HELPERS.to_string(), v)]);
    let faster = vec![ph("Hyrule Field", 70.0, 80.0), ph("Kokiri Forest", 60.0, 66.0)];
    equal(Some(benchmark::HELPERS_AUTOMATIC), Benchmark::recommend_helpers(&none, &faster).map(|c| c.to), "faster everywhere: Automatic stays")?;
    equal(Some(benchmark::HELPERS_AUTOMATIC), Benchmark::recommend_helpers(&row(0), &faster).map(|c| c.to), "from Off: Automatic")?;
    equal(Some(2), Benchmark::recommend_helpers(&row(2), &faster).map(|c| c.to), "a fixed count stays")?;
    let mixed = vec![ph("Hyrule Field", 70.0, 80.0), ph("Kokiri Forest", 66.0, 60.0)];
    equal(Some(benchmark::HELPERS_AUTOMATIC), Benchmark::recommend_helpers(&row(0), &mixed).map(|c| c.to), "mixed: Automatic decides")?;
    let run_of = |scenes: Vec<PlaceResult>, threads: Option<i32>| BenchRun { scenes, helper_threads: threads, ..Default::default() };
    check(Benchmark::helper_note(&run_of(mixed.clone(), Some(3))).contains("Automatic decides"), "mixed: said")?;
    let close = vec![ph("Hyrule Field", 70.0, 71.0), ph("Kokiri Forest", 66.0, 65.0)];
    equal(Some(benchmark::HELPERS_OFF), Benchmark::recommend_helpers(&none, &close).map(|c| c.to), "nowhere more than 3 % apart: Off, nothing gained")?;
    equal(None, Benchmark::recommend_helpers(&none, &[p("Hyrule Field", 60.0, 50.0)]), "not tested: no suggestion")?;
    check(Benchmark::helper_note(&run_of(vec![], Some(0))).contains("could not run"), "no helper threads: said")?;
    equal(String::new(), Benchmark::helper_note(&run_of(faster.clone(), None)), "not asked: nothing said")?;
    // the other rows are judged by the way suggested
    let as_off = Benchmark::as_recommended(&faster, benchmark::HELPERS_OFF);
    check(as_off[0].average_fps == 70.0 && Benchmark::as_recommended(&faster, benchmark::HELPERS_AUTOMATIC)[0].average_fps == 80.0, "the way's own figures")
}

pub fn bench_steady() -> Result<()> {
    let now = HashMap::from([(benchmark::K_STEADY.to_string(), 0)]);
    let steady = |places: &[PlaceResult]| Benchmark::recommend(&now, places, None, None, 60).into_iter().find(|c| c.key == benchmark::K_STEADY).map(|c| c.to);
    let uneven = [p("Hyrule Field", 45.0, 28.0), p("Kokiri Forest", 58.0, 55.0)];
    equal(Some(benchmark::STEADY_REFRESH_STEPS), steady(&uneven), "lows under 80 % of the average: Refresh steps (36 fps on 60 Hz was uneven)")?;
    equal(Some(0), steady(&[p("Hyrule Field", 60.0, 58.0)]), "even: the player's own")
}

/// (not in the C#: Benchmark.RunOnceAsync with the stand-in game, which Harness.cs has)
pub fn bench_run() -> Result<()> {
    let root = new_root("benchrun");
    let game = root.join("Games").join("Triforce");
    copy_self(&game, if cfg!(windows) { "Triforce.exe" } else { "triforce" });
    if !cfg!(windows) {
        write(&game.join("image.bin"), "x");
    }
    let c = ctx_with(&root, None, &[("TRIFORCE_BENCH_ASSUME", "1"), ("TRIFORCE_BENCH_GAME_ENV", "TRIFORCE_FAKE_WINDOW_MS=20")]);
    let b = Benchmark::new(&c);
    let ini = game.join("triforce_options.ini");
    let nothing = b.run_once(&game, None, None, &Cancel::new(), false);
    check(throws_any(nothing, "no save yet")?.to_string().contains("first save"), "no save: said")?;
    make_save(&Saves::new(&c).triforce_folder(&game), "player", 1);
    write(&ini, "vsync=1\r\nframe_rate_cap=2\r\n");
    let before = std::fs::read(&ini)?;
    let seen = Arc::new(AtomicUsize::new(0));
    let s2 = seen.clone();
    let progress = move |_: &benchmark::BenchmarkProgress| {
        s2.fetch_add(1, Ordering::SeqCst);
    };
    let run = b.run_once(&game, None, Some(&progress), &Cancel::new(), false)?;
    equal(4, run.scenes.len(), "four places")?;
    equal(Some("Stand-in GPU".to_string()), run.gpu.clone(), "the GPU")?;
    check((run.scenes[0].average_fps - 92.0).abs() < 0.01, format!("the Field's fps: {}", run.scenes[0].average_fps))?;
    check(seen.load(Ordering::SeqCst) > 0, "progress said")?;
    equal(before.clone(), std::fs::read(&ini)?, "the options file as it was")?;
    check(!b.work_folder().join("user").exists() && !b.work_folder().join("restore.txt").exists(), "the copy of the saves and the marker gone")?;
    check(!Saves::new(&c).triforce_folder(&game).parent().unwrap_or(&game).join("written-by-the-game.txt").exists(), "the player's saves untouched")?;
    check(read(&b.work_folder().join("run.log")).contains("bench: Finished"), "the game's lines kept")?;
    let fsr = (benchmark::UP_FSR3, "AMD FSR 3.1".to_string());
    let up = b.run_once(&game, Some(&fsr), None, &Cancel::new(), false)?;
    check((up.scenes[0].average_fps - 92.0 * 1.4).abs() < 0.1, format!("the upscaler set for the run: {}", up.scenes[0].average_fps))?;
    equal(before, std::fs::read(&ini)?, "and put back again")?;
    let recs = Benchmark::recommend(&HashMap::new(), &run.scenes, Some(&up.scenes), Some(&fsr), 144);
    equal(Some(benchmark::UP_FSR3), recs.iter().find(|r| r.key == benchmark::K_UPSCALER).map(|r| r.to), "the upscaler recommended")?;
    b.apply(&game, &recs)?;
    equal(Some(&benchmark::UP_FSR3), benchmark::bench_ini::read(&ini).get(benchmark::K_UPSCALER), "applied")?;
    // (a run cut off: the next start puts the options back)
    write(&b.work_folder().join("options.backup.ini"), "vsync=1\n");
    write(&b.work_folder().join("restore.txt"), &format!("{}\n{}\n", s(&ini), s(&b.work_folder().join("options.backup.ini"))));
    b.restore_if_left();
    equal("vsync=1\n".to_string(), read(&ini), "put back after a cut-off run")?;
    check(!b.work_folder().join("restore.txt").exists(), "the marker gone")
}

/// ((Triforce, 12-07) The second version end to end with the stand-in game (harness.rs fake_game: the Field and the Market
/// the card's, the Forest and the Lake the processor's): the live tests asked and read back, judged on what they measured,
/// the options file as it was; a restart setting's follow-up run; the picks applied; a check run with them.
pub fn bench_v2_run() -> Result<()> {
    let root = new_root("benchv2");
    let game = root.join("Games").join("Triforce");
    let exe = if cfg!(windows) { "Triforce.exe" } else { "triforce" };
    copy_self(&game, exe);
    if !cfg!(windows) {
        write(&game.join("image.bin"), "x");
    }
    let c = ctx_with(&root, None, &[("TRIFORCE_BENCH_ASSUME", "1"), ("TRIFORCE_BENCH_GAME_ENV", "TRIFORCE_FAKE_WINDOW_MS=5")]);
    let b = Benchmark::new(&c);
    make_save(&Saves::new(&c).triforce_folder(&game), "player", 1);
    let ini = game.join("triforce_options.ini");
    write(&ini, "grass_distance=3\r\nshadow_resolution=2\r\nauto_pc=1\r\n");
    let before = std::fs::read(&ini)?;
    let now = benchmark::bench_ini::read(&ini);
    let pc = Pc { dlss: false, display_hz: 144 };
    let trials = bench_advice::plan(Goal::HighRefresh, &now, pc);
    equal(vec!["AMD FSR 3.1 Quality", "Grass distance Game's", "Shadow resolution Game's"], trials.iter().map(|t| t.name.as_str()).collect(), "the tests planned")?;
    check(b.takes_trials(&game.join(exe)), "the stand-in takes tests")?;
    let run = b.run_with(&game, &RunSpec { trials: trials.clone(), seconds: Some(10), ..Default::default() }, None, &Cancel::new())?;
    equal((2, Some(true), 3), (run.version, run.gpu_time, run.trials_asked), "results v2")?;
    check(run.scenes.iter().all(|p| p.still.is_some() && p.trials.len() == 3 && p.split.is_some()), "each place: its split, still and tests")?;
    equal(before.clone(), std::fs::read(&ini)?, "the options file as it was")?;
    let a = bench_advice::advise(Goal::HighRefresh, pc, &now, &run, &trials, &[]);
    equal(vec![Verdict::Helps, Verdict::Helps, Verdict::NoGain], a.effects.iter().map(|e| e.verdict).collect(), "FSR and the grass help; the shadows not")?;
    equal(vec![Limit::Gpu, Limit::Gpu, Limit::Cpu, Limit::Cpu], a.places.iter().map(|p| p.limit.limit).collect(), "the limits")?;
    equal(2, a.picks.len(), "both that helped picked (144 not reached)")?;
    check(a.verdict.contains("Kokiri Forest and Lake Hylia are held back by the processor"), format!("the verdict: {}", a.verdict))?;
    equal(vec!["Foliage Reduced", "Frame generation"], a.followups.iter().map(|t| t.name.as_str()).collect(), "the follow-ups")?;
    // the follow-up: Foliage Reduced written for the run, measured against the first run's panned windows
    let fol = a.followups[0].clone();
    let run2 = b.run_with(&game, &RunSpec { keys: fol.sets.clone(), seconds: Some(10), log_name: "run-followup.log".into(), ..Default::default() }, None, &Cancel::new())?;
    equal(before.clone(), std::fs::read(&ini)?, "and put back again")?;
    let fe = bench_advice::followup_effect(&run, &run2, &fol);
    equal((Verdict::Helps, "+6%".to_string()), (fe.verdict, fe.percent()), "Foliage Reduced: +12 % on the card's places")?;
    let a2 = bench_advice::advise(Goal::HighRefresh, pc, &now, &run, &trials, &[fe]);
    check(a2.picks.contains(&fol.id) && !a2.followups.iter().any(|t| t.id == fol.id), "picked, and not offered again")?;
    let changes = bench_advice::changes_of(&now, &a2.effects, &a2.picks, a2.cap);
    let keys: Vec<(&str, i32)> = changes.iter().map(|c| (c.key.as_str(), c.to)).collect();
    // (the cap by the slowest average with them: the Market's 71 x 1.62 (FSR at 67 %) x 1.07 x 1.12 = 138, so 120)
    equal(vec![("resolution", 3), ("dlss", 3), ("grass_distance", 0), ("foliage", 1), ("frame_rate_cap", 2), ("auto_pc", 0)], keys, "the rows applied")?;
    b.apply(&game, &changes)?;
    let after = benchmark::bench_ini::read(&ini);
    check(after.get("foliage") == Some(&1) && after.get("auto_pc") == Some(&0) && after.get("shadow_resolution") == Some(&2), "applied; the rest kept")?;
    // the check: the tour again with them
    let check_run = b.run_with(&game, &RunSpec { seconds: Some(10), log_name: "run-check.log".into(), ..Default::default() }, None, &Cancel::new())?;
    check(check_run.scenes[0].average_fps > run.scenes[0].average_fps * 1.4, "the Field measured faster after")?;
    equal(0, check_run.trials_asked, "no tests in the check run")
}

pub fn linux_user_folder() -> Result<()> {
    let root = new_root("linuxuser");
    let p = LinuxPlatform::new(Some(HashMap::from([("TRIFORCE_TEST_ROOT".to_string(), Some(s(&root)))])));
    let game = root.join("game");
    let now = p.data_home().join("triforce").join("user");
    let old = p.data_home().join("hookshot");
    equal(now.clone(), p.user_folder(&game), "no saves anywhere: the new folder")?;
    std::fs::create_dir_all(game.join("user").join("save").join("1"))?;
    equal(game.join("user"), p.user_folder(&game), "saves the game could not move out of its folder: there")?;
    std::fs::create_dir_all(old.join("save").join("1"))?;
    equal(old.clone(), p.user_folder(&game), "an older build's ~/.local/share/hookshot, not renamed yet: there")?;
    equal(old.join("save").join("abc"), p.save_folder(&game, "abc"), "SaveFolder under it")?;
    std::fs::create_dir_all(now.join("save").join("1"))?;
    equal(now.clone(), p.user_folder(&game), "triforce/user once it has saves: first")?;
    equal(now.join("save").join("abc"), p.save_folder(&game, "abc"), "SaveFolder under the new one")
}

pub fn settings_ini() -> Result<()> {
    let root = new_root("ini");
    let file = root.join("triforce").join("builder.ini");
    write(&file, "kind=nup\nnup=/home/a/oot.nup\nout=/home/a/Games/Old\nlanguage=en-US\nprepare=1\nout=/home/a/Games/Triforce\n");
    let st = IniSettingsStore::new(&file);
    equal(Some("/home/a/Games/Triforce".to_string()), st.get(setting_names::GAME_FOLDER), "GameFolder is the last out= line (hookshot-launch)")?;
    st.set(setting_names::LANGUAGE, "ja")?;
    st.set(setting_names::DLSS, "1")?;
    st.set(setting_names::SETUP_SKIP, "v0.5.2")?;
    let text = read(&file);
    check(text.contains("kind=nup\n") && text.contains("prepare=1\n") && text.contains("nup=/home/a/oot.nup\n"), format!("the Tk builder's keys kept: {text}"))?;
    check(text.contains("language=ja\n") && text.contains("dlss=1\n") && text.contains("SetupSkip=v0.5.2\n"), format!("written under the shared names: {text}"))?;
    equal(1, text.split('\n').filter(|l| l.starts_with("out=")).count(), "one out= line after a rewrite")?;
    throws_any(st.set("x", "a\nb"), "a line break is refused")?;
    Ok(())
}

pub fn color_parse() -> Result<()> {
    equal("#e0b23e", launcher_color::DEFAULT, "the default is Triforce gold, the page's GOLD")?;
    equal(Some("#5e9cf0".to_string()), launcher_color::parse(Some("#5E9CF0")), "upper case kept as lower case")?;
    equal(Some("#0a0908".to_string()), launcher_color::parse(Some("#0a0908")), "lower case as it is")?;
    let wide = format!("#{}0b23e", '\u{FF45}');
    let bad: Vec<Option<&str>> = vec![
        None,
        Some(""),
        Some("#"),
        Some("#fff"),
        Some("e0b23e"),
        Some("#e0b23"),
        Some("#e0b23e0"),
        Some("#e0b23eff"),
        Some("#gggggg"),
        Some(" #e0b23e"),
        Some("#e0b23e "),
        Some("#e0b23e\n"),
        Some("##e0b23"),
        Some("rgb(224,178,62)"),
        Some("gold"),
        Some("#e0 23e"),
        Some(&wide),
    ];
    for b in bad {
        equal(None, launcher_color::parse(b), format!("not a #rrggbb: [{b:?}]"))?;
    }
    let cmd = |json: &str| -> Option<String> { launcher_color::from_command(serde_json::from_str::<Value>(json).ok().as_ref()) };
    equal(Some("#5e9cf0".into()), cmd(r##"{"t":"cmd","c":"color","hex":"#5E9CF0"}"##), "the page's message")?;
    equal(Some("#e0b23e".into()), cmd(r##"{"t":"cmd","c":"color","hex":"#e0b23e"}"##), "Reset to gold")?;
    equal(None, cmd(r#"{"t":"cmd","c":"color"}"#), "no hex")?;
    equal(None, cmd(r#"{"t":"cmd","c":"color","hex":null}"#), "hex null")?;
    equal(None, cmd(r#"{"t":"cmd","c":"color","hex":14725694}"#), "hex a number")?;
    equal(None, cmd(r#"{"t":"cmd","c":"color","hex":true}"#), "hex a bool")?;
    equal(None, cmd(r##"{"t":"cmd","c":"color","hex":["#e0b23e"]}"##), "hex an array")?;
    equal(None, cmd(r##"{"t":"cmd","c":"color","hex":{"v":"#e0b23e"}}"##), "hex an object")?;
    equal(None, cmd(r##"{"t":"cmd","c":"color","hex":"#e0b23e; background:url(x)"}"##), "hex with more after it")?;
    equal(None, cmd(r#"{"t":"cmd","c":"color","hex":"blue"}"#), "a name")?;
    equal(None, cmd(r##"["#e0b23e"]"##), "a message that is not an object")?;
    equal(None, launcher_color::from_command(None), "no message")
}

pub fn color_kept() -> Result<()> {
    if cfg!(windows) {
        // registry.txt (Windows' values in a test run): a file from before the color has no Color line and reads as gold
        let root = new_root("color");
        write(&root.join("registry.txt"), "Software\\Triforce\\Language=de\r\nSoftware\\Triforce\\MusicVolume=55\r\nSoftware\\Triforce\\Muted=1\r\n");
        let old = ctx(&root);
        equal(launcher_color::DEFAULT.to_string(), old.settings().color(), "an old settings file: the default")?;
        equal(Some("de".to_string()), old.settings().language(), "and its other values as before")?;
        equal(55, old.settings().music_volume(), "music volume as before")?;
        check(old.settings().muted(), "muted as before")?;
        check(!read(&root.join("registry.txt")).contains("Color"), "reading writes nothing")?;

        old.settings().set_color("#5E9CF0")?;
        equal("#5e9cf0".to_string(), ctx(&root).settings().color(), "kept, lower case, read back by a new start")?;
        let lines = lines_of(&root.join("registry.txt"));
        check(lines.iter().any(|l| l == r"Software\Triforce\Color=#5e9cf0"), format!("one line beside the others: {}", lines.join(" / ")))?;
        check(lines.iter().any(|l| l == r"Software\Triforce\Language=de") && lines.iter().any(|l| l == r"Software\Triforce\MusicVolume=55"), "the other values kept")?;

        throws_any(old.settings().set_color("blue"), "a bad color is refused")?;
        throws_any(old.settings().set_color("#fff"), "three digits are refused")?;
        equal("#5e9cf0".to_string(), ctx(&root).settings().color(), "and the kept one stays")?;

        ctx(&root).settings().set_color(launcher_color::DEFAULT)?;
        equal(launcher_color::DEFAULT.to_string(), ctx(&root).settings().color(), "Reset to gold kept")?;
        equal(1, lines_of(&root.join("registry.txt")).iter().filter(|l| l.starts_with(r"Software\Triforce\Color=")).count(), "one line per name after a write")?;

        // a kept value that does not read (changed by hand) is the default, not an error
        ctx(&root).settings().set(setting_names::COLOR, "#12345")?;
        equal(launcher_color::DEFAULT.to_string(), ctx(&root).settings().color(), "an unreadable kept value: the default")?;
        ctx(&root).settings().set(setting_names::COLOR, "#ABCDEF")?;
        equal("#abcdef".to_string(), ctx(&root).settings().color(), "a kept upper-case value reads as lower case")?;

        let snap = ctx(&root);
        snap.set_no_writes(true);
        snap.settings().set_color("#4fc3b4")?;
        equal("#abcdef".to_string(), ctx(&root).settings().color(), "NoWrites writes no color")?;

        ctx(&root).platform().settings().remove_all();
        equal(launcher_color::DEFAULT.to_string(), ctx(&root).settings().color(), "settings removed (uninstall): the default")?;
    }

    // builder.ini (Linux): its own key, the Tk builder's keys kept
    let iroot = new_root("color-ini");
    let file = iroot.join("triforce").join("builder.ini");
    write(&file, "kind=nup\nout=/home/a/Games/Triforce\nlanguage=en-US\nMusicVolume=30\n");
    let settings_of = |f: &Path| Settings::new(Arc::new(IniSettingsStore::new(f)), Arc::new(|| false));
    let ini = settings_of(&file);
    equal(launcher_color::DEFAULT.to_string(), ini.color(), "an old builder.ini: the default")?;
    equal(30, ini.music_volume(), "and its volume as before")?;
    ini.set_color("#C77DDA")?;
    equal("#c77dda".to_string(), settings_of(&file).color(), "kept in builder.ini")?;
    let text = read(&file);
    check(
        text.contains("Color=#c77dda\n") && text.contains("kind=nup\n") && text.contains("out=/home/a/Games/Triforce\n") && text.contains("MusicVolume=30\n"),
        format!("Color= beside the Tk builder's keys: {text}"),
    )
}

pub fn color_choice() -> Result<()> {
    let msg = |hex: &str| -> Value { serde_json::json!({"t": "cmd", "c": "color", "hex": hex}) };
    let root = new_root("color-choice");
    ctx(&root).settings().set_color("#5e9cf0")?;

    // --snapshot (NoWrites): the choice is not kept, but state.color (current) is the player's, not the kept one
    let snap = ctx(&root);
    snap.set_no_writes(true);
    let c = LauncherColorChoice::new(snap.settings().clone());
    equal("#5e9cf0".to_string(), c.current(), "before the page sends one: the kept color")?;
    equal(Some("#c77dda".to_string()), c.take(Some(&msg("#C77DDA"))), "the page's color taken, lower case")?;
    c.keep();
    equal("#c77dda".to_string(), c.current(), "NoWrites: the chosen color, so the Settings list does not set the page back")?;
    equal("#5e9cf0".to_string(), ctx(&root).settings().color(), "and nothing written")?;
    equal(None, c.take(Some(&msg("blue"))), "a bad color is not taken")?;
    equal("#c77dda".to_string(), c.current(), "and the choice stays")?;

    // a 'settings.list' handled before the 'color' just ahead of it has been kept: current is already the new color
    let cx = ctx(&root);
    let c = LauncherColorChoice::new(cx.settings().clone());
    c.take(Some(&msg("#4fc3b4")));
    equal("#4fc3b4".to_string(), c.current(), "taken as it arrives, before its worker runs")?;
    equal("#5e9cf0".to_string(), cx.settings().color(), "not kept yet")?;
    // two colors whose workers run the wrong way round: the newest is kept
    c.take(Some(&msg("#e05a5a")));
    c.keep();
    c.keep();
    equal("#e05a5a".to_string(), ctx(&root).settings().color(), "the newest kept")?;
    equal("#e05a5a".to_string(), c.current(), "and sent")?;
    c.take(Some(&msg(launcher_color::DEFAULT)));
    c.keep();
    equal(launcher_color::DEFAULT.to_string(), ctx(&root).settings().color(), "Reset to gold kept")
}

// ---- startup ----

pub fn start_args_parsing() -> Result<()> {
    let a = StartArgs::parse(&["--relaunched", "--merge"]);
    check(a.relaunched && a.merge && a.update_folder.is_none(), "--relaunched --merge")?;
    let a = StartArgs::parse(&["--update", r"C:\Games\Triforce", "--relaunched"]);
    check(a.update_folder.as_deref() == Some(r"C:\Games\Triforce") && a.merge && a.relaunched, "--update sets merge")?;
    let a = StartArgs::parse(&["--update", r"C:\Games\Triforce", "--tag", "v0.5.2"]);
    equal(Some("v0.5.2"), a.tag.as_deref(), "--tag from the game")?;
    // (a folder ending in a backslash, quoted on a command line: \" escapes the quote)
    let a = StartArgs::parse(&["--update", "C:\\Games\\Triforce\" --tag v0.5.2"]);
    equal(Some(r"C:\Games\Triforce\"), a.update_folder.as_deref(), "the folder repaired")?;
    equal(Some("v0.5.2"), a.tag.as_deref(), "and the tag after it")?;
    let a = StartArgs::parse(&["--uninstall", "--quiet", "--something-new", "x"]);
    check(a.uninstall && a.quiet && a.unknown.iter().any(|u| u == "--something-new"), "unknown arguments kept aside, not fatal")?;
    let a = StartArgs::parse(&["--launch", "/home/a/Games/Triforce"]);
    equal(Some("/home/a/Games/Triforce"), a.launch_folder.as_deref(), "Linux --launch")?;
    let a = StartArgs::parse(&["--update", "/g", "--tag", "v1", "--fetched"]);
    check(a.fetched && a.update_folder.as_deref() == Some("/g") && a.tag.as_deref() == Some("v1"), "Linux --update --tag --fetched")?;
    let a = StartArgs::parse(&["--install-to", r"D:\T", "--no-desktop"]);
    check(a.install_to.as_deref() == Some(r"D:\T") && a.no_desktop && !a.no_start_menu, "--install-to")?;
    let merge = StartArgs { merge: true, ..Default::default() };
    equal("--relaunched|--merge".to_string(), merge.pass_on(true).join("|"), "self-update passes --relaunched --merge")?;
    let with_game = StartArgs { merge: true, update_folder: Some(r"C:\G".into()), ..Default::default() };
    equal("--update|C:\\G|--relaunched".to_string(), with_game.pass_on(true).join("|"), "with the game's folder")?;
    equal("--merge".to_string(), merge.pass_on(false).join("|"), "install relaunch")
}

pub fn lock_name() -> Result<()> {
    if !cfg!(windows) {
        return Ok(()); // (Windows' folder names)
    }
    let a = r"C:\Users\you\AppData\Local\Programs\Triforce";
    let name = instance::name(Path::new(a), None);
    equal(
        r"Local\TriforceSetup-8f6ec578ae853054-C--USERS-YOU-APPDATA-LOCAL-PROGRAMS-TRIFORCE".to_string(),
        name.clone(),
        "FNV-1a 64 + tail, as the old Setup (PowerShell reference)",
    )?;
    equal(name.clone(), instance::name(Path::new(&format!("{}\\", a.to_lowercase())), None), "case and a trailing slash")?;
    equal(name.clone(), instance::name(Path::new(r"C:\Users\you\AppData\Local\Programs\Other\..\Triforce"), None), "another way to the same folder")?;
    check(name != instance::name(Path::new(a), Some(Path::new(r"E:\scratch\root"))), "a test root names another lock")?;
    equal(format!("{name}-up"), instance::up_name(Path::new(a), None), "the handover sign")?;
    let tail = instance::name(Path::new(&format!(r"C:\{}", "x".repeat(400))), None);
    check(tail.len() < 200 && tail.ends_with(&"X".repeat(60)), "the tail is the last 60 characters")
}

pub fn startup_installed() -> Result<()> {
    if !cfg!(windows) {
        return Ok(()); // (the installed launcher's Windows names)
    }
    let root = new_root("startup");
    let dir = root.join("Programs").join("Triforce");
    let exe = dir.join(build_info::SETUP_ASSET);
    write(&exe, "installed");
    write(&dir.join("TriforceSetup.old.exe"), "replaced one");
    let c = ctx_with(&root, Some(&exe), &[]);
    c.platform().settings().set_uninstall("InstallLocation", &s(&dir))?;
    check(c.running_installed(), "running installed")?;
    let r = startup::run(&c, &["--relaunched", "--merge"])?;
    equal(StartScreen::Check, r.screen, "an installed run checks for updates")?;
    check(r.args.merge && r.signal_up_when_shown, "merge carried, up sign asked")?;
    check(!dir.join("TriforceSetup.old.exe").exists(), "TriforceSetup.old.exe removed")?;
    check(r.lock.as_ref().is_some_and(|l| l.held()), "the lock held")?;
    let none: [&str; 0] = [];
    let second = startup::run(&ctx_with(&root, Some(&exe), &[]), &none)?;
    equal(StartScreen::Exit, second.screen, "a second start ends")?;
    equal(0, second.exit_code, "after asking the first to the front")?;
    let un = startup::run(&ctx_with(&root, Some(&exe), &[]), &["--uninstall", "--quiet"])?;
    check(un.screen == StartScreen::Exit && un.exit_code == 1 && un.message.is_none(), "uninstall refused while open, quietly")?;
    drop(r);
    let after = startup::run(&ctx_with(&root, Some(&exe), &[]), &none)?;
    equal(StartScreen::Check, after.screen, "the lock is free again after Release")
}

pub fn startup_not_installed() -> Result<()> {
    if !cfg!(windows) {
        return Ok(());
    }
    let root = new_root("notinstalled");
    let c = ctx_with(&root, Some(&root.join("Downloads").join(build_info::SETUP_ASSET)), &[]);
    let none: [&str; 0] = [];
    {
        let r = startup::run(&c, &none)?;
        equal(StartScreen::Install, r.screen, "a download that is not installed shows Install")?;
    }
    {
        let u = startup::run(&c, &["--uninstall"])?;
        equal(StartScreen::Uninstall, u.screen, "uninstall goes on when nothing is open")?;
    }
    // (installed elsewhere, started from a download: the download becomes the installed launcher; here that copy cannot
    // start, so this one carries on)
    let dir = root.join("Programs").join("Triforce");
    let me = root.join("Downloads").join(build_info::SETUP_ASSET);
    write(&me, "downloaded copy, no program");
    write(&dir.join(build_info::SETUP_ASSET), "installed copy");
    let c2 = ctx_with(&root, Some(&me), &[]);
    c2.platform().settings().set_uninstall("InstallLocation", &s(&dir))?;
    let r2 = startup::run(&c2, &["--merge"])?;
    equal("downloaded copy, no program".to_string(), read(&dir.join(build_info::SETUP_ASSET)), "the download was copied over the installed copy")?;
    equal(StartScreen::Check, r2.screen, "and, the installed copy not starting, this one carries on")
}

pub fn install_uninstall() -> Result<()> {
    if !cfg!(windows) {
        return Ok(()); // (.lnk shortcuts, the Apps list's entry)
    }
    let root = new_root("install");
    let me = root.join("Downloads").join(build_info::SETUP_ASSET);
    write(&me, "launcher bytes");
    let c = ctx_with(&root, Some(&me), &[]);
    let inst = Installer::new(&c);
    equal(root.join("Programs").join("Triforce"), inst.default_dir(), "default install folder under the test root's LocalAppData")?;
    let exe = inst.run(&inst.default_dir(), true, true)?;
    equal("launcher bytes".to_string(), read(&exe), "copied")?;
    equal(Some(inst.default_dir()), c.installed_dir(), "registered (InstallLocation)")?;
    equal(Some(format!("\"{}\" --uninstall --quiet", s(&exe))), c.platform().settings().get_uninstall("QuietUninstallString"), "quiet uninstall string")?;
    check(root.join("Desktop").join("Triforce.lnk").is_file(), "desktop shortcut in the test root")?;
    check(root.join("Start Menu").join("Triforce").join("Triforce.lnk").is_file(), "start menu shortcut in the test root")?;
    let elsewhere = std::env::temp_dir().join(format!("elsewhere-{}", uuid::Uuid::new_v4().simple()));
    throws_any(inst.run(&elsewhere, false, false), "outside the test root refused")?;
    std::fs::create_dir_all(root.join("build").join("objcache"))?;
    c.settings().set_game_folder(Some(&s(&root.join("Games").join("Triforce"))))?;
    let plan = Uninstaller::new(&c).describe();
    check(plan.keeps.iter().any(|k| k.contains("saves")) && plan.removes.len() >= 3, "the plan says what goes and stays")?;
    Uninstaller::new(&c).run();
    check(!root.join("Desktop").join("Triforce.lnk").exists() && !root.join("Start Menu").join("Triforce").exists(), "shortcuts gone")?;
    check(!root.join("build").exists(), "work folder gone")?;
    equal(None, ctx_with(&root, Some(&me), &[]).platform().settings().get_uninstall("InstallLocation"), "uninstall entry gone")?;
    equal(None, ctx_with(&root, Some(&me), &[]).settings().game_folder(), "settings gone")?;
    uninstall_keeps_others()
}

// (11-21, ticket "Downloads folder got deleted while uninstalling the Triforce launcher": the whole folder went, rmdir /s, and
// for a Setup run from Downloads, never installed, that folder was Downloads)
fn uninstall_keeps_others() -> Result<()> {
    let def = r"C:\Users\Ann\AppData\Local\Programs\Triforce";
    let known = [r"C:\Users\Ann", r"C:\Users\Ann\Downloads", r"C:\Users\Ann\Desktop", r"C:\Users\Ann\AppData\Local"];
    let ded = |d: &str| install::dedicated(Path::new(d), Path::new(def), &known);
    check(ded(def), "the default install folder is the launcher's")?;
    check(ded(r"D:\Triforce"), "a folder named Triforce is")?;
    check(!ded(r"C:\Users\Ann\Downloads"), "Downloads is not")?;
    check(!ded(r"C:\Users\Ann"), "the account's folder is not")?;
    check(!ded(r"C:\Users"), "a folder above it is not")?;
    check(!ded(r"D:\"), "a drive's root is not")?;
    check(!ded(r"D:\Games"), "a folder of the player's own is not")?;
    let c = install::remove_command(Path::new(r"C:\Users\Ann\Downloads"), false);
    check(!c.contains("rmdir /s"), format!("outside a folder of its own, no folder is removed whole: {c}"))?;
    check(c.contains(r#"del /f /q "C:\Users\Ann\Downloads\TriforceSetup*.exe""#), "its exe goes")?;
    check(c.ends_with(r#"rmdir "C:\Users\Ann\Downloads" 2>nul"#), "the folder itself only when empty (no /s)")?;
    let c2 = install::remove_command(Path::new(def), true);
    check(c2.contains(&format!(r#"rmdir /s /q "{def}\tools""#)) && c2.contains(&format!(r#"rmdir /s /q "{def}\downloads""#)), "its own folders go in its own folder")?;
    check(
        c2.contains(&format!(r#"rmdir /s /q "{def}\randomizer""#)) && !c.contains("randomizer"),
        "the randomizer's choices and work with them, only from a folder of its own",
    )?;
    check(!c2.contains(&format!(r#"rmdir /s /q "{def}""#)), "but never the folder whole")?;

    // (a Setup that is not installed, run from Downloads beside the player's files: nothing of that folder goes)
    let root = new_root("uninstall-downloads");
    let downloads = root.join("Downloads");
    let me = downloads.join(build_info::SETUP_ASSET);
    write(&me, "launcher bytes");
    write(&downloads.join("photo.jpg"), "the player's");
    let cx = ctx_with(&root, Some(&me), &[]);
    equal(None, cx.installed_dir(), "not installed")?;
    let plan = Uninstaller::new(&cx).describe();
    check(plan.keeps.iter().any(|k| k.contains(&s(&downloads))), "the plan says the Setup's folder stays")?;
    Uninstaller::new(&cx).run();
    std::thread::sleep(Duration::from_millis(3500));
    check(downloads.join("photo.jpg").is_file() && me.is_file(), "the Setup's folder is left as it was")?;

    // (installed: its files and folders go, the player's file put beside them stays, and so the folder)
    let root2 = new_root("uninstall-installed");
    let me2 = root2.join("Downloads").join(build_info::SETUP_ASSET);
    write(&me2, "launcher bytes");
    let c2x = ctx_with(&root2, Some(&me2), &[]);
    let exe = Installer::new(&c2x).run(&Installer::new(&c2x).default_dir(), false, false)?;
    let idir = exe.parent().map(Path::to_path_buf).unwrap_or_default();
    std::fs::create_dir_all(idir.join("tools").join("x"))?;
    write(&idir.join("notes.txt"), "the player's");
    Uninstaller::new(&c2x).run();
    std::thread::sleep(Duration::from_millis(3500));
    check(!exe.exists() && !idir.join("tools").exists(), "installed: its exe and tools gone")?;
    check(idir.join("notes.txt").is_file(), "and a file of the player's there stays")?;
    check(me2.is_file(), "the downloaded Setup it was installed from stays")
}

// ---- report, languages ----

pub fn report_names() -> Result<()> {
    if cfg!(windows) {
        let text = r"C:\Users\Ann\AppData\x and c:/users/ann//Games and C:\Users\Anna\y and C:\Users\ANN~1\Temp";
        let o = report::no_name(text, &[Some(r"C:\Users\Ann"), Some(r"C:\Users\ANN~1")]);
        equal(
            r"%USERPROFILE%\AppData\x and %USERPROFILE%//Games and C:\Users\Anna\y and %USERPROFILE%\Temp".to_string(),
            o,
            "the account's folder read as %USERPROFILE%",
        )?;
    }
    equal("b\nc".to_string(), report::tail("a\nb\nc\n\n", 2).replace('\r', ""), "tail")?;
    // ((Triforce) 11-24) the switches set, by their names alone, in order; the PC's threads and RAM
    equal(
        "Switches set: HOOKSHOT_JOBS, HOS_LOG_FILE, RX_VK_AA (their values are left out)".to_string(),
        report::switches(["PATH", "RX_VK_AA", "HOS_LOG_FILE", "HOOKSHOT_JOBS", "RX_", "USERNAME", "RX_VK_AA"]),
        "the switches set",
    )?;
    equal("Switches set: none".to_string(), report::switches(["PATH", "TEMP"]), "no switch set")?;
    let threads = std::thread::available_parallelism().map(|n| n.get()).unwrap_or(1);
    check(report::pc().starts_with(&format!("PC: {threads} threads")), "the PC's threads")
}

pub fn languages_test() -> Result<()> {
    equal(16, languages::ALL.len(), "16 codes")?;
    for (name, code, what) in [
        ("zh-TW", "zh-Hant", "zh-TW"),
        ("zh-CN", "zh-Hans", "zh-CN"),
        ("es-MX", "es-419", "es-MX"),
        ("es-ES", "es", "es-ES"),
        ("pt-PT", "pt-BR", "pt-PT"),
        ("de-AT", "de", "de-AT"),
        ("xx-YY", "en-US", "unknown"),
        ("fr-CA", "fr-CA", "exact"),
    ] {
        equal(code, languages::default(Some(name)).code, what)?;
    }
    Ok(())
}

/// ((Triforce, 12-05) C#: SeasonDates) the launcher's seasonal look (tf_logic::season).
pub fn season_dates() -> Result<()> {
    use chrono::NaiveDate;
    use tf_logic::season::{self, CHRISTMAS};
    let at = |y: i32, m: u32, d: u32, h: u32, mi: u32, sec: u32| NaiveDate::from_ymd_opt(y, m, d).unwrap().and_hms_opt(h, mi, sec).unwrap();
    let on = |y: i32, m: u32, d: u32, env: Option<&str>| season::current(at(y, m, d, 12, 0, 0), env);
    for (m, d) in [(12, 1), (12, 24), (12, 31), (1, 1), (1, 6)] {
        equal(CHRISTMAS, on(2026, m, d, None), format!("Christmas on {m}/{d}"))?;
    }
    for (m, d) in [(11, 30), (1, 7), (2, 1), (6, 15), (10, 31)] {
        equal("", on(2026, m, d, None), format!("no season on {m}/{d}"))?;
    }
    equal(CHRISTMAS, season::current(at(2026, 12, 1, 0, 0, 0), None), "from the first minute of December 1")?;
    equal("", season::current(at(2027, 1, 7, 0, 0, 0), None), "over at the start of January 7")?;
    equal(CHRISTMAS, season::current(at(2027, 1, 6, 23, 59, 59), None), "to the last second of January 6")?;
    for env in ["christmas", "Christmas", " xmas ", "XMAS"] {
        equal(CHRISTMAS, on(2026, 7, 4, Some(env)), format!("TRIFORCE_SEASON=[{env}] in July"))?;
    }
    for env in ["off", "OFF", "none", "0"] {
        equal("", on(2026, 12, 24, Some(env)), format!("TRIFORCE_SEASON=[{env}] on December 24"))?;
    }
    for env in ["", "  ", "auto", "easter", "1"] {
        equal(CHRISTMAS, on(2026, 12, 24, Some(env)), format!("TRIFORCE_SEASON=[{env}]: by the date (December 24)"))?;
        equal("", on(2026, 7, 4, Some(env)), format!("TRIFORCE_SEASON=[{env}]: by the date (July 4)"))?;
    }
    Ok(())
}

/// ((Triforce, 12-05) C#: ShellIconsOnce) the shell told the icons changed once a launcher.
pub fn shell_icons_once() -> Result<()> {
    use tf_logic::shell_icons;
    if !cfg!(windows) {
        return Ok(()); // (Windows alone: Linux has no shell to tell)
    }
    let root = new_root("icons");
    let me = root.join("Downloads").join(build_info::SETUP_ASSET);
    write(&me, "launcher bytes");
    let exe = Installer::new(&ctx_with(&root, Some(&me), &[])).run(&root.join("Programs").join("Triforce"), true, true)?;
    let c = ctx_with(&root, Some(&exe), &[]);
    check(c.running_installed(), "the installed copy runs installed")?;
    check(shell_icons::after_start(&c), "its first start tells the shell")?;
    equal(Some(shell_icons::stamp(&c)), c.settings().get(shell_icons::SETTING), "and keeps what it told it for")?;
    check(!shell_icons::after_start(&ctx_with(&root, Some(&exe), &[])), "the next start of the same launcher does not")?;
    let t = std::fs::metadata(&exe)?.modified()?;
    std::fs::File::options().write(true).open(&exe)?.set_modified(t + Duration::from_secs(300))?;
    check(shell_icons::after_start(&ctx_with(&root, Some(&exe), &[])), "a launcher replaced in place (a newer exe) tells it again")?;
    check(!shell_icons::after_start(&ctx_with(&root, Some(&me), &[])), "a copy not installed never does")?;
    let paths = shell_icons::paths(&c);
    check(
        paths.contains(&exe)
            && paths.contains(&root.join("Desktop").join("Triforce.lnk"))
            && paths.contains(&root.join("Start Menu").join("Triforce").join("Triforce.lnk")),
        "the launcher and its two shortcuts",
    )?;
    c.settings().set_game_folder(Some(&s(&root.join("Games").join("Triforce"))))?;
    check(shell_icons::paths(&c).contains(&root.join("Games").join("Triforce").join("Triforce.exe")), "and the game's exe once built")
}
