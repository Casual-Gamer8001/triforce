//! Windows: WebView2 filling a window with no frame of its own (C#: App/Host/WinHost.cs). tao makes the window (the DWM
//! shadow kept, a maximized window kept inside the work area), wry makes the WebView2 controller in it, and the rest is
//! WebView2's own COM interface, set up as the C# host set it up: the page served from https://app.triforce/ by
//! WebResourceRequested under the page's CSP, only that page's messages taken (with the paths of files dropped on it),
//! links elsewhere opened in the player's browser, no frames of other sites, CSS app-region: drag as the title bar.
use super::{max_message, open_url, same_origin, shot, HostHandle, MessageHandler, UiTask, ORIGIN};
use crate::content::Content;
use crate::log;
use std::cell::{Cell, RefCell};
use std::path::{Path, PathBuf};
use std::rc::Rc;
use std::sync::{mpsc, Arc};
use tao::dpi::{PhysicalPosition, PhysicalSize};
use tao::event::{Event, WindowEvent};
use tao::event_loop::ControlFlow;
use tao::platform::run_return::EventLoopExtRunReturn;
use tao::platform::windows::{WindowBuilderExtWindows, WindowExtWindows};
use tao::window::{Icon, Window, WindowBuilder};
use webview2_com::Microsoft::Web::WebView2::Win32::*;
use webview2_com::{
    take_pwstr, CapturePreviewCompletedHandler, ExecuteScriptCompletedHandler, NavigationStartingEventHandler,
    ProcessFailedEventHandler, WebMessageReceivedEventHandler, WebResourceRequestedEventHandler,
};
use windows::core::{Interface, HSTRING, PWSTR};
use wry::{WebContext, WebView, WebViewBuilder, WebViewBuilderExtWindows, WebViewExtWindows};

/// The page's window size at 96 dpi (16:10), scaled to the system's scale and never over 92 % of the work area.
const WIDTH: f64 = 1280.0;
const HEIGHT: f64 = 800.0;

/// ((Triforce, 11-26) What the page may load and run: its own scripts only (no inline script, no eval), styles of its own
/// and inline ones (style attributes), pictures of its own and over https (GameBanana's), no frames, no plugins. A text
/// that got into the page unescaped then cannot run a script, nor load one.)
pub const CSP: &str = "default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data: blob: https:; \
                       media-src 'self' blob: data:; font-src 'self' data:; connect-src 'self'; object-src 'none'; frame-src 'none'; \
                       base-uri 'none'; form-action 'none'";

/// Is the WebView2 runtime on this PC? (Windows 11 always; Windows 10 nearly always via Edge.) The old Setup rolls back
/// when the new exe exits nonzero fast, so the caller checks this first and exits 3 when it is missing.
pub fn runtime_version() -> Option<String> {
    wry::webview_version().ok().filter(|v| !v.is_empty())
}

/// The page's state as the window sees it: messages posted before the page could take them wait here.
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

impl Ui {
    pub fn window(&self) -> &Window {
        &self.window
    }

    fn hwnd(&self) -> windows_sys::Win32::Foundation::HWND {
        self.window.hwnd() as _
    }

    fn core(&self) -> Option<ICoreWebView2> {
        self.webview.borrow().as_ref().map(|w| w.webview())
    }

    pub(crate) fn post(&self, json: String) {
        match self.core() {
            Some(core) if self.page.ready.get() => unsafe {
                if let Err(e) = core.PostWebMessageAsString(&HSTRING::from(json.as_str())) {
                    log::write(&format!("post: {e}"));
                }
            },
            _ => self.page.early.borrow_mut().push(json),
        }
    }

    pub(crate) fn close(&self) {
        self.exit.set(true);
    }

    pub(crate) fn activate(&self) {
        use windows_sys::Win32::UI::WindowsAndMessaging::{IsIconic, SetForegroundWindow, ShowWindow, SW_RESTORE};
        unsafe {
            if IsIconic(self.hwnd()) != 0 {
                ShowWindow(self.hwnd(), SW_RESTORE);
            }
            SetForegroundWindow(self.hwnd());
        }
    }

    pub(crate) fn attention(&self, _title: &str, _text: &str) {
        use windows_sys::Win32::UI::WindowsAndMessaging::{
            FlashWindowEx, GetForegroundWindow, FLASHWINFO, FLASHW_ALL, FLASHW_TIMERNOFG,
        };
        unsafe {
            if GetForegroundWindow() == self.hwnd() {
                return;
            }
            let f = FLASHWINFO {
                cbSize: std::mem::size_of::<FLASHWINFO>() as u32,
                hwnd: self.hwnd(),
                dwFlags: FLASHW_ALL | FLASHW_TIMERNOFG, // (all, until the window is in front)
                uCount: 0,
                dwTimeout: 0,
            };
            FlashWindowEx(&f);
        }
    }

    /// The system's own picker (IFileOpenDialog), owned by the window. None when cancelled.
    pub(crate) fn pick(&self, folder: bool, title: &str, filter_name: &str, pattern: &str) -> Option<PathBuf> {
        let d = rfd::FileDialog::new().set_title(title).set_parent(&self.window);
        if folder {
            d.pick_folder()
        } else {
            d.add_filter(filter_name, &super::extensions(pattern)).add_filter("All files", &["*"]).pick_file()
        }
    }

    pub(super) fn execute_script(&self, js: &str, done: mpsc::Sender<()>) {
        let Some(core) = self.core() else {
            let _ = done.send(());
            return;
        };
        let d2 = done.clone();
        let handler = ExecuteScriptCompletedHandler::create(Box::new(move |_, _| {
            let _ = d2.send(());
            Ok(())
        }));
        if unsafe { core.ExecuteScript(&HSTRING::from(js), &handler) }.is_err() {
            let _ = done.send(());
        }
    }

    /// The page as drawn, as a PNG file.
    pub(super) fn capture(&self, file: &str, done: mpsc::Sender<Result<(), String>>) {
        use windows::Win32::System::Com::{STGM_CREATE, STGM_WRITE};
        use windows::Win32::UI::Shell::SHCreateStreamOnFileEx;
        let d2 = done.clone();
        let r = (|| -> windows::core::Result<()> {
            let core = self.core().ok_or_else(|| windows::core::Error::from(windows::Win32::Foundation::E_POINTER))?;
            let stream = unsafe {
                SHCreateStreamOnFileEx(&HSTRING::from(file), (STGM_CREATE | STGM_WRITE).0, 0x80 /* FILE_ATTRIBUTE_NORMAL */, true, None)?
            };
            let keep = stream.clone();
            let handler = CapturePreviewCompletedHandler::create(Box::new(move |r| {
                drop(keep); // (the file is complete once its stream is released)
                let _ = d2.send(r.map_err(|e| e.message()));
                Ok(())
            }));
            unsafe { core.CapturePreview(COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG, &stream, &handler) }
        })();
        if let Err(e) = r {
            let _ = done.send(Err(e.message()));
        }
    }
}

/// The window's size and place: 1280 x 800 at the system's scale, never bigger than 92 % of the work area (keeps the
/// 16:10 shape), centred in the work area.
fn placement() -> (PhysicalPosition<i32>, PhysicalSize<u32>) {
    use windows_sys::Win32::Foundation::RECT;
    use windows_sys::Win32::UI::HiDpi::GetDpiForSystem;
    use windows_sys::Win32::UI::WindowsAndMessaging::{SystemParametersInfoW, SPI_GETWORKAREA};
    let mut work = RECT { left: 0, top: 0, right: 1920, bottom: 1080 };
    let dpi = unsafe {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &mut work as *mut RECT as *mut _, 0);
        GetDpiForSystem()
    };
    let (ww, wh) = ((work.right - work.left) as f64, (work.bottom - work.top) as f64);
    let k = (dpi as f64 / 96.0).min((ww * 0.92 / WIDTH).min(wh * 0.92 / HEIGHT));
    let (w, h) = ((WIDTH * k) as i32, (HEIGHT * k) as i32);
    let (x, y) = (work.left + (ww as i32 - w) / 2, work.top + (wh as i32 - h) / 2);
    (PhysicalPosition::new(x, y), PhysicalSize::new(w as u32, h as u32))
}

fn fail(e: impl std::fmt::Display) -> ! {
    use windows_sys::Win32::UI::WindowsAndMessaging::{MessageBoxW, MB_ICONERROR};
    log::write(&format!("webview: {e}"));
    let text = format!("Triforce could not open its window (Microsoft Edge WebView2 failed to start).\n\n{e}");
    let wide = |s: &str| s.encode_utf16().chain(Some(0)).collect::<Vec<u16>>();
    unsafe { MessageBoxW(std::ptr::null_mut(), wide(&text).as_ptr(), wide("Triforce").as_ptr(), MB_ICONERROR) };
    std::process::exit(3);
}

/// Opens the window on the page and returns when it closes. On the main thread, with the loop the handle came from.
pub fn run(
    mut event_loop: super::EventLoop,
    handle: HostHandle,
    content: Arc<Content>,
    data_dir: &Path,
    dev_tools: bool,
    on_message: MessageHandler,
) {
    let (pos, size) = placement();
    let icon = Icon::from_rgba(include_bytes!(concat!(env!("OUT_DIR"), "/icon64.rgba")).to_vec(), 64, 64).ok();
    let window = WindowBuilder::new()
        .with_title("Triforce")
        .with_window_classname("TriforceLauncher")
        .with_decorations(false)
        .with_undecorated_shadow(true) // (Windows' own shadow and rounded corners)
        .with_resizable(false) // (fixed size, maximize allowed: as the C# window, no sizing border)
        .with_maximizable(true)
        .with_inner_size(size)
        .with_position(pos)
        .with_window_icon(icon)
        .with_background_color((10, 9, 8, 255))
        .build(&event_loop)
        .unwrap_or_else(|e| fail(e));
    dwm_look(window.hwnd() as _);

    let mut context = WebContext::new(Some(data_dir.to_path_buf()));
    // ((Triforce, 12-10, v1.0) the environment made here, with the C# launcher's options (environment()); another process
    // holding the data folder with other options (0x8007139F): this run's web view in a folder of its own instead)
    let webview = match build_webview(&window, &mut context, data_dir, dev_tools) {
        Err(e) if invalid_state(&e) => {
            let own = data_dir.with_file_name("webview-2");
            log::write(&format!("webview: {} is held with other options ({e}): this run uses {}", data_dir.display(), own.display()));
            build_webview(&window, &mut context, &own, dev_tools)
        }
        r => r,
    }
    .unwrap_or_else(|e| fail(e));

    let page = Rc::new(Page::default());
    if let Err(e) = unsafe { set_up(&webview, content, page.clone(), handle.clone(), dev_tools, on_message) } {
        fail(e);
    }
    let start = format!("{ORIGIN}ui/index.html{}", std::env::var("TRIFORCE_START").unwrap_or_default());
    if let Err(e) = unsafe { webview.webview().Navigate(&HSTRING::from(start.as_str())) } {
        fail(e);
    }
    let _ = webview.focus();

    let ui = Ui { window, webview: RefCell::new(Some(webview)), page, exit: Cell::new(false) };
    event_loop.run_return(|event, _, flow| {
        *flow = ControlFlow::Wait;
        match event {
            Event::UserEvent(task) => {
                let task: UiTask = task;
                if std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| task(&ui))).is_err() {
                    log::write("ui: a task failed");
                }
            }
            Event::WindowEvent { event, .. } => match event {
                WindowEvent::CloseRequested => ui.exit.set(true),
                // (the page's maximize button shows the state; sent at every size change, as WM_SIZE did)
                WindowEvent::Resized(_) => ui.post(max_message(ui.window.is_maximized())),
                // (give the page the keyboard back when the window is in front again)
                WindowEvent::Focused(true) => {
                    if let Some(w) = ui.webview.borrow().as_ref() {
                        let _ = w.focus();
                    }
                }
                _ => {}
            },
            _ => {}
        }
        if ui.exit.get() {
            *flow = ControlFlow::Exit;
        }
    });
    // (the controller closed before the window goes)
    drop(ui.webview.borrow_mut().take());
    drop(context);
}

/// The browser arguments the C# launcher gives its WebView2 (WinHost.cs), and the only environment option it sets.
const BROWSER_ARGS: &str = "--autoplay-policy=no-user-gesture-required --disable-features=msSmartScreenProtection";

/// ((Triforce, 12-10, v1.0) The web view's environment, made here with the C# launcher's options exactly: its browser
/// arguments and nothing else. wry's own adds Language (the user's UI language), and WebView2 refuses a second process on
/// the same data folder whose options differ: its controller fails with 0x8007139F (ERROR_INVALID_STATE). That second
/// process is every self-update's: the C# v0.9.3.1 launcher that downloaded this one waits, minimized, with its WebView2
/// browser still holding <data>\webview, until this window is up. With wry's options the update ended in "could not open
/// its window" (exit 3), and the old launcher put itself back and never fetched this release again (SetupSkip). Measured
/// with two processes on one folder: the C#'s options twice share one browser process; + Language = 0x8007139F; another
/// TargetCompatibleBrowserVersion alone = fine.)
unsafe fn environment(data_dir: &Path) -> windows::core::Result<ICoreWebView2Environment> {
    use windows::Win32::Foundation::{E_POINTER, E_UNEXPECTED};
    let options = webview2_com::CoreWebView2EnvironmentOptions::default();
    options.set_additional_browser_arguments(BROWSER_ARGS.to_string());
    let (tx, rx) = mpsc::channel();
    CreateCoreWebView2EnvironmentWithOptions(
        windows::core::PCWSTR::null(),
        &HSTRING::from(data_dir.as_os_str()),
        &ICoreWebView2EnvironmentOptions::from(options),
        &webview2_com::CreateCoreWebView2EnvironmentCompletedHandler::create(Box::new(move |code, env| {
            let r = code.and_then(|()| env.ok_or_else(|| windows::core::Error::from(E_POINTER)));
            tx.send(r).map_err(|_| windows::core::Error::from(E_UNEXPECTED))
        })),
    )?;
    match webview2_com::wait_with_pump(rx) {
        Ok(r) => r,
        Err(e) => Err(windows::core::Error::new(E_UNEXPECTED, format!("{e:?}"))),
    }
}

/// Did WebView2 refuse the data folder because another process holds it with other options (0x8007139F)?
fn invalid_state(e: &wry::Error) -> bool {
    const INVALID_STATE: windows::core::HRESULT = windows::core::HRESULT(0x8007139Fu32 as i32);
    match e {
        wry::Error::WebView2Error(webview2_com::Error::WindowsError(w)) => w.code() == INVALID_STATE,
        _ => format!("{e:?}").contains("0x8007139F"),
    }
}

/// The web view in the window, its environment in data_dir (environment()).
fn build_webview(window: &Window, context: &mut WebContext, data_dir: &Path, dev_tools: bool) -> wry::Result<WebView> {
    let env = unsafe { environment(data_dir) }.map_err(|e| wry::Error::WebView2Error(webview2_com::Error::WindowsError(e)))?;
    WebViewBuilder::new_with_web_context(context)
        .with_environment(env)
        .with_background_color((10, 9, 8, 255))
        .with_devtools(dev_tools)
        .with_hotkeys_zoom(false)
        .with_browser_accelerator_keys(dev_tools)
        .with_default_context_menus(dev_tools)
        // Only our own page lives in this window; a link elsewhere opens in the player's browser.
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
        .build(window)
}

/// Dark title-bar colours for the system's own pieces (the snap layout flyout, the system menu) and rounded corners.
fn dwm_look(hwnd: windows_sys::Win32::Foundation::HWND) {
    use windows_sys::Win32::Graphics::Dwm::{DwmSetWindowAttribute, DWMWA_USE_IMMERSIVE_DARK_MODE, DWMWA_WINDOW_CORNER_PREFERENCE, DWMWCP_ROUND};
    unsafe {
        let dark: i32 = 1;
        DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE as u32, &dark as *const i32 as *const _, 4);
        let round: i32 = DWMWCP_ROUND;
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE as u32, &round as *const i32 as *const _, 4);
    }
}

/// The URL's path (with its query): "https://app.triforce/ui/x.js?v=1" -> "/ui/x.js?v=1".
fn path_of(uri: &str) -> &str {
    let rest = uri.find("://").map(|i| &uri[i + 3..]).unwrap_or(uri);
    rest.find('/').map(|i| &rest[i..]).unwrap_or("/")
}

unsafe fn set_up(
    webview: &WebView,
    content: Arc<Content>,
    page: Rc<Page>,
    handle: HostHandle,
    dev_tools: bool,
    on_message: MessageHandler,
) -> windows::core::Result<()> {
    unsafe {
        let core = webview.webview();
        let env = webview.environment();
        let mut token = 0i64;

        let s = core.Settings()?;
        s.SetAreDevToolsEnabled(dev_tools)?;
        s.SetAreDefaultContextMenusEnabled(dev_tools)?;
        s.SetIsZoomControlEnabled(false)?;
        s.SetIsStatusBarEnabled(false)?;
        if let Ok(s) = s.cast::<ICoreWebView2Settings3>() {
            s.SetAreBrowserAcceleratorKeysEnabled(dev_tools)?;
        }
        if let Ok(s) = s.cast::<ICoreWebView2Settings4>() {
            s.SetIsPasswordAutosaveEnabled(false)?;
            s.SetIsGeneralAutofillEnabled(false)?;
        }
        if let Ok(s) = s.cast::<ICoreWebView2Settings5>() {
            s.SetIsPinchZoomEnabled(false)?;
        }
        if let Ok(s) = s.cast::<ICoreWebView2Settings6>() {
            s.SetIsSwipeNavigationEnabled(false)?;
        }
        match s.cast::<ICoreWebView2Settings9>() {
            // (CSS app-region: drag = our title bar: move, snap, double-click)
            Ok(s) => s.SetIsNonClientRegionSupportEnabled(true)?,
            Err(_) => log::write("webview: no non-client regions (an old runtime): the bar cannot move the window"),
        }

        // ---- the page and the game's media, from https://app.triforce/ ----
        core.AddWebResourceRequestedFilter(&HSTRING::from(format!("{ORIGIN}*")), COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL)?;
        let env2 = env.clone();
        core.add_WebResourceRequested(
            &WebResourceRequestedEventHandler::create(Box::new(move |_, args| {
                let Some(args) = args else { return Ok(()) };
                let uri = {
                    let mut p = PWSTR::null();
                    args.Request()?.Uri(&mut p)?;
                    take_pwstr(p)
                };
                // (no Access-Control-Allow-Origin: only the page itself, on this origin, reads what is served here)
                let response = match content.get(path_of(&uri)) {
                    Some((data, mime)) => {
                        let stream = windows::Win32::UI::Shell::SHCreateMemStream(Some(&data));
                        let mut headers = format!("Content-Type: {mime}\r\nCache-Control: no-store");
                        if mime.to_ascii_lowercase().starts_with("text/html") {
                            headers.push_str(&format!("\r\nContent-Security-Policy: {CSP}"));
                        }
                        env2.CreateWebResourceResponse(stream.as_ref(), 200, &HSTRING::from("OK"), &HSTRING::from(headers))?
                    }
                    None => env2.CreateWebResourceResponse(
                        None::<&windows::Win32::System::Com::IStream>,
                        404,
                        &HSTRING::from("Not Found"),
                        &HSTRING::from("Cache-Control: no-store"),
                    )?,
                };
                args.SetResponse(&response)
            })),
            &mut token,
        )?;

        // ---- the page's messages ----
        let shot_handle = handle.clone();
        core.add_WebMessageReceived(
            &WebMessageReceivedEventHandler::create(Box::new(move |sender, args| {
                let Some(args) = args else { return Ok(()) };
                let source = {
                    let mut p = PWSTR::null();
                    args.Source(&mut p)?;
                    take_pwstr(p)
                };
                // ((Triforce, 11-26) only the launcher's own page speaks to the launcher)
                if !same_origin(&source) {
                    log::write(&format!("message from {source} left out"));
                    return Ok(());
                }
                let json = {
                    let mut p = PWSTR::null();
                    match args.TryGetWebMessageAsString(&mut p) {
                        Ok(()) => take_pwstr(p),
                        Err(_) => {
                            let mut p = PWSTR::null();
                            args.WebMessageAsJson(&mut p)?;
                            take_pwstr(p)
                        }
                    }
                };
                let files = dropped_files(&args);
                if json.contains("\"t\":\"ready\"") {
                    page.ready.set(true);
                    if let Some(core) = sender.as_ref() {
                        for p in page.early.borrow_mut().drain(..) {
                            let _ = core.PostWebMessageAsString(&HSTRING::from(p.as_str()));
                        }
                    }
                    if let Ok(spec) = std::env::var("TRIFORCE_SHOT") {
                        if !spec.is_empty() {
                            let h = shot_handle.clone();
                            std::thread::spawn(move || shot(h, spec));
                        }
                    }
                }
                on_message(json, files);
                Ok(())
            })),
            &mut token,
        )?;

        // ((Triforce, 11-26) no frame of another site inside the page: the page has none, and one could post messages)
        core.add_FrameNavigationStarting(
            &NavigationStartingEventHandler::create(Box::new(|_, args| {
                let Some(args) = args else { return Ok(()) };
                let mut p = PWSTR::null();
                args.Uri(&mut p)?;
                if !same_origin(&take_pwstr(p)) {
                    args.SetCancel(true)?;
                }
                Ok(())
            })),
            &mut token,
        )?;

        core.add_ProcessFailed(
            &ProcessFailedEventHandler::create(Box::new(|_, args| {
                let mut kind = COREWEBVIEW2_PROCESS_FAILED_KIND::default();
                if let Some(args) = args {
                    args.ProcessFailedKind(&mut kind)?;
                }
                log::write(&format!("webview process failed: {}", kind.0));
                Ok(())
            })),
            &mut token,
        )?;
        Ok(())
    }
}

/// The full paths of the files dropped with a message (chrome.webview.postMessageWithAdditionalObjects), which a page
/// alone can never see.
unsafe fn dropped_files(args: &ICoreWebView2WebMessageReceivedEventArgs) -> Vec<String> {
    let mut files = Vec::new();
    unsafe {
        let Ok(args2) = args.cast::<ICoreWebView2WebMessageReceivedEventArgs2>() else { return files };
        let Ok(objects) = args2.AdditionalObjects() else { return files };
        let mut n = 0u32;
        if objects.Count(&mut n).is_err() {
            return files;
        }
        for i in 0..n {
            let Ok(o) = objects.GetValueAtIndex(i) else { continue };
            let Ok(f) = o.cast::<ICoreWebView2File>() else { continue };
            let mut p = PWSTR::null();
            if f.Path(&mut p).is_ok() {
                files.push(take_pwstr(p));
            }
        }
    }
    files
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn requests_are_served_by_their_path() {
        assert_eq!(path_of("https://app.triforce/ui/index.html"), "/ui/index.html");
        assert_eq!(path_of("https://app.triforce/ui/app.js?v=2#x"), "/ui/app.js?v=2#x");
        assert_eq!(path_of("https://app.triforce"), "/");
    }

    #[test]
    fn the_csp_is_the_csharp_one() {
        assert!(CSP.starts_with("default-src 'self'; script-src 'self';"));
        assert!(CSP.ends_with("base-uri 'none'; form-action 'none'"));
        assert!(!CSP.contains("unsafe-eval"));
    }
}
