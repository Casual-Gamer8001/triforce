//! The Saves page (DESIGN 6 Saves, research/02 6): the six files of the built game, and bringing saves in from an emulator or
//! a folder, or copying them out, each as two steps over the page (choose where, then a plain question that names what is
//! replaced and that it is backed up first). Refused while a game or emulator runs, with that reason (C#: App/Backend.Saves.cs).
use super::core::{local, refresh_home, save_pic_url};
use super::{h, Backend, Registry};
use crate::log;
use anyhow::Result;
use chrono::{DateTime, Datelike, Local, NaiveDate};
use serde_json::{json, Value};
use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use tf_logic::paths;
use tf_logic::saves::{self as saves_mod, SaveSet, Saves};

#[derive(Default)]
pub(crate) struct State {
    /// Save sets waiting for the player's answer, by the key the question carries.
    pending: Mutex<HashMap<String, SaveSet>>,
    /// The emulators' saves found when a flow was opened (the choice's ids are indexes into it).
    found: Mutex<Arc<Vec<SaveSet>>>,
}

fn lock<T>(m: &Mutex<T>) -> std::sync::MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

fn s<'a>(m: &'a Value, k: &str) -> Option<&'a str> {
    m.get(k).and_then(|v| v.as_str())
}

/// A path as the page shows it.
fn ps(p: impl AsRef<Path>) -> String {
    p.as_ref().to_string_lossy().into_owned()
}

pub(super) fn register(r: &mut Registry) {
    r.on("saves.list", |b, _| {
        send_saves(b);
        Ok(())
    });
    r.on("saves.import", |b, _| {
        saves_flow(b, true);
        Ok(())
    });
    r.on("saves.export", |b, _| {
        saves_flow(b, false);
        Ok(())
    });
    r.on("saves.from", |b, m| {
        saves_chosen(b, true, s(m, "id"));
        Ok(())
    });
    r.on("saves.to", |b, m| {
        saves_chosen(b, false, s(m, "id"));
        Ok(())
    });
    r.on_async("saves.confirm", |b, m| saves_confirm(b, s(m, "id"), s(m, "ctx")));
    r.on("saves.open", |b, _| {
        let Some(g) = b.game_dir() else {
            b.toast("There is no game folder yet. Build the game first.", None);
            return Ok(());
        };
        let folder = Saves::new(&b.ctx).triforce_folder(&g);
        b.open_place(if folder.is_dir() { &folder } else { &g });
        Ok(())
    });
    r.on("saves.backups", |b, _| {
        let backups = b.ctx.save_backups_folder();
        if !backups.is_dir() {
            b.toast(
                "Nothing has been backed up yet. A copy of your saves is made there before anything replaces them.",
                None,
            );
            return Ok(());
        }
        b.open_place(&backups);
        Ok(())
    });
}

// ---------------- the page's state ----------------
fn send_saves(b: &Backend) {
    b.send_state(json!({"saves": saves_state(b)}));
}

fn saves_state(b: &Backend) -> Value {
    let game = b.game_dir();
    let mut items = Vec::new();
    let saves = Saves::new(&b.ctx);
    let slots = match &game {
        Some(g) => saves.slots(g),
        None => saves_mod::slots_in(&b.data_dir.join("no-game-folder")), // (six empty files)
    };
    let newest = game.as_ref().and_then(|g| saves.newest(g));
    for s in &slots {
        let label = format!("File {}", s.file_number());
        if !s.used {
            items.push(json!({"slot": s.file_number(), "label": label, "empty": true}));
            continue;
        }
        items.push(json!({
            "slot": s.file_number(), "label": label, "place": null,
            "when": local(s.written).map(day_word).unwrap_or_default(),
            "time": "",
            "meta": local(s.written).map(|w| format!("Saved {}, {}", day_word(w), w.format("%H:%M"))).unwrap_or_default(),
            "pic": if s.caption.is_some() { save_pic_url(s) } else { String::new() },
            "last": newest.as_ref().is_some_and(|n| n.index == s.index),
            "empty": false,
        }));
    }
    let used = slots.iter().filter(|s| s.used).count();
    let eb = if game.is_none() {
        "No game folder yet"
    } else if used == 0 {
        "No saves yet in your game folder"
    } else {
        "Six files in your game folder"
    };
    let found = find_emulator_saves(&saves);
    let mut line = "From an emulator on this PC, or a folder.".to_string();
    if !found.is_empty() {
        let shown: Vec<String> = found.iter().take(3).map(|f| format!("{} ({})", f.name, files(f.slots))).collect();
        let more = if found.len() > 3 { format!(" and {} more", found.len() - 3) } else { String::new() };
        line.push_str(&format!(" Found: {}{more}.", shown.join(", ")));
    }
    json!({"eb": eb, "found": line, "items": items})
}

/// The emulators' saves on this PC (a folder that cannot be read is passed over, as the C# did).
fn find_emulator_saves(saves: &Saves) -> Vec<SaveSet> {
    saves.find_emulator_saves()
}

fn files(n: i32) -> String {
    if n == 1 {
        "1 file".to_string()
    } else {
        format!("{n} files")
    }
}

const MONTH_NAMES: [&str; 12] = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];

/// "today", "yesterday", "16 Nov" (with the year when it is another year's).
fn day_word(t: DateTime<Local>) -> String {
    day_word_on(t.date_naive(), Local::now().date_naive())
}

fn day_word_on(t: NaiveDate, today: NaiveDate) -> String {
    let d = (today - t).num_days();
    if d == 0 {
        return "today".to_string();
    }
    if d == 1 {
        return "yesterday".to_string();
    }
    let year = if t.year() != today.year() { format!(" {}", t.year()) } else { String::new() };
    format!("{} {}{year}", t.day(), MONTH_NAMES[t.month0() as usize])
}

fn set_line(s: &SaveSet) -> String {
    format!(
        "{}{}",
        if s.slots > 0 { files(s.slots) } else { "no files".to_string() },
        s.last.map(|l| format!(", saved {}", day_word(DateTime::<Local>::from(l)))).unwrap_or_default()
    )
}

// ---------------- bring in / copy out ----------------
/// Step one: where from (in) or where to (out). Refused at once while a game or emulator runs.
fn saves_flow(b: &Arc<Backend>, into: bool) {
    let Some(game) = b.game_dir() else {
        b.toast(
            if into {
                "Build the game first: your saves go into its folder."
            } else {
                "There is no game folder yet, so there are no saves to copy out."
            },
            Some("error"),
        );
        return;
    };
    let saves = Saves::new(&b.ctx);
    if let Some(running) = saves.running_game() {
        b.toast(
            &format!("Close {} first: it would write its own saves back over the copy when it closes.", h(&running)),
            Some("error"),
        );
        return;
    }
    if !into && !saves_mod::is_save_set(&saves.triforce_newest(&game)) {
        b.toast("Triforce has no saves yet to copy out.", Some("error"));
        return;
    }
    let found = Arc::new(find_emulator_saves(&saves));
    *lock(&b.saves.found) = found.clone();
    let mut options: Vec<(String, String, Option<String>, bool)> =
        found.iter().enumerate().map(|(i, f)| (format!("s{i}"), f.name.clone(), Some(set_line(f)), i == 0)).collect();
    options.push(("folder".into(), "A folder…".into(), Some("Choose it yourself".into()), found.is_empty()));
    if into {
        let text = if !found.is_empty() {
            "Where are the saves you want to play with?"
        } else {
            "No emulator saves were found on this PC. Choose the folder they are in."
        };
        b.choice("Bring saves in", Some(text), "saves.from", options, "Next", None);
    } else {
        b.choice("Copy saves out", Some("Where should Triforce's saves go?"), "saves.to", options, "Next", None);
    }
}

/// Step one answered: a found save set, or a folder to pick first.
fn saves_chosen(b: &Arc<Backend>, into: bool, id: Option<&str>) {
    let Some(id) = id else { return };
    if id == "folder" {
        b.pick_then(
            true,
            if into { "Choose the folder with your saves" } else { "Choose where the saves go" },
            move |b, path| saves_folder_picked(b, into, path),
            "All files",
            "*.*",
        );
        return;
    }
    // ((Triforce, 11-26) the list as it is now, once: another worker may put a new list in its place between the check and
    // the read)
    let found = lock(&b.saves.found).clone();
    let Some(i) = id.strip_prefix('s').and_then(dotnet_int) else { return };
    if i < 0 || i as usize >= found.len() {
        return;
    }
    saves_ask(b, into, found[i as usize].clone());
}

/// int.TryParse as the C# read an id: the number, white space around it allowed.
fn dotnet_int(s: &str) -> Option<i32> {
    s.trim_matches(|c: char| c == ' ' || ('\t'..='\r').contains(&c)).parse().ok()
}

/// Path.GetFileName of a folder's path without the slashes at its end.
fn folder_name(p: &Path) -> String {
    paths::file_name(Path::new(paths::trim_end_seps(&ps(p))))
}

fn has_entries(dir: &Path) -> Result<bool> {
    Ok(std::fs::read_dir(dir)?.next().is_some())
}

fn saves_folder_picked(b: &Arc<Backend>, into: bool, path: &Path) -> Result<()> {
    if let Some(found) = saves_mod::find_in(path) {
        let n = folder_name(&found);
        let name = if !n.is_empty() { format!("the folder {n}") } else { "that folder".to_string() };
        saves_ask(b, into, saves_mod::describe(&name, &found));
        return Ok(());
    }
    if into {
        b.toast("There are no saves of this game in that folder.", Some("error"));
        return Ok(());
    }
    // (out: an empty folder takes the saves as they are; anything else gets a folder of their own inside it, never its own
    // files replaced)
    let empty = !path.is_dir() || !has_entries(path)?;
    let target: PathBuf = if empty { path.to_path_buf() } else { path.join("Triforce saves") };
    if !empty && target.is_dir() && has_entries(&target)? && !saves_mod::is_save_set(&target) {
        b.toast(
            "That folder already has a \"Triforce saves\" folder with other files in it. Choose an empty folder.",
            Some("error"),
        );
        return Ok(());
    }
    let name = if empty { format!("the folder {}", folder_name(path)) } else { "a new folder, Triforce saves".to_string() };
    saves_ask(b, false, saves_mod::describe(&name, &target));
    Ok(())
}

/// Step two: a plain question that names what gets replaced, and that it is backed up first.
fn saves_ask(b: &Arc<Backend>, into: bool, set: SaveSet) {
    let Some(game) = b.game_dir() else { return };
    let key = format!("{}{}", if into { "in:" } else { "out:" }, uuid::Uuid::new_v4().simple());
    let ours = saves_mod::describe("Triforce", &Saves::new(&b.ctx).triforce_newest(&game));
    let html = if into {
        format!(
            "<p>The saves from <b>{}</b> ({}) become Triforce's.</p>{}",
            h(&set.name),
            h(&set_line(&set)),
            if ours.empty {
                "<p>Triforce has no saves yet, so nothing is replaced.</p>".to_string()
            } else {
                format!(
                    "<p>Triforce's own saves ({}) are replaced. They are backed up first, so you can go back to them.</p>",
                    h(&set_line(&ours))
                )
            }
        )
    } else {
        format!(
            "<p>Triforce's saves ({}) are copied to <b>{}</b>.</p>{}<p style=\"color:var(--text3);font-size:12.5px;overflow-wrap:anywhere\">{}</p>",
            h(&set_line(&ours)),
            h(&set.name),
            if set.empty {
                "<p>Nothing is there yet, so nothing is replaced.</p>".to_string()
            } else {
                format!(
                    "<p>What is there now ({}) is replaced. It is backed up first, so you can go back to it.</p>",
                    h(&set_line(&set))
                )
            },
            h(&ps(&set.folder))
        )
    };
    lock(&b.saves.pending).insert(key.clone(), set);
    let label = if into { "Bring saves in" } else { "Copy saves out" };
    b.ask(label, &html, "saves.confirm", &[("cancel", "Cancel", false), ("go", label, true)], Some(&key));
}

fn saves_confirm(b: &Arc<Backend>, id: Option<&str>, key: Option<&str>) -> Result<()> {
    let Some(key) = key else { return Ok(()) };
    let Some(set) = lock(&b.saves.pending).remove(key) else { return Ok(()) };
    if id != Some("go") {
        return Ok(());
    }
    let Some(game) = b.game_dir() else { return Ok(()) };
    let into = key.starts_with("in:");
    let saves = Saves::new(&b.ctx);
    // (C#: SavesException, InvalidOperationException, IOException, UnauthorizedAccessException: what a copy can meet)
    let backup = match if into { saves.import(&set, &game) } else { saves.export(&game, &set) } {
        Ok(backup) => backup,
        Err(e) => {
            log::write(&format!("saves: {e}"));
            b.toast(&h(&e.to_string()), Some("error"));
            return Ok(());
        }
    };
    let kept = if backup.is_some() { " The ones they replaced are backed up in save-backups." } else { "" };
    let done = if into { "Your saves are in.".to_string() } else { format!("Your saves are copied to {}.", h(&set.name)) };
    b.toast(&format!("{done}{kept}"), Some("success"));
    send_saves(b);
    if into {
        refresh_home(b);
    }
    Ok(())
}

// ---------------- folders and links (shared by the three pages) ----------------
impl Backend {
    /// A folder in the system's file window. A test run opens no windows: it says so instead (C#: OpenPlace).
    pub(crate) fn open_place(&self, folder: &Path) {
        if !folder.is_dir() {
            self.toast(&format!("That folder is not there: {}", h(&ps(folder))), Some("error"));
            return;
        }
        if self.ctx.test_root().is_some() {
            self.toast(&format!("Test run: no window opens. {}", h(&ps(folder))), None);
            log::write(&format!("open folder (test run, not opened): {}", ps(folder)));
            return;
        }
        self.ctx.platform().open_folder(folder);
    }

    /// A link in the player's browser: https only; a test run opens nothing (C#: OpenLink).
    pub(crate) fn open_link(&self, url: &str) {
        if !paths::starts_with_ignore_case(url, "https://") {
            return;
        }
        if self.ctx.test_root().is_some() {
            self.toast(&format!("Test run: no browser opens. {}", h(url)), None);
            log::write(&format!("open link (test run, not opened): {url}"));
            return;
        }
        if let Err(e) = start_browser(url) {
            log::write(&format!("open {url}: {e}"));
            self.toast(&format!("The page could not be opened: {}", h(url)), Some("error"));
        }
    }
}

/// The system's own opening of a link (C#: Process.Start with UseShellExecute on Windows; xdg-open, not through a shell, on
/// Linux).
#[cfg(windows)]
fn start_browser(url: &str) -> Result<()> {
    use std::os::windows::ffi::OsStrExt;
    let file: Vec<u16> = std::ffi::OsStr::new(url).encode_wide().chain(Some(0)).collect();
    // (ShellExecute's answer: above 32 when it started something)
    let r = unsafe {
        windows_sys::Win32::UI::Shell::ShellExecuteW(
            std::ptr::null_mut(),
            std::ptr::null(),
            file.as_ptr(),
            std::ptr::null(),
            std::ptr::null(),
            windows_sys::Win32::UI::WindowsAndMessaging::SW_SHOWNORMAL,
        )
    };
    if r as isize <= 32 {
        anyhow::bail!("{}", std::io::Error::last_os_error());
    }
    Ok(())
}

#[cfg(unix)]
fn start_browser(url: &str) -> Result<()> {
    let xdg = tf_logic::platform::linux_platform::LinuxPlatform::xdg_open();
    std::process::Command::new(xdg).arg(url).spawn()?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn days_are_said_as_the_csharp_said_them() {
        let today = NaiveDate::from_ymd_opt(2026, 12, 5).unwrap();
        assert_eq!(day_word_on(today, today), "today");
        assert_eq!(day_word_on(NaiveDate::from_ymd_opt(2026, 12, 4).unwrap(), today), "yesterday");
        assert_eq!(day_word_on(NaiveDate::from_ymd_opt(2026, 11, 16).unwrap(), today), "16 Nov");
        assert_eq!(day_word_on(NaiveDate::from_ymd_opt(2026, 1, 2).unwrap(), today), "2 Jan");
        assert_eq!(day_word_on(NaiveDate::from_ymd_opt(2025, 12, 31).unwrap(), today), "31 Dec 2025");
        // (a date ahead of today: the date, as (Today - t).Days is negative)
        assert_eq!(day_word_on(NaiveDate::from_ymd_opt(2026, 12, 7).unwrap(), today), "7 Dec");
    }

    #[test]
    fn files_and_ids() {
        assert_eq!(files(1), "1 file");
        assert_eq!(files(0), "0 files");
        assert_eq!(files(6), "6 files");
        assert_eq!(dotnet_int("2"), Some(2));
        assert_eq!(dotnet_int(" 3 "), Some(3));
        assert_eq!(dotnet_int("-1"), Some(-1));
        assert_eq!(dotnet_int(""), None);
        assert_eq!(dotnet_int("x"), None);
    }

    #[test]
    fn folder_names_without_their_slashes() {
        let sep = std::path::MAIN_SEPARATOR;
        assert_eq!(folder_name(Path::new(&format!("saves{sep}eden{sep}"))), "eden");
        assert_eq!(folder_name(Path::new("eden")), "eden");
    }
}
