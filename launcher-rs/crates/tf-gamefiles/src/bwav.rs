//! Ports `launcher/Core/GameFiles/Bwav.cs` (`Pcm` and the static class `Bwav`).
//!
//! BWAV: the game's sound files (romfs "Sound/Resource/Stream/<name>.bwav"). Ported from setup/Sound.cs (Bwav.Decode, from
//! NX2navi's runtime/menu_sound.c) and the lab's research/scratch/bwav2wav.py and mixwav.py, which made the sounds the
//! launcher's design was approved with; this decodes and mixes the same way, sample for sample.
//!
//! Layout: "BWAV", a byte order mark, a version, a CRC32, a prefetch flag (u16) and the channel count (u16 at 0x0E), then
//! 0x4C bytes per channel: codec (u16: 0 PCM16, 1 DSP-ADPCM), pan (u16: 0 left, 1 right, 2 middle), sample rate (u32),
//! sample count (u32), the count again, 16 DSP coefficients (s16), the place of the samples in the file (u32 at 0x30) and
//! again (0x34), a u32 that is 1 in every file, looped or not (0x38), the loop's end (u32 at 0x3C: the sample after its
//! last one, 0xFFFFFFFF for a sound that does not loop) and its start (u32 at 0x40), then the ADPCM state at the loop.
//! The music loops that way: Saria's Song, the Fairy Fountain and the Temple of Time play an intro once and then loop to
//! their end from a sample after it; the item fanfare and the interface sounds have no loop.
//! DSP-ADPCM is frames of 8 bytes: a header (the coefficient pair's index, the scale's exponent) and 14 samples of four
//! bits. All numbers little-endian. Other codecs (the title music's codec 2) are not decoded.

use std::borrow::Borrow;

use crate::error::{argument, invalid_data, not_supported, out_of_range};

/// 16-bit stereo sound: left and right samples in turn.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Pcm {
    /// Frames per second.
    pub rate: i32,
    /// Left and right samples in turn.
    pub samples: Vec<i16>,
    /// The game's loop, in frames: from start to just before end, which is at most `frames()`. None for a sound that plays
    /// once (or a WAV file without a loop).
    pub loop_: Option<(i32, i32)>,
}

impl Pcm {
    /// The number of frames (sample pairs).
    pub fn frames(&self) -> i32 {
        (self.samples.len() / 2) as i32
    }

    /// The length in seconds (0 without a rate).
    pub fn seconds(&self) -> f64 {
        if self.rate > 0 {
            self.frames() as f64 / self.rate as f64
        } else {
            0.0
        }
    }

    /// The loudest sample's size (0 for silence).
    pub fn peak(&self) -> i32 {
        self.samples.iter().map(|&s| (s as i32).abs()).max().unwrap_or(0)
    }
}

/// The share of full scale the loudest sample is set to by `mix` and `normalize` (as mixwav.py: 70 %).
pub const DEFAULT_PEAK: f64 = 0.7;

#[inline]
fn u16_at(b: &[u8], at: usize) -> i32 {
    b[at] as i32 | (b[at + 1] as i32) << 8
}

#[inline]
fn u32_at(b: &[u8], at: usize) -> i64 {
    u32::from_le_bytes([b[at], b[at + 1], b[at + 2], b[at + 3]]) as i64
}

/// `u16_at` where the C# could read past the end (an index error there, an error here).
fn u16_checked(b: &[u8], at: usize) -> anyhow::Result<i32> {
    if at + 2 > b.len() {
        return Err(out_of_range());
    }
    Ok(u16_at(b, at))
}

fn u32_checked(b: &[u8], at: usize) -> anyhow::Result<i64> {
    if at + 4 > b.len() {
        return Err(out_of_range());
    }
    Ok(u32_at(b, at))
}

/// A BWAV file decoded to 16-bit stereo, as bwav2wav.py does at gain 1: each channel goes to its side by its pan (left,
/// right, or both), a one-channel sound is lowered by 0.7071 to sound as loud in both, and each sample is cut toward zero
/// to a whole number and clamped. InvalidData for anything that is not a whole BWAV file of one or two channels of PCM16
/// or DSP-ADPCM.
pub fn decode(b: &[u8]) -> anyhow::Result<Pcm> {
    if b.len() < 0x10 || &b[..4] != b"BWAV" {
        return Err(invalid_data("not a BWAV file"));
    }
    let channels = u16_at(b, 0x0E);
    if !(1..=2).contains(&channels) || 0x10 + channels as usize * 0x4C > b.len() {
        return Err(invalid_data(format!("BWAV with {channels} channels (one or two are decoded)")));
    }
    let (rate, frames) = (u32_at(b, 0x10 + 4), u32_at(b, 0x10 + 8));
    if !(8000..=96000).contains(&rate) || frames == 0 || frames > rate * 3600 {
        return Err(invalid_data(format!("BWAV with a rate of {rate} and {frames} samples")));
    }
    for c in 0..channels as usize {
        if !whole(b, 0x10 + c * 0x4C, frames) {
            return Err(invalid_data(format!(
                "BWAV channel {c} is cut off or of an unknown codec ({})",
                u16_at(b, 0x10 + c * 0x4C)
            )));
        }
    }

    // (the sides summed as whole numbers, as bwav2wav.py does: two channels panned to the same side add up)
    let n = frames as usize;
    let mut left = vec![0i32; n];
    let mut right = vec![0i32; n];
    for c in 0..channels as usize {
        channel(b, 0x10 + c * 0x4C, &mut left, &mut right, frames);
    }

    let mut samples = vec![0i16; n * 2];
    for i in 0..n {
        let (mut l, mut r) = (left[i] as f64, right[i] as f64);
        if channels == 1 {
            // (the C#'s own 0.7071, not 1/sqrt(2): the samples must come out as they did)
            #[allow(clippy::approx_constant)]
            {
                l *= 0.7071;
                r *= 0.7071;
            }
        }
        samples[2 * i] = (l as i32).clamp(-32768, 32767) as i16;
        samples[2 * i + 1] = (r as i32).clamp(-32768, 32767) as i16;
    }
    Ok(Pcm { rate: rate as i32, samples, loop_: loop_of(b, 0x10, frames) })
}

/// The loop a channel's header gives (its end at 0x3C, its start at 0x40), cut to the sound's length; None for a sound
/// that does not loop (end 0xFFFFFFFF) or a loop that is none (its start not before its end). The first channel's: the
/// game's files give every channel the same.
fn loop_of(b: &[u8], info: usize, frames: i64) -> Option<(i32, i32)> {
    let (end, start) = (u32_at(b, info + 0x3C), u32_at(b, info + 0x40));
    if end == 0xFFFFFFFF {
        return None;
    }
    let end = end.min(frames);
    if start >= end {
        return None;
    }
    Some((start as i32, end as i32))
}

/// Is the channel one of the two codecs, with all of its samples (as many as the sound has, at most) inside the file?
fn whole(b: &[u8], info: usize, frames: i64) -> bool {
    let codec = u16_at(b, info);
    let (count, at) = (u32_at(b, info + 8).min(frames), u32_at(b, info + 0x30));
    // (DSP-ADPCM: the last frame may be cut to the bytes its samples use, its header and one byte per two samples; the
    // game's music files end that way, so asking for the whole 8 bytes would refuse them)
    let rest = count % 14;
    let bytes = count / 14 * 8 + if rest == 0 { 0 } else { 1 + (rest + 1) / 2 };
    if codec == 0 {
        at + count * 2 <= b.len() as i64
    } else {
        codec == 1 && at + bytes <= b.len() as i64
    }
}

/// One channel added into its side: pan 0 left, 1 right, anything else both.
fn channel(b: &[u8], info: usize, left: &mut [i32], right: &mut [i32], frames: i64) {
    let (codec, pan) = (u16_at(b, info), u16_at(b, info + 2));
    let (count, at) = (u32_at(b, info + 8).min(frames) as usize, u32_at(b, info + 0x30) as usize);
    if codec == 0 {
        for i in 0..count {
            let v = u16_at(b, at + 2 * i) as u16 as i16 as i32;
            if pan != 1 {
                left[i] += v;
            }
            if pan != 0 {
                right[i] += v;
            }
        }
        return;
    }
    let mut pairs = [0i64; 16];
    for (i, p) in pairs.iter_mut().enumerate() {
        *p = u16_at(b, info + 0x10 + 2 * i) as u16 as i16 as i64;
    }
    let (mut h1, mut h2) = (0i64, 0i64);
    for i in 0..count {
        let frame = at + i / 14 * 8;
        let k = i % 14;
        let (index, shift) = ((b[frame] >> 4 & 7) as usize, (b[frame] & 15) as u32);
        let high = if (k & 1) != 0 { 0 } else { 4 };
        let mut nibble = ((b[frame + 1 + k / 2] >> high) & 15) as i64;
        if nibble >= 8 {
            nibble -= 16;
        }
        let s = (nibble << shift << 11) + pairs[2 * index] * h1 + pairs[2 * index + 1] * h2;
        let v = ((s + 1024) >> 11).clamp(-32768, 32767);
        h2 = h1;
        h1 = v;
        if pan != 1 {
            left[i] += v as i32;
        }
        if pan != 0 {
            right[i] += v as i32;
        }
    }
}

/// Tracks of the same rate summed sample by sample (a shorter one is silence after its end), then scaled so the loudest
/// sample is at `peak` of full scale, each sample cut toward zero: mixwav.py. One track in gives that track normalized.
/// Saria's Song is the eight BGM_LostWood_0 .. _7 layers mixed this way. The mix keeps the tracks' loop when they all have
/// the same one (the eight layers do), else it has none. (C# `Mix(double peak, params Pcm[] tracks)`.)
pub fn mix_to<P: Borrow<Pcm>>(peak: f64, tracks: &[P]) -> anyhow::Result<Pcm> {
    let Some(last) = tracks.last() else {
        return Err(argument("nothing to mix"));
    };
    let length = tracks.iter().map(|t| t.borrow().samples.len()).max().unwrap_or(0);
    let rate = last.borrow().rate;
    let mut sum = vec![0i32; length];
    for t in tracks {
        let t = t.borrow();
        if t.rate != rate {
            return Err(argument(format!("tracks of different rates ({}, {rate}) cannot be mixed", t.rate)));
        }
        for (s, &v) in sum.iter_mut().zip(&t.samples) {
            *s = s.wrapping_add(v as i32);
        }
    }
    let loudest = sum.iter().fold(1i32, |m, &v| m.max(v.wrapping_abs()));
    let gain = peak * 32767.0 / loudest as f64;
    let output = sum.iter().map(|&s| ((s as f64 * gain) as i32).clamp(-32768, 32767) as i16).collect();
    let mut loop_ = tracks[0].borrow().loop_;
    if tracks.iter().any(|t| t.borrow().loop_ != loop_) {
        loop_ = None;
    }
    Ok(Pcm { rate, samples: output, loop_ })
}

/// Mix at the default peak (70 % of full scale). (C# `Mix(params Pcm[] tracks)`.)
pub fn mix<P: Borrow<Pcm>>(tracks: &[P]) -> anyhow::Result<Pcm> {
    mix_to(DEFAULT_PEAK, tracks)
}

/// One track with its loudest sample at `peak` of full scale (mix of one track; the C#'s default peak is
/// [`DEFAULT_PEAK`]).
pub fn normalize(track: &Pcm, peak: f64) -> anyhow::Result<Pcm> {
    mix_to(peak, &[track])
}

/// One track made louder or quieter by a factor, clamped at full scale.
pub fn gain(track: &Pcm, gain: f64) -> Pcm {
    let samples = track.samples.iter().map(|&s| ((s as f64 * gain) as i32).clamp(-32768, 32767) as i16).collect();
    Pcm { rate: track.rate, samples, loop_: track.loop_ }
}

/// The size of the smpl chunk `to_wav` writes for a loop: its 8-byte head, 36 bytes and one loop of 24.
pub const SMPL_CHUNK_SIZE: i32 = 8 + 36 + 24;

/// The sound as a WAV file's bytes: 16-bit stereo PCM with the usual 44-byte header. A sound with a loop gets a smpl chunk
/// after its data (the samples stay at byte 44, as in a file without one): one forward loop that plays for ever, from the
/// loop's start to its last sample (smpl counts the end in), which is what the launcher's page loops between.
pub fn to_wav(pcm: &Pcm) -> Vec<u8> {
    let data = pcm.samples.len() * 2;
    let smpl = if pcm.loop_.is_some() { SMPL_CHUNK_SIZE as usize } else { 0 };
    let mut wav = vec![0u8; 44 + data + smpl];
    fn put(wav: &mut [u8], at: usize, value: i32, bytes: usize) {
        wav[at..at + bytes].copy_from_slice(&value.to_le_bytes()[..bytes]);
    }
    wav[0..4].copy_from_slice(b"RIFF");
    put(&mut wav, 4, (36 + data + smpl) as i32, 4);
    wav[8..12].copy_from_slice(b"WAVE");
    wav[12..16].copy_from_slice(b"fmt ");
    put(&mut wav, 16, 16, 4);
    put(&mut wav, 20, 1, 2);
    put(&mut wav, 22, 2, 2);
    put(&mut wav, 24, pcm.rate, 4);
    put(&mut wav, 28, pcm.rate.wrapping_mul(4), 4);
    put(&mut wav, 32, 4, 2);
    put(&mut wav, 34, 16, 2);
    wav[36..40].copy_from_slice(b"data");
    put(&mut wav, 40, data as i32, 4);
    for (o, s) in wav[44..44 + data].chunks_exact_mut(2).zip(&pcm.samples) {
        o.copy_from_slice(&s.to_le_bytes());
    }
    if let Some((start, end)) = pcm.loop_ {
        // (manufacturer, product, the sample period in ns, MIDI note 60, no pitch fraction, no SMPTE, one loop, no sampler
        // data; then the loop: cue 0, type 0 = forward, start, last sample, no fraction, play count 0 = for ever)
        let at = 44 + data;
        wav[at..at + 4].copy_from_slice(b"smpl");
        put(&mut wav, at + 4, 36 + 24, 4);
        put(&mut wav, at + 16, if pcm.rate > 0 { 1_000_000_000 / pcm.rate } else { 0 }, 4);
        put(&mut wav, at + 20, 60, 4);
        put(&mut wav, at + 36, 1, 4);
        put(&mut wav, at + 52, start, 4);
        put(&mut wav, at + 56, end.wrapping_sub(1), 4);
    }
    wav
}

/// The first loop of a WAV file's smpl chunk (its body at `at`, `n` bytes), with its end made the sample after the last
/// (None without a loop, or with a loop that ends before it starts).
fn smpl_loop(wav: &[u8], at: usize, n: usize) -> Option<(i32, i32)> {
    if n < 36 + 24 || at + 36 + 24 > wav.len() || u32_at(wav, at + 28) == 0 {
        return None;
    }
    let (start, last) = (u32_at(wav, at + 36 + 8), u32_at(wav, at + 36 + 12));
    if start > last || last >= i32::MAX as i64 {
        return None;
    }
    Some((start as i32, last as i32 + 1))
}

/// A 16-bit stereo WAV file read back (for comparing with references; the chunks are found by their tags), with the loop
/// of its smpl chunk when it has one inside the sound. InvalidData for no WAV file, NotSupported for another sample format.
pub fn from_wav(wav: &[u8]) -> anyhow::Result<Pcm> {
    if wav.len() < 12 || wav[0] != b'R' || wav[8] != b'W' {
        return Err(invalid_data("not a WAV file"));
    }
    let mut rate = 0i32;
    let mut at = 12usize;
    let mut samples: Option<Vec<i16>> = None;
    let mut loop_ = None;
    while at + 8 <= wav.len() {
        let tag = &wav[at..at + 4];
        let n = u32_at(wav, at + 4).min((wav.len() - at - 8) as i64) as usize;
        if tag == b"fmt " {
            if u16_checked(wav, at + 8 + 2)? != 2 || u16_checked(wav, at + 8 + 14)? != 16 {
                return Err(not_supported("only 16-bit stereo WAV files are read"));
            }
            rate = u32_checked(wav, at + 8 + 4)? as i32;
        } else if tag == b"data" && samples.is_none() {
            samples = Some(wav[at + 8..at + 8 + n / 2 * 2].chunks_exact(2).map(|p| i16::from_le_bytes([p[0], p[1]])).collect());
        } else if tag == b"smpl" {
            loop_ = smpl_loop(wav, at + 8, n);
        }
        at += 8 + n + (n & 1);
    }
    let Some(samples) = samples else {
        return Err(invalid_data("WAV without data"));
    };
    if let Some((_, end)) = loop_ {
        if end as usize > samples.len() / 2 {
            loop_ = None;
        }
    }
    Ok(Pcm { rate, samples, loop_ })
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use crate::error::{is, ErrorKind};

    /// A BWAV file laid out as the game's are, with PCM16 channels (one in the middle, or two: left and right) and a loop
    /// from loop_start to just before loop_end (0xFFFFFFFF: none, as the item fanfare and the interface sounds).
    pub(crate) fn test_bwav(channels: &[&[i16]], loop_start: u32, loop_end: u32, rate: i32) -> Vec<u8> {
        let frames = channels[0].len();
        let at = (0x10 + channels.len() * 0x4C + 0x3F) & !0x3F; // (the samples start at 0xC0 in the game's two-channel files)
        let mut b = vec![0u8; at + channels.len() * frames * 2];
        fn put(b: &mut [u8], o: usize, v: i64, n: usize) {
            for i in 0..n {
                b[o + i] = (v >> (8 * i)) as u8;
            }
        }
        b[..4].copy_from_slice(b"BWAV");
        put(&mut b, 4, 0xFEFF, 2);
        put(&mut b, 6, 1, 2);
        put(&mut b, 0x0E, channels.len() as i64, 2);
        for (c, ch) in channels.iter().enumerate() {
            let (info, data) = (0x10 + c * 0x4C, at + c * frames * 2);
            put(&mut b, info, 0, 2);
            put(&mut b, info + 2, if channels.len() == 1 { 2 } else { c as i64 }, 2);
            put(&mut b, info + 4, rate as i64, 4);
            put(&mut b, info + 8, frames as i64, 4);
            put(&mut b, info + 0xC, frames as i64, 4);
            put(&mut b, info + 0x30, data as i64, 4);
            put(&mut b, info + 0x34, data as i64, 4);
            put(&mut b, info + 0x38, 1, 4);
            put(&mut b, info + 0x3C, loop_end as i64, 4);
            put(&mut b, info + 0x40, loop_start as i64, 4);
            for (i, &s) in ch.iter().enumerate() {
                put(&mut b, data + 2 * i, s as i64, 2);
            }
        }
        b
    }

    pub(crate) fn test_tone(frames: i32, step: i32) -> Vec<i16> {
        (0..frames).map(|i| (i * step % 2000 - 1000) as i16).collect()
    }

    fn i32_at(b: &[u8], at: usize) -> i32 {
        i32::from_le_bytes([b[at], b[at + 1], b[at + 2], b[at + 3]])
    }

    #[test]
    fn music_loop() {
        // (1000 frames: an intro of 300, then the loop to the end, as the game's songs are laid out)
        let (left, right) = (test_tone(1000, 7), test_tone(1000, 11));
        let want = Some((300, 1000));
        let pcm = decode(&test_bwav(&[&left, &right], 300, 1000, 48000)).unwrap();
        assert_eq!(pcm.frames(), 1000, "frames");
        assert_eq!(pcm.loop_, want, "the header's loop: its start, and its end the sample after its last");
        assert_eq!(&pcm.samples[..4], &[left[0], right[0], left[1], right[1]]);
        assert_eq!(decode(&test_bwav(&[&left, &right], 0, 0xFFFFFFFF, 48000)).unwrap().loop_, None, "end 0xFFFFFFFF: no loop");
        assert_eq!(decode(&test_bwav(&[&left, &right], 1000, 1000, 48000)).unwrap().loop_, None, "a loop that starts at its end is none");
        assert_eq!(decode(&test_bwav(&[&left, &right], 300, 5000, 48000)).unwrap().loop_, want, "an end past the sound is cut to it");
        let mono = decode(&test_bwav(&[&left], 300, 1000, 48000)).unwrap();
        assert_eq!(mono.loop_, want, "one channel");
        #[allow(clippy::approx_constant)]
        let lowered = (left[1] as f64 * 0.7071) as i16;
        assert_eq!(mono.samples[2], lowered, "one channel: lowered by 0.7071 on both sides");

        // the mix (the eight layers of Saria's Song share one loop) keeps it; layers with other loops have none
        let layer = decode(&test_bwav(&[&right, &left], 300, 1000, 48000)).unwrap();
        let mixed = mix(&[&pcm, &layer]).unwrap();
        assert_eq!(mixed.loop_, want, "a mix of layers with the same loop");
        let other = decode(&test_bwav(&[&right, &left], 200, 1000, 48000)).unwrap();
        assert_eq!(mix(&[&pcm, &other]).unwrap().loop_, None, "a mix of layers with other loops: none");
        let once = decode(&test_bwav(&[&right, &left], 0, 0xFFFFFFFF, 48000)).unwrap();
        assert_eq!(mix(&[&pcm, &once]).unwrap().loop_, None, "a mix with a layer that does not loop: none");
        assert_eq!(normalize(&pcm, DEFAULT_PEAK).unwrap().loop_, want, "normalized");
        assert_eq!(gain(&pcm, 0.5).loop_, want, "made quieter");
        assert_eq!(mixed.peak(), (0.7 * 32767.0) as i32, "the loudest sample at 70 %");

        // the WAV: the 44-byte header and the samples at 44 as before, then a smpl chunk with the loop, its last sample in
        let wav = to_wav(&mixed);
        let data = mixed.samples.len() * 2;
        assert_eq!(wav.len(), 44 + data + SMPL_CHUNK_SIZE as usize, "length with the smpl chunk");
        assert_eq!(&wav[0..4], b"RIFF");
        assert_eq!(i32_at(&wav, 4), wav.len() as i32 - 8, "the RIFF size takes the smpl chunk in");
        assert_eq!(&wav[36..40], b"data", "the data chunk where it was");
        assert_eq!(i32_at(&wav, 40), data as i32, "data size");
        assert_eq!(from_wav(&wav).unwrap().samples, mixed.samples, "the samples read back");
        let smpl = 44 + data;
        assert_eq!(&wav[smpl..smpl + 4], b"smpl", "smpl after the data");
        assert_eq!(i32_at(&wav, smpl + 4), 60, "smpl size: 36 and one loop");
        assert_eq!(i32_at(&wav, smpl + 8 + 8), 1_000_000_000 / 48000, "the sample period in ns");
        assert_eq!(i32_at(&wav, smpl + 8 + 12), 60, "MIDI unity note");
        assert_eq!(i32_at(&wav, smpl + 8 + 28), 1, "one loop");
        assert_eq!(i32_at(&wav, smpl + 8 + 40), 0, "forward");
        assert_eq!(i32_at(&wav, smpl + 8 + 44), 300, "loop start");
        assert_eq!(i32_at(&wav, smpl + 8 + 48), 999, "the loop's last sample");
        assert_eq!(i32_at(&wav, smpl + 8 + 56), 0, "play count 0: for ever");
        assert_eq!(from_wav(&wav).unwrap().loop_, want, "the loop read back");

        // a sound that plays once: the WAV as before (44 bytes and the samples), no smpl
        let once = decode(&test_bwav(&[&left, &right], 0, 0xFFFFFFFF, 48000)).unwrap();
        let plain = to_wav(&once);
        assert_eq!(plain.len(), 44 + once.samples.len() * 2, "no loop, no smpl chunk");
        assert_eq!(i32_at(&plain, 4), 36 + once.samples.len() as i32 * 2, "its RIFF size as before");
        assert_eq!(from_wav(&plain).unwrap().loop_, None, "read back without a loop");

        // a smpl loop that is not inside the sound, or a smpl without loops, reads as no loop
        let with = |at: usize, v: i32| {
            let mut w = wav.clone();
            w[at..at + 4].copy_from_slice(&v.to_le_bytes());
            w
        };
        assert_eq!(from_wav(&with(smpl + 8 + 48, 1000)).unwrap().loop_, None, "a loop whose last sample is past the sound");
        assert_eq!(from_wav(&with(smpl + 8 + 44, 1000)).unwrap().loop_, None, "a loop that ends before it starts");
        assert_eq!(from_wav(&with(smpl + 8 + 28, 0)).unwrap().loop_, None, "a smpl chunk with no loop");
        assert_eq!(from_wav(&wav[..smpl + 8 + 40]).unwrap().loop_, None, "a smpl chunk cut off");
    }

    #[test]
    fn refusals_and_adpcm() {
        assert!(is(&decode(b"BWAX0000000000000000").unwrap_err(), ErrorKind::InvalidData));
        let tone = test_tone(100, 7);
        let mut three = test_bwav(&[&tone], 0, 0xFFFFFFFF, 48000);
        three[0x0E] = 3;
        assert_eq!(decode(&three).unwrap_err().to_string(), "BWAV with 3 channels (one or two are decoded)");
        let slow = test_bwav(&[&tone], 0, 0xFFFFFFFF, 4000);
        assert_eq!(decode(&slow).unwrap_err().to_string(), "BWAV with a rate of 4000 and 100 samples");
        let mut cut = test_bwav(&[&tone], 0, 0xFFFFFFFF, 48000);
        cut.truncate(cut.len() - 2);
        assert_eq!(decode(&cut).unwrap_err().to_string(), "BWAV channel 0 is cut off or of an unknown codec (0)");
        assert_eq!(mix::<Pcm>(&[]).unwrap_err().to_string(), "nothing to mix");
        let a = Pcm { rate: 48000, samples: vec![1, 2], loop_: None };
        let b = Pcm { rate: 32000, samples: vec![1, 2], loop_: None };
        assert_eq!(mix(&[&a, &b]).unwrap_err().to_string(), "tracks of different rates (48000, 32000) cannot be mixed");
        assert!(is(&from_wav(b"RIFF").unwrap_err(), ErrorKind::InvalidData));
        let mut mono = to_wav(&a);
        mono[22] = 1;
        assert!(is(&from_wav(&mono).unwrap_err(), ErrorKind::NotSupported));

        // (DSP-ADPCM: one frame, coefficient pair 0 = (2048, 0): each sample is the nibble scaled, plus the last one)
        let mut adpcm = test_bwav(&[&[0i16; 14]], 0, 0xFFFFFFFF, 48000);
        let info = 0x10;
        adpcm[info] = 1; // (codec 1)
        adpcm[info + 0x10..info + 0x12].copy_from_slice(&2048i16.to_le_bytes());
        let at = u32::from_le_bytes(adpcm[info + 0x30..info + 0x34].try_into().unwrap()) as usize;
        adpcm[at] = 0x04; // (pair 0, shift 4)
        adpcm[at + 1] = 0x1F; // (samples 1, then -1)
        let pcm = decode(&adpcm).unwrap();
        // (s = 1 << 4 << 11 + 2048 * 0 -> 16; then -1 << 4 << 11 + 2048 * 16 = 0 -> 0; one channel: times 0.7071)
        assert_eq!(pcm.samples[0], 11);
        assert_eq!(pcm.samples[2], 0);
    }
}
