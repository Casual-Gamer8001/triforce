//! Ports `launcher/Core/GameFiles/Zs.cs`.
//!
//! The game's .zs files: zstd frames made with one of three dictionaries that the game keeps in its romfs, in
//! "Pack/ZsDic.pack.zs" (a zstd frame without a dictionary holding a SARC archive of the dictionaries). Ported from the
//! lab's research/scratch/t09_common.py (unzs, sarc).

use std::io::Read;
use std::sync::{Arc, OnceLock};

use zstd::zstd_safe;

use crate::error::{err, invalid_data, out_of_range, zstd_code, zstd_stream, ErrorKind, Kept};
use crate::i_game_source::IGameSource;

/// The romfs file that holds the game's dictionaries.
pub const DICTIONARY_PACK: &str = "Pack/ZsDic.pack.zs";

/// ((Triforce, 11-26) The most one frame may unpack to: the game's largest file is far smaller. A frame that says more, or
/// unpacks to more, is refused: a header of a few bytes could ask for 2 GB, and a frame that names no size grew without
/// end.
pub const MAX_UNPACKED: i32 = 1 << 30;

/// A SARC archive's files by name, in the archive's order (a name given twice keeps its first place and its last data, as
/// a C# `Dictionary` written in order does).
#[derive(Clone, Debug, Default)]
pub struct SarcFiles {
    entries: Vec<(String, Vec<u8>)>,
}

impl SarcFiles {
    /// The file of that name.
    pub fn get(&self, name: &str) -> Option<&[u8]> {
        self.entries.iter().find(|(n, _)| n == name).map(|(_, d)| d.as_slice())
    }

    /// How many files.
    pub fn len(&self) -> usize {
        self.entries.len()
    }

    /// Whether there are none.
    pub fn is_empty(&self) -> bool {
        self.entries.is_empty()
    }

    /// The files in order: (name, bytes).
    pub fn iter(&self) -> impl Iterator<Item = (&str, &[u8])> {
        self.entries.iter().map(|(n, d)| (n.as_str(), d.as_slice()))
    }

    fn set(&mut self, name: String, data: Vec<u8>) {
        match self.entries.iter_mut().find(|(n, _)| *n == name) {
            Some(e) => e.1 = data,
            None => self.entries.push((name, data)),
        }
    }
}

/// Unpacks romfs .zs files with the game's own dictionaries. Thread-safe.
pub struct Zs {
    source: Arc<dyn IGameSource>,
    // (made the first time it is needed; a failure is kept and given again, as C#'s Lazy<T> does)
    dictionaries: OnceLock<Result<SarcFiles, Kept>>,
}

impl Zs {
    /// The unpacker for one source's files.
    pub fn new(source: Arc<dyn IGameSource>) -> Zs {
        Zs { source, dictionaries: OnceLock::new() }
    }

    /// The game's dictionaries by name (zs.zsdic, pack.zsdic, bcett.byml.zsdic).
    pub fn dictionaries(&self) -> anyhow::Result<&SarcFiles> {
        let made = self.dictionaries.get_or_init(|| {
            let load = || -> anyhow::Result<SarcFiles> { sarc(&decompress(&self.source.read(DICTIONARY_PACK)?, None)?) };
            load().map_err(|e| Kept::of(&e))
        });
        made.as_ref().map_err(|k| k.error())
    }

    /// A romfs .zs file, read and unpacked.
    pub fn unpack(&self, romfs_path: &str) -> anyhow::Result<Vec<u8>> {
        let data = self.source.read(romfs_path)?;
        self.unpack_data(romfs_path, &data)
    }

    /// A .zs file's bytes unpacked (C# `Unpack(romfsPath, data)`). The dictionary is the one the name calls for; when the
    /// frame names another dictionary by its id, that one is used instead.
    pub fn unpack_data(&self, romfs_path: &str, data: &[u8]) -> anyhow::Result<Vec<u8>> {
        let dicts = self.dictionaries()?;
        let mut dict = dicts.get(dictionary_for(romfs_path));
        let wanted = frame_dictionary_id(data);
        if wanted != 0 && dict.is_none_or(|d| dictionary_id(d) != wanted) {
            dict = dicts.iter().map(|(_, d)| d).find(|d| dictionary_id(d) == wanted).or(dict);
        }
        decompress(data, dict)
    }
}

/// The dictionary the game uses for a file, by its name (t09_common.unzs): bcett files have their own, .pack.zs archives
/// theirs, everything else the general one.
pub fn dictionary_for(romfs_path: &str) -> &'static str {
    let name = &romfs_path[romfs_path.rfind('/').map_or(0, |i| i + 1)..];
    if name.contains("bcett") {
        "bcett.byml.zsdic"
    } else if name.ends_with(".pack.zs") {
        "pack.zsdic"
    } else {
        "zs.zsdic"
    }
}

/// One zstd frame unpacked, with a dictionary or none, at most [`MAX_UNPACKED`] bytes.
pub fn decompress(data: &[u8], dictionary: Option<&[u8]>) -> anyhow::Result<Vec<u8>> {
    decompress_at_most(data, dictionary, MAX_UNPACKED)
}

/// One zstd frame unpacked, with a dictionary or none, refused (InvalidData) when it says or makes more than `max` bytes.
pub fn decompress_at_most(data: &[u8], dictionary: Option<&[u8]>, max: i32) -> anyhow::Result<Vec<u8>> {
    // (ZstdSharp's Decompressor.GetDecompressedSize is ZSTD_decompressBound: the frames' stated sizes, or for a frame that
    // states none the most its blocks can hold)
    let size = decompress_bound(data).ok_or_else(|| {
        err(ErrorKind::Zstd, "Decompressed content size cannot be determined (e.g. invalid magic number, srcSize too small)")
    })?;
    if size > max as u64 {
        return Err(invalid_data(format!("a zstd frame that unpacks to {size} bytes, more than a game file is")));
    }
    if size > 0 {
        let mut ctx = zstd_safe::DCtx::create();
        if let Some(d) = dictionary {
            ctx.load_dictionary(d).map_err(zstd_code)?;
        }
        let mut output = vec![0u8; size as usize];
        let n = ctx.decompress(&mut output[..], data).map_err(zstd_code)?;
        output.truncate(n);
        return Ok(output);
    }
    // (a frame that does not say how large it is: unpacked as a stream. No data at all is no frame: ZstdSharp's stream
    // reads nothing from it without complaint, where the zstd crate's says the input ended early)
    if data.is_empty() {
        return Ok(Vec::new());
    }
    let mut stream = zstd::stream::read::Decoder::with_dictionary(data, dictionary.unwrap_or(&[])).map_err(zstd_stream)?;
    let mut into = Vec::new();
    let mut buffer = vec![0u8; 1 << 16];
    loop {
        let n = stream.read(&mut buffer).map_err(zstd_stream)?;
        if n == 0 {
            break;
        }
        into.extend_from_slice(&buffer[..n]);
        if into.len() > max as usize {
            return Err(invalid_data(format!("a zstd frame that unpacks to more than {max} bytes, more than a game file is")));
        }
    }
    Ok(into)
}

/// ZSTD_decompressBound (zstd 1.5): for each frame its stated content size, or (states none) its blocks times the largest
/// block it can have; a skippable frame adds nothing. None for data that is not whole frames.
pub(crate) fn decompress_bound(mut src: &[u8]) -> Option<u64> {
    let mut bound = 0u64;
    while !src.is_empty() {
        let (compressed, decompressed) = frame_size_info(src)?;
        src = &src[compressed..];
        bound = bound.checked_add(decompressed)?;
    }
    Some(bound)
}

/// (compressed size, decompressed bound) of the frame at the start of `src` (ZSTD_findFrameSizeInfo).
fn frame_size_info(src: &[u8]) -> Option<(usize, u64)> {
    let le = |at: usize, n: usize| -> u64 { (0..n).fold(0u64, |v, k| v | (src[at + k] as u64) << (8 * k)) };
    if src.len() >= 8 && le(0, 4) as u32 & 0xFFFF_FFF0 == 0x184D_2A50 {
        let size = (le(4, 4) as usize).checked_add(8)?;
        return (size <= src.len()).then_some((size, 0));
    }
    if src.len() < 6 || le(0, 4) != 0xFD2F_B528 {
        return None;
    }
    let fhd = src[4];
    let dict_id_size = [0usize, 1, 2, 4][(fhd & 3) as usize];
    let checksum = (fhd >> 2) & 1 != 0;
    let single = (fhd >> 5) & 1 != 0;
    let fcs_id = (fhd >> 6) as usize;
    if fhd & 0x08 != 0 {
        return None;
    }
    let fcs_size = [usize::from(single), 2, 4, 8][fcs_id];
    let header = 5 + usize::from(!single) + dict_id_size + fcs_size;
    if src.len() < header {
        return None;
    }
    let mut at = 5;
    let mut window: u64 = 0;
    if !single {
        let wl = src[at];
        let log = (wl >> 3) as u32 + 10;
        if log > 31 {
            return None;
        }
        let base = 1u64 << log;
        window = base + (base / 8) * (wl & 7) as u64;
        at += 1;
    }
    at += dict_id_size;
    let content: Option<u64> = match fcs_size {
        0 => None,
        2 => Some(le(at, 2) + 256),
        n => Some(le(at, n)),
    };
    if single {
        window = content?;
    }
    let block_size_max = window.min(128 * 1024);
    let mut ip = header;
    let mut blocks = 0u64;
    loop {
        if src.len() - ip < 3 {
            return None;
        }
        let head = le(ip, 3) as u32;
        let last = head & 1 != 0;
        let kind = (head >> 1) & 3;
        let size = match kind {
            1 => 1,
            3 => return None,
            _ => (head >> 3) as usize,
        };
        if 3 + size > src.len() - ip {
            return None;
        }
        ip += 3 + size;
        blocks += 1;
        if last {
            break;
        }
    }
    if checksum {
        if src.len() - ip < 4 {
            return None;
        }
        ip += 4;
    }
    Some((ip, content.unwrap_or(blocks * block_size_max)))
}

/// The dictionary id a zstd frame header names, 0 for none.
fn frame_dictionary_id(frame: &[u8]) -> u32 {
    if frame.len() < 6 || u32::from_le_bytes([frame[0], frame[1], frame[2], frame[3]]) != 0xFD2F_B528 {
        return 0;
    }
    let fhd = frame[4];
    let single = (fhd >> 5) & 1;
    let id_bytes = [0usize, 1, 2, 4][(fhd & 3) as usize];
    let at = 5 + if single != 0 { 0 } else { 1 };
    let mut id = 0u32;
    for k in (0..id_bytes).rev() {
        id = id << 8 | frame.get(at + k).copied().unwrap_or(0) as u32;
    }
    id
}

/// A zstd dictionary's id (after its magic 0xEC30A437), 0 for raw content.
fn dictionary_id(dict: &[u8]) -> u32 {
    if dict.len() >= 8 && u32::from_le_bytes([dict[0], dict[1], dict[2], dict[3]]) == 0xEC30_A437 {
        u32::from_le_bytes([dict[4], dict[5], dict[6], dict[7]])
    } else {
        0
    }
}

/// A SARC archive's files by name (by hash, as 8 hex digits, for one without a name). Little-endian SARC only, as this
/// game's are.
pub fn sarc(b: &[u8]) -> anyhow::Result<SarcFiles> {
    if b.len() < 0x20 || &b[..4] != b"SARC" {
        return Err(invalid_data("not a SARC archive"));
    }
    let i32_at = |at: usize| -> anyhow::Result<i32> {
        b.get(at..at + 4).map(|s| i32::from_le_bytes([s[0], s[1], s[2], s[3]])).ok_or_else(out_of_range)
    };
    let data_at = i32_at(0x0C)?;
    const SFAT: usize = 0x14;
    let count = u16::from_le_bytes([b[SFAT + 6], b[SFAT + 7]]) as usize;
    let names_at = SFAT + 12 + 16 * count + 8;
    let mut files = SarcFiles::default();
    for i in 0..count {
        let node = SFAT + 12 + 16 * i;
        let hash = i32_at(node)? as u32;
        let attr = i32_at(node + 4)? as u32;
        let start = i32_at(node + 8)?;
        let end = i32_at(node + 12)?;
        let name = if attr >> 24 != 0 {
            let at = names_at + (attr & 0xFFFF) as usize * 4;
            if at > b.len() {
                return Err(out_of_range());
            }
            let zero = b[at..].iter().position(|&c| c == 0).map_or(b.len(), |z| at + z);
            String::from_utf8_lossy(&b[at..zero]).into_owned()
        } else {
            format!("{hash:08x}")
        };
        let (from, to) = (data_at.wrapping_add(start), data_at.wrapping_add(end));
        if from < 0 || to < from || to as usize > b.len() {
            return Err(out_of_range());
        }
        files.set(name, b[from as usize..to as usize].to_vec());
    }
    Ok(files)
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;

    /// A SARC archive of these files, as the game's dictionary pack lays them out.
    pub(crate) fn make_sarc(files: &[(&str, &[u8])]) -> Vec<u8> {
        let count = files.len();
        let names_at = 0x14 + 12 + 16 * count + 8;
        let mut names = Vec::new();
        let mut offsets = Vec::new();
        for (n, _) in files {
            offsets.push(names.len() / 4);
            names.extend_from_slice(n.as_bytes());
            names.push(0);
            while names.len() % 4 != 0 {
                names.push(0);
            }
        }
        let data_at = (names_at + names.len()).next_multiple_of(16);
        let mut b = vec![0u8; data_at];
        b[..4].copy_from_slice(b"SARC");
        b[0x0C..0x10].copy_from_slice(&(data_at as i32).to_le_bytes());
        b[0x14..0x18].copy_from_slice(b"SFAT");
        b[0x14 + 6..0x14 + 8].copy_from_slice(&(count as u16).to_le_bytes());
        let mut data = Vec::new();
        for (i, (_, d)) in files.iter().enumerate() {
            let node = 0x14 + 12 + 16 * i;
            let attr = 0x0100_0000u32 | offsets[i] as u32;
            b[node + 4..node + 8].copy_from_slice(&attr.to_le_bytes());
            b[node + 8..node + 12].copy_from_slice(&(data.len() as i32).to_le_bytes());
            data.extend_from_slice(d);
            b[node + 12..node + 16].copy_from_slice(&(data.len() as i32).to_le_bytes());
            while data.len() % 8 != 0 {
                data.push(0);
            }
        }
        b[names_at..names_at + names.len()].copy_from_slice(&names);
        b.extend_from_slice(&data);
        b
    }

    #[test]
    fn hardening_frames_over_the_most() {
        // (Tests.Hardening: a zstd frame that unpacks to more than it may is refused, whether it says its size or not)
        let frame = zstd::bulk::compress(&vec![0u8; 100_000], 3).unwrap();
        let e = decompress_at_most(&frame, None, 10_000).unwrap_err();
        assert!(crate::error::is(&e, ErrorKind::InvalidData), "a frame that says it is larger than the most: {e}");
        assert_eq!(decompress(&frame, None).unwrap().len(), 100_000, "within the most: unpacked");
    }

    #[test]
    fn frames_without_a_size() {
        // (a streamed frame states no size: its blocks bound it)
        let data: Vec<u8> = (0..300_000u32).map(|i| (i * 7 % 251) as u8).collect();
        let mut enc = zstd::stream::write::Encoder::new(Vec::new(), 3).unwrap();
        enc.include_contentsize(false).unwrap();
        std::io::Write::write_all(&mut enc, &data).unwrap();
        let frame = enc.finish().unwrap();
        assert_eq!(zstd_safe::get_frame_content_size(&frame).unwrap(), None);
        let bound = decompress_bound(&frame).unwrap();
        assert!(bound >= data.len() as u64 && bound % (128 * 1024) == 0, "{bound}");
        assert_eq!(decompress(&frame, None).unwrap(), data);
        assert!(crate::error::is(&decompress_at_most(&frame, None, 1000).unwrap_err(), ErrorKind::InvalidData));
        assert_eq!(decompress(&[], None).unwrap(), Vec::<u8>::new());
        assert!(crate::error::is(&decompress(b"not zstd", None).unwrap_err(), ErrorKind::Zstd));
    }

    #[test]
    fn dictionaries_by_name_and_by_id() {
        assert_eq!(dictionary_for("Banc/x.bcett.byml.zs"), "bcett.byml.zsdic");
        assert_eq!(dictionary_for("Pack/Actor/A.pack.zs"), "pack.zsdic");
        assert_eq!(dictionary_for("Model/a.bfres.zs"), "zs.zsdic");

        let raw = b"a raw-content dictionary of words the files share: Model Player Link Navi Tex".repeat(4);
        let file = b"Model Player Link Navi Tex Model Player Link: a file".repeat(20);
        let mut ctx = zstd_safe::CCtx::create();
        ctx.load_dictionary(&raw).unwrap();
        let mut packed = vec![0u8; 4096];
        let n = ctx.compress2(&mut packed[..], &file).unwrap();
        packed.truncate(n);

        let root = std::env::temp_dir().join(format!("tf-gamefiles-zs-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(root.join("romfs/Pack")).unwrap();
        std::fs::create_dir_all(root.join("romfs/Model")).unwrap();
        let pack = make_sarc(&[("zs.zsdic", &raw), ("pack.zsdic", b"other"), ("bcett.byml.zsdic", b"third")]);
        std::fs::write(root.join("romfs").join(DICTIONARY_PACK), zstd::bulk::compress(&pack, 3).unwrap()).unwrap();
        std::fs::write(root.join("romfs/Model/a.bfres.zs"), &packed).unwrap();
        let src: Arc<dyn IGameSource> = Arc::new(crate::folder_source::FolderSource::new(&root).unwrap());
        let zs = Zs::new(src);
        assert_eq!(zs.dictionaries().unwrap().len(), 3);
        assert_eq!(zs.dictionaries().unwrap().get("pack.zsdic").unwrap(), b"other");
        assert_eq!(zs.unpack("Model/a.bfres.zs").unwrap(), file);
        let _ = std::fs::remove_dir_all(&root);

        // (a source without the pack: the failure is kept and said again)
        let empty = std::env::temp_dir().join(format!("tf-gamefiles-zs-empty-{}", std::process::id()));
        std::fs::create_dir_all(empty.join("romfs")).unwrap();
        let zs = Zs::new(Arc::new(crate::folder_source::FolderSource::new(&empty).unwrap()));
        assert!(crate::error::is(&zs.unpack_data("a.zs", &packed).unwrap_err(), ErrorKind::FileNotFound));
        assert!(crate::error::is(&zs.dictionaries().unwrap_err(), ErrorKind::FileNotFound));
        let _ = std::fs::remove_dir_all(&empty);
    }

    #[test]
    fn sarc_names_and_hashes() {
        let b = make_sarc(&[("a", b"1"), ("bb", b"22")]);
        let f = sarc(&b).unwrap();
        assert_eq!(f.iter().map(|(n, d)| (n.to_string(), d.to_vec())).collect::<Vec<_>>(), vec![
            ("a".to_string(), b"1".to_vec()),
            ("bb".to_string(), b"22".to_vec())
        ]);
        let mut nameless = b.clone();
        let node = 0x14 + 12;
        nameless[node..node + 4].copy_from_slice(&0xABCDu32.to_le_bytes());
        nameless[node + 4..node + 8].copy_from_slice(&0u32.to_le_bytes());
        assert!(sarc(&nameless).unwrap().get("0000abcd").is_some());
        assert!(crate::error::is(&sarc(b"SARX").unwrap_err(), ErrorKind::InvalidData));
    }
}
