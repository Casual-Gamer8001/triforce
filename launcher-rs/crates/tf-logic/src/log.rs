//! Ports `launcher/Logic/Log.cs`: setup.log, what the launcher checked, downloaded and ran, for bug reports (old Setup.cs
//! Program.Log). Windows: beside the installed launcher (<install>\setup.log, the old place); Linux:
//! ${XDG_STATE_HOME}/triforce/setup.log. A line is "yyyy-MM-dd HH:mm:ss  <text>"; the file is deleted once it is over 2 MiB.
//! Nothing is written under NoWrites.

use std::io::Write as _;
use std::path::PathBuf;
use std::sync::{Arc, Mutex};

use crate::paths;
use crate::triforce_context::TriforceContext;

/// A listener of the log's lines (the App may show them; a test reads them).
pub type WrittenHandler = Arc<dyn Fn(&str) + Send + Sync>;

/// What the log keeps between calls: its lock and its listeners (one per context).
#[derive(Default)]
pub struct LogState {
    gate: Mutex<()>,
    written: Mutex<Vec<WrittenHandler>>,
}

/// The log of a context (`ctx.log()`).
pub struct Log<'a> {
    ctx: &'a TriforceContext,
}

impl<'a> Log<'a> {
    pub(crate) fn new(ctx: &'a TriforceContext) -> Self {
        Self { ctx }
    }

    fn state(&self) -> &LogState {
        self.ctx.log_state()
    }

    /// Written += handler: every line as it is written.
    pub fn on_written(&self, handler: WrittenHandler) {
        if let Ok(mut w) = self.state().written.lock() {
            w.push(handler);
        }
    }

    /// The log file.
    pub fn file_path(&self) -> PathBuf {
        self.ctx.platform().log_folder(&self.ctx.home()).join("setup.log")
    }

    /// One line: to the listeners, then (unless NoWrites) to the file, quietly when it cannot be written.
    pub fn write(&self, line: &str) {
        let handlers: Vec<WrittenHandler> = self.state().written.lock().map(|w| w.clone()).unwrap_or_default();
        for h in handlers {
            h(line);
        }
        if self.ctx.no_writes() {
            return;
        }
        let Ok(_g) = self.state().gate.lock() else { return };
        let file = self.file_path();
        let _ = (|| -> std::io::Result<()> {
            if let Some(dir) = file.parent() {
                std::fs::create_dir_all(dir)?;
            }
            if file.metadata().map(|m| m.is_file() && m.len() > (2 << 20)).unwrap_or(false) {
                std::fs::remove_file(&file)?;
            }
            let mut f = std::fs::OpenOptions::new().create(true).append(true).open(&file)?;
            let stamp = chrono::Local::now().format("%Y-%m-%d %H:%M:%S");
            f.write_all(format!("{stamp}  {line}{}", paths::NEWLINE).as_bytes())
        })();
    }

    /// The whole log, "" when there is none.
    pub fn read_all(&self) -> String {
        let Ok(_g) = self.state().gate.lock() else { return String::new() };
        let f = self.file_path();
        if f.is_file() {
            paths::read_text(&f).unwrap_or_default()
        } else {
            String::new()
        }
    }
}
