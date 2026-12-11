//! launcher/Logic/Mods: the Mods page's GameBanana browser and its installs (the mods folder itself, ModManager and Mods, is
//! tf-logic's `mods`).
//!
//! The page: [`GameBanana::list`] and [`GameBanana::search`] (a page of [`GbMod`] cards), [`GameBanana::details`] (a mod's
//! files), [`GameBanana::thumbnail`] (a card's picture), then [`GameBananaInstaller::install`] (a mod into mods, a kit into kits
//! and started) and [`GameBananaInstaller::state`] (installed, and an update there).

pub mod game_banana;
pub mod game_banana_installer;
pub mod hyrule_survivors;   // ((Triforce, 12-07) Hyraald's Hyrule Survivors, built from the player's game files by his own installer

pub use game_banana::{GameBanana, GbDetails, GbFile, GbMod, GbPage, GAME_ID};
pub use game_banana_installer::{kits, GameBananaInstaller, InstalledMod, Kit};
pub use hyrule_survivors::{HsInstalled, HsRelease, HsStep, HyruleSurvivors};
