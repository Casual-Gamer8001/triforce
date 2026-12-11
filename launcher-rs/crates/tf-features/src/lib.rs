//! The launcher pages' features: a port of part of `launcher/Logic` (C#). One module per C# file, in the same folders
//! (`Logic/Mods/GameBanana.cs` is `mods::game_banana`), its name in snake_case. What the player and the files see is the C#
//! launcher's byte for byte: messages, log lines, file names and formats.
//!
//! The App's pages call: [`mods`] (the Mods page's GameBanana browser and installs), [`game_options`] (the Options page's rows
//! and triforce_options.ini), [`texture_pack`] (Evil HD's textures), [`randomizer`] (OOTRR's seeds) and [`character`] (Link's
//! and Linkle's colours). Everything takes a [`tf_logic::TriforceContext`].
#![warn(missing_docs)]

pub mod character;
pub mod errors;
pub mod game_options;
pub mod mods;
pub mod randomizer;
pub mod texture_pack;
pub mod vr;   // ((Triforce, 12-06) the VR tab's version

mod json;
mod net_dict;

pub use net_dict::NetDict;
