# The benchmark ("Find my best settings")

The owner (12-07): "our benchmark sucks. It doesn't actually help people at all. And the settings recommended usually dont
help the user at all. I want a rework". The first version measured the player's settings, maybe a second whole run with an
upscaler, then guessed from a rule table (an upscaler when the second run was 15 % faster, a cap from the lows, Steady
frame rate from how uneven they were). Nothing it recommended was measured to help. The second version recommends only
what it measured, in the same run, against the player's own settings.

## What the player sees

1. **A goal** (`#s-bgoal`): *Smooth 60* (every place's 1 % low at 60), *High refresh* (the screen's refresh rate, 90-240;
   greyed on a 60 Hz screen), *Best looking at 60* (the most picture that still holds 60). Each says how long it takes and
   how many settings it tests on this PC. Optional: the replay helper-thread test (about a minute more).
2. **The run** (`#s-brun`): the game in its benchmark mode, its own panel on screen ("Testing NVIDIA DLSS Quality...").
3. **The results** (`#s-bench`):
   - each place, with what holds it back (**Graphics card** and how busy it was, **Processor**, **Shaders building**) and
     two bars of its 1 % low running on to its average: the player's settings, and with the ticked changes (projected from
     the tests' measured ratios); a dashed line at the goal;
   - every test with what it measured ("+31 % faster", "+1 %: no real gain", "costs 18 %", "costs nothing") and per place;
     the ones that help are ticked, the least visible first and only as many as the goal needs; the player ticks or unticks
     any (tests of one group, such as the upscaler choices, exclude each other);
   - the goal's Frame rate cap; the restart settings worth a run of their own (Foliage, Texture detail, Frame generation:
     **Test it**);
   - **Apply** (writes the ticked rows), **Apply and check** (writes them, then runs the tour again: the places' bars become
     *After, measured*, and the verdict says how many places hold the goal before and after), **Put mine back** (the
     options file as it was before Apply).

## How it decides (`launcher-rs/crates/tf-logic/src/bench_advice.rs`)

| Step | Function |
|---|---|
| The tests for the goal, from the player's options file and the PC (DLSS where an NVIDIA card and a DLSS build): the upscaler or the render resolution a step lighter, every heavier row the player has on back to the game's (Evil HD, SMAA Ultra, grass, shadows, a ReShade preset); for the best picture, what looks better (DLAA / native resolution, Evil HD, shadows, grass). Only rows that apply live; at most 8 | `plan` |
| Each test's ratio at each place: its still-view frame rate over its own baseline's (the still view just before it, the test before it put back: A B A C; the lab showed a test measured right after DLSS carried its CPU time), the waits for shaders being built taken out when they are 3 % of the frame or more (`clean_fps`) | `effects` |
| A faster test **helps** at 5 % (`HELPS`) together, or 5 % at the slowest place and 2 % together; within 3 % (`NOISE`) it changed nothing; a prettier test **costs nothing** within 3 % | `judge` |
| What limits a place: the graphics card when it was busy 80 % of the frame or more, else the processor; shaders when the waits for them took 5 % of the frame; with no GPU timings, from the tests | `limit_of` |
| The picks: helping tests, least visible first, until every place's projected 1 % low reaches the goal; for the best picture, then the prettier tests (most picture first) that keep every place at 60 | `pick` |
| The cap: 60, or for High refresh the highest step under the screen's rate the projected lows hold | `cap_for` |
| The rows to write; Auto (this PC) off when a row it tunes changes (it would undo them in play, as the menu turns it off) | `changes_of` |
| The restart settings worth a follow-up run, and their effect from it (the panned windows of both runs) | `followups`, `followup_effect` |

`launcher-rs/crates/tf-logic/src/benchmark.rs` runs the game (`run_with`, `RunSpec`) on a copy of the saves, with the
player's options file backed up and put back whatever happens, and `RX_VK_AUTO_TUNE=0` (Auto (this PC) would otherwise
lower rows in the middle of the run to hold the uncapped rate). `takes_trials` tells a game with live tests
(`HOS_BENCH_TRIALS` in its exe) from an older one, which still gets its places measured and the goal's cap.

The page's commands (`backend/bench.rs`): `bench` (the goal screen), `bench.go {goal, helpers}`, `bench.follow {id}`,
`benchapply {picks, check}`, `bench.undo`, `bench.results`, `benchstop`.

## The game's side

`host/hos_bench.c`, with `HOS_BENCH_TRIALS` and `HOS_BENCH_TRIAL_SECONDS` (`docs/development.md`): after each place's
own window the camera stops, a still baseline is measured, then each test's rows are set live through the Options menu's
own path (never saved; rows needing a restart refused), measured on the same view and put back; the order reverses every
other place. Every window carries the renderer's per-frame times (`frame_ms`, `gpu_ms`, `prep_ms`, `pipe_ms`,
`shader_ms`); the results are version 2.

## Checks

- `cargo test --release -p tf-logic` (the engine's unit tests; `bench_v2_run` runs the stand-in game of
  `tests/logic/harness.rs`, which answers `HOS_BENCH_TRIALS` with the Field and the Market the card's and the Forest and
  the Lake the processor's: tests asked and read back, a follow-up run, apply, the check run).
- `cargo test --release -p triforce-launcher bench` (every key a test sets is a row of the game's options, live or not as
  the plan assumes; the labels).
- The page: `launcher/ui` served (`py -m http.server`), `#bgoal`, `#bench`, `#bcheck` jump the demo there.
