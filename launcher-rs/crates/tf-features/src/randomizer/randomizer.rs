//! Ports launcher/Logic/Randomizer/Randomizer.cs.
//! (Triforce) The Randomizer page's seeds: made with OOTRR (ootrr.rs) from the built game folder's own romfs and put in its mods
//! folder as one mod each, so the game, the Mods page and a player arranging folders by hand all see the same thing:
//!   <game>\mods\Randomizer <seed>\romfs\...                the seed's game files (OOTRR's build, NX2navi's layout)
//!   <game>\mods\Randomizer <seed>\ootrr\seed.ootrr          the seed file (its settings string inside), spoiler.txt, settings.json
//!   <game>\mods\Randomizer <seed>\triforce_rando.json       what the page lists it by: seed, settings string, OOTRR's version
//!   <game>\mods\Randomizer <seed>\triforce_mod.json         its name, author and page on the Mods page
//! ((Triforce, 11-30) The folder is "~Randomizer <seed>": the ~ sorts the seed after every other mod (host/mods.c: of two mods
//! that carry a file, the one whose name sorts last wins it). A seed's event tables (RSDB EventSetting, GameAnalyzedEventInfo)
//! register the events its chests, boss keys and Epona run; a mod that carried its own copies and sorted after "Randomizer" took
//! them over, and the seed's chests did not open and its boss warp did nothing (ticket 1576351134820470917, "Song of Time Age
//! Swap"). A seed made before is "Randomizer <seed>": use_ gives it the ~ when it switches it on.)
//! The game reads only romfs (and exefs, cheats) under a mod, so the other files lie there unread. One seed is on at a time: making
//! or choosing one switches the others off (ModManager's rename, "-" in front). Nothing is made while the game runs.
use std::path::{Path, PathBuf};
use std::sync::{LazyLock, Mutex};

use regex::Regex;
use serde_json::Value;
use tf_logic::cancel::Cancel;
use tf_logic::mods::mod_manager::ModManager;
use tf_logic::mods::mods::{self, Mod, ModsException};
use tf_logic::paths;
use tf_logic::TriforceContext;

use super::ootrr::{Ootrr, OotrrError};
use super::rando_schema::{JsonObject, RandoSchema};
use crate::json::{self, Escape};

/// The launcher's own folder for the randomizer (in its folder, beside tools: tf_logic::install::OWN_FOLDERS): the kept choices, the
/// check's throwaway seed, each seed's work while it is made.
pub const WORK_FOLDER: &str = tf_logic::install::RANDOMIZER_WORK_FOLDER;
/// What the page lists a seed by, in its folder.
pub const MARKER: &str = "triforce_rando.json";
/// The seed's own files' folder in its mod folder.
pub const FILES_FOLDER: &str = "ootrr";
/// A seed's folder's name, after LAST.
pub const PREFIX: &str = "Randomizer ";
/// In front of a seed's folder: it sorts after every other mod's (~ comes after the letters and digits, as the game compares
/// names).
pub const LAST: &str = "~";
/// The folder a seed is built in before it gets its name: a dot in front, so neither the game (host/mods.c) nor the Mods page
/// looks at it. A build stopped by anything (Stop, the launcher closed, the PC off) leaves only such a folder, and the next seed
/// takes it away: a half-made seed is never one the game loads.
pub const MAKING: &str = ".making-";
/// The room a seed needs in the mods folder (a seed is 80 to 90 MB; with music or sounds shuffled, more).
pub const ROOM: i64 = 400 << 20;
/// The longest seed text taken.
pub const MAX_SEED: usize = 200;
/// The words OOTRR's own builds write in a seed's mod.json, by which its build knows a seed (it merges every other mod that is
/// on into the seed it builds, but never another seed).
pub const SEED_DETAILS: &str = "OOTRR randomizer seed";
/// OOTRR's own file in a mod's folder.
pub const OOTRR_MOD_JSON: &str = "mod.json";
/// ((Triforce, 12-08) Where the Character page's colours folders wait, beside the mods folder, while OOTRR builds a seed
/// ([`ColorsAside`]).
pub const COLORS_ASIDE: &str = ".colors-aside-";

/// ((Triforce, 12-08) The Character page's colours folders ("~Link colors", "~Linkle colors"), out of the mods folder while
/// OOTRR builds a seed, and back after. OOTRR merges every other mod that is on into the seed it builds, so a seed made while
/// colours were applied carried its own copy of them; the game takes a seed's file over the colours' ("~Randomizer" sorts
/// after "~Link colors", and the colours give way to any other mod's file: host/mods.c), so later colours, and the game's own
/// colours after Remove, never showed while that seed was on (#bug-tracker "Using custom colors but when I tried getting rid
/// of it it stays on", "Issue with custom link colors"). Only folders that are on move (one switched off is not merged). They
/// wait in &lt;game&gt;\.colors-aside-&lt;id&gt;\ (the same drive, so a rename); a build the launcher did not live through
/// leaves them there, and [`Randomizer::left_overs`] puts them back.
pub struct ColorsAside {
    moved: Vec<(PathBuf, PathBuf)>,
    dir: PathBuf,
}

impl ColorsAside {
    /// Moves the colours folders that are on out of `mods_dir`. One that cannot be moved stays (the seed then merges it, as before).
    pub fn take(mods_dir: &Path) -> Self {
        let parent = mods_dir.parent().map(Path::to_path_buf).unwrap_or_else(|| mods_dir.to_path_buf());
        let dir = parent.join(format!("{COLORS_ASIDE}{}", &uuid::Uuid::new_v4().simple().to_string()[..8]));
        let mut moved = Vec::new();
        for name in [crate::character::link_colors::MOD_FOLDER, crate::character::link_colors::LINKLE_FOLDER] {
            let from = mods_dir.join(name);
            if !from.is_dir() {
                continue;
            }
            if !dir.is_dir() && std::fs::create_dir_all(&dir).is_err() {
                break;
            }
            let to = dir.join(name);
            if std::fs::rename(&from, &to).is_ok() {
                moved.push((from, to));
            }
        }
        Self { moved, dir }
    }

    /// The folders moved aside.
    pub fn count(&self) -> usize {
        self.moved.len()
    }

    /// Puts every folder an earlier, unfinished build left aside back in `mods_dir` (one of that name there already: left aside).
    pub fn restore_left(mods_dir: &Path) {
        let Some(parent) = mods_dir.parent() else { return };
        let Ok(list) = std::fs::read_dir(parent) else { return };
        for d in list.flatten() {
            let name = d.file_name().to_string_lossy().into_owned();
            if !starts_with_name(&name, COLORS_ASIDE) || !d.file_type().is_ok_and(|t| t.is_dir()) {
                continue;
            }
            if let Ok(inner) = std::fs::read_dir(d.path()) {
                for f in inner.flatten() {
                    let back = mods_dir.join(f.file_name());
                    if !back.exists() {
                        let _ = std::fs::rename(f.path(), &back);
                    }
                }
            }
            let _ = std::fs::remove_dir(d.path());
        }
    }
}

impl Drop for ColorsAside {
    fn drop(&mut self) {
        for (home, aside) in self.moved.drain(..) {
            if !home.exists() {
                let _ = std::fs::rename(&aside, &home);
            }
        }
        let _ = std::fs::remove_dir(&self.dir);
    }
}
/// How Ootrr::error_of begins what a failed run says.
const STOPPED: &str = "The randomizer stopped: ";

const ROMFS_NEEDS: [&str; 4] = ["Pack", "Banc", "Event", "System"];

/// The cosmetics OOTRR applies at build time (its --music, --sfx, --colors, --no-title-logo).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct RandoCosmetics {
    /// off, grouped or anywhere.
    pub music: String,
    /// off, grouped or anywhere.
    pub sfx: String,
    /// off or random.
    pub colors: String,
    /// The title logo kept.
    pub title: bool,
}

impl Default for RandoCosmetics {
    fn default() -> Self {
        Self::new("off", "off", "off", true)
    }
}

impl RandoCosmetics {
    /// The music's and the sounds' choices.
    pub const SHUFFLES: [&'static str; 3] = ["off", "grouped", "anywhere"];
    /// The colours' choices.
    pub const COLOR_MODES: [&'static str; 2] = ["off", "random"];

    /// Cosmetics as given.
    pub fn new(music: impl Into<String>, sfx: impl Into<String>, colors: impl Into<String>, title: bool) -> Self {
        Self { music: music.into(), sfx: sfx.into(), colors: colors.into(), title }
    }

    /// Only known values: any other is off.
    pub fn clean(&self) -> Self {
        let pick = |v: &str, list: &[&str]| if list.contains(&v) { v.to_string() } else { "off".to_string() };
        Self {
            music: pick(&self.music, &Self::SHUFFLES),
            sfx: pick(&self.sfx, &Self::SHUFFLES),
            colors: pick(&self.colors, &Self::COLOR_MODES),
            title: self.title,
        }
    }
}

/// A seed in the mods folder.
#[derive(Clone, Debug)]
pub struct RandoSeed {
    /// Its mod.
    pub mod_: Mod,
    /// The seed text.
    pub seed: String,
    /// The settings string.
    pub settings: String,
    /// OOTRR's version that made it.
    pub version: String,
    /// When it was made.
    pub made: Option<chrono::DateTime<chrono::Utc>>,
    /// Its cosmetics.
    pub cosmetics: RandoCosmetics,
    /// The name its settings went by (a preset's, or Custom).
    pub preset: String,
}

impl RandoSeed {
    /// The seed's own files' folder.
    pub fn files(&self) -> PathBuf {
        Path::new(&self.mod_.path).join(FILES_FOLDER)
    }
    /// Its spoiler.
    pub fn spoiler(&self) -> PathBuf {
        self.files().join("spoiler.txt")
    }
    /// Its seed file.
    pub fn seed_file(&self) -> PathBuf {
        self.files().join("seed.ootrr")
    }
}

/// A seed just made: it, and the mods that are on and carry some of its files (wins: that mod sorts after it, so the game takes
/// that mod's copy).
#[derive(Clone, Debug)]
pub struct RandoMade {
    /// The seed.
    pub seed: RandoSeed,
    /// (name, files, wins) of each mod that shares files with it.
    pub shared: Vec<(String, i32, bool)>,
}

/// What the page keeps between runs: the settings, the seed text and the cosmetics (randomizer\choices.json in the launcher's
/// folder).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct RandoChoices {
    /// The settings' values.
    pub values: Option<JsonObject>,
    /// The seed text.
    pub seed: String,
    /// The cosmetics.
    pub cosmetics: RandoCosmetics,
}

/// The Randomizer page's work: OOTRR's settings, the check, seeds made, listed, switched and removed.
pub struct Randomizer {
    ctx: TriforceContext,
    tool: Ootrr,
    manager: ModManager,
    checked: Mutex<Option<(String, Option<String>)>>,
    check_name: String,
}

static IS_VALUE: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"\b([a-z][a-z0-9_]*) is ([a-z0-9_]+)").expect("a regex"));
static ONLY: LazyLock<Regex> =
    LazyLock::new(|| Regex::new(r"\(only ([a-z0-9_, ]+?) (and ([a-z0-9_]+) )?(works?)\)").expect("a regex"));

/// A text's length as .NET counts it (UTF-16 units).
fn units(s: &str) -> usize {
    s.encode_utf16().count()
}

/// The first max UTF-16 units of a text (Substring(0, max); a pair is not split).
fn cut(s: &str, max: usize) -> String {
    let mut n = 0;
    let mut o = String::new();
    for c in s.chars() {
        n += c.len_utf16();
        if n > max {
            break;
        }
        o.push(c);
    }
    o
}

/// DateTime.UtcNow.ToString("o"): 2026-12-05T14:30:00.1234567Z.
fn round_trip_now() -> String {
    let now = chrono::Utc::now();
    format!("{}.{:07}Z", now.format("%Y-%m-%dT%H:%M:%S"), now.timestamp_subsec_nanos() / 100)
}

fn write_text(path: &Path, text: &str) -> std::io::Result<()> {
    std::fs::write(path, text.as_bytes())
}

impl Randomizer {
    /// The randomizer of a context; tool and mods: a test's own.
    pub fn new(ctx: &TriforceContext, tool: Option<Ootrr>, mods: Option<ModManager>) -> Self {
        Self {
            ctx: ctx.clone(),
            tool: tool.unwrap_or_else(|| Ootrr::new(ctx, None, None)),
            manager: mods.unwrap_or_else(|| ModManager::new(ctx)),
            checked: Mutex::new(None),
            check_name: "check".to_string(),
        }
    }

    /// ((Triforce, 12-05) The check's folder under the randomizer's ("check"): an update tries a new OOTRR in its own. (C#:
    /// CheckName's init)
    pub fn with_check_name(mut self, name: &str) -> Self {
        self.check_name = name.to_string();
        self
    }

    /// The check's folder's name.
    pub fn check_name(&self) -> &str {
        &self.check_name
    }

    /// OOTRR's program.
    pub fn tool(&self) -> &Ootrr {
        &self.tool
    }

    /// The mods it puts its seeds among.
    pub fn manager(&self) -> &ModManager {
        &self.manager
    }

    // ---------------- the settings OOTRR has ----------------

    /// OOTRR's settings, from the installed program (settings-dump).
    pub fn schema(&self, cancel: &Cancel) -> anyhow::Result<RandoSchema> {
        let run = self.tool.run(&["settings-dump", "--compact"], None, cancel)?;
        Ok(RandoSchema::parse(&run.out)?)
    }

    /// A settings string (OOTRR1-...) read by OOTRR into values over the defaults, and what it warned about.
    pub fn decode(&self, schema: &RandoSchema, text: &str, cancel: &Cancel) -> anyhow::Result<(JsonObject, Vec<String>)> {
        let text = text.trim();
        if text.is_empty() || units(text) > 4000 || text.chars().any(char::is_whitespace) {
            let prefix = if schema.string_prefix.is_empty() { "OOTRR" } else { &schema.string_prefix };
            return Err(OotrrError::new(format!("That is not a settings string: one comes as a single word that starts with {prefix}.")).into());
        }
        let run = match self.tool.run(&["settings-dump", "--decode", text, "--compact"], None, cancel) {
            Ok(run) => run,
            Err(e) => match e.downcast_ref::<OotrrError>() {
                // ((Triforce, 12-05) OOTRR read the string and said no: often a string from another OOTRR version. Said so, in
                // its words)
                Some(o) if o.exit.is_some() => {
                    let why = o.message.strip_prefix(STOPPED).unwrap_or(&o.message);
                    let v = self.tool.version();
                    return Err(OotrrError {
                        message: format!(
                            "OOTRR {v} could not read that settings string ({}). A string made with another OOTRR version may not fit \
                             this one: ask for one made with OOTRR {v}, or set the settings by hand.",
                            why.trim_end_matches('.')
                        ),
                        exit: o.exit,
                    }
                    .into());
                }
                _ => return Err(e),
            },
        };
        let root: Value = serde_json::from_str(&run.out).map_err(|_| OotrrError::new("The randomizer's answer could not be read."))?;
        let mut warnings: Vec<String> = root
            .get("warnings")
            .and_then(Value::as_array)
            .map(|a| a.iter().map(|w| if w.is_null() { String::new() } else { json::node_text(w) }).filter(|w| !w.is_empty()).collect())
            .unwrap_or_default();
        let raw = root.get("settings").and_then(Value::as_object);
        // (what this OOTRR cannot apply yet, or would refuse: the default there, and said)
        if let Some(raw) = raw {
            for (setting, asked, gets) in schema.gaps(raw) {
                warnings.push(format!("{setting}: {asked} cannot be used with OOTRR {}, so it is {gets}", self.tool.version()));
            }
        }
        Ok((schema.adopt(raw), warnings))
    }

    /// Can OOTRR make a seed with these settings? It places a throwaway seed (a fraction of a second: generate only, no build),
    /// so what it refuses is said before anything is written: None when it can, else what it says, in the settings' own words
    /// (friendly). OOTRR 0.8.2 refused three of its own five presets this way. The answer is kept for the same settings, when
    /// OOTRR gave one: a program that could not be run is an error (OotrrError without exit) and is asked again next time.
    pub fn check(&self, schema: &RandoSchema, values: &JsonObject, cancel: &Cancel) -> anyhow::Result<Option<String>> {
        let settings = json::write(&Value::Object(schema.for_ootrr(values)), false, Escape::Default);
        if let Some((for_, says)) = self.checked.lock().unwrap_or_else(|e| e.into_inner()).as_ref() {
            if *for_ == settings {
                return Ok(says.clone());
            }
        }
        let work = self.ctx.home().join(WORK_FOLDER).join(&self.check_name);
        self.ctx.require(&work)?;
        std::fs::create_dir_all(&work)?;
        let file = work.join("settings.json");
        write_text(&file, &settings)?;
        let mut says = None;
        let check_seed = work.join("check.ootrr");
        let args = ["generate".as_ref(), file.as_os_str(), "check".as_ref(), check_seed.as_os_str()];
        if let Err(e) = self.tool.run(&args, None, cancel) {
            match e.downcast_ref::<OotrrError>() {
                Some(o) if o.exit.is_some() => {
                    let m = o.message.strip_prefix(STOPPED).unwrap_or(&o.message);
                    says = Some(Self::friendly(schema, m));
                }
                _ => return Err(e),
            }
        }
        *self.checked.lock().unwrap_or_else(|e| e.into_inner()) = Some((settings, says.clone()));
        Ok(says)
    }

    /// OOTRR's "bridge is stones, which this build cannot apply yet (only vanilla and dungeons work)" with the setting's and its
    /// choices' labels: "Rainbow Bridge is Stones, which ... (only Vanilla and Rewards work)".
    pub fn friendly(schema: &RandoSchema, message: &str) -> String {
        let Some(m) = IS_VALUE.captures(message) else { return message.to_string() };
        let Some(s) = schema.find(&m[1]) else { return message.to_string() };
        let label = |id: &str| -> String {
            let id = id.trim();
            s.choices.iter().find(|c| c.id == id).map(|c| c.label.clone()).unwrap_or_else(|| id.to_string())
        };
        let whole = m.get(0).expect("the match");
        let o = format!("{}{} is {}{}", &message[..whole.start()], s.label, label(&m[2]), &message[whole.end()..]);
        ONLY.replace_all(&o, |x: &regex::Captures| {
            let mut list: Vec<String> = x[1].split(',').map(str::trim).filter(|p| !p.is_empty()).map(label).collect();
            if let Some(g3) = x.get(3) {
                list.push(label(g3.as_str()));
            }
            let body = if list.len() > 1 {
                format!("{} and {}", list[..list.len() - 1].join(", "), list[list.len() - 1])
            } else {
                list.first().cloned().unwrap_or_default()
            };
            format!("(only {body} {})", &x[4])
        })
        .into_owned()
    }

    // ---------------- what the page keeps ----------------

    fn choices_file(&self) -> PathBuf {
        self.ctx.home().join(WORK_FOLDER).join("choices.json")
    }

    /// The page's kept choices; the defaults where there are none (or the file is not one).
    pub fn load_choices(&self) -> RandoChoices {
        let file = self.choices_file();
        if !file.is_file() {
            return RandoChoices::default();
        }
        let text = match paths::read_text(&file) {
            Ok(t) => t,
            Err(e) => {
                self.ctx.log().write(&format!("randomizer: {} could not be read: {e}", file.display()));
                return RandoChoices::default();
            }
        };
        let root: Value = match serde_json::from_str(&text) {
            Ok(v) => v,
            Err(e) => {
                self.ctx.log().write(&format!("randomizer: {} could not be read: {e}", file.display()));
                return RandoChoices::default();
            }
        };
        // (a file that is not an object of objects, written by hand or cut short, is no choices: the defaults)
        let Some(root) = root.as_object() else { return RandoChoices::default() };
        let cos = root.get("cosmetics").and_then(Value::as_object);
        let s = |n: Option<&serde_json::Map<String, Value>>, k: &str, otherwise: &str| -> String {
            n.and_then(|n| n.get(k)).and_then(Value::as_str).unwrap_or(otherwise).to_string()
        };
        let seed = s(Some(root), "seed", "");
        RandoChoices {
            values: root.get("values").and_then(Value::as_object).cloned(),
            seed: if units(&seed) <= MAX_SEED && !seed.chars().any(char::is_control) { seed.trim().to_string() } else { String::new() },
            cosmetics: RandoCosmetics::new(
                s(cos, "music", "off"),
                s(cos, "sfx", "off"),
                s(cos, "colors", "off"),
                cos.and_then(|c| c.get("title")).and_then(Value::as_bool) != Some(false),
            )
            .clean(),
        }
    }

    /// Keeps the page's choices (not in a run that writes nothing).
    pub fn save_choices(&self, c: &RandoChoices) {
        let file = self.choices_file();
        if self.ctx.no_writes() || !self.ctx.allowed(&file) {
            return;
        }
        let mut cos = JsonObject::new();
        cos.insert("music".into(), c.cosmetics.music.clone().into());
        cos.insert("sfx".into(), c.cosmetics.sfx.clone().into());
        cos.insert("colors".into(), c.cosmetics.colors.clone().into());
        cos.insert("title".into(), c.cosmetics.title.into());
        let mut o = JsonObject::new();
        o.insert("values".into(), c.values.clone().map(Value::Object).unwrap_or(Value::Null));
        o.insert("seed".into(), c.seed.clone().into());
        o.insert("cosmetics".into(), Value::Object(cos));
        let r = (|| -> std::io::Result<()> {
            if let Some(dir) = file.parent() {
                std::fs::create_dir_all(dir)?;
            }
            let mut tmp = file.as_os_str().to_owned();
            tmp.push(".new");
            write_text(Path::new(&tmp), &json::write(&Value::Object(o), true, Escape::Default))?;
            std::fs::rename(&tmp, &file)
        })();
        if let Err(e) = r {
            self.ctx.log().write(&format!("randomizer: choices not kept: {e}"));
        }
    }

    // ---------------- seeds ----------------

    /// A seed text for a new seed: eight letters and digits that read clearly (no 0/O, 1/I).
    pub fn random_seed() -> String {
        const ABC: &[u8; 32] = b"ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
        // (a v4 UUID's bytes are the system's cryptographic random numbers; 256 is a multiple of 32: each letter as likely)
        // (byte 6 carries the version in its high bits, bit 4 among them: left out; byte 8's variant bits are above the five used)
        let r = uuid::Uuid::new_v4();
        let b = r.as_bytes();
        [b[0], b[1], b[2], b[3], b[4], b[5], b[7], b[8]].iter().map(|b| ABC[(*b as usize) % ABC.len()] as char).collect()
    }

    /// A seed text as a folder may carry it (OOTRR takes a mod name of letters, digits, space, _ - ! . and at most 64 of them;
    /// the game leaves out a folder that starts with - or _).
    pub fn folder_name(seed: &str) -> String {
        let chars: String = seed
            .trim()
            .chars()
            .map(|c| {
                if c.is_ascii_alphanumeric() || c == '-' || c == '!' {
                    c
                } else if c == ' ' || c == '_' || c == '.' {
                    ' '
                } else {
                    '-'
                }
            })
            .collect();
        let mut clean = chars.split(' ').filter(|p| !p.is_empty()).collect::<Vec<_>>().join(" ").trim_matches(['-', ' ']).to_string();
        while clean.contains("--") {
            clean = clean.replace("--", "-");
        }
        if clean.is_empty() {
            clean = "seed".into();
        }
        let name = format!("{LAST}{PREFIX}{clean}");
        if name.len() <= 60 {
            name
        } else {
            name[..60].trim_end_matches([' ', '-']).to_string()
        }
    }

    /// The name a seed's folder takes when it is switched on: a seed made before 11-30 ("Randomizer &lt;seed&gt;", which another
    /// mod could sort after) gets the ~ in front; None for one that keeps its name (one that has it, or one numbered on the Mods
    /// page: that order is the player's).
    pub fn on_name(folder: &str) -> Option<String> {
        let (_, number, name) = mods::parse(folder);
        (number.is_none() && name.starts_with(PREFIX)).then(|| format!("{LAST}{name}"))
    }

    /// A folder name for a new seed that no folder of the mods folder has yet, on or off (" 2", " 3" ... after it). (internal
    /// in the C#)
    pub fn free_name(mods: &Path, name: &str) -> String {
        let taken = |n: &str| [n.to_string(), format!("-{n}"), format!("_{n}")].iter().any(|x| mods.join(x).exists());
        if !taken(name) {
            return name.to_string();
        }
        let mut k = 2;
        loop {
            let n = format!("{name} {k}");
            if !taken(&n) {
                return n;
            }
            k += 1;
        }
    }

    /// The seeds in a game folder's mods folder, in the game's order.
    pub fn seeds(&self, game: &Path) -> Vec<RandoSeed> {
        self.manager.list_game(game, false).into_iter().filter_map(Self::read).collect()
    }

    fn read(m: Mod) -> Option<RandoSeed> {
        let file = Path::new(&m.path).join(MARKER);
        if !file.is_file() {
            return None;
        }
        let r: Value = serde_json::from_str(&paths::read_text(&file).ok()?).ok()?;
        let r = r.as_object()?;
        // (the file lies in a folder anyone can write to: its texts are kept short, and the cosmetics are only the known ones)
        let s = |k: &str, max: usize| r.get(k).and_then(Value::as_str).map(|s| cut(s, max)).unwrap_or_default();
        let made = made_of(&s("made", 400));
        let cosmetics =
            RandoCosmetics::new(s("music", 400), s("sfx", 400), s("colors", 400), r.get("title").and_then(Value::as_bool) != Some(false))
                .clean();
        Some(RandoSeed {
            seed: s("seed", MAX_SEED),
            settings: s("settings", 8000),
            version: s("ootrr", 40),
            made,
            cosmetics,
            preset: s("preset", 80),
            mod_: m,
        })
    }

    /// Makes a seed and puts it in the game's mods folder, on, with every other seed off. preset: the name its settings go by (a
    /// preset's, or Custom), kept with it. progress: a line for the page as OOTRR works.
    #[allow(clippy::too_many_arguments)]
    pub fn make(
        &self,
        game: &Path,
        schema: &RandoSchema,
        values: &JsonObject,
        seed: &str,
        cos: &RandoCosmetics,
        progress: Option<&dyn Fn(&str)>,
        cancel: &Cancel,
        preset: Option<&str>,
    ) -> anyhow::Result<RandoMade> {
        let mut seed = seed.trim().to_string();
        if seed.is_empty() {
            seed = Self::random_seed();
        }
        if units(&seed) > MAX_SEED {
            return Err(OotrrError::new(format!("That seed is too long: {MAX_SEED} letters at most.")).into());
        }
        if seed.chars().any(char::is_control) {
            return Err(OotrrError::new("A seed cannot hold line breaks or other control characters.").into());
        }
        let say = |l: &str| {
            if let Some(p) = progress {
                p(l);
            }
        };
        let cos = cos.clean();
        let romfs = game.join("romfs");
        if !ROMFS_NEEDS.iter().all(|d| romfs.join(d).is_dir()) {
            return Err(OotrrError::new(
                "The game folder has no complete romfs folder, which the randomizer reads. Build the game again first.",
            )
            .into());
        }
        if (self.manager.game_runs)(game) {
            return Err(OotrrError::new("Close the game first: it reads its mods when it starts.").into());
        }
        if !self.tool.have() {
            return Err(OotrrError::new("The randomizer is not installed yet.").into());
        }
        let mods_dir = mods::folder_of(game);
        self.ctx.require(&mods_dir)?;
        std::fs::create_dir_all(&mods_dir)?;
        if let Some(room) = self.ctx.space_problem("The seed", ROOM, &mods_dir) {
            return Err(OotrrError::new(room).into());
        }
        self.left_overs(&mods_dir);
        self.mark_seeds(game);
        let staging = format!("{MAKING}{}", &uuid::Uuid::new_v4().simple().to_string()[..10]);
        let building = mods_dir.join(&staging);
        let work = self.ctx.home().join(WORK_FOLDER).join("work").join(&uuid::Uuid::new_v4().simple().to_string()[..12]);
        self.ctx.require(&work)?;
        std::fs::create_dir_all(&work)?;
        let made = (|| -> anyhow::Result<PathBuf> {
            let settings_file = work.join("settings.json");
            let seed_file = work.join("seed.ootrr");
            let spoiler = work.join("spoiler.txt");
            write_text(&settings_file, &json::write(&Value::Object(schema.for_ootrr(values)), true, Escape::Default))?;
            cancel.check()?;
            say("Placing the items");
            let gen = [
                "generate".as_ref(),
                settings_file.as_os_str(),
                seed.as_ref(),
                seed_file.as_os_str(),
                "--spoiler".as_ref(),
                spoiler.as_os_str(),
            ];
            self.tool.run::<&std::ffi::OsStr>(&gen, None, cancel)?;
            if !seed_file.is_file() {
                return Err(OotrrError::new("The randomizer made no seed file.").into());
            }
            let (mut settings_string, mut generator) = (String::new(), String::new());
            if let Ok(sf) = serde_json::from_str::<Value>(&paths::read_text(&seed_file)?) {
                // (JsonNode's ToString: a string as it is, anything else as indented JSON)
                let text = |v: Option<&Value>| json::node(v).map(json::node_text).unwrap_or_default();
                settings_string = text(sf.get("settings"));
                generator = text(sf.get("generator"));
            }

            say("Writing the seed's game files");
            let mut args: Vec<std::ffi::OsString> = vec![
                "build".into(),
                seed_file.clone().into(),
                romfs.clone().into(),
                mods_dir.clone().into(),
                staging.clone().into(),
                "--host".into(),
                "nx2navi".into(),
                "--music".into(),
                cos.music.clone().into(),
                "--sfx".into(),
                cos.sfx.clone().into(),
                "--colors".into(),
                cos.colors.clone().into(),
            ];
            if !cos.title {
                args.push("--no-title-logo".into());
            }
            let each = |l: &str| {
                let t = l.trim();
                if !t.is_empty() && units(t) < 200 {
                    say(t);
                }
            };
            // ((Triforce, 12-08) the Character page's colours are not merged into the seed: ColorsAside)
            let aside = ColorsAside::take(&mods_dir);
            if aside.count() > 0 {
                self.ctx.log().write(&format!("randomizer: {} colors folder(s) aside while the seed is built", aside.count()));
            }
            let ran = self.tool.run(&args, Some(&each), cancel);
            drop(aside);
            ran?;
            // ((Triforce, 12-05) OOTRR 0.9 writes a zip of the mod beside it, in the mods folder: the seed is the folder)
            self.take_zip(&building);
            let built_romfs = building.join("romfs");
            if !built_romfs.is_dir() || !any_file(&built_romfs) {
                return Err(OotrrError::new("The randomizer wrote no game files for the seed.").into());
            }
            // (an empty exefs folder from the build carries nothing: it goes, so the Mods page does not list one)
            let exefs = building.join("exefs");
            if exefs.is_dir() && std::fs::read_dir(&exefs)?.next().is_none() {
                std::fs::remove_dir(&exefs)?;
            }

            let files = building.join(FILES_FOLDER);
            std::fs::create_dir_all(&files)?;
            std::fs::copy(&seed_file, files.join("seed.ootrr"))?;
            std::fs::copy(&settings_file, files.join("settings.json"))?;
            if spoiler.is_file() {
                std::fs::copy(&spoiler, files.join("spoiler.txt"))?;
            }
            let mut marker = JsonObject::new();
            marker.insert("seed".into(), seed.clone().into());
            marker.insert("settings".into(), settings_string.into());
            marker.insert("ootrr".into(), self.tool.version().into());
            marker.insert("generator".into(), generator.into());
            marker.insert("preset".into(), preset.unwrap_or("").into());
            marker.insert("made".into(), round_trip_now().into());
            marker.insert("music".into(), cos.music.clone().into());
            marker.insert("sfx".into(), cos.sfx.clone().into());
            marker.insert("colors".into(), cos.colors.clone().into());
            marker.insert("title".into(), cos.title.into());
            write_text(&building.join(MARKER), &json::write(&Value::Object(marker), true, Escape::Relaxed))?;
            let mut info = JsonObject::new();
            info.insert("name".into(), format!("Randomizer · {seed}").into());
            info.insert("author".into(), format!("OOTRR {}", self.tool.version()).into());
            info.insert("page".into(), Ootrr::REPO.into());
            write_text(&building.join("triforce_mod.json"), &json::write(&Value::Object(info), true, Escape::Relaxed))?;
            cancel.check()?;
            // (whole, it gets its name, off: "-" in front. use_ then switches the other seeds off before this one on, so the game
            // never finds two seeds on, even when a folder cannot be renamed. A folder of that name made meanwhile: the next free one)
            let folder = mods_dir.join(format!("-{}", Self::free_name(&mods_dir, &Self::folder_name(&seed))));
            std::fs::rename(&building, &folder)?;
            Ok(folder)
        })();
        if building.is_dir() {
            if let Err(e) = std::fs::remove_dir_all(&building) {
                self.ctx.log().write(&format!(
                    "randomizer: half-made {} left (the game does not read it): {e}",
                    building.display()
                ));
            }
        }
        self.take_zip(&building);
        let _ = std::fs::remove_dir_all(&work);
        let folder = made?;

        let mine = self
            .manager
            .list_game(game, false)
            .into_iter()
            .find(|m| paths::same_path(Path::new(&m.path), &folder))
            .ok_or_else(|| OotrrError::new(format!("The seed's folder is not where it was written: {}", folder.display())))?;
        let s = Self::read(mine).ok_or_else(|| OotrrError::new(format!("The seed's folder has no {MARKER}.")))?;
        let on = match self.use_(game, &s) {
            Ok(on) => on,
            // (what the Mods page refuses, or a folder that cannot be renamed: said; anything else as it is)
            Err(e) if e.downcast_ref::<ModsException>().is_some() || e.downcast_ref::<std::io::Error>().is_some() => {
                self.ctx.log().write(&format!("randomizer: seed {seed} made in {}, left off: {e}", folder.display()));
                return Err(OotrrError::new(format!(
                    "Seed {seed} is made, but it stays off: {e} Turn it on in Your seeds once that is fixed."
                ))
                .into());
            }
            Err(e) => return Err(e),
        };
        self.ctx.log().write(&format!("randomizer: seed {seed} made in {}", on.display()));
        let now = self
            .seeds(game)
            .into_iter()
            .find(|x| paths::same_path(Path::new(&x.mod_.path), &on))
            .ok_or_else(|| OotrrError::new(format!("The seed's folder is not where it was switched on: {}", on.display())))?;
        let shared = self.shared(game, &now.mod_.rel);
        Ok(RandoMade { seed: now, shared })
    }

    /// Takes away what a stopped build left in the mods folder (.making-*): never a folder the game reads. The page calls it when
    /// it opens (while no seed is made), make before each seed.
    pub fn left_overs(&self, mods_dir: &Path) {
        if !self.ctx.allowed(mods_dir) || !mods_dir.is_dir() {
            return;
        }
        // ((Triforce, 12-08) the colours folders an unfinished build left aside, back in the mods folder: ColorsAside)
        ColorsAside::restore_left(mods_dir);
        let Ok(list) = std::fs::read_dir(mods_dir) else { return };
        let mut files = Vec::new();
        for d in list.flatten() {
            let name = d.file_name().to_string_lossy().into_owned();
            if !starts_with_name(&name, MAKING) {
                continue;
            }
            let is_dir = d.file_type().map(|t| t.is_dir()).unwrap_or(false);
            let p = d.path();
            if !is_dir {
                files.push(p);
                continue;
            }
            match std::fs::remove_dir_all(&p) {
                Ok(()) => self.ctx.log().write(&format!("randomizer: a stopped build's {} taken away", p.display())),
                Err(e) => self.ctx.log().write(&format!("randomizer: {} could not be taken away: {e}", p.display())),
            }
        }
        // ((Triforce, 12-05) and the zip OOTRR 0.9 writes beside a build (.making-*.zip, .zip.part while it writes it))
        for f in files {
            match std::fs::remove_file(&f) {
                Ok(()) => self.ctx.log().write(&format!("randomizer: a build's {} taken away", f.display())),
                Err(e) => self.ctx.log().write(&format!("randomizer: {} could not be taken away: {e}", f.display())),
            }
        }
    }

    /// ((Triforce, 12-05) Takes away the zip OOTRR 0.9's build writes beside a mod it builds (&lt;mod&gt;.zip, and its .zip.part
    /// while it is written).
    fn take_zip(&self, mod_: &Path) {
        for end in [".zip", ".zip.part"] {
            let mut f = mod_.as_os_str().to_owned();
            f.push(end);
            let f = PathBuf::from(f);
            if !f.is_file() {
                continue;
            }
            if let Err(e) = std::fs::remove_file(&f) {
                self.ctx.log().write(&format!("randomizer: {} could not be taken away: {e}", f.display()));
            }
        }
    }

    /// ((Triforce, 12-05) OOTRR 0.9's build merges the other mods that are on into the seed it builds, and leaves out the ones
    /// it knows as seeds: a mod.json that says so (its own builds write one). A seed made with an older OOTRR has none, and the
    /// seed that is on while the next one is built would be merged into it, mixing two seeds: each seed that is on and has no
    /// mod.json is given one, in OOTRR's words. The game does not read it.
    pub fn mark_seeds(&self, game: &Path) {
        for s in self.seeds(game).into_iter().filter(|x| x.mod_.on) {
            let file = Path::new(&s.mod_.path).join(OOTRR_MOD_JSON);
            if file.is_file() || !self.ctx.allowed(&file) {
                continue;
            }
            let version = if s.version.is_empty() { "unknown".to_string() } else { s.version.clone() };
            let mut o = JsonObject::new();
            o.insert("id".into(), "local/triforce-seed".into());
            o.insert("name".into(), s.mod_.folder.clone().into());
            o.insert("version".into(), version.clone().into());
            o.insert(
                "details".into(),
                format!("{SEED_DETAILS} {}, built with OOTRR {version} (marked by Triforce's launcher).", s.seed).into(),
            );
            match write_text(&file, &json::write(&Value::Object(o), true, Escape::Default)) {
                Ok(()) => self.ctx.log().write(&format!("randomizer: {} written, so the next build does not merge this seed", file.display())),
                Err(e) => self.ctx.log().write(&format!("randomizer: {} not written: {e}", file.display())),
            }
        }
    }

    /// The mods that are on and carry some of a seed's files, and whether each wins them: (its name, the files, it wins).
    pub fn shared(&self, game: &Path, rel: &str) -> Vec<(String, i32, bool)> {
        let on: Vec<Mod> = self.manager.list_game(game, true).into_iter().filter(|m| m.on).collect();
        let Some(m) = on.iter().find(|m| m.rel == rel) else { return Vec::new() };
        // (Mods.Shared says whether the seed wins; here it is whether the other mod does)
        mods::shared(m, &on, &mods::conflicts(&on))
            .into_iter()
            .map(|(other, files, wins)| {
                let name = other.info.as_ref().and_then(|x| x.name.clone()).filter(|n| !n.is_empty()).unwrap_or_else(|| other.name.clone());
                (name, files, !wins)
            })
            .collect()
    }

    /// Switches a seed on and every other seed off, the others first: a rename that fails leaves no two seeds on. Returns the
    /// seed's folder now. (C#: Use)
    pub fn use_(&self, game: &Path, seed: &RandoSeed) -> anyhow::Result<PathBuf> {
        let mods_dir = mods::folder_of(game);
        for other in self.seeds(game).into_iter().filter(|x| x.mod_.on && x.mod_.rel != seed.mod_.rel) {
            self.manager.set_on(&mods_dir, &other.mod_, false, None)?;
        }
        // (switching the others off renames only their folders: this one is where it was)
        let now = self.seeds(game).into_iter().find(|x| x.mod_.rel == seed.mod_.rel).unwrap_or_else(|| seed.clone());
        if now.mod_.on {
            return Ok(PathBuf::from(&now.mod_.path));
        }
        let on_name = Self::on_name(&now.mod_.folder);
        self.manager.set_on(&mods_dir, &now.mod_, true, on_name.as_deref())
    }

    /// Switches every seed off: the game is the plain game again.
    pub fn off(&self, game: &Path) -> anyhow::Result<()> {
        let mods_dir = mods::folder_of(game);
        for s in self.seeds(game).into_iter().filter(|x| x.mod_.on) {
            self.manager.set_on(&mods_dir, &s.mod_, false, None)?;
        }
        Ok(())
    }

    /// Takes a seed out: its folder goes to mods\.removed, as the Mods page's Remove does.
    pub fn remove(&self, game: &Path, seed: &RandoSeed) -> anyhow::Result<()> {
        self.manager.remove(&mods::folder_of(game), &seed.mod_)?;
        Ok(())
    }
}

/// DateTime.TryParse(text, RoundtripKind) of a seed's "made": the "o" form (with its zone, or none: taken as UTC), or a date and
/// time with a space.
fn made_of(s: &str) -> Option<chrono::DateTime<chrono::Utc>> {
    let s = s.trim();
    if let Ok(d) = chrono::DateTime::parse_from_rfc3339(s) {
        return Some(d.with_timezone(&chrono::Utc));
    }
    ["%Y-%m-%dT%H:%M:%S%.f", "%Y-%m-%d %H:%M:%S%.f", "%Y-%m-%dT%H:%M", "%Y-%m-%d %H:%M"]
        .iter()
        .find_map(|f| chrono::NaiveDateTime::parse_from_str(s, f).ok())
        .or_else(|| chrono::NaiveDate::parse_from_str(s, "%Y-%m-%d").ok().and_then(|d| d.and_hms_opt(0, 0, 0)))
        .map(|n| n.and_utc())
}

/// A file anywhere under a folder.
fn any_file(dir: &Path) -> bool {
    let Ok(list) = std::fs::read_dir(dir) else { return false };
    for e in list.flatten() {
        match e.file_type() {
            Ok(t) if t.is_dir() => {
                if any_file(&e.path()) {
                    return true;
                }
            }
            Ok(_) => return true,
            Err(_) => {}
        }
    }
    false
}

/// A name that starts with a prefix, as Directory.GetDirectories' pattern matches it (case aside on Windows).
fn starts_with_name(name: &str, prefix: &str) -> bool {
    if cfg!(windows) {
        name.get(..prefix.len()).is_some_and(|p| p.eq_ignore_ascii_case(prefix))
    } else {
        name.starts_with(prefix)
    }
}
