//! Ports `launcher/Core/GameFiles/Png.cs`.
//!
//! A minimal PNG writer and reader for 8-bit RGBA images (the reader is only for comparing with reference images and for
//! tests: it takes the PNGs this writer and common tools make, colour type 6 or 2, 8 bits, not interlaced).
//!
//! The pixels and the chunks are as the C# writes them; the deflate stream inside IDAT is flate2's (miniz), not .NET's
//! zlib-ng, so the compressed bytes differ while every pixel reads back the same.

use std::io::{Read, Write};

use crate::error::{argument, err, invalid_data, not_supported, out_of_range, ErrorKind};

const SIGNATURE: [u8; 8] = [0x89, b'P', b'N', b'G', 0x0D, 0x0A, 0x1A, 0x0A];

/// .NET's `System.IO.Compression.CompressionLevel`, as the zlib levels it stands for.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Default)]
pub enum CompressionLevel {
    /// zlib's default (6).
    Optimal,
    /// The quickest (1): the C#'s default for PNGs.
    #[default]
    Fastest,
    /// Stored (0).
    NoCompression,
    /// The smallest (9).
    SmallestSize,
}

impl CompressionLevel {
    fn zlib(self) -> flate2::Compression {
        match self {
            CompressionLevel::Optimal => flate2::Compression::new(6),
            CompressionLevel::Fastest => flate2::Compression::new(1),
            CompressionLevel::NoCompression => flate2::Compression::new(0),
            CompressionLevel::SmallestSize => flate2::Compression::new(9),
        }
    }
}

/// An RGBA8 image (width * height * 4 bytes, rows top to bottom) as a PNG file's bytes, at the fastest compression. Each
/// row is filtered with "Sub", which keeps the zlib step quick and the file reasonably small.
pub fn encode(rgba: &[u8], width: i32, height: i32) -> anyhow::Result<Vec<u8>> {
    encode_with(rgba, width, height, CompressionLevel::Fastest)
}

/// `encode` at a chosen compression level.
pub fn encode_with(rgba: &[u8], width: i32, height: i32, level: CompressionLevel) -> anyhow::Result<Vec<u8>> {
    if width < 0 || height < 0 || (rgba.len() as i64) < width as i64 * height as i64 * 4 {
        return Err(argument("the image is smaller than width * height * 4 bytes"));
    }
    let (w, h) = (width as usize, height as usize);
    if w == 0 && h > 0 {
        // (the C# copies a row's first pixel, which a row of none has not)
        return Err(out_of_range());
    }
    let stride = w * 4;
    let mut raw = vec![0u8; (stride + 1) * h];
    for (y, out) in raw.chunks_exact_mut(stride + 1).enumerate() {
        let row = &rgba[y * stride..(y + 1) * stride];
        out[0] = 1; // (filter: Sub)
        out[1..5].copy_from_slice(&row[..4]);
        for x in 4..stride {
            out[1 + x] = row[x].wrapping_sub(row[x - 4]);
        }
    }
    let mut z = flate2::write::ZlibEncoder::new(Vec::with_capacity(raw.len() / 2 + 64), level.zlib());
    z.write_all(&raw)?;
    let idat = z.finish()?;

    let mut png = Vec::with_capacity(idat.len() + 64);
    png.extend_from_slice(&SIGNATURE);
    let mut header = [0u8; 13];
    header[..4].copy_from_slice(&width.to_be_bytes());
    header[4..8].copy_from_slice(&height.to_be_bytes());
    header[8] = 8; // bit depth
    header[9] = 6; // RGBA
    header[10] = 0; // deflate
    header[11] = 0; // adaptive filtering
    header[12] = 0; // not interlaced
    chunk(&mut png, b"IHDR", &header);
    chunk(&mut png, b"IDAT", &idat);
    chunk(&mut png, b"IEND", &[]);
    Ok(png)
}

fn chunk(s: &mut Vec<u8>, tag: &[u8; 4], payload: &[u8]) {
    s.extend_from_slice(&(payload.len() as i32).to_be_bytes());
    s.extend_from_slice(tag);
    s.extend_from_slice(payload);
    let c = crc(crc(0xFFFFFFFF, tag), payload) ^ 0xFFFFFFFF;
    s.extend_from_slice(&c.to_be_bytes());
}

const fn make_crc_table() -> [u32; 256] {
    let mut t = [0u32; 256];
    let mut n = 0;
    while n < 256 {
        let mut c = n as u32;
        let mut k = 0;
        while k < 8 {
            c = if (c & 1) != 0 { 0xEDB88320 ^ (c >> 1) } else { c >> 1 };
            k += 1;
        }
        t[n] = c;
        n += 1;
    }
    t
}

static CRC_TABLE: [u32; 256] = make_crc_table();

/// The CRC-32 PNG chunks carry (zlib's), continued over more bytes.
fn crc(mut crc: u32, bytes: &[u8]) -> u32 {
    for &b in bytes {
        crc = CRC_TABLE[((crc ^ b as u32) & 0xFF) as usize] ^ (crc >> 8);
    }
    crc
}

fn i32_be(b: &[u8], at: usize) -> anyhow::Result<i32> {
    b.get(at..at + 4).map(|s| i32::from_be_bytes([s[0], s[1], s[2], s[3]])).ok_or_else(out_of_range)
}

/// A PNG decoded to RGBA8 (8-bit RGBA or RGB, not interlaced): (width, height, rgba).
pub fn decode(png: &[u8]) -> anyhow::Result<(i32, i32, Vec<u8>)> {
    if png.len() < 33 || png[..8] != SIGNATURE {
        return Err(invalid_data("not a PNG file"));
    }
    let (mut width, mut height, mut channels) = (0i32, 0i32, 4usize);
    let mut idat = Vec::new();
    let mut at = 8usize;
    while at + 8 <= png.len() {
        let n = i32_be(png, at)?;
        if n < 0 || at + 8 + n as usize > png.len() {
            return Err(out_of_range());
        }
        let tag = &png[at + 4..at + 8];
        let body = &png[at + 8..at + 8 + n as usize];
        if tag == b"IHDR" {
            width = i32_be(body, 0)?;
            height = i32_be(body, 4)?;
            if body.len() < 13 {
                return Err(out_of_range());
            }
            if body[8] != 8 || (body[9] != 6 && body[9] != 2) || body[12] != 0 {
                return Err(not_supported("only 8-bit RGB/RGBA PNGs without interlacing are read"));
            }
            channels = if body[9] == 6 { 4 } else { 3 };
        } else if tag == b"IDAT" {
            idat.extend_from_slice(body);
        } else if tag == b"IEND" {
            break;
        }
        at += 12 + n as usize;
    }
    if width < 0 || height < 0 {
        return Err(err(ErrorKind::OutOfRange, "Arithmetic operation resulted in an overflow."));
    }
    let (w, h) = (width as usize, height as usize);
    let stride = w * channels;
    let mut raw = vec![0u8; (stride + 1) * h];
    flate2::read::ZlibDecoder::new(&idat[..]).read_exact(&mut raw).map_err(|e| match e.kind() {
        std::io::ErrorKind::UnexpectedEof => err(ErrorKind::EndOfStream, "Unable to read beyond the end of the stream."),
        _ => invalid_data(e.to_string()),
    })?;

    let mut pixels = vec![0u8; stride * h];
    for y in 0..h {
        let filter = raw[y * (stride + 1)];
        let src = &raw[y * (stride + 1) + 1..(y + 1) * (stride + 1)];
        let (done, rest) = pixels.split_at_mut(y * stride);
        let dst = &mut rest[..stride];
        let up: &[u8] = if y > 0 { &done[(y - 1) * stride..] } else { &[] };
        if filter > 4 {
            if stride > 0 {
                return Err(invalid_data(format!("PNG filter {filter}")));
            }
            continue;
        }
        for x in 0..stride {
            let a = if x >= channels { dst[x - channels] as i32 } else { 0 };
            let b = if y > 0 { up[x] as i32 } else { 0 };
            let c = if x >= channels && y > 0 { up[x - channels] as i32 } else { 0 };
            let p = match filter {
                0 => 0,
                1 => a,
                2 => b,
                3 => (a + b) / 2,
                _ => paeth(a, b, c),
            };
            dst[x] = src[x].wrapping_add(p as u8);
        }
    }
    if channels == 4 {
        return Ok((width, height, pixels));
    }
    let mut rgba = vec![0u8; w * h * 4];
    for (o, p) in rgba.chunks_exact_mut(4).zip(pixels.chunks_exact(3)) {
        o[..3].copy_from_slice(p);
        o[3] = 255;
    }
    Ok((width, height, rgba))
}

fn paeth(a: i32, b: i32, c: i32) -> i32 {
    let p = a + b - c;
    let (pa, pb, pc) = ((p - a).abs(), (p - b).abs(), (p - c).abs());
    if pa <= pb && pa <= pc {
        a
    } else if pb <= pc {
        b
    } else {
        c
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::error::is;

    #[test]
    fn round_trip_and_refusals() {
        let (w, h) = (7, 5);
        let rgba: Vec<u8> = (0..w * h * 4).map(|i| (i * 37 % 256) as u8).collect();
        for level in [CompressionLevel::Fastest, CompressionLevel::Optimal, CompressionLevel::NoCompression, CompressionLevel::SmallestSize] {
            let png = encode_with(&rgba, w, h, level).unwrap();
            assert_eq!(&png[..8], &SIGNATURE);
            assert_eq!(&png[12..16], b"IHDR");
            assert_eq!(decode(&png).unwrap(), (w, h, rgba.clone()));
        }
        assert_eq!(crc(0xFFFFFFFF, b"IEND") ^ 0xFFFFFFFF, 0xAE426082);
        let e = encode(&rgba[..10], w, h).unwrap_err();
        assert!(is(&e, ErrorKind::Argument) && e.to_string() == "the image is smaller than width * height * 4 bytes");
        assert!(is(&decode(&[0u8; 40]).unwrap_err(), ErrorKind::InvalidData));
    }

    #[test]
    fn reads_rgb_and_every_filter() {
        // (a 3 x 2 RGB image, row 0 with filter Up (no row above: as is), row 1 with Paeth, then Average)
        let pixels = [10u8, 20, 30, 40, 50, 60, 70, 80, 90, 15, 25, 35, 45, 55, 65, 75, 85, 95];
        for filters in [[2u8, 4], [3, 3], [0, 1], [4, 2]] {
            let mut raw = Vec::new();
            for (y, &f) in filters.iter().enumerate() {
                raw.push(f);
                let stride = 9;
                for x in 0..stride {
                    let cur = pixels[y * stride + x] as i32;
                    let a = if x >= 3 { pixels[y * stride + x - 3] as i32 } else { 0 };
                    let b = if y > 0 { pixels[(y - 1) * stride + x] as i32 } else { 0 };
                    let c = if x >= 3 && y > 0 { pixels[(y - 1) * stride + x - 3] as i32 } else { 0 };
                    let p = match f {
                        0 => 0,
                        1 => a,
                        2 => b,
                        3 => (a + b) / 2,
                        _ => paeth(a, b, c),
                    };
                    raw.push((cur - p) as u8);
                }
            }
            let mut z = flate2::write::ZlibEncoder::new(Vec::new(), flate2::Compression::default());
            z.write_all(&raw).unwrap();
            let idat = z.finish().unwrap();
            let mut png = SIGNATURE.to_vec();
            let mut header = [0u8; 13];
            header[..4].copy_from_slice(&3i32.to_be_bytes());
            header[4..8].copy_from_slice(&2i32.to_be_bytes());
            header[8] = 8;
            header[9] = 2;
            chunk(&mut png, b"IHDR", &header);
            chunk(&mut png, b"IDAT", &idat);
            chunk(&mut png, b"IEND", &[]);
            let (w, h, rgba) = decode(&png).unwrap();
            assert_eq!((w, h), (3, 2));
            for i in 0..6 {
                assert_eq!(&rgba[i * 4..i * 4 + 4], &[pixels[i * 3], pixels[i * 3 + 1], pixels[i * 3 + 2], 255], "{filters:?} {i}");
            }
        }
    }
}
