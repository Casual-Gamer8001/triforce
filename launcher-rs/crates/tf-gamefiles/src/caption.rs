//! Ports `launcher/Core/GameFiles/Caption.cs`.
//!
//! A save slot's picture: each slot folder of the game's saves (slot_00 .. slot_05) has a caption.sav that holds, among the
//! slot's details, a JPEG of the place the player saved (research/scratch/t09_caption.py). The JPEG is taken as the bytes
//! from its first start marker (FF D8 FF) to its last end marker (FF D9), which needs no knowledge of the .sav layout.

use std::path::Path;

/// The JPEG inside a caption.sav's bytes, or None when there is none.
pub fn jpeg(caption_sav: &[u8]) -> Option<Vec<u8>> {
    let from = caption_sav.windows(3).position(|w| w == [0xFF, 0xD8, 0xFF])?;
    let to = caption_sav.windows(2).rposition(|w| w == [0xFF, 0xD9])?;
    if to < from {
        return None;
    }
    Some(caption_sav[from..to + 2].to_vec())
}

/// The JPEG of a caption.sav file (read only, shared with the game), or None when there is none.
pub fn jpeg_from_file(caption_sav_path: &Path) -> anyhow::Result<Option<Vec<u8>>> {
    // (std opens files shared for reading, writing and deleting, as FileShare.ReadWrite | FileShare.Delete)
    let data = std::fs::read(caption_sav_path)?;
    Ok(jpeg(&data))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_jpeg_between_its_markers() {
        let sav = [1, 2, 0xFF, 0xD8, 0xFF, 0xE0, 9, 0xFF, 0xD9, 7, 0xFF, 0xD9, 5];
        assert_eq!(jpeg(&sav).unwrap(), vec![0xFF, 0xD8, 0xFF, 0xE0, 9, 0xFF, 0xD9, 7, 0xFF, 0xD9], "to the last end marker");
        assert_eq!(jpeg(&[0xFF, 0xD9, 0, 0xFF, 0xD8, 0xFF]), None, "an end only before the start");
        assert_eq!(jpeg(&[0, 1, 2]), None);
    }
}
