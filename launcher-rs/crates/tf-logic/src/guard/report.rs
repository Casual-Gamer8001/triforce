//! Ports `launcher/Logic/Guard/Report.cs`: what a player copies after a build that stopped, to paste where they ask for help:
//! what the launcher knows of the build, the build's last lines and setup.log's. The folder of the player's account, which
//! carries their name and is in most paths of a log, reads %USERPROFILE% in it (old Guard.cs Report).

use std::path::{Path, PathBuf};

use regex::Regex;

use crate::build::build_protocol::build_stages;
use crate::build::build_runner::BuildResult;
use crate::build::build_times::build_clock;
use crate::build_info;
use crate::paths;
use crate::triforce_context::TriforceContext;

/// How many of its last lines each log gives.
pub const LINES: usize = 200;

/// The last lines of a text, at most so many, without the empty ones at its end.
pub fn tail(text: &str, lines: usize) -> String {
    let t = text.replace('\r', "");
    let t = t.trim_end_matches(['\n', ' ']);
    let all: Vec<&str> = t.split('\n').collect();
    all[all.len().saturating_sub(lines)..].join(paths::NEWLINE)
}

/// The text with each of the folders (the account's own, and its short name) read as %USERPROFILE%: in any case of its
/// letters, with either slash or doubled ones between its parts, as a build's tools print paths. A folder that only begins
/// with the same letters (C:\Users\Ann and C:\Users\Anna) is another one and stays.
pub fn no_name(text: &str, folders: &[Option<&str>]) -> String {
    let mut list: Vec<&str> = folders.iter().flatten().copied().filter(|f| !f.trim().is_empty()).collect();
    // (OrderByDescending(Length): stable, the longest first)
    list.sort_by_key(|f| std::cmp::Reverse(f.encode_utf16().count()));
    let letter = Regex::new(r"^[\p{L}\p{N}]").expect("a fixed pattern");
    let mut text = text.to_string();
    for folder in list {
        let parts: Vec<&str> = folder.split(['\\', '/']).filter(|p| !p.is_empty()).collect();
        if parts.len() < 2 {
            continue; // (a whole drive is nobody's name)
        }
        let lead = if folder.starts_with('\\') || folder.starts_with('/') { r"[\\/]+" } else { "" };
        let body: Vec<String> = parts.iter().map(|p| regex::escape(p)).collect();
        let Ok(re) = Regex::new(&format!("(?i){}{}", lead, body.join(r"[\\/]+"))) else { continue };
        // ((?![\p{L}\p{N}]) by hand: a match followed by a letter or digit is no match, and the search goes on one character on)
        let mut out = String::new();
        let mut kept = 0;
        let mut at = 0;
        while at <= text.len() {
            let Some(m) = re.find_at(&text, at) else { break };
            if letter.is_match(&text[m.end()..]) {
                at = m.start() + text[m.start()..].chars().next().map(char::len_utf8).unwrap_or(1);
                continue;
            }
            out.push_str(&text[kept..m.start()]);
            out.push_str("%USERPROFILE%");
            kept = m.end();
            at = if m.end() > m.start() { m.end() } else { m.end() + 1 };
        }
        out.push_str(&text[kept..]);
        text = out;
    }
    text
}

/// The report: what the launcher knows, then the last lines of what the build said and of setup.log.
pub fn compose<S: AsRef<str>>(known: &[S], build: &str, log: &str, folders: &[Option<&str>]) -> String {
    let nl = paths::NEWLINE;
    let mut s = String::new();
    for line in known {
        s.push_str(line.as_ref());
        s.push_str(nl);
    }
    s.push_str(nl);
    s.push_str("---- the build's last lines ----");
    s.push_str(nl);
    s.push_str(&tail(build, LINES));
    s.push_str(nl);
    s.push_str(nl);
    s.push_str("---- setup.log's last lines ----");
    s.push_str(nl);
    s.push_str(&tail(log, LINES));
    s.push_str(nl);
    no_name(&s, folders)
}

/// The PC's RAM in bytes (0 when unknown).
pub fn total_ram() -> u64 {
    #[cfg(windows)]
    {
        use windows_sys::Win32::System::SystemInformation::{GlobalMemoryStatusEx, MEMORYSTATUSEX};
        let mut m: MEMORYSTATUSEX = unsafe { std::mem::zeroed() };
        m.dwLength = std::mem::size_of::<MEMORYSTATUSEX>() as u32;
        if unsafe { GlobalMemoryStatusEx(&mut m) } != 0 {
            return m.ullTotalPhys;
        }
        0
    }
    #[cfg(not(windows))]
    {
        let text = std::fs::read_to_string("/proc/meminfo").unwrap_or_default();
        text.lines()
            .find(|l| l.starts_with("MemTotal:"))
            .and_then(|l| l.split_whitespace().nth(1))
            .and_then(|k| k.parse::<u64>().ok())
            .map(|k| k * 1024)
            .unwrap_or(0)
    }
}

/// Environment.OSVersion.VersionString: "Microsoft Windows NT 10.0.26200.0" on Windows, "Unix <kernel>" elsewhere.
pub fn os_version_string() -> String {
    #[cfg(windows)]
    {
        use crate::platform::settings::reg;
        let key = r"SOFTWARE\Microsoft\Windows NT\CurrentVersion";
        let major = reg::read_dword(reg::Root::LocalMachine, key, "CurrentMajorVersionNumber").unwrap_or(10);
        let minor = reg::read_dword(reg::Root::LocalMachine, key, "CurrentMinorVersionNumber").unwrap_or(0);
        let build = reg::read_string(reg::Root::LocalMachine, key, "CurrentBuildNumber").unwrap_or_else(|| "0".into());
        format!("Microsoft Windows NT {major}.{minor}.{build}.0")
    }
    #[cfg(not(windows))]
    {
        let release = std::fs::read_to_string("/proc/sys/kernel/osrelease").unwrap_or_default();
        let nums: Vec<&str> = release.trim().split(|c: char| !c.is_ascii_digit()).filter(|s| !s.is_empty()).take(4).collect();
        let mut v: Vec<String> = nums.iter().map(|s| s.to_string()).collect();
        while v.len() < 4 {
            v.push("0".into());
        }
        format!("Unix {}", v.join("."))
    }
}

/// ((Triforce) 11-24) The PC as a problem report asks for it, beside the OS: the CPU's threads and the RAM, what a build's
/// compile needs most of.
pub fn pc() -> String {
    let threads = std::thread::available_parallelism().map(|n| n.get()).unwrap_or(1);
    let ram = total_ram();
    format!("PC: {} threads{}", threads, if ram > 0 { format!(", {} GB of RAM", (ram + (1 << 29)) >> 30) } else { String::new() })
}

/// ((Triforce) 11-24) The switches set in the launcher's environment that the build and the game read (RX_, HOS_, HOOKSHOT_,
/// TRIFORCE_), by their names alone: a value can be a path or something private, and is never in a report.
pub fn switches<I: IntoIterator<Item = S>, S: AsRef<str>>(names: I) -> String {
    let mut set: Vec<String> = names
        .into_iter()
        .map(|n| n.as_ref().to_string())
        .filter(|n| ["RX_", "HOS_", "HOOKSHOT_", "TRIFORCE_"].iter().any(|p| n.len() > p.len() && n.starts_with(p)))
        .collect();
    set.sort();
    set.dedup();
    format!("Switches set: {}", if set.is_empty() { "none".to_string() } else { format!("{} (their values are left out)", set.join(", ")) })
}

/// The user's own folder (Environment.SpecialFolder.UserProfile).
fn user_profile() -> PathBuf {
    #[cfg(windows)]
    {
        crate::platform::windows_platform::win::user_profile()
    }
    #[cfg(not(windows))]
    {
        PathBuf::from(std::env::var("HOME").unwrap_or_default())
    }
}

/// The report for a build that stopped (old Shell.cs CopyTheReport): the launcher's and tools' versions, the OS, the step it
/// stopped at, why, the command, the game folder and the install with their free space, the PC and the switches set, then
/// the logs.
pub fn for_build(ctx: &TriforceContext, result: Option<&BuildResult>, build_lines: &str, tools_version: Option<&str>, failure: Option<&str>) -> String {
    let room = |folder: &Path| match ctx.free_bytes(folder) {
        Some(free) => format!(" ({} has {} GB free)", ctx.platform().disk(folder), free >> 30),
        None => String::new(),
    };
    let step = result
        .and_then(|r| r.stopped_at.as_deref())
        .and_then(build_stages::find)
        .map(|st| format!("\"{}\"", st.text))
        .unwrap_or_else(|| "its start".to_string());
    let second = match (result, failure) {
        (None, Some(f)) => format!("It stopped before the build itself: {f}"),
        _ => format!(
            "The build stopped at {} after {}: {}",
            step,
            build_clock::span(result.map(|r| r.elapsed).unwrap_or_default()),
            result.and_then(|r| r.failure.clone()).or(failure.map(str::to_string)).unwrap_or_else(|| "no reason given".into())
        ),
    };
    let out = result.and_then(|r| r.out_folder.clone());
    let home = ctx.home();
    let known = vec![
        format!("Triforce {}, tools {}, {}", build_info::VERSION, tools_version.unwrap_or("none"), os_version_string()),
        second,
        result.and_then(|r| r.command_line.clone()).unwrap_or_default(),
        format!("Game folder: {}{}", out.as_deref().unwrap_or(""), out.as_deref().map(|o| room(Path::new(o))).unwrap_or_default()),
        format!("Launcher: {}{}", home.display(), room(&home)),
        pc(),
        switches(std::env::vars_os().map(|(k, _)| k.to_string_lossy().into_owned())),
    ];
    let profile = user_profile().to_string_lossy().into_owned();
    #[cfg(windows)]
    let short_name = crate::platform::windows_platform::WindowsPlatform::short_name(Path::new(&profile));
    #[cfg(not(windows))]
    let short_name: Option<String> = None;
    compose(&known, build_lines, &ctx.log().read_all(), &[Some(&profile), short_name.as_deref()])
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn names_are_hidden() {
        let t = r"C:\Users\Ann\x and c:/users//ann/y and C:\Users\Anna\z and C:\Users\Ann";
        assert_eq!(no_name(t, &[Some(r"C:\Users\Ann")]), r"%USERPROFILE%\x and %USERPROFILE%/y and C:\Users\Anna\z and %USERPROFILE%");
        assert_eq!(no_name("/home/bob/.cache and /home/bobby", &[Some("/home/bob")]), "%USERPROFILE%/.cache and /home/bobby");
        assert_eq!(no_name(r"C:\x", &[Some(r"C:\"), None, Some("  ")]), r"C:\x");
    }

    #[test]
    fn tails_and_switches() {
        assert_eq!(tail("a\r\nb\nc\n\n  \n", 2), format!("b{}c", paths::NEWLINE));
        assert_eq!(switches(["RX_A", "PATH", "HOS_", "TRIFORCE_TEST_ROOT", "RX_A"]), "Switches set: RX_A, TRIFORCE_TEST_ROOT (their values are left out)");
        assert_eq!(switches(Vec::<String>::new()), "Switches set: none");
        assert!(pc().starts_with("PC: "));
    }
}
