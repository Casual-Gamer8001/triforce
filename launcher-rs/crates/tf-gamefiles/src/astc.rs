// SPDX-FileCopyrightText: Copyright 2026 suyu Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: 2016 The University of North Carolina at Chapel Hill
// SPDX-License-Identifier: Apache-2.0

// Please send all BUG REPORTS to <pavel@cs.unc.edu>.
// <http://gamma.cs.unc.edu/FasTC/>

//! Ports `launcher/Core/GameFiles/Astc.cs`.
//!
//! (Triforce) A port of suyu's video_core/textures/astc.cpp (itself FasTC's decoder), by way of the launcher's C# one:
//! ASTC blocks of any 2D size from 4x4 to 12x12, every LDR color endpoint mode, and the HDR modes suyu handles (clamped to
//! bytes). The steps, names and arithmetic follow the C# one for one (unsigned arithmetic wraps as there), so a difference
//! from its output is a porting bug. Output is RGBA8, the endpoint values as stored (an sRGB texture's bytes are not
//! converted to linear: the PNG shows them as the game's art).

use crate::error::{invalid_data, not_supported};
use crate::{image_limits, parallel};

// ---- bit streams ----

/// Reads bits from the low bit of the first byte upward; past the end it reads zeros (and counts no more bits read).
pub(crate) struct InputBitStream {
    v: u128,
    len_bits: u32,
    bits_read: u32,
}

impl InputBitStream {
    /// A stream over at most 16 bytes (an ASTC block; the C# streams are never longer).
    pub(crate) fn new(data: &[u8]) -> InputBitStream {
        let n = data.len().min(16);
        let mut b = [0u8; 16];
        b[..n].copy_from_slice(&data[..n]);
        InputBitStream { v: u128::from_le_bytes(b), len_bits: n as u32 * 8, bits_read: 0 }
    }

    /// The bits read so far.
    pub(crate) fn bits_read(&self) -> i32 {
        self.bits_read as i32
    }

    pub(crate) fn read_bit(&mut self) -> u32 {
        self.read_bits(1)
    }

    pub(crate) fn read_bits(&mut self, n: i32) -> u32 {
        if n <= 0 {
            return 0;
        }
        let take = (n as u32).min(self.len_bits.saturating_sub(self.bits_read));
        if take == 0 {
            return 0;
        }
        let r = ((self.v >> self.bits_read) & ((1u128 << take) - 1)) as u32;
        self.bits_read += take;
        r
    }
}

/// Bit `pos` of v (Bits<T>::operator[]).
#[inline]
fn bit(v: u32, pos: u32) -> u32 {
    (v >> pos) & 1
}

/// Bits start..end of v, inclusive (Bits<T>::operator()).
#[inline]
fn range(v: u32, start: u32, end: u32) -> u32 {
    let (start, end) = if start > end { (end, start) } else { (start, end) };
    if start == end {
        return bit(v, start);
    }
    let mask = (1u32 << (end - start + 1)) - 1;
    (v >> start) & mask
}

// ---- bounded integer sequences ----

/// How a range of values is coded: plain bits, or bits with a trit or a quint.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Default)]
pub(crate) enum IntegerEncoding {
    #[default]
    JustBits,
    Quint,
    Trit,
}

/// One value of a bounded integer sequence, or (as an entry of [`ENCODINGS`]) the coding of a range.
#[derive(Clone, Copy, Debug, Default)]
pub(crate) struct IntegerEncodedValue {
    pub(crate) encoding: IntegerEncoding,
    pub(crate) num_bits: i32,
    pub(crate) bit_value: u32,
    pub(crate) quint_or_trit_value: u32,
}

impl IntegerEncodedValue {
    pub(crate) const fn new(encoding: IntegerEncoding, num_bits: i32) -> IntegerEncodedValue {
        IntegerEncodedValue { encoding, num_bits, bit_value: 0, quint_or_trit_value: 0 }
    }

    pub(crate) fn matches_encoding(&self, other: &IntegerEncodedValue) -> bool {
        self.encoding == other.encoding && self.num_bits == other.num_bits
    }

    /// The number of bits needed to encode num_vals values.
    pub(crate) fn get_bit_length(&self, num_vals: i32) -> i32 {
        let mut total = self.num_bits * num_vals;
        match self.encoding {
            IntegerEncoding::Trit => total += (num_vals * 8 + 4) / 5,
            IntegerEncoding::Quint => total += (num_vals * 7 + 2) / 3,
            IntegerEncoding::JustBits => {}
        }
        total
    }
}

/// The encoding of values that can take no more than max_value values.
const fn create_encoding(mut max_value: u32) -> IntegerEncodedValue {
    while max_value > 0 {
        let check = max_value + 1;
        // (a power of two?)
        if (check & (check - 1)) == 0 {
            return IntegerEncodedValue::new(IntegerEncoding::JustBits, max_value.count_ones() as i32);
        }
        // (of the form 3*2^n - 1?)
        if check % 3 == 0 && ((check / 3) & ((check / 3) - 1)) == 0 {
            return IntegerEncodedValue::new(IntegerEncoding::Trit, (check / 3 - 1).count_ones() as i32);
        }
        // (of the form 5*2^n - 1?)
        if check % 5 == 0 && ((check / 5) & ((check / 5) - 1)) == 0 {
            return IntegerEncodedValue::new(IntegerEncoding::Quint, (check / 5 - 1).count_ones() as i32);
        }
        // (no bounded integer sequence can: try one less)
        max_value -= 1;
    }
    IntegerEncodedValue::new(IntegerEncoding::JustBits, 0)
}

const fn make_encoded_values() -> [IntegerEncodedValue; 256] {
    let mut e = [IntegerEncodedValue::new(IntegerEncoding::JustBits, 0); 256];
    let mut i = 0;
    while i < 256 {
        e[i] = create_encoding(i as u32);
        i += 1;
    }
    e
}

/// The coding of every range 0..=255.
pub(crate) static ENCODINGS: [IntegerEncodedValue; 256] = make_encoded_values();

/// A fixed-capacity list of decoded values (boost::static_vector without throwing: values past the capacity are dropped,
/// as there).
pub(crate) struct EncodedVector {
    pub(crate) items: [IntegerEncodedValue; 300],
    pub(crate) count: usize,
}

impl EncodedVector {
    pub(crate) fn new() -> EncodedVector {
        EncodedVector { items: [IntegerEncodedValue::default(); 300], count: 0 }
    }

    pub(crate) fn clear(&mut self) {
        self.count = 0;
    }

    pub(crate) fn add(&mut self, v: IntegerEncodedValue) {
        if self.count < self.items.len() {
            self.items[self.count] = v;
            self.count += 1;
        }
    }
}

pub(crate) fn decode_trit_block(bits: &mut InputBitStream, result: &mut EncodedVector, n_bits_per_value: i32) {
    // (section C.2.12: read the trit-encoded block per table C.2.14)
    let mut m = [0u32; 5];
    let mut t = [0u32; 5];
    m[0] = bits.read_bits(n_bits_per_value);
    let mut tt = bits.read_bits(2);
    m[1] = bits.read_bits(n_bits_per_value);
    tt |= bits.read_bits(2) << 2;
    m[2] = bits.read_bits(n_bits_per_value);
    tt |= bits.read_bit() << 4;
    m[3] = bits.read_bits(n_bits_per_value);
    tt |= bits.read_bits(2) << 5;
    m[4] = bits.read_bits(n_bits_per_value);
    tt |= bits.read_bit() << 7;

    let c;
    if range(tt, 2, 4) == 7 {
        c = (range(tt, 5, 7) << 2) | range(tt, 0, 1);
        t[4] = 2;
        t[3] = 2;
    } else {
        c = range(tt, 0, 4);
        if range(tt, 5, 6) == 3 {
            t[4] = 2;
            t[3] = bit(tt, 7);
        } else {
            t[4] = bit(tt, 7);
            t[3] = range(tt, 5, 6);
        }
    }

    if range(c, 0, 1) == 3 {
        t[2] = 2;
        t[1] = bit(c, 4);
        t[0] = (bit(c, 3) << 1) | (bit(c, 2) & !bit(c, 3));
    } else if range(c, 2, 3) == 3 {
        t[2] = 2;
        t[1] = 2;
        t[0] = range(c, 0, 1);
    } else {
        t[2] = bit(c, 4);
        t[1] = range(c, 2, 3);
        t[0] = (bit(c, 1) << 1) | (bit(c, 0) & !bit(c, 1));
    }

    for i in 0..5 {
        result.add(IntegerEncodedValue {
            encoding: IntegerEncoding::Trit,
            num_bits: n_bits_per_value,
            bit_value: m[i],
            quint_or_trit_value: t[i],
        });
    }
}

pub(crate) fn decode_quint_block(bits: &mut InputBitStream, result: &mut EncodedVector, n_bits_per_value: i32) {
    // (section C.2.12: read the quint-encoded block per table C.2.15)
    let mut m = [0u32; 3];
    let mut q = [0u32; 3];
    m[0] = bits.read_bits(n_bits_per_value);
    let mut qq = bits.read_bits(3);
    m[1] = bits.read_bits(n_bits_per_value);
    qq |= bits.read_bits(2) << 3;
    m[2] = bits.read_bits(n_bits_per_value);
    qq |= bits.read_bits(2) << 5;

    if range(qq, 1, 2) == 3 && range(qq, 5, 6) == 0 {
        q[0] = 4;
        q[1] = 4;
        q[2] = (bit(qq, 0) << 2) | ((bit(qq, 4) & !bit(qq, 0)) << 1) | (bit(qq, 3) & !bit(qq, 0));
    } else {
        let c = if range(qq, 1, 2) == 3 {
            q[2] = 4;
            (range(qq, 3, 4) << 3) | ((!range(qq, 5, 6) & 3) << 1) | bit(qq, 0)
        } else {
            q[2] = range(qq, 5, 6);
            range(qq, 0, 4)
        };

        if range(c, 0, 2) == 5 {
            q[1] = 4;
            q[0] = range(c, 3, 4);
        } else {
            q[1] = range(c, 3, 4);
            q[0] = range(c, 0, 2);
        }
    }

    for i in 0..3 {
        result.add(IntegerEncodedValue {
            encoding: IntegerEncoding::Quint,
            num_bits: n_bits_per_value,
            bit_value: m[i],
            quint_or_trit_value: q[i],
        });
    }
}

/// Fills result with n_values values of at most max_range from the bit stream.
fn decode_integer_sequence(result: &mut EncodedVector, bits: &mut InputBitStream, max_range: u32, n_values: i32) {
    let mut val = ENCODINGS[max_range as usize];
    let mut decoded = 0;
    while decoded < n_values {
        match val.encoding {
            IntegerEncoding::Quint => {
                decode_quint_block(bits, result, val.num_bits);
                decoded += 3;
            }
            IntegerEncoding::Trit => {
                decode_trit_block(bits, result, val.num_bits);
                decoded += 5;
            }
            IntegerEncoding::JustBits => {
                val.bit_value = bits.read_bits(val.num_bits);
                result.add(val);
                decoded += 1;
            }
        }
    }
}

// ---- block mode ----

/// A block mode decoded: the weight grid, its range, and whether the block is an error or a void extent.
#[derive(Clone, Copy, Debug, Default)]
pub(crate) struct TexelWeightParams {
    pub(crate) width: u32,
    pub(crate) height: u32,
    pub(crate) dual_plane: bool,
    pub(crate) max_weight: u32,
    pub(crate) error: bool,
    pub(crate) void_extent_ldr: bool,
    pub(crate) void_extent_hdr: bool,
}

impl TexelWeightParams {
    pub(crate) fn get_packed_bit_size(&self) -> i32 {
        let mut n = self.height.wrapping_mul(self.width) as i32;
        if self.dual_plane {
            n *= 2;
        }
        ENCODINGS[self.max_weight as usize].get_bit_length(n)
    }

    pub(crate) fn get_num_weight_values(&self) -> i32 {
        let mut n = self.width.wrapping_mul(self.height) as i32;
        if self.dual_plane {
            n *= 2;
        }
        n
    }
}

const MAX_WEIGHTS_HIGH: [u32; 6] = [9, 11, 15, 19, 23, 31];
const MAX_WEIGHTS_LOW: [u32; 6] = [1, 2, 3, 4, 5, 7];

pub(crate) fn decode_block_info(strm: &mut InputBitStream) -> TexelWeightParams {
    let mut p = TexelWeightParams::default();
    // (the whole block mode at once)
    let mode_bits = strm.read_bits(11);

    // (the void extent block mode?)
    if (mode_bits & 0x01FF) == 0x1FC {
        if (mode_bits & 0x200) != 0 {
            p.void_extent_hdr = true;
        } else {
            p.void_extent_ldr = true;
        }
        // (the next two bits must be one)
        if (mode_bits & 0x400) == 0 || strm.read_bit() == 0 {
            p.error = true;
        }
        return p;
    }

    // (the last four bits zero: reserved)
    if (mode_bits & 0xF) == 0 {
        p.error = true;
        return p;
    }

    // (the last two bits zero and bits 6-8 all one: reserved too)
    if (mode_bits & 0x3) == 0 && (mode_bits & 0x1C0) == 0x1C0 {
        p.error = true;
        return p;
    }

    // (the layout: a number 0-9 per table C.2.8 of the ASTC spec)
    let layout: u32 = if (mode_bits & 0x1) != 0 || (mode_bits & 0x2) != 0 {
        if (mode_bits & 0x8) != 0 {
            if (mode_bits & 0x4) != 0 {
                if (mode_bits & 0x100) != 0 {
                    4
                } else {
                    3
                }
            } else {
                2
            }
        } else if (mode_bits & 0x4) != 0 {
            1
        } else {
            0
        }
    } else if (mode_bits & 0x100) != 0 {
        if (mode_bits & 0x80) != 0 {
            if (mode_bits & 0x20) != 0 {
                8
            } else {
                7
            }
        } else {
            9
        }
    } else if (mode_bits & 0x80) != 0 {
        6
    } else {
        5
    };

    // (R: the weight range)
    let mut r: u32 = if (mode_bits & 0x10) != 0 { 1 } else { 0 };
    if layout < 5 {
        r |= (mode_bits & 0x3) << 1;
    } else {
        r |= (mode_bits & 0xC) >> 1;
    }

    // (the weight grid's width and height)
    match layout {
        0 => {
            p.width = ((mode_bits >> 7) & 0x3) + 4;
            p.height = ((mode_bits >> 5) & 0x3) + 2;
        }
        1 => {
            p.width = ((mode_bits >> 7) & 0x3) + 8;
            p.height = ((mode_bits >> 5) & 0x3) + 2;
        }
        2 => {
            p.width = ((mode_bits >> 5) & 0x3) + 2;
            p.height = ((mode_bits >> 7) & 0x3) + 8;
        }
        3 => {
            p.width = ((mode_bits >> 5) & 0x3) + 2;
            p.height = ((mode_bits >> 7) & 0x1) + 6;
        }
        4 => {
            p.width = ((mode_bits >> 7) & 0x1) + 2;
            p.height = ((mode_bits >> 5) & 0x3) + 2;
        }
        5 => {
            p.width = 12;
            p.height = ((mode_bits >> 5) & 0x3) + 2;
        }
        6 => {
            p.width = ((mode_bits >> 5) & 0x3) + 2;
            p.height = 12;
        }
        7 => {
            p.width = 6;
            p.height = 10;
        }
        8 => {
            p.width = 10;
            p.height = 6;
        }
        9 => {
            p.width = ((mode_bits >> 5) & 0x3) + 6;
            p.height = ((mode_bits >> 9) & 0x3) + 6;
        }
        _ => p.error = true,
    }

    // (dual planes and/or high precision)
    let d = layout != 9 && (mode_bits & 0x400) != 0;
    let h = layout != 9 && (mode_bits & 0x200) != 0;
    if !(2..=7).contains(&r) {
        p.error = true;
        return p;
    }
    p.max_weight = if h { MAX_WEIGHTS_HIGH[(r - 2) as usize] } else { MAX_WEIGHTS_LOW[(r - 2) as usize] };
    p.dual_plane = d;
    p
}

// ---- bit replication ----

/// The low num_bits of val repeated down to to_bit bits.
const fn replicate(val: u32, mut num_bits: i32, to_bit: i32) -> u32 {
    if num_bits == 0 || to_bit == 0 {
        return 0;
    }
    let v = val & ((1u32 << num_bits) - 1);
    let mut res = v;
    let mut reslen = num_bits;
    while reslen < to_bit {
        let mut comp = 0;
        if num_bits > to_bit - reslen {
            let newshift = to_bit - reslen;
            comp = num_bits - newshift;
            num_bits = newshift;
        }
        res <<= num_bits;
        res |= v >> comp;
        reslen += num_bits;
    }
    res
}

const fn make_replicate_tables<const TO: i32, const N: usize>() -> [[u32; 256]; N] {
    let mut t = [[0u32; 256]; N];
    let mut n = 1;
    while n < N {
        let mut i = 0;
        while i < (1 << n) {
            t[n][i] = replicate(i as u32, n as i32, TO);
            i += 1;
        }
        n += 1;
    }
    t
}

static REPLICATE_TO8_TABLES: [[u32; 256]; 9] = make_replicate_tables::<8, 9>();
static REPLICATE_TO6_TABLES: [[u32; 256]; 6] = make_replicate_tables::<6, 6>();

#[inline]
fn fast_replicate_to8(value: u32, num_bits: i32) -> u32 {
    if (1..=8).contains(&num_bits) {
        REPLICATE_TO8_TABLES[num_bits as usize][(value & ((1u32 << num_bits) - 1)) as usize]
    } else {
        replicate(value, num_bits, 8)
    }
}

#[inline]
fn fast_replicate_to6(value: u32, num_bits: i32) -> u32 {
    if (1..=5).contains(&num_bits) {
        REPLICATE_TO6_TABLES[num_bits as usize][(value & ((1u32 << num_bits) - 1)) as usize]
    } else {
        replicate(value, num_bits, 6)
    }
}

/// ReplicateBitTo9Table / ReplicateBitTo7Table / ReplicateByteTo16Table, as the values they hold.
#[inline]
fn replicate_bit_to9(b: u32) -> u32 {
    if b & 1 != 0 {
        0x1FF
    } else {
        0
    }
}

#[inline]
fn replicate_bit_to7(b: u32) -> u32 {
    if b & 1 != 0 {
        0x7F
    } else {
        0
    }
}

#[inline]
fn replicate_byte_to16(b: u32) -> u32 {
    (b & 0xFF) * 0x101
}

// ---- pixels ----

/// A color: alpha, red, green, blue as signed 16-bit values (Pixel; the bit depth is always 8 where this decoder makes
/// them, so packing only keeps the low bytes).
#[derive(Clone, Copy, Default)]
struct Pixel {
    a: i16,
    r: i16,
    g: i16,
    b: i16,
}

impl Pixel {
    #[inline]
    fn new(a: i32, r: i32, g: i32, b: i32) -> Pixel {
        Pixel { a: a as i16, r: r as i16, g: g as i16, b: b as i16 }
    }

    #[inline]
    fn component(&self, i: usize) -> i32 {
        match i {
            0 => self.a as i32,
            1 => self.r as i32,
            2 => self.g as i32,
            _ => self.b as i32,
        }
    }

    #[inline]
    fn set_component(&mut self, i: usize, v: i32) {
        match i {
            0 => self.a = v as i16,
            1 => self.r = v as i16,
            2 => self.g = v as i16,
            _ => self.b = v as i16,
        }
    }

    /// Each component clamped to 0..255.
    fn clamp_byte(&mut self) {
        let c = |v: i16| v.clamp(0, 255);
        self.a = c(self.a);
        self.r = c(self.r);
        self.g = c(self.g);
        self.b = c(self.b);
    }

    /// R in the low byte, then G, B, A.
    #[inline]
    fn pack(&self) -> u32 {
        let mut r = self.a as u32 & 0xFFFF;
        r <<= 8;
        r |= self.b as u32 & 0xFFFF;
        r <<= 8;
        r |= self.g as u32 & 0xFFFF;
        r <<= 8;
        r |= self.r as u32 & 0xFFFF;
        r
    }
}

// ---- color endpoints ----

pub(crate) fn decode_color_values(
    output: &mut [u32],
    data: &[u8],
    modes: &[u32],
    n_partitions: i32,
    n_bits_for_color_data: i32,
    decoded: &mut EncodedVector,
) {
    // (how many color values there are)
    let mut n_values = 0i32;
    for &m in modes.iter().take(n_partitions as usize) {
        n_values += (((m >> 2) + 1) << 1) as i32;
    }

    // (from that and the bits there are, the largest range each value can have)
    let mut range_ = 256u32;
    loop {
        range_ -= 1;
        if range_ == 0 {
            break;
        }
        let val = ENCODINGS[range_ as usize];
        if val.get_bit_length(n_values) <= n_bits_for_color_data {
            // (the smallest range with the same encoding)
            loop {
                range_ -= 1;
                if range_ == 0 || !ENCODINGS[range_ as usize].matches_encoding(&val) {
                    break;
                }
            }
            range_ += 1;
            break;
        }
    }

    decoded.clear();
    let mut color_stream = InputBitStream::new(data);
    decode_integer_sequence(decoded, &mut color_stream, range_, n_values);

    // (the values dequantized to 0-255: ASTC spec C.2.13)
    let mut out_idx = 0usize;
    for &val in &decoded.items[..decoded.count] {
        if out_idx as i32 >= n_values {
            break;
        }
        let bitlen = val.num_bits;
        let bitval = val.bit_value;

        let (mut b, mut c, mut d) = (0u32, 0u32, 0u32);
        // (A: the low bit replicated 9 times)
        let a = replicate_bit_to9(bitval & 1);

        match val.encoding {
            IntegerEncoding::JustBits => {
                output[out_idx] = fast_replicate_to8(bitval, bitlen);
                out_idx += 1;
            }
            IntegerEncoding::Trit => {
                d = val.quint_or_trit_value;
                match bitlen {
                    1 => c = 204,
                    2 => {
                        c = 93;
                        let bb = (bitval >> 1) & 1; // B = b000b0bb0
                        b = (bb << 8) | (bb << 4) | (bb << 2) | (bb << 1);
                    }
                    3 => {
                        c = 44;
                        let cb = (bitval >> 1) & 3; // B = cb000cbcb
                        b = (cb << 7) | (cb << 2) | cb;
                    }
                    4 => {
                        c = 22;
                        let dcb = (bitval >> 1) & 7; // B = dcb000dcb
                        b = (dcb << 6) | dcb;
                    }
                    5 => {
                        c = 11;
                        let edcb = (bitval >> 1) & 0xF; // B = edcb000ed
                        b = (edcb << 5) | (edcb >> 2);
                    }
                    6 => {
                        c = 5;
                        let fedcb = (bitval >> 1) & 0x1F; // B = fedcb000f
                        b = (fedcb << 4) | (fedcb >> 4);
                    }
                    _ => {}
                }
            }
            IntegerEncoding::Quint => {
                d = val.quint_or_trit_value;
                match bitlen {
                    1 => c = 113,
                    2 => {
                        c = 54;
                        let bb = (bitval >> 1) & 1; // B = b0000bb00
                        b = (bb << 8) | (bb << 3) | (bb << 2);
                    }
                    3 => {
                        c = 26;
                        let cb = (bitval >> 1) & 3; // B = cb0000cbc
                        b = (cb << 7) | (cb << 1) | (cb >> 1);
                    }
                    4 => {
                        c = 13;
                        let dcb = (bitval >> 1) & 7; // B = dcb0000dc
                        b = (dcb << 6) | (dcb >> 1);
                    }
                    5 => {
                        c = 6;
                        let edcb = (bitval >> 1) & 0xF; // B = edcb0000e
                        b = (edcb << 5) | (edcb >> 3);
                    }
                    _ => {}
                }
            }
        }

        if val.encoding != IntegerEncoding::JustBits {
            let mut t = d.wrapping_mul(c).wrapping_add(b);
            t ^= a;
            t = (a & 0x80) | (t >> 2);
            output[out_idx] = t;
            out_idx += 1;
        }
    }
}

pub(crate) fn unquantize_texel_weight(val: IntegerEncodedValue) -> u32 {
    let bitval = val.bit_value;
    let bitlen = val.num_bits;
    let a = replicate_bit_to7(bitval & 1);
    let (mut b, mut c, mut d) = (0u32, 0u32, 0u32);
    let mut result = 0u32;

    match val.encoding {
        IntegerEncoding::JustBits => result = fast_replicate_to6(bitval, bitlen),
        IntegerEncoding::Trit => {
            d = val.quint_or_trit_value;
            match bitlen {
                0 => {
                    result = match d {
                        0 => 0,
                        1 => 32,
                        _ => 63,
                    }
                }
                1 => c = 50,
                2 => {
                    c = 23;
                    let bb = (bitval >> 1) & 1;
                    b = (bb << 6) | (bb << 2) | bb;
                }
                3 => {
                    c = 11;
                    let cb = (bitval >> 1) & 3;
                    b = (cb << 5) | cb;
                }
                _ => {}
            }
        }
        IntegerEncoding::Quint => {
            d = val.quint_or_trit_value;
            match bitlen {
                0 => {
                    result = match d {
                        0 => 0,
                        1 => 16,
                        2 => 32,
                        3 => 47,
                        _ => 63,
                    }
                }
                1 => c = 28,
                2 => {
                    c = 13;
                    let bb = (bitval >> 1) & 1;
                    b = (bb << 6) | (bb << 1);
                }
                _ => {}
            }
        }
    }

    if val.encoding != IntegerEncoding::JustBits && bitlen > 0 {
        result = d.wrapping_mul(c).wrapping_add(b);
        result ^= a;
        result = (a & 0x20) | (result >> 2);
    }

    // (from 0..63 to 0..64)
    if result > 32 {
        result += 1;
    }
    result
}

/// The weights unquantized and spread from the weight grid over the block (section C.2.18).
fn unquantize_texel_weights(
    output: &mut [[u32; 144]; 2],
    weights: &EncodedVector,
    p: &TexelWeightParams,
    block_width: usize,
    block_height: usize,
    unquantized: &mut [[u32; 144]; 2],
) {
    let mut weight_idx = 0usize;
    let grid_size = (p.width * p.height) as usize;
    let mut k = 0usize;
    while k < weights.count {
        unquantized[0][weight_idx] = unquantize_texel_weight(weights.items[k]);
        if p.dual_plane {
            k += 1;
            // (the C++ reads the next value before it checks for the end: a value past the end is whatever was there)
            unquantized[1][weight_idx] = unquantize_texel_weight(weights.items[k.min(weights.items.len() - 1)]);
            if k == weights.count {
                break;
            }
        }
        weight_idx += 1;
        if weight_idx >= grid_size {
            break;
        }
        k += 1;
    }

    let ds = ((1024 + block_width / 2) / (block_width - 1)) as u32;
    let dt = ((1024 + block_height / 2) / (block_height - 1)) as u32;
    let planes = if p.dual_plane { 2 } else { 1 };
    let pw = p.width;
    for plane in 0..planes {
        let u = &unquantized[plane];
        let at = |idx: u32| if (idx as usize) < grid_size { u[idx as usize] } else { 0 };
        for t in 0..block_height {
            let ct = dt.wrapping_mul(t as u32);
            let gt = (ct.wrapping_mul(p.height.wrapping_sub(1)).wrapping_add(32)) >> 6;
            let jt = gt >> 4;
            let ft = gt & 0x0F;
            for s in 0..block_width {
                let cs = ds.wrapping_mul(s as u32);
                let gs = (cs.wrapping_mul(pw.wrapping_sub(1)).wrapping_add(32)) >> 6;
                let js = gs >> 4;
                let fs = gs & 0xF;
                let w11 = (fs * ft + 8) >> 4;
                let w10 = ft.wrapping_sub(w11);
                let w01 = fs.wrapping_sub(w11);
                let w00 = 16u32.wrapping_sub(fs).wrapping_sub(ft).wrapping_add(w11);
                let v0 = js.wrapping_add(jt.wrapping_mul(pw));
                let p00 = at(v0);
                let p01 = at(v0.wrapping_add(1));
                let p10 = at(v0.wrapping_add(pw));
                let p11 = at(v0.wrapping_add(pw).wrapping_add(1));
                output[plane][t * block_width + s] = p00
                    .wrapping_mul(w00)
                    .wrapping_add(p01.wrapping_mul(w01))
                    .wrapping_add(p10.wrapping_mul(w10))
                    .wrapping_add(p11.wrapping_mul(w11))
                    .wrapping_add(8)
                    >> 4;
            }
        }
    }
}

/// Moves a bit as described in C.2.14.
#[inline]
fn bit_transfer_signed(a: &mut i32, b: &mut i32) {
    *b >>= 1;
    *b |= *a & 0x80;
    *a >>= 1;
    *a &= 0x3F;
    if (*a & 0x20) != 0 {
        *a -= 0x40;
    }
}

/// More precision for blue (C.2.14).
#[inline]
fn blue_contract(a: i32, r: i32, g: i32, b: i32) -> Pixel {
    Pixel::new(a as i16 as i32, ((r + b) >> 1) as i16 as i32, ((g + b) >> 1) as i16 as i32, b as i16 as i32)
}

// ---- partitions (C.2.21) ----

#[inline]
fn hash52(mut p: u32) -> u32 {
    p ^= p >> 15;
    p = p.wrapping_sub(p << 17);
    p = p.wrapping_add(p << 7);
    p = p.wrapping_add(p << 4);
    p ^= p >> 5;
    p = p.wrapping_add(p << 16);
    p ^= p >> 7;
    p ^= p >> 3;
    p ^= p << 6;
    p ^= p >> 17;
    p
}

fn select_partition(mut seed: i32, mut x: i32, mut y: i32, mut z: i32, partition_count: i32, small_block: bool) -> usize {
    if partition_count == 1 {
        return 0;
    }
    if small_block {
        x <<= 1;
        y <<= 1;
        z <<= 1;
    }
    seed += (partition_count - 1) * 1024;

    let rnum = hash52(seed as u32);
    let sq = |v: u32| -> i32 {
        let s = (v & 0xF) as u8;
        s.wrapping_mul(s) as i32
    };
    let mut seed1 = sq(rnum);
    let mut seed2 = sq(rnum >> 4);
    let mut seed3 = sq(rnum >> 8);
    let mut seed4 = sq(rnum >> 12);
    let mut seed5 = sq(rnum >> 16);
    let mut seed6 = sq(rnum >> 20);
    let mut seed7 = sq(rnum >> 24);
    let mut seed8 = sq(rnum >> 28);
    let mut seed9 = sq(rnum >> 18);
    let mut seed10 = sq(rnum >> 22);
    let mut seed11 = sq(rnum >> 26);
    let mut seed12 = sq(rnum.rotate_left(2));

    let (sh1, sh2);
    if (seed & 1) != 0 {
        sh1 = if (seed & 2) != 0 { 4 } else { 5 };
        sh2 = if partition_count == 3 { 6 } else { 5 };
    } else {
        sh1 = if partition_count == 3 { 6 } else { 5 };
        sh2 = if (seed & 2) != 0 { 4 } else { 5 };
    }
    let sh3 = if (seed & 0x10) != 0 { sh1 } else { sh2 };

    seed1 >>= sh1;
    seed2 >>= sh2;
    seed3 >>= sh1;
    seed4 >>= sh2;
    seed5 >>= sh1;
    seed6 >>= sh2;
    seed7 >>= sh1;
    seed8 >>= sh2;
    seed9 >>= sh3;
    seed10 >>= sh3;
    seed11 >>= sh3;
    seed12 >>= sh3;

    // (the C++ adds unsigned values here; only the low 6 bits are kept, so the sums wrap the same way)
    let a = (((seed1 * x + seed2 * y + seed11 * z) as u32).wrapping_add(rnum >> 14) & 0x3F) as i32;
    let b = (((seed3 * x + seed4 * y + seed12 * z) as u32).wrapping_add(rnum >> 10) & 0x3F) as i32;
    let mut c = (((seed5 * x + seed6 * y + seed9 * z) as u32).wrapping_add(rnum >> 6) & 0x3F) as i32;
    let mut d = (((seed7 * x + seed8 * y + seed10 * z) as u32).wrapping_add(rnum >> 2) & 0x3F) as i32;

    if partition_count < 4 {
        d = 0;
    }
    if partition_count < 3 {
        c = 0;
    }

    if a >= b && a >= c && a >= d {
        return 0;
    }
    if b >= c && b >= d {
        return 1;
    }
    if c >= d {
        return 2;
    }
    3
}

#[inline]
fn is_hdr_color_endpoint_mode(cem: u32) -> bool {
    matches!(cem, 2 | 3 | 7 | 11 | 14 | 15)
}

#[inline]
fn sign_extend(value: i32, nbits: i32) -> i32 {
    let sign_bit = 1 << (nbits - 1);
    (value ^ sign_bit) - sign_bit
}

/// (r0, g0, b0, r1, g1, b1)
fn decode_hdr_endpoint_mode7(v0: u32, v1: u32, v2: u32, v3: u32) -> (i32, i32, i32, i32, i32, i32) {
    let modeval = ((v0 & 0xC0) >> 6) | ((v1 & 0x80) >> 5) | ((v2 & 0x80) >> 4);
    let (majcomp, mode);
    if (modeval & 0xC) != 0xC {
        majcomp = modeval >> 2;
        mode = modeval & 3;
    } else if modeval != 0xF {
        majcomp = modeval & 3;
        mode = 4;
    } else {
        majcomp = 0;
        mode = 5;
    }

    let mut red = (v0 & 0x3f) as i32;
    let mut green = (v1 & 0x1f) as i32;
    let mut blue = (v2 & 0x1f) as i32;
    let mut scale = (v3 & 0x1f) as i32;

    let x0 = ((v1 >> 6) & 1) as i32;
    let x1 = ((v1 >> 5) & 1) as i32;
    let x2 = ((v2 >> 6) & 1) as i32;
    let x3 = ((v2 >> 5) & 1) as i32;
    let x4 = ((v3 >> 7) & 1) as i32;
    let x5 = ((v3 >> 6) & 1) as i32;
    let x6 = ((v3 >> 5) & 1) as i32;

    let ohm = 1u32 << mode;
    if (ohm & 0x30) != 0 {
        green |= x0 << 6;
    }
    if (ohm & 0x3A) != 0 {
        green |= x1 << 5;
    }
    if (ohm & 0x30) != 0 {
        blue |= x2 << 6;
    }
    if (ohm & 0x3A) != 0 {
        blue |= x3 << 5;
    }
    if (ohm & 0x3D) != 0 {
        scale |= x6 << 5;
    }
    if (ohm & 0x2D) != 0 {
        scale |= x5 << 6;
    }
    if (ohm & 0x04) != 0 {
        scale |= x4 << 7;
    }
    if (ohm & 0x3B) != 0 {
        red |= x4 << 6;
    }
    if (ohm & 0x04) != 0 {
        red |= x3 << 6;
    }
    if (ohm & 0x10) != 0 {
        red |= x5 << 7;
    }
    if (ohm & 0x0F) != 0 {
        red |= x2 << 7;
    }
    if (ohm & 0x05) != 0 {
        red |= x1 << 8;
    }
    if (ohm & 0x0A) != 0 {
        red |= x0 << 8;
    }
    if (ohm & 0x05) != 0 {
        red |= x0 << 9;
    }
    if (ohm & 0x02) != 0 {
        red |= x6 << 9;
    }
    if (ohm & 0x01) != 0 {
        red |= x3 << 10;
    }
    if (ohm & 0x02) != 0 {
        red |= x5 << 10;
    }

    const SHAMTS: [i32; 6] = [1, 1, 2, 3, 4, 5];
    let shamt = SHAMTS[mode as usize];
    red <<= shamt;
    green <<= shamt;
    blue <<= shamt;
    scale <<= shamt;

    if mode != 5 {
        green = red - green;
        blue = red - blue;
    }

    if majcomp == 1 {
        std::mem::swap(&mut red, &mut green);
    }
    if majcomp == 2 {
        std::mem::swap(&mut red, &mut blue);
    }

    (
        (red - scale).clamp(0, 0xFFF),
        (green - scale).clamp(0, 0xFFF),
        (blue - scale).clamp(0, 0xFFF),
        red.clamp(0, 0xFFF),
        green.clamp(0, 0xFFF),
        blue.clamp(0, 0xFFF),
    )
}

/// (r0, g0, b0, r1, g1, b1)
fn decode_hdr_endpoint_mode11(v0: u32, v1: u32, v2: u32, v3: u32, v4: u32, v5: u32) -> (i32, i32, i32, i32, i32, i32) {
    let majcomp = ((v4 & 0x80) >> 7) | ((v5 & 0x80) >> 6);
    if majcomp == 3 {
        return (
            (v0 << 4) as i32,
            (v2 << 4) as i32,
            ((v4 & 0x7f) << 5) as i32,
            (v1 << 4) as i32,
            (v3 << 4) as i32,
            ((v5 & 0x7f) << 5) as i32,
        );
    }

    let mode = ((v1 & 0x80) >> 7) | ((v2 & 0x80) >> 6) | ((v3 & 0x80) >> 5);
    let mut va = (v0 | ((v1 & 0x40) << 2)) as i32;
    let mut vb0 = (v2 & 0x3f) as i32;
    let mut vb1 = (v3 & 0x3f) as i32;
    let mut vc = (v1 & 0x3f) as i32;
    let mut vd0 = (v4 & 0x7f) as i32;
    let mut vd1 = (v5 & 0x7f) as i32;

    const DBITSTAB: [i32; 8] = [7, 6, 7, 6, 5, 6, 5, 6];
    vd0 = sign_extend(vd0, DBITSTAB[mode as usize]);
    vd1 = sign_extend(vd1, DBITSTAB[mode as usize]);

    let x0 = ((v2 >> 6) & 1) as i32;
    let x1 = ((v3 >> 6) & 1) as i32;
    let x2 = ((v4 >> 6) & 1) as i32;
    let x3 = ((v5 >> 6) & 1) as i32;
    let x4 = ((v4 >> 5) & 1) as i32;
    let x5 = ((v5 >> 5) & 1) as i32;

    let ohm = 1u32 << mode;
    if (ohm & 0xA4) != 0 {
        va |= x0 << 9;
    }
    if (ohm & 0x08) != 0 {
        va |= x2 << 9;
    }
    if (ohm & 0x50) != 0 {
        va |= x4 << 9;
    }
    if (ohm & 0x50) != 0 {
        va |= x5 << 10;
    }
    if (ohm & 0xA0) != 0 {
        va |= x1 << 10;
    }
    if (ohm & 0xC0) != 0 {
        va |= x2 << 11;
    }
    if (ohm & 0x04) != 0 {
        vc |= x1 << 6;
    }
    if (ohm & 0xE8) != 0 {
        vc |= x3 << 6;
    }
    if (ohm & 0x20) != 0 {
        vc |= x2 << 7;
    }
    if (ohm & 0x5B) != 0 {
        vb0 |= x0 << 6;
    }
    if (ohm & 0x5B) != 0 {
        vb1 |= x1 << 6;
    }
    if (ohm & 0x12) != 0 {
        vb0 |= x2 << 7;
    }
    if (ohm & 0x12) != 0 {
        vb1 |= x3 << 7;
    }

    let shamt = ((mode as i32) >> 1) ^ 3;
    va <<= shamt;
    vb0 <<= shamt;
    vb1 <<= shamt;
    vc <<= shamt;
    vd0 <<= shamt;
    vd1 <<= shamt;

    let mut r1 = va.clamp(0, 0xFFF);
    let mut g1 = (va - vb0).clamp(0, 0xFFF);
    let mut b1 = (va - vb1).clamp(0, 0xFFF);
    let mut r0 = (va - vc).clamp(0, 0xFFF);
    let mut g0 = (va - vb0 - vc - vd0).clamp(0, 0xFFF);
    let mut b0 = (va - vb1 - vc - vd1).clamp(0, 0xFFF);

    if majcomp == 1 {
        std::mem::swap(&mut r0, &mut g0);
        std::mem::swap(&mut r1, &mut g1);
    } else if majcomp == 2 {
        std::mem::swap(&mut r0, &mut b0);
        std::mem::swap(&mut r1, &mut b1);
    }
    (r0, g0, b0, r1, g1, b1)
}

/// The two endpoints of one partition (section C.2.14). `at` advances past the values it uses.
fn compute_endpoints(color_values: &[u32; 32], at: &mut usize, color_endpoint_mode: u32) -> (Pixel, Pixel) {
    let v = &color_values[*at..];
    let vi = |i: usize| v[i] as i32;
    match color_endpoint_mode {
        0 => {
            *at += 2;
            (Pixel::new(0xFF, vi(0), vi(0), vi(0)), Pixel::new(0xFF, vi(1), vi(1), vi(1)))
        }
        1 => {
            let l0 = (v[0] >> 2) | (v[1] & 0xC0);
            let l1 = (l0 + (v[1] & 0x3F)).min(0xFF);
            *at += 2;
            (Pixel::new(0xFF, l0 as i32, l0 as i32, l0 as i32), Pixel::new(0xFF, l1 as i32, l1 as i32, l1 as i32))
        }
        4 => {
            *at += 4;
            (Pixel::new(vi(2), vi(0), vi(0), vi(0)), Pixel::new(vi(3), vi(1), vi(1), vi(1)))
        }
        5 => {
            let (mut v0, mut v1, mut v2, mut v3) = (vi(0), vi(1), vi(2), vi(3));
            bit_transfer_signed(&mut v1, &mut v0);
            bit_transfer_signed(&mut v3, &mut v2);
            let mut ep1 = Pixel::new(v2, v0, v0, v0);
            let mut ep2 = Pixel::new(v2 + v3, v0 + v1, v0 + v1, v0 + v1);
            ep1.clamp_byte();
            ep2.clamp_byte();
            *at += 4;
            (ep1, ep2)
        }
        6 => {
            *at += 4;
            (
                Pixel::new(
                    0xFF,
                    (v[0].wrapping_mul(v[3]) >> 8) as i32,
                    (v[1].wrapping_mul(v[3]) >> 8) as i32,
                    (v[2].wrapping_mul(v[3]) >> 8) as i32,
                ),
                Pixel::new(0xFF, vi(0), vi(1), vi(2)),
            )
        }
        8 => {
            *at += 6;
            if v[1] + v[3] + v[5] >= v[0] + v[2] + v[4] {
                (Pixel::new(0xFF, vi(0), vi(2), vi(4)), Pixel::new(0xFF, vi(1), vi(3), vi(5)))
            } else {
                (blue_contract(0xFF, vi(1), vi(3), vi(5)), blue_contract(0xFF, vi(0), vi(2), vi(4)))
            }
        }
        9 => {
            let (mut v0, mut v1, mut v2, mut v3, mut v4, mut v5) = (vi(0), vi(1), vi(2), vi(3), vi(4), vi(5));
            bit_transfer_signed(&mut v1, &mut v0);
            bit_transfer_signed(&mut v3, &mut v2);
            bit_transfer_signed(&mut v5, &mut v4);
            let (mut ep1, mut ep2) = if v1 + v3 + v5 >= 0 {
                (Pixel::new(0xFF, v0, v2, v4), Pixel::new(0xFF, v0 + v1, v2 + v3, v4 + v5))
            } else {
                (blue_contract(0xFF, v0 + v1, v2 + v3, v4 + v5), blue_contract(0xFF, v0, v2, v4))
            };
            ep1.clamp_byte();
            ep2.clamp_byte();
            *at += 6;
            (ep1, ep2)
        }
        10 => {
            *at += 6;
            (
                Pixel::new(
                    vi(4),
                    (v[0].wrapping_mul(v[3]) >> 8) as i32,
                    (v[1].wrapping_mul(v[3]) >> 8) as i32,
                    (v[2].wrapping_mul(v[3]) >> 8) as i32,
                ),
                Pixel::new(vi(5), vi(0), vi(1), vi(2)),
            )
        }
        12 => {
            *at += 8;
            if v[1] + v[3] + v[5] >= v[0] + v[2] + v[4] {
                (Pixel::new(vi(6), vi(0), vi(2), vi(4)), Pixel::new(vi(7), vi(1), vi(3), vi(5)))
            } else {
                (blue_contract(vi(7), vi(1), vi(3), vi(5)), blue_contract(vi(6), vi(0), vi(2), vi(4)))
            }
        }
        13 => {
            let (mut v0, mut v1, mut v2, mut v3) = (vi(0), vi(1), vi(2), vi(3));
            let (mut v4, mut v5, mut v6, mut v7) = (vi(4), vi(5), vi(6), vi(7));
            bit_transfer_signed(&mut v1, &mut v0);
            bit_transfer_signed(&mut v3, &mut v2);
            bit_transfer_signed(&mut v5, &mut v4);
            bit_transfer_signed(&mut v7, &mut v6);
            let (mut ep1, mut ep2) = if v1 + v3 + v5 >= 0 {
                (Pixel::new(v6, v0, v2, v4), Pixel::new(v7 + v6, v0 + v1, v2 + v3, v4 + v5))
            } else {
                (blue_contract(v6 + v7, v0 + v1, v2 + v3, v4 + v5), blue_contract(v6, v0, v2, v4))
            };
            ep1.clamp_byte();
            ep2.clamp_byte();
            *at += 8;
            (ep1, ep2)
        }
        2 => {
            let (y0, y1) = if v[1] >= v[0] {
                (v[0] << 4, v[1] << 4)
            } else {
                ((v[1] << 4).wrapping_add(8), (v[0] << 4).wrapping_sub(8))
            };
            *at += 2;
            (Pixel::new(0x780, y0 as i32, y0 as i32, y0 as i32), Pixel::new(0x780, y1 as i32, y1 as i32, y1 as i32))
        }
        3 => {
            let (y0, d) = if (v[0] & 0x80) != 0 {
                (((v[1] & 0xE0) << 4) | ((v[0] & 0x7F) << 2), (v[1] & 0x1F) << 2)
            } else {
                (((v[1] & 0xF0) << 4) | ((v[0] & 0x7F) << 1), (v[1] & 0x0F) << 1)
            };
            let y1 = (y0 + d).min(0xFFF);
            *at += 2;
            (Pixel::new(0x780, y0 as i32, y0 as i32, y0 as i32), Pixel::new(0x780, y1 as i32, y1 as i32, y1 as i32))
        }
        7 => {
            let (r0, g0, b0, r1, g1, b1) = decode_hdr_endpoint_mode7(v[0], v[1], v[2], v[3]);
            *at += 4;
            (Pixel::new(0x780, r0, g0, b0), Pixel::new(0x780, r1, g1, b1))
        }
        11 => {
            let (r0, g0, b0, r1, g1, b1) = decode_hdr_endpoint_mode11(v[0], v[1], v[2], v[3], v[4], v[5]);
            *at += 6;
            (Pixel::new(0x780, r0, g0, b0), Pixel::new(0x780, r1, g1, b1))
        }
        14 => {
            let (r0, g0, b0, r1, g1, b1) = decode_hdr_endpoint_mode11(v[0], v[1], v[2], v[3], v[4], v[5]);
            *at += 8;
            (Pixel::new(vi(6), r0, g0, b0), Pixel::new(vi(7), r1, g1, b1))
        }
        15 => {
            let (r0, g0, b0, r1, g1, b1) = decode_hdr_endpoint_mode11(v[0], v[1], v[2], v[3], v[4], v[5]);
            let mode = (((v[6] >> 7) & 1) | ((v[7] >> 6) & 2)) as i32;
            let mut a6 = (v[6] & 0x7F) as i32;
            let mut a7 = (v[7] & 0x7F) as i32;
            let (alpha0, alpha1);
            if mode == 3 {
                alpha0 = a6 << 5;
                alpha1 = a7 << 5;
            } else {
                a6 |= (a7 << (mode + 1)) & 0x780;
                a7 &= 0x3F >> mode;
                a7 ^= 0x20 >> mode;
                a7 -= 0x20 >> mode;
                a6 <<= 4 - mode;
                a7 <<= 4 - mode;
                a7 += a6;
                alpha0 = a6;
                alpha1 = a7.clamp(0, 0xFFF);
            }
            *at += 8;
            (Pixel::new(alpha0, r0, g0, b0), Pixel::new(alpha1, r1, g1, b1))
        }
        _ => (Pixel::default(), Pixel::default()),
    }
}

fn fill_void_extent_ldr(strm: &mut InputBitStream, out_buf: &mut [u32], block_width: usize, block_height: usize) {
    // (the extent itself does not matter here: its bits are read past)
    for _ in 0..4 {
        strm.read_bits(13);
    }
    // (the RGBA components, back to 0..255)
    let r = strm.read_bits(16) as u16 as u32;
    let g = strm.read_bits(16) as u16 as u32;
    let b = strm.read_bits(16) as u16 as u32;
    let a = strm.read_bits(16) as u16 as u32;
    let rgba = (r >> 8) | (g & 0xFF00) | (b & 0xFF00) << 8 | (a & 0xFF00) << 16;
    out_buf[..block_width * block_height].fill(rgba);
}

/// An IEEE half as a float (exactly, as `(float)Half` converts).
pub(crate) fn half_to_float(h: u16) -> f32 {
    let sign = ((h & 0x8000) as u32) << 16;
    let e = ((h >> 10) & 0x1F) as u32;
    let m = (h & 0x3FF) as u32;
    match e {
        0 => {
            let v = m as f32 * (1.0 / 16_777_216.0);
            if sign != 0 {
                -v
            } else {
                v
            }
        }
        31 => f32::from_bits(sign | 0x7F80_0000 | (m << 13)),
        _ => f32::from_bits(sign | ((e + 112) << 23) | (m << 13)),
    }
}

fn half_to_clamped_byte(half_bits: u16) -> u16 {
    let clamped = half_to_float(half_bits).clamp(0.0, 1.0);
    (clamped * 255.0 + 0.5) as u16
}

fn fill_error(out_buf: &mut [u32], block_width: usize, block_height: usize) {
    out_buf[..block_width * block_height].fill(0);
}

/// Per-thread working memory of the block decoder.
struct Scratch {
    colors: EncodedVector,
    weights: EncodedVector,
    weights_out: [[u32; 144]; 2],
    unquantized: [[u32; 144]; 2],
    block: [u32; 144],
}

impl Scratch {
    fn new() -> Box<Scratch> {
        Box::new(Scratch {
            colors: EncodedVector::new(),
            weights: EncodedVector::new(),
            weights_out: [[0; 144]; 2],
            unquantized: [[0; 144]; 2],
            block: [0; 144],
        })
    }
}

fn decompress_block(in_buf: &[u8], block_width: usize, block_height: usize, scratch: &mut Scratch) {
    let out_buf = &mut scratch.block;
    let mut strm = InputBitStream::new(in_buf);
    let weight_params = decode_block_info(&mut strm);

    if weight_params.error {
        fill_error(out_buf, block_width, block_height);
        return;
    }
    if weight_params.void_extent_ldr {
        fill_void_extent_ldr(&mut strm, out_buf, block_width, block_height);
        return;
    }
    if weight_params.void_extent_hdr
        || weight_params.width as usize > block_width
        || weight_params.height as usize > block_height
    {
        fill_error(out_buf, block_width, block_height);
        return;
    }

    // (the number of partitions)
    let n_partitions = strm.read_bits(2) as i32 + 1;
    if n_partitions == 4 && weight_params.dual_plane {
        fill_error(out_buf, block_width, block_height);
        return;
    }

    // (partitions, the partition index and the color endpoint modes)
    let partition_index;
    let mut color_endpoint_mode = [0u32; 4];
    let mut color_endpoint_data = [0u8; 16];
    let mut color_bits_written = 0usize;

    let mut base_cem = 0u32;
    if n_partitions == 1 {
        color_endpoint_mode[0] = strm.read_bits(4);
        partition_index = 0;
    } else {
        partition_index = strm.read_bits(10);
        base_cem = strm.read_bits(6);
    }
    let base_mode = base_cem & 3;

    // (what is left is color endpoint data...)
    let n_weight_bits = weight_params.get_packed_bit_size();
    let mut remaining_bits = 128 - n_weight_bits - strm.bits_read();

    // (...less the extra CEM bits before the weights...)
    let mut extra_cem_bits = 0;
    if base_mode != 0 {
        extra_cem_bits = match n_partitions {
            2 => 2,
            3 => 5,
            4 => 8,
            _ => 0,
        };
    }
    remaining_bits -= extra_cem_bits;

    // (...and the plane selector of a dual plane block)
    let plane_selector_bits = if weight_params.dual_plane { 2 } else { 0 };
    remaining_bits -= plane_selector_bits;

    // (the color data)
    let color_data_bits = remaining_bits;
    while remaining_bits > 0 {
        let nb = remaining_bits.min(8);
        let b = strm.read_bits(nb);
        // (OutputBitStream over 16 bytes: at most 128 bits written)
        for i in 0..nb as usize {
            if color_bits_written >= 128 {
                break;
            }
            let mask = 1u8 << (color_bits_written & 7);
            color_endpoint_data[color_bits_written >> 3] &= !mask;
            if (b >> i) & 1 != 0 {
                color_endpoint_data[color_bits_written >> 3] |= mask;
            }
            color_bits_written += 1;
        }
        remaining_bits -= 8;
    }

    // (the plane selector)
    let plane_idx = strm.read_bits(plane_selector_bits);

    // (the rest of the CEM)
    if base_mode != 0 {
        let extra_cem = strm.read_bits(extra_cem_bits);
        let mut cem = (extra_cem << 6) | base_cem;
        cem >>= 2;
        let mut c = [false; 4];
        for ci in c.iter_mut().take(n_partitions as usize) {
            *ci = (cem & 1) != 0;
            cem >>= 1;
        }
        let mut m = [0u8; 4];
        for mi in m.iter_mut().take(n_partitions as usize) {
            *mi = (cem & 3) as u8;
            cem >>= 2;
        }
        for i in 0..n_partitions as usize {
            color_endpoint_mode[i] = base_mode;
            if !c[i] {
                color_endpoint_mode[i] = color_endpoint_mode[i].wrapping_sub(1);
            }
            color_endpoint_mode[i] <<= 2;
            color_endpoint_mode[i] |= m[i] as u32;
        }
    } else if n_partitions > 1 {
        let cem = base_cem >> 2;
        for m in color_endpoint_mode.iter_mut().take(n_partitions as usize) {
            *m = cem;
        }
    }

    // (the color values, then the endpoints)
    let mut color_values = [0u32; 32];
    if color_data_bits < 0 {
        fill_error(out_buf, block_width, block_height);
        return;
    }
    decode_color_values(&mut color_values, &color_endpoint_data, &color_endpoint_mode, n_partitions, color_data_bits, &mut scratch.colors);

    let mut endpoints = [Pixel::default(); 8];
    let mut at = 0usize;
    for i in 0..n_partitions as usize {
        if at + 8 > color_values.len() && color_endpoint_mode[i] >= 12 {
            fill_error(out_buf, block_width, block_height);
            return;
        }
        let (e1, e2) = compute_endpoints(&color_values, &mut at, color_endpoint_mode[i]);
        endpoints[2 * i] = e1;
        endpoints[2 * i + 1] = e2;
    }

    // (the texel weights: the block's bits reversed, the weights read from what were its top bits)
    let mut texel_weight_data = [0u8; 16];
    texel_weight_data.copy_from_slice(&in_buf[..16]);
    texel_weight_data.reverse();
    for b in texel_weight_data.iter_mut() {
        *b = b.reverse_bits();
    }

    // (the bits above the weights cleared)
    let packed = weight_params.get_packed_bit_size();
    let clear_byte_start = (packed >> 3) + 1;
    if clear_byte_start > 0 && clear_byte_start <= 16 {
        texel_weight_data[(clear_byte_start - 1) as usize] &= ((1i32 << (packed % 8)) - 1) as u8;
        texel_weight_data[clear_byte_start as usize..].fill(0);
    }

    scratch.weights.clear();
    let mut weight_stream = InputBitStream::new(&texel_weight_data);
    decode_integer_sequence(&mut scratch.weights, &mut weight_stream, weight_params.max_weight, weight_params.get_num_weight_values());

    unquantize_texel_weights(
        &mut scratch.weights_out,
        &scratch.weights,
        &weight_params,
        block_width,
        block_height,
        &mut scratch.unquantized,
    );
    let weights = &scratch.weights_out;
    let out_buf = &mut scratch.block;

    // (endpoints and weights: the texels)
    let small = block_height * block_width < 32;
    for j in 0..block_height {
        for i in 0..block_width {
            let partition = select_partition(partition_index as i32, i as i32, j as i32, 0, n_partitions, small);
            let mut p = Pixel::default();
            let cem = color_endpoint_mode[partition];
            for c in 0..4 {
                let mut c0 = endpoints[2 * partition].component(c) as u32;
                let mut c1 = endpoints[2 * partition + 1].component(c) as u32;
                let plane = if weight_params.dual_plane && (plane_idx.wrapping_add(1) & 3) == c as u32 { 1 } else { 0 };
                let weight = weights[plane][j * block_width + i];

                let is_hdr = is_hdr_color_endpoint_mode(cem) && !(cem == 14 && c == 0);
                if is_hdr {
                    c0 <<= 4;
                    c1 <<= 4;
                    let cc = c0
                        .wrapping_mul(64u32.wrapping_sub(weight))
                        .wrapping_add(c1.wrapping_mul(weight))
                        .wrapping_add(32)
                        / 64;
                    let e = (cc & 0xF800) >> 11;
                    let m = cc & 0x7FF;
                    let mt = if m < 512 {
                        3 * m
                    } else if m >= 1536 {
                        5 * m - 2048
                    } else {
                        4 * m - 512
                    };
                    let cf = (e << 10) + (mt >> 3);
                    let half_bits = if cf >= 0x7C00 { 0x7BFF } else { cf as u16 };
                    p.set_component(c, half_to_clamped_byte(half_bits) as i32);
                } else {
                    c0 = replicate_byte_to16(c0);
                    c1 = replicate_byte_to16(c1);
                    let cc = c0.wrapping_mul(64u32.wrapping_sub(weight)).wrapping_add(c1.wrapping_mul(weight)).wrapping_add(32) / 64;
                    if cc == 65535 {
                        p.set_component(c, 255);
                    } else {
                        p.set_component(c, (255.0 * (cc as f64 / 65536.0) + 0.5) as u16 as i32);
                    }
                }
            }
            out_buf[j * block_width + i] = p.pack();
        }
    }
}

/// An ASTC image (blocks in rows, 16 bytes each) decoded to RGBA8, width * height * 4 bytes. Rows of blocks are decoded on
/// every core. NotSupported for a block size outside 4x4..12x12, InvalidData for a size or data the image cannot have.
pub fn decompress(data: &[u8], width: i32, height: i32, block_width: i32, block_height: i32) -> anyhow::Result<Vec<u8>> {
    if !(4..=12).contains(&block_width) || !(4..=12).contains(&block_height) {
        return Err(not_supported(format!("ASTC block {block_width}x{block_height}")));
    }
    image_limits::check(width, height)?;
    let (w, h, bw, bh) = (width as usize, height as usize, block_width as usize, block_height as usize);
    let rows = h.div_ceil(bh);
    let cols = w.div_ceil(bw);
    if (data.len() as i64) < (rows * cols * 16) as i64 {
        return Err(invalid_data("ASTC data is shorter than the image"));
    }
    let mut output = vec![0u8; w * h * 4];
    parallel::for_each_chunk(&mut output, w * 4 * bh, Scratch::new, |scratch, y_index, out| {
        let y = y_index * bh;
        let decomp_height = bh.min(h - y);
        for x_index in 0..cols {
            let block_index = y_index * cols + x_index;
            let x = x_index * bw;
            decompress_block(&data[block_index * 16..block_index * 16 + 16], bw, bh, scratch);
            let decomp_width = bw.min(w - x);
            for row in 0..decomp_height {
                let into = &mut out[(row * w + x) * 4..(row * w + x + decomp_width) * 4];
                for (o, t) in into.chunks_exact_mut(4).zip(&scratch.block[row * bw..row * bw + decomp_width]) {
                    o.copy_from_slice(&t.to_le_bytes());
                }
            }
        }
        Ok(())
    })?;
    Ok(output)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::error::{is, ErrorKind};

    fn void_extent(r: u16, g: u16, b: u16, a: u16) -> [u8; 16] {
        // (block mode 0x1FC with bits 10 and 11 set, the extent all ones, then the colour as 16-bit values)
        let mut v: u128 = 0x1FC | 1 << 10 | 1 << 11;
        v |= ((1u128 << 52) - 1) << 12;
        v |= (r as u128) << 64 | (g as u128) << 80 | (b as u128) << 96 | (a as u128) << 112;
        v.to_le_bytes()
    }

    #[test]
    fn encodings_and_replication() {
        assert_eq!((ENCODINGS[1].encoding, ENCODINGS[1].num_bits), (IntegerEncoding::JustBits, 1));
        assert_eq!((ENCODINGS[2].encoding, ENCODINGS[2].num_bits), (IntegerEncoding::Trit, 0));
        assert_eq!((ENCODINGS[4].encoding, ENCODINGS[4].num_bits), (IntegerEncoding::Quint, 0));
        assert_eq!((ENCODINGS[11].encoding, ENCODINGS[11].num_bits), (IntegerEncoding::Trit, 2));
        assert_eq!((ENCODINGS[255].encoding, ENCODINGS[255].num_bits), (IntegerEncoding::JustBits, 8));
        assert_eq!((ENCODINGS[254].encoding, ENCODINGS[254].num_bits), (IntegerEncoding::Trit, 6));
        assert_eq!(replicate(0b101, 3, 8), 0b1011_0110);
        assert_eq!(fast_replicate_to6(1, 1), 63);
        assert_eq!(ENCODINGS[11].get_bit_length(10), 2 * 10 + 16);
        let mut s = InputBitStream::new(&[0xAB]);
        assert_eq!(s.read_bits(4), 0xB);
        assert_eq!(s.read_bits(8), 0xA, "past the end: zeros");
        assert_eq!(s.bits_read(), 8);
    }

    #[test]
    fn void_extent_and_errors() {
        let mut data = Vec::new();
        data.extend_from_slice(&void_extent(0x1200, 0x3400, 0x5600, 0xFF00));
        data.extend_from_slice(&[0u8; 16]); // (block mode 0: reserved, an error block: transparent black)
        let out = decompress(&data, 10, 4, 5, 4).unwrap();
        assert_eq!(out.len(), 10 * 4 * 4);
        assert_eq!(&out[..4], &[0x12, 0x34, 0x56, 0xFF]);
        assert_eq!(&out[(3 * 10 + 4) * 4..(3 * 10 + 5) * 4], &[0x12, 0x34, 0x56, 0xFF]);
        assert_eq!(&out[5 * 4..6 * 4], &[0, 0, 0, 0]);
        assert!(is(&decompress(&data, 10, 4, 3, 4).unwrap_err(), ErrorKind::NotSupported));
        assert!(is(&decompress(&data, 10, 5, 5, 4).unwrap_err(), ErrorKind::InvalidData));
        assert!(is(&decompress(&data, 0, 5, 5, 4).unwrap_err(), ErrorKind::InvalidData));
    }

    #[test]
    fn partitions_are_stable() {
        // (one partition: always 0; more: a few texels' choices pinned by the hash, and every choice below the count)
        for i in 0..8 {
            assert_eq!(select_partition(123, i, i, 0, 1, true), 0);
        }
        for seed in 0..64 {
            for y in 0..12 {
                for x in 0..12 {
                    assert!(select_partition(seed, x, y, 0, 3, false) < 3);
                    assert!(select_partition(seed, x, y, 0, 2, true) < 2);
                }
            }
        }
        assert_eq!(hash52(0), 0);
        assert_eq!(hash52(1), hash52(1));
    }
}
