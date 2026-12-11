//! launcher/Logic/Randomizer: the Randomizer page's seeds, made with OOTRR.
//!
//! The page: [`Ootrr::have`] and [`Ootrr::install`] (the program), [`Randomizer::schema`] (its settings, a [`RandoSchema`]),
//! [`Randomizer::load_choices`] and [`Randomizer::save_choices`], [`Randomizer::decode`] (a settings string),
//! [`Randomizer::check`] (would OOTRR take them), [`Randomizer::make`] (a seed, on), and [`Randomizer::seeds`],
//! [`Randomizer::use_`], [`Randomizer::off`] and [`Randomizer::remove`] (the seeds there). ((Triforce, 12-05) OOTRR's own
//! updates: [`OotrrUpdates`] (the check and the update) and [`Ootrr::in_use`] (the release that is run).)

pub mod ootrr;
pub mod ootrr_update;
pub mod rando_schema;
#[allow(clippy::module_inception)]
pub mod randomizer;

pub use ootrr::{Ootrr, OotrrError, OotrrFile, OotrrPin, OotrrRun};
pub use ootrr_update::{OotrrAsset, OotrrCheck, OotrrRelease, OotrrUpdates};
pub use rando_schema::{JsonObject, RandoChoice, RandoDep, RandoGroup, RandoPreset, RandoSchema, RandoSetting, RandoState};
pub use randomizer::{RandoChoices, RandoCosmetics, RandoMade, RandoSeed, Randomizer};
