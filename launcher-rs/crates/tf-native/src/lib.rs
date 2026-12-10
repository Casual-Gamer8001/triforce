//! The build's file work done on every thread (docs/rust-launcher.md section 3, S1 and S2).
//!
//! `nx2/make_game.py` runs `triforce-tool` in place of its own Python for two steps when `HOOKSHOT_NATIVE_TOOL` names it:
//!
//! - `nup`: a `.nup` package's romfs unpacked as `nx2/nup.py --extract <dir> --only romfs` unpacks it, file for file and byte
//!   for byte, with the same checks and the same `zs_checked.json`, but its members written side by side;
//! - `mirror`: a romfs folder mirrored into the game folder by hard links, as `make_game.link_or_copy` does, side by side.
//!
//! Without the tool, or with `HOOKSHOT_NATIVE_TOOL` unset, make_game does both in Python as before.

pub mod extract;
pub mod fsx;
pub mod jsonx;
pub mod mirror;
pub mod nup;
pub mod zframe;

/// How many threads a step uses when it is not told: one per processor, at most 32.
pub fn default_jobs() -> usize {
    std::thread::available_parallelism().map(|n| n.get()).unwrap_or(4).clamp(1, 32)
}

/// A failure said as nup.py says it: its SystemExit text (printed, exit status 1).
#[derive(Debug)]
pub struct Exit(pub String);

impl std::fmt::Display for Exit {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.0)
    }
}

impl std::error::Error for Exit {}

impl From<std::io::Error> for Exit {
    fn from(e: std::io::Error) -> Self {
        Exit(e.to_string())
    }
}
