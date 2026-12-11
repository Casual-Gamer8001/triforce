//! What the file steps need of the system, the same on Windows and Linux: long paths, links and reparse points, a folder's
//! real path, free space, a lower priority for work done beside the build's critical path.

use std::fs::Metadata;
use std::io;
use std::path::{Component, Path, PathBuf};

/// (Windows) `p` as an extended-length path (`\\?\...`, `\\?\UNC\...` for a share), so a game folder whose deepest file passes
/// 260 characters still unpacks and links (#1468); elsewhere, or one already: as is (nup.py and make_game.py long_path).
pub fn long_path(p: &Path) -> PathBuf {
    #[cfg(windows)]
    {
        let abs = absolute(p);
        let s = abs.to_string_lossy();
        if s.starts_with(r"\\?\") {
            return abs;
        }
        if let Some(rest) = s.strip_prefix(r"\\") {
            return PathBuf::from(format!(r"\\?\UNC\{}", rest));
        }
        PathBuf::from(format!(r"\\?\{}", s))
    }
    #[cfg(not(windows))]
    {
        p.to_path_buf()
    }
}

/// `os.path.abspath`: made absolute against the current folder and normalised ("." and ".." taken out), not resolved.
pub fn absolute(p: &Path) -> PathBuf {
    let joined = if p.is_absolute() { p.to_path_buf() } else { std::env::current_dir().unwrap_or_default().join(p) };
    normalise(&joined)
}

fn normalise(p: &Path) -> PathBuf {
    let mut out = PathBuf::new();
    for c in p.components() {
        match c {
            Component::CurDir => {}
            Component::ParentDir => {
                out.pop();
            }
            other => out.push(other.as_os_str()),
        }
    }
    out
}

/// `os.path.realpath(os.path.abspath(p))` where `p` need not exist yet: the longest part of it that exists resolved (links,
/// junctions, a mapped drive's case), the rest joined on as given. On Windows the result is a `\\?\` path.
pub fn realpath_lenient(p: &Path) -> PathBuf {
    let abs = absolute(p);
    let mut rest: Vec<std::ffi::OsString> = Vec::new();
    let mut at = abs.clone();
    loop {
        if let Ok(real) = std::fs::canonicalize(&at) {
            let mut out = real;
            for part in rest.iter().rev() {
                out.push(part);
            }
            return out;
        }
        match (at.file_name().map(|n| n.to_os_string()), at.parent().map(|q| q.to_path_buf())) {
            (Some(name), Some(parent)) => {
                rest.push(name);
                at = parent;
            }
            _ => return long_path(&abs),
        }
    }
}

/// Whether what `symlink_metadata` found is a symbolic link or, on Windows, any reparse point (a junction, a mount)
/// (nup.py is_link).
pub fn is_link(info: &Metadata) -> bool {
    #[cfg(windows)]
    {
        use std::os::windows::fs::MetadataExt;
        info.file_type().is_symlink() || info.file_attributes() & 0x400 != 0
    }
    #[cfg(not(windows))]
    {
        info.file_type().is_symlink()
    }
}

/// `os.lstat`, None when nothing is there.
pub fn lstat(p: &Path) -> io::Result<Option<Metadata>> {
    match std::fs::symlink_metadata(p) {
        Ok(m) => Ok(Some(m)),
        Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(None),
        Err(e) => Err(e),
    }
}

/// Free bytes on the disk of a folder (its nearest existing folder above it), None when not known: what Python's
/// shutil.disk_usage calls free (Windows: all the volume's free bytes, GetDiskFreeSpaceExW's third; elsewhere: f_bavail).
pub fn free_bytes(folder: &Path) -> Option<u64> {
    let mut at = absolute(folder);
    while !at.is_dir() {
        at = at.parent()?.to_path_buf();
    }
    free_bytes_at(&at)
}

#[cfg(windows)]
fn free_bytes_at(dir: &Path) -> Option<u64> {
    use std::os::windows::ffi::OsStrExt;
    use windows_sys::Win32::Storage::FileSystem::GetDiskFreeSpaceExW;
    let wide: Vec<u16> = dir.as_os_str().encode_wide().chain(Some(0)).collect();
    let (mut avail, mut total, mut free) = (0u64, 0u64, 0u64);
    // SAFETY: a NUL-terminated wide string and three out-values owned here
    let ok = unsafe { GetDiskFreeSpaceExW(wide.as_ptr(), &mut avail, &mut total, &mut free) };
    if ok == 0 {
        None
    } else {
        Some(free)
    }
}

#[cfg(unix)]
fn free_bytes_at(dir: &Path) -> Option<u64> {
    use std::os::unix::ffi::OsStrExt;
    let c = std::ffi::CString::new(dir.as_os_str().as_bytes()).ok()?;
    let mut s: libc::statvfs = unsafe { std::mem::zeroed() };
    // SAFETY: a NUL-terminated path and a statvfs owned here
    if unsafe { libc::statvfs(c.as_ptr(), &mut s) } != 0 {
        return None;
    }
    Some(s.f_bavail as u64 * s.f_frsize as u64)
}

/// The file system of the volume a folder is on (NTFS, exFAT, ...): Windows only, None elsewhere (nup.py file_system).
pub fn file_system(folder: &Path) -> Option<String> {
    #[cfg(windows)]
    {
        use std::os::windows::ffi::OsStrExt;
        use windows_sys::Win32::Storage::FileSystem::{GetVolumeInformationW, GetVolumePathNameW};
        let wide: Vec<u16> = folder.as_os_str().encode_wide().chain(Some(0)).collect();
        let mut root = [0u16; 261];
        let mut name = [0u16; 261];
        // SAFETY: buffers of the sizes given, a NUL-terminated input
        unsafe {
            if GetVolumePathNameW(wide.as_ptr(), root.as_mut_ptr(), 261) == 0 {
                return None;
            }
            if GetVolumeInformationW(root.as_ptr(), std::ptr::null_mut(), 0, std::ptr::null_mut(), std::ptr::null_mut(),
                                     std::ptr::null_mut(), name.as_mut_ptr(), 261) == 0 {
                return None;
            }
        }
        let n = name.iter().position(|&c| c == 0).unwrap_or(0);
        Some(String::from_utf16_lossy(&name[..n]))
    }
    #[cfg(not(windows))]
    {
        let _ = folder;
        None
    }
}

/// This process below normal priority: work done beside the build's critical path (the lift) takes what the lift leaves.
pub fn lower_priority() {
    #[cfg(windows)]
    {
        use windows_sys::Win32::System::Threading::{GetCurrentProcess, SetPriorityClass, BELOW_NORMAL_PRIORITY_CLASS};
        // SAFETY: the pseudo handle of this process
        unsafe {
            SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
        }
    }
    #[cfg(unix)]
    {
        // SAFETY: nice(2) on this process
        unsafe {
            libc::nice(5);
        }
    }
}

/// Is this the error of a disk that filled while it was written to? (ERROR_DISK_FULL 112, ERROR_HANDLE_DISK_FULL 39; ENOSPC)
pub fn is_disk_full(e: &io::Error) -> bool {
    if e.kind() == io::ErrorKind::StorageFull {
        return true;
    }
    match e.raw_os_error() {
        #[cfg(windows)]
        Some(112) | Some(39) => true,
        #[cfg(unix)]
        Some(libc::ENOSPC) => true,
        _ => false,
    }
}

/// A path as Python's `repr` writes a str ('...' or "..." quotes, backslashes doubled), for messages that must read as
/// nup.py's do.
pub fn py_repr(s: &str) -> String {
    let quote = if s.contains('\'') && !s.contains('"') { '"' } else { '\'' };
    let mut out = String::with_capacity(s.len() + 2);
    out.push(quote);
    for c in s.chars() {
        match c {
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if c == quote => {
                out.push('\\');
                out.push(c);
            }
            c if (c as u32) < 0x20 || c as u32 == 0x7f => out.push_str(&format!("\\x{:02x}", c as u32)),
            c => out.push(c),
        }
    }
    out.push(quote);
    out
}

/// An OSError on a path as the last line of Python's traceback says it: "OSError: [WinError 5] Access is denied: '...'"
/// on Windows, "OSError: [Errno 13] Permission denied: '...'" elsewhere.
pub fn os_error_line(e: &io::Error, path: &str) -> String {
    let text = e.to_string();
    let words = match text.rfind(" (os error ") {
        Some(i) if text.ends_with(')') => &text[..i],
        _ => &text[..],
    };
    match e.raw_os_error() {
        Some(code) if cfg!(windows) => format!("OSError: [WinError {}] {}: {}", code, words, py_repr(path)),
        Some(code) => format!("OSError: [Errno {}] {}: {}", code, words, py_repr(path)),
        None => format!("OSError: {}: {}", words, py_repr(path)),
    }
}

/// A path for a message: the `\\?\` prefix left on, as Python prints the long path it worked on.
pub fn shown(p: &Path) -> String {
    p.to_string_lossy().into_owned()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn repr_as_python() {
        assert_eq!(py_repr("a/b.zs"), "'a/b.zs'");
        assert_eq!(py_repr("it's"), "\"it's\"");
        assert_eq!(py_repr("a\\b"), "'a\\\\b'");
        assert_eq!(py_repr("x\ty"), "'x\\ty'");
    }

    #[cfg(windows)]
    #[test]
    fn long_paths() {
        assert_eq!(long_path(Path::new(r"C:\a\b")), PathBuf::from(r"\\?\C:\a\b"));
        assert_eq!(long_path(Path::new(r"\\server\share\x")), PathBuf::from(r"\\?\UNC\server\share\x"));
        assert_eq!(long_path(Path::new(r"\\?\C:\a")), PathBuf::from(r"\\?\C:\a"));
    }

    #[test]
    fn realpath_of_a_folder_still_to_be_made() {
        let tmp = std::env::temp_dir();
        let p = realpath_lenient(&tmp.join("tf-native-not-there").join("deeper"));
        assert!(p.ends_with("tf-native-not-there/deeper") || p.ends_with(r"tf-native-not-there\deeper"));
    }
}
