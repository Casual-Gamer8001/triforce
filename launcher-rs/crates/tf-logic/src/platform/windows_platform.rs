//! Ports `launcher/Logic/Platform/WindowsPlatform.cs`: what the old WPF Setup did, without its window (research/02 sections
//! 1, 5, 11).

use std::any::Any;
use std::path::{Path, PathBuf};
use std::process::{Child, Command};
use std::sync::Arc;
use std::time::{Duration, Instant};

use anyhow::{bail, Result};

use crate::paths;
use crate::platform::i_platform::{Platform, RunningProcess, Shortcut, ShortcutPlace};
use crate::platform::platform_base::{EnvOverrides, PlatformBase};
use crate::platform::settings::{reg, RegistrySettingsStore, SettingsStore, TestRootSettingsStore};

/// Win32 helpers the other modules share (handles, wide strings, known folders, COM shortcuts).
pub(crate) mod win {
    use std::os::windows::ffi::OsStrExt;
    use std::path::{Path, PathBuf};

    use windows_sys::core::GUID;
    use windows_sys::Win32::Foundation::{CloseHandle, GetLastError, HANDLE, INVALID_HANDLE_VALUE};
    use windows_sys::Win32::System::Com::CoTaskMemFree;
    use windows_sys::Win32::UI::Shell::SHGetKnownFolderPath;

    /// A text as a NUL-ended UTF-16 string.
    pub fn wide(s: &str) -> Vec<u16> {
        s.encode_utf16().chain(std::iter::once(0)).collect()
    }

    /// A path as a NUL-ended UTF-16 string.
    pub fn wide_path(p: &Path) -> Vec<u16> {
        p.as_os_str().encode_wide().chain(std::iter::once(0)).collect()
    }

    /// GetLastError.
    pub fn last_error() -> u32 {
        unsafe { GetLastError() }
    }

    /// A kernel handle closed when dropped. The handles kept here (mutexes, events, a job) may move between threads.
    pub struct Handle(pub HANDLE);
    unsafe impl Send for Handle {}
    unsafe impl Sync for Handle {}
    impl Handle {
        /// None for a null or invalid handle.
        pub fn of(h: HANDLE) -> Option<Handle> {
            (!h.is_null() && h != INVALID_HANDLE_VALUE).then_some(Handle(h))
        }
    }
    impl Drop for Handle {
        fn drop(&mut self) {
            unsafe { CloseHandle(self.0) };
        }
    }

    /// Environment.GetFolderPath of a known folder; "" when the system has none.
    pub fn known_folder(id: &GUID) -> PathBuf {
        let mut p: *mut u16 = std::ptr::null_mut();
        let hr = unsafe { SHGetKnownFolderPath(id, 0, std::ptr::null_mut(), &mut p) };
        let out = if hr >= 0 && !p.is_null() {
            let mut n = 0usize;
            while unsafe { *p.add(n) } != 0 {
                n += 1;
            }
            let s = String::from_utf16_lossy(unsafe { std::slice::from_raw_parts(p, n) });
            PathBuf::from(s)
        } else {
            PathBuf::new()
        };
        if !p.is_null() {
            unsafe { CoTaskMemFree(p as *const _) };
        }
        out
    }

    /// %LOCALAPPDATA%.
    pub fn local_app_data() -> PathBuf {
        known_folder(&windows_sys::Win32::UI::Shell::FOLDERID_LocalAppData)
    }
    /// %APPDATA%.
    pub fn roaming_app_data() -> PathBuf {
        known_folder(&windows_sys::Win32::UI::Shell::FOLDERID_RoamingAppData)
    }
    /// The user's folder (C:\Users\name).
    pub fn user_profile() -> PathBuf {
        known_folder(&windows_sys::Win32::UI::Shell::FOLDERID_Profile)
    }
    /// The desktop folder.
    pub fn desktop() -> PathBuf {
        known_folder(&windows_sys::Win32::UI::Shell::FOLDERID_Desktop)
    }
    /// Start menu\Programs.
    pub fn programs() -> PathBuf {
        known_folder(&windows_sys::Win32::UI::Shell::FOLDERID_Programs)
    }
    /// Program Files (x86).
    pub fn program_files_x86() -> PathBuf {
        known_folder(&windows_sys::Win32::UI::Shell::FOLDERID_ProgramFilesX86)
    }
    /// C:\Windows.
    pub fn windows_dir() -> PathBuf {
        known_folder(&windows_sys::Win32::UI::Shell::FOLDERID_Windows)
    }
    /// Environment.SystemDirectory (C:\Windows\System32).
    pub fn system_dir() -> PathBuf {
        let w = windows_dir();
        if w.as_os_str().is_empty() {
            PathBuf::from(r"C:\Windows\System32")
        } else {
            w.join("System32")
        }
    }

    /// COM, initialised for this thread only while the value lives (uninitialised only when this call initialised it).
    struct ComInit(bool);
    impl ComInit {
        fn new() -> Self {
            let hr = unsafe { windows::Win32::System::Com::CoInitializeEx(None, windows::Win32::System::Com::COINIT_APARTMENTTHREADED) };
            ComInit(hr.is_ok())
        }
    }
    impl Drop for ComInit {
        fn drop(&mut self) {
            if self.0 {
                unsafe { windows::Win32::System::Com::CoUninitialize() };
            }
        }
    }

    /// The fields of a .lnk to write.
    pub struct LinkFields<'a> {
        pub target: &'a str,
        pub arguments: &'a str,
        pub working_directory: &'a str,
        pub icon: &'a str,
        pub description: &'a str,
    }

    /// Writes a .lnk through IShellLinkW (on a thread of its own, so the caller's COM state is not touched).
    pub fn write_link(link: &Path, f: LinkFields) -> anyhow::Result<()> {
        let link = link.to_path_buf();
        let (t, a, w, i, d) = (f.target.to_string(), f.arguments.to_string(), f.working_directory.to_string(), f.icon.to_string(), f.description.to_string());
        let job = std::thread::spawn(move || -> windows::core::Result<()> {
            use windows::core::{Interface, HSTRING};
            use windows::Win32::System::Com::{CoCreateInstance, IPersistFile, CLSCTX_INPROC_SERVER};
            use windows::Win32::UI::Shell::{IShellLinkW, ShellLink};
            let _com = ComInit::new();
            unsafe {
                let sl: IShellLinkW = CoCreateInstance(&ShellLink, None, CLSCTX_INPROC_SERVER)?;
                sl.SetPath(&HSTRING::from(t))?;
                sl.SetArguments(&HSTRING::from(a))?;
                sl.SetWorkingDirectory(&HSTRING::from(w))?;
                sl.SetIconLocation(&HSTRING::from(i), 0)?;
                sl.SetDescription(&HSTRING::from(d))?;
                let pf: IPersistFile = sl.cast()?;
                pf.Save(&HSTRING::from(link.as_os_str()), true)?;
            }
            Ok(())
        });
        match job.join() {
            Ok(Ok(())) => Ok(()),
            Ok(Err(e)) => anyhow::bail!("{}", e.message()),
            Err(_) => anyhow::bail!("The shortcut could not be written."),
        }
    }

    /// The program a .lnk starts ("" when it has none or cannot be read): IShellLinkW::GetPath with SLGP_RAWPATH.
    pub fn read_link_target(link: &Path) -> Option<String> {
        let link = link.to_path_buf();
        std::thread::spawn(move || -> Option<String> {
            use windows::core::{Interface, HSTRING};
            use windows::Win32::System::Com::{CoCreateInstance, IPersistFile, CLSCTX_INPROC_SERVER, STGM_READ};
            use windows::Win32::UI::Shell::{IShellLinkW, ShellLink};
            let _com = ComInit::new();
            unsafe {
                let sl: IShellLinkW = CoCreateInstance(&ShellLink, None, CLSCTX_INPROC_SERVER).ok()?;
                let pf: IPersistFile = sl.cast().ok()?;
                pf.Load(&HSTRING::from(link.as_os_str()), STGM_READ).ok()?;
                let mut buf = [0u16; 1024];
                sl.GetPath(&mut buf, std::ptr::null_mut(), 4).ok()?;
                let n = buf.iter().position(|&c| c == 0).unwrap_or(buf.len());
                Some(String::from_utf16_lossy(&buf[..n]))
            }
        })
        .join()
        .ok()
        .flatten()
    }
}

/// CREATE_NO_WINDOW: a console program started without a console window of its own.
pub const CREATE_NO_WINDOW: u32 = 0x0800_0000;

/// Windows.
pub struct WindowsPlatform {
    base: PlatformBase,
    settings: Arc<dyn SettingsStore>,
}

impl WindowsPlatform {
    /// The platform with a test's own environment (None: the process's).
    pub fn new(env: Option<EnvOverrides>) -> Self {
        let base = PlatformBase::new(env);
        let settings: Arc<dyn SettingsStore> = match base.test_root() {
            Some(t) => Arc::new(TestRootSettingsStore::new(t)),
            None => Arc::new(RegistrySettingsStore),
        };
        Self { base, settings }
    }

    /// %LOCALAPPDATA%, or the test folder (old Setup.cs Install.LocalData).
    fn local_data(&self) -> PathBuf {
        match self.test_root() {
            Some(t) => t.to_path_buf(),
            None => win::local_app_data(),
        }
    }

    fn start_folder(&self) -> PathBuf {
        match self.test_root() {
            Some(t) => t.join("Start Menu"),
            None => win::programs(),
        }
        .join("Triforce")
    }

    /// A folder's short name (C:\Users\LONGNA~1), which programs print for temporary files, when it has another one.
    pub fn short_name(folder: &Path) -> Option<String> {
        use windows_sys::Win32::Storage::FileSystem::GetShortPathNameW;
        let w = win::wide_path(folder);
        let mut buf = vec![0u16; 1024];
        let n = unsafe { GetShortPathNameW(w.as_ptr(), buf.as_mut_ptr(), buf.len() as u32) } as usize;
        if n == 0 || n >= buf.len() {
            return None;
        }
        let s = String::from_utf16_lossy(&buf[..n]);
        (!paths::eq_ignore_case(&s, &folder.to_string_lossy())).then_some(s)
    }
}

impl Platform for WindowsPlatform {
    fn base(&self) -> &PlatformBase {
        &self.base
    }
    fn as_any(&self) -> &dyn Any {
        self
    }
    fn is_windows(&self) -> bool {
        true
    }
    fn settings(&self) -> Arc<dyn SettingsStore> {
        self.settings.clone()
    }

    fn default_install_dir(&self) -> PathBuf {
        self.local_data().join("Programs").join("Triforce")
    }
    // (make_game.py's own default --work is %LOCALAPPDATA%\Triforce\build; a test run passes --work <root>\build)
    fn work_folder(&self) -> PathBuf {
        match self.test_root() {
            Some(t) => t.join("build"),
            None => self.local_data().join("Triforce").join("build"),
        }
    }
    fn default_game_folder(&self) -> PathBuf {
        match self.test_root() {
            Some(t) => t.to_path_buf(),
            None => win::user_profile(),
        }
        .join("Games")
        .join("Triforce")
    }
    fn log_folder(&self, home: &Path) -> PathBuf {
        home.to_path_buf()
    }
    fn ngx_sdk_folder(&self, home: &Path) -> PathBuf {
        home.join("ngx-sdk")
    }
    fn save_folder(&self, game: &Path, uid: &str) -> PathBuf {
        self.user_folder(game).join("save").join(uid)
    }
    fn user_folder(&self, game: &Path) -> PathBuf {
        game.join("user")
    }
    fn emulator_data_roots(&self) -> (PathBuf, PathBuf) {
        match self.test_root() {
            Some(t) => (t.join("Roaming"), t.join("Local")),
            None => (win::roaming_app_data(), win::local_app_data()),
        }
    }
    fn steam_roots(&self) -> Vec<PathBuf> {
        if let Some(t) = self.test_root() {
            return vec![t.join("Steam")];
        }
        // (Steam's folder as Steam wrote it into the registry (read, never written), else the usual one: old Steam.cs FromRegistry)
        let mut list = Vec::new();
        if let Some(folder) = reg::read_string(reg::Root::CurrentUser, r"Software\Valve\Steam", "SteamPath") {
            if !folder.trim().is_empty() {
                if let Ok(f) = paths::full_path(Path::new(&folder.replace('/', "\\"))) {
                    list.push(f);
                }
            }
        }
        list.push(win::program_files_x86().join("Steam"));
        list
    }

    fn shortcut_path(&self, place: ShortcutPlace) -> PathBuf {
        match place {
            ShortcutPlace::Desktop => match self.test_root() {
                Some(t) => t.join("Desktop"),
                None => win::desktop(),
            }
            .join("Triforce.lnk"),
            ShortcutPlace::StartMenu => self.start_folder().join("Triforce.lnk"),
        }
    }

    /// A .lnk through IShellLinkW (old Setup.cs Shortcut used WScript.Shell, which writes the same link).
    fn create_shortcut(&self, place: ShortcutPlace, s: &Shortcut) -> Result<()> {
        let link = self.shortcut_path(place);
        if let Some(dir) = link.parent() {
            std::fs::create_dir_all(dir)?;
        }
        win::write_link(
            &link,
            win::LinkFields { target: &s.target, arguments: &s.arguments, working_directory: &s.working_directory, icon: &s.icon, description: &s.description },
        )
    }

    fn remove_shortcuts(&self) {
        let f = self.shortcut_path(ShortcutPlace::Desktop);
        if f.is_file() {
            let _ = std::fs::remove_file(&f);
        }
        let s = self.start_folder();
        if s.is_dir() {
            let _ = std::fs::remove_dir_all(&s);
        }
    }

    // ((Triforce, 12-05) shell_icons: SHCNE_UPDATEITEM with SHCNF_PATHW for each file, then SHCNE_ASSOCCHANGED with SHCNF_IDLIST)
    fn icons_changed(&self, paths: &[PathBuf], all: bool) -> Result<()> {
        use windows_sys::Win32::UI::Shell::{SHChangeNotify, SHCNE_ASSOCCHANGED, SHCNE_UPDATEITEM, SHCNF_IDLIST, SHCNF_PATHW};
        if self.test_root().is_some() {
            return Ok(());
        }
        for p in paths.iter().filter(|p| p.is_file()) {
            let wide = win::wide_path(p);
            // SAFETY: a NUL-terminated wide path that outlives the call; the second item is unused (null)
            unsafe { SHChangeNotify(SHCNE_UPDATEITEM as i32, SHCNF_PATHW, wide.as_ptr().cast(), std::ptr::null()) };
        }
        if all {
            // SAFETY: SHCNE_ASSOCCHANGED takes no items
            unsafe { SHChangeNotify(SHCNE_ASSOCCHANGED as i32, SHCNF_IDLIST, std::ptr::null(), std::ptr::null()) };
        }
        Ok(())
    }

    fn open_folder_now(&self, folder: &Path) -> Result<()> {
        use std::os::windows::process::CommandExt;
        // (explorer.exe "<folder>", as the C# passed it: one argument in quotes)
        Command::new("explorer.exe").raw_arg(format!("\"{}\"", folder.display())).spawn()?;
        Ok(())
    }

    fn start_tree(&self, command: &mut Command) -> Result<Child> {
        let program = command.get_program().to_string_lossy().into_owned();
        command.spawn().map_err(|e| anyhow::anyhow!("{} did not start: {}", program, e))
    }

    /// taskkill /PID n /T /F, waiting up to 5 s (old Setup.cs Runner.Cancel).
    fn kill_tree(&self, child: &mut Child) {
        use std::os::windows::process::CommandExt;
        if let Ok(Some(_)) = child.try_wait() {
            return;
        }
        let taskkill = win::system_dir().join("taskkill.exe");
        let started = Command::new(taskkill)
            .args(["/PID", &child.id().to_string(), "/T", "/F"])
            .creation_flags(CREATE_NO_WINDOW)
            .stdin(std::process::Stdio::null())
            .stdout(std::process::Stdio::null())
            .stderr(std::process::Stdio::null())
            .spawn();
        match started {
            Ok(mut k) => {
                let until = Instant::now() + Duration::from_secs(5);
                while Instant::now() < until {
                    if let Ok(Some(_)) = k.try_wait() {
                        return;
                    }
                    std::thread::sleep(Duration::from_millis(50));
                }
            }
            Err(_) => {
                let _ = child.kill();
            }
        }
    }

    fn find_processes(&self, names: &[&str]) -> Vec<RunningProcess> {
        use windows_sys::Win32::System::Diagnostics::ToolHelp::{CreateToolhelp32Snapshot, Process32FirstW, Process32NextW, PROCESSENTRY32W, TH32CS_SNAPPROCESS};
        let mut found = Vec::new();
        let Some(snap) = win::Handle::of(unsafe { CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0) }) else { return found };
        let mut all: Vec<(u32, String)> = Vec::new();
        let mut e: PROCESSENTRY32W = unsafe { std::mem::zeroed() };
        e.dwSize = std::mem::size_of::<PROCESSENTRY32W>() as u32;
        let mut ok = unsafe { Process32FirstW(snap.0, &mut e) } != 0;
        while ok {
            let n = e.szExeFile.iter().position(|&c| c == 0).unwrap_or(e.szExeFile.len());
            all.push((e.th32ProcessID, String::from_utf16_lossy(&e.szExeFile[..n])));
            ok = unsafe { Process32NextW(snap.0, &mut e) } != 0;
        }
        // (Process.GetProcessesByName: the name without its .exe, without case, name by name)
        for n in names {
            for (pid, exe_name) in &all {
                let stem = if paths::ends_with_ignore_case(exe_name, ".exe") { &exe_name[..exe_name.len() - 4] } else { exe_name.as_str() };
                if paths::eq_ignore_case(stem, n) {
                    found.push(RunningProcess { id: *pid, name: n.to_string(), exe: image_of(*pid) });
                }
            }
        }
        found
    }

    fn free_bytes(&self, folder: &Path) -> Option<i64> {
        use windows_sys::Win32::Storage::FileSystem::GetDiskFreeSpaceExW;
        let mut d = paths::full_path(folder).ok()?;
        loop {
            if d.is_dir() {
                let w = win::wide_path(&d);
                let (mut mine, mut total, mut free) = (0u64, 0u64, 0u64);
                let ok = unsafe { GetDiskFreeSpaceExW(w.as_ptr(), &mut mine, &mut total, &mut free) } != 0;
                return ok.then(|| mine.min(i64::MAX as u64) as i64);
            }
            d = paths::parent(&d)?;
        }
    }

    fn disk(&self, folder: &Path) -> String {
        match paths::full_path(folder).ok().and_then(|f| paths::root_of(&f)) {
            Some(r) if !r.as_os_str().is_empty() => r.to_string_lossy().into_owned(),
            _ => folder.to_string_lossy().into_owned(),
        }
    }

    fn is_disk_full(&self, e: &anyhow::Error) -> bool {
        // (ERROR_DISK_FULL, ERROR_HANDLE_DISK_FULL)
        e.chain().any(|c| c.downcast_ref::<std::io::Error>().and_then(|io| io.raw_os_error()).is_some_and(|code| code == 112 || code == 39))
    }

    fn replace_file(&self, from: &Path, to: &Path) -> Result<()> {
        use windows_sys::Win32::Storage::FileSystem::{MoveFileExW, MOVEFILE_REPLACE_EXISTING, MOVEFILE_WRITE_THROUGH};
        let (f, t) = (win::wide_path(from), win::wide_path(to));
        if unsafe { MoveFileExW(f.as_ptr(), t.as_ptr(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) } == 0 {
            bail!("Could not put {} in place (Windows error {}).", to.display(), win::last_error());
        }
        Ok(())
    }

    fn has_other_name(&self, file: &Path) -> bool {
        use std::os::windows::io::AsRawHandle;
        use windows_sys::Win32::Storage::FileSystem::{GetFileInformationByHandle, BY_HANDLE_FILE_INFORMATION};
        let Ok(f) = std::fs::File::open(file) else { return false };
        let mut info: BY_HANDLE_FILE_INFORMATION = unsafe { std::mem::zeroed() };
        let ok = unsafe { GetFileInformationByHandle(f.as_raw_handle() as _, &mut info) } != 0;
        ok && info.nNumberOfLinks > 1
    }
}

/// The executable of a running program (MainModule.FileName), when this user may read it.
fn image_of(pid: u32) -> Option<PathBuf> {
    use windows_sys::Win32::System::Threading::{OpenProcess, QueryFullProcessImageNameW, PROCESS_NAME_WIN32, PROCESS_QUERY_LIMITED_INFORMATION};
    let h = win::Handle::of(unsafe { OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, pid) })?;
    let mut buf = vec![0u16; 32768];
    let mut size = buf.len() as u32;
    let ok = unsafe { QueryFullProcessImageNameW(h.0, PROCESS_NAME_WIN32, buf.as_mut_ptr(), &mut size) } != 0;
    ok.then(|| PathBuf::from(String::from_utf16_lossy(&buf[..size as usize])))
}
