//! Linux: WebKitGTK in a window the desktop frames (C#: App/Host/LinuxHost.cs). On a Steam Deck in Game Mode, gamescope
//! shows it full screen. The page opens at app://localhost/ui/index.html, so it and everything it loads come through the
//! app:// scheme on one origin. Dropped files: WebKitGTK puts file:// links in the drop's text/uri-list, so the page sends
//! them in the JSON. The page speaks Photino's bridge (window.external.sendMessage / receiveMessage); a small script at
//! document start gives it that over wry's.
use super::{open_url, same_origin, shot, MessageHandler, UiTask, ORIGIN};
use crate::content::Content;
use crate::log;
use std::borrow::Cow;
use std::cell::{Cell, RefCell};
use std::path::{Path, PathBuf};
use std::rc::Rc;
use std::sync::{mpsc, Arc};
use tao::dpi::LogicalSize;
use tao::event::{Event, WindowEvent};
use tao::event_loop::ControlFlow;
use tao::platform::run_return::EventLoopExtRunReturn;
use tao::platform::unix::WindowExtUnix;
use tao::window::{Icon, UserAttentionType, Window, WindowBuilder};
use wry::{WebContext, WebView, WebViewBuilder, WebViewBuilderExtUnix};

/// What the window links (GTK 3, WebKitGTK 4.1, libnotify), as the C# checked before opening: one missing, exit 4, and
/// AppRun opens the classic builder window instead. (The Rust exe links GTK and WebKitGTK when it loads, so a system
/// without them stops in the loader before this runs: see docs/rust-launcher.md.)
pub fn missing_library() -> Option<&'static str> {
    for lib in ["libgtk-3.so.0", "libwebkit2gtk-4.1.so.0", "libnotify.so.4"] {
        let name = std::ffi::CString::new(lib).unwrap();
        let h = unsafe { libc::dlopen(name.as_ptr(), libc::RTLD_NOW | libc::RTLD_LOCAL) };
        if h.is_null() {
            return Some(lib);
        }
    }
    None
}

/// Photino's page bridge over wry's IPC: window.external.sendMessage(s) and window.external.receiveMessage(callback).
const BRIDGE: &str = r#"(() => {
  const callbacks = [];
  window.__triforceReceive = s => { for (const c of callbacks) { try { c(s); } catch (e) { console.error(e); } } };
  window.external = {
    sendMessage: s => window.ipc.postMessage(String(s)),
    receiveMessage: c => { callbacks.push(c); }
  };
})();"#;

#[derive(Default)]
struct Page {
    ready: Cell<bool>,
    early: RefCell<Vec<String>>,
}

/// The window and its page, on the window's thread.
pub struct Ui {
    window: Window,
    webview: RefCell<Option<WebView>>,
    page: Rc<Page>,
    exit: Cell<bool>,
}

fn deliver(webview: &WebView, json: &str) {
    // (the message as a JS string literal: JSON's own quoting is one)
    let lit = serde_json::to_string(json).unwrap_or_else(|_| "\"\"".to_string());
    if let Err(e) = webview.evaluate_script(&format!("window.__triforceReceive && window.__triforceReceive({lit})")) {
        log::write(&format!("post: {e}"));
    }
}

impl Ui {
    pub fn window(&self) -> &Window {
        &self.window
    }

    pub(crate) fn post(&self, json: String) {
        match self.webview.borrow().as_ref() {
            Some(w) if self.page.ready.get() => deliver(w, &json),
            _ => self.page.early.borrow_mut().push(json),
        }
    }

    pub(crate) fn close(&self) {
        self.exit.set(true);
    }

    pub(crate) fn activate(&self) {
        self.window.set_minimized(false);
    }

    pub(crate) fn attention(&self, title: &str, text: &str) {
        // (a desktop notification, as Photino's SendNotification; the taskbar's urgency hint too)
        let _ = std::process::Command::new("notify-send").args(["--app-name=Triforce", title, text]).spawn();
        self.window.request_user_attention(Some(UserAttentionType::Informational));
    }

    /// GTK's own chooser over the window, as Photino's ShowOpenFile / ShowOpenFolder: the page's filter, then "All files".
    /// (GTK's, from the gtk tao links: rfd's GTK is another version, and only one may link libgtk-3)
    pub(crate) fn pick(&self, folder: bool, title: &str, filter_name: &str, pattern: &str) -> Option<PathBuf> {
        use gtk::prelude::*;
        let (action, ok) = if folder { (gtk::FileChooserAction::SelectFolder, "_Select") } else { (gtk::FileChooserAction::Open, "_Open") };
        let d = gtk::FileChooserDialog::with_buttons(
            Some(title),
            Some(self.window.gtk_window()),
            action,
            &[("_Cancel", gtk::ResponseType::Cancel), (ok, gtk::ResponseType::Accept)],
        );
        if !folder {
            let filter = gtk::FileFilter::new();
            filter.set_name(Some(filter_name));
            for p in pattern.split(';').map(str::trim).filter(|p| !p.is_empty()) {
                filter.add_pattern(p);
            }
            d.add_filter(filter);
            let all = gtk::FileFilter::new();
            all.set_name(Some("All files"));
            all.add_pattern("*");
            d.add_filter(all);
        }
        let path = if d.run() == gtk::ResponseType::Accept { d.filename() } else { None };
        unsafe { d.destroy() };
        path
    }

    /// Testing: runs `js` in the page; `done` when it has run.
    pub(super) fn execute_script(&self, js: &str, done: mpsc::Sender<()>) {
        let d2 = done.clone();
        let r = match self.webview.borrow().as_ref() {
            Some(w) => w.evaluate_script_with_callback(js, move |_| {
                let _ = d2.send(());
            }),
            None => Ok(()),
        };
        if r.is_err() || self.webview.borrow().is_none() {
            let _ = done.send(());
        }
    }

    /// Testing: the window as drawn, as a PNG file (GDK reads it back from the X window: the page is all it holds).
    pub(super) fn capture(&self, file: &str, done: mpsc::Sender<Result<(), String>>) {
        use gtk::prelude::*;
        let r = (|| -> Result<(), String> {
            let gw = self.window.gtk_window();
            let win = gw.window().ok_or("the window is not shown")?;
            let (w, h) = (win.width(), win.height());
            let pix = win.pixbuf(0, 0, w, h).ok_or("the window could not be read")?;
            pix.savev(file, "png", &[]).map_err(|e| e.to_string())
        })();
        let _ = done.send(r);
    }
}

/// The file:// links in a message, as paths (C#: LinuxHost.OnMessage's regex "file://([^"]+)", unescaped).
pub(crate) fn file_links(json: &str) -> Vec<String> {
    let re = regex::Regex::new(r#""file://([^"]+)""#).unwrap();
    re.captures_iter(json).map(|c| unescape(&c[1])).collect()
}

fn unescape(s: &str) -> String {
    let b = s.as_bytes();
    let mut out = Vec::with_capacity(b.len());
    let mut i = 0;
    while i < b.len() {
        if b[i] == b'%' && i + 2 < b.len() {
            if let (Some(h), Some(l)) = ((b[i + 1] as char).to_digit(16), (b[i + 2] as char).to_digit(16)) {
                out.push((h * 16 + l) as u8);
                i += 3;
                continue;
            }
        }
        out.push(b[i]);
        i += 1;
    }
    String::from_utf8(out).unwrap_or_else(|_| s.to_string())
}

pub fn run(
    mut event_loop: super::EventLoop,
    handle: super::HostHandle,
    content: Arc<Content>,
    data_dir: &Path,
    dev_tools: bool,
    on_message: MessageHandler,
) {
    let icon = Icon::from_rgba(include_bytes!(concat!(env!("OUT_DIR"), "/icon64.rgba")).to_vec(), 64, 64).ok();
    let mut builder = WindowBuilder::new()
        .with_title("Triforce")
        .with_inner_size(LogicalSize::new(1280.0, 800.0))
        .with_min_inner_size(LogicalSize::new(1024.0, 640.0))
        .with_resizable(true)
        .with_window_icon(icon);
    if let Some(m) = event_loop.primary_monitor() {
        // (centred, as Photino's Center())
        let k = m.scale_factor();
        let (w, h) = ((1280.0 * k) as i32, (800.0 * k) as i32);
        let (ms, mp) = (m.size(), m.position());
        builder = builder.with_position(tao::dpi::PhysicalPosition::new(
            mp.x + (ms.width as i32 - w).max(0) / 2,
            mp.y + (ms.height as i32 - h).max(0) / 2,
        ));
    }
    let window = match builder.build(&event_loop) {
        Ok(w) => w,
        Err(e) => {
            log::write(&format!("window: {e}"));
            std::process::exit(4);
        }
    };

    let page = Rc::new(Page::default());
    let page2 = page.clone();
    let mut context = WebContext::new(Some(data_dir.to_path_buf()));
    let start = format!("{ORIGIN}ui/index.html{}", std::env::var("TRIFORCE_START").unwrap_or_default());
    let content2 = content.clone();
    let built = WebViewBuilder::new_with_web_context(&mut context)
        // From the app scheme itself, as on Windows: a raw string would be about:blank with a null origin, so every
        // fetch of the page's own files (the music, read for Web Audio) would be cross-origin and fail in WebKitGTK.
        .with_custom_protocol("app".into(), move |_, request| {
            let uri = request.uri().to_string();
            let path = uri.find("://").map(|i| &uri[i + 3..]).unwrap_or(&uri);
            let path = path.find('/').map(|i| &path[i..]).unwrap_or("/");
            match content2.get(path) {
                Some((data, mime)) => wry::http::Response::builder()
                    .header("Content-Type", mime)
                    .header("Cache-Control", "no-store")
                    .body(Cow::Owned(data))
                    .unwrap(),
                None => wry::http::Response::builder()
                    .status(404)
                    .header("Content-Type", "text/plain")
                    .body(Cow::Borrowed(&[][..]))
                    .unwrap(),
            }
        })
        .with_initialization_script(BRIDGE)
        .with_ipc_handler(move |request| {
            // ((Triforce, 11-26) only the launcher's own page speaks to the launcher)
            let source = request.uri().to_string();
            if !source.is_empty() && !same_origin(&source) {
                log::write(&format!("message from {source} left out"));
                return;
            }
            let json = request.into_body();
            let files = file_links(&json);
            if json.contains("\"t\":\"ready\"") {
                page2.ready.set(true);
                if let Ok(spec) = std::env::var("TRIFORCE_SHOT") {
                    if !spec.is_empty() {
                        let h = handle.clone();
                        std::thread::spawn(move || shot(h, spec));
                    }
                }
            }
            on_message(json, files);
        })
        .with_devtools(dev_tools)
        .with_background_color((10, 9, 8, 255))
        .with_autoplay(true)
        .with_navigation_handler(|uri| {
            if same_origin(&uri) || uri == "about:blank" {
                true
            } else {
                open_url(&uri);
                false
            }
        })
        .with_new_window_req_handler(|uri, _| {
            open_url(&uri);
            wry::NewWindowResponse::Deny
        })
        .with_url(start)
        .build_gtk(window.default_vbox().expect("the window's box"));
    let webview = match built {
        Ok(w) => w,
        Err(e) => {
            log::write(&format!("webview: {e}"));
            std::process::exit(4);
        }
    };

    let ui = Ui { window, webview: RefCell::new(Some(webview)), page, exit: Cell::new(false) };
    event_loop.run_return(|event, _, flow| {
        *flow = ControlFlow::Wait;
        // (messages kept while the page was loading go once it says it is ready)
        if ui.page.ready.get() && !ui.page.early.borrow().is_empty() {
            let early: Vec<String> = ui.page.early.borrow_mut().drain(..).collect();
            if let Some(w) = ui.webview.borrow().as_ref() {
                for m in &early {
                    deliver(w, m);
                }
            }
        }
        match event {
            Event::UserEvent(task) => {
                let task: UiTask = task;
                if std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| task(&ui))).is_err() {
                    log::write("ui: a task failed");
                }
            }
            Event::WindowEvent { event: WindowEvent::CloseRequested, .. } => ui.exit.set(true),
            _ => {}
        }
        if ui.exit.get() {
            *flow = ControlFlow::Exit;
        }
    });
    drop(ui.webview.borrow_mut().take());
    drop(context);
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn dropped_files_come_as_links() {
        let json = r#"{"t":"drop","files":["file:///home/deck/Games/My%20Game.nup","file:///tmp/x"]}"#;
        assert_eq!(file_links(json), vec!["/home/deck/Games/My Game.nup", "/tmp/x"]);
    }
}
