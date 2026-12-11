//! The launcher's logic without a window: a port of `launcher/Logic` (C#), the core. One module per C# file, in the same
//! folders (`Logic/Guard/Download.cs` is `guard::download`), its name in snake_case. What the player and the files see is the
//! C# launcher's byte for byte: messages, log lines, file names and formats, setting names, exit codes.
//!
//! The App (`triforce-launcher`) calls, in order: [`startup::run`] (arguments, the one-launcher lock, which screen), then
//! [`updater::Updater`] (the release check, Update & merge, the launcher's own update), [`tools::ToolsInstaller`],
//! [`game_intake::GameIntake`] (the player's game files), [`build::build_runner::BuildRunner`] (make_game.py), [`game::Game`]
//! (Play), [`saves::Saves`], [`mods::mod_manager::ModManager`], [`steam::SteamLibrary`] and [`benchmark::Benchmark`].
//! Everything takes a [`triforce_context::TriforceContext`]: nothing keeps state in statics.

pub mod build_info;
pub mod cancel;
pub mod html;
pub mod languages;
pub mod launcher_color;
pub mod log;
pub mod paths;
pub mod triforce_context;

pub mod platform;

pub mod guard;

pub mod bench_advice;
pub mod benchmark;
pub mod build;
pub mod game;
pub mod game_intake;
pub mod gpu;
pub mod install;
pub mod linux_update;
pub mod mods;
pub mod release;
pub mod saves;
pub mod season;
pub mod shell_icons;
pub mod startup;
pub mod steam;
pub mod tools;
pub mod updater;

pub use cancel::{Cancel, Cancelled};
pub use platform::i_platform::Platform;
pub use triforce_context::TriforceContext;
