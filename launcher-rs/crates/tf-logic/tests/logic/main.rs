//! Ports `launcher/LogicTests/Program.cs`: tf-logic's checks that start programs or serve files, as the C# LogicTests run them
//! (exit code 0 = every check passed). Each check makes its own TRIFORCE_TEST_ROOT folder under the temp folder; nothing
//! outside those folders is written. This program also plays the programs the checks start: make_game.py (as the tools'
//! python), the game (benchmark mode) and the new launcher a self-update starts.
//!
//! Not here, with their reasons: GameBanana*, the texture pack, the randomizer, the game options (Tests.GameOptions,
//! Tests.OutputMigration) and the media checks test tf-features; HardeningParsers tests tf-gamefiles (Core/GameFiles).
//! A check that read the owner's own game folder (D:\src\triforce-test-game, lab-game-merge98, a .nup) reads made-up data here.

mod build;
mod basics;
mod data;
mod hardening;
mod harness;
mod release;

use std::time::Instant;

type Check = fn() -> anyhow::Result<()>;

fn all() -> Vec<(&'static str, Check)> {
    vec![
        ("settings: registry.txt round trip", basics::settings_test_root),
        ("settings: builder.ini round trip (Linux store)", basics::settings_ini),
        ("linux: the user folder follows the saves (triforce/user, then hookshot, then the game's)", basics::linux_user_folder),
        ("benchmark: an uneven run gets Steady frame rate Refresh steps, an even one keeps the player's", basics::bench_steady),
        ("benchmark: a place left out is read and said", basics::bench_skipped),
        ("benchmark: the helper-thread test's halves are read, and the row is suggested from them", basics::bench_helpers),
        ("benchmark: a run of the stand-in game, the options and the saves as they were", basics::bench_run),
        ("benchmark v2: live tests, a restart setting's follow-up run, apply and check", basics::bench_v2_run),
        ("settings: color scheme, the page's 'color' read", basics::color_parse),
        ("settings: color scheme kept and read back (registry.txt, builder.ini, old files)", basics::color_kept),
        ("settings: color scheme, the launcher's color (--snapshot, commands out of order)", basics::color_choice),
        ("season: Christmas from December 1 to January 6, TRIFORCE_SEASON over the date", basics::season_dates),
        ("startup: argument parsing", basics::start_args_parsing),
        ("startup: lock name algorithm", basics::lock_name),
        ("startup: installed run, old exe removed, second start defers", basics::startup_installed),
        ("startup: not installed shows Install; uninstall refused while open", basics::startup_not_installed),
        ("install + uninstall in a test root", basics::install_uninstall),
        ("the shell told the icons changed once a launcher (12-05)", basics::shell_icons_once),
        ("release: check, parse, notes against a fake server", release::release_check),
        ("release: download with size check and resume", release::download_resume),
        ("release: self-swap, new launcher up", release::self_swap_up),
        ("release: self-swap, new launcher fails, rolled back", release::self_swap_fails),
        ("release: decide what the start does", release::decide),
        ("tools: unpack the whole zip, refuse unsafe names", release::tools_unpack),
        ("tools: base list and parts", release::tools_parts),
        ("tools: update from the fake server with progress", release::tools_update),
        ("hardening: folder names, step times, verdict HTML, release notes, the launcher's own names", hardening::hardening_names),
        ("hardening: https only, the most a download may be, JSON answers capped", hardening::hardening_downloads),
        ("hardening: the benchmark's settings writes", hardening::hardening_files),
        ("build: @@ protocol from a recorded transcript", build::protocol),
        ("build: estimates from history and without", build::estimates),
        ("build: time left, slow first part of the shaders then fast", build::eta_slow_start),
        ("build: time left, one item stalls for 10 minutes", build::eta_stall),
        ("build: time left, a steady stage counts down", build::eta_steady),
        ("build: time left, other stages and the compile eta", build::eta_other_stages),
        ("build: runner with a fake make_game (done, args, log, times)", build::runner_done),
        ("build: runner stop kills the tree", build::runner_stop),
        ("build: runner failure and test-root refusal", build::runner_fail),
        ("game: the built test game folder", build::game_folder),
        ("intake: folders, .nup header, packed romfs, space", build::intake),
        ("intake: make_game --check (fake)", build::intake_check),
        ("saves: slots of a game folder (made-up saves)", data::saves_listing),
        ("saves: find, import, export with backups", data::saves_copy),
        ("mods: list, order, on/off, remove, rebuild mark", data::mods_folder),
        ("mods: add archives and their safety checks", data::mods_archives),
        ("mods: a reorder numbers the player's mods, the launcher's own ~ folders keep their names (colours, seeds)", data::mods_reorder_keeps_launcher_folders),
        ("linux: release keys, modes, parts list", data::linux_logic),
        ("steam: add, set, remove in a fake Steam folder", data::steam_shortcut),
        ("report: names out", basics::report_names),
        ("languages", basics::languages_test),
    ]
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    // (the programs the checks start)
    if args.len() >= 2 && args[0] == "-I" && args[1].ends_with("make_game.py") {
        std::process::exit(harness::make_game(&args[2..]));
    }
    if args.iter().any(|a| a == "--romfs") && args.iter().any(|a| a == "--user") {
        std::process::exit(harness::fake_game(&args));
    }
    if let Some(mode) = std::env::var("LOGICTESTS_CHILD").ok().filter(|m| !m.is_empty()) {
        if args.iter().any(|a| a == "--relaunched") {
            std::process::exit(harness::new_setup(&mode, &args));
        }
    }

    let only = args.iter().find(|a| !a.starts_with('-')).map(|a| a.to_lowercase());
    let tests: Vec<_> = all().into_iter().filter(|(n, _)| only.as_ref().is_none_or(|o| n.to_lowercase().contains(o.as_str()))).collect();
    let (mut passed, mut failed) = (0, 0);
    for (name, run) in tests {
        let t = Instant::now();
        match run() {
            Ok(()) => {
                passed += 1;
                println!("PASS  {name}  ({} ms)", t.elapsed().as_millis());
            }
            Err(e) => {
                failed += 1;
                println!("FAIL  {name}: {e:#}");
            }
        }
    }
    println!();
    println!("{passed} passed, {failed} failed");
    std::env::remove_var("LOGICTESTS_CHILD");
    if failed == 0 {
        harness::clean_up();
    }
    std::process::exit(if failed == 0 { 0 } else { 1 });
}
