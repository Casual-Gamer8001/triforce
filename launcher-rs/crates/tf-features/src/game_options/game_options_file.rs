//! Ports launcher/Logic/GameOptions/GameOptionsFile.cs.
//! triforce_options.ini in a game folder, read and written as the game does it (gpu/vk/vk_menu.cpp menu_init and save,
//! ini_merge.h, file_whole.h): plain key=value lines; a row's value is the last line with its key, as an int the way atoi
//! reads it, kept in its range; a row with no line has its default. Every line that is not a row of game_options_schema is kept
//! as it is, in its place.
//!
//! The game writes the whole file at every change in its menu, and reads it once at its start. So the launcher must not write
//! it while the game runs: the game's next save would merge (it keeps a line changed outside unless it changed that row
//! itself), but the running game would not take the launcher's values until its next start, and its menu would show its own.
//! Refusing to write while Game.IsRunning(folder) is the caller's job: this type does not look at processes.
use std::collections::{HashMap, HashSet};
use std::io::Write;
use std::path::{Path, PathBuf};

use super::game_option_row::{GameOptionChoice, GameOptionKind, GameOptionValues};
use super::game_options_schema::{self as schema, KeyNotFound};

/// merged_rows.h fg_resolve: either new key in the file is read as it stands (the method clamped 0..4, Off when it is missing;
/// the multiplier 1..8, Auto when missing), nothing converted. With neither, the three older keys are converted (fg_convert),
/// which the file keeps. A missing frame_generation_by is not 1.
fn frame_gen_read(lines: &HashMap<String, String>, v: &HashMap<String, i32>) -> (i32, i32) {
    let (m, x) = (schema::FG_METHOD_KEY, schema::FG_MULT_KEY);
    if lines.contains_key(m) || lines.contains_key(x) {
        return (v[m], v[x]);
    }
    let old = |key: &str, missing: i32| lines.get(key).map(|s| atoi(s)).unwrap_or(missing);
    let (framegen, by, dlssg) = (old("frame_generation", 0), old("frame_generation_by", -1), old("dlss_frame_generation", 0));
    if (1..=3).contains(&dlssg) {
        return (schema::FG_DLSS, dlssg + 1);
    }
    if framegen <= 0 {
        return (schema::FG_OFF, schema::FG_MULT_AUTO);
    }
    if framegen >= 9 {
        return (schema::FG_FSR4, schema::FG_MULT_AUTO);
    }
    (if by == 1 { schema::FG_FSR3 } else { schema::FG_TRIFORCE }, framegen)
}

/// merged_rows.h fg_mult_under: the multiplier a method shows and runs for the saved one: NVIDIA DLSS 2x to 4x (Auto is 2x),
/// the others as saved. Nothing is saved from it: a method change keeps the file's multiplier, only the multiplier row saves
/// one.
fn mult_shown(method: i32, mult: i32) -> i32 {
    if method == schema::FG_DLSS { mult.clamp(2, schema::FG_DLSS_MULT_MAX) } else { mult }
}

/// The rows the launcher changed, in the order the C#'s Dictionary&lt;string, int&gt; enumerates them (a removed entry's slot
/// is the next added one's): the order Save adds the lines a file has none for, among a merged row's parts.
#[derive(Clone, Default)]
struct Changed {
    entries: Vec<Option<(String, i32)>>,
    free: Vec<usize>,
}

impl Changed {
    fn get(&self, key: &str) -> Option<i32> {
        self.entries.iter().flatten().find(|(k, _)| k == key).map(|(_, v)| *v)
    }
    fn set(&mut self, key: &str, v: i32) {
        if let Some(e) = self.entries.iter_mut().flatten().find(|(k, _)| k == key) {
            e.1 = v;
            return;
        }
        match self.free.pop() {
            Some(i) => self.entries[i] = Some((key.to_string(), v)),
            None => self.entries.push(Some((key.to_string(), v))),
        }
    }
    fn remove(&mut self, key: &str) {
        if let Some(i) = self.entries.iter().position(|e| e.as_ref().is_some_and(|(k, _)| k == key)) {
            self.entries[i] = None;
            self.free.push(i);
        }
    }
    fn clear(&mut self) {
        self.entries.clear();
        self.free.clear();
    }
    fn len(&self) -> usize {
        self.entries.iter().flatten().count()
    }
    fn iter(&self) -> impl Iterator<Item = &(String, i32)> {
        self.entries.iter().flatten()
    }
}

/// The game folder's triforce_options.ini, read as the game reads it, written as the game writes it.
pub struct GameOptionsFile {
    path: PathBuf,
    main_screen: Option<(i32, i32)>,
    exists: bool,
    version: i32,
    lines: Vec<String>,              // (the file as last read or written, each line without its line end)
    raw: HashMap<String, String>,    // (each key's last value, trimmed as ini_merge.h does)
    read: HashMap<String, i32>,      // (each row's value as the game reads this file)
    set: Changed,                    // (the rows the launcher changed: their new values)
    custom_size_used: bool,          // (the launcher gave Custom another size, or took the entered one back: save empties output_custom_size)
}

/// A file's text as the C# read it (File.ReadAllText with Encoding.Latin1): a byte a char, unless a byte order mark says
/// UTF-8 or UTF-16 (StreamReader's detection).
fn decode(b: &[u8]) -> String {
    if let Some(rest) = b.strip_prefix(&[0xEF, 0xBB, 0xBF]) {
        return String::from_utf8_lossy(rest).into_owned();
    }
    if b.len() >= 2 && (b[..2] == [0xFF, 0xFE] || b[..2] == [0xFE, 0xFF]) {
        let le = b[0] == 0xFF;
        let units: Vec<u16> =
            b[2..].chunks_exact(2).map(|c| if le { u16::from_le_bytes([c[0], c[1]]) } else { u16::from_be_bytes([c[0], c[1]]) }).collect();
        return String::from_utf16_lossy(&units);
    }
    b.iter().map(|&c| c as char).collect()
}

/// A text as Encoding.Latin1 writes it: each char a byte, '?' for one past 0xFF.
fn latin1_bytes(s: &str) -> Vec<u8> {
    s.chars().map(|c| if (c as u32) < 256 { c as u32 as u8 } else { b'?' }).collect()
}

fn read_text(path: &Path) -> std::io::Result<Option<String>> {
    match std::fs::read(path) {
        Ok(b) => Ok(Some(decode(&b))),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(None),
        Err(e) => Err(e),
    }
}

/// The key of a key=value line (all before the first '='; none for a line without one or starting with it).
fn key_of(line: &str) -> Option<&str> {
    match line.find('=') {
        Some(eq) if eq > 0 => Some(&line[..eq]),
        _ => None,
    }
}

fn trim(v: &str) -> &str {
    v.trim_matches(|c| c == ' ' || c == '\t' || c == '\r' || c == '\n')
}

/// C's atoi: spaces, a sign, digits, the rest ignored; 0 without digits (and the int's end past it).
pub fn atoi(s: &str) -> i32 {
    let b: Vec<char> = s.chars().collect();
    let mut i = 0;
    while i < b.len() && (b[i] == ' ' || ('\t'..='\r').contains(&b[i])) {
        i += 1;
    }
    let mut neg = false;
    if i < b.len() && (b[i] == '+' || b[i] == '-') {
        neg = b[i] == '-';
        i += 1;
    }
    let mut v: i64 = 0;
    while i < b.len() && b[i].is_ascii_digit() && v <= i32::MAX as i64 {
        v = v * 10 + (b[i] as i64 - '0' as i64);
        i += 1;
    }
    if neg {
        v = -v;
    }
    v.clamp(i32::MIN as i64, i32::MAX as i64) as i32
}

/// The file's lines without their line ends (\r\n or \n).
fn split_lines(text: &str) -> Vec<String> {
    let mut list = Vec::new();
    let mut start = 0;
    while start < text.len() {
        let nl = text[start..].find('\n').map(|i| start + i);
        let end = nl.unwrap_or(text.len());
        let line = &text[start..end];
        list.push(line.strip_suffix('\r').unwrap_or(line).to_string());
        start = nl.map(|n| n + 1).unwrap_or(text.len());
    }
    list
}

fn lines_raw(lines: &[String]) -> HashMap<String, String> {
    let mut raw = HashMap::new();
    for l in lines {
        if let Some(k) = key_of(l) {
            raw.insert(k.to_string(), trim(&l[k.len() + 1..]).to_string());
        }
    }
    raw
}

/// ultrawide_rows.h ultrawide_row_nearest: the Ultrawide value whose shape is nearest the screen's; 16:9 unknown.
pub fn nearest_shape(screen: Option<(i32, i32)>) -> i32 {
    let Some((w, h)) = screen.filter(|s| s.0 > 0 && s.1 > 0) else { return 0 };
    let r = w as f64 / h as f64;
    let shapes = [16.0 / 9.0, 1.6, 64.0 / 27.0, 32.0 / 9.0];
    let (mut best, mut best_d) = (0, 0.0);
    for (i, s) in shapes.iter().enumerate() {
        let d = if r > *s { r / s } else { s / r };
        if i == 0 || d < best_d {
            best = i as i32;
            best_d = d;
        }
    }
    best
}

/// ((Triforce, 11-26) A text as the file holds it: its UTF-8 bytes, each one char of the Latin-1 text the file is read and
/// written as. Written as Latin-1 directly, a GPU name with (R) or (TM) signs came out as other bytes, and the game, which
/// reads the file as UTF-8, did not find the card by its name.
fn as_file_text(s: &str) -> String {
    s.as_bytes().iter().map(|&b| b as char).collect()
}

/// file_whole.h's write_whole: &lt;path&gt;.new written, flushed to the disk and closed, then moved over path; on any failure
/// the .new is removed, path is as it was, and the error goes to the caller.
pub(crate) fn write_whole(path: &Path, data: &[u8]) -> std::io::Result<()> {
    let mut part = path.as_os_str().to_owned();
    part.push(".new");
    let part = PathBuf::from(part);
    let r = (|| {
        let mut f = std::fs::File::create(&part)?;
        f.write_all(data)?;
        f.sync_all()?;
        drop(f);
        std::fs::rename(&part, path)
    })();
    if r.is_err() {
        let _ = std::fs::remove_file(&part);
    }
    r
}

impl GameOptionsFile {
    /// The game folder's options. main_screen: the main monitor's size in pixels, for a file from before options_version 6
    /// whose Ultrawide is 1 (then "Monitor's shape": the game reads it as the shape nearest the main monitor's). Without it
    /// (the launcher has none off Windows) that row is the game's to read: the game knows its screen on every system, and a
    /// guess here would be written as the player's choice. The row then stays 1 and the file stays at its version
    /// (waits_for_game). A missing file is all defaults.
    pub fn load(game_folder: &Path, main_screen: Option<(i32, i32)>) -> anyhow::Result<Self> {
        let mut f = Self {
            path: game_folder.join(schema::FILE_NAME),
            main_screen,
            exists: false,
            version: 0,
            lines: Vec::new(),
            raw: HashMap::new(),
            read: HashMap::new(),
            set: Changed::default(),
            custom_size_used: false,
        };
        f.reload()?;
        Ok(f)
    }

    /// The file's path: the game folder's triforce_options.ini.
    pub fn path(&self) -> &Path {
        &self.path
    }
    /// The file was there when it was last read.
    pub fn exists(&self) -> bool {
        self.exists
    }
    /// The main monitor's size it was loaded with (the Output resolution's Screen shows it).
    pub fn screen(&self) -> Option<(i32, i32)> {
        self.main_screen
    }
    /// Its options_version (0: none, a file from before the line, or no file).
    pub fn version(&self) -> i32 {
        self.version
    }

    /// Reads the file again: the launcher's changes not yet saved are dropped.
    pub fn reload(&mut self) -> anyhow::Result<()> {
        let text = read_text(&self.path)?;
        self.exists = text.is_some();
        self.parse(&text.unwrap_or_default());
        self.set.clear();
        self.custom_size_used = false;
        Ok(())
    }

    fn parse(&mut self, text: &str) {
        self.lines = split_lines(text);
        self.raw = lines_raw(&self.lines);
        self.version = self.raw.get(schema::VERSION_KEY).map(|v| atoi(v)).unwrap_or(0);
        self.read = self.effective(&self.raw, self.exists);
    }

    // ---- reading as the game does ----

    /// Each saved value as the game reads the file at its start (menu_init), by its key (every row's with a line of its own,
    /// and the merged rows' parts): the last line's, in its range; then the rules for a file of an older options_version
    /// (the defaults that changed: such a file wrote the old one whether chosen or not; version 8's moves of the rows that
    /// went), the old dynamic_resolution key, the Microphone without a device's name.
    fn effective(&self, lines: &HashMap<String, String>, exists: bool) -> HashMap<String, i32> {
        let mut v = HashMap::new();
        for r in schema::all().iter().filter(|r| !r.is_merged()) {
            let x = match lines.get(&r.key) {
                Some(s) if exists => r.as_read(atoi(s)),
                _ => r.default(),
            };
            v.insert(r.key.clone(), x);
        }
        for p in schema::PARTS.iter() {
            let x = match lines.get(p.key) {
                Some(s) if exists => p.as_read(atoi(s)),
                _ => p.default,
            };
            v.insert(p.key.to_string(), x);
        }
        if !exists {
            return v;
        }
        // (Custom's size: the file's own two numbers, not each kept to its row's ends, as the game reads them)
        let (cw, ch) = schema::custom_rows_read(
            lines.get(schema::OUTPUT_WIDTH_KEY).map(|s| atoi(s)).unwrap_or(0) as i64,
            lines.get(schema::OUTPUT_HEIGHT_KEY).map(|s| atoi(s)).unwrap_or(0) as i64,
        );
        v.insert(schema::OUTPUT_WIDTH_KEY.into(), cw);
        v.insert(schema::OUTPUT_HEIGHT_KEY.into(), ch);
        for (key, value) in self.migrated(lines) {
            if let Some(x) = v.get_mut(&key) {
                *x = value;
            }
        }
        let (method, mult) = frame_gen_read(lines, &v);
        v.insert(schema::FG_METHOD_KEY.into(), method);
        v.insert(schema::FG_MULT_KEY.into(), mult);
        if !lines.contains_key(schema::RESOLUTION_KEY) {
            if let Some(dyn_) = lines.get("dynamic_resolution") {
                v.insert(schema::RESOLUTION_KEY.into(), if atoi(dyn_) != 0 { 0 } else { 1 });
            }
        }
        if !lines.contains_key(schema::MIC_DEVICE_KEY) && v[schema::MIC_KEY] >= 2 {
            v.insert(schema::MIC_KEY.into(), 1);
        }
        v
    }

    /// A file from before options_version 6 with Ultrawide 1, "Monitor's shape", and no main monitor known here to read it
    /// by: the launcher cannot say which shape that is (on a 3440x1440 display the game reads 21:9). It leaves the row for the
    /// game: not shown as another value, and save neither writes the older file's rules' values nor raises its
    /// options_version, because a file at the current version with ultrawide=1 means 16:10. Until the game has saved the
    /// file, the game reads the launcher's other changes by that older version's rules. A row the launcher's user sets here is
    /// a choice among the current shapes, and ends the wait.
    fn waits_for_game(&self, lines: &HashMap<String, String>) -> bool {
        self.main_screen.is_none()
            && lines.get(schema::VERSION_KEY).map(|v| atoi(v)).unwrap_or(0) < 6
            && lines.get(schema::ULTRAWIDE_KEY).is_some_and(|r| atoi(r) == 1)
    }

    /// menu_init's rules for a file of an older options_version, as key and the value the game takes in its place (only the
    /// keys whose value it changes). The Debug tab's keys too: the game's readers before the menu take the same rules. Not the
    /// Ultrawide row's old 1, nor the Output resolution that depends on it, while that waits for the game.
    fn migrated(&self, lines: &HashMap<String, String>) -> Vec<(String, i32)> {
        let mut list: Vec<(String, i32)> = Vec::new();
        let vs = lines.get(schema::VERSION_KEY);
        let has_version = vs.is_some();
        let version = vs.map(|v| atoi(v)).unwrap_or(0);
        let force = |list: &mut Vec<(String, i32)>, key: &str, value: i32| {
            if lines.get(key).is_none_or(|s| atoi(s) != value) {
                list.push((key.to_string(), value));
            }
        };
        let native_old = version < 8
            || (version == 8
                && (lines.contains_key(schema::OUTPUT_WIDTH_KEY)
                    || lines.contains_key(schema::OUTPUT_HEIGHT_KEY)
                    || lines.contains_key(schema::CUSTOM_SIZE_KEY)));
        // ((Triforce, options_version 8) merged_rows.h migrate: the handheld profile is the Output resolution's 1536x864, the
        // shared stick dead zone each stick's own where it had none of its own. The other rows that went move nothing; their
        // lines stay until the game's next save drops them. A 436f9ac-based build's 7 has none of these lines: nothing moves)
        if native_old {
            if lines.get("handheld_profile").is_some_and(|h| atoi(h) != 0) {
                force(&mut list, schema::OUTPUT_RES_KEY, schema::HANDHELD_OUTPUT);
            }
            let old = lines.get("stick_dead_zone").map(|s| atoi(s)).unwrap_or(0);
            let shared = if old > 0 && old < 6 { schema::SHARED_ZONE[old as usize] } else { -1 };
            for key in ["left_stick_dead_zone", "right_stick_dead_zone"] {
                let own = match lines.get(key) {
                    Some(s) => schema::by_key(key).map(|r| r.as_read(atoi(s))).unwrap_or(-1),
                    None => -1,
                };
                if own < 0 && shared != own {
                    list.push((key.to_string(), shared));
                }
            }
        }
        if !has_version {
            force(&mut list, "game_speed", 1);
        }
        if version < 4 {
            force(&mut list, "descriptor_reuse", 1);
        }
        if version < 5 {
            for k in ["sampler_cache", "fast_pipeline_link", "lazy_write-back", "opaque_textures_as_bc1"] {
                force(&mut list, k, 1);
            }
            force(&mut list, "nvidia_reflex", 2);
        }
        if version < 6 {
            force(&mut list, "tail_early", 1);
            if !self.waits_for_game(lines) && lines.get("ultrawide").is_some_and(|u| atoi(u) == 1) {
                force(&mut list, "ultrawide", nearest_shape(self.main_screen));
            }
        }
        if version < 7 {
            force(&mut list, "frame_pacing", 1);
        }
        // (before 8 the Output resolution's 5120x1440 and 5120x2160 were the game's frame, and the Ultrawide row gave the
        // picture's shape there too: output_sizes.h output_res_read, with the row as the game reads it)
        if version < 9 && !self.waits_for_game(lines) {
            if let Some(res) = lines.get(schema::OUTPUT_RES_KEY) {
                let mut row = lines.get(schema::ULTRAWIDE_KEY).map(|s| atoi(s).clamp(0, 3)).unwrap_or(0);
                if version < 6 && row == 1 {
                    row = nearest_shape(self.main_screen);
                }
                let legacy = native_old;
                let mut now = schema::output_res_read(atoi(res), if legacy { version } else { 7 }, row);
                if legacy && (now == 7 || now == 8) {
                    now += 1;
                }
                if (version < 8 || legacy) && lines.get("handheld_profile").is_some_and(|h| atoi(h) != 0) {
                    now = 7;
                }
                if now != atoi(res) {
                    force(&mut list, schema::OUTPUT_RES_KEY, now);
                }
            }
        }
        // Native 0.6 still wrote the old profile row in version 9. Stock version 8 ignores it.
        if version == 9 && lines.get("handheld_profile").is_some_and(|p| atoi(p) != 0) {
            force(&mut list, schema::OUTPUT_RES_KEY, 7);
        }
        list
    }

    // ---- the values ----

    /// A saved value by its key (a row's own line or a merged row's part): the launcher's change, else what the game reads
    /// from the file (its default without a line).
    fn value(&self, key: &str) -> i32 {
        self.set.get(key).unwrap_or_else(|| self.read.get(key).copied().unwrap_or(0))
    }

    /// A row's value as the game's menu shows it: the launcher's change, else what the game reads from the file (its default
    /// without a line). A merged row's: the view of its parts (merged_rows.h); the Render resolution's: NATIVE_STEP while the
    /// Upscaler is an engine's native AA (its saved value is then left for the engine's other steps). A merged row's part by
    /// its own key: its saved value. KeyNotFound for any other key (raw has those).
    pub fn get(&self, key: &str) -> Result<i32, KeyNotFound> {
        if schema::part(key).is_some() {
            return Ok(self.value(key));
        }
        let row = schema::get(key)?;
        if key == schema::FRAME_GEN_MULT_KEY {
            return Ok(mult_shown(self.value(schema::FG_METHOD_KEY), self.value(schema::FG_MULT_KEY)));
        }
        if let (Some(m), Some(parts)) = (&row.merge, &row.parts) {
            return Ok((m.of)(&parts.iter().map(|p| self.value(p.key)).collect::<Vec<_>>()));
        }
        if key == schema::RESOLUTION_KEY && schema::full_scale(self.value(schema::UPSCALER_KEY)) {
            return Ok(schema::NATIVE_STEP);
        }
        Ok(self.value(key))
    }

    /// A line's value as the file has it (the last line with that key, trimmed), None without one. Any key.
    pub fn raw(&self, key: &str) -> Option<&str> {
        self.raw.get(key).map(String::as_str)
    }

    /// A row's value's label as the game's menu shows it, the other rows as they are here (the Render resolution's sizes, the
    /// Anti-aliasing while an upscaler draws, the Microphone's device, Screen's and Custom's sizes, the shape of an Output
    /// resolution that has its own).
    pub fn label(&self, key: &str) -> Result<String, KeyNotFound> {
        let row = schema::get(key)?;
        Ok(row.label_in(self.get(key)?, Some(self)))
    }

    /// The values a row offers with the other rows as they are here: the Upscaler's engines (the one chosen by its saved
    /// value: an engine's native AA is its engine here), the Render resolution's steps for the Upscaler chosen (Native (100%),
    /// NATIVE_STEP, among DLSS's and FSR's), the Microphone's saved device, the row's own choices otherwise. The value it has
    /// now is always in the list (a hand-edited one where it would sit).
    pub fn choices_of(&self, key: &str) -> Result<Vec<GameOptionChoice>, KeyNotFound> {
        let row = schema::get(key)?;
        if row.kind == GameOptionKind::Slider {
            return Ok(Vec::new());
        }
        let now = self.get(key)?;
        let mut values: Vec<i32> = match key {
            schema::RESOLUTION_KEY => schema::resolution_steps(self.value(schema::UPSCALER_KEY)).to_vec(),
            schema::UPSCALER_KEY => {
                schema::UPSCALER_ORDER.iter().map(|&e| if e == schema::engine(now) { now } else { e }).collect()
            }
            schema::MIC_KEY => {
                if self.raw(schema::MIC_DEVICE_KEY).is_some_and(|d| !d.is_empty()) {
                    vec![0, 1, 2]
                } else {
                    vec![0, 1]
                }
            }
            // (an Output resolution of its own shape: the row has nothing to choose, as in the menu)
            schema::ULTRAWIDE_KEY if schema::output_shaped(Some(self)) => vec![now],
            // (the multiplier follows the method: DLSS has 2x to 4x, Off and FSR 4 have none to choose)
            schema::FRAME_GEN_MULT_KEY if matches!(self.get(schema::FRAME_GEN_KEY)?, schema::FG_OFF | schema::FG_FSR4) => vec![now],
            schema::FRAME_GEN_MULT_KEY if self.get(schema::FRAME_GEN_KEY)? == schema::FG_DLSS => (2..=schema::FG_DLSS_MULT_MAX).collect(),
            _ => row.choices().iter().map(|c| c.value).collect(),
        };
        if !values.contains(&now) {
            values.push(now);
        }
        if key == schema::GPU_KEY {
            let mut gpus = row.choices();
            if !gpus.iter().any(|c| c.value == now) {
                gpus.push(GameOptionChoice { value: now, label: row.label(now) });
            }
            return Ok(gpus);
        }
        if key == schema::MIC_KEY && now >= 2 {
            values.retain(|&v| v < 2 || v == now);
        }
        Ok(values.into_iter().map(|v| GameOptionChoice { value: v, label: row.label_in(v, Some(self)) }).collect())
    }

    /// The Custom size the game's menu keeps beside a screen's (output_custom_size, read as the menu reads it,
    /// read_remembered_custom: under any Output resolution, a size the two rows can hold), None when there is none or the
    /// launcher has used it up.
    pub fn entered_custom_size(&self) -> Option<(i32, i32)> {
        if self.custom_size_used {
            return None;
        }
        let text = self.raw(schema::CUSTOM_SIZE_KEY)?;
        let x = text.find(['x', 'X'])?;
        if x == 0
            || !text.chars().all(|c| c.is_ascii_digit() || c == 'x' || c == 'X')
            || text.chars().filter(|&c| c == 'x' || c == 'X').count() != 1
        {
            return None;
        }
        let (w, h) = (atoi(&text[..x]), atoi(&text[x + 1..]));
        let width = schema::by_key(schema::OUTPUT_WIDTH_KEY)?;
        let height = schema::by_key(schema::OUTPUT_HEIGHT_KEY)?;
        (w >= width.lo && w <= width.hi && h >= height.lo && h <= height.hi).then_some((w, h))
    }

    /// The saved values the launcher changed since the file was read, by their keys in the file (a merged row's are its
    /// parts'), with their new values (save writes these).
    pub fn changes(&self) -> Vec<(String, i32)> {
        self.set.iter().cloned().collect()
    }

    /// The file's lines that are no value here, in order, as (key, value): the KEPT_KEYS and pad_/key_ lines, and any key
    /// nobody knows (kept as it is). Lines without a key (blank, a comment) are kept too but not listed.
    pub fn other_lines(&self) -> Vec<(String, String)> {
        self.lines
            .iter()
            .filter_map(|l| key_of(l).map(|k| (k, l)))
            .filter(|(k, _)| !schema::is_value_key(k))
            .map(|(k, l)| (k.to_string(), l[k.len() + 1..].to_string()))
            .collect()
    }

    /// other_lines' keys that neither the schema nor KEPT_KEYS knows.
    pub fn unknown_keys(&self) -> Vec<String> {
        let mut o: Vec<String> = Vec::new();
        for (k, _) in self.other_lines() {
            if !schema::is_kept(&k) && !o.contains(&k) {
                o.push(k);
            }
        }
        o
    }

    /// Sets a row as the game's menu would (set_row): the value inside its range and on its steps (GameOptionRow::clamp). A
    /// merged row sets its parts (merged_rows.h *_set: one of a pair chosen, the other Off). The Upscaler takes an engine as
    /// upscaler_rows.h step_engine does: the Render resolution's Native (100%) goes with it (the game's own at 100% becomes
    /// the engine's native AA and back), the Render resolution then on the engine's nearest step; an engine's native AA value
    /// (DLAA 2, FSR 4's 5, FSR 3.1's 6) is set as it is. The Render resolution's NATIVE_STEP makes the Upscaler its engine's
    /// native AA (the game's own: 100%); another step with a native AA makes it the engine again (step_resolution). A merged
    /// row's part by its own key: in its range. Returns the row's value afterwards. Nothing is written until save.
    /// (options_version 8: no Quality preset turns back to Custom.)
    pub fn set(&mut self, key: &str, value: i32) -> Result<i32, KeyNotFound> {
        if let Some(part) = schema::part(key) {
            self.put(key, part.as_read(value));
            return Ok(self.value(key));
        }
        let row = schema::get(key)?;
        if let (Some(m), Some(parts)) = (&row.merge, &row.parts) {
            let now: Vec<i32> = parts.iter().map(|p| self.value(p.key)).collect();
            let split = (m.split)(row.clamp(value), &now);
            for (i, p) in parts.iter().enumerate() {
                self.put(p.key, p.as_read(split[i]));
            }
            return self.get(key);
        }
        const UP: &str = schema::UPSCALER_KEY;
        const RES: &str = schema::RESOLUTION_KEY;
        if key == UP {
            let mut v = row.clamp(value);
            let e = schema::engine(v);
            if !schema::full_scale(v)
                && e != schema::engine(self.value(UP))
                && schema::native_size(self.value(UP), self.value(RES))
            {
                if e == 0 {
                    self.put(RES, 1); // (the game's own at 100%)
                } else {
                    v = schema::native_of(e);
                }
            } else if !schema::full_scale(v) && e == schema::engine(self.value(UP)) {
                v = self.value(UP); // (its engine already: as it is)
            }
            self.put(UP, v);
            let snapped = schema::snap_resolution(v, self.value(RES));
            self.put(RES, snapped);
            return self.get(key);
        }
        if key == RES {
            let up = self.value(UP);
            if value == schema::NATIVE_STEP {
                if schema::engine(up) == 0 {
                    self.put(RES, 1);
                } else {
                    self.put(UP, schema::native_of(schema::engine(up)));
                }
                return self.get(key);
            }
            if schema::full_scale(up) {
                self.put(UP, schema::engine(up));
            }
            self.put(RES, row.clamp(value));
            return self.get(key);
        }
        let next = row.clamp(value);
        let changed = self.get(key)? != next;
        // Custom edits replace the remembered pair; choosing another output restores it, as the game's menu does.
        if changed && (key == schema::OUTPUT_WIDTH_KEY || key == schema::OUTPUT_HEIGHT_KEY) {
            self.custom_size_used = true;
        }
        if changed && key == schema::OUTPUT_RES_KEY {
            if let Some((w, h)) = self.entered_custom_size() {
                self.put(schema::OUTPUT_WIDTH_KEY, w);
                self.put(schema::OUTPUT_HEIGHT_KEY, h);
                self.custom_size_used = true;
            }
        }
        self.put(key, next);
        self.get(key)
    }

    fn put(&mut self, key: &str, v: i32) {
        // (what the game reads from the file already: nothing to write. ((Triforce) 11-22) But for the GPU device row's card
        // chosen again while the file has no name for it, or another one (a number saved before 11-20, in Windows' order): its
        // number and name are written, as the game finds the card by the name first; nothing was written before and the number
        // decided)
        if self.read.get(key) == Some(&v) && !(key == schema::GPU_KEY && self.gpu_name_differs(v)) {
            self.set.remove(key);
        } else {
            self.set.set(key, v);
        }
    }

    fn gpu_name_differs(&self, v: i32) -> bool {
        schema::gpu_name_of(v).is_some_and(|name| self.raw(schema::GPU_NAME_KEY).unwrap_or("").trim() != as_file_text(&name))
    }

    /// The benchmark's recommendations (key to value), each with set's rules, in the order given. KeyNotFound, and nothing
    /// set, for a key that is no row (nor a merged row's part). Returns the values afterwards, for the keys given. Nothing is
    /// written until save.
    pub fn apply<K: AsRef<str>>(&mut self, values: &[(K, i32)]) -> Result<Vec<(String, i32)>, KeyNotFound> {
        for (k, _) in values {
            if schema::part(k.as_ref()).is_none() {
                schema::get(k.as_ref())?;
            }
        }
        for (k, v) in values {
            self.set(k.as_ref(), *v)?;
        }
        let mut out: Vec<(String, i32)> = Vec::new();
        for (k, _) in values {
            let v = self.get(k.as_ref())?;
            match out.iter_mut().find(|(o, _)| o == k.as_ref()) {
                Some(e) => e.1 = v,
                None => out.push((k.as_ref().to_string(), v)),
            }
        }
        Ok(out)
    }

    // ---- writing ----

    /// Writes the launcher's changes into the file as it is NOW on disk (read again here): each changed row's lines get its
    /// value, every other line stays exactly as the file has it (so a line changed outside since load is kept, as the game's
    /// merge keeps it), a changed row the file has no line for is added before options_version. A file of an older
    /// options_version is brought up to the current one as the game would read it (the values its rules give are written,
    /// options_version=9), so the game does not read the launcher's values by the old rules; not while an old Monitor's shape
    /// waits for the game (waits_for_game). The whole file is written beside it as .new and then put in its place: a reader
    /// never meets half a file, and a failure leaves the old one (an io::Error). Nothing to write: nothing written. The caller
    /// refuses while the game runs (Game.IsRunning). Afterwards this object holds the file as written.
    pub fn save(&mut self) -> anyhow::Result<()> {
        if self.set.len() == 0 {
            self.custom_size_used = false;
            return Ok(());
        }
        let text = read_text(&self.path)?;
        let exists = text.is_some();
        let text = text.unwrap_or_default();
        let disk = split_lines(&text);
        let nl = if text.contains("\r\n") {
            "\r\n"
        } else if text.contains('\n') {
            "\n"
        } else if cfg!(windows) {
            "\r\n"
        } else {
            "\n"
        };
        let disk_raw = lines_raw(&disk);

        // (insertion-ordered: the C#'s Dictionary with no entry removed)
        let mut write: Vec<(String, String)> = Vec::new();
        fn put(write: &mut Vec<(String, String)>, k: &str, v: String) {
            match write.iter_mut().find(|(x, _)| x == k) {
                Some(e) => e.1 = v,
                None => write.push((k.to_string(), v)),
            }
        }
        fn has(write: &[(String, String)], k: &str) -> bool {
            write.iter().any(|(x, _)| x == k)
        }
        let vs = disk_raw.get(schema::VERSION_KEY);
        let has_version = vs.is_some();
        // (an old Monitor's shape the launcher cannot read: the file keeps its version and its rules, for the game; unless the
        // row is set here, which is a choice among the current shapes)
        let waits = self.waits_for_game(&disk_raw) && self.set.get(schema::ULTRAWIDE_KEY).is_none();
        if exists && !waits {
            for (k, v) in self.migrated(&disk_raw) {
                put(&mut write, &k, v.to_string());
            }
            if !disk_raw.contains_key(schema::RESOLUTION_KEY) {
                if let Some(dyn_) = disk_raw.get("dynamic_resolution") {
                    put(&mut write, schema::RESOLUTION_KEY, (if atoi(dyn_) != 0 { 0 } else { 1 }).to_string());
                }
            }
        }
        for (k, v) in self.set.iter() {
            put(&mut write, k, v.to_string());
        }
        // (frame generation's two keys go together: a file with the older keys has its multiplier or method only converted, so the
        // one the user did not change is written as shown; the older keys stay as they are)
        if self.set.get(schema::FG_METHOD_KEY).is_some() || self.set.get(schema::FG_MULT_KEY).is_some() {
            for k in [schema::FG_METHOD_KEY, schema::FG_MULT_KEY] {
                put(&mut write, k, self.value(k).to_string());
            }
        }
        // An older native launcher left this line behind. Keep it consistent when the current output row changes.
        if !waits && disk_raw.contains_key("handheld_profile") {
            let output = match write.iter().find(|(k, _)| k == schema::OUTPUT_RES_KEY) {
                Some((_, w)) => atoi(w),
                None => self.get(schema::OUTPUT_RES_KEY)?,
            };
            put(&mut write, "handheld_profile", (if output == schema::HANDHELD_OUTPUT { "1" } else { "0" }).to_string());
        }
        // ((Triforce) 11-20) the GPU device row's card by its name too: the game finds it by the name first, so the number
        // counted in Windows' order (no triforce_gpus.txt before the game's first run) no longer picks another card. Auto: empty
        if let Some(gpu) = self.set.get(schema::GPU_KEY) {
            let name = schema::gpu_name_of(gpu).unwrap_or_default().replace(['\r', '\n'], " ");
            put(&mut write, schema::GPU_NAME_KEY, as_file_text(&name));
        }
        // ((Triforce, 12-05) the Fullscreen screen row set here: the game took the screen by fullscreen_screen_name before the
        // number, so a name left by an earlier choice in the game overrode Setup's (Automatic chosen here still opened on "monitor
        // 2"). Emptied whenever the row is set here; the game writes it again for the screen it finds)
        if self.set.get("fullscreen_screen").is_some() && disk_raw.get("fullscreen_screen_name").is_some_and(|n| !n.is_empty()) {
            put(&mut write, "fullscreen_screen_name", String::new());
        }
        // (Custom's size is its two sides together: the launcher shows the pair as the game takes it (effective: 7680x4320 in
        // the file is 5120x2880), so a change of one side is a change of that pair. Written with only the changed side, 3840
        // beside the file's 4320 would be another size than the one shown. Both sides whenever either is written)
        for (side, other) in [
            (schema::OUTPUT_WIDTH_KEY, schema::OUTPUT_HEIGHT_KEY),
            (schema::OUTPUT_HEIGHT_KEY, schema::OUTPUT_WIDTH_KEY),
        ] {
            if has(&write, side) && !has(&write, other) {
                put(&mut write, other, self.get(other)?.to_string());
            }
        }
        // (emptied, as the menu writes it with none kept; only where the file has the line)
        if self.custom_size_used && disk_raw.get(schema::CUSTOM_SIZE_KEY).is_some_and(|k| !k.is_empty()) {
            put(&mut write, schema::CUSTOM_SIZE_KEY, String::new());
        }
        let bump = !waits && (!exists || !has_version || vs.is_some_and(|v| atoi(v) < schema::CURRENT_VERSION));
        if bump {
            put(&mut write, schema::VERSION_KEY, schema::CURRENT_VERSION.to_string());
        }

        let mut out_lines: Vec<String> = Vec::with_capacity(disk.len() + write.len());
        let mut done: HashSet<String> = HashSet::new();
        for l in &disk {
            match key_of(l).and_then(|k| write.iter().find(|(x, _)| x == k)) {
                Some((k, v)) => {
                    out_lines.push(format!("{k}={v}"));
                    done.insert(k.clone());
                }
                None => out_lines.push(l.clone()),
            }
        }
        let mut missing: Vec<&(String, String)> =
            write.iter().filter(|(k, _)| !done.contains(k) && k != schema::VERSION_KEY).collect();
        // (a stable sort, as OrderBy: keys of one row, or of none, keep the order they were written in)
        missing.sort_by_key(|(k, _)| schema::row_of_line(k).and_then(|r| schema::index_of(&r.key)).unwrap_or(usize::MAX));
        let missing: Vec<String> = missing.into_iter().map(|(k, v)| format!("{k}={v}")).collect();
        let at = out_lines.iter().position(|l| key_of(l) == Some(schema::VERSION_KEY)).unwrap_or(out_lines.len());
        let n = missing.len();
        out_lines.splice(at..at, missing);
        if bump && !done.contains(schema::VERSION_KEY) {
            out_lines.insert(at + n, format!("{}={}", schema::VERSION_KEY, schema::CURRENT_VERSION));
        }

        let mut sb = String::new();
        for l in &out_lines {
            sb.push_str(l);
            sb.push_str(nl); // (every line ends, as the game writes them)
        }
        write_whole(&self.path, &latin1_bytes(&sb))?;
        self.exists = true;
        self.parse(&sb);
        self.set.clear();
        self.custom_size_used = false;
        Ok(())
    }
}

impl GameOptionValues for GameOptionsFile {
    fn get(&self, key: &str) -> i32 {
        GameOptionsFile::get(self, key).unwrap_or(0)
    }
    fn raw(&self, key: &str) -> Option<String> {
        GameOptionsFile::raw(self, key).map(str::to_string)
    }
    fn screen(&self) -> Option<(i32, i32)> {
        self.main_screen
    }
    fn entered_custom_size(&self) -> Option<(i32, i32)> {
        GameOptionsFile::entered_custom_size(self)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn atoi_as_c() {
        assert_eq!(atoi("  42abc"), 42);
        assert_eq!(atoi("-7"), -7);
        assert_eq!(atoi("+3"), 3);
        assert_eq!(atoi("x"), 0);
        assert_eq!(atoi("99999999999"), i32::MAX);
        assert_eq!(atoi("-99999999999"), i32::MIN);
        assert_eq!(atoi("\t\n 5"), 5);
    }

    #[test]
    fn nets_dictionary_order() {
        let mut c = Changed::default();
        c.set("a", 1);
        c.set("b", 2);
        c.set("c", 3);
        c.remove("a");
        c.set("d", 4);
        assert_eq!(c.iter().map(|(k, _)| k.as_str()).collect::<Vec<_>>(), ["d", "b", "c"]);
    }

    #[test]
    fn decodes_as_net() {
        assert_eq!(decode(&[0x41, 0xC4]), "A\u{c4}");
        assert_eq!(decode(&[0xEF, 0xBB, 0xBF, 0xC3, 0x84]), "\u{c4}");
        assert_eq!(latin1_bytes("A\u{c4}\u{20ac}"), [0x41, 0xC4, b'?']);
    }
}
