//! A `.nup` package read as `nx2/nup.py`'s `Nup` reads it (not strict: the listing and the extraction; `--verify` stays
//! Python's), with its checks and its messages. The layout is in nup.py's docstring.
//!
//! What differs, on purpose: each thread reads the package through its own handle, at an offset (nup.py reads through one,
//! from where it stands); a damaged table of contents (an index past a table, a folder that holds itself) is said, where
//! Python stopped on an IndexError or RecursionError.

use std::fs::File;
use std::io;
use std::path::Path;

use crate::zframe::{frame_content_size, Dobj, ZSTD};
use crate::Exit;

/// A file record: name offset and length in the strings, size, data offset, stored size, codec (0 raw, 1 zstd).
#[derive(Clone, Copy, Debug)]
pub struct Rec {
    pub no: u32,
    pub nl: u32,
    pub size: u64,
    pub off: u64,
    pub stored: u64,
    pub codec: u8,
}

#[derive(Clone, Copy, Debug)]
pub struct Title {
    pub index: usize,
    pub id: u64,
    pub root: u32,
    pub exefs: u32,
    pub romfs: u32,
    pub version: u32,
}

pub struct Nup {
    /// The package's path as it was given (what nup.py's messages print).
    pub given: String,
    pub file_size: u64,
    pub nd: u64,
    pub nf: u64,
    pub titles: Vec<Title>,
    strings: Vec<u8>,
    dirs: Vec<[u32; 4]>,
    pub files: Vec<Rec>,
    kids: Vec<u32>,
}

/// (Windows) a read refused because another program holds part of the file: ERROR_SHARING_VIOLATION, ERROR_LOCK_VIOLATION
const LOCKED: [i32; 2] = [32, 33];

/// (Windows) a drive that cannot give back what it holds
fn drive_error(code: i32) -> Option<&'static str> {
    Some(match code {
        21 => "the drive is not ready (unplugged, or asleep)",
        23 => "a read failed its data check",
        27 => "the drive could not find a sector",
        30 => "the drive could not read",
        31 => "the drive stopped responding",
        1117 => "the drive reported an I/O error",
        1392 => "the file is corrupted and unreadable",
        _ => return None,
    })
}

/// The system's own words for an error, without Rust's " (os error N)" (Python's strerror).
fn strerror(e: &io::Error) -> String {
    let s = e.to_string();
    match s.rfind(" (os error ") {
        Some(i) if s.ends_with(')') => s[..i].to_string(),
        _ => s,
    }
}

/// What to say when the .nup could not be read at byte `at`, in plain words with what to do (nup.py unreadable).
pub fn unreadable(name: &str, at: u64, size: Option<u64>, error: &io::Error) -> String {
    let code = if cfg!(windows) { error.raw_os_error() } else { None };
    let place = match size {
        Some(s) if s > 0 => format!("{} at {} of {} MB", name, at >> 20, s >> 20),
        _ => format!("{} at {} MB", name, at >> 20),
    };
    let said = match code {
        Some(c) => format!(" (Windows error {})", c),
        None => format!(" ({})", strerror(error)),
    };
    if let Some(c) = code {
        if LOCKED.contains(&c) {
            return format!(
                "Windows would not let the build read {}: another program has that part of the file locked{}. A backup \
                 or sync program, or a virus scan, can do this. Close it and build again, or copy the .nup to another \
                 folder and build from the copy.",
                place, said
            );
        }
    }
    #[cfg(unix)]
    let eio = code.is_none() && error.raw_os_error() == Some(libc::EIO);
    #[cfg(not(unix))]
    let eio = false;
    let drive = code.and_then(drive_error);
    if drive.is_some() || eio {
        return format!(
            "Your drive could not read {}: {}{}. Copy the .nup to another drive and build from the copy. If Windows \
             cannot copy it either, that part of the drive is damaged: check the drive for errors, or dump the game \
             again onto another drive.",
            place,
            drive.unwrap_or("the drive reported an I/O error"),
            said
        );
    }
    format!(
        "The build could not read {}{}. Close any program that may be using the file and build again, or copy the \
         .nup to another drive and build from the copy.",
        place, said
    )
}

/// bytes as Python's repr writes them (b'...'), for nup.py's "not a NUP package (magic %r)".
pub fn bytes_repr(b: &[u8]) -> String {
    let quote = if b.contains(&b'\'') && !b.contains(&b'"') { b'"' } else { b'\'' };
    let mut out = String::from("b");
    out.push(quote as char);
    for &c in b {
        match c {
            b'\\' => out.push_str("\\\\"),
            b'\t' => out.push_str("\\t"),
            b'\n' => out.push_str("\\n"),
            b'\r' => out.push_str("\\r"),
            c if c == quote => {
                out.push('\\');
                out.push(c as char);
            }
            0x20..=0x7e => out.push(c as char),
            c => out.push_str(&format!("\\x{:02x}", c)),
        }
    }
    out.push(quote as char);
    out
}

fn u32_at(b: &[u8], at: usize) -> Option<u32> {
    b.get(at..at + 4).map(|s| u32::from_le_bytes(s.try_into().unwrap()))
}

fn u64_at(b: &[u8], at: usize) -> Option<u64> {
    b.get(at..at + 8).map(|s| u64::from_le_bytes(s.try_into().unwrap()))
}

fn damaged_toc() -> Exit {
    Exit("the .nup's table of contents is damaged (a table goes past its end): dump the game again".into())
}

/// The package's file name, as os.path.basename gives it.
pub fn base_name(given: &str) -> String {
    given.rsplit(|c| c == '/' || (cfg!(windows) && c == '\\')).next().unwrap_or(given).to_string()
}

/// A reader of the package, one per thread: reads at an offset as nup.py's `_data` reads (all that is asked, or what is
/// there before the end), and says a refused read as it does.
pub struct Src {
    file: File,
    name: String,
}

impl Src {
    pub fn open(path: &Path, given: &str) -> io::Result<Src> {
        Ok(Src { file: File::open(path)?, name: base_name(given) })
    }

    pub fn size(&self) -> Option<u64> {
        self.file.metadata().ok().map(|m| m.len())
    }

    /// Up to n bytes from `at` into the start of `buf` (grown to n when shorter, never shrunk: a thread's buffer is
    /// zeroed once, not at every read): how many, fewer than n only at the end of the file.
    pub fn read_into(&self, at: u64, n: usize, buf: &mut Vec<u8>) -> Result<usize, Exit> {
        if buf.len() < n {
            buf.resize(n, 0);
        }
        let mut got = 0usize;
        while got < n {
            match read_at(&self.file, &mut buf[got..n], at + got as u64) {
                Ok(0) => break,
                Ok(k) => got += k,
                Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                Err(e) => return Err(Exit(unreadable(&self.name, at + got as u64, self.size(), &e))),
            }
        }
        Ok(got)
    }

    /// Up to n bytes from `at`, as a Vec of what was there.
    pub fn read_at(&self, at: u64, n: usize, buf: &mut Vec<u8>) -> Result<(), Exit> {
        let got = self.read_into(at, n, buf)?;
        buf.truncate(got);
        Ok(())
    }
}

#[cfg(windows)]
fn read_at(f: &File, buf: &mut [u8], at: u64) -> io::Result<usize> {
    use std::os::windows::fs::FileExt;
    match f.seek_read(buf, at) {
        Err(e) if e.raw_os_error() == Some(38) => Ok(0), // ERROR_HANDLE_EOF: a read that starts past the end
        r => r,
    }
}

#[cfg(unix)]
fn read_at(f: &File, buf: &mut [u8], at: u64) -> io::Result<usize> {
    use std::os::unix::fs::FileExt;
    f.read_at(buf, at)
}

impl Nup {
    /// nup.py's `Nup(path)`: the header and the table of contents read, the package's size checked against its header.
    pub fn open(path: &Path, given: &str) -> Result<Nup, Exit> {
        let src = Src::open(path, given).map_err(|e| Exit(format!("{}: {}", given, e)))?;
        let mut h = Vec::new();
        src.read_at(0, 0x80, &mut h)?;
        if h.get(..4) != Some(b"NUP\x01") {
            return Err(Exit(format!("{}: not a NUP package (magic {})", given, bytes_repr(&h[..h.len().min(4)]))));
        }
        let file_size = u64_at(&h, 0x40).ok_or_else(|| Exit("truncated NUP header".into()))?;
        let have = src.size().unwrap_or(0);
        if file_size != 0 && have < file_size {
            return Err(Exit(format!(
                "the .nup file is incomplete: it is {} MB, its header says {} MB. Download or copy it again \
                 (wait for the download to finish) and check that the drive had room",
                have >> 20,
                file_size >> 20
            )));
        }
        let mut t = Vec::new();
        src.read_at(0x80, 0x30, &mut t)?;
        if t.get(..4) != Some(b"TOC\x01") {
            return Err(Exit(format!("{}: no TOC at 0x80", given)));
        }
        let nt = u32_at(&t, 4).ok_or_else(damaged_toc)? as u64;
        let nd = u64_at(&t, 8).ok_or_else(damaged_toc)?;
        let nf = u64_at(&t, 16).ok_or_else(damaged_toc)?;
        let soff = u64_at(&t, 24).ok_or_else(damaged_toc)?;
        let ssz = u64_at(&t, 32).ok_or_else(damaged_toc)?;
        let big = |v: u64| v > (1u64 << 40);
        if big(nt) || big(nd) || big(nf) || big(soff) || big(ssz) {
            return Err(damaged_toc());
        }
        let dirs_at = 0x80 + 0x30 + 0x40 * nt;
        let files_at = dirs_at + 24 * nd;
        let kids_at = files_at + 80 * nf;
        let strings_at = 0x80 + soff;
        let meta_len = strings_at + ssz;
        if meta_len > have || strings_at < kids_at {
            return Err(damaged_toc());
        }
        let mut meta = Vec::new();
        src.read_at(0, meta_len as usize, &mut meta)?;
        if (meta.len() as u64) < meta_len {
            return Err(damaged_toc());
        }
        let strings = meta[strings_at as usize..meta_len as usize].to_vec();
        let mut titles = Vec::with_capacity(nt as usize);
        for i in 0..nt as usize {
            let o = 0xb0 + 0x40 * i;
            titles.push(Title {
                index: i,
                id: u64_at(&meta, o).ok_or_else(damaged_toc)?,
                root: u32_at(&meta, o + 8).ok_or_else(damaged_toc)?,
                exefs: u32_at(&meta, o + 12).ok_or_else(damaged_toc)?,
                romfs: u32_at(&meta, o + 16).ok_or_else(damaged_toc)?,
                version: u32_at(&meta, o + 20).ok_or_else(damaged_toc)?,
            });
        }
        let mut dirs = Vec::with_capacity(nd as usize);
        for i in 0..nd as usize {
            let o = dirs_at as usize + 24 * i;
            dirs.push([u32_at(&meta, o).unwrap(), u32_at(&meta, o + 4).unwrap(), u32_at(&meta, o + 8).unwrap(),
                       u32_at(&meta, o + 12).unwrap()]);
        }
        let mut files = Vec::with_capacity(nf as usize);
        for i in 0..nf as usize {
            let o = files_at as usize + 80 * i;
            files.push(Rec {
                no: u32_at(&meta, o).unwrap(),
                nl: u32_at(&meta, o + 4).unwrap(),
                size: u64_at(&meta, o + 8).unwrap(),
                off: u64_at(&meta, o + 16).unwrap(),
                stored: u64_at(&meta, o + 24).unwrap(),
                codec: meta[o + 64],
            });
        }
        let nk = ((strings_at - kids_at) / 4) as usize;
        let kids = (0..nk).map(|i| u32_at(&meta, kids_at as usize + 4 * i).unwrap()).collect();
        Ok(Nup { given: given.to_string(), file_size, nd, nf, titles, strings, dirs, files, kids })
    }

    /// A name from the strings (nup.py name: UTF-8, strict).
    pub fn name(&self, off: u32, n: u32) -> Result<&str, Exit> {
        let (a, b) = (off as usize, off as usize + n as usize);
        let raw = self.strings.get(a..b.min(self.strings.len())).ok_or_else(damaged_toc)?;
        std::str::from_utf8(raw).map_err(|_| Exit("a name in the .nup is not UTF-8: dump the game again".into()))
    }

    /// (relative path, file record) for every file under folder d, in nup.py walk's order (depth first, children in order).
    pub fn walk(&self, d: u32) -> Result<Vec<(String, Rec)>, Exit> {
        let mut out = Vec::new();
        // (folder, prefix, next child); a folder that holds itself would never end
        let mut stack: Vec<(u32, String, u32)> = vec![(d, String::new(), 0)];
        while let Some(top) = stack.last_mut() {
            let dir = *self.dirs.get(top.0 as usize).ok_or_else(damaged_toc)?;
            let (first, count) = (dir[2] as usize, dir[3]);
            if top.2 >= count {
                stack.pop();
                continue;
            }
            let k = *self.kids.get(first + top.2 as usize).ok_or_else(damaged_toc)?;
            top.2 += 1;
            if (k as u64) < self.nd {
                let cd = self.dirs[k as usize];
                let prefix = format!("{}{}/", top.1, self.name(cd[0], cd[1])?);
                if stack.len() > 4096 || stack.iter().any(|s| s.0 == k) {
                    return Err(Exit("the .nup's table of contents is damaged (a folder holds itself): dump the game again".into()));
                }
                stack.push((k, prefix, 0));
            } else {
                let r = *self.files.get((k as u64 - self.nd) as usize).ok_or_else(damaged_toc)?;
                out.push((format!("{}{}", top.1, self.name(r.no, r.nl)?), r));
            }
        }
        Ok(out)
    }

    /// nup.py pick_title: the newest when none is asked for; else by index, version or title id.
    pub fn pick_title(&self, want: Option<&str>) -> Result<Title, Exit> {
        match want {
            None => self
                .titles
                .iter()
                .fold(None::<Title>, |best, t| match best {
                    Some(b) if b.version >= t.version => Some(b),
                    _ => Some(*t),
                })
                .ok_or_else(|| Exit("no title".into())),
            Some(w) => self
                .titles
                .iter()
                .find(|t| t.index.to_string() == w || t.version.to_string() == w || format!("{:016x}", t.id) == w.to_lowercase())
                .copied()
                .ok_or_else(|| Exit(format!("no title {}", w))),
        }
    }
}

/// How one member's data is read and written: the package's own reader with its buffers, one per thread.
pub struct Copier {
    pub src: Src,
    block: Vec<u8>,
    out: Vec<u8>,
    /// one decoder, reset for each frame (zframe::Dobj::reset): not allocated again for each of 186,000 members
    dobj: Dobj,
}

/// What stops a member: nup.py's SystemExit (a message), or the error of a write to the member's file.
pub enum Fail {
    Exit(Exit),
    Write(io::Error),
}

impl From<Exit> for Fail {
    fn from(e: Exit) -> Self {
        Fail::Exit(e)
    }
}

const MIB: u64 = 1 << 20;

impl Copier {
    pub fn new(src: Src) -> Result<Copier, Exit> {
        Ok(Copier { src, block: Vec::new(), out: Vec::new(), dobj: Dobj::new().map_err(|e| Exit(e.0))? })
    }

    /// A new decompressobj, as nup.py makes one for each frame.
    fn fresh_decoder(&mut self) -> Result<(), Exit> {
        self.dobj.reset().map_err(|e| Exit(e.0))
    }

    /// nup.py inner_is_zstd: whether what this frame holds is itself a zstd frame.
    fn inner_is_zstd(&mut self, r: &Rec) -> Result<bool, Exit> {
        let n = self.src.read_into(r.off, r.size.min(MIB) as usize, &mut self.block)?;
        self.fresh_decoder()?;
        self.out.clear();
        Ok(match self.dobj.decompress(&self.block[..n], &mut self.out) {
            Ok(()) => self.out.len() >= 4 && self.out[..4] == ZSTD,
            Err(_) => false, // (made with one of the game's dictionaries: the game's own file)
        })
    }

    /// nup.py is_packed: a file the package keeps compressed.
    pub fn is_packed(&mut self, r: &Rec, name: &str) -> Result<bool, Exit> {
        if r.codec == 1 {
            return Ok(true);
        }
        let n = self.src.read_into(r.off, 18, &mut self.block)?;
        let mut head = [0u8; 18];
        head[..n].copy_from_slice(&self.block[..n]);
        let head = &head[..n];
        if head.len() < 4 || head[..4] != ZSTD {
            return Ok(false);
        }
        let size = frame_content_size(head);
        if name.ends_with(".zs") && (size.is_none() || size == Some(r.size)) {
            return Ok(size == Some(r.size) && self.inner_is_zstd(r)?);
        }
        if let Some(s) = size {
            return Ok(s == r.size);
        }
        self.fresh_decoder()?;
        let (mut got, mut left, mut at) = (0u64, r.size, r.off);
        while left > 0 && got <= r.size && !self.dobj.eof {
            let n = self.src.read_into(at, left.min(MIB) as usize, &mut self.block)?;
            if n == 0 {
                break;
            }
            left -= n as u64;
            at += n as u64;
            self.out.clear();
            if self.dobj.decompress(&self.block[..n], &mut self.out).is_err() {
                return Ok(false);
            }
            got += self.out.len() as u64;
        }
        Ok(got == r.size)
    }

    /// nup.py copy_to: the file, as itself, written to `g`; `wrote` hears the size of each write.
    pub fn copy_to(&mut self, r: &Rec, name: &str, g: &mut dyn io::Write, wrote: &mut dyn FnMut(&[u8])) -> Result<(), Fail> {
        let packed = self.is_packed(r, name)?;
        let mut at = r.off;
        if packed {
            let mut left = if r.codec == 1 { r.stored } else { r.size + (1 << 16) };
            self.fresh_decoder()?;
            let d = &mut self.dobj;
            let mut got = 0u64;
            while left > 0 && !d.eof {
                let n = self.src.read_into(at, left.min(8 * MIB) as usize, &mut self.block)?;
                if n == 0 {
                    break;
                }
                left -= n as u64;
                at += n as u64;
                self.out.clear();
                if d.decompress(&self.block[..n], &mut self.out).is_err() {
                    break; // (the end of the frame, and the next file's bytes after it)
                }
                got += self.out.len() as u64;
                if got > r.size {
                    return Err(Exit(format!("a compressed file expanded past its declared size of {} bytes", r.size)).into());
                }
                g.write_all(&self.out).map_err(Fail::Write)?;
                wrote(&self.out);
            }
            if r.codec == 1 && !d.eof {
                return Err(Exit("a compressed file ends before its frame completes".into()).into());
            }
            if got != r.size {
                return Err(Exit(format!("a compressed file came out as {} bytes, {} expected", got, r.size)).into());
            }
            return Ok(());
        }
        let mut left = r.size;
        while left > 0 {
            let n = self.src.read_into(at, left.min(8 * MIB) as usize, &mut self.block)?;
            if n == 0 {
                return Err(Exit(format!(
                    "the .nup file ends early (short read at {} of {} MB): it is incomplete. Download or copy it again",
                    at >> 20,
                    self.src.size().unwrap_or(0) >> 20
                ))
                .into());
            }
            g.write_all(&self.block[..n]).map_err(Fail::Write)?;
            wrote(&self.block[..n]);
            left -= n as u64;
            at += n as u64;
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn repr_of_bytes() {
        assert_eq!(bytes_repr(b"NUP\x02"), "b'NUP\\x02'");
        assert_eq!(bytes_repr(b""), "b''");
        assert_eq!(bytes_repr(b"a'b"), "b\"a'b\"");
        assert_eq!(bytes_repr(b"\xff\x00\\x"), "b'\\xff\\x00\\\\x'");
    }

    #[test]
    fn unreadable_says_what_to_do() {
        let e = io::Error::from_raw_os_error(if cfg!(windows) { 33 } else { 13 });
        let s = unreadable("g.nup", 5 << 20, Some(100 << 20), &e);
        if cfg!(windows) {
            assert!(s.starts_with("Windows would not let the build read g.nup at 5 of 100 MB: another program"), "{}", s);
            assert!(s.contains("(Windows error 33)"));
        } else {
            assert!(s.starts_with("The build could not read g.nup at 5 of 100 MB ("), "{}", s);
        }
        let s = unreadable("g.nup", 0, None, &e);
        assert!(s.contains("g.nup at 0 MB"));
    }

    #[test]
    fn base_names() {
        assert_eq!(base_name("a/b/c.nup"), "c.nup");
        assert_eq!(base_name("c.nup"), "c.nup");
        if cfg!(windows) {
            assert_eq!(base_name(r"E:\x\y.nup"), "y.nup");
        }
    }
}
