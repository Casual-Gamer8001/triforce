# launcher-rs: the launcher in Rust

The design is [docs/rust-launcher.md](../docs/rust-launcher.md). This workspace ports the C# launcher (`launcher/`) one
file at a time and adds `triforce-tool`, the build's file work done in parallel.

| Crate | Ports | Notes |
|---|---|---|
| `tf-gamefiles` | `launcher/Core/GameFiles/*.cs` | no dependency on the others |
| `tf-logic` | `launcher/Logic`: Platform, Settings, TriforceContext, Log, BuildInfo, Languages, LauncherColor, Guard, Release, Tools, Startup, Updater, LinuxUpdate, Install, Game, GameIntake, Build, Gpu, Saves, Steam, Benchmark, Mods/Mods.cs, Mods/ModManager.cs | the core every page uses |
| `tf-features` | `launcher/Logic`: Mods/GameBanana*.cs, GameOptions, TexturePack, Randomizer, Character | the pages' features |
| `triforce-launcher` | `launcher/App`: Program, Backend.*, Content, Host | the window (wry + tao) and the page (`launcher/ui`, embedded) |
| `tf-native` | `nx2/nup.py`'s romfs unpack, `make_game.link_or_copy` | `triforce-tool` |

## How the port maps the C#

- **One Rust module per C# file**, its name in snake_case, in the same folders: `Logic/Guard/Download.cs` is
  `tf-logic/src/guard/download.rs`, `Logic/Build/BuildRunner.cs` is `tf-logic/src/build/build_runner.rs`. Its first lines
  say which C# file it ports.
- **Names.** A C# type keeps its name (`TriforceContext`, `BuildRunner`). Methods and properties are snake_case: a property
  is a method (`ctx.home()`), a setter `set_<name>`. A static class is a module of free functions (`Release.Fetch` is
  `release::fetch`); a name that is a Rust keyword takes a `_` (`Mods.Unsafe` is `mods::unsafe_`). Constants are
  `SCREAMING_CASE` in the module of their class.
- **What the player and the files see is kept byte for byte**: every message, toast, log line, file name, file format,
  setting name, JSON field and its order, exit code and command name is the C# one. Comments keep the C# file's reasons
  (shortened where the C# repeats itself), with `(C#: <File>.cs)` where a behaviour is ported as is.
- **Errors**: `anyhow::Result`. An exception whose message the C# shows the player is `anyhow::bail!("<the same
  message>")`. An exception a caller catches by its type (`ModsException`) is a small error type the caller downcasts.
- **Paths** are `&Path` in and `PathBuf` out at module boundaries; `tf_logic::paths` has the C# helpers
  (`full_path` = `Path.GetFullPath`, `same_path`, `inside`). Never the ANSI code page: Windows calls take wide strings.
- **JSON** is `serde_json::Value` (objects keep their order, as `JsonNode` does).
- **Threads, not async**: an `async Task` method becomes a blocking function; the App calls it on a worker thread.
  Cancellation is `tf_logic::cancel::Cancel` (a shared flag), progress a `&dyn Fn(...)`.
- **HTTP** is `ureq`, with `BuildInfo`'s User-Agent, as `HttpClient` was used.
- **Both systems**: `#[cfg(windows)]` and `#[cfg(unix)]` as the C# `IsWindows` branches. Build and test on Linux too
  (Ubuntu 24.04: `libwebkit2gtk-4.1-dev libgtk-3-dev libxdo-dev`, and `libnotify4` to run): a check that holds only
  on one system says which (docs/rust-launcher.md, section 7, *Linux*).
- **Tests**: each `launcher/LogicTests` check becomes a `#[test]` with the same inputs and expectations, in the module
  (`#[cfg(test)] mod tests`) or in `crates/<crate>/tests/`. Tests make their own temporary folders, run with a
  `TRIFORCE_TEST_ROOT`-style context, and read no game file: a C# check that reads the owner's game folder is ported as
  a test that skips (and says so) when that folder is not there.

## Building

    cargo build --release -p triforce-launcher -p tf-native
    cargo test

On the lab PC every cargo command goes through `scripts/cargo-locked.sh` of the lab (one heavy build at a time).
