//! The path helpers the C# took from System.IO and TriforceContext: `Path.GetFullPath` ([`full_path`]), `SamePath`,
//! `Inside`, and the string tests the C# made on paths (`TrimEnd('\\', '/')`, comparisons without case on Windows).

use std::io;
use std::path::{Component, Path, PathBuf};

/// `Path.GetFullPath`: an absolute path with `.` and `..` worked out (Windows: GetFullPathNameW, `/` read as `\`; elsewhere
/// the same lexically, against the current folder). An empty path is an error, as in .NET.
pub fn full_path(p: &Path) -> io::Result<PathBuf> {
    if p.as_os_str().is_empty() {
        return Err(io::Error::new(io::ErrorKind::InvalidInput, "The path is empty."));
    }
    #[cfg(windows)]
    {
        std::path::absolute(p)
    }
    #[cfg(not(windows))]
    {
        let joined = if p.is_absolute() { p.to_path_buf() } else { std::env::current_dir()?.join(p) };
        let mut out = PathBuf::new();
        for c in joined.components() {
            match c {
                Component::ParentDir => {
                    if out.parent().is_some() {
                        out.pop();
                    }
                }
                Component::CurDir => {}
                other => out.push(other.as_os_str()),
            }
        }
        Ok(out)
    }
}

/// [`full_path`], or the path as it was given when it cannot be made full (the C#'s `try { GetFullPath } catch { }`).
pub fn full_path_or_same(p: &Path) -> PathBuf {
    full_path(p).unwrap_or_else(|_| p.to_path_buf())
}

/// `TrimEnd('\\', '/')` of a path's text.
pub fn trim_end_seps(s: &str) -> &str {
    s.trim_end_matches(['\\', '/'])
}

/// A path's text with `TrimEnd('\\', '/')`.
pub fn trimmed(p: &Path) -> String {
    trim_end_seps(&p.to_string_lossy()).to_string()
}

/// One character as .NET's ordinal comparison without case sees it (its simple upper case, never more than one character).
fn fold(c: char) -> char {
    let mut up = c.to_uppercase();
    match (up.next(), up.next()) {
        (Some(u), None) => u,
        _ => c,
    }
}

/// `ToUpperInvariant`: each character's simple upper case (one character for one: "ß" stays).
pub fn upper_invariant(s: &str) -> String {
    s.chars().map(fold).collect()
}

/// `string.Equals(a, b, StringComparison.OrdinalIgnoreCase)`.
pub fn eq_ignore_case(a: &str, b: &str) -> bool {
    a.chars().count() == b.chars().count() && a.chars().zip(b.chars()).all(|(x, y)| fold(x) == fold(y))
}

/// `a.StartsWith(b, StringComparison.OrdinalIgnoreCase)`.
pub fn starts_with_ignore_case(a: &str, b: &str) -> bool {
    let mut ai = a.chars();
    for y in b.chars() {
        match ai.next() {
            Some(x) if fold(x) == fold(y) => {}
            _ => return false,
        }
    }
    true
}

/// `a.EndsWith(b, StringComparison.OrdinalIgnoreCase)`.
pub fn ends_with_ignore_case(a: &str, b: &str) -> bool {
    let (an, bn) = (a.chars().count(), b.chars().count());
    an >= bn && eq_ignore_case(&a.chars().skip(an - bn).collect::<String>(), b)
}

/// `a.Contains(b, StringComparison.OrdinalIgnoreCase)`.
pub fn contains_ignore_case(a: &str, b: &str) -> bool {
    let fa: String = a.chars().map(fold).collect();
    let fb: String = b.chars().map(fold).collect();
    fa.contains(&fb)
}

/// The comparison of paths on this system: without case on Windows, exact elsewhere (TriforceContext.PathCase).
pub fn path_eq(a: &str, b: &str) -> bool {
    if cfg!(windows) {
        eq_ignore_case(a, b)
    } else {
        a == b
    }
}

/// `StartsWith` with the path comparison of this system.
pub fn path_starts_with(a: &str, b: &str) -> bool {
    if cfg!(windows) {
        starts_with_ignore_case(a, b)
    } else {
        a.starts_with(b)
    }
}

/// TriforceContext.SamePath: the same folder or file, however it was typed (full paths, no trailing separator, the system's
/// case rule). False when either is no path.
pub fn same_path(a: &Path, b: &Path) -> bool {
    match (full_path(a), full_path(b)) {
        (Ok(x), Ok(y)) => path_eq(trim_end_seps(&x.to_string_lossy()), trim_end_seps(&y.to_string_lossy())),
        _ => false,
    }
}

/// TriforceContext.Inside: is `path` the folder or inside it?
pub fn inside(folder: &Path, path: &Path) -> bool {
    let (root, full) = match (full_path(folder), full_path(path)) {
        (Ok(r), Ok(f)) => (trimmed(&r), trimmed(&f)),
        _ => return false,
    };
    path_eq(&full, &root)
        || path_starts_with(&full, &format!("{}{}", root, std::path::MAIN_SEPARATOR))
        || cfg!(windows) && path_starts_with(&full, &format!("{}/", root))
}

/// `Path.GetFileName`: the last part of a path's text ("" when it ends in a separator).
pub fn file_name(p: &Path) -> String {
    let s = p.to_string_lossy();
    let cut = s.rfind(['\\', '/']).map(|i| i + 1).unwrap_or(0);
    let cut = if cfg!(windows) && cut == 0 && s.len() >= 2 && s.as_bytes()[1] == b':' { 2 } else { cut };
    s[cut..].to_string()
}

/// `Path.GetFileNameWithoutExtension`.
pub fn file_stem(p: &Path) -> String {
    let n = file_name(p);
    match n.rfind('.') {
        Some(i) => n[..i].to_string(),
        None => n,
    }
}

/// `Path.GetExtension` (with its dot, "" when none).
pub fn extension(p: &Path) -> String {
    let n = file_name(p);
    match n.rfind('.') {
        Some(i) => n[i..].to_string(),
        None => String::new(),
    }
}

/// `Path.GetDirectoryName` on a path's text: everything before its last separator (trailing separators of a folder's own
/// name count as its last one, as in .NET), None for a root or a bare name.
pub fn parent(p: &Path) -> Option<PathBuf> {
    let s = p.to_string_lossy().to_string();
    let i = s.rfind(['\\', '/'])?;
    let head = &s[..i];
    if head.is_empty() {
        // ("/x": the root)
        return if s.len() > 1 { Some(PathBuf::from(&s[..1])) } else { None };
    }
    if cfg!(windows) && head.len() == 2 && head.as_bytes()[1] == b':' {
        // ("C:\x": "C:\"; "C:\" itself has none)
        return if i + 1 < s.len() { Some(PathBuf::from(&s[..i + 1])) } else { None };
    }
    Some(PathBuf::from(head))
}

/// `Path.GetPathRoot` of a full path ("C:\" on Windows, "/" elsewhere), None when it has none.
pub fn root_of(p: &Path) -> Option<PathBuf> {
    let mut out = PathBuf::new();
    for c in p.components() {
        match c {
            Component::Prefix(_) | Component::RootDir => out.push(c.as_os_str()),
            _ => break,
        }
    }
    if out.as_os_str().is_empty() {
        None
    } else {
        #[cfg(windows)]
        {
            let s = out.to_string_lossy().to_string();
            if !s.ends_with('\\') && !s.ends_with('/') && p.has_root() {
                return Some(PathBuf::from(s + "\\"));
            }
        }
        Some(out)
    }
}

/// Environment.NewLine: what File.WriteAllLines and AppendAllText end a line with.
pub const NEWLINE: &str = if cfg!(windows) { "\r\n" } else { "\n" };

/// A text's lines as File.ReadAllLines splits them (\r\n, \n or \r; a byte-order mark dropped; no last empty line for a
/// text that ends in a line break).
pub fn split_lines(text: &str) -> Vec<String> {
    let text = text.strip_prefix('\u{feff}').unwrap_or(text);
    let mut out = Vec::new();
    let mut cur = String::new();
    let mut chars = text.chars().peekable();
    while let Some(c) = chars.next() {
        match c {
            '\r' => {
                if chars.peek() == Some(&'\n') {
                    chars.next();
                }
                out.push(std::mem::take(&mut cur));
            }
            '\n' => out.push(std::mem::take(&mut cur)),
            c => cur.push(c),
        }
    }
    if !cur.is_empty() {
        out.push(cur);
    }
    out
}

/// File.ReadAllText: the file as UTF-8 (invalid bytes replaced), its byte-order mark dropped.
pub fn read_text(path: &Path) -> io::Result<String> {
    let bytes = std::fs::read(path)?;
    let s = String::from_utf8_lossy(&bytes).into_owned();
    Ok(s.strip_prefix('\u{feff}').map(str::to_string).unwrap_or(s))
}

/// File.ReadAllLines.
pub fn read_lines(path: &Path) -> io::Result<Vec<String>> {
    Ok(split_lines(&read_text(path)?))
}

/// File.WriteAllLines: each line ended with [`NEWLINE`], UTF-8 without a byte-order mark.
pub fn write_lines<S: AsRef<str>>(path: &Path, lines: &[S]) -> io::Result<()> {
    let mut s = String::new();
    for l in lines {
        s.push_str(l.as_ref());
        s.push_str(NEWLINE);
    }
    std::fs::write(path, s)
}

/// The first line of a file, trimmed (File.ReadLines(f).FirstOrDefault()?.Trim()); None when it cannot be read.
pub fn first_line(path: &Path) -> Option<String> {
    let lines = read_lines(path).ok()?;
    lines.into_iter().next().map(|l| l.trim().to_string())
}

/// File.Move(from, to, overwrite: true).
pub fn move_over(from: &Path, to: &Path) -> io::Result<()> {
    if cfg!(windows) && to.is_file() {
        // (rename replaces a file on Windows too, but not one that is read-only: as .NET, the target goes first)
        let _ = std::fs::remove_file(to);
    }
    std::fs::rename(from, to)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn lines() {
        assert_eq!(split_lines("a\r\nb\nc\rd\n"), vec!["a", "b", "c", "d"]);
        assert_eq!(split_lines("\u{feff}x\n\n"), vec!["x", ""]);
        assert!(split_lines("").is_empty());
    }

    #[test]
    fn full_and_same() {
        let tmp = std::env::temp_dir();
        let a = tmp.join("a").join("..").join("b");
        assert_eq!(full_path(&a).unwrap(), tmp.join("b"));
        assert!(same_path(&tmp.join("x"), &tmp.join("y").join("..").join("x")));
        assert!(inside(&tmp, &tmp.join("q").join("r")));
        assert!(inside(&tmp, &tmp));
        assert!(!inside(&tmp.join("q"), &tmp.join("qq")));
        assert!(full_path(Path::new("")).is_err());
    }

    #[test]
    fn names() {
        assert_eq!(file_name(Path::new("a/b/c.txt")), "c.txt");
        assert_eq!(file_stem(Path::new("a/b/c.tar.gz")), "c.tar");
        assert_eq!(extension(Path::new("a/b/c.ZIP")), ".ZIP");
        assert_eq!(parent(Path::new("a/b/c")).unwrap(), PathBuf::from("a/b"));
        assert!(eq_ignore_case("Triforce.EXE", "triforce.exe"));
        assert!(starts_with_ignore_case("C:\\Users\\Ann", "c:\\users"));
        assert!(ends_with_ignore_case("x.LNK", ".lnk"));
        assert!(contains_ignore_case("No Space left", "no space"));
    }
}
