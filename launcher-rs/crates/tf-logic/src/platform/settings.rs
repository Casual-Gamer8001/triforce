//! Ports `launcher/Logic/Platform/Settings.cs`: the launcher's small settings, and the Apps-list entry that says where it is
//! installed.
//!   Windows    HKCU\Software\Triforce (REG_SZ strings) and HKCU\...\Uninstall\Triforce (old Setup.cs:219-259)
//!   test run   <TRIFORCE_TEST_ROOT>\registry.txt: one line per value, "<key>\<name>=<value>", the last line for a name wins.
//!              The same file the old Setup's test runs write, on every system
//!   Linux      ${XDG_CONFIG_HOME:-~/.config}/triforce/builder.ini: flat key=value lines, rewritten whole (the Tk builder's
//!              file, builder/linux/hookshot_builder.py load_config/save_config, which keeps keys it does not know). The names
//!              the Tk builder and hookshot-launch read are written under their names there (out, language, dlss)

use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};

use anyhow::{bail, Result};

use crate::launcher_color;
use crate::paths;

/// The values the launcher keeps between runs (old research/02 1.2 names).
pub mod setting_names {
    /// Make the desktop shortcut ("1"/"0").
    pub const DESKTOP: &str = "Desktop";
    /// Make the Start menu shortcut ("1"/"0").
    pub const START_MENU: &str = "StartMenu";
    /// The game's language code.
    pub const LANGUAGE: &str = "Language";
    /// The game folder the last good build wrote.
    pub const GAME_FOLDER: &str = "GameFolder";
    /// NVIDIA DLSS chosen ("1").
    pub const DLSS: &str = "Dlss";
    /// A release tag whose launcher could not start here.
    pub const SETUP_SKIP: &str = "SetupSkip";
    /// The old sound level.
    pub const SOUNDS: &str = "Sounds";
    /// The mods' code the game was last built with.
    pub const MODS_BUILT: &str = "ModsBuilt";
    /// (DESIGN 10: kept per user) the music's volume, 0..100.
    pub const MUSIC_VOLUME: &str = "MusicVolume";
    /// The sounds' volume, 0..100.
    pub const SOUND_VOLUME: &str = "SoundVolume";
    /// Muted ("1").
    pub const MUTED: &str = "Muted";
    /// (the page's Color scheme, "#rrggbb": LauncherColor)
    pub const COLOR: &str = "Color";
    /// ((Triforce, 12-05) the OOTRR release the Randomizer page's Update button took, "version|tag|file|size|sha256":
    /// Ootrr::in_use)
    pub const OOTRR: &str = "Ootrr";
}

/// ISettingsStore: where the settings are kept. get/set work on the settings; the *_uninstall calls on the Apps-list entry
/// (Windows, and a test run's registry.txt; nothing elsewhere).
pub trait SettingsStore: Send + Sync {
    /// A setting, None when it is not there.
    fn get(&self, name: &str) -> Option<String>;
    /// Writes a setting.
    fn set(&self, name: &str, value: &str) -> Result<()>;
    /// Every setting gone (uninstall).
    fn remove_all(&self);
    /// A value of the Apps-list entry.
    fn get_uninstall(&self, name: &str) -> Option<String>;
    /// Writes a text value of the Apps-list entry.
    fn set_uninstall(&self, name: &str, value: &str) -> Result<()>;
    /// Writes a number (REG_DWORD) of the Apps-list entry.
    fn set_uninstall_number(&self, name: &str, value: i32) -> Result<()>;
    /// The Apps-list entry gone.
    fn remove_uninstall(&self);
}

/// The keys as the old Setup named them.
pub mod keys {
    /// The Apps-list entry.
    pub const UNINSTALL: &str = r"Software\Microsoft\Windows\CurrentVersion\Uninstall\Triforce";
    /// The settings.
    pub const SETTINGS: &str = r"Software\Triforce";
}

/// HKCU, as the old Setup kept it. Only HKCU: no admin rights, nothing in HKLM.
#[cfg(windows)]
pub struct RegistrySettingsStore;

#[cfg(windows)]
impl SettingsStore for RegistrySettingsStore {
    fn get(&self, name: &str) -> Option<String> {
        reg::read_string(reg::Root::CurrentUser, keys::SETTINGS, name)
    }
    fn set(&self, name: &str, value: &str) -> Result<()> {
        reg::write(keys::SETTINGS, name, reg::Value::Text(value))
    }
    fn remove_all(&self) {
        reg::remove(keys::SETTINGS)
    }
    fn get_uninstall(&self, name: &str) -> Option<String> {
        reg::read_string(reg::Root::CurrentUser, keys::UNINSTALL, name)
    }
    fn set_uninstall(&self, name: &str, value: &str) -> Result<()> {
        reg::write(keys::UNINSTALL, name, reg::Value::Text(value))
    }
    fn set_uninstall_number(&self, name: &str, value: i32) -> Result<()> {
        reg::write(keys::UNINSTALL, name, reg::Value::Number(value))
    }
    fn remove_uninstall(&self) {
        reg::remove(keys::UNINSTALL)
    }
}

/// The registry through the wide calls (HKCU written, HKLM only read).
#[cfg(windows)]
pub(crate) mod reg {
    use anyhow::{bail, Result};
    use windows_sys::Win32::Foundation::{ERROR_SUCCESS, ERROR_MORE_DATA};
    use windows_sys::Win32::System::Registry::{
        RegCloseKey, RegCreateKeyExW, RegDeleteKeyW, RegDeleteTreeW, RegEnumKeyExW, RegOpenKeyExW, RegQueryValueExW, RegSetValueExW, HKEY,
        HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE, KEY_READ, KEY_WRITE, REG_DWORD, REG_EXPAND_SZ, REG_OPTION_NON_VOLATILE, REG_SZ,
    };

    /// The hive a key is read from.
    #[derive(Clone, Copy)]
    pub enum Root {
        CurrentUser,
        LocalMachine,
    }

    /// A value to write.
    pub enum Value<'a> {
        Text(&'a str),
        Number(i32),
    }

    pub fn wide(s: &str) -> Vec<u16> {
        s.encode_utf16().chain(std::iter::once(0)).collect()
    }

    fn hive(r: Root) -> HKEY {
        match r {
            Root::CurrentUser => HKEY_CURRENT_USER,
            Root::LocalMachine => HKEY_LOCAL_MACHINE,
        }
    }

    struct Key(HKEY);
    impl Drop for Key {
        fn drop(&mut self) {
            unsafe { RegCloseKey(self.0) };
        }
    }

    fn open(root: Root, key: &str) -> Option<Key> {
        let mut h: HKEY = std::ptr::null_mut();
        let k = wide(key);
        let r = unsafe { RegOpenKeyExW(hive(root), k.as_ptr(), 0, KEY_READ, &mut h) };
        (r == ERROR_SUCCESS).then_some(Key(h))
    }

    /// A value's raw bytes and type.
    fn query(k: &Key, name: &str) -> Option<(u32, Vec<u8>)> {
        let n = wide(name);
        let mut kind = 0u32;
        let mut size = 0u32;
        let r = unsafe { RegQueryValueExW(k.0, n.as_ptr(), std::ptr::null(), &mut kind, std::ptr::null_mut(), &mut size) };
        if r != ERROR_SUCCESS && r != ERROR_MORE_DATA {
            return None;
        }
        let mut buf = vec![0u8; size as usize + 2];
        let mut size2 = buf.len() as u32;
        let r = unsafe { RegQueryValueExW(k.0, n.as_ptr(), std::ptr::null(), &mut kind, buf.as_mut_ptr(), &mut size2) };
        if r != ERROR_SUCCESS {
            return None;
        }
        buf.truncate(size2 as usize);
        Some((kind, buf))
    }

    /// A REG_SZ (or REG_EXPAND_SZ) value as text: `GetValue(name) as string`. None for anything else.
    pub fn read_string(root: Root, key: &str, name: &str) -> Option<String> {
        let k = open(root, key)?;
        let (kind, bytes) = query(&k, name)?;
        if kind != REG_SZ && kind != REG_EXPAND_SZ {
            return None;
        }
        let units: Vec<u16> = bytes.chunks_exact(2).map(|c| u16::from_le_bytes([c[0], c[1]])).collect();
        let end = units.iter().position(|&u| u == 0).unwrap_or(units.len());
        Some(String::from_utf16_lossy(&units[..end]))
    }

    /// A REG_DWORD value.
    pub fn read_dword(root: Root, key: &str, name: &str) -> Option<u32> {
        let k = open(root, key)?;
        let (kind, bytes) = query(&k, name)?;
        (kind == REG_DWORD && bytes.len() >= 4).then(|| u32::from_le_bytes([bytes[0], bytes[1], bytes[2], bytes[3]]))
    }

    /// The names of a key's subkeys.
    pub fn subkeys(root: Root, key: &str) -> Vec<String> {
        let Some(k) = open(root, key) else { return Vec::new() };
        let mut out = Vec::new();
        for i in 0.. {
            let mut buf = [0u16; 256];
            let mut len = buf.len() as u32;
            let r = unsafe {
                RegEnumKeyExW(k.0, i, buf.as_mut_ptr(), &mut len, std::ptr::null(), std::ptr::null_mut(), std::ptr::null_mut(), std::ptr::null_mut())
            };
            if r != ERROR_SUCCESS {
                break;
            }
            out.push(String::from_utf16_lossy(&buf[..len as usize]));
        }
        out
    }

    /// A value written under HKCU (the key made when missing).
    pub fn write(key: &str, name: &str, value: Value) -> Result<()> {
        let mut h: HKEY = std::ptr::null_mut();
        let k = wide(key);
        let r = unsafe {
            RegCreateKeyExW(HKEY_CURRENT_USER, k.as_ptr(), 0, std::ptr::null(), REG_OPTION_NON_VOLATILE, KEY_WRITE, std::ptr::null(), &mut h, std::ptr::null_mut())
        };
        if r != ERROR_SUCCESS {
            bail!("The registry key {} could not be opened (Windows error {}).", key, r);
        }
        let key_handle = Key(h);
        let n = wide(name);
        let r = match value {
            Value::Text(t) => {
                let w = wide(t);
                unsafe { RegSetValueExW(key_handle.0, n.as_ptr(), 0, REG_SZ, w.as_ptr() as *const u8, (w.len() * 2) as u32) }
            }
            Value::Number(v) => {
                let b = v.to_le_bytes();
                unsafe { RegSetValueExW(key_handle.0, n.as_ptr(), 0, REG_DWORD, b.as_ptr(), 4) }
            }
        };
        if r != ERROR_SUCCESS {
            bail!("The registry value {}\\{} could not be written (Windows error {}).", key, name, r);
        }
        Ok(())
    }

    /// A key and everything under it gone (DeleteSubKeyTree); quietly when it cannot be.
    pub fn remove(key: &str) {
        let k = wide(key);
        unsafe {
            RegDeleteTreeW(HKEY_CURRENT_USER, k.as_ptr());
            RegDeleteKeyW(HKEY_CURRENT_USER, k.as_ptr());
        }
    }
}

/// (testing: TRIFORCE_TEST_ROOT) what would go to the registry, as a text file in the test folder (old Setup.cs:228-259):
/// "<key>\<name>=<value>", the last line for a name wins, a write rewrites the file without the name's older lines.
pub struct TestRootSettingsStore {
    root: PathBuf,
    file: PathBuf,
    gate: Mutex<()>,
}

impl TestRootSettingsStore {
    /// The store of a test folder (its registry.txt).
    pub fn new(root: &Path) -> Self {
        Self { root: root.to_path_buf(), file: root.join("registry.txt"), gate: Mutex::new(()) }
    }

    fn read(&self, key: &str, name: &str) -> Option<String> {
        let start = format!("{key}\\{name}=");
        let _g = self.gate.lock().ok()?;
        if !self.file.is_file() {
            return None;
        }
        let lines = paths::read_lines(&self.file).ok()?;
        lines.iter().rev().find(|l| l.starts_with(&start)).map(|l| l[start.len()..].to_string())
    }

    fn write(&self, key: &str, name: &str, value: &str) -> Result<()> {
        let _g = self.gate.lock().map_err(|_| anyhow::anyhow!("the settings' lock is broken"))?;
        std::fs::create_dir_all(&self.root)?;
        let start = format!("{key}\\{name}=");
        let mut lines: Vec<String> =
            if self.file.is_file() { paths::read_lines(&self.file)?.into_iter().filter(|l| !l.starts_with(&start)).collect() } else { Vec::new() };
        lines.push(start + value);
        paths::write_lines(&self.file, &lines)?;
        Ok(())
    }

    fn remove(&self, key: &str) {
        let Ok(_g) = self.gate.lock() else { return };
        if self.file.is_file() {
            let prefix = format!("{key}\\");
            if let Ok(lines) = paths::read_lines(&self.file) {
                let kept: Vec<String> = lines.into_iter().filter(|l| !l.starts_with(&prefix)).collect();
                let _ = paths::write_lines(&self.file, &kept);
            }
        }
    }
}

impl SettingsStore for TestRootSettingsStore {
    fn get(&self, name: &str) -> Option<String> {
        self.read(keys::SETTINGS, name)
    }
    fn set(&self, name: &str, value: &str) -> Result<()> {
        self.write(keys::SETTINGS, name, value)
    }
    fn remove_all(&self) {
        self.remove(keys::SETTINGS)
    }
    fn get_uninstall(&self, name: &str) -> Option<String> {
        self.read(keys::UNINSTALL, name)
    }
    fn set_uninstall(&self, name: &str, value: &str) -> Result<()> {
        self.write(keys::UNINSTALL, name, value)
    }
    fn set_uninstall_number(&self, name: &str, value: i32) -> Result<()> {
        self.write(keys::UNINSTALL, name, &value.to_string())
    }
    fn remove_uninstall(&self) {
        self.remove(keys::UNINSTALL)
    }
}

/// Linux: builder.ini, the Tk builder's own file (flat key=value, split on the first =, rewritten whole). The values both read
/// share a name: GameFolder is "out" (hookshot-launch starts the last out= line's game), Language "language", Dlss "dlss".
/// Other keys are kept as they are, the Tk builder's too (kind, nup, romfs, exefs, prepare).
pub struct IniSettingsStore {
    file: PathBuf,
    gate: Mutex<()>,
}

impl IniSettingsStore {
    /// The store of a builder.ini.
    pub fn new(file: &Path) -> Self {
        Self { file: file.to_path_buf(), gate: Mutex::new(()) }
    }

    /// The file it keeps.
    pub fn file_path(&self) -> &Path {
        &self.file
    }

    fn key_of(name: &str) -> &str {
        match name {
            setting_names::GAME_FOLDER => "out",
            setting_names::LANGUAGE => "language",
            setting_names::DLSS => "dlss",
            other => other,
        }
    }

    fn load(&self) -> Vec<(String, String)> {
        let mut all: Vec<(String, String)> = Vec::new();
        if let Ok(lines) = paths::read_lines(&self.file) {
            for line in lines {
                let Some(eq) = line.find('=') else { continue };
                let key = line[..eq].to_string();
                // (a dict in the Tk builder: the last line for a key wins)
                all.retain(|(k, _)| *k != key);
                all.push((key, line[eq + 1..].to_string()));
            }
        }
        all
    }

    fn save(&self, all: &[(String, String)]) -> Result<()> {
        if let Some(dir) = self.file.parent() {
            std::fs::create_dir_all(dir)?;
        }
        let tmp = PathBuf::from(format!("{}.new", self.file.display()));
        let text: String = all.iter().map(|(k, v)| format!("{k}={v}\n")).collect();
        std::fs::write(&tmp, text)?;
        paths::move_over(&tmp, &self.file)?;
        Ok(())
    }
}

impl SettingsStore for IniSettingsStore {
    fn get(&self, name: &str) -> Option<String> {
        let _g = self.gate.lock().ok()?;
        let key = Self::key_of(name);
        self.load().into_iter().rev().find(|(k, _)| k == key).map(|(_, v)| v)
    }
    fn set(&self, name: &str, value: &str) -> Result<()> {
        if value.contains(['\n', '\r']) {
            bail!("A setting cannot hold a line break.");
        }
        let _g = self.gate.lock().map_err(|_| anyhow::anyhow!("the settings' lock is broken"))?;
        let key = Self::key_of(name).to_string();
        let mut all = self.load();
        match all.iter().position(|(k, _)| *k == key) {
            Some(at) => all[at] = (key, value.to_string()),
            None => all.push((key, value.to_string())),
        }
        self.save(&all)
    }
    fn remove_all(&self) {
        if let Ok(_g) = self.gate.lock() {
            if self.file.is_file() {
                let _ = std::fs::remove_file(&self.file);
            }
        }
    }
    // (no Apps list on Linux: the launcher is the AppImage the player keeps where they like)
    fn get_uninstall(&self, _name: &str) -> Option<String> {
        None
    }
    fn set_uninstall(&self, _name: &str, _value: &str) -> Result<()> {
        Ok(())
    }
    fn set_uninstall_number(&self, _name: &str, _value: i32) -> Result<()> {
        Ok(())
    }
    fn remove_uninstall(&self) {}
}

/// The settings with their names and meanings. Writes are dropped while the context says NoWrites (old --snapshot).
#[derive(Clone)]
pub struct Settings {
    store: Arc<dyn SettingsStore>,
    no_writes: Arc<dyn Fn() -> bool + Send + Sync>,
}

impl Settings {
    /// The settings of a store; `no_writes` is asked before every write.
    pub fn new(store: Arc<dyn SettingsStore>, no_writes: Arc<dyn Fn() -> bool + Send + Sync>) -> Self {
        Self { store, no_writes }
    }

    /// Where they are kept.
    pub fn store(&self) -> &Arc<dyn SettingsStore> {
        &self.store
    }

    /// A setting by its name.
    pub fn get(&self, name: &str) -> Option<String> {
        self.store.get(name)
    }

    /// A setting written (nothing under NoWrites).
    pub fn set(&self, name: &str, value: &str) -> Result<()> {
        if (self.no_writes)() {
            return Ok(());
        }
        self.store.set(name, value)
    }

    /// The game folder the last good build wrote (its @@done line).
    pub fn game_folder(&self) -> Option<String> {
        self.get(setting_names::GAME_FOLDER).filter(|g| !g.is_empty())
    }
    /// Sets GameFolder ("" for none).
    pub fn set_game_folder(&self, value: Option<&str>) -> Result<()> {
        self.set(setting_names::GAME_FOLDER, value.unwrap_or(""))
    }

    /// The game's language code (Languages::ALL), None when never chosen.
    pub fn language(&self) -> Option<String> {
        self.get(setting_names::LANGUAGE)
    }
    /// Sets Language.
    pub fn set_language(&self, value: Option<&str>) -> Result<()> {
        self.set(setting_names::LANGUAGE, value.unwrap_or(""))
    }

    /// NVIDIA DLSS chosen, its licence accepted ("1").
    pub fn dlss(&self) -> bool {
        self.get(setting_names::DLSS).as_deref() == Some("1")
    }
    /// Sets Dlss.
    pub fn set_dlss(&self, value: bool) -> Result<()> {
        self.set(setting_names::DLSS, if value { "1" } else { "0" })
    }

    /// A release tag whose launcher could not start on this PC: never fetched again (research/02 2.4a).
    pub fn setup_skip(&self) -> Option<String> {
        self.get(setting_names::SETUP_SKIP)
    }
    /// Sets SetupSkip.
    pub fn set_setup_skip(&self, value: Option<&str>) -> Result<()> {
        self.set(setting_names::SETUP_SKIP, value.unwrap_or(""))
    }

    /// Shortcut choices, re-used when a downloaded copy reinstalls over an install (default on).
    pub fn desktop(&self) -> bool {
        self.get(setting_names::DESKTOP).as_deref() != Some("0")
    }
    /// Sets Desktop.
    pub fn set_desktop(&self, value: bool) -> Result<()> {
        self.set(setting_names::DESKTOP, if value { "1" } else { "0" })
    }
    /// The Start menu shortcut chosen (default on).
    pub fn start_menu(&self) -> bool {
        self.get(setting_names::START_MENU).as_deref() != Some("0")
    }
    /// Sets StartMenu.
    pub fn set_start_menu(&self, value: bool) -> Result<()> {
        self.set(setting_names::START_MENU, if value { "1" } else { "0" })
    }

    /// "<gameFolder>|<16 hex CodeState>" or "<gameFolder>|changed" (Mods.CodeState).
    pub fn mods_built(&self) -> Option<String> {
        self.get(setting_names::MODS_BUILT)
    }
    /// Sets ModsBuilt.
    pub fn set_mods_built(&self, value: Option<&str>) -> Result<()> {
        self.set(setting_names::MODS_BUILT, value.unwrap_or(""))
    }

    /// The old sound level: off / low / medium / high.
    pub fn sounds(&self) -> Option<String> {
        self.get(setting_names::SOUNDS)
    }
    /// Sets Sounds.
    pub fn set_sounds(&self, value: Option<&str>) -> Result<()> {
        self.set(setting_names::SOUNDS, value.unwrap_or(""))
    }

    /// DESIGN 10: 0..100, default 40.
    pub fn music_volume(&self) -> i32 {
        self.percent(setting_names::MUSIC_VOLUME, 40)
    }
    /// Sets MusicVolume (clamped to 0..100).
    pub fn set_music_volume(&self, value: i32) -> Result<()> {
        self.set(setting_names::MUSIC_VOLUME, &value.clamp(0, 100).to_string())
    }
    /// DESIGN 10: 0..100, default 70.
    pub fn sound_volume(&self) -> i32 {
        self.percent(setting_names::SOUND_VOLUME, 70)
    }
    /// Sets SoundVolume (clamped to 0..100).
    pub fn set_sound_volume(&self, value: i32) -> Result<()> {
        self.set(setting_names::SOUND_VOLUME, &value.clamp(0, 100).to_string())
    }
    /// Muted ("1").
    pub fn muted(&self) -> bool {
        self.get(setting_names::MUTED).as_deref() == Some("1")
    }
    /// Sets Muted.
    pub fn set_muted(&self, value: bool) -> Result<()> {
        self.set(setting_names::MUTED, if value { "1" } else { "0" })
    }

    /// The page's color scheme, "#rrggbb" in lower case: Triforce gold (launcher_color::DEFAULT) when never chosen, as in every
    /// settings file from before it, or when what is kept does not read as one. Only a color launcher_color::parse takes is kept.
    pub fn color(&self) -> String {
        launcher_color::parse(self.get(setting_names::COLOR).as_deref()).unwrap_or_else(|| launcher_color::DEFAULT.to_string())
    }
    /// Sets Color; "Not a #rrggbb color: <value>" for anything else.
    pub fn set_color(&self, value: &str) -> Result<()> {
        match launcher_color::parse(Some(value)) {
            Some(c) => self.set(setting_names::COLOR, &c),
            None => bail!("Not a #rrggbb color: {}", value),
        }
    }

    fn percent(&self, name: &str, fallback: i32) -> i32 {
        match self.get(name).and_then(|v| v.parse::<i32>().ok()) {
            Some(v) if (0..=100).contains(&v) => v,
            _ => fallback,
        }
    }
}
