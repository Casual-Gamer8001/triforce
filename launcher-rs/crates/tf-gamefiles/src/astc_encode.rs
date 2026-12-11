//! Ports `launcher/Core/GameFiles/AstcEncode.cs`.
//!
//! (Triforce, 11-29) ASTC block encoding (2D, LDR, one partition, one weight plane), for recolouring the game's textures: a
//! texture is decoded with [`astc::decompress`], recoloured, and the blocks whose texels changed are encoded again here. A
//! block gets direct endpoints, CEM 8 (RGB) when every alpha in it is 255 and CEM 12 (RGBA) otherwise; a block of one
//! colour is a void extent. The block modes, the trit and quint packing and the unquantised endpoint and weight values are
//! all taken from the decoder's own code in astc.rs (its block mode decoding, its trit/quint decoding enumerated
//! backwards, its unquantisation), and the error of a fit is worked out with the decoder's own integer arithmetic, so what
//! is written here decodes there as it was fitted.
//!
//! Per block: the principal axis of the texels gives the starting endpoints. Every legal weight grid and weight range for
//! the footprint is scored quickly (grid weights fitted by least squares through the decoder's bilinear infill, endpoints
//! rounded to the colour range the remaining bits leave), and the best few are refined over a few rounds: weights by
//! projection onto the actual unquantised endpoints, grid weights moved a level at a time while that lowers the error,
//! endpoints by least squares on the decoded weights, then moved a level at a time the same way. The best fit wins.
//!
//! [`astc::decompress`]: crate::astc::decompress

use std::cell::RefCell;
use std::collections::{HashMap, HashSet};
use std::sync::{Arc, LazyLock, Mutex, OnceLock};

use crate::astc::{self, EncodedVector, InputBitStream, IntegerEncodedValue, IntegerEncoding, ENCODINGS};
use crate::error::{argument, err, not_supported, ErrorKind, GameFilesError};
use crate::{dotnet_sort, image_limits, parallel};

/// How many of the quickly scored block modes are refined fully.
const CANDIDATES: usize = 8;

/// Refinement rounds per candidate.
const ROUNDS: usize = 4;

// ---- bits ----

/// Writes the low n bits of val at bit pos (bits counted from the low bit of the first byte upward).
fn put_bits(buf: &mut [u8], mut pos: usize, val: u32, n: i32) {
    for i in 0..n {
        let mask = 1u8 << (pos & 7);
        if ((val >> i) & 1) != 0 {
            buf[pos >> 3] |= mask;
        } else {
            buf[pos >> 3] &= !mask;
        }
        pos += 1;
    }
}

// ---- bounded integer sequences ----

/// The packing table, by running the decoder's own trit or quint block decoding over every packed value (with no plain
/// bits, the packed bits are read in order). Where several packed values give the same digits the smallest is kept, which
/// is the one whose top bits are zero when the last digits are zero padding (a short last group drops those bits).
fn make_pack(trits: bool) -> Result<Vec<u8>, GameFilesError> {
    let digits = if trits { 5 } else { 3 };
    let count = if trits { 243 } else { 125 };
    let mut pack = vec![0u8; count];
    let mut seen = vec![false; count];
    let mut vec = EncodedVector::new();
    for packed in (0..if trits { 256 } else { 128 }).rev() {
        let one = [packed as u8];
        vec.clear();
        let mut s = InputBitStream::new(&one);
        if trits {
            astc::decode_trit_block(&mut s, &mut vec, 0);
        } else {
            astc::decode_quint_block(&mut s, &mut vec, 0);
        }
        let base = if trits { 3 } else { 5 };
        let mut idx = 0usize;
        for i in (0..digits).rev() {
            idx = idx * base + vec.items[i].quint_or_trit_value as usize;
        }
        pack[idx] = packed as u8;
        seen[idx] = true;
    }
    if seen.contains(&false) {
        return Err(GameFilesError::new(
            ErrorKind::InvalidOperation,
            format!("ASTC {} packing does not cover every value", if trits { "trit" } else { "quint" }),
        ));
    }
    Ok(pack)
}

/// Five trits (t0 + 3 t1 + 9 t2 + 27 t3 + 81 t4) to the 8 packed bits the decoder reads back as them.
static TRIT_PACK: LazyLock<Result<Vec<u8>, GameFilesError>> = LazyLock::new(|| make_pack(true));

/// Three quints (q0 + 5 q1 + 25 q2) to the 7 packed bits the decoder reads back as them.
static QUINT_PACK: LazyLock<Result<Vec<u8>, GameFilesError>> = LazyLock::new(|| make_pack(false));

fn kept<T>(r: &'static Result<T, GameFilesError>) -> anyhow::Result<&'static T> {
    r.as_ref().map_err(|e| anyhow::Error::new(e.clone()))
}

/// The values (each below the encoding's number of levels) written from bit pos as the decoder's
/// DecodeIntegerSequence reads them; returns the bit after the last one written.
fn write_ise(buf: &mut [u8], pos: usize, values: &[i32], enc: IntegerEncodedValue) -> anyhow::Result<usize> {
    let n = enc.num_bits;
    let mask = (1i32 << n) - 1;
    let total = enc.get_bit_length(values.len() as i32) as usize;
    let mut tmp = [0u8; 64];
    let mut m = [0i32; 5];
    let mut d = [0i32; 5];
    let mut p = 0usize;
    let nu = n as usize;
    match enc.encoding {
        IntegerEncoding::JustBits => {
            for &v in values {
                put_bits(&mut tmp, p, v as u32, n);
                p += nu;
            }
        }
        IntegerEncoding::Trit => {
            let pack = kept(&*TRIT_PACK)?;
            for g in (0..values.len()).step_by(5) {
                for i in 0..5 {
                    let v = if g + i < values.len() { values[g + i] } else { 0 };
                    m[i] = v & mask;
                    d[i] = v >> n;
                }
                let t = pack[(d[0] + 3 * d[1] + 9 * d[2] + 27 * d[3] + 81 * d[4]) as usize] as u32;
                put_bits(&mut tmp, p, m[0] as u32, n);
                p += nu;
                put_bits(&mut tmp, p, t & 3, 2);
                p += 2;
                put_bits(&mut tmp, p, m[1] as u32, n);
                p += nu;
                put_bits(&mut tmp, p, (t >> 2) & 3, 2);
                p += 2;
                put_bits(&mut tmp, p, m[2] as u32, n);
                p += nu;
                put_bits(&mut tmp, p, (t >> 4) & 1, 1);
                p += 1;
                put_bits(&mut tmp, p, m[3] as u32, n);
                p += nu;
                put_bits(&mut tmp, p, (t >> 5) & 3, 2);
                p += 2;
                put_bits(&mut tmp, p, m[4] as u32, n);
                p += nu;
                put_bits(&mut tmp, p, (t >> 7) & 1, 1);
                p += 1;
            }
        }
        IntegerEncoding::Quint => {
            let pack = kept(&*QUINT_PACK)?;
            for g in (0..values.len()).step_by(3) {
                for i in 0..3 {
                    let v = if g + i < values.len() { values[g + i] } else { 0 };
                    m[i] = v & mask;
                    d[i] = v >> n;
                }
                let q = pack[(d[0] + 5 * d[1] + 25 * d[2]) as usize] as u32;
                put_bits(&mut tmp, p, m[0] as u32, n);
                p += nu;
                put_bits(&mut tmp, p, q & 7, 3);
                p += 3;
                put_bits(&mut tmp, p, m[1] as u32, n);
                p += nu;
                put_bits(&mut tmp, p, (q >> 3) & 3, 2);
                p += 2;
                put_bits(&mut tmp, p, m[2] as u32, n);
                p += nu;
                put_bits(&mut tmp, p, (q >> 5) & 3, 2);
                p += 2;
            }
        }
    }
    // (a short last group is cut to the sequence's length, as the spec counts it)
    for i in 0..total {
        put_bits(buf, pos + i, ((tmp[i >> 3] >> (i & 7)) & 1) as u32, 1);
    }
    Ok(pos + total)
}

/// The number of levels an encoding has (2^n, 3 * 2^n or 5 * 2^n).
fn levels(enc: &IntegerEncodedValue) -> i32 {
    match enc.encoding {
        IntegerEncoding::Trit => 3 << enc.num_bits,
        IntegerEncoding::Quint => 5 << enc.num_bits,
        IntegerEncoding::JustBits => 1 << enc.num_bits,
    }
}

// ---- quantisation ----

/// One quantisation range: its codes, what each unquantises to, and the way back.
struct Quant {
    enc: IntegerEncodedValue,
    levels: i32,
    /// Code to unquantised value.
    unq: Vec<i32>,
    /// The codes in order of their unquantised values.
    sorted: Vec<i32>,
    /// Code to its place in `sorted`.
    rank: Vec<i32>,
    /// A value (0 to the top) to the code that unquantises nearest it.
    nearest: Vec<i32>,
}

impl Quant {
    fn new(enc: IntegerEncodedValue, unq: Vec<i32>, top: i32) -> Quant {
        let levels = unq.len() as i32;
        let mut sorted: Vec<i32> = (0..levels).collect();
        sorted.sort_by_key(|&c| (unq[c as usize], c));
        let mut rank = vec![0i32; levels as usize];
        for (i, &c) in sorted.iter().enumerate() {
            rank[c as usize] = i as i32;
        }
        let mut nearest = vec![0i32; top as usize + 1];
        for (v, n) in nearest.iter_mut().enumerate() {
            let v = v as i32;
            let mut best = 0usize;
            for c in 1..levels as usize {
                if (unq[c] - v).abs() < (unq[best] - v).abs() {
                    best = c;
                }
            }
            *n = best as i32;
        }
        Quant { enc, levels, unq, sorted, rank, nearest }
    }
}

/// The weight ranges a block mode can name (by its largest weight), each with the decoder's unquantised weights.
fn make_weight_quants() -> Result<Vec<Option<Quant>>, GameFilesError> {
    let mut d: Vec<Option<Quant>> = (0..32).map(|_| None).collect();
    for max in [1u32, 2, 3, 4, 5, 7, 9, 11, 15, 19, 23, 31] {
        let enc = ENCODINGS[max as usize];
        if levels(&enc) != max as i32 + 1 {
            return Err(GameFilesError::new(ErrorKind::InvalidOperation, format!("ASTC weight range {max} has no exact encoding")));
        }
        let unq = (0..=max as i32)
            .map(|v| {
                astc::unquantize_texel_weight(IntegerEncodedValue {
                    encoding: enc.encoding,
                    num_bits: enc.num_bits,
                    bit_value: (v & ((1 << enc.num_bits) - 1)) as u32,
                    quint_or_trit_value: (v >> enc.num_bits) as u32,
                }) as i32
            })
            .collect();
        d[max as usize] = Some(Quant::new(enc, unq, 64));
    }
    Ok(d)
}

static WEIGHT_QUANTS: LazyLock<Result<Vec<Option<Quant>>, GameFilesError>> = LazyLock::new(make_weight_quants);

static COLOUR_QUANTS: LazyLock<Mutex<HashMap<i32, Arc<Quant>>>> = LazyLock::new(|| Mutex::new(HashMap::new()));

/// The colour range of that many levels, its unquantised values found by encoding each code (all the block's endpoint
/// values set to it) and running the decoder's DecodeColorValues on it, with the bits that chose this range.
fn colour_quant(levels_: i32, cem: u32, n_values: usize, colour_bits: i32) -> anyhow::Result<Arc<Quant>> {
    let mut cache = COLOUR_QUANTS.lock().unwrap_or_else(|p| p.into_inner());
    if let Some(q) = cache.get(&levels_) {
        return Ok(q.clone());
    }
    let enc = ENCODINGS[(levels_ - 1) as usize];
    let mut unq = vec![0i32; levels_ as usize];
    let mut data = [0u8; 16];
    let mut output = [0u32; 32];
    let mut vec = EncodedVector::new();
    for (v, u) in unq.iter_mut().enumerate() {
        let values = vec![v as i32; n_values];
        data.fill(0);
        write_ise(&mut data, 0, &values, enc)?;
        astc::decode_color_values(&mut output, &data, &[cem], 1, colour_bits, &mut vec);
        if output[1..n_values].iter().any(|&o| o != output[0]) {
            return Err(err(ErrorKind::InvalidOperation, "ASTC colour value packing does not read back"));
        }
        *u = output[0] as i32;
    }
    let q = Arc::new(Quant::new(enc, unq, 255));
    cache.insert(levels_, q.clone());
    Ok(q)
}

/// The number of levels the decoder gives n_values endpoint values in that many bits (DecodeColorValues' search: the
/// largest range that fits), or 0.
fn colour_levels(n_values: i32, bits: i32) -> i32 {
    let mut range = 256i32;
    loop {
        range -= 1;
        if range <= 0 {
            break;
        }
        let val = ENCODINGS[range as usize];
        if val.get_bit_length(n_values) <= bits {
            loop {
                range -= 1;
                if range <= 0 || !ENCODINGS[range as usize].matches_encoding(&val) {
                    break;
                }
            }
            range += 1;
            break;
        }
    }
    if range <= 0 {
        return 0;
    }
    let l = levels(&ENCODINGS[range as usize]);
    if l - 1 == range {
        l
    } else {
        0
    }
}

// ---- footprints ----

/// A weight grid on a footprint: the decoder's bilinear infill per texel, and its least squares inverse.
struct Grid {
    count: usize,
    index: usize,
    /// Per texel, four grid points and their weights out of 16 (a point past the grid has weight 0).
    idx: Vec<i32>,
    fac: Vec<i32>,
    /// The grid is the footprint itself, one weight per texel.
    identity: bool,
    /// count x texels: the grid weights whose infill is nearest (least squares) a set of texel weights.
    fit: Vec<f64>,
    /// Per grid point, the texels its weight reaches.
    touch: Vec<Vec<usize>>,
}

/// One usable block mode: its 11 bits, grid, weight range and the colour range that leaves.
struct Mode {
    bits: u32,
    grid: usize,
    weights: &'static Quant,
    colours: Arc<Quant>,
    weight_bits: i32,
}

struct Footprint {
    grids: Vec<Grid>,
    rgb: Vec<Mode>,
    rgba: Vec<Mode>,
}

type FootprintCell = OnceLock<Result<Footprint, GameFilesError>>;

static FOOTPRINTS: [[FootprintCell; 9]; 9] = {
    #[allow(clippy::declare_interior_mutable_const)]
    const CELL: FootprintCell = OnceLock::new();
    #[allow(clippy::declare_interior_mutable_const)]
    const ROW: [FootprintCell; 9] = [CELL; 9];
    [ROW; 9]
};

fn get_footprint(bw: i32, bh: i32) -> anyhow::Result<&'static Footprint> {
    let cell = &FOOTPRINTS[(bw - 4) as usize][(bh - 4) as usize];
    cell.get_or_init(|| make_footprint(bw, bh).map_err(|e| match e.downcast::<GameFilesError>() {
        Ok(g) => g,
        Err(e) => GameFilesError::new(ErrorKind::InvalidOperation, e.to_string()),
    }))
    .as_ref()
    .map_err(|e| anyhow::Error::new(e.clone()))
}

/// Every block mode the decoder accepts for this footprint that is single plane and within the spec's limits (at most 64
/// weights, 24 to 96 weight bits, a colour range of at least 6 levels), found by running all 2048 mode values through the
/// decoder's own block mode decoding.
fn make_footprint(bw: i32, bh: i32) -> anyhow::Result<Footprint> {
    let weight_quants = kept(&*WEIGHT_QUANTS)?;
    let mut grids: Vec<Grid> = Vec::new();
    let mut grid_at: HashMap<(u32, u32), usize> = HashMap::new();
    let mut seen = HashSet::new();
    let mut rgb = Vec::new();
    let mut rgba = Vec::new();
    for m in 0u32..2048 {
        let mut bits = [0u8; 16];
        bits[0] = m as u8;
        bits[1] = (m >> 8) as u8;
        let mut s = InputBitStream::new(&bits);
        let p = astc::decode_block_info(&mut s);
        if p.error || p.void_extent_ldr || p.void_extent_hdr || p.dual_plane || p.width > bw as u32 || p.height > bh as u32 {
            continue;
        }
        let weight_bits = p.get_packed_bit_size();
        if p.width * p.height > 64 || !(24..=96).contains(&weight_bits) || !seen.insert((p.width, p.height, p.max_weight)) {
            continue;
        }
        let grid = match grid_at.get(&(p.width, p.height)) {
            Some(&g) => g,
            None => {
                let mut g = make_grid(bw as usize, bh as usize, p.width as usize, p.height as usize);
                g.index = grids.len();
                grid_at.insert((p.width, p.height), g.index);
                grids.push(g);
                grids.len() - 1
            }
        };
        let colour_bits = 128 - 17 - weight_bits;
        for cem in [8u32, 12] {
            let n_values = if cem == 8 { 6 } else { 8 };
            let l = colour_levels(n_values, colour_bits);
            if l < 6 {
                continue;
            }
            let weights = weight_quants[p.max_weight as usize]
                .as_ref()
                .ok_or_else(|| err(ErrorKind::KeyNotFound, format!("The given key '{}' was not present in the dictionary.", p.max_weight)))?;
            let mode = Mode {
                bits: m,
                grid,
                weights,
                colours: colour_quant(l, cem, n_values as usize, colour_bits)?,
                weight_bits,
            };
            if cem == 8 {
                rgb.push(mode);
            } else {
                rgba.push(mode);
            }
        }
    }
    Ok(Footprint { grids, rgb, rgba })
}

/// The decoder's weight infill (UnquantizeTexelWeights) for a grid on a footprint, and its inverse.
fn make_grid(bw: usize, bh: usize, gw: usize, gh: usize) -> Grid {
    let t_count = bw * bh;
    let count = gw * gh;
    let mut idx = vec![0i32; t_count * 4];
    let mut fac = vec![0i32; t_count * 4];
    let ds = ((1024 + bw / 2) / (bw - 1)) as u32;
    let dt = ((1024 + bh / 2) / (bh - 1)) as u32;
    for t in 0..bh {
        for s in 0..bw {
            let cs = ds * s as u32;
            let ct = dt * t as u32;
            let gs = (cs * (gw as u32 - 1) + 32) >> 6;
            let gt = (ct * (gh as u32 - 1) + 32) >> 6;
            let js = gs >> 4;
            let fs = gs & 0xF;
            let jt = gt >> 4;
            let ft = gt & 0xF;
            let w11 = (fs * ft + 8) >> 4;
            let w10 = ft.wrapping_sub(w11);
            let w01 = fs.wrapping_sub(w11);
            let w00 = 16u32.wrapping_sub(fs).wrapping_sub(ft).wrapping_add(w11);
            let v0 = js + jt * gw as u32;
            let at = (t * bw + s) * 4;
            for k in 0..4 {
                let dx = if k == 1 || k == 3 { 1 } else { 0 };
                let dy = if k >= 2 { gw as u32 } else { 0 };
                let i = v0 + dx + dy;
                let f = match k {
                    0 => w00,
                    1 => w01,
                    2 => w10,
                    _ => w11,
                };
                // (the decoder reads a point past the grid as 0)
                let inside = i < count as u32;
                idx[at + k] = if inside { i as i32 } else { 0 };
                fac[at + k] = if inside { f as i32 } else { 0 };
            }
        }
    }

    let mut identity = gw == bw && gh == bh;
    for t in 0..t_count {
        if !identity {
            break;
        }
        if idx[t * 4] != t as i32 || fac[t * 4] != 16 {
            identity = false;
        }
    }

    let mut touch: Vec<Vec<usize>> = vec![Vec::new(); count];
    for t in 0..t_count {
        for k in 0..4 {
            let g = idx[t * 4 + k] as usize;
            if fac[t * 4 + k] > 0 && !touch[g].contains(&t) {
                touch[g].push(t);
            }
        }
    }

    let mut fit = Vec::new();
    if !identity {
        // (A: texels x grid points, the infill as fractions; Fit = (A'A + small)^-1 A')
        let n = count;
        let mut a = vec![0f64; t_count * n];
        for t in 0..t_count {
            for k in 0..4 {
                a[t * n + idx[t * 4 + k] as usize] += fac[t * 4 + k] as f64 / 16.0;
            }
        }
        let mut mtm = vec![0f64; n * 2 * n];
        for i in 0..n {
            for j in 0..n {
                let mut sum = 0f64;
                for t in 0..t_count {
                    sum += a[t * n + i] * a[t * n + j];
                }
                mtm[i * 2 * n + j] = sum + if i == j { 1e-4 } else { 0.0 };
            }
            mtm[i * 2 * n + n + i] = 1.0;
        }
        invert(&mut mtm, n);
        fit = vec![0f64; n * t_count];
        for i in 0..n {
            for t in 0..t_count {
                let mut sum = 0f64;
                for j in 0..n {
                    sum += mtm[i * 2 * n + n + j] * a[t * n + j];
                }
                fit[i * t_count + t] = sum;
            }
        }
    }
    Grid { count, index: 0, idx, fac, identity, fit, touch }
}

/// Gauss-Jordan elimination on an n x 2n matrix [M | I], leaving [I | M^-1].
fn invert(m: &mut [f64], n: usize) {
    let w = 2 * n;
    for c in 0..n {
        let mut piv = c;
        for r in c + 1..n {
            if m[r * w + c].abs() > m[piv * w + c].abs() {
                piv = r;
            }
        }
        if piv != c {
            for k in 0..w {
                m.swap(c * w + k, piv * w + k);
            }
        }
        let d = m[c * w + c];
        for k in 0..w {
            m[c * w + k] /= d;
        }
        for r in 0..n {
            if r == c {
                continue;
            }
            let f = m[r * w + c];
            if f == 0.0 {
                continue;
            }
            for k in 0..w {
                m[r * w + k] -= f * m[c * w + k];
            }
        }
    }
}

// ---- the decoder's arithmetic ----

/// One channel of a texel from two endpoint bytes and a weight 0..64, exactly as the decoder makes it.
#[inline]
fn interp(e0: i32, e1: i32, w: i32) -> i32 {
    let c0 = (e0 as u32).wrapping_mul(257);
    let c1 = (e1 as u32).wrapping_mul(257);
    let c = c0.wrapping_mul((64 - w) as u32).wrapping_add(c1.wrapping_mul(w as u32)).wrapping_add(32) / 64;
    if c == 65535 {
        255
    } else {
        (255.0 * (c as f64 / 65536.0) + 0.5) as i32
    }
}

/// A texel's weight from the unquantised grid weights, as the decoder infills it.
#[inline]
fn infill_one(g: &Grid, gunq: &[i32; 64], t: usize) -> i32 {
    let b = t * 4;
    (gunq[g.idx[b] as usize] * g.fac[b]
        + gunq[g.idx[b + 1] as usize] * g.fac[b + 1]
        + gunq[g.idx[b + 2] as usize] * g.fac[b + 2]
        + gunq[g.idx[b + 3] as usize] * g.fac[b + 3]
        + 8)
        >> 4
}

// ---- per thread working memory ----

struct Work {
    px: [i32; 144 * 4],
    ideal: [f64; 144],
    grid_fits: Vec<[f64; 64]>,
    grid_done: [bool; 128],
    grid_f: [f64; 64],
    g_codes: [i32; 64],
    g_unq: [i32; 64],
    best_g: [i32; 64],
    cand_g: [i32; 64],
    tw: [i32; 144],
    terr: [i32; 144],
    lut: [i32; 4 * 65],
    lut_try: [i32; 65],
    c0: [i32; 4],
    c1: [i32; 4],
    best_c0: [i32; 4],
    best_c1: [i32; 4],
    cand_c0: [i32; 4],
    cand_c1: [i32; 4],
    e0: [f64; 4],
    e1: [f64; 4],
    /// (quick score, mode) pairs, sorted as the C#'s `Array.Sort(Quick, Order)` sorts them.
    quick: Vec<(i64, i32)>,
}

impl Work {
    fn new() -> Box<Work> {
        Box::new(Work {
            px: [0; 576],
            ideal: [0.0; 144],
            grid_fits: vec![[0.0; 64]; 128],
            grid_done: [false; 128],
            grid_f: [0.0; 64],
            g_codes: [0; 64],
            g_unq: [0; 64],
            best_g: [0; 64],
            cand_g: [0; 64],
            tw: [0; 144],
            terr: [0; 144],
            lut: [0; 260],
            lut_try: [0; 65],
            c0: [0; 4],
            c1: [0; 4],
            best_c0: [0; 4],
            best_c1: [0; 4],
            cand_c0: [0; 4],
            cand_c1: [0; 4],
            e0: [0.0; 4],
            e1: [0.0; 4],
            quick: Vec::with_capacity(256),
        })
    }
}

thread_local! {
    static WORK: RefCell<Option<Box<Work>>> = const { RefCell::new(None) };
}

// ---- the encoder ----

/// texels: block_width * block_height RGBA8 texels of one block, row-major. Returns 16 bytes: one ASTC block (2D, LDR,
/// single partition). NotSupported for a footprint outside 4x4..12x12, Argument for too few texels.
pub fn encode_block(texels: &[u8], block_width: i32, block_height: i32) -> anyhow::Result<[u8; 16]> {
    let mut block = [0u8; 16];
    encode_block_into(texels, block_width, block_height, &mut block)?;
    Ok(block)
}

/// A whole image (width x height RGBA8, row-major) to linear-order ASTC blocks (blocks in rows, 16 bytes each), the edge
/// blocks padded by repeating the last row and column. Rows of blocks are encoded on every core.
pub fn encode(rgba: &[u8], width: i32, height: i32, block_width: i32, block_height: i32) -> anyhow::Result<Vec<u8>> {
    check_footprint(block_width, block_height)?;
    image_limits::check(width, height)?;
    if (rgba.len() as i64) < width as i64 * height as i64 * 4 {
        return Err(argument(format!("the image is shorter than {width} x {height} RGBA8 (Parameter 'rgba')")));
    }
    let (w, h, bw, bh) = (width as usize, height as usize, block_width as usize, block_height as usize);
    let cols = w.div_ceil(bw);
    let rows = h.div_ceil(bh);
    let src = &rgba[..w * h * 4];
    let mut output = vec![0u8; cols * rows * 16];
    get_footprint(block_width, block_height)?;
    parallel::for_each_chunk(&mut output, cols * 16, || vec![0u8; bw * bh * 4], |texels, by, out| {
        for bx in 0..cols {
            for y in 0..bh {
                let sy = (by * bh + y).min(h - 1);
                for x in 0..bw {
                    let sx = (bx * bw + x).min(w - 1);
                    texels[(y * bw + x) * 4..(y * bw + x) * 4 + 4].copy_from_slice(&src[(sy * w + sx) * 4..(sy * w + sx) * 4 + 4]);
                }
            }
            encode_block_into(texels, block_width, block_height, &mut out[bx * 16..bx * 16 + 16])?;
        }
        Ok(())
    })?;
    Ok(output)
}

fn check_footprint(bw: i32, bh: i32) -> anyhow::Result<()> {
    if !(4..=12).contains(&bw) || !(4..=12).contains(&bh) {
        return Err(not_supported(format!("ASTC block {bw}x{bh}")));
    }
    Ok(())
}

/// One block encoded into dest (16 bytes).
fn encode_block_into(texels: &[u8], bw: i32, bh: i32, dest: &mut [u8]) -> anyhow::Result<()> {
    check_footprint(bw, bh)?;
    let t_count = (bw * bh) as usize;
    if texels.len() < t_count * 4 {
        return Err(argument(format!("a {bw}x{bh} block needs {} bytes of texels (Parameter 'texels')", t_count * 4)));
    }
    dest[..16].fill(0);

    // (one colour: a void extent block)
    let mut solid = true;
    let mut has_alpha = false;
    for t in 0..t_count {
        if texels[t * 4 + 3] != 255 {
            has_alpha = true;
        }
        if solid && texels[t * 4..t * 4 + 4] != texels[..4] {
            solid = false;
        }
    }
    if solid {
        write_void_extent(dest, texels[0], texels[1], texels[2], texels[3]);
        return Ok(());
    }

    let fp = get_footprint(bw, bh)?;
    let modes = if has_alpha { &fp.rgba } else { &fp.rgb };
    let channels = if has_alpha { 4 } else { 3 };
    WORK.with(|cell| {
        let mut slot = cell.borrow_mut();
        let wk: &mut Work = slot.get_or_insert_with(Work::new);
        for (p, &t) in wk.px[..t_count * 4].iter_mut().zip(&texels[..t_count * 4]) {
            *p = t as i32;
        }

        principal_endpoints(wk, t_count, channels);
        let (e0, e1) = (wk.e0, wk.e1);
        project(wk, &e0, &e1, t_count, channels);

        // (every mode scored quickly)
        wk.grid_done.fill(false);
        let mut quick = std::mem::take(&mut wk.quick);
        quick.clear();
        for (i, mode) in modes.iter().enumerate() {
            quick.push((quick_error(wk, fp, mode, t_count, channels), i as i32));
        }
        dotnet_sort::sort_by(&mut quick, |a, b| a.0.cmp(&b.0));

        // (the best few refined)
        let mut best = i64::MAX;
        let mut best_mode: Option<&Mode> = None;
        for &(_, order) in quick.iter().take(CANDIDATES.min(modes.len())) {
            let mode = &modes[order as usize];
            let e = refine(wk, fp, mode, t_count, channels);
            if e < best {
                best = e;
                best_mode = Some(mode);
                wk.best_c0 = wk.cand_c0;
                wk.best_c1 = wk.cand_c1;
                let n = fp.grids[mode.grid].count;
                wk.best_g[..n].copy_from_slice(&wk.cand_g[..n]);
            }
        }
        wk.quick = quick;
        let mode = best_mode.ok_or_else(|| err(ErrorKind::InvalidOperation, "Object reference not set to an instance of an object."))?;
        let (c0, c1, g) = (wk.best_c0, wk.best_c1, wk.best_g);
        write_block(dest, fp, mode, has_alpha, &c0, &c1, &g)
    })
}

/// The ends of the texels' principal axis (power iteration on their covariance), clamped to 0..255 and ordered so the
/// second has the larger RGB sum (the decoder swaps and blue-contracts otherwise).
fn principal_endpoints(wk: &mut Work, t_count: usize, c_count: usize) {
    let px = &wk.px;
    let mut mean = [0f64; 4];
    for t in 0..t_count {
        for c in 0..c_count {
            mean[c] += px[t * 4 + c] as f64;
        }
    }
    for m in mean.iter_mut().take(c_count) {
        *m /= t_count as f64;
    }
    let mut cov = [0f64; 16];
    for t in 0..t_count {
        for i in 0..c_count {
            let di = px[t * 4 + i] as f64 - mean[i];
            for j in 0..c_count {
                cov[i * 4 + j] += di * (px[t * 4 + j] as f64 - mean[j]);
            }
        }
    }

    // (start from the column of the channel that varies most)
    let mut top = 0;
    for c in 1..c_count {
        if cov[c * 4 + c] > cov[top * 4 + top] {
            top = c;
        }
    }
    let mut v = [0f64; 4];
    let mut nv = [0f64; 4];
    for c in 0..c_count {
        v[c] = cov[c * 4 + top];
    }
    for _ in 0..16 {
        let mut len = 0f64;
        for x in v.iter().take(c_count) {
            len += x * x;
        }
        len = len.sqrt();
        if len < 1e-12 {
            v = [0.0; 4];
            v[top] = 1.0;
            break;
        }
        for x in v.iter_mut().take(c_count) {
            *x /= len;
        }
        for i in 0..c_count {
            let mut sum = 0f64;
            for j in 0..c_count {
                sum += cov[i * 4 + j] * v[j];
            }
            nv[i] = sum;
        }
        v[..c_count].copy_from_slice(&nv[..c_count]);
    }
    {
        let mut len = 0f64;
        for x in v.iter().take(c_count) {
            len += x * x;
        }
        len = len.sqrt();
        if len < 1e-12 {
            v = [0.0; 4];
            v[top] = 1.0;
            len = 1.0;
        }
        for x in v.iter_mut().take(c_count) {
            *x /= len;
        }
    }

    let (mut tmin, mut tmax) = (f64::MAX, f64::MIN);
    for t in 0..t_count {
        let mut d = 0f64;
        for c in 0..c_count {
            d += (px[t * 4 + c] as f64 - mean[c]) * v[c];
        }
        tmin = tmin.min(d);
        tmax = tmax.max(d);
    }
    for c in 0..4 {
        wk.e0[c] = if c < c_count { (mean[c] + tmin * v[c]).clamp(0.0, 255.0) } else { 255.0 };
        wk.e1[c] = if c < c_count { (mean[c] + tmax * v[c]).clamp(0.0, 255.0) } else { 255.0 };
    }
    if wk.e1[0] + wk.e1[1] + wk.e1[2] < wk.e0[0] + wk.e0[1] + wk.e0[2] {
        std::mem::swap(&mut wk.e0, &mut wk.e1);
    }
}

/// Each texel's weight (0..64, fractional) by projection onto the segment from e0 to e1, into wk.ideal.
fn project(wk: &mut Work, e0: &[f64; 4], e1: &[f64; 4], t_count: usize, c_count: usize) {
    let mut d = [0f64; 4];
    let mut len2 = 0f64;
    for c in 0..c_count {
        d[c] = e1[c] - e0[c];
        len2 += d[c] * d[c];
    }
    for t in 0..t_count {
        if len2 < 1e-9 {
            wk.ideal[t] = 0.0;
            continue;
        }
        let mut dot = 0f64;
        for c in 0..c_count {
            dot += (wk.px[t * 4 + c] as f64 - e0[c]) * d[c];
        }
        wk.ideal[t] = (dot / len2).clamp(0.0, 1.0) * 64.0;
    }
}

/// Grid weights (0..64, fractional) whose infill is nearest the texel weights in `ideal`.
fn fit_grid(ideal: &[f64; 144], g: &Grid, t_count: usize, into: &mut [f64; 64]) {
    if g.identity {
        into[..t_count].copy_from_slice(&ideal[..t_count]);
        return;
    }
    for k in 0..g.count {
        let row = &g.fit[k * t_count..(k + 1) * t_count];
        let mut sum = 0f64;
        for (f, i) in row.iter().zip(&ideal[..t_count]) {
            sum += f * i;
        }
        into[k] = sum.clamp(0.0, 64.0);
    }
}

#[inline]
fn rgb_sum(q: &Quant, codes: &[i32; 4]) -> i32 {
    q.unq[codes[0] as usize] + q.unq[codes[1] as usize] + q.unq[codes[2] as usize]
}

#[inline]
fn to_byte(v: f64) -> usize {
    v.round_ties_even().clamp(0.0, 255.0) as i32 as usize
}

/// The lookup of decoded channel values by weight for the current endpoint codes.
fn fill_lut(wk: &mut Work, cq: &Quant, c_count: usize) {
    for c in 0..c_count {
        let (d0, d1) = (cq.unq[wk.c0[c] as usize], cq.unq[wk.c1[c] as usize]);
        for w in 0..=64 {
            wk.lut[c * 65 + w] = interp(d0, d1, w as i32);
        }
    }
}

#[inline]
fn texel_error(wk: &Work, t: usize, w: i32, c_count: usize) -> i32 {
    let mut e = 0;
    for c in 0..c_count {
        let d = wk.lut[c * 65 + w as usize] - wk.px[t * 4 + c];
        e += d * d;
    }
    e
}

/// A quick score for a mode: the principal-axis endpoints rounded to its colour range, the grid fitted to the projected
/// weights and rounded to its weight range.
fn quick_error(wk: &mut Work, fp: &Footprint, mode: &Mode, t_count: usize, c_count: usize) -> i64 {
    let g = &fp.grids[mode.grid];
    let cq = &*mode.colours;
    let wq = mode.weights;
    if !wk.grid_done[g.index] {
        fit_grid(&wk.ideal, g, t_count, &mut wk.grid_fits[g.index]);
        wk.grid_done[g.index] = true;
    }
    for c in 0..c_count {
        wk.c0[c] = cq.nearest[to_byte(wk.e0[c])];
        wk.c1[c] = cq.nearest[to_byte(wk.e1[c])];
    }
    let flip = rgb_sum(cq, &wk.c1) < rgb_sum(cq, &wk.c0);
    if flip {
        for c in 0..c_count {
            let (a, b) = (wk.c0[c], wk.c1[c]);
            wk.c0[c] = b;
            wk.c1[c] = a;
        }
    }
    let gf = &wk.grid_fits[g.index];
    for k in 0..g.count {
        let v = if flip { 64.0 - gf[k] } else { gf[k] };
        wk.g_unq[k] = wq.unq[wq.nearest[v.round_ties_even() as i32 as usize] as usize];
    }
    fill_lut(wk, cq, c_count);
    let mut e = 0i64;
    for t in 0..t_count {
        e += texel_error(wk, t, infill_one(g, &wk.g_unq, t), c_count) as i64;
    }
    e
}

/// A mode fitted fully; the best endpoint and grid codes found are left in wk.cand_c0/cand_c1/cand_g.
fn refine(wk: &mut Work, fp: &Footprint, mode: &Mode, t_count: usize, c_count: usize) -> i64 {
    let g = &fp.grids[mode.grid];
    let cq = &*mode.colours;
    let wq = mode.weights;
    for c in 0..4 {
        wk.c0[c] = if c < c_count { cq.nearest[to_byte(wk.e0[c])] } else { 0 };
        wk.c1[c] = if c < c_count { cq.nearest[to_byte(wk.e1[c])] } else { 0 };
    }
    if rgb_sum(cq, &wk.c1) < rgb_sum(cq, &wk.c0) {
        for c in 0..c_count {
            let (a, b) = (wk.c0[c], wk.c1[c]);
            wk.c0[c] = b;
            wk.c1[c] = a;
        }
    }

    let mut best = i64::MAX;
    let mut d0 = [0f64; 4];
    let mut d1 = [0f64; 4];
    for _ in 0..ROUNDS {
        // (weights: projection onto the actual endpoints, fitted to the grid and rounded)
        for c in 0..c_count {
            d0[c] = cq.unq[wk.c0[c] as usize] as f64;
            d1[c] = cq.unq[wk.c1[c] as usize] as f64;
        }
        project(wk, &d0, &d1, t_count, c_count);
        fit_grid(&wk.ideal, g, t_count, &mut wk.grid_f);
        for k in 0..g.count {
            wk.g_codes[k] = wq.nearest[wk.grid_f[k].round_ties_even() as i32 as usize];
            wk.g_unq[k] = wq.unq[wk.g_codes[k] as usize];
        }
        fill_lut(wk, cq, c_count);
        let mut e = 0i64;
        for t in 0..t_count {
            wk.tw[t] = infill_one(g, &wk.g_unq, t);
            wk.terr[t] = texel_error(wk, t, wk.tw[t], c_count);
            e += wk.terr[t] as i64;
        }
        e = descend_grid(wk, g, wq, e, c_count);
        if e < best {
            best = keep(wk, g, e);
        }
        if e == 0 {
            break;
        }

        // (endpoints: least squares on the decoded weights, rounded, then nudged)
        if !least_squares_endpoints(wk, cq, t_count, c_count) {
            continue;
        }
        fill_lut(wk, cq, c_count);
        e = descend_endpoints(wk, cq, t_count, c_count);
        if e < best {
            best = keep(wk, g, e);
        }
    }
    best
}

fn keep(wk: &mut Work, g: &Grid, e: i64) -> i64 {
    wk.cand_c0 = wk.c0;
    wk.cand_c1 = wk.c1;
    wk.cand_g[..g.count].copy_from_slice(&wk.g_codes[..g.count]);
    e
}

/// Each grid weight moved a level up or down while that lowers the decoded error; returns the new error.
fn descend_grid(wk: &mut Work, g: &Grid, wq: &Quant, mut e: i64, c_count: usize) -> i64 {
    for _ in 0..3 {
        let mut changed = false;
        for k in 0..g.count {
            let rank = wq.rank[wk.g_codes[k] as usize];
            let old = wk.g_unq[k];
            for dir in [-1, 1] {
                let r2 = rank + dir;
                if r2 < 0 || r2 >= wq.levels {
                    continue;
                }
                let code = wq.sorted[r2 as usize];
                wk.g_unq[k] = wq.unq[code as usize];
                let mut delta = 0i64;
                for &t in &g.touch[k] {
                    delta += (texel_error(wk, t, infill_one(g, &wk.g_unq, t), c_count) - wk.terr[t]) as i64;
                }
                if delta < 0 {
                    wk.g_codes[k] = code;
                    for &t in &g.touch[k] {
                        wk.tw[t] = infill_one(g, &wk.g_unq, t);
                        wk.terr[t] = texel_error(wk, t, wk.tw[t], c_count);
                    }
                    e += delta;
                    changed = true;
                    break;
                }
                wk.g_unq[k] = old;
            }
        }
        if !changed {
            break;
        }
    }
    e
}

/// Endpoints by least squares on the decoded texel weights, rounded to the colour range. False when the result's order is
/// the wrong way round (it is swapped for the next round's weights to follow).
fn least_squares_endpoints(wk: &mut Work, cq: &Quant, t_count: usize, c_count: usize) -> bool {
    for c in 0..c_count {
        let (mut saa, mut sab, mut sbb, mut sap, mut sbp, mut sp) = (0f64, 0f64, 0f64, 0f64, 0f64, 0f64);
        for t in 0..t_count {
            let b = wk.tw[t] as f64 / 64.0;
            let a = 1.0 - b;
            let p = wk.px[t * 4 + c] as f64;
            saa += a * a;
            sab += a * b;
            sbb += b * b;
            sap += a * p;
            sbp += b * p;
            sp += p;
        }
        let det = saa * sbb - sab * sab;
        let (x0, x1) = if det.abs() < 1e-9 {
            (sp / t_count as f64, sp / t_count as f64)
        } else {
            ((sbb * sap - sab * sbp) / det, (saa * sbp - sab * sap) / det)
        };
        wk.c0[c] = cq.nearest[to_byte(x0)];
        wk.c1[c] = cq.nearest[to_byte(x1)];
    }
    if rgb_sum(cq, &wk.c1) < rgb_sum(cq, &wk.c0) {
        for c in 0..c_count {
            let (a, b) = (wk.c0[c], wk.c1[c]);
            wk.c0[c] = b;
            wk.c1[c] = a;
        }
        return false;
    }
    true
}

/// Each endpoint value moved a level up or down while that lowers the decoded error (keeping the endpoints' order);
/// returns the error.
fn descend_endpoints(wk: &mut Work, cq: &Quant, t_count: usize, c_count: usize) -> i64 {
    let mut chan = [0i64; 4];
    for (c, ch) in chan.iter_mut().enumerate().take(c_count) {
        let mut e = 0i64;
        for t in 0..t_count {
            let d = (wk.lut[c * 65 + wk.tw[t] as usize] - wk.px[t * 4 + c]) as i64;
            e += d * d;
        }
        *ch = e;
    }
    for _ in 0..3 {
        let mut changed = false;
        for c in 0..c_count {
            for end in 0..2 {
                let code_of = |wk: &Work| if end == 0 { wk.c0[c] } else { wk.c1[c] };
                let rank = cq.rank[code_of(wk) as usize];
                for dir in [-1, 1] {
                    let r2 = rank + dir;
                    if r2 < 0 || r2 >= cq.levels {
                        continue;
                    }
                    let code = cq.sorted[r2 as usize];
                    let old = code_of(wk);
                    let set = |wk: &mut Work, v: i32| {
                        if end == 0 {
                            wk.c0[c] = v;
                        } else {
                            wk.c1[c] = v;
                        }
                    };
                    set(wk, code);
                    if c < 3 && rgb_sum(cq, &wk.c1) < rgb_sum(cq, &wk.c0) {
                        set(wk, old);
                        continue;
                    }
                    let (v0, v1) = (cq.unq[wk.c0[c] as usize], cq.unq[wk.c1[c] as usize]);
                    for (w, slot) in wk.lut_try.iter_mut().enumerate() {
                        *slot = interp(v0, v1, w as i32);
                    }
                    let mut e = 0i64;
                    for t in 0..t_count {
                        let d = (wk.lut_try[wk.tw[t] as usize] - wk.px[t * 4 + c]) as i64;
                        e += d * d;
                    }
                    if e < chan[c] {
                        chan[c] = e;
                        let lut_try = wk.lut_try;
                        wk.lut[c * 65..c * 65 + 65].copy_from_slice(&lut_try);
                        changed = true;
                        break;
                    }
                    set(wk, old);
                }
            }
        }
        if !changed {
            break;
        }
    }
    chan[..c_count].iter().sum()
}

// ---- writing ----

/// The block's bits: mode, one partition, the CEM, the endpoint values from bit 17, the weights from bit 127 down.
fn write_block(dest: &mut [u8], fp: &Footprint, mode: &Mode, has_alpha: bool, c0: &[i32; 4], c1: &[i32; 4], gcodes: &[i32; 64]) -> anyhow::Result<()> {
    put_bits(dest, 0, mode.bits, 11);
    put_bits(dest, 11, 0, 2);
    put_bits(dest, 13, if has_alpha { 12 } else { 8 }, 4);
    let mut values = [0i32; 8];
    let n = if has_alpha { 8 } else { 6 };
    for c in 0..n / 2 {
        values[2 * c] = c0[c];
        values[2 * c + 1] = c1[c];
    }
    write_ise(dest, 17, &values[..n], mode.colours.enc)?;
    let mut w = [0u8; 16];
    write_ise(&mut w, 0, &gcodes[..fp.grids[mode.grid].count], mode.weights.enc)?;
    for i in 0..mode.weight_bits as usize {
        if ((w[i >> 3] >> (i & 7)) & 1) != 0 {
            dest[(127 - i) >> 3] |= 1 << ((127 - i) & 7);
        }
    }
    Ok(())
}

/// A void extent block (LDR, no extent given): the whole block is one colour, stored as UNORM16.
fn write_void_extent(dest: &mut [u8], r: u8, g: u8, b: u8, a: u8) {
    put_bits(dest, 0, 0x1FC, 9);
    put_bits(dest, 9, 0, 1);
    put_bits(dest, 10, 3, 2);
    for i in 0..4 {
        put_bits(dest, 12 + 13 * i, 0x1FFF, 13);
    }
    put_bits(dest, 64, r as u32 * 257, 16);
    put_bits(dest, 80, g as u32 * 257, 16);
    put_bits(dest, 96, b as u32 * 257, 16);
    put_bits(dest, 112, a as u32 * 257, 16);
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::error::is;

    /// Texels along a colour line (what one ASTC partition holds), placed by x + y.
    fn pattern(bw: usize, bh: usize, alpha: bool) -> Vec<u8> {
        let mut px = Vec::with_capacity(bw * bh * 4);
        for y in 0..bh {
            for x in 0..bw {
                let s = (x + y) as f64 / (bw + bh - 2) as f64;
                px.push((20.0 + s * 200.0) as u8);
                px.push((200.0 - s * 150.0) as u8);
                px.push((60.0 + s * 100.0) as u8);
                px.push(if alpha { (255.0 - s * 120.0) as u8 } else { 255 });
            }
        }
        px
    }

    fn mean_error(a: &[u8], b: &[u8]) -> f64 {
        a.iter().zip(b).map(|(&x, &y)| (x as f64 - y as f64).abs()).sum::<f64>() / a.len() as f64
    }

    #[test]
    fn packing_tables_cover_every_value() {
        assert_eq!(kept(&*TRIT_PACK).unwrap().len(), 243);
        assert_eq!(kept(&*QUINT_PACK).unwrap().len(), 125);
        assert!(kept(&*WEIGHT_QUANTS).unwrap()[31].is_some());
        assert_eq!(colour_levels(6, 128 - 17 - 24), 256);
        assert_eq!(colour_levels(8, 0), 0);
    }

    #[test]
    fn written_sequences_read_back() {
        // (every weight range: values written with write_ise come back from the decoder's integer sequence decoding)
        for max in [1usize, 2, 3, 4, 5, 7, 9, 11, 15, 19, 23, 31] {
            let enc = ENCODINGS[max];
            let values: Vec<i32> = (0..13).map(|i| ((i * 7 + 3) % (max + 1)) as i32).collect();
            let mut buf = [0u8; 16];
            let end = write_ise(&mut buf, 0, &values, enc).unwrap();
            assert_eq!(end, enc.get_bit_length(13) as usize);
            let mut s = InputBitStream::new(&buf);
            let mut vec = EncodedVector::new();
            while vec.count < 13 {
                match enc.encoding {
                    IntegerEncoding::Trit => astc::decode_trit_block(&mut s, &mut vec, enc.num_bits),
                    IntegerEncoding::Quint => astc::decode_quint_block(&mut s, &mut vec, enc.num_bits),
                    IntegerEncoding::JustBits => {
                        let mut v = enc;
                        v.bit_value = s.read_bits(enc.num_bits);
                        vec.add(v);
                    }
                }
            }
            for (i, &v) in values.iter().enumerate() {
                let it = vec.items[i];
                assert_eq!((it.quint_or_trit_value << enc.num_bits | it.bit_value) as i32, v, "range {max}, value {i}");
            }
        }
    }

    #[test]
    fn blocks_decode_near_their_texels() {
        // (a solid block: a void extent, exact)
        let solid = [10u8, 200, 30, 255].repeat(16);
        let b = encode_block(&solid, 4, 4).unwrap();
        assert_eq!(astc::decompress(&b, 4, 4, 4, 4).unwrap(), solid);
        // (gradients, opaque and not, on a few footprints: what is written decodes close to what was fitted)
        for (bw, bh) in [(4usize, 4usize), (6, 6), (8, 5)] {
            for alpha in [false, true] {
                let px = pattern(bw, bh, alpha);
                let block = encode_block(&px, bw as i32, bh as i32).unwrap();
                let out = astc::decompress(&block, bw as i32, bh as i32, bw as i32, bh as i32).unwrap();
                let e = mean_error(&out, &px);
                assert!(e < 6.0, "{bw}x{bh} alpha {alpha}: mean error {e}");
                if !alpha {
                    assert!(out.chunks_exact(4).all(|p| p[3] == 255), "an opaque block stays opaque");
                }
                // (the same texels give the same block: nothing carried over from the block before)
                assert_eq!(encode_block(&px, bw as i32, bh as i32).unwrap(), block);
            }
        }
    }

    #[test]
    fn images_and_refusals() {
        let (w, h) = (13usize, 9usize);
        let mut img = Vec::new();
        for y in 0..h {
            for x in 0..w {
                let s = (x + y) as u8;
                img.extend_from_slice(&[s * 10, 255 - s * 10, 128, 255]);
            }
        }
        let blocks = encode(&img, w as i32, h as i32, 4, 4).unwrap();
        assert_eq!(blocks.len(), 4 * 3 * 16);
        let out = astc::decompress(&blocks, w as i32, h as i32, 4, 4).unwrap();
        assert!(mean_error(&out, &img) < 6.0);
        let one = encode_block(&img_block(&img, w, 1, 0), 4, 4).unwrap();
        assert_eq!(&blocks[16..32], &one, "the image's blocks are the blocks encoded alone");
        assert!(is(&encode(&img, w as i32, h as i32, 3, 4).unwrap_err(), ErrorKind::NotSupported));
        let e = encode(&img[..100], w as i32, h as i32, 4, 4).unwrap_err();
        assert!(is(&e, ErrorKind::Argument));
        assert_eq!(e.to_string(), "the image is shorter than 13 x 9 RGBA8 (Parameter 'rgba')");
        let e = encode_block(&[0u8; 10], 4, 4).unwrap_err();
        assert_eq!(e.to_string(), "a 4x4 block needs 64 bytes of texels (Parameter 'texels')");
        assert!(is(&encode_block(&[0u8; 64], 13, 4).unwrap_err(), ErrorKind::NotSupported));
    }

    /// The 4x4 texels of block (bx, by) of a w-wide image.
    fn img_block(img: &[u8], w: usize, bx: usize, by: usize) -> Vec<u8> {
        let mut out = Vec::new();
        for y in 0..4 {
            for x in 0..4 {
                let at = ((by * 4 + y) * w + bx * 4 + x) * 4;
                out.extend_from_slice(&img[at..at + 4]);
            }
        }
        out
    }
}
