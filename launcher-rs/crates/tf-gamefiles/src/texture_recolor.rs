//! Port of launcher/Core/GameFiles/TextureRecolor.cs.
//!
//! (Triforce, 11-29) Recolouring a texture of a BNTX file in place, for the Character page's Linkle: her outfit textures
//! are ones the randomizer's colour tool cannot read (uncompressed, or BC1 / BC3 it does not edit), so the launcher dyes
//! them itself, the way that tool does: the texels of a part are found by their colour band (a hue range, enough
//! saturation), keep their shading (luminance relative to the band's median, brightness compressed toward the new colour
//! as the tool's dye comes out), and take the new colour. Every mip level is dyed from its own texels with the same rule; a
//! block none of whose texels changed keeps its bytes; the others are encoded again in the texture's own format (RGBA8,
//! BC1, BC3's colour half, ASTC), so the file keeps its size and layout and only its pixels change. ((Triforce, 12-05) BC7
//! too, in its mode 6 (bc7_encode): Linkle's adult iris is BC7; before, BC7 was refused and the caller left such a texture
//! as it was.) A texture may also be given a new name of the same length (a copy only one model points at).
//!
//! The C# static `Astc` (the ASTC block encoder the caller sets) is [`set_astc`] / [`astc`]. `MathF.Pow` is the platform's
//! `powf` here as there; a last-bit difference between runtimes' `powf` could move a dyed byte by one.

use std::sync::{Arc, LazyLock, RwLock};

use anyhow::Result;

use crate::bntx::{block_compression, block_info, format_name, parse, BntxTexture};
use crate::dotnet_math::clamp01;
use crate::error::{argument, err, invalid_data, not_supported, out_of_range, ErrorKind};
use crate::{astc, bc7, bc7_encode, block_linear, parallel};

/// A part's colour band: hues from `hue_lo` to `hue_hi` degrees (wrapping past 360 when `hue_lo` > `hue_hi`), saturation
/// from `min_sat` and value from `min_val` to `max_val` (all 0-1), feathered at the edges so the dye has no hard border.
#[derive(Clone, Debug, PartialEq)]
pub struct ColorBand {
    /// The lowest hue, degrees.
    pub hue_lo: f32,
    /// The highest hue, degrees.
    pub hue_hi: f32,
    /// The least saturation (C# default 0.12).
    pub min_sat: f32,
    /// The least value (C# default 0.04).
    pub min_val: f32,
    /// The most value (C# default 1.01).
    pub max_val: f32,
    /// Where on the texture the part lies (rectangles in 0-1 texture space: x0, y0, x1, y1), when the texture is a sheet of
    /// several things that share colours (a face and a red tunic): None is anywhere.
    pub rects: Option<Vec<[f32; 4]>>,
}

impl ColorBand {
    /// Any colour at all (a texture that is all one part).
    pub const ALL: ColorBand = ColorBand { hue_lo: 0.0, hue_hi: 360.0, min_sat: 0.0, min_val: 0.0, max_val: 1.01, rects: None };

    /// A band of these hues with the C# defaults (saturation from 0.12, value 0.04 to 1.01, anywhere).
    pub const fn new(hue_lo: f32, hue_hi: f32) -> ColorBand {
        ColorBand { hue_lo, hue_hi, min_sat: 0.12, min_val: 0.04, max_val: 1.01, rects: None }
    }

    /// A band with every limit given (anywhere on the texture).
    pub const fn with_limits(hue_lo: f32, hue_hi: f32, min_sat: f32, min_val: f32, max_val: f32) -> ColorBand {
        ColorBand { hue_lo, hue_hi, min_sat, min_val, max_val, rects: None }
    }

    /// The band limited to these rectangles of the texture (C# `with { Rects = ... }`).
    pub fn with_rects(mut self, rects: Vec<[f32; 4]>) -> ColorBand {
        self.rects = Some(rects);
        self
    }
}

/// Encodes one ASTC block (texels RGBA8, block width, height) to 16 bytes: `astc_encode::encode_block`, set by the caller.
pub type BlockEncoder = Arc<dyn Fn(&[u8], i32, i32) -> Result<[u8; 16]> + Send + Sync>;

static ASTC: RwLock<Option<BlockEncoder>> = RwLock::new(None);

/// Sets (or with None clears) the ASTC block encoder. Without one an ASTC texture is refused.
pub fn set_astc(encoder: Option<BlockEncoder>) {
    *ASTC.write().unwrap_or_else(|p| p.into_inner()) = encoder;
}

/// The ASTC block encoder set, if any.
pub fn astc() -> Option<BlockEncoder> {
    ASTC.read().unwrap_or_else(|p| p.into_inner()).clone()
}

/// An image: (width, height, RGBA8 texels).
pub type Image = (i32, i32, Vec<u8>);

/// What [`recolor`] gives: the new BNTX bytes, the recoloured level 0 as (width, height, RGBA8) for a preview, and how many
/// level-0 texels changed.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Recolored {
    /// The whole BNTX file, recoloured.
    pub bntx: Vec<u8>,
    /// Level 0 recoloured: (width, height, RGBA8).
    pub preview: Image,
    /// How many level-0 texels changed.
    pub changed: i32,
}

/// The texture recoloured. `parts`: each band and its colour (#rrggbb); a texel in two bands takes the first. `new_name`: a
/// name of the same length for a copy (None keeps the name). NotSupported for a linear texture or a format not dyed here
/// (ASTC without [`set_astc`]); FormatException-kind for a colour that is not hex.
pub fn recolor<S: AsRef<str>>(bntx: &[u8], tex_name: &str, parts: &[(ColorBand, S)], new_name: Option<&str>) -> Result<Recolored> {
    let (textures, by_name) = parse(bntx)?;
    let t = match by_name.get(tex_name) {
        Some(&i) => &textures[i],
        None => textures.first().ok_or_else(out_of_range)?,
    };
    if t.tile_mode != 0 {
        return Err(not_supported(format!("{tex_name}: a linear texture")));
    }
    let kind = t.format >> 8;
    let encoder = astc();
    if !(matches!(kind, 0x0b | 0x1a | 0x1c | 0x20) || ((0x2d..=0x3a).contains(&kind) && encoder.is_some())) {
        return Err(not_supported(format!("{tex_name}: {} cannot be dyed here", format_name(t.format))));
    }
    let (bw, bh, bpb) = block_info(t.format)?;
    let mut output = bntx.to_vec();

    // the band's reference brightness, from level 0
    let level0 = decode(bntx, t, 0)?;
    let targets: Vec<(&ColorBand, [f32; 3])> = parts.iter().map(|(band, hex)| Ok((band, lin3(hex.as_ref())?))).collect::<Result<_>>()?;
    let mut ym = vec![0f32; targets.len()];
    for (k, (band, _)) in targets.iter().enumerate() {
        let mut ys: Vec<f32> = Vec::new();
        for i in (0..level0.2.len()).step_by(4) {
            if weight(band, &level0.2, i, level0.0, level0.1) > 0.5 {
                ys.push(y_of(&level0.2, i));
            }
        }
        ys.sort_unstable_by(f32::total_cmp);
        ym[k] = if ys.is_empty() { 0.1 } else { ys[ys.len() / 2].max(1e-4) };
    }

    let mut preview = (0, 0, Vec::new());
    let mut changed_texels = 0;
    for level in 0..t.mip_offsets.len() as i32 {
        let w = 1.max(t.width >> level);
        let h = 1.max(t.height >> level);
        let orig = if level == 0 { level0.2.clone() } else { decode(bntx, t, level)?.2 };
        let (wu, hu) = (w as usize, h as usize);
        if orig.len() < wu * hu * 4 {
            return Err(out_of_range());
        }
        // (each texel dyed by the first band it is in; a texel whose colour comes out the same is not changed)
        let mut dyed = orig.clone();
        parallel::for_each_chunk(&mut dyed, wu * 4, || (), |_, row, out| {
            for x in 0..out.len() / 4 {
                let i = (row * wu + x) * 4;
                for ((band, target), &ym) in targets.iter().zip(&ym) {
                    let wt = weight(band, &orig, i, w, h);
                    if wt <= 0.0 {
                        continue;
                    }
                    dye(&orig, &mut out[x * 4..x * 4 + 3], i, target, ym, wt);
                    break;
                }
            }
            Ok(())
        })?;
        let changed: Vec<bool> = (0..wu * hu).map(|p| dyed[p * 4..p * 4 + 3] != orig[p * 4..p * 4 + 3]).collect();
        let count = changed.iter().filter(|&&c| c).count() as i32;
        if level == 0 {
            preview = (w, h, dyed.clone());
            changed_texels = count;
        }
        if count == 0 {
            continue;
        }

        // encode the changed blocks, keep the others' bytes
        let w_b = (w + bw - 1) / bw;
        let h_b = (h + bh - 1) / bh;
        let bhl = block_linear::mip_block_height(h_b, t.block_height_log2);
        let at = t.mip_offsets[level as usize] as i32;
        let size = block_linear::size(w_b, h_b, bpb, bhl) as i32;
        if at <= 0 || at.wrapping_add(size) > output.len() as i32 {
            return Err(invalid_data(format!("{tex_name}: mip {level} lies outside the file")));
        }
        let range = span(at, size, output.len())?;
        let mut linear = block_linear::deswizzle(&output[range.clone()], w_b, h_b, bpb, bhl)?;
        let (bwu, bhu, bpbu, w_bu) = (bw as usize, bh as usize, bpb as usize, w_b as usize);
        parallel::for_each_chunk(&mut linear, w_bu * bpbu, || [0u8; 12 * 12 * 4], |block, by, row| {
            for bx in 0..w_bu {
                let texel = |x: usize, y: usize| (by * bhu + y).min(hu - 1) * wu + (bx * bwu + x).min(wu - 1);
                if !(0..bhu).any(|y| (0..bwu).any(|x| changed[texel(x, y)])) {
                    continue;
                }
                for y in 0..bhu {
                    for x in 0..bwu {
                        let p = texel(x, y);
                        block[(y * bwu + x) * 4..(y * bwu + x) * 4 + 4].copy_from_slice(&dyed[p * 4..p * 4 + 4]);
                    }
                }
                let dst = row.get_mut(bx * bpbu..bx * bpbu + bpbu).ok_or_else(out_of_range)?;
                let px16 = &block[..bwu * bhu * 4];
                match kind {
                    0x0b => dst.copy_from_slice(&px16[..4]),
                    0x1a => bc1(px16, dst, true),
                    0x1c => bc1(px16, &mut dst[8..], false), // (BC3: the alpha half stays: the dye leaves alpha alone)
                    0x20 => dst.copy_from_slice(&bc7_encode::encode_block(px16)?),
                    _ => {
                        let encode = encoder.as_ref().ok_or_else(out_of_range)?;
                        dst.copy_from_slice(&encode(px16, bw, bh)?);
                    }
                }
            }
            Ok(())
        })?;
        block_linear::swizzle(&linear, &mut output[range], w_b, h_b, bpb, bhl)?;
    }

    if let Some(new_name) = new_name {
        if new_name != t.name {
            if new_name.encode_utf16().count() != t.name.encode_utf16().count() {
                return Err(argument("a new name must keep the length"));
            }
            replace_all(&mut output, &t.name, new_name)?;
        }
    }
    Ok(Recolored { bntx: output, preview, changed: changed_texels })
}

/// `AsSpan(at, size)`: the range, or OutOfRange when it is not inside the data.
fn span(at: i32, size: i32, len: usize) -> Result<std::ops::Range<usize>> {
    let (a, n) = (usize::try_from(at).map_err(|_| out_of_range())?, usize::try_from(size).map_err(|_| out_of_range())?);
    if a.checked_add(n).is_none_or(|end| end > len) {
        return Err(out_of_range());
    }
    Ok(a..a + n)
}

/// `Encoding.ASCII.GetBytes`: a character past ASCII is '?'.
fn ascii(s: &str) -> Vec<u8> {
    s.chars().map(|c| if c.is_ascii() { c as u8 } else { b'?' }).collect()
}

/// Every place a name is written, changed to another of the same length (names as ASCII). The number of places. An empty
/// `from` changes nothing (C# would loop for ever on it); a `to` that runs past the data's end is an ArgumentException.
pub fn replace_all(data: &mut [u8], from: &str, to: &str) -> Result<i32> {
    let (f, n) = (ascii(from), ascii(to));
    if f.is_empty() {
        return Ok(0);
    }
    let find = |data: &[u8], start: usize| data.get(start..).and_then(|d| d.windows(f.len()).position(|w| w == f.as_slice())).map(|p| p + start);
    let mut count = 0;
    let mut at = find(data, 0);
    while let Some(i) = at {
        let dst = data
            .get_mut(i..i + n.len())
            .ok_or_else(|| argument("Destination array was not long enough. Check the destination index, length, and the array's lower bounds. (Parameter 'destinationArray')"))?;
        dst.copy_from_slice(&n);
        count += 1;
        at = find(data, i + f.len());
    }
    Ok(count)
}

/// One mip level decoded to RGBA8 (as stored: no channel sources applied): ((width, height, RGBA8), the level's blocks
/// in linear order).
pub fn decode_level(bntx: &[u8], t: &BntxTexture, level: i32) -> Result<(Image, Vec<u8>)> {
    let (image, linear) = decode_with_blocks(bntx, t, level)?;
    let linear = linear.unwrap_or_else(|| image.2.clone());
    Ok((image, linear))
}

fn decode(bntx: &[u8], t: &BntxTexture, level: i32) -> Result<Image> {
    Ok(decode_with_blocks(bntx, t, level)?.0)
}

/// The level decoded, and its linear blocks when they are not the RGBA8 itself (RGBA8 textures).
fn decode_with_blocks(bntx: &[u8], t: &BntxTexture, level: i32) -> Result<(Image, Option<Vec<u8>>)> {
    let (bw, bh, bpb) = block_info(t.format)?;
    let w = 1.max(t.width >> level);
    let h = 1.max(t.height >> level);
    let w_b = (w + bw - 1) / bw;
    let h_b = (h + bh - 1) / bh;
    let bhl = block_linear::mip_block_height(h_b, t.block_height_log2);
    let at = *usize::try_from(level).ok().and_then(|l| t.mip_offsets.get(l)).ok_or_else(out_of_range)? as i32;
    let size = block_linear::size(w_b, h_b, bpb, bhl) as i32;
    if at <= 0 || at.wrapping_add(size) > bntx.len() as i32 {
        return Err(invalid_data(format!("{}: mip {level} lies outside the file", t.name)));
    }
    let linear = block_linear::deswizzle(&bntx[span(at, size, bntx.len())?], w_b, h_b, bpb, bhl)?;
    let (rgba, blocks) = match t.format >> 8 {
        0x2d..=0x3a => (astc::decompress(&linear, w, h, bw, bh)?, Some(linear)),
        0x1a => (block_compression::decode(&linear, w, h, block_compression::Kind::BC1)?, Some(linear)),
        0x1c => (block_compression::decode(&linear, w, h, block_compression::Kind::BC3)?, Some(linear)),
        0x20 => (bc7::decode(&linear, w, h)?, Some(linear)),
        0x0b => (linear, None),
        _ => return Err(not_supported(format!("{}: {}", t.name, format_name(t.format)))),
    };
    Ok(((w, h, rgba), blocks))
}

// ---------------- the dye ----------------

static TO_LIN: LazyLock<[f32; 256]> = LazyLock::new(|| {
    let mut t = [0f32; 256];
    for (i, v) in t.iter_mut().enumerate() {
        let x = i as f32 / 255.0;
        *v = if x <= 0.04045 { x / 12.92 } else { ((x + 0.055) / 1.055).powf(2.4) };
    }
    t
});

fn to_srgb(x: f32) -> u8 {
    let x = clamp01(x, 0.0, 1.0);
    let s = if x <= 0.0031308 { x * 12.92 } else { 1.055 * x.powf(1.0 / 2.4) - 0.055 };
    ((s * 255.0 + 0.5) as i32).clamp(0, 255) as u8
}

fn y_of(p: &[u8], i: usize) -> f32 {
    let lin = &*TO_LIN;
    0.2126 * lin[p[i] as usize] + 0.7152 * lin[p[i + 1] as usize] + 0.0722 * lin[p[i + 2] as usize]
}

/// A "#rrggbb" colour made linear (`Convert.FromHexString` after the leading '#'s: its messages; fewer than 3 bytes is an
/// index outside the array; bytes past 3 are ignored).
fn lin3(hex: &str) -> Result<[f32; 3]> {
    let s = hex.trim_start_matches('#');
    if s.encode_utf16().count() % 2 != 0 {
        return Err(err(ErrorKind::Format, "The input is not a valid hex string as its length is not a multiple of 2."));
    }
    let digits: Option<Vec<u8>> = s.chars().map(|c| c.to_digit(16).filter(|_| c.is_ascii()).map(|d| d as u8)).collect();
    let digits = digits.ok_or_else(|| err(ErrorKind::Format, "The input is not a valid hex string as it contains a non hex character."))?;
    let bytes: Vec<u8> = digits.chunks_exact(2).map(|p| p[0] << 4 | p[1]).collect();
    if bytes.len() < 3 {
        return Err(out_of_range());
    }
    let lin = &*TO_LIN;
    Ok([lin[bytes[0] as usize], lin[bytes[1] as usize], lin[bytes[2] as usize]])
}

/// How much a texel belongs to a band (0-1).
fn weight(band: &ColorBand, p: &[u8], i: usize, tex_w: i32, tex_h: i32) -> f32 {
    if let Some(rects) = &band.rects {
        let px = (i / 4) as i32;
        let u = ((px % tex_w) as f32 + 0.5) / tex_w as f32;
        let v = ((px / tex_w) as f32 + 0.5) / tex_h as f32;
        if !rects.iter().any(|r| u >= r[0] && u < r[2] && v >= r[1] && v < r[3]) {
            return 0.0;
        }
    }
    if band.hue_lo == 0.0 && band.hue_hi >= 360.0 && band.min_sat <= 0.0 && band.min_val <= 0.0 {
        return 1.0;
    }
    let (r, g, bl) = (p[i] as f32 / 255.0, p[i + 1] as f32 / 255.0, p[i + 2] as f32 / 255.0);
    let mx = r.max(g.max(bl));
    let mn = r.min(g.min(bl));
    let d = mx - mn;
    if mx <= 0.0 {
        return 0.0;
    }
    let s = d / mx;
    let h = if d <= 0.0 {
        0.0
    } else if mx == r {
        60.0 * (((g - bl) / d + 6.0) % 6.0)
    } else if mx == g {
        60.0 * ((bl - r) / d + 2.0)
    } else {
        60.0 * ((r - g) / d + 4.0)
    };
    // hue inside the range, feathered 10 degrees outside it
    let (lo, hi) = (band.hue_lo, band.hue_hi);
    let inside = if hi - lo >= 360.0 {
        1.0
    } else {
        let span = (hi - lo + 360.0) % 360.0;
        let off = (h - lo + 360.0) % 360.0;
        let dist = if off <= span { 0.0 } else { (off - span).min(360.0 - off) };
        clamp01(1.0 - dist / 10.0, 0.0, 1.0)
    };
    // (no saturation floor: whites too)
    let sat = if band.min_sat <= 0.0 { 1.0 } else { clamp01((s - band.min_sat) / 0.06 + 0.5, 0.0, 1.0) };
    let val = clamp01((mx - band.min_val) / 0.04 + 0.5, 0.0, 1.0) * clamp01((band.max_val - mx) / 0.04 + 0.5, 0.0, 1.0);
    inside * sat * val
}

/// A texel dyed into `dst` (its R, G, B): its luminance relative to the band's median (the shading) carried onto the
/// colour, whose median brightness lands between the band's and the colour's (Ym^0.38 * Ty^0.62, as the colour tool's dye
/// comes out).
fn dye(src: &[u8], dst: &mut [u8], i: usize, target: &[f32; 3], ym: f32, wt: f32) {
    let lin = &*TO_LIN;
    let ty = (0.2126 * target[0] + 0.7152 * target[1] + 0.0722 * target[2]).max(1e-4);
    let y = y_of(src, i);
    let q = ym * (ty / ym).powf(0.62);
    let k = q / ty * (y / ym);
    for c in 0..3 {
        let o = lin[src[i + c] as usize];
        dst[c] = to_srgb(o + (target[c] * k - o) * wt);
    }
}

// ---------------- BC1 ----------------

/// A BC1 colour block for 16 texels (RGBA8) into `dst` (8 bytes): endpoints along the colours' principal axis, refined once
/// by least squares. `punch_through`: texels with alpha under 128 take the transparent index (BC1's three-colour mode).
fn bc1(px: &[u8], dst: &mut [u8], punch_through: bool) {
    let mut c = [0f32; 48];
    let mut clear = [false; 16];
    let mut any_clear = false;
    let mut n = 0;
    let mut mean = [0f32; 3];
    for i in 0..16 {
        clear[i] = punch_through && px[i * 4 + 3] < 128;
        any_clear |= clear[i];
        for k in 0..3 {
            c[i * 3 + k] = px[i * 4 + k] as f32;
        }
        if clear[i] {
            continue;
        }
        for k in 0..3 {
            mean[k] += c[i * 3 + k];
        }
        n += 1;
    }
    if n == 0 {
        dst[..8].fill(0);
        dst[4..8].copy_from_slice(&0xFFFF_FFFFu32.to_le_bytes());
        return;
    }
    for m in mean.iter_mut() {
        *m /= n as f32;
    }
    // principal axis (power iteration on the covariance)
    let (mut cxx, mut cxy, mut cxz, mut cyy, mut cyz, mut czz) = (0f32, 0f32, 0f32, 0f32, 0f32, 0f32);
    for i in 0..16 {
        if clear[i] {
            continue;
        }
        let (x, y, z) = (c[i * 3] - mean[0], c[i * 3 + 1] - mean[1], c[i * 3 + 2] - mean[2]);
        cxx += x * x;
        cxy += x * y;
        cxz += x * z;
        cyy += y * y;
        cyz += y * z;
        czz += z * z;
    }
    let (mut ax, mut ay, mut az) = (1f32, 1f32, 1f32);
    for _ in 0..8 {
        let nx = cxx * ax + cxy * ay + cxz * az;
        let ny = cxy * ax + cyy * ay + cyz * az;
        let nz = cxz * ax + cyz * ay + czz * az;
        let len = (nx * nx + ny * ny + nz * nz).sqrt();
        if len < 1e-6 {
            (ax, ay, az) = (0.577, 0.577, 0.577);
            break;
        }
        (ax, ay, az) = (nx / len, ny / len, nz / len);
    }
    let (mut lo, mut hi) = (f32::MAX, f32::MIN);
    for i in 0..16 {
        if clear[i] {
            continue;
        }
        let d = (c[i * 3] - mean[0]) * ax + (c[i * 3 + 1] - mean[1]) * ay + (c[i * 3 + 2] - mean[2]) * az;
        lo = lo.min(d);
        hi = hi.max(d);
    }
    let axis = [ax, ay, az];
    let mut e0 = [0f32; 3];
    let mut e1 = [0f32; 3];
    for k in 0..3 {
        e0[k] = mean[k] + axis[k] * hi;
        e1[k] = mean[k] + axis[k] * lo;
    }
    let three = any_clear;
    let mut idx = [0i32; 16];
    for pass in 0..2 {
        // (keep e0 the one that quantises larger, so the indices below refer to e0 / e1 as Encode orders them)
        if !three && to565(&e0) < to565(&e1) {
            std::mem::swap(&mut e0, &mut e1);
        }
        let (q0, q1) = encode(&e0, &e1, three, &c, &clear, &mut idx);
        if pass == 1 || three {
            write(dst, q0, q1, &idx);
            return;
        }
        // least squares refit of the endpoints for these indices (four-colour mode: weights 0, 1/3, 2/3, 1)
        let (mut aa, mut ab, mut bb) = (0f32, 0f32, 0f32);
        let mut ax2 = [0f32; 3];
        let mut bx2 = [0f32; 3];
        for i in 0..16 {
            // (index 1 = e1, 2 = 2/3 e0 + 1/3 e1, 3 = 1/3 e0 + 2/3 e1)
            let wgt: f32 = match idx[i] {
                0 => 0.0,
                1 => 1.0,
                2 => 1.0 / 3.0,
                _ => 2.0 / 3.0,
            };
            let (a, bq) = (1.0 - wgt, wgt);
            aa += a * a;
            ab += a * bq;
            bb += bq * bq;
            for k in 0..3 {
                ax2[k] += a * c[i * 3 + k];
                bx2[k] += bq * c[i * 3 + k];
            }
        }
        let det = aa * bb - ab * ab;
        if det.abs() < 1e-6 {
            write(dst, q0, q1, &idx);
            return;
        }
        for k in 0..3 {
            e0[k] = clamp01((bb * ax2[k] - ab * bx2[k]) / det, 0.0, 255.0);
            e1[k] = clamp01((aa * bx2[k] - ab * ax2[k]) / det, 0.0, 255.0);
        }
    }
}

fn to565(c: &[f32; 3]) -> u16 {
    let q = |v: f32, m: f32, top: i32| ((v * m / 255.0 + 0.5) as i32).clamp(0, top);
    ((q(c[0], 31.0, 31) << 11) | (q(c[1], 63.0, 63) << 5) | q(c[2], 31.0, 31)) as u16
}

fn from565(v: u16) -> [i32; 3] {
    let (r, g, b) = (((v >> 11) & 31) as i32, ((v >> 5) & 63) as i32, (v & 31) as i32);
    [(r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)]
}

/// Endpoints quantised and ordered for the mode (four colours: c0 > c1; three plus transparent: c0 <= c1), and each
/// texel's nearest palette entry.
fn encode(e0: &[f32; 3], e1: &[f32; 3], three: bool, c: &[f32; 48], clear: &[bool; 16], idx: &mut [i32; 16]) -> (u16, u16) {
    let (mut q0, mut q1) = (to565(e0), to565(e1));
    if !three && q0 < q1 {
        (q0, q1) = (q1, q0);
    }
    if three && q0 > q1 {
        (q0, q1) = (q1, q0);
    }
    if !three && q0 == q1 {
        // (one colour: four-colour mode needs c0 > c1)
        if q0 > 0 {
            q1 = q0 - 1;
        } else {
            q0 = 1;
        }
    }
    let (a, b) = (from565(q0), from565(q1));
    let mut pal = [0i32; 12];
    for k in 0..3 {
        pal[k] = a[k];
        pal[3 + k] = b[k];
        if three {
            pal[6 + k] = (a[k] + b[k] + 1) / 2;
            pal[9 + k] = 0;
        } else {
            pal[6 + k] = (2 * a[k] + b[k] + 1) / 3;
            pal[9 + k] = (a[k] + 2 * b[k] + 1) / 3;
        }
    }
    let count = if three { 3 } else { 4 };
    for i in 0..16 {
        if clear[i] {
            idx[i] = 3;
            continue;
        }
        let (mut best, mut bd) = (0, i32::MAX);
        for j in 0..count {
            let dr = pal[j * 3] - c[i * 3] as i32;
            let dg = pal[j * 3 + 1] - c[i * 3 + 1] as i32;
            let db = pal[j * 3 + 2] - c[i * 3 + 2] as i32;
            let dd = dr * dr * 3 + dg * dg * 4 + db * db * 2;
            if dd < bd {
                bd = dd;
                best = j as i32;
            }
        }
        idx[i] = best;
    }
    (q0, q1)
}

fn write(dst: &mut [u8], q0: u16, q1: u16, idx: &[i32; 16]) {
    dst[0..2].copy_from_slice(&q0.to_le_bytes());
    dst[2..4].copy_from_slice(&q1.to_le_bytes());
    let mut bits = 0u32;
    for (i, &x) in idx.iter().enumerate() {
        bits |= ((x & 3) as u32) << (2 * i);
    }
    dst[4..8].copy_from_slice(&bits.to_le_bytes());
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::bntx::tests::make_bntx;
    use crate::error::is;

    /// (the encoder is one for the process: the tests that set or need its absence take turns)
    static ENCODER_TURN: std::sync::Mutex<()> = std::sync::Mutex::new(());

    /// A block-linear RGBA8 texture (block height 1 GOB) of these mips' linear texels, swizzled as the game stores them.
    fn rgba8_bntx(name: &str, w: i32, h: i32, mips: &[Vec<u8>]) -> Vec<u8> {
        let stored: Vec<Vec<u8>> = mips
            .iter()
            .enumerate()
            .map(|(level, px)| {
                let (lw, lh) = (1.max(w >> level), 1.max(h >> level));
                let bhl = block_linear::mip_block_height(lh, 0);
                let mut out = vec![0u8; block_linear::size(lw, lh, 4, bhl) as usize];
                block_linear::swizzle(px, &mut out, lw, lh, 4, bhl).unwrap();
                out
            })
            .collect();
        make_bntx(name, 0x0b01, w, h, 0, 0, &stored)
    }

    fn red_and_grey(w: usize, h: usize) -> Vec<u8> {
        (0..w * h).flat_map(|p| if p % 2 == 0 { [200, 30, 30, 255] } else { [128, 128, 128, 255] }).collect()
    }

    #[test]
    fn dyes_red_texels_blue_and_keeps_the_rest() {
        let px0 = red_and_grey(8, 8);
        let px1 = red_and_grey(4, 4);
        let file = rgba8_bntx("Cloth_Alb", 8, 8, &[px0.clone(), px1]);
        let parts = [(ColorBand::new(340.0, 20.0), "#2040C0")];
        let r = recolor(&file, "Cloth_Alb", &parts, None).unwrap();
        assert_eq!(r.bntx.len(), file.len(), "the file keeps its size");
        assert_eq!(r.changed, 32, "the red half");
        let (w, h, pv) = &r.preview;
        assert_eq!((*w, *h), (8, 8));
        assert_eq!(&pv[4..8], &px0[4..8], "grey is not in the band");
        assert!(pv[2] > pv[0], "red became blue: {:?}", &pv[0..4]);
        assert_eq!(pv[3], 255, "alpha stays");
        // the file's levels decode to the dyed texels
        let (textures, _) = parse(&r.bntx).unwrap();
        let t = &textures[0];
        assert_eq!(decode_level(&r.bntx, t, 0).unwrap().0 .2, *pv);
        let l1 = decode_level(&r.bntx, t, 1).unwrap().0;
        assert_eq!((l1.0, l1.1), (4, 4));
        assert!(l1.2[2] > l1.2[0], "mip 1 is dyed too");

        // a band that takes nothing: the bytes stay; ALL takes everything
        let none = recolor(&file, "Cloth_Alb", &[(ColorBand::new(100.0, 140.0), "#00FF00")], None).unwrap();
        assert_eq!((none.bntx == file, none.changed), (true, 0));
        let all = recolor(&file, "Cloth_Alb", &[(ColorBand::ALL, "#808080")], None).unwrap();
        assert!(all.changed > 0);
        // rectangles: only the top half
        let top = ColorBand::new(340.0, 20.0).with_rects(vec![[0.0, 0.0, 1.0, 0.5]]);
        assert_eq!(recolor(&file, "Cloth_Alb", &[(top, "#2040C0")], None).unwrap().changed, 16);

        // a new name of the same length, everywhere it is written
        let renamed = recolor(&file, "Cloth_Alb", &parts, Some("Cloth_Alc")).unwrap();
        let (textures, _) = parse(&renamed.bntx).unwrap();
        assert_eq!(textures[0].name, "Cloth_Alc");
        let e = recolor(&file, "Cloth_Alb", &parts, Some("Short")).unwrap_err();
        assert_eq!(e.to_string(), "a new name must keep the length");
        assert!(is(&e, ErrorKind::Argument));
    }

    #[test]
    fn refusals() {
        let px = red_and_grey(4, 4);
        let linear = make_bntx("Lin", 0x0b01, 4, 4, 1, 0, std::slice::from_ref(&px));
        assert_eq!(recolor(&linear, "Lin", &[(ColorBand::ALL, "#000000")], None).unwrap_err().to_string(), "Lin: a linear texture");
        let bc6 = make_bntx("Bc6", 0x1f01, 4, 4, 0, 0, &[vec![0; 512]]);
        let e = recolor(&bc6, "Bc6", &[(ColorBand::ALL, "#000000")], None).unwrap_err();
        assert!(is(&e, ErrorKind::NotSupported) && e.to_string().ends_with(" cannot be dyed here"), "{e}");
        let astc = make_bntx("Astc", 0x2d01, 4, 4, 0, 0, &[vec![0; 512]]);
        {
            let _turn = ENCODER_TURN.lock().unwrap_or_else(|p| p.into_inner());
            set_astc(None);
            assert!(is(&recolor(&astc, "Astc", &[(ColorBand::ALL, "#000000")], None).unwrap_err(), ErrorKind::NotSupported));
        }
        let file = rgba8_bntx("Ok", 4, 4, &[px]);
        let e = recolor(&file, "Ok", &[(ColorBand::ALL, "#12345")], None).unwrap_err();
        assert_eq!(e.to_string(), "The input is not a valid hex string as its length is not a multiple of 2.");
        let e = recolor(&file, "Ok", &[(ColorBand::ALL, "##zz0000")], None).unwrap_err();
        assert!(is(&e, ErrorKind::Format), "{e}");
        assert!(is(&recolor(&file, "Ok", &[(ColorBand::ALL, "#1234")], None).unwrap_err(), ErrorKind::OutOfRange));
        // a mip offset outside the file
        let mut bad = file.clone();
        bad[0x180..0x188].copy_from_slice(&(file.len() as u64).to_le_bytes());
        let e = recolor(&bad, "Ok", &[(ColorBand::ALL, "#000000")], None).unwrap_err();
        assert_eq!(e.to_string(), "Ok: mip 0 lies outside the file");
    }

    #[test]
    fn bc1_blocks_and_names() {
        // a two-colour block: both colours come back exactly from the palette's ends
        let mut px = Vec::new();
        for i in 0..16 {
            px.extend_from_slice(if i < 8 { &[255, 0, 0, 255] } else { &[0, 0, 255, 255] });
        }
        let mut dst = [0u8; 8];
        bc1(&px, &mut dst, false);
        let back = block_compression::decode(&dst, 4, 4, block_compression::Kind::BC1).unwrap();
        assert_eq!(&back[0..4], &[255, 0, 0, 255]);
        assert_eq!(&back[60..64], &[0, 0, 255, 255]);
        // punch-through: clear texels decode transparent. (Red against blue lies across the power iteration's start (1, 1, 1):
        // the C# falls back to the grey axis, both endpoints at the mean, and three-colour mode is not refitted; kept so)
        let mut clear = px.clone();
        clear[3] = 0;
        bc1(&clear, &mut dst, true);
        let back = block_compression::decode(&dst, 4, 4, block_compression::Kind::BC1).unwrap();
        assert_eq!(back[3], 0);
        assert_eq!(&back[60..64], &[115, 0, 140, 255]);
        let mut grey = Vec::new();
        for i in 0..16 {
            grey.extend_from_slice(if i == 0 { &[9, 9, 9, 0] } else if i < 8 { &[255, 255, 255, 255] } else { &[0, 0, 0, 255] });
        }
        bc1(&grey, &mut dst, true);
        let back = block_compression::decode(&dst, 4, 4, block_compression::Kind::BC1).unwrap();
        assert_eq!((&back[0..4], &back[4..8], &back[60..64]), (&[0u8, 0, 0, 0][..], &[255u8, 255, 255, 255][..], &[0u8, 0, 0, 255][..]));
        // all clear
        bc1(&[0u8; 64], &mut dst, true);
        assert_eq!(dst, [0, 0, 0, 0, 255, 255, 255, 255]);
        // one colour: four-colour mode still has c0 > c1
        bc1(&[90u8, 90, 90, 255].repeat(16), &mut dst, false);
        assert!(u16::from_le_bytes([dst[0], dst[1]]) > u16::from_le_bytes([dst[2], dst[3]]));

        let mut data = b"xx Cloth_Alb yy Cloth_Alb".to_vec();
        assert_eq!(replace_all(&mut data, "Cloth_Alb", "Cloth_Alc").unwrap(), 2);
        assert_eq!(data, b"xx Cloth_Alc yy Cloth_Alc");
        assert_eq!(replace_all(&mut data, "", "z").unwrap(), 0);
        assert!(is(&replace_all(&mut data, "Alc", "Alcove").unwrap_err(), ErrorKind::Argument));
    }

    #[test]
    fn astc_through_the_encoder_set() {
        // (an encoder that writes a void-extent block of one colour: the dyed texels' first)
        let _turn = ENCODER_TURN.lock().unwrap_or_else(|p| p.into_inner());
        let encoder: BlockEncoder = Arc::new(|texels: &[u8], _w: i32, _h: i32| -> Result<[u8; 16]> {
            let mut b = [0u8; 16];
            b[0] = 0xFC;
            b[1] = 0xFD;
            b[2..8].fill(0xFF);
            for c in 0..4 {
                let v = (texels[c] as u16) << 8 | texels[c] as u16;
                b[8 + 2 * c..10 + 2 * c].copy_from_slice(&v.to_le_bytes());
            }
            Ok(b)
        });
        set_astc(Some(encoder.clone()));
        assert!(astc().is_some());
        // an ASTC 4x4 texture: one void-extent block of red
        let red = encoder(&[200, 30, 30, 255], 4, 4).unwrap();
        let bhl = block_linear::mip_block_height(1, 0);
        let mut stored = vec![0u8; block_linear::size(1, 1, 16, bhl) as usize];
        block_linear::swizzle(&red, &mut stored, 1, 1, 16, bhl).unwrap();
        let file = make_bntx("Astc", 0x2d01, 4, 4, 0, 0, &[stored]);
        let r = recolor(&file, "Astc", &[(ColorBand::new(340.0, 20.0), "#2040C0")], None).unwrap();
        set_astc(None);
        assert_eq!(r.changed, 16);
        let (textures, _) = parse(&r.bntx).unwrap();
        let back = decode_level(&r.bntx, &textures[0], 0).unwrap().0 .2;
        assert_eq!(&back[0..4], &r.preview.2[0..4], "the block was encoded again from the dyed texels");
    }
}
