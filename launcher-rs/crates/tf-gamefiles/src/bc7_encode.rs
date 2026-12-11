//! Port of launcher/Core/GameFiles/Bc7Encode.cs.
//!
//! ((Triforce, 12-05) BC7 encoding of one block, for texture_recolor: the Character page dyes textures in their own format, and
//! some it dyes are BC7 (Linkle's adult iris, Mt_EyeIris_Linkle_Adult_Alb). Mode 6 only: one subset, RGBA endpoints of 7 bits
//! and a P-bit each, 4-bit indexes. The endpoints lie on the block's principal axis, are fitted once more by least squares, and
//! every P-bit pair is tried; the one with the least error is kept. Mode 6 alone is enough for the smooth pictures dyed here
//! (measured in the tests against bc7::decode); it is not a general-purpose encoder.)

use anyhow::Result;

use crate::dotnet_math::clamp01;
use crate::error::argument;

const W4: [i32; 16] = [0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64];

/// 16 texels (RGBA8, rows of 4) to one 16-byte BC7 block. An ArgumentException-kind error for fewer than 16 texels.
pub fn encode_block(texels: &[u8]) -> Result<[u8; 16]> {
    if texels.len() < 64 {
        return Err(argument("a BC7 block is 16 texels"));
    }
    let mut px = [0f32; 64];
    for (p, &t) in px.iter_mut().zip(texels) {
        *p = t as f32;
    }

    // the principal axis (power iteration on the covariance of the four channels)
    let mut mean = [0f32; 4];
    for i in 0..16 {
        for c in 0..4 {
            mean[c] += px[i * 4 + c] / 16.0;
        }
    }
    let mut cov = [0f32; 16];
    for i in 0..16 {
        for a in 0..4 {
            for b in 0..4 {
                cov[a * 4 + b] += (px[i * 4 + a] - mean[a]) * (px[i * 4 + b] - mean[b]);
            }
        }
    }
    let mut axis = [1f32, 1.0, 1.0, 0.5];
    let mut next = [0f32; 4];
    for _ in 0..12 {
        for a in 0..4 {
            next[a] = 0.0;
            for b in 0..4 {
                next[a] += cov[a * 4 + b] * axis[b];
            }
        }
        let len = (next[0] * next[0] + next[1] * next[1] + next[2] * next[2] + next[3] * next[3]).sqrt();
        if len < 1e-6 {
            axis = [0.5, 0.5, 0.5, 0.0];
            break;
        }
        for a in 0..4 {
            axis[a] = next[a] / len;
        }
    }
    let (mut lo, mut hi) = (f32::MAX, f32::MIN);
    for i in 0..16 {
        let mut d = 0f32;
        for c in 0..4 {
            d += (px[i * 4 + c] - mean[c]) * axis[c];
        }
        lo = min(lo, d);
        hi = max(hi, d);
    }
    let mut e0 = [0f32; 4];
    let mut e1 = [0f32; 4];
    for c in 0..4 {
        e0[c] = mean[c] + axis[c] * lo;
        e1[c] = mean[c] + axis[c] * hi;
    }

    let mut best = i64::MAX;
    let mut best_q = [0i32; 8];
    let mut best_idx = [0i32; 16];
    let (mut best_p0, mut best_p1) = (0i32, 0i32);
    let mut q = [0i32; 8];
    let mut idx = [0i32; 16];
    for p0 in 0..2 {
        for p1 in 0..2 {
            let (mut f0, mut f1) = (e0, e1);
            for pass in 0..2 {
                for c in 0..4 {
                    q[c] = quant(f0[c], p0);
                    q[4 + c] = quant(f1[c], p1);
                }
                let err = indexes(&px, &q, p0, p1, &mut idx);
                if err < best {
                    best = err;
                    best_q = q;
                    best_idx = idx;
                    best_p0 = p0;
                    best_p1 = p1;
                }
                if pass == 1 || !refit(&px, &idx, &mut f0, &mut f1) {
                    break;
                }
            }
        }
    }

    // (texel 0's index is written with 3 bits: its top bit must be 0, so the ends swap when it is not)
    if best_idx[0] >= 8 {
        for c in 0..4 {
            best_q.swap(c, 4 + c);
        }
        std::mem::swap(&mut best_p0, &mut best_p1);
        for i in best_idx.iter_mut() {
            *i = 15 - *i;
        }
    }
    let mut block = [0u8; 16];
    let mut w = BitWriter { b: &mut block, pos: 0 };
    w.write(1 << 6, 7); // (mode 6)
    for c in 0..4 {
        w.write(best_q[c], 7);
        w.write(best_q[4 + c], 7);
    }
    w.write(best_p0, 1);
    w.write(best_p1, 1);
    for (i, &x) in best_idx.iter().enumerate() {
        w.write(x, if i == 0 { 3 } else { 4 });
    }
    Ok(block)
}

/// `Math.Min(float, float)`: NaN when either is.
fn min(a: f32, b: f32) -> f32 {
    if a.is_nan() || b.is_nan() {
        f32::NAN
    } else {
        a.min(b)
    }
}

/// `Math.Max(float, float)`: NaN when either is.
fn max(a: f32, b: f32) -> f32 {
    if a.is_nan() || b.is_nan() {
        f32::NAN
    } else {
        a.max(b)
    }
}

/// An 8-bit endpoint value to 7 bits for a P-bit: the 7 bits whose (q << 1 | p) is nearest (`MathF.Round`: ties to even).
fn quant(v: f32, p: i32) -> i32 {
    (((v - p as f32) / 2.0).round_ties_even() as i32).clamp(0, 127)
}

/// Each texel's nearest of the 16 colours between the endpoints; the total squared error.
fn indexes(px: &[f32; 64], q: &[i32; 8], p0: i32, p1: i32, idx: &mut [i32; 16]) -> i64 {
    let mut pal = [0i32; 64];
    for k in 0..16 {
        for c in 0..4 {
            let (a, b) = (q[c] << 1 | p0, q[4 + c] << 1 | p1);
            pal[k * 4 + c] = ((64 - W4[k]) * a + W4[k] * b + 32) >> 6;
        }
    }
    let mut total = 0i64;
    for i in 0..16 {
        let (mut bd, mut bi) = (i64::MAX, 0);
        for k in 0..16 {
            let mut d = 0i64;
            for c in 0..4 {
                let x = (pal[k * 4 + c] as f32 - px[i * 4 + c]) as i64;
                d += x * x;
            }
            if d < bd {
                bd = d;
                bi = k as i32;
            }
        }
        idx[i] = bi;
        total += bd;
    }
    total
}

/// The endpoints that best fit these indexes (least squares); false when the indexes do not span the ends.
fn refit(px: &[f32; 64], idx: &[i32; 16], f0: &mut [f32; 4], f1: &mut [f32; 4]) -> bool {
    let (mut aa, mut ab, mut bb) = (0f32, 0f32, 0f32);
    let mut ax = [0f32; 4];
    let mut bx = [0f32; 4];
    for i in 0..16 {
        let t = W4[idx[i] as usize] as f32 / 64.0;
        let s = 1.0 - t;
        aa += s * s;
        ab += s * t;
        bb += t * t;
        for c in 0..4 {
            ax[c] += s * px[i * 4 + c];
            bx[c] += t * px[i * 4 + c];
        }
    }
    let det = aa * bb - ab * ab;
    if det.abs() < 1e-6 {
        return false;
    }
    for c in 0..4 {
        f0[c] = clamp01((bb * ax[c] - ab * bx[c]) / det, 0.0, 255.0);
        f1[c] = clamp01((aa * bx[c] - ab * ax[c]) / det, 0.0, 255.0);
    }
    true
}

/// Bits written from the lowest, as a BC7 block holds them.
struct BitWriter<'a> {
    b: &'a mut [u8; 16],
    pos: usize,
}

impl BitWriter<'_> {
    fn write(&mut self, v: i32, n: usize) {
        for i in 0..n {
            if (v >> i) & 1 != 0 {
                self.b[self.pos >> 3] |= 1 << (self.pos & 7);
            }
            self.pos += 1;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::bc7;
    use crate::error::{is, ErrorKind};

    /// A small random-number generator for the test's blocks (the C# check's `new Random(1205)` cannot be reproduced; the
    /// blocks are of the same kinds and the bounds the same).
    struct Rng(u64);

    impl Rng {
        /// 0 <= n < max.
        fn next(&mut self, max: i32) -> i32 {
            self.0 = self.0.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
            ((self.0 >> 33) % max as u64) as i32
        }
        /// lo <= n < hi.
        fn range(&mut self, lo: i32, hi: i32) -> i32 {
            lo + self.next(hi - lo)
        }
    }

    /// CharBc7Encode: "character: BC7 mode 6 blocks (Linkle's adult iris is dyed in BC7)": flat blocks exact, gradients close.
    #[test]
    fn char_bc7_encode() {
        let mut rnd = Rng(1205);
        let mut worst = 99f64;
        for n in 0..200 {
            let mut px = [0u8; 64];
            let (r0, g0, b0) = (rnd.next(256), rnd.next(256), rnd.next(256));
            let (dr, dg, db) = (rnd.range(-40, 40), rnd.range(-40, 40), rnd.range(-40, 40));
            for i in 0..16 {
                let t = ((i % 4 + i / 4) as f64) / 6.0;
                px[i * 4] = (r0 as f64 + dr as f64 * t).clamp(0.0, 255.0) as u8;
                px[i * 4 + 1] = (g0 as f64 + dg as f64 * t).clamp(0.0, 255.0) as u8;
                px[i * 4 + 2] = (b0 as f64 + db as f64 * t).clamp(0.0, 255.0) as u8;
                // (opaque, or alpha along the gradient)
                px[i * 4 + 3] = if n % 3 == 0 { (200.0 + 50.0 * t) as u8 } else { 255 };
            }
            let back = bc7::decode(&encode_block(&px).unwrap(), 4, 4).unwrap();
            let mut se = 0f64;
            for i in 0..64 {
                let d = back[i] as f64 - px[i] as f64;
                se += d * d;
            }
            worst = worst.min(if se == 0.0 { 99.0 } else { 10.0 * (255.0 * 255.0 * 64.0 / se).log10() });
        }
        assert!(worst > 40.0, "a block of a smooth gradient comes back within 40 dB at worst ({worst:.1})");
        // (a block of noise: worse, but still near)
        let noise: Vec<u8> = (0..64).map(|i| if i % 4 == 3 { 255 } else { (90 + rnd.next(60)) as u8 }).collect();
        let nb = bc7::decode(&encode_block(&noise).unwrap(), 4, 4).unwrap();
        let most = nb.iter().zip(&noise).map(|(&v, &x)| (v as i32 - x as i32).abs()).max().unwrap();
        assert!(most <= 40, "a block of noise comes back within 40 of each texel ({most})");
        let flat: Vec<u8> = (0..64).map(|i| match i % 4 { 3 => 255, 0 => 31, 1 => 160, _ => 60 }).collect();
        let f = bc7::decode(&encode_block(&flat).unwrap(), 4, 4).unwrap();
        let most = f.iter().zip(&flat).map(|(&v, &x)| (v as i32 - x as i32).abs()).max().unwrap();
        assert!(most <= 1, "a flat block comes back within 1 ({most})");
        // (too few texels: refused)
        let e = encode_block(&[0u8; 60]).unwrap_err();
        assert!(is(&e, ErrorKind::Argument) && e.to_string() == "a BC7 block is 16 texels", "{e}");
    }
}
