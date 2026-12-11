// SPDX-FileCopyrightText: Copyright 2025 suyu Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

//! Ports `launcher/Core/GameFiles/BlockLinear.cs`.
//!
//! (Triforce) The Tegra GPU's block-linear texture layout undone, ported from suyu's video_core/textures/decoders.cpp
//! (SwizzleImpl with TO_LINEAR false, depth 1). A texture is stored in GOBs (64 bytes by 8 rows, 512 bytes), stacked
//! 2^blockHeight GOBs tall into blocks; blocks run left to right, then the next row of blocks.
//!
//! Inside a GOB this is the Switch 2's order, as in our suyu's decoders.h: the Tegra X1's (x bits 0-3, 5, 8 / y bits 4,
//! 6, 7) with offset bits 5 and 6 swapped, so x bit 4 lands on bit 6 and y bit 1 on bit 5. (The X1's order, which most
//! Switch tools use, scrambles this game's textures in 4x4-block patches.)
//!
//! The low four bits of x pass through unchanged, so each row is moved 16 bytes at a time (every element size divides
//! 16): the same bytes land where the C#'s element-by-element copy puts them.

use crate::error::{invalid_data, not_supported};
use crate::image_limits;

const GOB_SIZE_X_SHIFT: i32 = 6; // 64 bytes
const GOB_SIZE_Y_SHIFT: i32 = 3; // 8 rows
const GOB_SIZE_SHIFT: i32 = GOB_SIZE_X_SHIFT + GOB_SIZE_Y_SHIFT; // 512 bytes

/// The position of a byte inside its GOB: pdep of x into SWIZZLE_X_BITS 0b1_0100_1111 and of y into SWIZZLE_Y_BITS
/// 0b0_1011_0000.
#[inline]
fn swizzle_x(x: usize) -> usize {
    (x & 15) | (x & 16) << 2 | (x & 32) << 3
}

#[inline]
fn swizzle_y(y: usize) -> usize {
    (y & 3) << 4 | (y & 4) << 5
}

/// The size a block-linear image takes, in bytes.
pub fn size(width: i32, height: i32, bytes_per_element: i32, block_height_log2: i32) -> i64 {
    let aligned_width = (width.wrapping_mul(bytes_per_element).wrapping_add(63)) & !63;
    let rows = 1i32.wrapping_shl((GOB_SIZE_Y_SHIFT + block_height_log2) as u32);
    let aligned_height = (height.wrapping_add(rows - 1) / rows).wrapping_mul(rows);
    aligned_width as i64 * aligned_height as i64
}

/// The layout's numbers for one image: (pitch, block size, block height mask, x shift).
fn layout(width: usize, bytes_per_element: usize, block_height_log2: usize) -> (usize, usize, usize, usize) {
    let pitch = width * bytes_per_element;
    let gobs_in_x = (pitch + 63) >> GOB_SIZE_X_SHIFT;
    let block_size = gobs_in_x << (GOB_SIZE_SHIFT as usize + block_height_log2);
    let block_height_mask = (1usize << block_height_log2) - 1;
    let x_shift = GOB_SIZE_SHIFT as usize + block_height_log2;
    (pitch, block_size, block_height_mask, x_shift)
}

/// Where row y starts its GOBs in the block-linear image.
#[inline]
fn row_offset(y: usize, block_size: usize, block_height_mask: usize, block_height_log2: usize) -> usize {
    let block_y = y >> GOB_SIZE_Y_SHIFT;
    (block_y >> block_height_log2) * block_size + ((block_y & block_height_mask) << GOB_SIZE_SHIFT)
}

/// A block-linear image made linear. width and height count elements (pixels, or blocks of a compressed format);
/// bytes_per_element is 1, 2, 4, 8 or 16. The result is width * height * bytes_per_element bytes, rows one after another.
pub fn deswizzle(input: &[u8], width: i32, height: i32, bytes_per_element: i32, block_height_log2: i32) -> anyhow::Result<Vec<u8>> {
    if !matches!(bytes_per_element, 1 | 2 | 4 | 8 | 16) {
        return Err(not_supported(format!("{bytes_per_element} bytes per element")));
    }
    // ((Triforce, 11-26) the sizes checked before anything is allocated: a header could ask for 2 GB, then be refused)
    image_limits::check(width, height)?;
    if width as i64 * bytes_per_element as i64 * height as i64 > i32::MAX as i64 || !(0..=5).contains(&block_height_log2) {
        return Err(invalid_data("a texture larger than the game has"));
    }
    if size(width, height, bytes_per_element, block_height_log2) > input.len() as i64 {
        return Err(invalid_data("the texture's data is shorter than its size calls for"));
    }
    let (w, h, bhl) = (width as usize, height as usize, block_height_log2 as usize);
    let (pitch, block_size, mask, x_shift) = layout(w, bytes_per_element as usize, bhl);
    let mut output = vec![0u8; pitch * h];
    for (y, row) in output.chunks_exact_mut(pitch).enumerate() {
        let base = row_offset(y, block_size, mask, bhl) + swizzle_y(y);
        let mut x = 0;
        while x < pitch {
            let n = (pitch - x).min(16);
            let at = base + ((x >> GOB_SIZE_X_SHIFT) << x_shift) + swizzle_x(x & 63);
            row[x..x + n].copy_from_slice(&input[at..at + n]);
            x += 16;
        }
    }
    Ok(output)
}

/// ((Triforce, 11-29) The other way: a linear image written into block-linear order, into output (at least size() bytes;
/// bytes the image does not cover are left as they are). For the Character page's recoloured textures.
pub fn swizzle(linear: &[u8], output: &mut [u8], width: i32, height: i32, bytes_per_element: i32, block_height_log2: i32) -> anyhow::Result<()> {
    if !matches!(bytes_per_element, 1 | 2 | 4 | 8 | 16) {
        return Err(not_supported(format!("{bytes_per_element} bytes per element")));
    }
    if size(width, height, bytes_per_element, block_height_log2) > output.len() as i64 {
        return Err(invalid_data("the texture's data is shorter than its size calls for"));
    }
    if width <= 0 || height <= 0 {
        return Ok(());
    }
    let (w, h, bhl) = (width as usize, height as usize, block_height_log2.clamp(0, 31) as usize);
    let (pitch, block_size, mask, x_shift) = layout(w, bytes_per_element as usize, bhl);
    if linear.len() < pitch * h {
        return Err(crate::error::out_of_range());
    }
    for (y, row) in linear[..pitch * h].chunks_exact(pitch).enumerate() {
        let base = row_offset(y, block_size, mask, bhl) + swizzle_y(y);
        let mut x = 0;
        while x < pitch {
            let n = (pitch - x).min(16);
            let at = base + ((x >> GOB_SIZE_X_SHIFT) << x_shift) + swizzle_x(x & 63);
            output[at..at + n].copy_from_slice(&row[x..x + n]);
            x += 16;
        }
    }
    Ok(())
}

/// The block height (log2, in GOBs) a smaller mip level uses: the texture's, halved while half of it still covers the
/// level's height (the GPU's rule).
pub fn mip_block_height(height_in_elements: i32, block_height_log2: i32) -> i32 {
    let mut bh = block_height_log2;
    while bh > 0 && (8 << (bh - 1)) >= height_in_elements {
        bh -= 1;
    }
    bh
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::error::{is, ErrorKind};

    /// The C#'s element-by-element deswizzle, as written there, to check the 16-byte runs against.
    fn reference(input: &[u8], width: usize, height: usize, bpe: usize, bhl: usize) -> Vec<u8> {
        let (pitch, block_size, mask, x_shift) = layout(width, bpe, bhl);
        let mut out = vec![0u8; pitch * height];
        for y in 0..height {
            let sy = swizzle_y(y);
            let oy = row_offset(y, block_size, mask, bhl);
            let mut x = 0;
            while x < pitch {
                let ox = (x >> GOB_SIZE_X_SHIFT) << x_shift;
                let at = oy + ox + (swizzle_x(x & 63) | sy);
                out[y * pitch + x..y * pitch + x + bpe].copy_from_slice(&input[at..at + bpe]);
                x += bpe;
            }
        }
        out
    }

    #[test]
    fn runs_match_the_element_copy_and_swizzle_undoes_it() {
        for (w, h, bpe, bhl) in [(3, 5, 4, 0), (17, 33, 4, 2), (40, 9, 16, 1), (100, 70, 8, 3), (5, 300, 1, 4), (64, 64, 2, 5)] {
            let n = size(w, h, bpe, bhl) as usize;
            let input: Vec<u8> = (0..n).map(|i| (i * 31 % 251) as u8).collect();
            let lin = deswizzle(&input, w, h, bpe, bhl).unwrap();
            assert_eq!(lin, reference(&input, w as usize, h as usize, bpe as usize, bhl as usize), "{w}x{h} {bpe} {bhl}");
            let mut back = vec![0u8; n];
            swizzle(&lin, &mut back, w, h, bpe, bhl).unwrap();
            assert_eq!(deswizzle(&back, w, h, bpe, bhl).unwrap(), lin, "swizzle then deswizzle: the same image");
        }
    }

    #[test]
    fn hardening_sizes() {
        // (Tests.Hardening: a 2 GB deswizzle from a 64-byte texture)
        assert!(is(&deswizzle(&[0u8; 64], 16384, 32767, 4, 0).unwrap_err(), ErrorKind::InvalidData));
        assert!(is(&deswizzle(&[0u8; 64], 4, 4, 3, 0).unwrap_err(), ErrorKind::NotSupported));
        assert!(is(&deswizzle(&[0u8; 64], 16, 16, 4, 0).unwrap_err(), ErrorKind::InvalidData), "shorter than its size");
        assert_eq!(mip_block_height(4, 4), 0);
        assert_eq!(mip_block_height(100, 4), 4);
        assert_eq!(mip_block_height(20, 4), 2);
    }
}
