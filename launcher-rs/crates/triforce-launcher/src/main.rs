//! TriforceSetup.exe (Windows) / triforce-launcher (Linux): the launcher's window (C#: App/Program.cs).
//! Exit codes the old Setup understands when it swaps itself for this exe (research/02 §2): nonzero before the "up" event
//! = roll back to the old one. 3 = no web view on this PC. 4 (Linux) = GTK or WebKitGTK missing: AppRun opens the classic
//! builder window instead.
#![cfg_attr(windows, windows_subsystem = "windows")]

mod backend;
mod content;
mod host;
mod log;

use std::path::PathBuf;
use std::sync::Arc;

fn main() {
    std::process::exit(run());
}

fn run() -> i32 {
    let args: Vec<String> = std::env::args_os().skip(1).map(|a| a.to_string_lossy().into_owned()).collect();
    let data_dir = data_dir();
    let _ = std::fs::create_dir_all(&data_dir);
    log::set_file(data_dir.join("launcher.log"));
    log::write(&format!("start {}", args.join(" ")));
    let dev = args.iter().any(|a| a == "--devtools") || std::env::var("TRIFORCE_DEVTOOLS").as_deref() == Ok("1");

    // The old Setup's start contract (research/02): arguments, one instance, the "up" event, the old exe removed.
    let ctx = tf_logic::TriforceContext::create(None, None);
    let start = match tf_logic::startup::run(&ctx, &args) {
        Ok(s) => s,
        // (the C# start-up threw, and .NET ended the process with its own nonzero code: 1 here, logged)
        Err(e) => {
            log::write(&format!("startup failed: {e:#}"));
            return 1;
        }
    };
    log::write(&format!(
        "startup: {:?}{}",
        start.screen,
        start.message.as_ref().map(|m| format!(" ({m})")).unwrap_or_default()
    ));
    if start.screen == tf_logic::startup::StartScreen::Exit {
        return start.exit_code;
    }

    let content = Arc::new(content::Content::new());
    #[cfg(windows)]
    if host::runtime_version().is_none() {
        log::write("no WebView2 runtime");
        return 3;
    }
    #[cfg(unix)]
    if let Some(lib) = host::missing_library() {
        log::write(&format!("missing {lib}: the classic builder window opens instead"));
        return 4;
    }

    let event_loop = host::event_loop();
    let handle = host::HostHandle::new(&event_loop);
    let app = backend::Backend::new(handle.clone(), content.clone(), ctx, start, data_dir.clone());
    let on_message = {
        let app = app.clone();
        Box::new(move |json: String, files: Vec<String>| app.on_message(json, files))
    };
    host::run(event_loop, handle, content, &data_dir.join("webview"), dev, on_message);
    app.shutdown();
    log::write("end");
    0
}

/// The launcher's own working data (web view cache, log, decoded game media). Under TRIFORCE_TEST_ROOT everything stays
/// inside that folder.
fn data_dir() -> PathBuf {
    if let Some(test) = std::env::var_os("TRIFORCE_TEST_ROOT").filter(|t| !t.is_empty()) {
        return std::path::absolute(PathBuf::from(test)).unwrap_or_default().join("launcher");
    }
    #[cfg(windows)]
    {
        let local = std::env::var_os("LOCALAPPDATA").map(PathBuf::from).unwrap_or_default();
        local.join("Triforce").join("launcher")
    }
    #[cfg(unix)]
    {
        let xdg = std::env::var_os("XDG_CACHE_HOME").filter(|x| !x.is_empty()).map(PathBuf::from);
        let home = std::env::var_os("HOME").map(PathBuf::from).unwrap_or_default();
        xdg.unwrap_or_else(|| home.join(".cache")).join("triforce-launcher")
    }
}
