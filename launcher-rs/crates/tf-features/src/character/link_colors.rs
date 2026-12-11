//! Ports launcher/Logic/Character/LinkColors.cs.
//!
//! (Triforce, 11-29) The Character page's colours: young Link's and adult Link's tunics, gear and hair, each in its own colours.
//! The recolouring is OOTRR's (the randomizer's program, already used by the Randomizer page: ootrr.rs): its colors-preview gives
//! the recoloured colour maps as pictures in seconds (the page's exact preview), and its build writes the game files (block-exact
//! edits of the compressed textures, so nothing is re-encoded). A build recolours a part for every age at once, so young and
//! adult Link each get a build of their own and the files are taken from each: young Link's from the first, adult Link's from
//! the second. The one texture both ages share (OOTRR's own copy of the cloth tile, Angin_Tile_L_Alb) is renamed once more for
//! young Link (Angin_Tile_Y_Alb, the same length) and his models point at it: the same one-letter edit OOTRR makes to point Link
//! away from the tile the Kokiri share.
//!
//! The result is a mod of its own, &lt;game&gt;\mods\~Link colors (its name sorts after every other mod's, so its files win over a
//! randomizer seed's colours), with triforce_mod.json (its name on the Mods page) and link_colors.json (the colours, which the
//! page reads back). It changes the game's files, not a save: every save, old or new, shows the colours.
//! ((Triforce, 12-05) Linkle's colours go into a folder of their own, &lt;game&gt;\mods\~Linkle colors. The game (host/mods.c,
//! 12-04) makes "~Link colors" give way to any other mod's file of the same path (Link's recoloured Player_Adult over her model
//! crashed the game), so her dyed files, made from her mod's own files and under its names, never showed. "~Linkle colors" is
//! an ordinary mod to the game (the loader only singles out "~Link colors" itself): it sorts after her mod ('~' after letters
//! and digits, as host/mods.c's _stricmp and mods::compare order names) and its files win. One colours folder is there at a
//! time: apply takes the other hero's away. Her colours follow her mod ([`LinkColors::follow`]): off with her (as
//! "_~Linkle colors") when she is switched off or taken away, on again with her; the player's own switch ("-") is left as it
//! is.)
//!
//! ```text
//!   <home>\character\choices.json         the colours being picked (not applied yet)
//!   <home>\character\<game stamp>\cal6\   the calibration: where each part lies on each colour map (masks) and its brightness
//!   <home>\character\work\<id>\           a build or preview while it runs (taken away after)
//! ```
use std::path::{Path, PathBuf};
use std::sync::{Arc, LazyLock};

use regex::Regex;
use serde_json::{Map, Value};
use tf_gamefiles::{FolderSource, IGameSource, Zs};
use tf_logic::cancel::Cancel;
use tf_logic::mods::mod_manager::ModManager;
use tf_logic::mods::mods::{self, Mod};
use tf_logic::paths;
use tf_logic::TriforceContext;

use super::linkle::{self, LinklePiece};
use crate::errors::{ArgumentError, InvalidDataError};
use crate::json::{self, Escape};
use crate::net_dict::NetDict;
use crate::randomizer::ootrr::{Ootrr, OotrrError};

/// A part of Link the page can colour: OOTRR's id, its name on the page, its group, the ages and tunics it shows on, and roughly
/// the game's own colour (for the swatch while it is unchanged).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct LinkPart {
    /// OOTRR's id.
    pub id: &'static str,
    /// Its name on the page.
    pub label: &'static str,
    /// Its group.
    pub group: &'static str,
    /// "child", "adult" or both, comma between.
    pub ages: &'static str,
    /// "" any, else kokiri / goron / zora (the adult's tunic it shows on).
    pub tunic: &'static str,
    /// Roughly the game's own colour.
    pub swatch: &'static str,
}

/// The mod's folder in the mods folder.
pub const MOD_FOLDER: &str = "~Link colors";
/// ((Triforce, 12-05) Linkle's colours: an ordinary mod to the game, after hers (see above).
pub const LINKLE_FOLDER: &str = "~Linkle colors";

/// The colours' folder for a hero.
pub fn folder_for(hero: &str) -> &'static str {
    if hero == "linkle" {
        LINKLE_FOLDER
    } else {
        MOD_FOLDER
    }
}

/// Is this mods-folder name one of the colours' folders (either hero's, on or off)?
pub fn is_colors_folder(folder: &str) -> bool {
    matches!(folder.trim_start_matches(['-', '_']), MOD_FOLDER | LINKLE_FOLDER)
}
/// The colours, in the mod's folder.
pub const MARKER: &str = "link_colors.json";
/// The launcher's own folder for the Character page.
pub const WORK_FOLDER: &str = "character";

const fn part(id: &'static str, label: &'static str, group: &'static str, ages: &'static str, tunic: &'static str, swatch: &'static str) -> LinkPart {
    LinkPart { id, label, group, ages, tunic, swatch }
}

/// Link's parts. Ages: "child" (young Link) and "adult". Tunic: "" any, else kokiri / goron / zora (the adult's tunic it shows
/// on).
pub static PARTS: &[LinkPart] = &[
    part("kokiri", "Tunic and cap", "Tunic", "child,adult", "kokiri", "#2f8f3a"),
    part("kokiri_pants", "Leggings", "Tunic", "child", "", "#3d7a33"),
    part("kokiri_shirt", "Undershirt and leggings", "Tunic", "adult", "kokiri", "#d8d1bd"),
    part("feathers", "Cap feather", "Tunic", "child,adult", "kokiri", "#e6dfcf"),
    part("goron", "Goron Tunic", "Tunic", "adult", "goron", "#b3262c"),
    part("goron_trim", "Goron trim", "Tunic", "adult", "goron", "#d4a634"),
    part("goron_belt", "Goron belt", "Tunic", "adult", "goron", "#6b4a2b"),
    part("goron_beads", "Goron beads", "Tunic", "adult", "goron", "#c9b07a"),
    part("zora", "Zora Tunic", "Tunic", "adult", "zora", "#2a4fb0"),
    part("zora_shirt", "Zora undershirt", "Tunic", "adult", "zora", "#d4d8de"),
    part("zora_belt", "Zora belt", "Tunic", "adult", "zora", "#8a3c8e"),
    part("zora_scales", "Zora scales", "Tunic", "adult", "zora", "#3d8fb8"),
    part("kokiri_belt", "Belts and straps", "Leather", "child,adult", "kokiri", "#6b4a2b"),
    part("leather_trim", "Leather trim", "Leather", "child,adult", "", "#9c2f25"),
    part("boots", "Boots", "Leather", "adult", "", "#5b3f26"),
    part("gloves", "Gloves", "Leather", "adult", "", "#7a5534"),
    part("hair", "Hair", "Hair", "child,adult", "", "#e0b84a"),
    // ((Triforce, 12-05) the eyes: OOTRR's own "eyes" part (0.9.0), its copy of the iris map the game's characters share
    // (Eye_Inner_Iris_CmnTex_Plyer_Eye_Alb) and Player_Child, Player_Child_Op and Player_Adult pointed at it. One colour for
    // both ages (SHARED): it is the same Link, and OOTRR's copy is one map for both ages' models)
    part("eyes", "Eyes", "Eyes", "child,adult", "", "#2f5075"),
    part("navi", "Navi", "Navi", "child,adult", "", "#dff3ff"),
];

/// Link's parts on an age.
pub fn parts_of(age: &str) -> Vec<&'static LinkPart> {
    PARTS.iter().filter(|p| p.ages.split(',').any(|a| a == age)).collect()
}

/// Is it one of Link's parts on that age?
pub fn valid(age: &str, part: &str) -> bool {
    parts_of(age).iter().any(|p| p.id == part)
}

/// (11-29) The heroes: Link, and Linkle (a mod: linkle.rs). A colour key is the age, "linkle:" in front for her.
pub const HEROES: [&str; 2] = ["link", "linkle"];

/// A hero's age's colour key.
pub fn key(hero: &str, age: &str) -> String {
    if hero == "linkle" {
        format!("linkle:{age}")
    } else {
        age.to_string()
    }
}

/// A colour key's (hero, age).
pub fn from_key(key: &str) -> (&'static str, &str) {
    match key.strip_prefix("linkle:") {
        Some(age) => ("linkle", age),
        None => ("link", key),
    }
}

/// A hero's parts on an age (C#: the PartsOf(hero, age) overload).
pub fn parts_of_hero(hero: &str, age: &str) -> Vec<&'static LinkPart> {
    let all: &'static [LinkPart] = if hero == "linkle" { linkle::PARTS } else { PARTS };
    all.iter().filter(|p| p.ages.split(',').any(|a| a == age)).collect()
}

/// Is it one of a hero's parts on that age (C#: the Valid(hero, age, part) overload)?
pub fn valid_hero(hero: &str, age: &str, part: &str) -> bool {
    parts_of_hero(hero, age).iter().any(|p| p.id == part)
}

const KEYS: [&str; 4] = ["child", "adult", "linkle:child", "linkle:adult"];

/// Parts the game has once for both ages (Navi is one fairy; ((12-05)) the eyes are one iris map): set for one age, set for
/// both.
pub const SHARED: [&str; 2] = ["navi", "eyes"];

static HEX: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"^#[0-9a-f]{6}\n?\z").expect("a regex"));

/// A colour as #rrggbb (lower case; six hex digits without # taken too), None for anything else.
pub fn clean_hex(hex: Option<&str>) -> Option<String> {
    let mut hex = hex.unwrap_or("").trim().to_lowercase();
    if hex.encode_utf16().count() == 6 {
        hex = format!("#{hex}");
    }
    HEX.is_match(&hex).then_some(hex)
}

/// The colours being picked: age (colour key) to part to #rrggbb. A part not in it keeps the game's colour. (C#: LinkColors.Choice)
#[derive(Clone, Debug, PartialEq)]
pub struct Choice {
    /// Colour key to part to #rrggbb.
    pub colors: NetDict<NetDict<String>>,
    /// Who the player plays: "link" or "linkle".
    pub hero: String,
}

impl Default for Choice {
    fn default() -> Self {
        let mut colors = NetDict::new();
        colors.insert("child", NetDict::new());
        colors.insert("adult", NetDict::new());
        Self { colors, hero: "link".into() }
    }
}

impl Choice {
    /// No colours, Link.
    pub fn new() -> Self {
        Self::default()
    }

    /// The colours of the hero being played, by age (added when there are none).
    pub fn of(&mut self, age: &str) -> &mut NetDict<String> {
        let k = key(&self.hero, age);
        self.age(&k)
    }

    /// A colour key's colours (added when there are none).
    pub fn age(&mut self, age: &str) -> &mut NetDict<String> {
        self.colors.entry_or_insert_with(age, NetDict::new)
    }

    /// The colours of the hero being played on an age, as (part, #rrggbb) (none when there are none; nothing is added).
    pub fn colors_of(&self, age: &str) -> Vec<(String, String)> {
        self.colors.get(&key(&self.hero, age)).map(|d| d.iter().map(|(k, v)| (k.to_string(), v.clone())).collect()).unwrap_or_default()
    }

    /// A copy (C#: Copy).
    pub fn copy(&self) -> Self {
        self.clone()
    }

    /// The same hero, and the same colours for that hero (the other hero's picks are not in the game).
    pub fn same(&self, o: &Choice) -> bool {
        let empty = NetDict::new();
        self.hero == o.hero
            && [key(&self.hero, "child"), key(&self.hero, "adult")].iter().all(|a| {
                let x = self.colors.get(a).unwrap_or(&empty);
                let y = o.colors.get(a).unwrap_or(&empty);
                x.len() == y.len() && x.iter().all(|(k, v)| y.get(k) == Some(v))
            })
    }

    /// Nothing to write: Link in the game's own colours.
    pub fn empty(&self) -> bool {
        self.hero == "link" && self.colors_of("child").is_empty() && self.colors_of("adult").is_empty()
    }

    /// As JSON: each colour key's object of part to colour, then "hero".
    pub fn to_json(&self) -> Map<String, Value> {
        let mut o = Map::new();
        for (age, d) in self.colors.iter() {
            o.insert(age.to_string(), Value::Object(d.iter().map(|(p, v)| (p.to_string(), Value::String(v.clone()))).collect()));
        }
        o.insert("hero".into(), Value::String(self.hero.clone()));
        o
    }

    /// From JSON: only known heroes, parts and colours.
    pub fn from_json(n: Option<&Value>) -> Choice {
        let mut c = Choice::new();
        let Some(o) = n.and_then(Value::as_object) else { return c };
        if let Some(h) = o.get("hero").and_then(Value::as_str) {
            if HEROES.contains(&h) {
                c.hero = h.to_string();
            }
        }
        for k in KEYS {
            let (kh, age) = from_key(k);
            if let Some(Value::Object(a)) = o.get(k) {
                for (part, v) in a {
                    if valid_hero(kh, age, part) {
                        if let Some(hex) = clean_hex(v.as_str()) {
                            c.age(k).insert(part.clone(), hex);
                        }
                    }
                }
            }
        }
        c
    }
}

/// One colour map's parts: up to two (slot 0 in the mask's red, slot 1 in its green), each with the median linear luminance of
/// its texels before (ym) and after (qm) the calibration colour of luminance ty. OOTRR keeps the shading and compresses
/// brightness: a colour of luminance Y comes out near qm * (Y / ty)^0.62 at the median texel. ((11-30) g: the contrast OOTRR
/// gives its texels, after_Y ~ before_Y^g over the part's texels (0.98 to 1.6 on Link's maps: the live tint follows it, or the
/// tint and OOTRR's exact map differed enough that a pick seemed to "switch back").)
#[derive(Clone, Debug, PartialEq)]
pub struct CalMap {
    /// The texture.
    pub texture: String,
    /// Its parts (one or two).
    pub parts: Vec<String>,
    /// Each part's median luminance before.
    pub ym: Vec<f32>,
    /// Each part's median luminance after.
    pub qm: Vec<f32>,
    /// The calibration colour's luminance of each part.
    pub ty: Vec<f32>,
    /// Each part's contrast.
    pub g: Vec<f32>,
    /// The map's width.
    pub width: i32,
    /// Its height.
    pub height: i32,
    /// Where each part lies: RGBA8, a part's strength in R (slot 0) or G (slot 1).
    pub mask: Vec<u8>,
}

/// A colour map as (width, height, RGBA8).
pub type Picture = (i32, i32, Vec<u8>);

const TRIMS: [&str; 2] = ["leather_trim", "goron_trim"];
const PRIMARY: &str = "#ff00ff";
const TRIM: &str = "#00ffff";
const ROMFS_NEEDS: [&str; 3] = ["Model", "Tex", "Pack"];
const CHILD_TILE: &str = "Angin_Tile_L_Alb";
/// ((Triforce, 12-05) The iris map the game's characters share (Link's eyes read it).
pub const EYE_IRIS: &str = "Eye_Inner_Iris_CmnTex_Chara_Eye_Alb";
/// OOTRR's copy of [`EYE_IRIS`] for Link (the eyes part: Link's models are pointed at the copy, so no one else's eyes change).
pub const EYE_COPY: &str = "Eye_Inner_Iris_CmnTex_Plyer_Eye_Alb";
const CHILD_TILE_MINE: &str = "Angin_Tile_Y_Alb";

/// The Character page's colours.
pub struct LinkColors {
    ctx: TriforceContext,
    tool: Ootrr,
    mods: ModManager,
}

/// A short random id (Guid "N", its first characters).
fn short_id(n: usize) -> String {
    uuid::Uuid::new_v4().simple().to_string()[..n].to_string()
}

/// DateTime.UtcNow.ToString("o").
fn round_trip_now() -> String {
    let now = chrono::Utc::now();
    format!("{}.{:07}Z", now.format("%Y-%m-%dT%H:%M:%S"), now.timestamp_subsec_nanos() / 100)
}

/// Path.GetInvalidFileNameChars of this system.
fn invalid_file_name_char(c: char) -> bool {
    if cfg!(windows) {
        (c as u32) < 32 || matches!(c, '"' | '<' | '>' | '|' | ':' | '*' | '?' | '\\' | '/')
    } else {
        c == '\0' || c == '/'
    }
}

/// A folder's files whose names end with a pattern's ending (EnumerateFiles(dir, "*" + end): without case on Windows).
fn files_ending(dir: &Path, end: &str) -> std::io::Result<Vec<PathBuf>> {
    let mut v = Vec::new();
    for e in std::fs::read_dir(dir)?.flatten() {
        if !e.file_type().is_ok_and(|t| t.is_file()) {
            continue;
        }
        let n = e.file_name().to_string_lossy().into_owned();
        if if cfg!(windows) { paths::ends_with_ignore_case(&n, end) } else { n.ends_with(end) } {
            v.push(e.path());
        }
    }
    Ok(v)
}

/// A file anywhere under a folder.
fn any_file(dir: &Path) -> bool {
    let Ok(list) = std::fs::read_dir(dir) else { return false };
    list.flatten().any(|e| match e.file_type() {
        Ok(t) if t.is_dir() => any_file(&e.path()),
        Ok(_) => true,
        Err(_) => false,
    })
}

fn lin(v: u8) -> f32 {
    let x = v as f32 / 255.0;
    if x <= 0.04045 {
        x / 12.92
    } else {
        ((x + 0.055) / 1.055).powf(2.4)
    }
}

fn lum(p: &[u8], i: usize) -> f32 {
    0.2126 * lin(p[i]) + 0.7152 * lin(p[i + 1]) + 0.0722 * lin(p[i + 2])
}

fn median(v: &mut [f32]) -> f32 {
    v.sort_by(f32::total_cmp);
    v[v.len() / 2]
}

/// A float as JSON writes a single: its shortest form.
fn float_json(x: f32) -> Value {
    format!("{x}").parse::<f64>().ok().and_then(serde_json::Number::from_f64).map(Value::Number).unwrap_or(Value::Null)
}

static TO_LIN: LazyLock<[f32; 256]> = LazyLock::new(|| std::array::from_fn(|i| lin(i as u8)));
static TO_SRGB: LazyLock<Vec<u8>> = LazyLock::new(|| {
    (0..4096)
        .map(|i| {
            let x = i as f32 / 4095.0;
            let s = if x <= 0.0031308 { x * 12.92 } else { 1.055 * x.powf(1.0 / 2.4) - 0.055 };
            (s * 255.0).round_ties_even().clamp(0.0, 255.0) as u8
        })
        .collect()
});

static PREVIEW_PART: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"([a-z_]+) #[0-9A-Fa-f]{6}").expect("a regex"));

impl LinkColors {
    /// The colours of a context, with OOTRR and the mods folder's manager.
    pub fn new(ctx: &TriforceContext, tool: Ootrr, mods: ModManager) -> Self {
        Self { ctx: ctx.clone(), tool, mods }
    }

    /// OOTRR.
    pub fn tool(&self) -> &Ootrr {
        &self.tool
    }

    /// The mods folder's manager.
    pub fn mods(&self) -> &ModManager {
        &self.mods
    }

    fn home(&self) -> PathBuf {
        self.ctx.home().join(WORK_FOLDER)
    }

    // ---------------- the colours being picked ----------------

    fn choices_file(&self) -> PathBuf {
        self.home().join("choices.json")
    }

    /// The colours being picked (none when there are none, or the file is not one).
    pub fn load_choice(&self) -> Choice {
        let f = self.choices_file();
        if !f.is_file() {
            return Choice::new();
        }
        match paths::read_text(&f).ok().and_then(|t| serde_json::from_str::<Value>(&t).ok()) {
            Some(v) => Choice::from_json(Some(&v)),
            None => Choice::new(),
        }
    }

    /// Keeps the colours being picked.
    pub fn save_choice(&self, c: &Choice) {
        let home = self.home();
        if !self.ctx.allowed(&home) {
            return;
        }
        let f = self.choices_file();
        let r = (|| -> std::io::Result<()> {
            std::fs::create_dir_all(&home)?;
            let mut tmp = f.as_os_str().to_owned();
            tmp.push(".tmp");
            std::fs::write(&tmp, json::write(&Value::Object(c.to_json()), false, Escape::Default))?;
            paths::move_over(Path::new(&tmp), &f)
        })();
        if let Err(e) = r {
            self.ctx.log().write(&format!("character: colours not kept: {e}"));
        }
    }

    // ---------------- what the game has now ----------------

    /// The mod's folder in a game folder (on).
    pub fn mod_path(game: &Path) -> PathBuf {
        mods::folder_of(game).join(MOD_FOLDER)
    }

    /// ((Triforce, 12-05) Every colours' folder in the mods folder: either hero's, on, off ("-") or off with Linkle ("_").
    pub fn folders(game: &Path) -> Vec<PathBuf> {
        let m = mods::folder_of(game);
        [MOD_FOLDER, LINKLE_FOLDER]
            .iter()
            .flat_map(|n| [n.to_string(), format!("-{n}"), format!("_{n}")])
            .map(|n| m.join(n))
            .filter(|p| p.is_dir())
            .collect()
    }

    /// The colours the game has now (the mod's marker): (the colours, on, its folder), or None when the mod is not there. On is
    /// false when the player switched it off on the Mods page ((12-05) or Linkle's are off with her mod). One that is on is
    /// taken first.
    pub fn applied(&self, game: &Path) -> Option<(Choice, bool, PathBuf)> {
        let mut found: Option<(Choice, bool, PathBuf)> = None;
        for path in Self::folders(game) {
            let marker = path.join(MARKER);
            if !marker.is_file() {
                continue;
            }
            let name = paths::file_name(&path);
            let on = !name.starts_with('-') && !name.starts_with('_');
            let c = match paths::read_text(&marker).ok().and_then(|t| serde_json::from_str::<Value>(&t).ok()) {
                Some(v) => Choice::from_json(v.as_object().and_then(|o| o.get("colors"))),
                None => Choice::new(),
            };
            if on {
                return Some((c, true, path));
            }
            if found.is_none() {
                found = Some((c, false, path));
            }
        }
        found
    }

    /// ((Triforce, 12-05) Linkle's colours follow her mod: on while she is on, off ("_~Linkle colors") while she is off or gone,
    /// so they never stand over the game's own Link without her. The player's own switch ("-") is left. Not while the game runs
    /// (it read its files when it started). Called after apply, after the Mods page changes a mod, and before Play.
    pub fn follow(&self, game: &Path) {
        let m = mods::folder_of(game);
        if !m.is_dir() || !self.ctx.allowed(&m) || (self.mods.game_runs)(game) {
            return;
        }
        let on = m.join(LINKLE_FOLDER);
        let auto = m.join(format!("_{LINKLE_FOLDER}"));
        let her = linkle::find(&self.mods, game).is_some_and(|h| h.on);
        let r = if !her && on.is_dir() && !auto.is_dir() {
            std::fs::rename(&on, &auto).map(|_| format!("character: Linkle's colours off with her ({})", auto.display()))
        } else if her && auto.is_dir() && !on.is_dir() {
            std::fs::rename(&auto, &on).map(|_| format!("character: Linkle's colours on with her ({})", on.display()))
        } else {
            return;
        };
        match r {
            Ok(line) => self.ctx.log().write(&line),
            Err(e) => self.ctx.log().write(&format!("character: Linkle's colours not switched: {e}")),
        }
    }

    /// Other mods that are on and carry Link's model or one of the colour maps: the page says which wins.
    pub fn others(&self, game: &Path) -> Vec<String> {
        self.mods
            .list_game(game, false)
            .into_iter()
            .filter(|m| {
                m.on && !is_colors_folder(&m.folder)
                    && m.files.iter().any(|f| f.starts_with("model/player_child") || f.starts_with("model/player_adult"))
            })
            .map(|m| m.info.as_ref().and_then(|i| i.name.clone()).filter(|n| !n.is_empty()).unwrap_or(m.name))
            .collect()
    }

    // ---------------- calibration: where each part lies on each colour map ----------------

    /// The calibration's folder for a game (by its stamp). ((11-30) cal5: with g and the mask by strength; (12-05) cal6: with the
    /// eyes' iris map; each made again once)
    pub fn cal_folder(&self, stamp: &str) -> PathBuf {
        self.home().join(stamp).join("cal6")
    }

    /// The calibration, read from the cache or made (one colors-preview of every part: about 15 s, once per game).
    pub fn calibrate(&self, game: &Path, stamp: &str, cancel: &Cancel) -> anyhow::Result<Vec<CalMap>> {
        let dir = self.cal_folder(stamp);
        let index = dir.join("cal.json");
        if index.is_file() {
            match read_cal(&dir, &index) {
                Ok(c) => return Ok(c),
                Err(e) => self.ctx.log().write(&format!("character: calibration unreadable, made again: {e}")),
            }
        }
        self.ctx.require(&self.home())?;
        let work = self.home().join("work").join(format!("cal-{}", short_id(8)));
        std::fs::create_dir_all(&work)?;
        let r = (|| -> anyhow::Result<Vec<CalMap>> {
            let mut args: Vec<std::ffi::OsString> =
                vec!["colors-preview".into(), romfs(game)?.into(), work.clone().into(), "custom".into(), "triforce".into()];
            args.extend(PARTS.iter().map(|p| format!("{}={}", p.id, if TRIMS.contains(&p.id) { TRIM } else { PRIMARY }).into()));
            let run = self.tool.run(&args, None, cancel)?;
            let mut maps = Vec::new();
            for (tex, parts) in preview_lines(&run.out) {
                let before = work.join(format!("{tex}_before.png"));
                let after = work.join(format!("{tex}_after.png"));
                if !before.is_file() || !after.is_file() || parts.is_empty() {
                    continue;
                }
                let (w, h, b) = tf_gamefiles::png::decode(&std::fs::read(&before)?)?;
                let (w2, h2, a) = tf_gamefiles::png::decode(&std::fs::read(&after)?)?;
                if w != w2 || h != h2 {
                    continue;
                }
                let slots: Vec<String> = parts.into_iter().take(2).collect();
                let (wu, hu) = (w as usize, h as usize);
                let mut mask = vec![0u8; wu * hu * 4];
                let mut yb: Vec<Vec<f32>> = vec![Vec::new(); slots.len()];
                let mut ya: Vec<Vec<f32>> = vec![Vec::new(); slots.len()];
                let trim_slot = slots.iter().position(|s| TRIMS.contains(&s.as_str()));
                for i in 0..wu * hu {
                    let (dr, dg, db) = (
                        a[4 * i] as i32 - b[4 * i] as i32,
                        a[4 * i + 1] as i32 - b[4 * i + 1] as i32,
                        a[4 * i + 2] as i32 - b[4 * i + 2] as i32,
                    );
                    // ((11-30) by how far OOTRR moved it: the leather 100 and more (of 765), metal, buckles and charms under 60 and
                    // nearly grey; the tint fades in from 20 to 100, so it no longer paints the buckle and ring)
                    let moved = dr.abs() + dg.abs() + db.abs();
                    if moved < 20 {
                        continue;
                    }
                    // (which part moved it: the trim parts were set to cyan, the others to magenta)
                    let mut slot = 0usize;
                    if slots.len() > 1 {
                        let cyan = a[4 * i + 1] as i32 - a[4 * i] as i32; // (cyan: green over red; magenta: red over green)
                        slot = match trim_slot {
                            Some(t) => {
                                if cyan > 0 {
                                    t
                                } else {
                                    1 - t
                                }
                            }
                            None => 0,
                        };
                    }
                    mask[4 * i + slot] = ((moved - 20) * 255 / 80).clamp(0, 255) as u8;
                    mask[4 * i + 3] = 255;
                    if moved < 60 {
                        continue; // (the part's own texels alone in its medians and contrast)
                    }
                    yb[slot].push(lum(&b, 4 * i));
                    ya[slot].push(lum(&a, 4 * i));
                }
                let n = slots.len();
                let (mut ym, mut qm, mut ty, mut g) = (vec![0f32; n], vec![0f32; n], vec![0f32; n], vec![0f32; n]);
                for s in 0..n {
                    ty[s] = Self::lum_of(if TRIMS.contains(&slots[s].as_str()) { TRIM } else { PRIMARY });
                    g[s] = contrast(&yb[s], &ya[s]);
                    ym[s] = if yb[s].is_empty() { 0.05 } else { median(&mut yb[s].clone()).max(1e-4) };
                    qm[s] = if ya[s].is_empty() { 0.1 } else { median(&mut ya[s].clone()).max(1e-4) };
                }
                maps.push(CalMap { texture: tex, parts: slots, ym, qm, ty, g, width: w, height: h, mask: blur(&mask, wu, hu) });
            }
            std::fs::create_dir_all(&dir)?;
            let mut j = Vec::new();
            for m in &maps {
                cancel.check()?;
                std::fs::write(dir.join(format!("{}.mask", m.texture)), &m.mask)?;
                let floats = |v: &[f32]| Value::Array(v.iter().map(|x| float_json(*x)).collect());
                let mut o = Map::new();
                o.insert("tex".into(), m.texture.clone().into());
                o.insert("parts".into(), Value::Array(m.parts.iter().map(|p| Value::String(p.clone())).collect()));
                o.insert("w".into(), m.width.into());
                o.insert("h".into(), m.height.into());
                o.insert("ym".into(), floats(&m.ym));
                o.insert("qm".into(), floats(&m.qm));
                o.insert("ty".into(), floats(&m.ty));
                o.insert("g".into(), floats(&m.g));
                j.push(Value::Object(o));
            }
            cancel.check()?;
            std::fs::write(&index, json::write(&Value::Array(j), false, Escape::Default))?;
            self.ctx.log().write(&format!("character: calibration made, {} colour maps", maps.len()));
            Ok(maps)
        })();
        let _ = std::fs::remove_dir_all(&work);
        r
    }

    /// A colour's linear luminance (#rrggbb).
    pub fn lum_of(hex: &str) -> f32 {
        let h = hex.get(1..).unwrap_or("");
        let c: Vec<u8> = (0..h.len() / 2).filter_map(|i| u8::from_str_radix(h.get(2 * i..2 * i + 2)?, 16).ok()).collect();
        if c.len() < 3 {
            return 0.0;
        }
        0.2126 * lin(c[0]) + 0.7152 * lin(c[1]) + 0.0722 * lin(c[2])
    }

    // ---------------- the exact preview ----------------

    /// OOTRR's own recoloured colour maps for one age's colours (part, #rrggbb) (pictures of the colour maps it would write, at
    /// the size colors-preview gives them, carried onto the game's full-size map). Keys are the texture names as the model names
    /// them (OOTRR's renamed copy of the cloth tile is given under the tile's own name).
    pub fn preview(&self, game: &Path, colors: &[(String, String)], cancel: &Cancel) -> anyhow::Result<Vec<(String, Picture)>> {
        let mut maps: Vec<(String, Picture)> = Vec::new();
        if colors.is_empty() {
            return Ok(maps);
        }
        self.ctx.require(&self.home())?;
        let work = self.home().join("work").join(format!("pv-{}", short_id(8)));
        std::fs::create_dir_all(&work)?;
        let r = (|| -> anyhow::Result<()> {
            let romfs = romfs(game)?;
            let mut args: Vec<std::ffi::OsString> =
                vec!["colors-preview".into(), romfs.clone().into(), work.clone().into(), "custom".into(), "triforce".into()];
            args.extend(colors.iter().map(|(k, v)| format!("{k}={v}").into()));
            let run = self.tool.run(&args, None, cancel)?;
            let src: Arc<dyn IGameSource> = Arc::new(FolderSource::new(&romfs)?);
            let zs = Zs::new(src.clone());
            for (tex, _) in preview_lines(&run.out) {
                let after = work.join(format!("{tex}_after.png"));
                let before = work.join(format!("{tex}_before.png"));
                if !after.is_file() || !before.is_file() {
                    continue;
                }
                let a = tf_gamefiles::png::decode(&std::fs::read(&after)?)?;
                let b = tf_gamefiles::png::decode(&std::fs::read(&before)?)?;
                let name = Self::model_name(&tex).to_string();
                // (colors-preview's pictures are small: the change they show is carried onto the game's own full-size map)
                let full = tf_gamefiles::link_scene::texture(src.as_ref(), &zs, &name, tf_gamefiles::link_scene::MAX_TEXTURE)?;
                let pic = match full {
                    Some(f) if a.0 == b.0 && a.1 == b.1 => carry(&f, &b, &a),
                    _ => a,
                };
                match maps.iter_mut().find(|(k, _)| *k == name) {
                    Some((_, v)) => *v = pic,
                    None => maps.push((name, pic)),
                }
                cancel.check()?;
            }
            Ok(())
        })();
        let _ = std::fs::remove_dir_all(&work);
        r.map(|_| maps)
    }

    /// OOTRR's renamed copies under the name the game's models give them.
    pub fn model_name(tex: &str) -> &str {
        match tex {
            "Angin_Tile_L_Alb" => "Angin_Tile_A_Alb",
            EYE_COPY => EYE_IRIS,
            _ => tex,
        }
    }

    // ---------------- apply: the mod ----------------

    /// The seed every colour build uses: the randomizer's defaults, made once (only the colours are taken from the build; the
    /// seed's own files are thrown away).
    fn seed(&self, cancel: &Cancel) -> anyhow::Result<PathBuf> {
        let seed = self.home().join(format!("colors-{}.ootrr", self.tool().version()));
        if seed.is_file() {
            return Ok(seed);
        }
        let settings = self.home().join("colors-settings.json");
        std::fs::write(&settings, "{}")?;
        let args = ["generate".as_ref(), settings.as_os_str(), "TRIFORCECOLORS".as_ref(), seed.as_os_str()];
        self.tool.run::<&std::ffi::OsStr>(&args, None, cancel)?;
        if !seed.is_file() {
            return Err(OotrrError::new("The randomizer made no seed for the colours.").into());
        }
        Ok(seed)
    }

    /// Writes the mod for these colours (or takes it away when there are none) and returns the folder. progress: a line for the
    /// page.
    pub fn apply(&self, game: &Path, choice: &Choice, progress: Option<&dyn Fn(&str)>, cancel: &Cancel) -> anyhow::Result<Option<PathBuf>> {
        let say = |l: &str| {
            if let Some(p) = progress {
                p(l);
            }
        };
        // (the C# reads the hero's colours with Of, which adds an empty map for an age that had none: the marker keeps them)
        let mut choice = choice.clone();
        let mods_dir = mods::folder_of(game);
        self.ctx.require(&mods_dir)?;
        if (self.mods.game_runs)(game) {
            return Err(OotrrError::new("Close the game first: it reads its files when it starts.").into());
        }
        let linkle_mod = linkle::find(&self.mods, game);
        let is_linkle = choice.hero == "linkle";
        if is_linkle && linkle_mod.is_none() {
            return Err(OotrrError::new("Get Linkle first: she is a mod from GameBanana, downloaded on the Character page.").into());
        }
        if choice.empty() {
            self.remove(game)?;
            self.set_linkle(game, linkle_mod.as_ref(), false)?;
            return Ok(None);
        }
        // (what the colour tool dyes: all of Link's colours; for Linkle only adult hair, the game's own texture she wears)
        let mut ootrr: Vec<(&str, Vec<(String, String)>)> = Vec::new();
        for a in ["child", "adult"] {
            let of: Vec<(String, String)> = choice.of(a).iter().map(|(k, v)| (k.to_string(), v.clone())).collect();
            let d = if is_linkle {
                match of.iter().find(|(k, _)| k == "hair") {
                    Some((_, hh)) if a == "adult" => vec![("hair".to_string(), hh.clone())],
                    _ => Vec::new(),
                }
            } else {
                of
            };
            ootrr.push((a, d));
        }
        let any = ootrr.iter().any(|(_, d)| !d.is_empty());
        if any && !self.tool.have() {
            return Err(OotrrError::new("The colour tool is not installed yet.").into());
        }
        let romfs = romfs(game)?;
        std::fs::create_dir_all(self.home())?;
        let seed = if any { self.seed(cancel)? } else { PathBuf::new() };
        let work = self.home().join("work").join(format!("apply-{}", short_id(8)));
        std::fs::create_dir_all(&work)?;
        let staging = mods_dir.join(format!(".colors-{}", short_id(8)));
        let r = (|| -> anyhow::Result<Option<PathBuf>> {
            say("Dyeing the cloth");
            let ages: Vec<&str> = ootrr.iter().filter(|(_, d)| !d.is_empty()).map(|(a, _)| *a).collect();
            // ((Triforce, 12-05) each age's build in a folder of its own: OOTRR 0.9 merges the other mods it finds beside the one
            // it builds into it, and the other age's build, written at the same time, is not one to merge)
            for age in &ages {
                std::fs::create_dir_all(work.join(age))?;
            }
            let runs: Vec<anyhow::Result<()>> = std::thread::scope(|s| {
                let handles: Vec<_> = ages
                    .iter()
                    .map(|age| {
                        let colors = &ootrr.iter().find(|(a, _)| a == age).expect("an age").1;
                        let mut args: Vec<std::ffi::OsString> = vec![
                            "build".into(),
                            seed.clone().into(),
                            romfs.clone().into(),
                            work.join(age).into(),
                            (*age).into(),
                            "--host".into(),
                            "nx2navi".into(),
                            "--colors".into(),
                            "custom".into(),
                            "--no-title-logo".into(),
                        ];
                        for (part, hex) in colors {
                            args.push("--color-part".into());
                            args.push(format!("{part}={hex}").into());
                        }
                        let tool = &self.tool;
                        s.spawn(move || tool.run(&args, None, cancel).map(|_| ()))
                    })
                    .collect();
                handles.into_iter().map(|h| h.join().unwrap_or_else(|_| Err(anyhow::anyhow!("a colour build stopped")))).collect()
            });
            for r in runs {
                r?;
            }
            cancel.check()?;

            say("Putting the colours in place");
            let into = staging.join("romfs");
            std::fs::create_dir_all(into.join("Model"))?;
            std::fs::create_dir_all(into.join("Tex"))?;
            let src: Arc<dyn IGameSource> = Arc::new(FolderSource::new(&romfs)?);
            let zs = Zs::new(src.clone());
            for age in &ages {
                let built = work.join(age).join(age).join("romfs");
                let child = *age == "child";
                for f in files_ending(&built.join("Tex"), ".bntx.zs")? {
                    let file = paths::file_name(&f);
                    let name = &file[..file.len() - ".bntx.zs".len()];
                    if is_linkle {
                        if name == "Mt_Hairs_Player_Adult_Alb" {
                            std::fs::copy(&f, into.join("Tex").join(&file))?;
                        }
                        continue;
                    }
                    let mine = if name.contains("_Adult") {
                        !child
                    } else if name.contains("_Child") {
                        child
                    } else if child {
                        !src.exists(&format!("Tex/{name}.bntx.zs"))? || name.contains("_Dark_") || name.starts_with("Npc_Navi")
                    } else {
                        true
                    };
                    if !mine {
                        continue;
                    }
                    if child && name == CHILD_TILE {
                        // (young Link's own copy of the tile, under a name adult Link's models do not use)
                        let data = rename(&zs, &format!("Tex/{name}.bntx.zs"), std::fs::read(&f)?, CHILD_TILE, CHILD_TILE_MINE)?;
                        std::fs::write(into.join("Tex").join(format!("{CHILD_TILE_MINE}.bntx.zs")), data)?;
                        continue;
                    }
                    let to = into.join("Tex").join(&file);
                    if child && to.is_file() {
                        continue; // (a map both ages write in place: adult Link's wins)
                    }
                    std::fs::copy(&f, &to)?;
                }
                let model_dir = built.join("Model");
                if is_linkle || !model_dir.is_dir() {
                    continue;
                }
                for f in files_ending(&model_dir, ".bfres.zs")? {
                    let name = paths::file_name(&f);
                    let is_child = name.contains("_Child");
                    let both = name.starts_with("Npc_Navi"); // (Navi: either build's, adult Link's last)
                    if is_child != child && !both {
                        continue;
                    }
                    let mut data = std::fs::read(&f)?;
                    if child {
                        data = rename(&zs, &format!("Model/{name}"), data, CHILD_TILE, CHILD_TILE_MINE)?;
                    }
                    std::fs::write(into.join("Model").join(&name), data)?;
                }
            }
            if is_linkle {
                say("Dyeing Linkle's clothes");
                let her: Arc<dyn IGameSource> = Arc::new(linkle::source(linkle_mod.as_ref().expect("found above"), game)?);
                let hzs = Zs::new(her.clone());
                let mut written: Vec<LinklePiece> = Vec::new();
                for age in ["child", "adult"] {
                    let colors: Vec<(String, String)> = choice.of(age).iter().map(|(k, v)| (k.to_string(), v.clone())).collect();
                    let dyed = linkle::dye(her.as_ref(), &hzs, age, &colors)?;
                    for (tex, (write_name, bntx, _)) in dyed {
                        let packed = linkle::pack(&hzs, &format!("Tex/{write_name}.bntx.zs"), &bntx)?;
                        std::fs::write(into.join("Tex").join(format!("{write_name}.bntx.zs")), packed)?;
                        written.extend(
                            linkle::pieces()
                                .iter()
                                .filter(|((a, _), _)| *a == age)
                                .flat_map(|(_, v)| v.iter())
                                .filter(|p| p.copy.unwrap_or(p.texture) == tex)
                                .cloned(),
                        );
                    }
                    cancel.check()?;
                }
                for (model, data) in linkle::patch_models(her.as_ref(), &hzs, &written)? {
                    std::fs::write(into.join(model.replace('/', std::path::MAIN_SEPARATOR_STR)), data)?;
                }
            }
            if !any_file(&into) {
                // (Linkle in her own colours: nothing to write, she only goes on)
                self.remove(game)?;
                self.set_linkle(game, linkle_mod.as_ref(), is_linkle)?;
                return Ok(None);
            }
            let mut info = Map::new();
            info.insert("name".into(), if is_linkle { "Linkle's colors" } else { "Link's colors" }.into());
            info.insert("author".into(), "Triforce \u{b7} Character page".into());
            std::fs::write(staging.join("triforce_mod.json"), json::write(&Value::Object(info), true, Escape::Default))?;
            let mut marker = Map::new();
            marker.insert("colors".into(), Value::Object(choice.to_json()));
            marker.insert("ootrr".into(), self.tool().version().into());
            marker.insert("made".into(), round_trip_now().into());
            std::fs::write(staging.join(MARKER), json::write(&Value::Object(marker), true, Escape::Default))?;
            cancel.check()?;

            // (in place: the old ones go aside first, the new one moves in, the old ones go; one the player switched off stays off.
            // ((12-05) every colours' folder goes aside, the other hero's too: one is there at a time)
            let folder_name = folder_for(&choice.hero);
            let olds = Self::folders(game);
            let off = format!("-{folder_name}");
            let dest = olds.iter().find(|p| paths::file_name(p) == off).cloned().unwrap_or_else(|| mods_dir.join(folder_name));
            let mut asides: Vec<(PathBuf, PathBuf)> = Vec::new();
            let moved = (|| -> std::io::Result<()> {
                for p in &olds {
                    let a = mods_dir.join(format!(".colors-old-{}", short_id(8)));
                    std::fs::rename(p, &a)?;
                    asides.push((p.clone(), a));
                }
                std::fs::rename(&staging, &dest)
            })();
            if let Err(e) = moved {
                for (from, a) in &asides {
                    let _ = std::fs::rename(a, from);
                }
                return Err(e.into());
            }
            for (_, a) in &asides {
                if let Err(e) = std::fs::remove_dir_all(a) {
                    self.ctx.log().write(&format!("character: an old colours' folder stays: {e}"));
                }
            }
            self.ctx.log().write(&format!("character: colours applied in {}", dest.display()));
            self.set_linkle(game, linkle_mod.as_ref(), is_linkle)?;
            self.follow(game);
            Ok(Some(dest))
        })();
        if staging.is_dir() {
            let _ = std::fs::remove_dir_all(&staging);
        }
        let _ = std::fs::remove_dir_all(&work);
        r
    }

    /// Linkle's mod on (she is played) or off (Link is).
    fn set_linkle(&self, game: &Path, m: Option<&Mod>, on: bool) -> anyhow::Result<()> {
        let Some(m) = m else { return Ok(()) };
        if m.on == on {
            return Ok(());
        }
        self.mods.set_on(&mods::folder_of(game), m, on, None)?;
        self.ctx.log().write(&format!("character: Linkle {}", if on { "on" } else { "off" }));
        Ok(())
    }

    /// Takes the colours' mod away: the game has its own colours again. ((12-05) Every colours' folder, both heroes'.)
    pub fn remove(&self, game: &Path) -> anyhow::Result<()> {
        if (self.mods.game_runs)(game) {
            return Err(OotrrError::new("Close the game first: it reads its files when it starts.").into());
        }
        for path in Self::folders(game) {
            self.ctx.require(&path)?;
            std::fs::remove_dir_all(&path)?;
            self.ctx.log().write(&format!("character: colours taken away ({})", path.display()));
        }
        Ok(())
    }

    /// Takes away what a stopped apply left in the mods folder (.colors-*: never a folder the game reads).
    pub fn left_overs(&self, game: &Path) {
        let m = mods::folder_of(game);
        if !self.ctx.allowed(&m) || !m.is_dir() {
            return;
        }
        let Ok(list) = std::fs::read_dir(&m) else { return };
        for d in list.flatten() {
            let name = d.file_name().to_string_lossy().into_owned();
            let starts = if cfg!(windows) { paths::starts_with_ignore_case(&name, ".colors-") } else { name.starts_with(".colors-") };
            if d.file_type().is_ok_and(|t| t.is_dir()) && starts {
                let _ = std::fs::remove_dir_all(d.path());
            }
        }
    }
}

/// The game folder's romfs, when it has the folders the colours read.
fn romfs(game: &Path) -> anyhow::Result<PathBuf> {
    let romfs = game.join("romfs");
    if !ROMFS_NEEDS.iter().all(|d| romfs.join(d).is_dir()) {
        return Err(OotrrError::new("The game folder has no complete romfs folder. Build the game again first.").into());
    }
    Ok(romfs)
}

fn read_cal(dir: &Path, index: &Path) -> anyhow::Result<Vec<CalMap>> {
    let v: Value = serde_json::from_str(&paths::read_text(index)?)?;
    let mut list = Vec::new();
    let bad = || InvalidDataError("a calibration entry that cannot be read".into());
    for n in v.as_array().map(Vec::as_slice).unwrap_or(&[]) {
        let tex = n.get("tex").and_then(Value::as_str).ok_or_else(bad)?.to_string();
        if tex.chars().any(invalid_file_name_char) {
            continue;
        }
        let w = json::i64_of(n.get("w")).ok_or_else(bad)? as i32;
        let h = json::i64_of(n.get("h")).ok_or_else(bad)? as i32;
        let mask = std::fs::read(dir.join(format!("{tex}.mask")))?;
        if mask.len() as i64 != w as i64 * h as i64 * 4 {
            return Err(InvalidDataError("a mask of the wrong size".into()).into());
        }
        let f = |k: &str| -> anyhow::Result<Vec<f32>> {
            let a = n.get(k).and_then(Value::as_array).ok_or_else(bad)?;
            a.iter().map(|x| x.as_f64().map(|x| x as f32).ok_or_else(|| bad().into())).collect()
        };
        if !n.get("g").is_some_and(Value::is_array) {
            return Err(InvalidDataError("a calibration without the contrast (g)".into()).into());
        }
        let parts = n
            .get("parts")
            .and_then(Value::as_array)
            .ok_or_else(bad)?
            .iter()
            .map(|x| x.as_str().map(str::to_string).ok_or_else(bad))
            .collect::<Result<Vec<_>, _>>()?;
        list.push(CalMap { texture: tex, parts, ym: f("ym")?, qm: f("qm")?, ty: f("ty")?, g: f("g")?, width: w, height: h, mask });
    }
    Ok(list)
}

/// A mask softened by one texel, so the live tint has no hard stairs at its edges.
fn blur(m: &[u8], w: usize, h: usize) -> Vec<u8> {
    let mut o = vec![0u8; m.len()];
    for y in 0..h {
        for x in 0..w {
            for c in 0..4 {
                let (mut s, mut n) = (0u32, 0u32);
                for dy in -1i64..=1 {
                    for dx in -1i64..=1 {
                        let (xx, yy) = (x as i64 + dx, y as i64 + dy);
                        if xx < 0 || yy < 0 || xx >= w as i64 || yy >= h as i64 {
                            continue;
                        }
                        s += m[(yy as usize * w + xx as usize) * 4 + c] as u32;
                        n += 1;
                    }
                }
                o[(y * w + x) * 4 + c] = (s / n) as u8;
            }
        }
    }
    o
}

/// ((11-30)) The slope of log(after) on log(before) over a part's texels (least squares), in [0.7, 1.8]; 1 when too few texels or
/// no spread. Measured on young Link's belt: 1.15 for red, 0.98 for blue; his vest: 1.6.
pub fn contrast(before: &[f32], after: &[f32]) -> f32 {
    let (mut sx, mut sy, mut sxx, mut sxy, mut n) = (0f64, 0f64, 0f64, 0f64, 0usize);
    for (b, a) in before.iter().zip(after.iter()) {
        if *b < 1e-4 || *a < 1e-4 {
            continue;
        }
        let (x, y) = ((*b as f64).ln(), (*a as f64).ln());
        sx += x;
        sy += y;
        sxx += x * x;
        sxy += x * y;
        n += 1;
    }
    if n < 64 {
        return 1.0;
    }
    let n = n as f64;
    let vx = sxx - sx * sx / n;
    if vx < 1e-6 {
        return 1.0;
    }
    ((sxy - sx * sy / n) / vx).clamp(0.7, 1.8) as f32
}

/// ((Triforce, 12-05) OOTRR 0.9 split some parts off the ones the page has (the Kokiri Tunic's cloth weave and ropes, the Zora
/// Tunic's pattern and ropes, the Zora feather): a split part follows its parent's colour when it has none of its own, so a
/// preview line that names it is its parent's.
pub const SPLIT_OF: [(&str, &str); 5] =
    [("kokiri_cloth", "kokiri"), ("kokiri_ropes", "kokiri"), ("zora_pattern", "zora"), ("zora_ropes", "zora"), ("zora_feather", "feathers")];

/// colors-preview's lines: "Tex_Name: part #RRGGBB, part2 #RRGGBB, n of m blocks changed ...".
pub fn preview_lines(output: &str) -> Vec<(String, Vec<String>)> {
    let mut o = Vec::new();
    for raw in output.split('\n') {
        let l = raw.trim();
        let Some(colon) = l.find(": ") else { continue };
        if colon == 0 {
            continue;
        }
        let tex = &l[..colon];
        if tex.contains(' ') || tex.chars().any(invalid_file_name_char) {
            continue;
        }
        let mut parts: Vec<String> = Vec::new();
        for m in PREVIEW_PART.captures_iter(&l[colon + 2..]) {
            let p = SPLIT_OF.iter().find(|(k, _)| *k == &m[1]).map_or(&m[1], |(_, to)| to).to_string();
            if PARTS.iter().any(|x| x.id == p) && !parts.contains(&p) {
                parts.push(p);
            }
        }
        if !parts.is_empty() {
            o.push((tex.to_string(), parts));
        }
    }
    o
}

/// The full-size map with the change from before to after (two small pictures of it) carried over: each texel is scaled, channel
/// by channel in linear light, as the small pictures change at its place.
fn carry(full: &Picture, before: &Picture, after: &Picture) -> Picture {
    // ((11-30) E 0.012 -> 0.002: measured on young Link's belt at #FF0000, 0.012 made the red 11% darker than OOTRR's own picture
    // (0.220 against 0.246 linear at the median), 0.002 within 1%; the factor is held to 16 where a texel was near black)
    const E: f32 = 0.002;
    const MAX_GAIN: f32 = 16.0;
    let (w, h) = (full.0 as usize, full.1 as usize);
    let (sw, sh) = (before.0 as usize, before.1 as usize);
    let mut o = vec![0u8; w * h * 4];
    let to_lin = &*TO_LIN;
    let to_srgb = &*TO_SRGB;
    let row = |y: usize, out: &mut [u8]| {
        let fy = ((y as f32 + 0.5) * sh as f32 / h as f32 - 0.5).clamp(0.0, (sh - 1) as f32);
        let y0 = fy as usize;
        let y1 = (y0 + 1).min(sh - 1);
        let ty = fy - y0 as f32;
        for x in 0..w {
            let fx = ((x as f32 + 0.5) * sw as f32 / w as f32 - 0.5).clamp(0.0, (sw - 1) as f32);
            let x0 = fx as usize;
            let x1 = (x0 + 1).min(sw - 1);
            let tx = fx - x0 as f32;
            let i = (y * w + x) * 4;
            for c in 0..3 {
                let s = |p: &[u8], xx: usize, yy: usize| to_lin[p[(yy * sw + xx) * 4 + c] as usize];
                let bi = |p: &[u8]| {
                    (s(p, x0, y0) * (1.0 - tx) + s(p, x1, y0) * tx) * (1.0 - ty) + (s(p, x0, y1) * (1.0 - tx) + s(p, x1, y1) * tx) * ty
                };
                let v = to_lin[full.2[i + c] as usize] * ((bi(&after.2) + E) / (bi(&before.2) + E)).min(MAX_GAIN);
                out[x * 4 + c] = to_srgb[((v * 4095.0 + 0.5) as i32).clamp(0, 4095) as usize];
            }
            out[x * 4 + 3] = full.2[i + 3];
        }
    };
    if w > 0 && sw > 0 && sh > 0 {
        let threads = std::thread::available_parallelism().map(|n| n.get()).unwrap_or(1).min(h.max(1));
        let per = h.div_ceil(threads.max(1)).max(1);
        std::thread::scope(|s| {
            for (k, chunk) in o.chunks_mut(per * w * 4).enumerate() {
                let row = &row;
                s.spawn(move || {
                    for (j, r) in chunk.chunks_mut(w * 4).enumerate() {
                        row(k * per + j, r);
                    }
                });
            }
        });
    }
    (full.0, full.1, o)
}

/// A .zs file with one name changed to another of the same length (every place it is written), packed again with the game's
/// dictionary for that file.
fn rename(zs: &Zs, romfs_path: &str, packed: Vec<u8>, from: &str, to: &str) -> anyhow::Result<Vec<u8>> {
    if from.len() != to.len() {
        return Err(ArgumentError("names of different lengths".into()).into());
    }
    let mut data = zs.unpack_data(romfs_path, &packed)?;
    let n = tf_gamefiles::texture_recolor::replace_all(&mut data, from, to)?;
    if n == 0 {
        return Ok(packed);
    }
    linkle::pack(zs, romfs_path, &data)
}
