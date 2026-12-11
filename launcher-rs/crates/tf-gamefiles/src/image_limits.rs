//! Ports `launcher/Core/GameFiles/ImageLimits.cs`.
//!
//! ((Triforce, 11-26) The sizes a texture of the game may have. A texture's width and height come from its file's header:
//! before they size an output buffer (width * height * 4), they are checked, so a damaged or crafted file is refused with a
//! reason instead of asking for gigabytes or wrapping to a negative size.

use crate::error::invalid_data;

/// The widest and tallest texture taken (the game's largest are far smaller; 16384 x 16384 x 4 bytes fits an int).
pub const MAX_SIDE: i32 = 16384;

/// Refuses a size no texture of the game has (InvalidData).
pub fn check(width: i32, height: i32) -> anyhow::Result<()> {
    if width <= 0 || height <= 0 || width > MAX_SIDE || height > MAX_SIDE {
        return Err(invalid_data(format!("a texture of {width} x {height}, which no texture of the game is")));
    }
    Ok(())
}
