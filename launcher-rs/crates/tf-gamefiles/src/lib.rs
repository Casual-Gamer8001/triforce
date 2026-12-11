//! The game's files as the launcher reads them: a port of launcher/Core/GameFiles (C#), one module per C# file.
//!
//! C# record-like types keep public fields; classes keep methods (a C# property is a method of the same name in
//! snake_case). Errors are `anyhow::Error`; the ones C# callers catch by type carry a [`GameFilesError`] whose
//! [`ErrorKind`] names the .NET exception (`error::kind`, `error::is`, `error::is_io`).

pub mod astc;
pub mod astc_encode;
pub mod bc7;
pub mod bc7_encode;
pub mod bfres;
pub mod block_linear;
pub mod bntx;
pub mod bwav;
pub mod caption;
pub mod error;
pub mod folder_source;
pub mod fska;
pub mod game_media;
pub mod i_game_source;
pub mod image_limits;
pub mod link_scene;
pub mod numerics;
pub mod nup_source;
pub mod overlay_source;
pub mod png;
pub mod texture_recolor;
pub mod zs;

mod dotnet_math;
mod dotnet_sort;
mod parallel;

pub use error::{ErrorKind, GameFilesError};
pub use bfres::{Bfres, BfresBone, BfresMaterial, BfresShape};
pub use bntx::{block_compression, Bntx, BntxTexture};
pub use bwav::Pcm;
pub use folder_source::FolderSource;
pub use fska::FskaPose;
pub use game_media::GameMedia;
pub use link_scene::LinkScene;
pub use i_game_source::{game_source, IGameSource};
pub use nup_source::{NupSource, NupTitle};
pub use overlay_source::OverlaySource;
pub use texture_recolor::ColorBand;
pub use zs::Zs;
