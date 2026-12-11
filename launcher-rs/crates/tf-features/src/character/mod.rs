//! launcher/Logic/Character: the Character page, Link's and Linkle's colours.
//!
//! The page: [`link_colors::LinkColors::load_choice`] and [`link_colors::LinkColors::save_choice`] (the colours being picked),
//! [`link_colors::LinkColors::applied`] (the colours the game has), [`link_colors::LinkColors::calibrate`] and
//! [`link_colors::LinkColors::preview`] (the live tint and the exact preview), [`link_colors::LinkColors::apply`] and
//! [`link_colors::LinkColors::remove`] (the mod: "~Link colors", or ((12-05)) "~Linkle colors" for her),
//! [`link_colors::LinkColors::follow`] (her colours off and on with her mod), [`linkle::find`] (her mod).

pub mod link_colors;
pub mod linkle;

pub use link_colors::{CalMap, Choice, LinkColors, LinkPart};
pub use linkle::LinklePiece;

#[cfg(test)]
mod tests {
    /// tf-logic's mod manager knows the launcher's own folders by these names (ModManager.LauncherOwn) without seeing this
    /// crate: they must stay the same.
    #[test]
    fn launcher_own_folder_names() {
        use tf_logic::mods::mod_manager::{LINKLE_COLORS_FOLDER, LINK_COLORS_FOLDER, RANDOMIZER_SEED_PREFIX};
        assert_eq!(super::link_colors::MOD_FOLDER, LINK_COLORS_FOLDER);
        assert_eq!(super::link_colors::LINKLE_FOLDER, LINKLE_COLORS_FOLDER);
        let seed = format!("{}{}", crate::randomizer::randomizer::LAST, crate::randomizer::randomizer::PREFIX);
        assert_eq!(seed, RANDOMIZER_SEED_PREFIX);
    }
}
