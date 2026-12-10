//! A plain text log beside the launcher's data (launcher.log). Never fails (C#: App/Log.cs).
use std::io::Write;
use std::path::PathBuf;
use std::sync::Mutex;

static FILE: Mutex<Option<PathBuf>> = Mutex::new(None);

/// Where the lines go from now on (until then, to stderr).
pub fn set_file(path: PathBuf) {
    *FILE.lock().unwrap_or_else(|e| e.into_inner()) = Some(path);
}

/// (Environment.NewLine, as the C# wrote the lines)
#[cfg(windows)]
const NL: &str = "\r\n";
#[cfg(not(windows))]
const NL: &str = "\n";

/// One line, "yyyy-MM-dd HH:mm:ss.fff  <line>".
pub fn write(line: &str) {
    let s = format!("{}  {}{}", chrono::Local::now().format("%Y-%m-%d %H:%M:%S%.3f"), line, NL);
    let file = FILE.lock().unwrap_or_else(|e| e.into_inner());
    match file.as_ref() {
        Some(p) => {
            if let Ok(mut f) = std::fs::OpenOptions::new().create(true).append(true).open(p) {
                let _ = f.write_all(s.as_bytes());
            }
        }
        None => {
            let _ = std::io::stderr().write_all(s.as_bytes());
        }
    }
}
