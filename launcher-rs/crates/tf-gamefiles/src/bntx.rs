//! Ports `launcher/Core/GameFiles/Bntx.cs` (`BntxTexture`, `Bntx`, and `BlockCompression` as [`block_compression`]).
//!
//! BNTX: the Switch's texture archive (the game's UI art is in these, inside .bntx.zs files). Offsets as the lab's
//! research/scratch/t09_bntx.py reads them, little-endian:
//!
//! ```text
//!   BNTX header   0x24 u32 texture count, 0x28 u64 offset of the table of BRTI offsets
//!   BRTI          0x12 u16 tile mode (0 block-linear, 1 linear), 0x16 u16 mip count, 0x1C u32 format,
//!                 0x24 u32 width, 0x28 u32 height, 0x34 u32 block height (log2, in GOBs), 0x50 u32 image size,
//!                 0x58 u8[4] channel sources (R, G, B, A: 0 zero, 1 one, 2 red, 3 green, 4 blue, 5 alpha),
//!                 0x60 u64 name offset (u16 length, then the name), 0x70 u64 offset of the mip offsets (u64 each)
//! ```
//!
//! The format's high byte is the kind (0x0b RGBA8, 0x1a-0x1e BC1-BC5, 0x2d-0x3a ASTC 4x4 to 12x12), the low byte the
//! number type (1 unorm, 6 sRGB...). Only mip 0 of the first layer is decoded, as the launcher shows the art at full size.

use std::collections::HashMap;

use crate::error::{invalid_data, not_supported, out_of_range};
use crate::{astc, bc7, block_linear};

/// One texture of a BNTX archive.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct BntxTexture {
    /// The texture's name.
    pub name: String,
    /// Width in pixels.
    pub width: i32,
    /// Height in pixels.
    pub height: i32,
    /// The format (kind in the high byte, number type in the low).
    pub format: u32,
    /// The mip count as the file says it.
    pub mip_count: i32,
    /// 0 block-linear, 1 linear.
    pub tile_mode: i32,
    /// The block height, log2 in GOBs.
    pub block_height_log2: i32,
    /// Where mip 0's data starts in the file.
    pub data_offset: i64,
    /// The image's size in bytes, as the file says it.
    pub image_size: i64,
    /// The channel sources (R, G, B, A).
    pub channel_sources: [u8; 4],
    /// ((Triforce, 11-29) Where each mip level's data starts in the file (level 0 is `data_offset`).
    pub mip_offsets: Vec<i64>,
}

impl BntxTexture {
    /// The format's kind (high byte), e.g. 0x2d for ASTC 4x4.
    pub fn kind(&self) -> i32 {
        (self.format >> 8) as i32
    }

    /// A readable format name.
    pub fn format_name(&self) -> String {
        format_name(self.format)
    }
}

/// A parsed BNTX archive, with decoding of its textures to RGBA8.
pub struct Bntx {
    data: Vec<u8>,
    textures: Vec<BntxTexture>,
    by_name: HashMap<String, usize>,
}

/// The bytes at `at` as the C#'s `data.AsSpan((int)at)` reads them (the offset cut to an int, as the cast does).
fn bytes_at(data: &[u8], at: i64, n: usize) -> anyhow::Result<&[u8]> {
    let i = at as i32;
    if i < 0 || i as usize + n > data.len() {
        return Err(out_of_range());
    }
    Ok(&data[i as usize..i as usize + n])
}

fn u16_at(data: &[u8], at: i64) -> anyhow::Result<u16> {
    Ok(u16::from_le_bytes(bytes_at(data, at, 2)?.try_into().unwrap()))
}

fn u32_at(data: &[u8], at: i64) -> anyhow::Result<u32> {
    Ok(u32::from_le_bytes(bytes_at(data, at, 4)?.try_into().unwrap()))
}

fn u64_at(data: &[u8], at: i64) -> anyhow::Result<u64> {
    Ok(u64::from_le_bytes(bytes_at(data, at, 8)?.try_into().unwrap()))
}

fn byte_at(data: &[u8], at: i64) -> anyhow::Result<u8> {
    if at < 0 {
        return Err(out_of_range());
    }
    data.get(at as usize).copied().ok_or_else(out_of_range)
}

/// The textures of a BNTX file, and the first of each name (the C# constructor's work, without keeping the bytes).
pub(crate) fn parse(data: &[u8]) -> anyhow::Result<(Vec<BntxTexture>, HashMap<String, usize>)> {
    if data.len() < 0x30 || &data[..4] != b"BNTX" {
        return Err(invalid_data("not a BNTX archive"));
    }
    let len = data.len() as i64;
    let count = u32_at(data, 0x24)?;
    let table = u64_at(data, 0x28)? as i64;
    // ((Triforce, 11-26) the count and the names as the file says them, checked: a few KB that named 131072 textures, each
    // with a 64K-character name, asked for about 17 GB)
    if count > 4096 || table < 0 || table > len || table + 8 * count as i64 > len {
        return Err(invalid_data("BNTX texture table out of the file"));
    }
    let mut list = Vec::with_capacity(count as usize);
    let mut by_name = HashMap::new();
    let mut seen = std::collections::HashSet::new();
    for i in 0..count as i64 {
        let p = u64_at(data, table + 8 * i)? as i64;
        if p < 0 || p.wrapping_add(0x80) > len || !seen.insert(p) {
            return Err(invalid_data(format!("BNTX texture {i} is out of the file, or named twice")));
        }
        if byte_at(data, p)? != b'B' || byte_at(data, p + 1)? != b'R' || byte_at(data, p + 2)? != b'T' || byte_at(data, p + 3)? != b'I' {
            return Err(invalid_data(format!("BNTX texture {i} has no BRTI header")));
        }
        let name_at = u64_at(data, p + 0x60)? as i64;
        if name_at < 0 || name_at.wrapping_add(2) > len {
            return Err(invalid_data(format!("BNTX texture {i}'s name is out of the file")));
        }
        let name_length = u16_at(data, name_at)?;
        if name_length > 1024 || name_at.wrapping_add(2 + name_length as i64) > len {
            return Err(invalid_data(format!("BNTX texture {i}'s name is too long")));
        }
        let name = String::from_utf8_lossy(bytes_at(data, name_at + 2, name_length as usize)?).into_owned();
        let mips = u64_at(data, p + 0x70)? as i64;
        let mip_count = (u16_at(data, p + 0x16)? as i32).clamp(1, 16);
        let mut offs = Vec::with_capacity(mip_count as usize);
        for k in 0..mip_count as i64 {
            let at = mips.wrapping_add(8 * k);
            offs.push(if at.wrapping_add(8) <= len { u64_at(data, at)? as i64 } else { 0 });
        }
        let s = &data[(p + 0x58) as usize..(p + 0x5C) as usize];
        let tex = BntxTexture {
            name: name.clone(),
            width: u32_at(data, p + 0x24)? as i32,
            height: u32_at(data, p + 0x28)? as i32,
            format: u32_at(data, p + 0x1C)?,
            mip_count: u16_at(data, p + 0x16)? as i32,
            tile_mode: u16_at(data, p + 0x12)? as i32,
            block_height_log2: (u32_at(data, p + 0x34)? & 7) as i32,
            data_offset: u64_at(data, mips)? as i64,
            image_size: u32_at(data, p + 0x50)? as i64,
            channel_sources: [s[0], s[1], s[2], s[3]],
            mip_offsets: offs,
        };
        list.push(tex);
        by_name.entry(name).or_insert(list.len() - 1);
    }
    Ok((list, by_name))
}

impl Bntx {
    /// Parses a BNTX archive (InvalidData for a damaged one).
    pub fn new(data: Vec<u8>) -> anyhow::Result<Bntx> {
        let (textures, by_name) = parse(&data)?;
        Ok(Bntx { data, textures, by_name })
    }

    /// The textures, in the file's order.
    pub fn textures(&self) -> &[BntxTexture] {
        &self.textures
    }

    /// The archive's bytes.
    pub fn data(&self) -> &[u8] {
        &self.data
    }

    /// The texture of that name, or None.
    pub fn find(&self, name: &str) -> Option<&BntxTexture> {
        self.by_name.get(name).map(|&i| &self.textures[i])
    }

    /// A texture's first mip decoded to RGBA8 (width * height * 4 bytes). The texels are as stored: an sRGB texture is not
    /// made linear, and a one-channel format (BC4, R8) comes out grey and opaque. With `apply_channel_sources` the texture's
    /// own channel sources are applied as the GPU would (BC4 art in this game is then white, with the channel as alpha).
    pub fn decode_rgba(&self, t: &BntxTexture, apply_channel_sources: bool) -> anyhow::Result<Vec<u8>> {
        decode_rgba(&self.data, t, apply_channel_sources)
    }
}

/// `Bntx.DecodeRgba` on the archive's bytes.
pub(crate) fn decode_rgba(data: &[u8], t: &BntxTexture, apply_channel_sources: bool) -> anyhow::Result<Vec<u8>> {
    let (block_w, block_h, bytes_per_block) = block_info(t.format)?;
    let w_blocks = t.width.wrapping_add(block_w - 1) / block_w;
    let h_blocks = t.height.wrapping_add(block_h - 1) / block_h;
    let start = t.data_offset as i32;
    let length = t.image_size.min(data.len() as i64 - t.data_offset) as i32;
    if start < 0 || length < 0 || start as i64 + length as i64 > data.len() as i64 {
        return Err(out_of_range());
    }
    let source = &data[start as usize..(start + length) as usize];
    let linear = if t.tile_mode == 1 {
        let n = w_blocks.wrapping_mul(h_blocks).wrapping_mul(bytes_per_block);
        if n < 0 || n as usize > source.len() {
            return Err(out_of_range());
        }
        source[..n as usize].to_vec()
    } else {
        block_linear::deswizzle(source, w_blocks, h_blocks, bytes_per_block, t.block_height_log2)?
    };
    let mut rgba = match t.format >> 8 {
        0x2d..=0x3a => astc::decompress(&linear, t.width, t.height, block_w, block_h)?,
        0x1a => block_compression::decode(&linear, t.width, t.height, block_compression::Kind::BC1)?,
        0x1b => block_compression::decode(&linear, t.width, t.height, block_compression::Kind::BC2)?,
        0x1c => block_compression::decode(&linear, t.width, t.height, block_compression::Kind::BC3)?,
        0x1d => block_compression::decode(&linear, t.width, t.height, block_compression::Kind::BC4)?,
        0x1e => block_compression::decode(&linear, t.width, t.height, block_compression::Kind::BC5)?,
        0x20 => bc7::decode(&linear, t.width, t.height)?,
        0x0b => linear,
        0x0c => swap(&linear, 2, 1, 0, 3),
        0x02 => expand(&linear, 1),
        0x09 => expand(&linear, 2),
        _ => return Err(not_supported(format!("{}: texture format {} is not supported", t.name, format_name(t.format)))),
    };
    if apply_channel_sources {
        apply_sources(&mut rgba, &t.channel_sources);
    }
    Ok(rgba)
}

const ASTC_BLOCKS: [(i32, i32); 14] =
    [(4, 4), (5, 4), (5, 5), (6, 5), (6, 6), (8, 5), (8, 6), (8, 8), (10, 5), (10, 6), (10, 8), (10, 10), (12, 10), (12, 12)];

/// The block size and bytes per block of a format (1x1 for an uncompressed one): (w, h, bytes).
pub fn block_info(format: u32) -> anyhow::Result<(i32, i32, i32)> {
    Ok(match format >> 8 {
        0x02 => (1, 1, 1),
        0x09 => (1, 1, 2),
        0x0b | 0x0c => (1, 1, 4),
        0x1a | 0x1d => (4, 4, 8),
        0x1b | 0x1c | 0x1e | 0x20 => (4, 4, 16),
        k @ 0x2d..=0x3a => {
            let (w, h) = ASTC_BLOCKS[(k - 0x2d) as usize];
            (w, h, 16)
        }
        _ => return Err(not_supported(format!("texture format {} is not supported", format_name(format)))),
    })
}

/// A readable format name, e.g. "ASTC_4x4_srgb (0x2d06)".
pub fn format_name(format: u32) -> String {
    let kind = format >> 8;
    let type_ = match format & 0xFF {
        1 => "unorm".to_string(),
        2 => "snorm".to_string(),
        5 => "float".to_string(),
        6 => "srgb".to_string(),
        n => format!("type{n}"),
    };
    let name = match kind {
        0x02 => "R8".to_string(),
        0x09 => "R8G8".to_string(),
        0x0b => "R8G8B8A8".to_string(),
        0x0c => "B8G8R8A8".to_string(),
        0x1a..=0x20 => format!("BC{}", kind - 0x19),
        0x2d..=0x3a => {
            let (w, h) = ASTC_BLOCKS[(kind - 0x2d) as usize];
            format!("ASTC_{w}x{h}")
        }
        _ => format!("0x{kind:02x}"),
    };
    format!("{name}_{type_} (0x{format:04x})")
}

fn swap(p: &[u8], r: usize, g: usize, b: usize, a: usize) -> Vec<u8> {
    let mut o = vec![0u8; p.len()];
    for (o, p) in o.chunks_exact_mut(4).zip(p.chunks_exact(4)) {
        o[0] = p[r];
        o[1] = p[g];
        o[2] = p[b];
        o[3] = p[a];
    }
    o
}

/// R8 to grey (R, R, R, 255); R8G8 to (R, G, 0, 255).
fn expand(p: &[u8], channels: usize) -> Vec<u8> {
    let n = p.len() / channels;
    let mut o = vec![0u8; n * 4];
    for i in 0..n {
        let r = p[i * channels];
        o[4 * i] = r;
        o[4 * i + 1] = if channels == 1 { r } else { p[i * channels + 1] };
        o[4 * i + 2] = if channels == 1 { r } else { 0 };
        o[4 * i + 3] = 255;
    }
    o
}

/// The texture's channel sources applied (0 zero, 1 one, 2-5 red, green, blue, alpha of the decoded texel).
fn apply_sources(rgba: &mut [u8], sources: &[u8; 4]) {
    if *sources == [2, 3, 4, 5] {
        return;
    }
    for px in rgba.chunks_exact_mut(4) {
        let texel = [px[0], px[1], px[2], px[3]];
        // (one-channel formats decode grey here: their "red" is that grey)
        for c in 0..4 {
            px[c] = match sources[c] {
                0 => 0,
                1 => 255,
                s @ 2..=5 => texel[(s - 2) as usize],
                _ => texel[c],
            };
        }
    }
}

/// Ports the C# `BlockCompression` (in Bntx.cs): BC1-BC5 (DXT1, DXT3, DXT5, RGTC1, RGTC2) decoding to RGBA8. BC4 decodes
/// grey and opaque, BC5 to red and green.
pub mod block_compression {
    use crate::error::out_of_range;
    use crate::image_limits;

    /// The block formats decoded.
    #[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
    pub enum Kind {
        /// DXT1.
        BC1,
        /// DXT3.
        BC2,
        /// DXT5.
        BC3,
        /// RGTC1.
        BC4,
        /// RGTC2.
        BC5,
    }

    /// Blocks (rows of 4x4 blocks) decoded to RGBA8, width * height * 4 bytes.
    pub fn decode(blocks: &[u8], width: i32, height: i32, kind: Kind) -> anyhow::Result<Vec<u8>> {
        let bytes_per_block = if matches!(kind, Kind::BC1 | Kind::BC4) { 8 } else { 16 };
        image_limits::check(width, height)?;
        let (w, h) = (width as usize, height as usize);
        let (w_blocks, h_blocks) = (w.div_ceil(4), h.div_ceil(4));
        if blocks.len() < w_blocks * h_blocks * bytes_per_block {
            return Err(out_of_range());
        }
        let mut output = vec![0u8; w * h * 4];
        let mut texels = [0u8; 64];
        let mut channel_values = [0u8; 16];
        for by in 0..h_blocks {
            for bx in 0..w_blocks {
                let at = (by * w_blocks + bx) * bytes_per_block;
                let block = &blocks[at..at + bytes_per_block];
                match kind {
                    Kind::BC1 => color(block, &mut texels, true),
                    Kind::BC2 => {
                        color(&block[8..], &mut texels, false);
                        for i in 0..16 {
                            let nibble = (block[i / 2] >> (4 * (i & 1))) & 15;
                            texels[4 * i + 3] = nibble * 17;
                        }
                    }
                    Kind::BC3 => {
                        color(&block[8..], &mut texels, false);
                        channel(block, &mut channel_values);
                        for i in 0..16 {
                            texels[4 * i + 3] = channel_values[i];
                        }
                    }
                    Kind::BC4 => {
                        channel(block, &mut channel_values);
                        for i in 0..16 {
                            let v = channel_values[i];
                            texels[4 * i..4 * i + 4].copy_from_slice(&[v, v, v, 255]);
                        }
                    }
                    Kind::BC5 => {
                        channel(block, &mut channel_values);
                        for i in 0..16 {
                            texels[4 * i] = channel_values[i];
                        }
                        channel(&block[8..], &mut channel_values);
                        for i in 0..16 {
                            texels[4 * i + 1] = channel_values[i];
                            texels[4 * i + 2] = 0;
                            texels[4 * i + 3] = 255;
                        }
                    }
                }
                let count = (w - bx * 4).min(4);
                for y in 0..4 {
                    if by * 4 + y >= h {
                        break;
                    }
                    let o = ((by * 4 + y) * w + bx * 4) * 4;
                    output[o..o + count * 4].copy_from_slice(&texels[y * 16..y * 16 + count * 4]);
                }
            }
        }
        Ok(output)
    }

    /// A BC1 color block: two RGB565 endpoints and 2-bit indexes. With punch_through (BC1), c0 <= c1 selects the
    /// three-color mode whose fourth color is transparent black.
    fn color(b: &[u8], texels: &mut [u8; 64], punch_through: bool) {
        let c0 = u16::from_le_bytes([b[0], b[1]]);
        let c1 = u16::from_le_bytes([b[2], b[3]]);
        let mut pal = [0i32; 16];
        rgb565(c0, &mut pal[..4]);
        rgb565(c1, &mut pal[4..8]);
        if c0 > c1 || !punch_through {
            for k in 0..3 {
                pal[8 + k] = (2 * pal[k] + pal[4 + k] + 1) / 3;
                pal[12 + k] = (pal[k] + 2 * pal[4 + k] + 1) / 3;
            }
            pal[11] = 255;
            pal[15] = 255;
        } else {
            for k in 0..3 {
                pal[8 + k] = (pal[k] + pal[4 + k] + 1) / 2;
                pal[12 + k] = 0;
            }
            pal[11] = 255;
            pal[15] = 0;
        }
        let bits = u32::from_le_bytes([b[4], b[5], b[6], b[7]]);
        for i in 0..16 {
            let idx = ((bits >> (2 * i)) & 3) as usize;
            for k in 0..4 {
                texels[4 * i + k] = pal[4 * idx + k] as u8;
            }
        }
    }

    fn rgb565(c: u16, into: &mut [i32]) {
        let (r, g, b) = (((c >> 11) & 31) as i32, ((c >> 5) & 63) as i32, (c & 31) as i32);
        into[0] = (r << 3) | (r >> 2);
        into[1] = (g << 2) | (g >> 4);
        into[2] = (b << 3) | (b >> 2);
        into[3] = 255;
    }

    /// A BC4/BC3-alpha block: two 8-bit endpoints and 3-bit indexes over 6 or 4 interpolated values, rounded to nearest
    /// (as the reference decoder the launcher's art was approved with).
    fn channel(b: &[u8], values: &mut [u8; 16]) {
        let (a0, a1) = (b[0] as i32, b[1] as i32);
        let mut pal = [0i32; 8];
        pal[0] = a0;
        pal[1] = a1;
        if a0 > a1 {
            for k in 1..=6 {
                pal[k as usize + 1] = ((7 - k) * a0 + k * a1 + 3) / 7;
            }
        } else {
            for k in 1..=4 {
                pal[k as usize + 1] = ((5 - k) * a0 + k * a1 + 2) / 5;
            }
            pal[6] = 0;
            pal[7] = 255;
        }
        let mut bits = 0u64;
        for k in 0..6 {
            bits |= (b[2 + k] as u64) << (8 * k);
        }
        for (i, v) in values.iter_mut().enumerate() {
            *v = pal[((bits >> (3 * i)) & 7) as usize] as u8;
        }
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use crate::error::{is, ErrorKind};

    fn put(b: &mut [u8], at: usize, v: &[u8]) {
        b[at..at + v.len()].copy_from_slice(v);
    }

    /// A BNTX file with one linear (tile mode 1) or block-linear texture of that format and data.
    pub(crate) fn make_bntx(name: &str, format: u32, width: i32, height: i32, tile_mode: u16, bhl: u32, mips: &[Vec<u8>]) -> Vec<u8> {
        let name_at = 0x100usize;
        let mip_table = 0x180usize;
        let mut data_at = 0x200usize;
        let mut b = vec![0u8; data_at];
        put(&mut b, 0, b"BNTX");
        put(&mut b, 0x24, &1u32.to_le_bytes());
        put(&mut b, 0x28, &0x30u64.to_le_bytes());
        put(&mut b, 0x30, &0x40u64.to_le_bytes());
        put(&mut b, 0x40, b"BRTI");
        put(&mut b, 0x40 + 0x12, &tile_mode.to_le_bytes());
        put(&mut b, 0x40 + 0x16, &(mips.len() as u16).to_le_bytes());
        put(&mut b, 0x40 + 0x1C, &format.to_le_bytes());
        put(&mut b, 0x40 + 0x24, &(width as u32).to_le_bytes());
        put(&mut b, 0x40 + 0x28, &(height as u32).to_le_bytes());
        put(&mut b, 0x40 + 0x34, &bhl.to_le_bytes());
        put(&mut b, 0x40 + 0x50, &(mips[0].len() as u32).to_le_bytes());
        put(&mut b, 0x40 + 0x58, &[2, 3, 4, 5]);
        put(&mut b, 0x40 + 0x60, &(name_at as u64).to_le_bytes());
        put(&mut b, 0x40 + 0x70, &(mip_table as u64).to_le_bytes());
        put(&mut b, name_at, &(name.len() as u16).to_le_bytes());
        put(&mut b, name_at + 2, name.as_bytes());
        for (k, m) in mips.iter().enumerate() {
            put(&mut b, mip_table + 8 * k, &(data_at as u64).to_le_bytes());
            b.extend_from_slice(m);
            while b.len() % 0x200 != 0 {
                b.push(0);
            }
            data_at = b.len();
        }
        b
    }

    #[test]
    fn reads_and_decodes_rgba8_and_formats() {
        let px: Vec<u8> = (0..4 * 3 * 4).map(|i| i as u8).collect();
        let file = make_bntx("tex", 0x0b01, 4, 3, 1, 0, std::slice::from_ref(&px));
        let b = Bntx::new(file).unwrap();
        let t = b.find("tex").unwrap();
        assert_eq!((t.width, t.height, t.kind(), t.mip_count), (4, 3, 0x0b, 1));
        assert_eq!(t.format_name(), "R8G8B8A8_unorm (0x0b01)");
        assert_eq!(b.decode_rgba(t, false).unwrap(), px);
        assert_eq!(format_name(0x2d06), "ASTC_4x4_srgb (0x2d06)");
        assert_eq!(format_name(0x1a01), "BC1_unorm (0x1a01)");
        assert_eq!(format_name(0x4203), "0x42_type3 (0x4203)");
        assert!(is(&block_info(0x4203).unwrap_err(), ErrorKind::NotSupported));
        assert_eq!(block_info(0x3a01).unwrap(), (12, 12, 16));
        // (block-linear B8G8R8A8: swizzled in, read back swapped)
        let mut tiled = vec![0u8; block_linear::size(4, 3, 4, 0) as usize];
        block_linear::swizzle(&px, &mut tiled, 4, 3, 4, 0).unwrap();
        let b = Bntx::new(make_bntx("bgr", 0x0c01, 4, 3, 0, 0, &[tiled])).unwrap();
        let out = b.decode_rgba(&b.textures()[0], false).unwrap();
        assert_eq!(&out[..4], &[2, 1, 0, 3]);
        // (R8: grey; a source table of (one, one, one, red): white with the grey as alpha)
        let mut file = make_bntx("r8", 0x0201, 2, 1, 1, 0, &[vec![10, 20]]);
        put(&mut file, 0x40 + 0x58, &[1, 1, 1, 2]);
        let b = Bntx::new(file).unwrap();
        assert_eq!(b.decode_rgba(&b.textures()[0], false).unwrap(), vec![10, 10, 10, 255, 20, 20, 20, 255]);
        assert_eq!(b.decode_rgba(&b.textures()[0], true).unwrap(), vec![255, 255, 255, 10, 255, 255, 255, 20]);
    }

    #[test]
    fn hardening_parsers() {
        // (Tests.Hardening HardeningParsers: a BNTX header that names 131072 textures)
        let mut big = vec![0u8; 0x100];
        put(&mut big, 0, b"BNTX");
        put(&mut big, 0x24, &131072u32.to_le_bytes());
        put(&mut big, 0x28, &0x30u64.to_le_bytes());
        let started = std::time::Instant::now();
        assert!(is(&Bntx::new(big).err().unwrap(), ErrorKind::InvalidData));
        // (two table entries pointing at one BRTI)
        let mut twice = vec![0u8; 0x200];
        put(&mut twice, 0, b"BNTX");
        put(&mut twice, 0x24, &2u32.to_le_bytes());
        put(&mut twice, 0x28, &0x30u64.to_le_bytes());
        put(&mut twice, 0x30, &0x80u64.to_le_bytes());
        put(&mut twice, 0x38, &0x80u64.to_le_bytes());
        put(&mut twice, 0x80, b"BRTI");
        put(&mut twice, 0x80 + 0x60, &0x180u64.to_le_bytes());
        assert!(is(&Bntx::new(twice.clone()).err().unwrap(), ErrorKind::InvalidData));
        // (one texture whose name says 65535 characters)
        put(&mut twice, 0x24, &1u32.to_le_bytes());
        put(&mut twice, 0x180, &0xFFFFu16.to_le_bytes());
        let e = Bntx::new(twice).err().unwrap();
        assert!(is(&e, ErrorKind::InvalidData) && e.to_string() == "BNTX texture 0's name is too long", "{e}");
        assert!(started.elapsed().as_secs_f64() < 2.0);
        // (the sizes refused before anything is allocated)
        assert!(is(&crate::image_limits::check(0, 16).unwrap_err(), ErrorKind::InvalidData));
        assert!(is(&crate::image_limits::check(70000, 16).unwrap_err(), ErrorKind::InvalidData));
        assert!(is(&block_compression::decode(&[0u8; 64], 40000, 40000, block_compression::Kind::BC1).unwrap_err(), ErrorKind::InvalidData));
        assert!(is(&Bntx::new(b"BNTY".repeat(16)).err().unwrap(), ErrorKind::InvalidData));
    }

    #[test]
    fn bc_blocks() {
        // (BC1: red and blue endpoints, c0 > c1, indexes 0, 1, 2, 3 across each row)
        let red = 0xF800u16;
        let blue = 0x001Fu16;
        let mut block = Vec::new();
        block.extend_from_slice(&red.to_le_bytes());
        block.extend_from_slice(&blue.to_le_bytes());
        block.extend_from_slice(&0xE4E4E4E4u32.to_le_bytes());
        let out = block_compression::decode(&block, 4, 4, block_compression::Kind::BC1).unwrap();
        assert_eq!(&out[..16], &[255, 0, 0, 255, 0, 0, 255, 255, 170, 0, 85, 255, 85, 0, 170, 255]);
        // (the same with c0 < c1: three colours and transparent black)
        let mut punch = Vec::new();
        punch.extend_from_slice(&blue.to_le_bytes());
        punch.extend_from_slice(&red.to_le_bytes());
        punch.extend_from_slice(&0xE4E4E4E4u32.to_le_bytes());
        let out = block_compression::decode(&punch, 3, 2, block_compression::Kind::BC1).unwrap();
        assert_eq!(out.len(), 3 * 2 * 4);
        assert_eq!(&out[8..12], &[128, 0, 128, 255]);
        // (BC4: 6 interpolated values, rounded)
        let bc4 = [200u8, 10, 0b1100_0001, 0, 0, 0, 0, 0];
        let out = block_compression::decode(&bc4, 4, 4, block_compression::Kind::BC4).unwrap();
        assert_eq!(&out[..8], &[10, 10, 10, 255, 200, 200, 200, 255]);
        // (texel 2: index 3 = (5 * 200 + 2 * 10 + 3) / 7)
        assert_eq!(out[8], ((5 * 200 + 2 * 10 + 3) / 7) as u8);
        assert!(is(&block_compression::decode(&bc4, 8, 4, block_compression::Kind::BC4).unwrap_err(), ErrorKind::OutOfRange));
    }
}
