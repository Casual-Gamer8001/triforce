//! The game's in-game Options as the launcher reads and writes them (launcher/Logic/GameOptions): the rows
//! ([`game_options_schema::all`]), each a [`game_option_row::GameOptionRow`], and the game folder's triforce_options.ini
//! ([`game_options_file::GameOptionsFile`]).
//!
//! The Game options page: [`game_options_file::GameOptionsFile::load`], then per row [`game_options_file::GameOptionsFile::get`],
//! [`game_options_file::GameOptionsFile::label`] and [`game_options_file::GameOptionsFile::choices_of`]; a change with
//! [`game_options_file::GameOptionsFile::set`], written with [`game_options_file::GameOptionsFile::save`] (not while the game
//! runs). The page's tabs and sections: [`game_options_schema::rows_of`], [`game_options_schema::sections`].

pub mod game_option_row;
pub mod game_options_file;
pub mod game_options_schema;

pub use game_option_row::{GameOptionChoice, GameOptionKind, GameOptionRow, GameOptionTab, GameOptionValues};
pub use game_options_file::GameOptionsFile;
pub use game_options_schema::{KeyNotFound, LatencyVendor};
