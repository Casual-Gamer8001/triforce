//! Ports `launcher/Logic/Guard/Instance.cs`: one launcher at a time for an install (old Guard.cs Instance), and the handover to
//! a newer launcher.
//!
//! Two launchers on one folder each downloaded the tools into the same files, unpacked them over each other and built into the
//! same game folder. The first one holds a named mutex for as long as it runs; Windows lets go of it when the process ends,
//! however it ends. A second start for the same folder asks the first to come to the front (a named event the first one waits
//! on) and ends.
//!
//! The names are the old Setup's exactly (research/02 2.6), so an old Setup started from a stale download defers to the new
//! launcher and the other way round: Local\TriforceSetup-<FNV-1a 64 of the folder (and "|" test root), 16 hex>-<the folder's
//! last 60 characters, each one that is not a letter or digit as ->; the event "<name>-show" brings the holder forward, and
//! "<name>-up" is the handover's sign (handover).
//!
//! A mutex belongs to the thread that took it: here one thread of its own takes it, holds it and lets go of it, so the
//! launcher may release from any thread. Linux: a lock file (flock) in $XDG_RUNTIME_DIR, and a unix socket for "come forward".

use std::path::{Path, PathBuf};
use std::sync::mpsc;
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;
use std::time::{Duration, Instant};

use crate::paths;

/// One spelling for a folder, however it was typed.
fn same(path: &Path) -> String {
    let full = paths::full_path_or_same(path);
    paths::upper_invariant(paths::trim_end_seps(&full.to_string_lossy()))
}

/// FNV-1a 64 over the UTF-16 code units of a text (offset 14695981039346656037, prime 1099511628211).
pub fn fnv1a64(text: &str) -> u64 {
    let mut h: u64 = 14695981039346656037;
    for c in text.encode_utf16() {
        h ^= c as u64;
        h = h.wrapping_mul(1099511628211);
    }
    h
}

fn hashed(folder: &Path, test_root: Option<&Path>) -> u64 {
    let text = same(folder) + &test_root.map(|t| format!("|{}", same(t))).unwrap_or_default();
    fnv1a64(&text)
}

/// The lock's name for a folder: a number made from the whole path (and the test folder's), then the end of the path for
/// whoever looks at it. (Local\: one user's session. An install is one user's, HKCU and %LOCALAPPDATA%)
pub fn name(folder: &Path, test_root: Option<&Path>) -> String {
    let h = hashed(folder, test_root);
    // (char.IsLetterOrDigit over UTF-16 code units: a unit of a surrogate pair is neither)
    let tail: Vec<u16> = same(folder)
        .encode_utf16()
        .map(|u| match char::from_u32(u as u32) {
            Some(c) if c.is_alphanumeric() => u,
            _ => '-' as u16,
        })
        .collect();
    let tail = if tail.len() > 60 { &tail[tail.len() - 60..] } else { &tail[..] };
    format!("Local\\TriforceSetup-{:016x}-{}", h, String::from_utf16_lossy(tail))
}

/// The handover's sign: "<name>-up" (handover).
pub fn up_name(folder: &Path, test_root: Option<&Path>) -> String {
    name(folder, test_root) + "-up"
}

/// The holder's "come forward" event: "<name>-show".
pub fn show_name(folder: &Path, test_root: Option<&Path>) -> String {
    name(folder, test_root) + "-show"
}

type Job = Box<dyn FnOnce() + Send>;
type Come = Arc<dyn Fn() + Send + Sync>;

#[derive(Default)]
struct State {
    #[cfg(windows)]
    held: Option<crate::platform::windows_platform::win::Handle>,
    #[cfg(windows)]
    call: Option<Arc<crate::platform::windows_platform::win::Handle>>,
    #[cfg(windows)]
    quit: Option<Arc<crate::platform::windows_platform::win::Handle>>,
    #[cfg(unix)]
    lock_file: Option<std::fs::File>,
    #[cfg(unix)]
    listener: Option<Arc<std::os::unix::net::UnixListener>>,
    waiting: Option<JoinHandle<()>>,
    come: Option<Come>,
}

/// InstanceLock: one launcher at a time for an install folder.
pub struct InstanceLock {
    folder: PathBuf,
    test_root: Option<PathBuf>,
    state: Arc<Mutex<State>>,
    // (Windows: the thread that owns the mutex, and what it is asked to do)
    asks: Mutex<Option<mpsc::Sender<Job>>>,
}

impl InstanceLock {
    fn new(folder: &Path, test_root: Option<&Path>) -> Self {
        Self { folder: folder.to_path_buf(), test_root: test_root.map(Path::to_path_buf), state: Arc::new(Mutex::new(State::default())), asks: Mutex::new(None) }
    }

    /// Is the lock held by this one?
    pub fn held(&self) -> bool {
        let s = self.state.lock().unwrap_or_else(|e| e.into_inner());
        #[cfg(windows)]
        {
            s.held.is_some()
        }
        #[cfg(unix)]
        {
            s.lock_file.is_some()
        }
    }

    /// The lock of this folder, or None when another launcher holds it. Where no lock can be made at all nobody is refused:
    /// the launcher must still start there (a lock that holds nothing is returned).
    pub fn try_take(folder: &Path, test_root: Option<&Path>) -> Option<InstanceLock> {
        let l = InstanceLock::new(folder, test_root);
        l.take().then_some(l)
    }

    fn take(&self) -> bool {
        if self.held() {
            return true;
        }
        #[cfg(unix)]
        {
            self.take_file()
        }
        #[cfg(windows)]
        {
            let (tx, rx) = mpsc::channel();
            let folder = self.folder.clone();
            let test_root = self.test_root.clone();
            let state = self.state.clone();
            let job: Job = Box::new(move || {
                let _ = tx.send(take_mutex(&folder, test_root.as_deref(), &state));
            });
            let mut asks = self.asks.lock().unwrap_or_else(|e| e.into_inner());
            if asks.is_none() {
                *asks = Some(start_owner());
            }
            if asks.as_ref().map(|a| a.send(job).is_err()).unwrap_or(true) {
                return true;
            }
            drop(asks);
            rx.recv().unwrap_or(true)
        }
    }

    /// The lock again after release (a launcher that let go of it for its successor, which then did not start).
    pub fn take_again(&self) -> bool {
        self.take()
    }

    /// What the holder does when a second launcher is started: called on a thread of its own, each time.
    pub fn listen(&self, on_call: impl Fn() + Send + Sync + 'static) {
        let held = self.held();
        let mut s = self.state.lock().unwrap_or_else(|e| e.into_inner());
        s.come = Some(Arc::new(on_call));
        if held {
            wait(&mut s);
        }
    }

    /// Lets go of the folder: before the launcher that takes this one's place is started, and when the window has closed.
    pub fn release(&self) {
        let waiting;
        {
            let mut s = self.state.lock().unwrap_or_else(|e| e.into_inner());
            #[cfg(windows)]
            if let Some(q) = &s.quit {
                unsafe { windows_sys::Win32::System::Threading::SetEvent(q.0) };
            }
            #[cfg(unix)]
            if let Some(l) = s.listener.take() {
                use std::os::unix::io::AsRawFd;
                // (a listener's accept is woken by its shutdown, not by its close)
                unsafe { libc::shutdown(l.as_raw_fd(), libc::SHUT_RDWR) };
            }
            waiting = s.waiting.take();
        }
        if let Some(w) = waiting {
            let until = Instant::now() + Duration::from_millis(2000);
            while !w.is_finished() && Instant::now() < until {
                std::thread::sleep(Duration::from_millis(10));
            }
            if w.is_finished() {
                let _ = w.join();
            }
        }
        let mut s = self.state.lock().unwrap_or_else(|e| e.into_inner());
        #[cfg(windows)]
        {
            s.quit = None;
            s.call = None;
        }
        #[cfg(unix)]
        if s.lock_file.take().is_some() {
            let _ = std::fs::remove_file(socket_path(&self.folder, self.test_root.as_deref()));
        }
        #[cfg(windows)]
        {
            if s.held.is_none() {
                return;
            }
            let asks = self.asks.lock().unwrap_or_else(|e| e.into_inner());
            let Some(a) = asks.as_ref() else { return };
            let (tx, rx) = mpsc::channel::<()>();
            let state = self.state.clone();
            drop(s);
            let job: Job = Box::new(move || {
                let mut s = state.lock().unwrap_or_else(|e| e.into_inner());
                if let Some(h) = s.held.take() {
                    unsafe { windows_sys::Win32::System::Threading::ReleaseMutex(h.0) };
                }
                let _ = tx.send(());
            });
            if a.send(job).is_ok() {
                let _ = rx.recv_timeout(Duration::from_secs(5));
            }
        }
    }

    /// A second launcher asks the one that holds the folder to come to the front. False when there is nobody to ask (yet).
    pub fn call_forward(folder: &Path, test_root: Option<&Path>) -> bool {
        #[cfg(unix)]
        {
            std::os::unix::net::UnixStream::connect(socket_path(folder, test_root)).is_ok()
        }
        #[cfg(windows)]
        {
            use crate::platform::windows_platform::win;
            use windows_sys::Win32::System::Threading::{OpenEventW, SetEvent, EVENT_MODIFY_STATE, SYNCHRONIZATION_SYNCHRONIZE};
            let n = win::wide(&show_name(folder, test_root));
            let Some(c) = win::Handle::of(unsafe { OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZATION_SYNCHRONIZE, 0, n.as_ptr()) }) else { return false };
            // (Windows lets only the program in front hand the front on: this one, just started by the player, may)
            unsafe { windows_sys::Win32::UI::WindowsAndMessaging::AllowSetForegroundWindow(u32::MAX) };
            (unsafe { SetEvent(c.0) }) != 0
        }
    }

    #[cfg(unix)]
    fn take_file(&self) -> bool {
        use std::os::unix::io::AsRawFd;
        let lock = lock_path(&self.folder, self.test_root.as_deref());
        let f = match std::fs::OpenOptions::new().read(true).write(true).create(true).truncate(false).open(&lock) {
            Ok(f) => f,
            Err(_) => return true, // (no lock can be made here: nobody is refused)
        };
        if unsafe { libc::flock(f.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) } != 0 {
            return std::io::Error::last_os_error().raw_os_error() != Some(libc::EWOULDBLOCK); // (another launcher has it)
        }
        let mut s = self.state.lock().unwrap_or_else(|e| e.into_inner());
        s.lock_file = Some(f);
        let sock = socket_path(&self.folder, self.test_root.as_deref());
        let _ = std::fs::remove_file(&sock);
        s.listener = std::os::unix::net::UnixListener::bind(&sock).ok().map(Arc::new);
        if s.come.is_some() {
            wait(&mut s);
        }
        true
    }
}

impl Drop for InstanceLock {
    fn drop(&mut self) {
        self.release();
        if let Ok(mut a) = self.asks.lock() {
            *a = None;
        }
    }
}

#[cfg(windows)]
fn start_owner() -> mpsc::Sender<Job> {
    let (tx, rx) = mpsc::channel::<Job>();
    let _ = std::thread::Builder::new().name("Triforce instance lock".into()).spawn(move || {
        for job in rx {
            job();
        }
    });
    tx
}

#[cfg(windows)]
fn take_mutex(folder: &Path, test_root: Option<&Path>, state: &Arc<Mutex<State>>) -> bool {
    // (on the owner thread)
    use crate::platform::windows_platform::win;
    use windows_sys::Win32::Foundation::{ERROR_ACCESS_DENIED, WAIT_ABANDONED, WAIT_OBJECT_0, WAIT_TIMEOUT};
    use windows_sys::Win32::System::Threading::{CreateEventW, CreateMutexW, ResetEvent, WaitForSingleObject};
    let n = name(folder, test_root);
    let w = win::wide(&n);
    let Some(m) = win::Handle::of(unsafe { CreateMutexW(std::ptr::null(), 0, w.as_ptr()) }) else {
        // (it is there, and belongs to a launcher run as administrator: refused; anything else: nobody is refused)
        return win::last_error() != ERROR_ACCESS_DENIED;
    };
    match unsafe { WaitForSingleObject(m.0, 0) } {
        // (abandoned: its holder ended without letting go: Windows hands it on, and it is ours)
        r if r == WAIT_OBJECT_0 || r == WAIT_ABANDONED => {}
        r if r == WAIT_TIMEOUT => return false,
        _ => return true,
    }
    let mut s = state.lock().unwrap_or_else(|e| e.into_inner());
    s.held = Some(m);
    let show = win::wide(&format!("{n}-show"));
    s.call = win::Handle::of(unsafe { CreateEventW(std::ptr::null(), 0, 0, show.as_ptr()) }).map(Arc::new);
    if let Some(c) = &s.call {
        unsafe { ResetEvent(c.0) }; // (a call meant for the launcher before this one)
    }
    if s.come.is_some() {
        wait(&mut s);
    }
    true
}

fn wait(s: &mut State) {
    let Some(act) = s.come.clone() else { return };
    if s.waiting.is_some() {
        return;
    }
    #[cfg(windows)]
    {
        use crate::platform::windows_platform::win;
        use windows_sys::Win32::Foundation::WAIT_OBJECT_0;
        use windows_sys::Win32::System::Threading::{CreateEventW, WaitForMultipleObjects, INFINITE};
        let Some(c) = s.call.clone() else { return };
        let Some(q) = win::Handle::of(unsafe { CreateEventW(std::ptr::null(), 1, 0, std::ptr::null()) }).map(Arc::new) else { return };
        s.quit = Some(q.clone());
        s.waiting = std::thread::Builder::new()
            .name("Triforce come forward".into())
            .spawn(move || loop {
                let hs = [q.0, c.0];
                let r = unsafe { WaitForMultipleObjects(2, hs.as_ptr(), 0, INFINITE) };
                if r != WAIT_OBJECT_0 + 1 {
                    break;
                }
                act();
            })
            .ok();
    }
    #[cfg(unix)]
    {
        let Some(l) = s.listener.clone() else { return };
        s.waiting = std::thread::Builder::new()
            .name("Triforce come forward".into())
            .spawn(move || {
                while let Ok((_stream, _)) = l.accept() {
                    act();
                }
            })
            .ok();
    }
}

// ---- Linux ----

#[cfg(unix)]
fn runtime_dir() -> PathBuf {
    match std::env::var("XDG_RUNTIME_DIR") {
        Ok(r) if !r.is_empty() && Path::new(&r).is_dir() => PathBuf::from(r),
        _ => std::env::temp_dir(),
    }
}

#[cfg(unix)]
fn file_stem(folder: &Path, test_root: Option<&Path>) -> String {
    format!("triforce-{:016x}", hashed(folder, test_root))
}

#[cfg(unix)]
fn lock_path(folder: &Path, test_root: Option<&Path>) -> PathBuf {
    runtime_dir().join(file_stem(folder, test_root) + ".lock")
}

// (a unix socket's path is at most 108 bytes: the hash alone names it)
#[cfg(unix)]
fn socket_path(folder: &Path, test_root: Option<&Path>) -> PathBuf {
    runtime_dir().join(file_stem(folder, test_root) + ".sock")
}

/// Handover: the launcher replacing itself with a newer one, so that a new one that does not start is not what the player is
/// left with (old Guard.cs Handover). The new exe takes the running one's name, the running one keeps running under another
/// (Windows lets a running program be renamed, not written over), and the new one is started. The old one stays, out of sight,
/// until the new one gives a sign that its window is up (the named event "<lock name>-up"). A new launcher that cannot be
/// started, or that ends with an error's exit code before that sign, is taken back. One that gives no sign and goes on
/// running is left alone.
pub mod handover {
    use std::path::Path;
    use std::process::Child;
    use std::time::{Duration, Instant};

    use anyhow::Result;

    use crate::platform::i_platform::Platform;

    /// Up: its window came up. Failed: it could not come up. Unclear: neither is known.
    #[derive(Debug, Clone, Copy, PartialEq, Eq)]
    pub enum Outcome {
        /// Its window came up.
        Up,
        /// It could not come up.
        Failed,
        /// Neither is known.
        Unclear,
    }

    /// The sign the old launcher waits for (a manual-reset named event).
    pub struct UpSign {
        #[cfg(windows)]
        h: crate::platform::windows_platform::win::Handle,
    }

    impl UpSign {
        /// Has the sign been given (waiting up to ms)?
        pub fn wait(&self, ms: u32) -> bool {
            #[cfg(windows)]
            {
                (unsafe { windows_sys::Win32::System::Threading::WaitForSingleObject(self.h.0, ms) }) == windows_sys::Win32::Foundation::WAIT_OBJECT_0
            }
            #[cfg(not(windows))]
            {
                let _ = ms;
                false
            }
        }
    }

    /// The old launcher, before it starts the new one: the sign it will wait for. None where there are no named events.
    pub fn expect(folder: &Path, test_root: Option<&Path>) -> Option<UpSign> {
        #[cfg(windows)]
        {
            use crate::platform::windows_platform::win;
            let n = win::wide(&super::up_name(folder, test_root));
            let h = win::Handle::of(unsafe { windows_sys::Win32::System::Threading::CreateEventW(std::ptr::null(), 1, 0, n.as_ptr()) })?;
            Some(UpSign { h })
        }
        #[cfg(not(windows))]
        {
            let _ = (folder, test_root);
            None
        }
    }

    /// The new launcher, once its window is up: tells the launcher that started it, when one waits to hear it. Without it an
    /// old Setup waits 30 s hidden and then quits (research/02 2.8 point 3).
    pub fn up(folder: &Path, test_root: Option<&Path>) {
        #[cfg(windows)]
        {
            use crate::platform::windows_platform::win;
            use windows_sys::Win32::System::Threading::{OpenEventW, SetEvent, EVENT_MODIFY_STATE, SYNCHRONIZATION_SYNCHRONIZE};
            let n = win::wide(&super::up_name(folder, test_root));
            if let Some(h) = win::Handle::of(unsafe { OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZATION_SYNCHRONIZE, 0, n.as_ptr()) }) {
                unsafe { SetEvent(h.0) };
            }
        }
        #[cfg(not(windows))]
        {
            let _ = (folder, test_root);
        }
    }

    /// What became of the launcher that was started, within the time given (polled every 100 ms).
    pub fn watch(started: &mut Child, up: Option<&UpSign>, limit: Duration) -> Outcome {
        let until = Instant::now() + limit;
        loop {
            match up {
                Some(u) => {
                    if u.wait(100) {
                        return Outcome::Up;
                    }
                }
                None => std::thread::sleep(Duration::from_millis(100)), // (no sign to wait for: only how it ends says anything)
            }
            match started.try_wait() {
                Ok(Some(status)) => {
                    return if up.is_some_and(|u| u.wait(0)) {
                        Outcome::Up
                    } else if status.code() != Some(0) {
                        Outcome::Failed
                    } else {
                        Outcome::Unclear
                    };
                }
                Ok(None) => {}
                Err(_) => return Outcome::Unclear,
            }
            if Instant::now() > until {
                return Outcome::Unclear;
            }
        }
    }

    /// The running launcher (self) steps aside as previous, and fresh takes its name. A second step that fails is undone:
    /// there is always a launcher under the name the shortcuts start.
    pub fn swap(fresh: &Path, self_path: &Path, previous: &Path) -> Result<()> {
        if previous.is_file() {
            std::fs::remove_file(previous)?;
        }
        std::fs::rename(self_path, previous)?;
        if let Err(e) = std::fs::rename(fresh, self_path) {
            let _ = std::fs::rename(previous, self_path);
            return Err(e.into());
        }
        Ok(())
    }

    /// The launcher before (previous, which may be the program that calls this) back over the one that did not start, in one
    /// step. Tried for a few seconds: a virus scanner may still hold the new file. False when it could not be done.
    pub fn restore(platform: &dyn Platform, previous: &Path, self_path: &Path, tries: u32) -> bool {
        for i in 0..tries {
            if i > 0 {
                std::thread::sleep(Duration::from_millis(250));
            }
            if previous.is_file() && platform.replace_file(previous, self_path).is_ok() {
                return true;
            }
        }
        false
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[cfg(windows)]
    #[test]
    fn lock_name_is_the_old_setups() {
        assert_eq!(
            name(Path::new(r"C:\Users\you\AppData\Local\Programs\Triforce"), None),
            r"Local\TriforceSetup-8f6ec578ae853054-C--USERS-YOU-APPDATA-LOCAL-PROGRAMS-TRIFORCE"
        );
        assert_eq!(name(Path::new(r"c:\users\you\appdata\local\programs\triforce\"), None), name(Path::new(r"C:\Users\you\AppData\Local\Programs\Triforce"), None));
        assert_ne!(name(Path::new(r"C:\x"), Some(Path::new(r"C:\t"))), name(Path::new(r"C:\x"), None));
        assert!(up_name(Path::new(r"C:\x"), None).ends_with("-up"));
        assert!(show_name(Path::new(r"C:\x"), None).ends_with("-show"));
        let long = name(Path::new(&format!(r"C:\{}", "a".repeat(100))), None);
        assert_eq!(long.rsplit_once('-').map(|(_, t)| t.len()), Some(60));
    }

    #[test]
    fn fnv() {
        assert_eq!(fnv1a64(""), 14695981039346656037);
        assert_eq!(fnv1a64("a"), 0xaf63dc4c8601ec8c);
    }

    #[test]
    fn one_holder() {
        let root = std::env::temp_dir().join(format!("tf-instance-{}", std::process::id()));
        let folder = root.join("Programs").join("Triforce");
        let first = InstanceLock::try_take(&folder, Some(&root)).expect("the first takes it");
        assert!(first.held());
        let called = Arc::new(std::sync::atomic::AtomicUsize::new(0));
        let c2 = called.clone();
        first.listen(move || {
            c2.fetch_add(1, std::sync::atomic::Ordering::SeqCst);
        });
        assert!(InstanceLock::try_take(&folder, Some(&root)).is_none());
        assert!(InstanceLock::call_forward(&folder, Some(&root)));
        let until = Instant::now() + Duration::from_secs(5);
        while called.load(std::sync::atomic::Ordering::SeqCst) == 0 && Instant::now() < until {
            std::thread::sleep(Duration::from_millis(20));
        }
        assert_eq!(called.load(std::sync::atomic::Ordering::SeqCst), 1);
        first.release();
        assert!(!first.held());
        let second = InstanceLock::try_take(&folder, Some(&root)).expect("free after release");
        assert!(!first.take_again());
        drop(second);
        assert!(first.take_again());
    }
}
