//! The window the page lives in (C#: App/Host/IHost.cs, WinHost.cs, LinuxHost.cs). One window, made with tao, and the
//! page in it, made with wry:
//!   Windows: WebView2 in a window with no frame of its own (the page draws the bar and the three window buttons), the
//!            page served from https://app.triforce/ by WebResourceRequested (a real secure origin, so the page behaves
//!            exactly as in a browser); dropped files arrive with their full paths (postMessageWithAdditionalObjects).
//!   Linux:   WebKitGTK in a window the desktop frames (on a Steam Deck in Game Mode, gamescope shows it full screen), the
//!            page served from app://localhost/; dropped files come as file:// links in the JSON.
//! Everything here that touches the window runs on the window's thread; other threads hand it work with [`HostHandle`].
use std::path::PathBuf;
use std::sync::{Arc, Mutex};

#[cfg(windows)]
mod win;
#[cfg(windows)]
pub use win::{run, runtime_version, Ui};

#[cfg(unix)]
mod linux;
#[cfg(unix)]
pub use linux::{missing_library, run, Ui};

/// Work for the window's thread.
pub type UiTask = Box<dyn FnOnce(&Ui) + Send>;

/// A message from the page: its JSON, and the full paths of any files dropped with it.
pub type MessageHandler = Box<dyn Fn(String, Vec<String>)>;

/// The window's event loop. Made first, on the main thread; the handle comes from it before the window opens.
pub type EventLoop = tao::event_loop::EventLoop<UiTask>;

pub fn event_loop() -> EventLoop {
    tao::event_loop::EventLoopBuilder::<UiTask>::with_user_event().build()
}

/// Where the page is served from (ends with a slash).
#[cfg(windows)]
pub const ORIGIN: &str = "https://app.triforce/";
#[cfg(unix)]
pub const ORIGIN: &str = "app://localhost/";

/// True when the page draws the title bar itself (Windows); false when the desktop draws it (Linux).
pub const CUSTOM_CHROME: bool = cfg!(windows);

/// The window, from any thread (C#: IHost's methods; each one runs on the window's thread).
#[derive(Clone)]
pub struct HostHandle {
    proxy: Arc<Mutex<tao::event_loop::EventLoopProxy<UiTask>>>,
}

impl HostHandle {
    pub fn new(event_loop: &EventLoop) -> HostHandle {
        HostHandle { proxy: Arc::new(Mutex::new(event_loop.create_proxy())) }
    }

    /// Runs `f` on the window's thread (dropped when the window is gone).
    pub fn invoke(&self, f: impl FnOnce(&Ui) + Send + 'static) {
        let _ = self.proxy.lock().unwrap_or_else(|e| e.into_inner()).send_event(Box::new(f));
    }

    /// Sends one JSON message to the page (kept until the page says it is ready).
    pub fn post(&self, json: String) {
        self.invoke(move |ui| ui.post(json));
    }

    pub fn minimize(&self) {
        self.invoke(|ui| ui.window().set_minimized(true));
    }

    pub fn toggle_maximize(&self) {
        self.invoke(|ui| {
            let w = ui.window();
            w.set_maximized(!w.is_maximized());
        });
    }

    pub fn close(&self) {
        self.invoke(|ui| ui.close());
    }

    pub fn activate(&self) {
        self.invoke(|ui| ui.activate());
    }

    /// Asks for the player's eye without taking the focus (Windows: the taskbar button flashes until the window is in
    /// front; Linux: a desktop notification).
    pub fn attention(&self, title: &str, text: &str) {
        let (title, text) = (title.to_string(), text.to_string());
        self.invoke(move |ui| ui.attention(&title, &text));
    }

    /// The system's file (or folder) picker on the window's thread (it must be), then `then` with the choice on a worker
    /// thread; nothing when the player cancels.
    pub fn pick(
        &self,
        folder: bool,
        title: &str,
        filter_name: &str,
        pattern: &str,
        then: impl FnOnce(PathBuf) + Send + 'static,
    ) {
        let (title, filter_name, pattern) = (title.to_string(), filter_name.to_string(), pattern.to_string());
        self.invoke(move |ui| {
            let path = ui.pick(folder, &title, &filter_name, &pattern);
            if let Some(path) = path {
                std::thread::spawn(move || then(path));
            }
        });
    }
}

/// The file dialog's filter: "*.nup" -> ["nup"], "*.*" / "*" -> ["*"].
#[cfg_attr(not(windows), allow(dead_code))] // (the Windows window's; GTK takes the patterns as they are)
pub(crate) fn extensions(pattern: &str) -> Vec<String> {
    pattern
        .split(';')
        .map(|p| p.trim().trim_start_matches("*.").trim_start_matches('*').to_string())
        .map(|e| if e.is_empty() || e == "*" { "*".to_string() } else { e })
        .collect()
}

/// A link elsewhere opens in the player's browser (http and https only).
pub(crate) fn open_url(url: &str) {
    let lower = url.to_ascii_lowercase();
    if !lower.starts_with("https://") && !lower.starts_with("http://") {
        return;
    }
    #[cfg(windows)]
    {
        use std::os::windows::ffi::OsStrExt;
        let wide = |s: &str| std::ffi::OsStr::new(s).encode_wide().chain(Some(0)).collect::<Vec<u16>>();
        let (verb, file) = (wide("open"), wide(url));
        unsafe {
            windows_sys::Win32::UI::Shell::ShellExecuteW(
                std::ptr::null_mut(),
                verb.as_ptr(),
                file.as_ptr(),
                std::ptr::null(),
                std::ptr::null(),
                windows_sys::Win32::UI::WindowsAndMessaging::SW_SHOWNORMAL,
            );
        }
    }
    #[cfg(unix)]
    {
        let _ = std::process::Command::new("xdg-open").arg(url).spawn();
    }
}

/// Is `uri` on the page's own origin (any case, as the C# compared)?
pub(crate) fn same_origin(uri: &str) -> bool {
    uri.len() >= ORIGIN.len() && uri[..ORIGIN.len()].eq_ignore_ascii_case(ORIGIN)
}

/// Testing: TRIFORCE_SHOT="a.png@3000;b.png@9000" saves the page as drawn at those times (ms after the page is up), then
/// closes the window (a single "a.png" uses TRIFORCE_SHOT_DELAY, default 2500): (file, ms) in order.
pub(crate) fn shot_plan(spec: &str, default_ms: u64) -> Vec<(String, u64)> {
    spec.split(';')
        .filter(|p| !p.is_empty())
        .map(|part| match part.rfind('@') {
            Some(at) if at > 2 => match part[at + 1..].parse::<u64>() {
                Ok(ms) => (part[..at].to_string(), ms),
                Err(_) => (part.to_string(), default_ms),
            },
            _ => (part.to_string(), default_ms),
        })
        .collect()
}

/// Testing (TRIFORCE_SHOT, with TRIFORCE_SHOT_JS run in the page first): the page saved as drawn at the planned times,
/// then the window closed. Started on its own thread when the page says it is ready.
pub(crate) fn shot(handle: HostHandle, spec: String) {
    let run = || -> Result<(), String> {
        if let Ok(js) = std::env::var("TRIFORCE_SHOT_JS") {
            if !js.is_empty() {
                let (tx, rx) = std::sync::mpsc::channel();
                handle.invoke(move |ui| ui.execute_script(&js, tx));
                let _ = rx.recv_timeout(std::time::Duration::from_secs(30));
            }
        }
        let t0 = std::time::Instant::now();
        let def = std::env::var("TRIFORCE_SHOT_DELAY").ok().and_then(|d| d.parse().ok()).unwrap_or(2500);
        for (file, ms) in shot_plan(&spec, def) {
            std::thread::sleep(std::time::Duration::from_millis(ms).saturating_sub(t0.elapsed()));
            let (tx, rx) = std::sync::mpsc::channel();
            let f = file.clone();
            handle.invoke(move |ui| ui.capture(&f, tx));
            rx.recv_timeout(std::time::Duration::from_secs(30)).map_err(|_| "the capture did not finish".to_string())??;
            crate::log::write(&format!("shot {file}"));
        }
        Ok(())
    };
    if let Err(e) = run() {
        crate::log::write(&format!("shot: {e}"));
    }
    handle.close();
}

/// The JSON message the page takes for the window's maximized state.
#[cfg_attr(not(windows), allow(dead_code))] // (the Windows window's; on Linux the desktop draws the buttons)
pub(crate) fn max_message(on: bool) -> String {
    format!("{{\"t\":\"max\",\"on\":{on}}}")
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn shots_are_read_as_the_csharp_read_them() {
        assert_eq!(shot_plan("a.png", 2500), vec![("a.png".to_string(), 2500)]);
        assert_eq!(
            shot_plan("C:\\x\\a.png@3000;b.png@9000;", 2500),
            vec![("C:\\x\\a.png".to_string(), 3000), ("b.png".to_string(), 9000)]
        );
        // (an @ too early is part of the name, as `at > 2` in the C#)
        assert_eq!(shot_plan("a@1", 7), vec![("a@1".to_string(), 7)]);
        assert_eq!(shot_plan("pic.png@soon", 7), vec![("pic.png@soon".to_string(), 7)]);
    }

    #[test]
    fn filters_and_origin() {
        assert_eq!(extensions("*.nup"), vec!["nup"]);
        assert_eq!(extensions("*.*"), vec!["*"]);
        assert_eq!(extensions("*.zip;*.7z"), vec!["zip", "7z"]);
        assert!(same_origin(&format!("{}ui/index.html", ORIGIN.to_uppercase())));
        assert!(!same_origin("https://example.com/"));
        assert_eq!(max_message(true), "{\"t\":\"max\",\"on\":true}");
    }
}
