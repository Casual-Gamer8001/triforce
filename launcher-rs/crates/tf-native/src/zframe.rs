//! One zstd frame decoded as python-zstandard's `ZstdDecompressor().decompressobj()` decodes it (nx2/nup.py): the output of
//! each call is all the input given can make; the frame's end stops it (`eof`) and what follows is not read; a zstd error
//! drops that call's output. Both are libzstd, with its default window limit (2^27) and the frame's checksum checked.

use zstd::stream::raw::{Decoder, InBuffer, Operation, OutBuffer};

/// A decoding error (python-zstandard's ZstdError).
#[derive(Debug)]
pub struct ZstdError(pub String);

pub struct Dobj {
    dec: Decoder<'static>,
    buf: Vec<u8>,
    /// The frame ended: nothing more is decoded.
    pub eof: bool,
}

impl Dobj {
    pub fn new() -> Result<Dobj, ZstdError> {
        Ok(Dobj { dec: Decoder::new().map_err(|e| ZstdError(e.to_string()))?, buf: vec![0u8; 1 << 17], eof: false })
    }

    /// Ready for a new frame, as a new decompressobj is (libzstd's session reset: its window limit and other parameters
    /// stay the defaults), its context and buffer kept: a thread decodes 186,000 members without allocating each time.
    pub fn reset(&mut self) -> Result<(), ZstdError> {
        self.dec.reinit().map_err(|e| ZstdError(e.to_string()))?;
        self.eof = false;
        Ok(())
    }

    /// The output `data` makes, appended to `out`. On an error `out` is left as it was and the error returned.
    pub fn decompress(&mut self, data: &[u8], out: &mut Vec<u8>) -> Result<(), ZstdError> {
        let start = out.len();
        let mut input = InBuffer::around(data);
        while !self.eof {
            let mut ob = OutBuffer::around(&mut self.buf[..]);
            let hint = match self.dec.run(&mut input, &mut ob) {
                Ok(h) => h,
                Err(e) => {
                    out.truncate(start);
                    return Err(ZstdError(e.to_string()));
                }
            };
            let made = ob.pos();
            out.extend_from_slice(&self.buf[..made]);
            if hint == 0 {
                self.eof = true;
                break;
            }
            if input.pos() >= data.len() && made < self.buf.len() {
                break;
            }
        }
        Ok(())
    }
}

/// The content size a zstd frame header states (head: its first 18 bytes or fewer), None when it states none
/// (nup.py frame_content_size).
pub fn frame_content_size(head: &[u8]) -> Option<u64> {
    if head.len() < 18 || head[..4] != ZSTD {
        return None;
    }
    let fhd = head[4];
    let single = (fhd >> 5) & 1;
    let at = 5 + if single == 1 { 0 } else { 1 } + [0usize, 1, 2, 4][(fhd & 3) as usize];
    let n = [if single == 1 { 1usize } else { 0 }, 2, 4, 8][(fhd >> 6) as usize];
    if n == 0 {
        return None;
    }
    let mut size = 0u64;
    for (i, b) in head[at..at + n].iter().enumerate() {
        size |= (*b as u64) << (8 * i);
    }
    Some(if n == 2 { size + 256 } else { size })
}

pub const ZSTD: [u8; 4] = [0x28, 0xb5, 0x2f, 0xfd];

/// Whether a file starts as zstd data: a frame, or a skippable frame (magic 0x184D2A50 to 0x184D2A5F) (nup.py zstd_start).
pub fn zstd_start(head: &[u8]) -> bool {
    head == ZSTD || (head.len() == 4 && head[1..] == [0x2a, 0x4d, 0x18] && head[0] & 0xf0 == 0x50)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn content_size_forms() {
        let packed = zstd::bulk::compress(&vec![7u8; 1000], 3).unwrap();
        let mut head = packed.clone();
        head.resize(18.max(head.len()), 0);
        assert_eq!(frame_content_size(&head[..18]), Some(1000));
        assert_eq!(frame_content_size(b"not zstd at all, no"), None);
        assert_eq!(frame_content_size(&head[..10]), None);
    }

    #[test]
    fn stops_at_the_frame_end_and_keeps_the_rest_unread() {
        let data: Vec<u8> = (0..300_000u32).map(|i| (i * 7 % 251) as u8).collect();
        let mut stream = zstd::bulk::compress(&data, 3).unwrap();
        stream.extend_from_slice(b"the next member's bytes");
        let mut d = Dobj::new().unwrap();
        let mut out = Vec::new();
        for chunk in stream.chunks(4096) {
            if d.eof {
                break;
            }
            d.decompress(chunk, &mut out).unwrap();
        }
        assert!(d.eof);
        assert_eq!(out, data);
    }

    #[test]
    fn a_reset_decoder_is_a_new_one() {
        let a: Vec<u8> = (0..200_000u32).map(|i| (i % 7) as u8).collect();
        let b = b"the second member".repeat(100);
        let mut d = Dobj::new().unwrap();
        let mut out = Vec::new();
        let mut half = zstd::bulk::compress(&a, 3).unwrap();
        half.truncate(half.len() / 2);
        d.decompress(&half, &mut out).unwrap(); // (a frame left halfway: an error or a cut member)
        assert!(!d.eof);
        d.reset().unwrap();
        out.clear();
        d.decompress(&zstd::bulk::compress(&b, 3).unwrap(), &mut out).unwrap();
        assert!(d.eof);
        assert_eq!(out, b);
        let mut bad = ZSTD.to_vec();
        bad.extend_from_slice(&[0xff; 40]);
        assert!(d.decompress(&bad, &mut out).is_ok(), "after its frame's end a decoder reads nothing more");
        d.reset().unwrap();
        assert!(d.decompress(&bad, &mut out).is_err());
        d.reset().unwrap();
        out.clear();
        d.decompress(&zstd::bulk::compress(&a, 3).unwrap(), &mut out).unwrap();
        assert_eq!(out, a);
    }

    #[test]
    fn an_error_drops_that_calls_output() {
        let mut d = Dobj::new().unwrap();
        let mut out = b"kept".to_vec();
        let mut bad = ZSTD.to_vec();
        bad.extend_from_slice(&[0xff; 40]);
        assert!(d.decompress(&bad, &mut out).is_err());
        assert_eq!(out, b"kept");
    }

    #[test]
    fn zstd_start_forms() {
        assert!(zstd_start(&ZSTD));
        assert!(zstd_start(&[0x5a, 0x2a, 0x4d, 0x18]));
        assert!(!zstd_start(&[0x00, 0x2a, 0x4d, 0x18]));
        assert!(!zstd_start(&[0, 0, 0, 0]));
        assert!(!zstd_start(&ZSTD[..3]));
    }
}
