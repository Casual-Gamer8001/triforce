# The launcher in Rust: design

Status: signed off by the owner (12-05) and implemented on this branch. Sections 1 to 6 are the design as signed off;
section 7 says what was done, what it measured and what is left.

Why: the launcher (`launcher/`, C# on .NET 10, 21,000 lines plus the page) is to be rewritten in Rust, and the game's
first build and shader preparation made as fast as they can be on AMD and NVIDIA PCs. This note says what the Rust
launcher is, what it keeps byte for byte, where the build's time goes today, and which changes take time out of it.

## 1. What was measured (before any change)

This PC: Ryzen 7 9850X3D (8 cores, 16 threads), 31.3 GB RAM (about 17 GB free with the owner's programs open), RTX 5090
(driver 621.47), NVMe. Source: this branch at `aee1cd1` (the v0.9.2 port). Game: the owner's romfs and exefs folders,
read in place; a fresh work folder and a fresh install folder; the shipped hot list and profiles (`work/`). One run, cold
(no object cache, no translation kept).

| Stage | Time | What runs | CPU used |
|---|---|---|---|
| before the game files | 1 s | checks, SDK fetches (already there) | - |
| read | 66 s | exefs copied and unpacked, then the romfs mirrored by 186,583 hard links, one at a time | 12-18 % |
| lift | 104 s | `lift.py` (8 emit processes), the renderer and runtime compiled beside it (71 s, 15 jobs) | 100 % for 71 s, then 14-37 % for 30 s |
| compile | 277 s | 181 of 721 files compiled (2,665 compiler-seconds); 2 links (2 s) | 62-83 %, about 10 of 16 compilers |
| finish | 4 s | game folder put together | - |
| **build total** | **453 s** (7:33) | | |
| shaders (`--prepare-shaders`, NVIDIA, empty caches) | 842 s (14:02) | the shader list translated (about 700 s), then the driver's 23,828 pipelines (137 s), 12 threads | 77 % (9,431 CPU-seconds), GPU idle |

Where the time is lost, from the logs (`@@mem`, the load samples every 2 s):

- **The read waits on the file system, not the CPU.** 66 s at 15 % CPU, and the lift cannot start until it ends,
  although the lift reads only the exefs (`kit.ROMFS` is read by nothing in the lift). A `.nup` already overlaps its
  romfs with the lift (`overlap_package_read`), but the romfs is then written by `nup.py` one member at a time in one
  thread: 186,583 files and 25 GB, each decompressed and written in turn, and the compile waits for it to end.
- **The compile runs 10 compilers where the memory has room for about 16.** Free memory stayed at 8-10 GB for the whole
  compile. The memory gate counts each lifted chunk at 1.7-1.85 GB where it peaked at 1.35-1.55 GB, and each hot piece at
  1.5 GB where it peaked at 0.5-1.05 GB (in an earlier cold run, 73 game files: 85.7 GB of peaks counted as 113 GB). It
  also holds back each running
  compiler's whole remaining peak as if all peaked together.
- **The shader preparation is the longest step of a first build** and is CPU-bound (GPU idle). Its worker counts,
  grouping and AMD defaults belong to the handheld session (`gpu/vk/prepare_threads.h`, `warm_libraries`,
  `warm_computes.h`): this work does not change them.

## 2. What the Rust launcher is

A Cargo workspace, `launcher-rs/`, that builds one program: `TriforceSetup.exe` on Windows, `triforce-launcher` on Linux.
The same names as today, because old Setups, the instance lock (`Local\TriforceSetup-<hash>-...`), the Apps-list entry,
the self-update swap (`TriforceSetup.new.exe` / `.old.exe`) and the game's update offer (`host/hos_update.c`) all name it.

| Crate | Replaces | What it holds |
|---|---|---|
| `triforce-launcher` (bin) | `launcher/App` | start-up and arguments, the window and its page, the 6 page messages and 87 commands, the work screens |
| `tf-logic` | `launcher/Logic` | context and platform (paths, settings, shortcuts, lock, process trees), build runner and `@@` protocol, time left, tools download and update, install and uninstall, saves, mods, game options, Steam, randomizer, texture pack, benchmark, character colours, languages, colour scheme |
| `tf-gamefiles` | `launcher/Core/GameFiles` | .nup reader, zstd, BNTX, BFRES, ASTC decode and encode, BWAV, Link's scene, texture recolour |
| `tf-native` (lib + `triforce-tool` bin) | parts of `nx2/nup.py`, `make_game.link_or_copy` | the build's file work done in parallel (section 3) |

**The page stays as it is.** `launcher/ui` (HTML, JS, CSS) is embedded in the exe as the C# one embeds it, served at the
same origin (`https://app.triforce/` on Windows, `app://localhost/` on Linux) under the same CSP, with the same message
envelope in both directions. So the page, `demo.js` and the tests that read the page do not change with the host, and
the visual polish (section 5) is shared by both launchers while they live side by side.

**Window.** `wry` + `tao`: WebView2 on Windows, WebKitGTK 4.1 on Linux (the libraries Photino needs today). A frameless
window with the DWM shadow and rounded corners, `app-region: drag` as the title bar (WebView2's non-client region support,
which the C# host turns on), per-monitor DPI, 1280 x 800 scaled and capped at 92 % of the work area, dark background
before the page paints. Exit codes kept: 0, 1, 3 (no WebView2), 4 (GTK/WebKit missing: AppRun opens the Tk builder).

**Everything the C# launcher does, kept.** The map of the C# launcher (process model, every command, the build path,
every feature, every test) is the checklist; each C# behaviour is ported with its strings, file formats and settings
names unchanged (`HKCU\Software\Triforce`, `builder.ini`, `registry.txt` in a test run, `launcher_stages.json`,
`launcher-build.log`, `setup.log`, the tools' `base.list`/`base.have`, download `.part`/`.part.of`). The 66
`launcher/LogicTests` checks become Rust tests over the same inputs. Bugs the map found in the C# launcher (a second start
never raises the first window because `Listen` is never called; `play {slot}` ignored; the welcome screen's dead Discord
link) are listed for the owner, not fixed silently.

**Portable.** Windows (MSVC target, static C runtime: no Visual C++ redistributable needed) and Linux (x86_64 glibc).
Paths are UTF-8 Rust strings at every boundary; Windows calls use the wide (`W`) APIs and `\\?\` long paths, never the
ANSI code page. Linux was built, tested and run under Ubuntu 24.04 (section 7, *Linux*); a look on a real desktop and a
Deck is still to come, as for `LinuxPlatform.cs`.

**The C# launcher is not deleted** in this branch. Both build from the same page; the switch (release packaging,
`setup/build.ps1`, CI) is the owner's call once the Rust one has been run by real players.

### What stays Python, and why

`nx2/make_game.py`, `nx2/build.py` and the lift stay the build. They hold the object keys, the compile flags, the lift
key, the stamps and many fixes for players' broken dumps and disks, and about 120 of the suite's test files read their
source.
A second copy of that logic in Rust would drift from the first, and a drifted object key rebuilds every player's cache or,
worse, links a stale object. The launcher drives `make_game.py` exactly as today (same arguments, same environment, same
`@@` protocol, success only on `@@done` plus a game exe), and the speed work goes where the time is:

## 3. The speed changes

Each is measured on its own, interleaved with the baseline, same inputs, and kept only if it gains. None changes a byte
of the game that is built (objects, exe, dll, game folder) or of the shader caches.

| # | Change | Where | Expected | Safe because |
|---|---|---|---|---|
| S1 | **The romfs of a `.nup` written in parallel**: `triforce-tool nup-extract` reads the package's table once and writes the members on all threads (zstd decoding and file creation are per member). Same checks as `nup.py` (unsafe names, links and reparse points, a member there whole kept, damaged `.zs` noted in `zs_checked.json`, a full disk said with its free space) | `tf-native`; `make_game.py` uses it when `HOOKSHOT_NATIVE_TOOL` names it, else `nup.py` as now | a first `.nup` build's read from minutes to the disk's speed; the compile no longer waits for it | the tests extract the same synthetic packages with both and compare every file and `zs_checked.json` |
| S2 | **Folder input: the romfs mirrored beside the lift**, as the `.nup` path already does, by parallel hard links (`triforce-tool mirror`, Python's `link_or_copy` as the fallback) | `make_game.py` + `tf-native` | up to the read's 66 s off the critical path | nothing in the lift reads the romfs; the compile and the prompts still wait for it, as for a `.nup` |
| S3 | **The memory gate counts what compilers really take**: each file's measured peak from the last build (`<work>/compile_peaks.json`, already measured for `@@mem`), and for a first build the model refitted to the peaks measured here (chunks and hot pieces) | `build.py` `mem_need` | 13-16 compilers instead of ~10 on this PC: about 10-15 % of the compile | the floor, the reserve, the giants rule and the free-memory reading stay; a file without a measurement is counted as before or higher |
| S4 | **The launcher sets the build's priority and wakes**: no EcoQoS on the build or on `--prepare-shaders` (make_game does it for itself; the launcher does it for the tree), the PC kept awake for the preparation too | `tf-logic` build runner | avoids the slowdowns of issue 87 when the window is in the background | already the policy; extended to the whole process tree |
| S5 | **The preparation starts no later than it must**: measured first. Candidates: link `triforce_vk.dll` and make the shader list right after the lift (the renderer is already compiled beside it) so that translation can run while the game's code compiles, on the threads the compile leaves idle | `make_game.py` | open until measured | the game exe keeps its name (`Triforce.exe`): NVIDIA files its cache by program name (`gpu/vk/warm_bounded.h`); stamp variables are the same for prepare and play |

What is **not** proposed: other compile flags (they change the game, and the lab found no speed in them), worker counts
or grouping inside the preparation (the handheld session's), a Rust copy of `build.py` or the lift.

## 4. Process and compatibility rules

- One build at a time per work folder (make_game's own lock), cancel kills the whole tree (Job Object on Windows,
  process group on Linux), what was built is kept for the next try.
- The child's environment is the C# launcher's (`PYTHONIOENCODING`, `HOOKSHOT_BUILDER_EXE`, `HOOKSHOT_NGX_SDK`, the tool
  folders, `--fsr` on Windows, DLSS's `--fetch-ngx-sdk --accept-nvidia-license`), plus `HOOKSHOT_NATIVE_TOOL`.
- The game is started with no arguments and `HOOKSHOT_NO_UPDATE_CHECK=1`, from its folder, as now.
- Version: `TriforceVersion` from the release tag as today (`dev` for a local build).

## 5. Visual polish (the owner's request)

The page keeps its layout, screens, focus model and controller support; the polish is in the CSS and small markup, kept
to the colour scheme's variables (`docs/launcher-color-scheme.md`) so every colour choice still recolours it:

- **Depth and light**: a slow, soft light behind the crest and the hero art; glass panels (backdrop blur, a hairline
  gold border, an inner highlight) for the cards and sheets; layered shadows instead of flat ones.
- **Type**: tighter display headings with optical sizes, a clearer hierarchy between eyebrow, title and lead; tabular
  figures for times and percentages.
- **The work screen**: a progress bar with a moving sheen and a glow at its head, the stages as a stepper with done,
  now and next states, the time left set large; the shader row names the GPU.
- **Motion**: one easing curve and one set of durations for every screen change (fixing the frame where one screen shows
  over another when the jump panel switches screens), focus rings that move between items, and nothing animated when the
  system asks for reduced motion.
- **Home**: the game's art with a gentle parallax and vignette, the Play button with a lit edge, the pill and news as
  cards.

Before/after screenshots of every screen go with the change, from the page's own preview (`demo.js`) and from the Rust
launcher's window.

## 6. How it is checked

- `python -I -B tests/run_all.py`: no new failure against the base. The tests that read `launcher/` C# keep reading it
  (it stays); new tests read the Rust sources where they pin the same behaviour (the `make_game.py` arguments, the
  protocol, the music line, the colour scheme).
- `cargo test` in `launcher-rs/`: the ported LogicTests, the extraction comparison, the protocol and time-left cases.
- Before/after build times per stage, interleaved (base, new, base, new), same inputs, on this PC: a `.nup` first build,
  a folder first build and an update; the preparation timed apart.
- The game the Rust launcher builds is compared with the C# launcher's: same objects (by key), same game folder files,
  and a play of the same scenes.

## 7. What was done, and what it measured

12-05, on this branch (local commits, nothing pushed). Measured on the PC of section 1, interleaved (base, new, base,
new...), same inputs, one build at a time on the PC, with the owner's programs quiet; the base is `aee1cd1`.

### The speed changes

| # | Outcome | Measured |
|---|---|---|
| S1 | **Dropped.** `triforce-tool nup-extract` writes nup.py's files byte for byte on every thread, but Windows Defender scans what an unsigned program writes far longer than what `python.exe` writes. The tool keeps the command (its test compares it with nup.py) for a later signed build; make_game does not call it | the same .nup's romfs: nup.py 55.0 / 56.2 / 56.2 s, the tool 68.2 / 59.9 / 61.9 s (4 and 16 threads) |
| S2 | **Kept.** A romfs folder is mirrored beside the lift (`overlap_folder_mirror`), by `triforce-tool mirror` when `HOOKSHOT_NATIVE_TOOL` names it, else `link_or_copy` as before | the mirror alone (186,587 links): `link_or_copy` 82.6 s cold / 45.6 s warm, the tool 34.7 / 34.9 s. A first build: the read's 66-80 s leave the critical path while the lift (70-104 s) runs |
| S2b | **Kept.** The read goes on beside the compile too (`romfs_in_place`, waited for at the finish): with the translation kept, the lift is 0 s and the mirror was the whole wait | the same rebuild as S3, interleaved: base 340.0 / 340.2 s; this branch 270.6 / 268.6 s with `link_or_copy`, 268.6 / 264.5 s with `triforce-tool` (-21 %). The read stage 79 s against 20 s (the exefs), the finish 1 s in every run (the mirror ended inside the compile), the compile 256 s against 239-245 s (S3). The game folder's romfs after: all 186,587 files, each a hard link to the player's |
| S3 | **Kept.** The memory gate counts a file compiled with its giants cut by what such files took (`mem_need`'s cut) | a rebuild compiling the 76 game files again (the lift kept), three of each: compile 248 / 250 / 256 s (base) against 242 / 244 / 241 s, -3.6 %; the PC's CPU in the compile 78-79 % against 82 %; free memory never under 7.1 GB (base 7.9); compilers at once, on average over the compile (its tail of the last few files included), 10.8-11.3 against 11.9-12.0; no file's peak over what it was counted at, in either. Less than section 3 hoped (13-16 compilers, 10-15 %): more compilers at once each run slower (2,750-2,800 compiler-seconds against 2,870-2,910), and the compile's last minute is a few long files either way |
| S4 | **Nothing to change.** The build already turns Windows' power throttling off for itself and every process it starts (`no_throttle` in make_game, build, the emit pool and the prompts) and keeps the PC awake through the preparation; the Rust runner keeps the C# runner's priority (normal, below normal only with `HOOKSHOT_LOW_PRIORITY=1`) | - |
| S5 | **Not done.** The preparation runs inside the game's exe (`Triforce.exe --prepare-shaders`), which needs the whole game linked; starting it during the compile needs a prepare-only host, a change to `host/` and the renderer's interface, not to the launcher. The gain would be small on this PC anyway: the compile leaves about 18 % of 16 threads idle for 250 s (about 720 CPU-seconds) against the preparation's 9,431 | - |

`compile_peaks.json` (each file's measured peak from the last build, in section 3's S3) was not done: the refit alone
leaves every one of the 76 files counted over its peak (27 MB at the least), and a per-file record would add a file the
work folder must keep in step with the lift for a few more compilers at most.

### Before and after, stage by stage

A first build, four in a row alternating base and this branch (12-05 18:05 to 18:35): each from the owner's romfs and exefs
folders read in place into an empty work folder and an empty game folder (no object cache, no translation kept), the
tools' profiles beside the source in both (`work/`: the hot list, the pieces' and the renderer's profiles, the pipeline
list, as a player's tools carry them), `--no-prepare-shaders`. Base: `aee1cd1`. This branch: S2, S2b and S3, with
`triforce-tool` (the release build) as the Rust launcher passes it. Times from each build's own summary.

| Stage | Base, run 1 / run 2 | This branch, run 1 / run 2 | Change (mean) |
|---|---|---|---|
| before the game files | 1 / 1 s | 1 / 1 s | 0 |
| read | 74 / 73 s | 22 / 22 s | **-51.5 s** (the exefs alone; the romfs mirrored beside the lift and the compile) |
| lift | 103 / 102 s | 101 / 105 s | +0.5 s |
| compile | 292 / 266 s | 274 / 256 s | -14 s |
| finish | 8 / 4 s | 4 / 4 s | -2 s |
| **the build** | **478.9 / 446.4 s** | **402.4 / 388.8 s** | **-67.1 s (-14.5 %)**; by pair -76.5 and -57.6 s |

A rebuild that compiles the game's code again (the translation kept, as after an update of the tools' code): -73.6 s
(-21.6 %), from 340.0 / 340.2 s to 268.6 / 264.5 s (S2b above).

The shader preparation's code is the same on both sides (S5 not done; its threads and grouping are the handheld
session's) and was not timed again: section 1's 842 s from empty caches stands for both.

**The same game.** The base's and this branch's game folders hold the same 186,665 files, and every file of the romfs
is the same file on the disk in both (a hard link to the player's). The files whose bytes differ (`Triforce.exe`,
`triforce_vk.dll`, the prompts' fonts, `.triforce_installed.json`) differ as much between two builds of the same tree;
`Triforce.exe` is 512 bytes longer from this branch's tree only because its assertions name their source files by the
tree's path, which is longer (compared file by file with a script of the lab, not in the repo).

A first set of these four builds was set aside: its base tree was a `git archive`, which leaves out the ignored `work/`,
so the base translated the game without the hot list (73 files against 76) and the comparison was not of like with like.

### The launcher

`launcher-rs/` builds `TriforceSetup.exe` (12.6 MB, the C runtime linked in; the .NET one is 40 MB) and
`triforce-tool.exe` (0.6 MB). Every C# file of `launcher/` has its Rust module (the workspace's README maps them), and
what the player and the files see is the C# launcher's: messages, settings names, file formats, the page's messages and
commands, the build's arguments and environment (plus `HOOKSHOT_NATIVE_TOOL`). The page is `launcher/ui`, built into the
exe, so the polish of section 5 is in both launchers.

Checked:

- `cargo test` in `launcher-rs/`: 218 tests pass (`triforce-launcher` 43, `tf-logic` 86 with the 46 ported LogicTests
  checks, `tf-gamefiles` 50, `tf-features` 25 and one that needs the game's files, `tf-native` 14), and `cargo clippy`
  has nothing to say. Two expectations were wrong in the port, not the code, and were set to the C#'s own answers: .NET
  rounds `Math.Round(33.335, 2)` to 33.34, and Link's scene lists its textures in the roles' C# order.
- `python -I -B tests/run_all.py`: 243 passed, 83 failed. The same 83 fail on the base `aee1cd1`, run the same way
  beside it, each with the same message (its temporary folders' names and `make_game.py`'s line numbers aside); the 3
  more that pass are this branch's own.
- `tests/test_rust_launcher.py` (12 checks) reads the Rust sources as the launcher tests read the C#: the build's
  arguments and environment against `BuildRunner.cs`, the page's messages, the exe's name, icon and browser arguments.
  `nx2/test_native_tool.py` holds `triforce-tool mirror` to `link_or_copy` and `nup-extract` to `nup.py`, file for file.
- **End to end**, the release exe in a test root of its own (`TRIFORCE_TEST_ROOT`: its settings, install, work and game
  folders inside it). Its tools: a git archive of this branch, the tools' Python, and what a player's tools carry beside
  the source (`work/`'s profiles, `SDL2.dll`, `renhdrum.dll`); the compilers and SDKs the owner's installed tools', read
  in place; the release check pointed at a closed port, so nothing was downloaded. The owner's romfs and exefs were
  handed over as if dropped (`TRIFORCE_TEST_INTAKE`) and read in place, and Build was pressed by the page itself
  (`TRIFORCE_SHOT_JS`). From the press to "Your game is ready": 10 min 17 s. Before the game files 38 s (RenoDX's
  shaders compiled once for a new tools folder; 1 s in the builds above, whose RenoDX was made), read 22 s, lift 109 s,
  compile 267 s, finish 4 s: the builds above to within their spread, so the launcher adds nothing to the build. Then
  the shader preparation, 176 s, with NVIDIA's shader cache where the driver keeps it (section 1's 842 s had an empty
  one of its own): not a comparison.
- **The game it built is the same game**: its folder holds the files of this branch's build above, file for file (the
  romfs the same files on the disk, the other files' bytes as alike as two builds of one tree), plus the shader
  preparation's 18 files and `triforce_version.txt` (the install's version, which a build from a source tree has not).
- **It starts and plays**: Play started it from the launcher, and the game of an earlier test root too (its tools a
  git archive alone, without the profiles): three runs. The launcher showed the game running for as long as it ran
  (34 s in one run) and went back to Home within 3 s of its last process ending; the game's crash watch reported
  nothing. The earlier root's game, started from its folder without the launcher, with a player's environment and with
  the test run's, ran 20 s each time and closed.

Left for the owner, or for later:

- **The switch.** The C# launcher stays in `launcher/`. Releasing the Rust one means `setup/build.ps1` and the release
  workflow building `launcher-rs` (`cargo build --release`) and shipping `triforce-tool.exe` beside `TriforceSetup.exe`
  (the launcher passes it to the build when it is there, `link_or_copy` otherwise).
- **Linux** builds, passes its tests and runs (*Linux* below), but only under WSL1 with a virtual display: a look on a
  Linux desktop and on a Deck (gamescope, the AppImage, a build and a game) comes before releasing it there.
- **Kept as the C# has them**, as section 2 said: a second start does not bring the first window to the front (the
  instance lock's `listen` is never called), `play` takes no save slot, the welcome screen's Discord link opens nothing.
  Also kept: the uninstaller's `cmd /c timeout /t 2` waits nothing when a GNU `timeout` is first on the PATH (as under
  Git Bash).
- **Test runs**: the launcher sets WebView2's browser arguments itself, as the C# one does, so
  `WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS` (a remote debugging port) is not used; `TRIFORCE_SHOT_JS` runs a script in the
  page once it is up (the runs above pressed Build and Play with it).
- **The owner's fixes of 12-05** (from the Rust launcher's window): a long game folder ran the reveal's bar past its
  right edge (each cell now keeps its share, and a folder too long for its cell keeps its drive and last folders with
  "…" between, the whole path on hover), and a drag or Ctrl+A turned the page's text blue (nothing is selected now but
  what is typed); a picture dragged from the page onto itself no longer throws.

### On v0.9.3 (12-06)

Branch `claude/rust-launcher-093`: upstream v0.9.3 (`59698ae`), this work on it, and 0.9.3's launcher changes ported:
the game options (frame generation's method and multiplier replace the three old rows; the camera row; aspect ratio
and field of view help), the season (`tf_logic::season`, the page's Christmas look), the shell told once the icons
changed (`shell_icons`), the mods' order keeping the launcher's own `~` folders, the Randomizer (OOTRR 0.9.0 built in,
OOTRR's own updates with their hash checks) and the Character page (eyes, the BC7 dye, Linkle's colours). The two pages
wait for each other over OOTRR as the C# ones do.

v0.9.3.1's hotfix (`6d06932`, the page only, so both launchers take it) is on the branch too: the Christmas candle in the
title bar animates its light, no longer its size, and the snow is drawn at most about 60 times a second. The Rust
launcher's window turns on WebView2's non-client regions as the C# one does, so it had the same fault (an animated
transform in the drag area keeps the window thread busy). Checked from inside the page each exe serves: before, the
candle's keyframes animate a transform and the snow has no limit; after, neither. The CPU itself was not compared: a
window behind others is not drawn by WebView2, so both read the same there (the hotfix's own measurement: 18-22 % of a
core at 165 Hz before).

### Linux (12-06)

This PC's firmware has virtualization off, so WSL1 (no WSL2, no GPU): Ubuntu 24.04.5 with WebKitGTK 4.1 / GTK 3.24, Rust
1.100, the launcher built from the branch in the Linux file system and run under Xvfb.

- **Builds** after two fixes the first Linux compile found: gtk 0.19 takes a file chooser's filters by value, and GDK's
  window read-back is a method of its window there.
- **Tests**: 239 pass on Linux, 243 on Windows (four are Windows-only), and `cargo clippy` is clean on both. Two checks
  had Windows' answers built in, as their C# originals (run on Windows only) did: a first start on Linux goes Home, not
  to the tools (the AppImage carries them, `Updater.cs`'s `!ctx.IsWindows`), and the "nothing above the folder" check
  of the Randomizer's unpacking found the `ootrr` folder itself, the Linux program having its name (now `is_file`).
- **Runs**: `TRIFORCE_SHOT`/`TRIFORCE_SHOT_JS` now work on Linux too (the routine shared, the page read back through
  GDK). Without libnotify the launcher stops with exit code 4 before its window, as the C# did (AppRun then opens the
  classic builder). With it, the page is up within 3 s on the welcome screen with the desktop's frame (no page-drawn
  buttons), the season and fonts as on Windows, and messages both ways; handed the owner's game folder (read in place
  through `/mnt/c`), it read the logo and the music in 0.2 s and showed the reveal; it closed itself with exit code 0.
- **Not run here**: a build of the game and Play (no GPU or Vulkan under WSL1), the file picker, drag and drop, sound.

### A pass for bugs (12-06)

The 0.9.3 port read against the C#'s 0.9.3 changes hunk by hunk (game options, season, shell icons, mods' order, startup,
benchmark, build runner; the Randomizer; the Character tab with the BC7 encoder): they match, but for these, now fixed:

- **A stalled answer held the Randomizer busy for good** (and the release check past its 20 s): a server that sent its
  headers and then nothing kept `download::text` in a read that never heard Cancel, so "Checking…" or OOTRR's update
  stayed on (Make seed, Apply and the built-in refused) until the launcher closed. The body is now read on a thread of
  its own and waited for with Cancel heard, as the C#'s token covers the read (`hardening`: a stalled server, back in
  0.3 s after Cancel).
- **Stop ended OOTRR but not what it started** (the C#'s `Kill(true)`): now its whole tree (`taskkill /T`; on Linux a
  process group of its own). A Randomizer test's fake OOTRR starts a child holding a file of the build: with the old stop
  the build folder stayed, now it and the child are gone.
- Smaller: a Linux exit by a signal is 128 + the signal, as .NET says it; the icons' stamp for a missing exe is
  1601-01-01's ticks, as `File.GetLastWriteTimeUtc`.

Left as they are: the benchmark's "Frame generation" line reads only the new key, as the C# does (an options file with
only the old keys shows Off there; nothing is written wrong); a crafted model whose offsets wrap is read without its
parameters where the C# throws.

Also checked: every command the C# backend takes has its Rust handler (68), and every message the page takes from the C#
is sent by the Rust; the Python suite fails nothing that v0.9.3.1 does not (250 / 88 against 248 / 87, the one more the
known timing flake of `test_triforce_ctl.py`, which fails on v0.9.3.1 too); every page walked in the release exe on a
test install with a built game (no page error, no rejected promise; the Settings page's five game tabs, the new rows'
choices as this NVIDIA PC should have them: Off, Triforce, AMD FSR 3.1, NVIDIA DLSS; the multiplier "Not used" while
frame generation is off); on Linux the welcome and reveal screens again. Tests: 243 on Windows, 239 on Linux, clippy
clean on both.
