//! Ports `launcher/Core/GameFiles/Bc7.cs`.
//!
//! (Triforce, 11-29) BC7 (BPTC unorm) decoding to RGBA8, for the Character page's textures (Link's face and adult hair are
//! BC7). Written from the format's specification (the D3D11 functional spec / KHR_texture_compression_bptc): 8 modes, 1-3
//! subsets, partition tables, P-bits, index rotation and the separate alpha indexes of modes 4 and 5.

use crate::error::out_of_range;
use crate::image_limits;

#[derive(Clone, Copy)]
struct Mode {
    subsets: usize,
    part_bits: u32,
    rot_bits: u32,
    idx_sel_bits: u32,
    color_bits: u32,
    alpha_bits: u32,
    end_p_bits: u32,
    shared_p_bits: u32,
    idx_bits: u32,
    idx2_bits: u32,
}

#[allow(clippy::too_many_arguments)] // (one argument a column of the BC7 mode table)
const fn mode(ns: usize, pb: u32, rb: u32, isb: u32, cb: u32, ab: u32, epb: u32, spb: u32, ib: u32, ib2: u32) -> Mode {
    Mode {
        subsets: ns,
        part_bits: pb,
        rot_bits: rb,
        idx_sel_bits: isb,
        color_bits: cb,
        alpha_bits: ab,
        end_p_bits: epb,
        shared_p_bits: spb,
        idx_bits: ib,
        idx2_bits: ib2,
    }
}

const MODES: [Mode; 8] = [
    mode(3, 4, 0, 0, 4, 0, 1, 0, 3, 0),
    mode(2, 6, 0, 0, 6, 0, 0, 1, 3, 0),
    mode(3, 6, 0, 0, 5, 0, 0, 0, 2, 0),
    mode(2, 6, 0, 0, 7, 0, 1, 0, 2, 0),
    mode(1, 0, 2, 1, 5, 6, 0, 0, 2, 3),
    mode(1, 0, 2, 0, 7, 8, 0, 0, 2, 2),
    mode(1, 0, 0, 0, 7, 7, 1, 0, 4, 0),
    mode(2, 6, 0, 0, 5, 5, 1, 0, 2, 0),
];

const W2: [i32; 4] = [0, 21, 43, 64];
const W3: [i32; 8] = [0, 9, 18, 27, 37, 46, 55, 64];
const W4: [i32; 16] = [0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64];

const P2: [u32; 64] = [
    0xCCCC, 0x8888, 0xEEEE, 0xECC8, 0xC880, 0xFEEC, 0xFEC8, 0xEC80, 0xC800, 0xFFEC, 0xFE80, 0xE800, 0xFFE8, 0xFF00, 0xFFF0, 0xF000,
    0xF710, 0x008E, 0x7100, 0x08CE, 0x008C, 0x7310, 0x3100, 0x8CCE, 0x088C, 0x3110, 0x6666, 0x366C, 0x17E8, 0x0FF0, 0x718E, 0x399C,
    0xAAAA, 0xF0F0, 0x5A5A, 0x33CC, 0x3C3C, 0x55AA, 0x9696, 0xA55A, 0x73CE, 0x13C8, 0x324C, 0x3BDC, 0x6996, 0xC33C, 0x9966, 0x0660,
    0x0272, 0x04E4, 0x4E40, 0x2720, 0xC936, 0x936C, 0x39C6, 0x639C, 0x9336, 0x9CC6, 0x817E, 0xE718, 0xCCF0, 0x0FCC, 0x7744, 0xEE22,
];

const P3: &[u8; 1024] = b"0011001102212222\
0001001122112221\
0000200122112211\
0222002200110111\
0000000011221122\
0011001100220022\
0022002211111111\
0011001122112211\
0000000011112222\
0000111111112222\
0000111122222222\
0012001200120012\
0112011201120112\
0122012201220122\
0011011211221222\
0011200122002220\
0001001101121122\
0111001120012200\
0000112211221122\
0022002200221111\
0111011102220222\
0001000122212221\
0000001101220122\
0000110022102210\
0122012200110000\
0012001211222222\
0110122112210110\
0000011012211221\
0022110211020022\
0110011020022222\
0011012201220011\
0000200022112221\
0000000211221222\
0222002200120011\
0011001200220222\
0120012001200120\
0000111122220000\
0120120120120120\
0120201212010120\
0011220011220011\
0011112222000011\
0101010122222222\
0000000021212121\
0022112200221122\
0022001100220011\
0220122102201221\
0101222222220101\
0000212121212121\
0101010101012222\
0222011102220111\
0002111200021112\
0000211221122112\
0222011101110222\
0002111211120002\
0110011001102222\
0000000021122112\
0110011022222222\
0022001100110022\
0022112211220022\
0000000000002112\
0002000100020001\
0222122202221222\
0101222222222222\
0111201122012220";

const A2: [u8; 64] = [
    15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2, //
    15, 15, 6, 8, 2, 8, 15, 15, 2, 8, 2, 2, 2, 15, 15, 6, 6, 2, 6, 8, 15, 15, 2, 2, 15, 15, 15, 15, 15, 2, 2, 15,
];
const A3A: [u8; 64] = [
    3, 3, 15, 15, 8, 3, 15, 15, 8, 8, 6, 6, 6, 5, 3, 3, 3, 3, 8, 15, 3, 3, 6, 10, 5, 8, 8, 6, 8, 5, 15, 15, //
    8, 15, 3, 5, 6, 10, 8, 15, 15, 3, 15, 5, 15, 15, 15, 15, 3, 15, 5, 5, 5, 8, 5, 10, 5, 10, 8, 13, 15, 12, 3, 3,
];
const A3B: [u8; 64] = [
    15, 8, 8, 3, 15, 15, 3, 8, 15, 15, 15, 15, 15, 15, 15, 8, 15, 8, 15, 3, 15, 8, 15, 8, 3, 15, 6, 10, 15, 15, 10, 8, //
    15, 3, 15, 10, 10, 8, 9, 10, 6, 15, 8, 15, 3, 6, 6, 8, 15, 3, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 3, 15, 15, 8,
];

/// The block's bits, read from the lowest.
struct Bits {
    v: u128,
}

impl Bits {
    #[inline]
    fn read(&mut self, n: u32) -> i32 {
        if n == 0 {
            return 0;
        }
        let r = (self.v & ((1u128 << n) - 1)) as i32;
        self.v >>= n;
        r
    }
}

/// BC7 blocks (16 bytes each, rows of blocks) decoded to RGBA8.
pub fn decode(blocks: &[u8], width: i32, height: i32) -> anyhow::Result<Vec<u8>> {
    image_limits::check(width, height)?;
    let (w, h) = (width as usize, height as usize);
    let (wb, hb) = (w.div_ceil(4), h.div_ceil(4));
    if blocks.len() < wb * hb * 16 {
        return Err(out_of_range());
    }
    let mut output = vec![0u8; w * h * 4];
    let mut texels = [0u8; 64];
    for by in 0..hb {
        for bx in 0..wb {
            let at = (by * wb + bx) * 16;
            decode_block(blocks[at..at + 16].try_into().unwrap(), &mut texels);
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

#[inline]
fn subset(subsets: usize, partition: usize, i: usize) -> usize {
    match subsets {
        2 => ((P2[partition] >> i) & 1) as usize,
        3 => (P3[partition * 16 + i] - b'0') as usize,
        _ => 0,
    }
}

/// Whether texel i is the anchor of its own subset (its index has one bit less).
#[inline]
fn is_anchor(ns: usize, partition: usize, i: usize) -> bool {
    i == 0
        || (ns == 2 && i == A2[partition] as usize)
        || (ns == 3 && (i == A3A[partition] as usize || i == A3B[partition] as usize))
}

#[inline]
fn interp(a: i32, b: i32, index: i32, bits: u32) -> i32 {
    let w = match bits {
        2 => W2[index as usize],
        3 => W3[index as usize],
        _ => W4[index as usize],
    };
    ((64 - w) * a + w * b + 32) >> 6
}

#[inline]
fn expand(v: i32, bits: u32) -> i32 {
    if bits >= 8 {
        v
    } else {
        (v << (8 - bits)) | (v >> (2 * bits - 8))
    }
}

fn decode_block(block: &[u8; 16], texels: &mut [u8; 64]) {
    let mut mode = 0;
    while mode < 8 && ((block[0] >> mode) & 1) == 0 {
        mode += 1;
    }
    if mode == 8 {
        texels.fill(0);
        return;
    }
    let m = MODES[mode];
    let mut bits = Bits { v: u128::from_le_bytes(*block) };
    bits.read(mode as u32 + 1);
    let partition = bits.read(m.part_bits) as usize;
    let rotation = bits.read(m.rot_bits);
    let idx_sel = bits.read(m.idx_sel_bits);

    // endpoints: [subset*2 + end][channel]
    let mut ep = [0i32; 6 * 4];
    let ns = m.subsets;
    for c in 0..3 {
        for e in 0..ns * 2 {
            ep[e * 4 + c] = bits.read(m.color_bits);
        }
    }
    for e in 0..ns * 2 {
        ep[e * 4 + 3] = if m.alpha_bits > 0 { bits.read(m.alpha_bits) } else { 255 };
    }

    let mut color_bits = m.color_bits;
    let mut alpha_bits = m.alpha_bits;
    if m.end_p_bits > 0 {
        for e in 0..ns * 2 {
            let p = bits.read(1);
            for c in 0..3 {
                ep[e * 4 + c] = (ep[e * 4 + c] << 1) | p;
            }
            if alpha_bits > 0 {
                ep[e * 4 + 3] = (ep[e * 4 + 3] << 1) | p;
            }
        }
        color_bits += 1;
        if alpha_bits > 0 {
            alpha_bits += 1;
        }
    } else if m.shared_p_bits > 0 {
        for s in 0..ns {
            let p = bits.read(1);
            for e in s * 2..s * 2 + 2 {
                for c in 0..3 {
                    ep[e * 4 + c] = (ep[e * 4 + c] << 1) | p;
                }
            }
        }
        color_bits += 1;
    }
    // expand to 8 bits
    for e in 0..ns * 2 {
        for c in 0..3 {
            ep[e * 4 + c] = expand(ep[e * 4 + c], color_bits);
        }
        if m.alpha_bits > 0 {
            ep[e * 4 + 3] = expand(ep[e * 4 + 3], alpha_bits);
        }
    }

    let mut idx1 = [0i32; 16];
    let mut idx2 = [0i32; 16];
    for (i, v) in idx1.iter_mut().enumerate() {
        *v = bits.read(if is_anchor(ns, partition, i) { m.idx_bits - 1 } else { m.idx_bits });
    }
    if m.idx2_bits > 0 {
        for (i, v) in idx2.iter_mut().enumerate() {
            *v = bits.read(if i == 0 { m.idx2_bits - 1 } else { m.idx2_bits });
        }
    }

    for i in 0..16 {
        let s = subset(ns, partition, i);
        let (e0, e1) = (s * 2 * 4, (s * 2 + 1) * 4);
        let (mut r, mut g, mut b, mut a) = if m.idx2_bits > 0 {
            let (c_idx, a_idx) = if idx_sel == 0 { (idx1[i], idx2[i]) } else { (idx2[i], idx1[i]) };
            let (c_bits, a_bits) = if idx_sel == 0 { (m.idx_bits, m.idx2_bits) } else { (m.idx2_bits, m.idx_bits) };
            (
                interp(ep[e0], ep[e1], c_idx, c_bits),
                interp(ep[e0 + 1], ep[e1 + 1], c_idx, c_bits),
                interp(ep[e0 + 2], ep[e1 + 2], c_idx, c_bits),
                interp(ep[e0 + 3], ep[e1 + 3], a_idx, a_bits),
            )
        } else {
            (
                interp(ep[e0], ep[e1], idx1[i], m.idx_bits),
                interp(ep[e0 + 1], ep[e1 + 1], idx1[i], m.idx_bits),
                interp(ep[e0 + 2], ep[e1 + 2], idx1[i], m.idx_bits),
                if m.alpha_bits > 0 { interp(ep[e0 + 3], ep[e1 + 3], idx1[i], m.idx_bits) } else { 255 },
            )
        };
        match rotation {
            1 => std::mem::swap(&mut a, &mut r),
            2 => std::mem::swap(&mut a, &mut g),
            3 => std::mem::swap(&mut a, &mut b),
            _ => {}
        }
        texels[i * 4] = r as u8;
        texels[i * 4 + 1] = g as u8;
        texels[i * 4 + 2] = b as u8;
        texels[i * 4 + 3] = a as u8;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Bits written from the lowest, as a BC7 block holds them.
    struct Writer {
        v: u128,
        pos: u32,
    }

    impl Writer {
        fn put(&mut self, value: u32, n: u32) {
            self.v |= ((value as u128) & ((1u128 << n) - 1)) << self.pos;
            self.pos += n;
        }
    }

    #[test]
    fn mode_6_solid_and_gradient() {
        // (mode 6: one subset, 7-bit RGBA endpoints with a P-bit each, 4-bit indexes (the anchor's 3 bits))
        let mut w = Writer { v: 0, pos: 0 };
        w.put(1 << 6, 7);
        for v in [0u32, 127, 0, 127, 0, 127, 127, 127] {
            // (R0 R1 G0 G1 B0 B1 A0 A1)
            w.put(v, 7);
        }
        w.put(0, 1);
        w.put(1, 1);
        for i in 0..16u32 {
            w.put(i, if i == 0 { 3 } else { 4 });
        }
        assert_eq!(w.pos, 128);
        let out = decode(&w.v.to_le_bytes(), 4, 4).unwrap();
        // (endpoint 0: 0 with P 0 = 0; endpoint 1: 127 << 1 | 1 = 255)
        assert_eq!(&out[..4], &[0, 0, 0, 254]);
        assert_eq!(&out[60..64], &[255, 255, 255, 255]);
        // (index 5: weight 21)
        assert_eq!(out[5 * 4] as i32, (21 * 255 + 32) >> 6);
        // (no mode bit: transparent black)
        assert_eq!(decode(&[0u8; 16], 2, 2).unwrap(), vec![0u8; 16]);
    }
}
