//! Ports `launcher/Core/GameFiles/NupSource.cs`.
//!
//! A .nup package: a decrypted Switch 2 dump in one file, holding one or more titles (the game, its update), each with an
//! exefs/ and a romfs/ tree. Ported from nx2/nup.py (the reader the build uses); the layout, as worked out there
//! (little-endian):
//!
//! ```text
//!   0x000  "NUP\x01"; u64 TOC offset at +0x08, u64 TOC size at +0x10, u64 blob offset at +0x38, u64 file size at +0x40
//!   0x080  "TOC\x01", u32 titles, u64 dirs, u64 files, u64 strings offset (from 0x80), u64 strings size
//!   0x0b0  titles, 0x40 each: u64 title id, u32 root dir, u32 exefs dir, u32 romfs dir, u32 version, ...
//!   then   dirs, 24 bytes each: u32 name offset, u32 name length, u32 first child, u32 children, u64 0
//!   then   files, 80 bytes each: u32 name offset, u32 name length, u64 size, u64 data offset, u64 stored size,
//!          32-byte hash, u8 codec (0 raw, 1 zstd), u8 flags, u16 reserved, 12 bytes reserved
//!   then   the child list, u32 each: a node index; below the dir count a dir, else (index - dirs) a file
//!   then   the name strings (not 0-terminated)
//! ```
//!
//! A file's data is stored as is at its data offset, or as a zstd frame whose content is the file (codec 1; in older
//! packages codec 0 with a frame whose stated content size is the file's size). A romfs .zs file is zstd in the game too:
//! that one is not unpacked here (Zs does it, with the game's dictionaries).
//!
//! The package is opened for reading only (shared for reading only) and never written. Opening reads the header and maps
//! the index; no file data is read until a file is asked for.

use std::collections::{BTreeSet, HashMap};
use std::fmt;
use std::fs::File;
use std::io::{self, Read};
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};

use memmap2::{Mmap, MmapOptions};
use zstd::zstd_safe;

use crate::error::{err, invalid_data, zstd_code, ErrorKind};
use crate::i_game_source::{full_path, game_source, ticks, IGameSource};
use crate::zs::MAX_UNPACKED;

const ZSTD_MAGIC: [u8; 4] = [0x28, 0xB5, 0x2F, 0xFD];
const NONE: u32 = 0xFFFF_FFFF;

/// One title in a .nup package: the base game or an update.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct NupTitle {
    /// Its place in the package's title table.
    pub index: i32,
    /// The title id.
    pub id: u64,
    /// Its version (for this game, 131072 is 2.0.0).
    pub version: u32,
}

impl NupTitle {
    /// The title id as the Switch writes it (16 hex digits).
    pub fn id_hex(&self) -> String {
        format!("{:016x}", self.id)
    }
}

impl fmt::Display for NupTitle {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{} v{}", self.id_hex(), self.version)
    }
}

/// Reads romfs files out of a .nup package. The newest title (the update) is looked in first, then the others.
pub struct NupSource {
    path: PathBuf,
    file: File,
    index: Mmap,
    length: i64,
    written: i64,
    dir_count: u32,
    file_count: u32,
    dirs_at: i64,
    files_at: i64,
    kids_at: i64,
    strings_at: i64,
    trees: Vec<(u32, u32, u32)>,
    titles: Vec<NupTitle>,
    // (each folder's children by name, made the first time the folder is looked into)
    children: Mutex<HashMap<u32, Arc<HashMap<String, u32>>>>,
}

/// A read at a place in the file, safe beside other threads' reads (RandomAccess.Read).
fn read_at(file: &File, buf: &mut [u8], offset: u64) -> io::Result<usize> {
    #[cfg(windows)]
    {
        std::os::windows::fs::FileExt::seek_read(file, buf, offset)
    }
    #[cfg(unix)]
    {
        std::os::unix::fs::FileExt::read_at(file, buf, offset)
    }
}

/// As many bytes as there are at `offset`, up to `buf`'s length.
fn read_full(file: &File, buf: &mut [u8], offset: u64) -> io::Result<usize> {
    let mut done = 0;
    while done < buf.len() {
        let n = read_at(file, &mut buf[done..], offset + done as u64)?;
        if n == 0 {
            break;
        }
        done += n;
    }
    Ok(done)
}

fn open_shared_read(path: &Path) -> io::Result<File> {
    let mut o = std::fs::OpenOptions::new();
    o.read(true);
    #[cfg(windows)]
    {
        use std::os::windows::fs::OpenOptionsExt;
        // (FileShare.Read, FileOptions.RandomAccess)
        o.share_mode(1).custom_flags(0x1000_0000);
    }
    o.open(path)
}

fn le_u32(b: &[u8], at: usize) -> u32 {
    u32::from_le_bytes([b[at], b[at + 1], b[at + 2], b[at + 3]])
}

fn le_u64(b: &[u8], at: usize) -> u64 {
    u64::from_le_bytes(b[at..at + 8].try_into().expect("8 bytes"))
}

impl NupSource {
    /// Opens a package: reads its header and maps its index. InvalidData for a file that is not a whole .nup.
    pub fn new(path: &Path) -> anyhow::Result<NupSource> {
        let path = full_path(path)?;
        let file = match open_shared_read(&path) {
            Ok(f) => f,
            Err(e) if e.kind() == io::ErrorKind::NotFound => {
                return Err(err(ErrorKind::FileNotFound, format!("Could not find file '{}'.", path.display())))
            }
            Err(e) => return Err(e.into()),
        };
        let meta = file.metadata()?;
        let length = meta.len() as i64;
        let written = ticks(meta.modified()?);
        let shown = path.display().to_string();

        let mut head = [0u8; 0xB0];
        if read_at(&file, &mut head, 0)? != head.len() || &head[..4] != b"NUP\x01" {
            return Err(invalid_data(format!("{shown} is not a .nup package")));
        }
        let declared = le_u64(&head, 0x40) as i64;
        // (a package that ends early, a download or copy that did not finish: said now, with the sizes)
        if declared != 0 && length < declared {
            return Err(invalid_data(format!(
                "The .nup file is incomplete: it is {} MB, its header says {} MB. Copy or download it again.",
                length >> 20,
                declared >> 20
            )));
        }
        if &head[0x80..0x84] != b"TOC\x01" {
            return Err(invalid_data(format!("{shown}: no table of contents at 0x80")));
        }
        let title_count = le_u32(&head, 0x84);
        let nd = le_u64(&head, 0x88);
        let nf = le_u64(&head, 0x90);
        let strings_offset = le_u64(&head, 0x98);
        let strings_size = le_u64(&head, 0xA0);
        if title_count == 0 || title_count > 64 || nd > i32::MAX as u64 || nf > i32::MAX as u64 {
            return Err(invalid_data(format!("{shown}: the table of contents makes no sense")));
        }
        let dir_count = nd as u32;
        let file_count = nf as u32;
        let dirs_at = 0xB0 + 0x40 * title_count as i64;
        let files_at = dirs_at + 24 * dir_count as i64;
        let kids_at = files_at + 80 * file_count as i64;
        let strings_at = 0x80i64.wrapping_add(strings_offset as i64);
        let index_end = strings_at.wrapping_add(strings_size as i64);
        if strings_at < kids_at || index_end > length || index_end < strings_at {
            return Err(invalid_data(format!("{shown}: the table of contents runs past the end of the file")));
        }

        // (the index is mapped, not read: only the pages a lookup touches are read from the disk)
        // SAFETY: the file is opened shared for reading only, so no other program may change it while it is mapped.
        let index = unsafe { MmapOptions::new().len(index_end as usize).map(&file)? };

        let mut titles = Vec::with_capacity(title_count as usize);
        let mut trees = Vec::with_capacity(title_count as usize);
        for i in 0..title_count as usize {
            let at = 0xB0 + 0x40 * i;
            titles.push(NupTitle { index: i as i32, id: le_u64(&index, at), version: le_u32(&index, at + 20) });
            trees.push((le_u32(&index, at + 8), le_u32(&index, at + 12), le_u32(&index, at + 16)));
        }
        crate::dotnet_sort::sort_by(&mut titles, |a, b| b.version.cmp(&a.version));

        Ok(NupSource {
            path,
            file,
            index,
            length,
            written,
            dir_count,
            file_count,
            dirs_at,
            files_at,
            kids_at,
            strings_at,
            trees,
            titles,
            children: Mutex::new(HashMap::new()),
        })
    }

    /// The package's file.
    pub fn path(&self) -> &Path {
        &self.path
    }

    /// The titles in the package, newest version first (the update before the base game).
    pub fn titles(&self) -> &[NupTitle] {
        &self.titles
    }

    /// The newest title's version: the game version the player has (for this game, 131072 is 2.0.0).
    pub fn version(&self) -> u32 {
        self.titles[0].version
    }

    // ---- the index ----

    fn u32_at(&self, at: i64) -> u32 {
        le_u32(&self.index, at as usize)
    }

    fn u64_at(&self, at: i64) -> u64 {
        le_u64(&self.index, at as usize)
    }

    fn name(&self, offset: u32, count: u32) -> anyhow::Result<String> {
        // ((Triforce, 11-26) a name inside the strings area and of a name's length: a damaged index made each read a megabyte)
        let at = self.strings_at + offset as i64;
        if count > 1024 || at + count as i64 > self.index.len() as i64 {
            return Err(invalid_data("the package's index names something outside its names"));
        }
        Ok(String::from_utf8_lossy(&self.index[at as usize..(at + count as i64) as usize]).into_owned())
    }

    fn node_name(&self, node: u32) -> anyhow::Result<String> {
        if node < self.dir_count {
            let at = self.dirs_at + 24 * node as i64;
            self.name(self.u32_at(at), self.u32_at(at + 4))
        } else {
            let at = self.files_at + 80 * (node - self.dir_count) as i64;
            self.name(self.u32_at(at), self.u32_at(at + 4))
        }
    }

    /// A folder's children by name (node indexes).
    fn children(&self, dir: u32) -> anyhow::Result<Arc<HashMap<String, u32>>> {
        let mut known = self.children.lock().unwrap_or_else(|p| p.into_inner());
        if let Some(k) = known.get(&dir) {
            return Ok(k.clone());
        }
        let first = self.u32_at(self.dirs_at + 24 * dir as i64 + 8);
        let count = self.u32_at(self.dirs_at + 24 * dir as i64 + 12);
        // ((Triforce, 11-26) the children inside the children's table (between kidsAt and the names), before anything is
        // allocated for them: a 300-byte file asked for tens of GB here)
        if first as i64 + count as i64 > (self.strings_at - self.kids_at) / 4 || count as u64 > self.dir_count as u64 + self.file_count as u64 {
            return Err(invalid_data("the package's index lists children outside its table"));
        }
        let mut names = HashMap::with_capacity(count as usize);
        let total = self.dir_count as u64 + self.file_count as u64;
        for k in 0..count as i64 {
            let kid = self.u32_at(self.kids_at + 4 * (first as i64 + k));
            if (kid as u64) < total {
                names.entry(self.node_name(kid)?).or_insert(kid);
            }
        }
        let names = Arc::new(names);
        known.insert(dir, names.clone());
        Ok(names)
    }

    /// The node a romfs path names in one title's romfs (a dir below dirCount, a file above), or NONE.
    fn find(&self, romfs_dir: u32, romfs_path: &str) -> anyhow::Result<u32> {
        let mut node = romfs_dir;
        let clean = game_source::clean(romfs_path);
        if clean.is_empty() {
            return Ok(node);
        }
        for part in clean.split('/') {
            if node >= self.dir_count {
                return Ok(NONE);
            }
            match self.children(node)?.get(part) {
                Some(&n) => node = n,
                None => return Ok(NONE),
            }
        }
        Ok(node)
    }

    /// The file record for a romfs path, from the newest title that has it.
    fn find_file(&self, romfs_path: &str) -> anyhow::Result<Option<u32>> {
        for t in &self.titles {
            let romfs = self.trees[t.index as usize].2;
            if romfs == NONE || romfs >= self.dir_count {
                continue;
            }
            let node = self.find(romfs, romfs_path)?;
            if node != NONE && node >= self.dir_count {
                return Ok(Some(node - self.dir_count));
            }
        }
        Ok(None)
    }

    // ---- the data ----

    fn read_exact_at(&self, offset: i64, count: usize) -> anyhow::Result<Vec<u8>> {
        let mut data = vec![0u8; count];
        let mut done = 0;
        while done < count {
            let n = read_at(&self.file, &mut data[done..], (offset + done as i64) as u64)?;
            if n == 0 {
                return Err(err(ErrorKind::EndOfStream, "The .nup file ends early: it is incomplete. Copy or download it again."));
            }
            done += n;
        }
        Ok(data)
    }

    /// Older packages (codec 0) may still keep a file as a zstd frame: nup.py is_packed, the same rules. A .zs file is zstd
    /// in the game too; it counts as packed only when what the frame holds is zstd again.
    fn is_packed_legacy(&self, name: &str, offset: i64, size: i64) -> anyhow::Result<bool> {
        let mut head = [0u8; 18];
        if read_full(&self.file, &mut head, offset as u64)? < 18 || head[..4] != ZSTD_MAGIC {
            return Ok(false);
        }
        let content = frame_content_size(&head);
        if name.ends_with(".zs") && (content < 0 || content == size) {
            return Ok(content == size && self.inner_is_zstd(offset, size));
        }
        if content >= 0 {
            return Ok(content == size);
        }
        match self.unpack_legacy(name, offset, size) {
            Ok(d) => Ok(d.len() as i64 == size),
            Err(e) if crate::error::is(&e, ErrorKind::Zstd) || crate::error::is(&e, ErrorKind::InvalidData) || crate::error::is_io(&e) => {
                Ok(false)
            }
            Err(e) => Err(e),
        }
    }

    fn inner_is_zstd(&self, offset: i64, size: i64) -> bool {
        let window = Window { file: &self.file, start: offset as u64, count: size.min(1 << 20) as u64, position: 0 };
        let Ok(mut s) = zstd::stream::read::Decoder::new(window) else { return false };
        let mut four = [0u8; 4];
        let mut got = 0;
        // (an error: made with one of the game's dictionaries, the game's own file)
        while got < 4 {
            match s.read(&mut four[got..]) {
                Ok(0) => break,
                Ok(n) => got += n,
                Err(_) => return false,
            }
        }
        got == 4 && four == ZSTD_MAGIC
    }

    /// A frame of unknown length: decompressed until the file's size is reached (the frame cannot be longer than the file
    /// plus 64 KB, as nup.py reads it).
    fn unpack_legacy(&self, name: &str, offset: i64, size: i64) -> anyhow::Result<Vec<u8>> {
        let window = Window { file: &self.file, start: offset as u64, count: (size + (1 << 16)).min(self.length - offset) as u64, position: 0 };
        let mut s = zstd::stream::read::Decoder::new(window).map_err(crate::error::zstd_stream)?;
        let mut output = vec![0u8; size as usize];
        let mut got = 0;
        while got < output.len() {
            let n = s.read(&mut output[got..]).map_err(crate::error::zstd_stream)?;
            if n == 0 {
                break;
            }
            got += n;
        }
        if got as i64 != size {
            return Err(invalid_data(format!("{name}: unpacked to {got} bytes, {size} expected")));
        }
        Ok(output)
    }
}

/// The content size a zstd frame header states, or -1 when it states none (nup.py frame_content_size).
fn frame_content_size(head: &[u8]) -> i64 {
    if head.len() < 18 || head[..4] != ZSTD_MAGIC {
        return -1;
    }
    let fhd = head[4];
    let single = (fhd >> 5) & 1;
    let at = 5 + if single != 0 { 0 } else { 1 } + [0usize, 1, 2, 4][(fhd & 3) as usize];
    let n = [if single != 0 { 1usize } else { 0 }, 2, 4, 8][(fhd >> 6) as usize];
    if n == 0 {
        return -1;
    }
    let mut size: i64 = 0;
    for k in (0..n).rev() {
        size = size << 8 | head[at + k] as i64;
    }
    if n == 2 {
        size + 256
    } else {
        size
    }
}

/// A read-only stream over part of the package, read by position (safe beside other threads' reads).
struct Window<'a> {
    file: &'a File,
    start: u64,
    count: u64,
    position: u64,
}

impl Read for Window<'_> {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        let n = (buf.len() as u64).min(self.count.saturating_sub(self.position)) as usize;
        if n == 0 {
            return Ok(0);
        }
        let n = read_at(self.file, &mut buf[..n], self.start + self.position)?;
        self.position += n as u64;
        Ok(n)
    }
}

impl IGameSource for NupSource {
    fn exists(&self, romfs_path: &str) -> anyhow::Result<bool> {
        Ok(self.find_file(romfs_path)?.is_some())
    }

    fn read(&self, romfs_path: &str) -> anyhow::Result<Vec<u8>> {
        let Some(i) = self.find_file(romfs_path)? else {
            return Err(err(ErrorKind::FileNotFound, format!("The game has no {} ({})", romfs_path, self.path.display())));
        };
        let at = self.files_at + 80 * i as i64;
        let size = self.u64_at(at + 8) as i64;
        let offset = self.u64_at(at + 16) as i64;
        let stored = self.u64_at(at + 24) as i64;
        let codec = self.index[(at + 64) as usize];
        if size == 0 {
            return Ok(Vec::new());
        }
        if size > i32::MAX as i64 || offset < 0 || offset > self.length {
            return Err(invalid_data(format!("{romfs_path}: the package's record for it makes no sense")));
        }

        if codec == 1 {
            // (the package states the frame's own size: exactly that is read)
            if stored <= 0 || stored > self.length - offset {
                return Err(invalid_data(format!("{romfs_path}: its compressed data runs past the end of the package")));
            }
            let frame = self.read_exact_at(offset, stored as usize)?;
            if size > MAX_UNPACKED as i64 {
                return Err(invalid_data(format!("{romfs_path}: larger than any file of the game")));
            }
            let mut output = vec![0u8; size as usize];
            let n = zstd_safe::DCtx::create().decompress(&mut output[..], &frame).map_err(zstd_code)?;
            if n as i64 != size {
                return Err(invalid_data(format!("{romfs_path}: it unpacked to the wrong size")));
            }
            return Ok(output);
        }
        if self.is_packed_legacy(romfs_path, offset, size)? {
            return self.unpack_legacy(romfs_path, offset, size);
        }
        if size > self.length - offset {
            return Err(invalid_data(format!("{romfs_path}: its data runs past the end of the package (the .nup is incomplete)")));
        }
        self.read_exact_at(offset, size as usize)
    }

    fn list(&self, dir: &str) -> anyhow::Result<Vec<String>> {
        let clean = game_source::clean(dir);
        let prefix = if clean.is_empty() { String::new() } else { format!("{clean}/") };
        let mut seen = BTreeSet::new();
        for t in &self.titles {
            let romfs = self.trees[t.index as usize].2;
            if romfs == NONE || romfs >= self.dir_count {
                continue;
            }
            let node = self.find(romfs, &clean)?;
            if node == NONE || node >= self.dir_count {
                continue;
            }
            for (name, &kid) in self.children(node)?.iter() {
                seen.insert(format!("{prefix}{name}{}", if kid < self.dir_count { "/" } else { "" }));
            }
        }
        Ok(seen.into_iter().collect())
    }

    fn describe(&self) -> String {
        let titles: Vec<String> = self.titles.iter().map(|t| t.to_string()).collect();
        format!("nup {} ({:.2} GB; titles {})", self.path.display(), self.length as f64 / 1e9, titles.join(", "))
    }

    fn stamp(&self, romfs_path: &str) -> anyhow::Result<Option<String>> {
        let Some(i) = self.find_file(romfs_path)? else { return Ok(None) };
        let at = self.files_at + 80 * i as i64;
        Ok(Some(format!("{}-{}-{}-{}", self.length, self.written, self.u64_at(at + 16), self.u64_at(at + 8))))
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;

    /// One file of a test package: its romfs path, its bytes and how they are stored (0 raw, 1 zstd with its size,
    /// 2 an old package's zstd frame under codec 0).
    pub(crate) struct TestFile<'a> {
        pub path: &'a str,
        pub data: Vec<u8>,
        pub how: u8,
    }

    /// A .nup package of titles (id, version, files), laid out as nup.py reads them.
    pub(crate) fn make_nup(titles: &[(u64, u32, Vec<TestFile>)]) -> Vec<u8> {
        // the tree: every title's romfs as dirs and files
        struct Dir {
            name: String,
            kids: Vec<usize>, // node indexes, fixed up below
        }
        let mut dirs: Vec<Dir> = Vec::new();
        let mut files: Vec<(String, usize)> = Vec::new(); // (name, (title, file))
        let mut flat: Vec<&TestFile> = Vec::new();
        let mut dir_kids: Vec<Vec<(bool, usize)>> = Vec::new();
        let mut romfs_of = Vec::new();
        let add_dir = |dirs: &mut Vec<Dir>, dir_kids: &mut Vec<Vec<(bool, usize)>>, name: &str| {
            dirs.push(Dir { name: name.to_string(), kids: Vec::new() });
            dir_kids.push(Vec::new());
            dirs.len() - 1
        };
        for (_, _, fs) in titles {
            let root = add_dir(&mut dirs, &mut dir_kids, "");
            let romfs = add_dir(&mut dirs, &mut dir_kids, "romfs");
            dir_kids[root].push((true, romfs));
            romfs_of.push(romfs);
            for f in fs {
                let parts: Vec<&str> = f.path.split('/').collect();
                let mut at = romfs;
                for p in &parts[..parts.len() - 1] {
                    let found = dir_kids[at].iter().find(|(d, k)| *d && dirs[*k].name == *p).map(|(_, k)| *k);
                    at = match found {
                        Some(k) => k,
                        None => {
                            let k = add_dir(&mut dirs, &mut dir_kids, p);
                            dir_kids[at].push((true, k));
                            k
                        }
                    };
                }
                files.push((parts[parts.len() - 1].to_string(), flat.len()));
                flat.push(f);
                dir_kids[at].push((false, files.len() - 1));
            }
        }
        let nd = dirs.len();
        let nf = files.len();
        for (d, k) in dirs.iter_mut().zip(&dir_kids) {
            d.kids = k.iter().map(|(is_dir, i)| if *is_dir { *i } else { nd + i }).collect();
        }
        let mut strings = Vec::new();
        let mut name_at = |s: &str| {
            let at = strings.len();
            strings.extend_from_slice(s.as_bytes());
            (at as u32, s.len() as u32)
        };
        let dir_names: Vec<(u32, u32)> = dirs.iter().map(|d| name_at(&d.name)).collect();
        let file_names: Vec<(u32, u32)> = files.iter().map(|f| name_at(&f.0)).collect();
        let mut kids = Vec::new();
        let mut first = Vec::new();
        for d in &dirs {
            first.push(kids.len() as u32);
            kids.extend(d.kids.iter().map(|&k| k as u32));
        }
        let dirs_at = 0xB0 + 0x40 * titles.len();
        let files_at = dirs_at + 24 * nd;
        let kids_at = files_at + 80 * nf;
        let strings_at = kids_at + 4 * kids.len();
        let mut b = vec![0u8; strings_at + strings.len()];
        b[strings_at..].copy_from_slice(&strings);
        b[..4].copy_from_slice(b"NUP\x01");
        b[0x80..0x84].copy_from_slice(b"TOC\x01");
        b[0x84..0x88].copy_from_slice(&(titles.len() as u32).to_le_bytes());
        b[0x88..0x90].copy_from_slice(&(nd as u64).to_le_bytes());
        b[0x90..0x98].copy_from_slice(&(nf as u64).to_le_bytes());
        b[0x98..0xA0].copy_from_slice(&((strings_at - 0x80) as u64).to_le_bytes());
        b[0xA0..0xA8].copy_from_slice(&(strings.len() as u64).to_le_bytes());
        for (i, (id, version, _)) in titles.iter().enumerate() {
            let at = 0xB0 + 0x40 * i;
            b[at..at + 8].copy_from_slice(&id.to_le_bytes());
            b[at + 8..at + 12].copy_from_slice(&((romfs_of[i] - 1) as u32).to_le_bytes());
            b[at + 12..at + 16].copy_from_slice(&NONE.to_le_bytes());
            b[at + 16..at + 20].copy_from_slice(&(romfs_of[i] as u32).to_le_bytes());
            b[at + 20..at + 24].copy_from_slice(&version.to_le_bytes());
        }
        for (i, (no, nl)) in dir_names.iter().enumerate() {
            let at = dirs_at + 24 * i;
            b[at..at + 4].copy_from_slice(&no.to_le_bytes());
            b[at + 4..at + 8].copy_from_slice(&nl.to_le_bytes());
            b[at + 8..at + 12].copy_from_slice(&first[i].to_le_bytes());
            b[at + 12..at + 16].copy_from_slice(&(dirs[i].kids.len() as u32).to_le_bytes());
        }
        for (i, k) in kids.iter().enumerate() {
            b[kids_at + 4 * i..kids_at + 4 * i + 4].copy_from_slice(&k.to_le_bytes());
        }
        for (i, (no, nl)) in file_names.iter().enumerate() {
            let f = flat[files[i].1];
            let stored = match f.how {
                0 => f.data.clone(),
                _ => zstd::bulk::compress(&f.data, 3).unwrap(),
            };
            let offset = b.len();
            b.extend_from_slice(&stored);
            let at = files_at + 80 * i;
            b[at..at + 4].copy_from_slice(&no.to_le_bytes());
            b[at + 4..at + 8].copy_from_slice(&nl.to_le_bytes());
            b[at + 8..at + 16].copy_from_slice(&(f.data.len() as u64).to_le_bytes());
            b[at + 16..at + 24].copy_from_slice(&(offset as u64).to_le_bytes());
            b[at + 24..at + 32].copy_from_slice(&(stored.len() as u64).to_le_bytes());
            b[at + 64] = u8::from(f.how == 1);
        }
        let total = b.len() as u64;
        b[0x40..0x48].copy_from_slice(&total.to_le_bytes());
        b
    }

    #[test]
    fn reads_a_package() {
        let dir = std::env::temp_dir().join(format!("tf-gamefiles-nup-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let big: Vec<u8> = (0..50_000u32).map(|i| (i % 97) as u8).collect();
        let nup = make_nup(&[
            (0x0100_0000_0000_1000, 0, vec![
                TestFile { path: "Sound/a.bwav", data: b"base a".to_vec(), how: 0 },
                TestFile { path: "Sound/b.bwav", data: big.clone(), how: 1 },
                TestFile { path: "Pack/old.bin", data: big.clone(), how: 2 },
            ]),
            (0x0100_0000_0000_1800, 131072, vec![TestFile { path: "Sound/a.bwav", data: b"update a".to_vec(), how: 0 }]),
        ]);
        let path = dir.join("game.nup");
        std::fs::write(&path, &nup).unwrap();
        let n = NupSource::new(&path).unwrap();
        assert_eq!(n.version(), 131072, "the update first");
        assert_eq!(n.titles()[1].id_hex(), "0100000000001000");
        assert_eq!(n.titles()[0].to_string(), "0100000000001800 v131072");
        assert_eq!(n.read("Sound/a.bwav").unwrap(), b"update a", "the newest title's file");
        assert_eq!(n.read("/Sound/b.bwav").unwrap(), big, "zstd, codec 1");
        assert_eq!(n.read("Pack/old.bin").unwrap(), big, "an older package's frame under codec 0");
        assert!(n.exists("Sound/b.bwav").unwrap() && !n.exists("Sound/c.bwav").unwrap() && !n.exists("Sound").unwrap());
        let e = n.read("Sound/c.bwav").unwrap_err();
        assert!(crate::error::is(&e, ErrorKind::FileNotFound) && e.to_string().starts_with("The game has no Sound/c.bwav ("));
        assert_eq!(n.list("").unwrap(), vec!["Pack/", "Sound/"]);
        assert_eq!(n.list("Sound/").unwrap(), vec!["Sound/a.bwav", "Sound/b.bwav"]);
        assert!(n.list("None").unwrap().is_empty());
        let stamp = n.stamp("Sound/a.bwav").unwrap().unwrap();
        assert!(stamp.starts_with(&format!("{}-", nup.len())), "{stamp}");
        assert!(n.describe().starts_with("nup ") && n.describe().ends_with("; titles 0100000000001800 v131072, 0100000000001000 v0)"));

        // (cut short: said with the sizes)
        let cut = dir.join("cut.nup");
        std::fs::write(&cut, &nup[..nup.len() - 10]).unwrap();
        let e = NupSource::new(&cut).err().unwrap();
        assert!(e.to_string().starts_with("The .nup file is incomplete: it is 0 MB, its header says 0 MB."), "{e}");
        // (not a package)
        let not = dir.join("not.nup");
        std::fs::write(&not, b"hello").unwrap();
        assert!(NupSource::new(&not).err().unwrap().to_string().ends_with("is not a .nup package"));
        // (a folder table that names more children than there are)
        let mut bad = nup.clone();
        let dirs_at = 0xB0 + 0x40 * 2;
        bad[dirs_at + 24 + 12..dirs_at + 24 + 16].copy_from_slice(&100_000u32.to_le_bytes());
        let badp = dir.join("bad.nup");
        std::fs::write(&badp, &bad).unwrap();
        let e = NupSource::new(&badp).unwrap().exists("Sound/b.bwav").unwrap_err();
        assert_eq!(e.to_string(), "the package's index lists children outside its table");
        // (game_source opens a file as a package)
        assert!(game_source::open(&path).unwrap().describe().starts_with("nup "));
        drop(n);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn frame_content_sizes() {
        let f = zstd::bulk::compress(&[7u8; 1000], 3).unwrap();
        let mut head = [0u8; 18];
        head[..f.len().min(18)].copy_from_slice(&f[..f.len().min(18)]);
        assert_eq!(frame_content_size(&head), 1000);
        assert_eq!(frame_content_size(&[0u8; 18]), -1);
    }
}
