//! Ports launcher/Logic/GameOptions/GameOptionRow.cs.
//! The game's in-game Options (gpu/vk/vk_menu.cpp, the Row table) as plain data for the launcher: one GameOptionRow per row the
//! game shows with a value, with its tab, section, name, key, range, default, help and the labels its value shows.
//! game_options_schema::all() lists them; GameOptionsFile reads and writes the file the way the game does. ((Triforce,
//! options_version 8) A merged row (HDR, Frame generation, Frame pacing, Low latency: gpu/vk/merged_rows.h) has no line of its
//! own: it is a view of two saved values, its parts, each kept under its own key as before.)
use super::game_options_schema as schema;

/// The Options screen's tabs, as the game's header shows them (Performance and Gameplay since 12-06). (The game's Debug tab is not ported: its rows' keys are kept
/// in the file as they are, game_options_schema::KEPT_KEYS.)
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum GameOptionTab {
    /// Display.
    Display,
    /// Graphics.
    Graphics,
    /// Performance (12-06).
    Performance,
    /// Audio.
    Audio,
    /// Controls (with the Hold to toggle and Motion pages' rows and Button prompts).
    Controls,
    /// Gameplay (12-06).
    Gameplay,
    /// System.
    System,
}

/// Choice: a few values, each with a label (toggles and lists). Slider: a numeric range on steps (volume, nits, percent,
/// sensitivity), each value labelled by its unit (label).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum GameOptionKind {
    /// A few values, each with a label.
    Choice,
    /// A numeric range on steps.
    Slider,
}

/// One value of a row and the text the game's menu shows for it.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct GameOptionChoice {
    /// The saved value.
    pub value: i32,
    /// The menu's text for it.
    pub label: String,
}

/// The values of the other rows, for the labels that depend on them (the Render resolution's sizes follow the Upscaler and
/// the Output resolution; the Anti-aliasing row shows the upscaler's own while one draws; the Microphone shows the saved
/// device's name; the Output resolution's Screen and Custom show their sizes, and the Ultrawide row the shape of an Output
/// resolution that has its own). GameOptionsFile is one. (C#: IGameOptionValues)
pub trait GameOptionValues {
    /// A row's value as the game reads it (its default when the file has no line); 0 for a key no row has.
    fn get(&self, key: &str) -> i32;
    /// A line's value as the file has it, None when it has no such line.
    fn raw(&self, key: &str) -> Option<String>;
    /// The main monitor's size in pixels, for the Output resolution's Screen; None where it is not known.
    fn screen(&self) -> Option<(i32, i32)> {
        None
    }
    /// The Custom size the game's menu keeps aside (output_custom_size), which choosing Custom takes back; None where there
    /// is none.
    fn entered_custom_size(&self) -> Option<(i32, i32)> {
        None
    }
}

/// A row's labeller: its value and the other rows' values (None: all at their defaults).
pub type Format = fn(i32, Option<&dyn GameOptionValues>) -> String;

/// ((Triforce, options_version 8) A saved value that a merged row stands for (vk_menu.cpp's TAB_HIDDEN rows): its key in
/// triforce_options.ini, its range and default (vk_menu.h Options), and its own value's label (the hidden row's tx_*).
#[derive(Debug)]
pub struct GameOptionPart {
    /// Its key in triforce_options.ini.
    pub key: &'static str,
    /// The lowest value.
    pub lo: i32,
    /// The highest value.
    pub hi: i32,
    /// The game's default.
    pub default: i32,
    /// Its own value's label.
    pub label: fn(i32) -> String,
}

impl GameOptionPart {
    /// A value as the game reads it from the file: inside lo..hi.
    pub fn as_read(&self, value: i32) -> i32 {
        value.clamp(self.lo, self.hi)
    }
}

/// A merged row's rules (merged_rows.h): its value from its parts' (of), and its parts' from a new value of it and their
/// values now (split).
#[derive(Clone, Copy, Debug)]
pub struct GameOptionMerge {
    /// The row's value from its parts' values.
    pub of: fn(&[i32]) -> i32,
    /// The parts' values for a new value of the row, given their values now.
    pub split: fn(i32, &[i32]) -> Vec<i32>,
}

/// How a row's choices are listed.
#[derive(Clone, Debug)]
pub(crate) enum ChoiceList {
    /// A slider: none.
    None,
    /// These values, each with its label as the menu shows it knowing nothing of this PC.
    Values(Vec<i32>),
    /// The GPU device row: Auto, then the graphics cards game_options_schema::gpu_names() gives.
    Gpu,
    /// The Low latency row: its values for the card's maker (latency_vendor_of).
    Latency,
}

/// A row of the game's Options menu that has a value in triforce_options.ini (its own line, or its parts' lines).
#[derive(Debug)]
pub struct GameOptionRow {
    /// The tab it is on. The Motion page's rows and the Controls page's Button prompts are on Controls, in the sections
    /// "Motion" and "Controls" (the rows that open those pages).
    pub tab: GameOptionTab,
    /// The heading above it on its tab (the menu's MENU_HEADING rows), None where the tab has none.
    pub section: Option<&'static str>,
    /// The row's name, exactly as the menu shows it.
    pub name: &'static str,
    /// Its key in triforce_options.ini (vk_menu.cpp ini_key). A merged row has no line: its key here starts with '@' and is
    /// the launcher's alone (its values are its parts' keys).
    pub key: String,
    /// The lowest value.
    pub lo: i32,
    /// The highest value.
    pub hi: i32,
    /// The menu's step.
    pub step: i32,
    pub(crate) dflt: i32,
    /// Choice or Slider.
    pub kind: GameOptionKind,
    /// The help under the list while the row is selected, exactly the menu's.
    pub help: &'static str,
    /// Read once at the game's start: a change applies after a restart (the menu tags it "After restart").
    pub restart: bool,
    /// The table's preset_exempt flag. (Triforce, options_version 8) The Quality preset is gone and nothing reads it; the
    /// rows keep their shape, so the flag is kept as the table has it.
    pub preset_exempt: bool,
    /// A merged row's saved values, in merged_rows.h's order (None for a row with a line of its own).
    pub parts: Option<Vec<&'static GameOptionPart>>,
    /// A merged row's rules (None for a row with a line of its own).
    pub merge: Option<GameOptionMerge>,
    pub(crate) format: Format,
    pub(crate) choice_list: ChoiceList,
}

impl GameOptionRow {
    /// The game's default (vk_menu.h Options): the value when the file has no line for it. A merged row's: the view of its
    /// parts' defaults (Low latency's follows the card's maker).
    pub fn default(&self) -> i32 {
        match (&self.merge, &self.parts) {
            (Some(m), Some(parts)) => (m.of)(&parts.iter().map(|p| p.default).collect::<Vec<_>>()),
            _ => self.dflt,
        }
    }

    /// A merged row: a view of its parts, no line of its own.
    pub fn is_merged(&self) -> bool {
        self.merge.is_some()
    }

    /// The values a Choice row offers, in the menu's order, with their labels as the menu shows them where nothing is known of
    /// this PC (fps cap 6 "Monitor's rate", GPU device from game_options_schema::gpu_names()). Empty for a Slider.
    /// GameOptionsFile::choices_of has the ones that follow the file's other rows (the Upscaler, the Render resolution).
    pub fn choices(&self) -> Vec<GameOptionChoice> {
        match &self.choice_list {
            ChoiceList::None => Vec::new(),
            ChoiceList::Values(values) => values.iter().map(|&v| GameOptionChoice { value: v, label: (self.format)(v, None) }).collect(),
            ChoiceList::Gpu => {
                let mut list = vec![GameOptionChoice { value: 0, label: "Auto".into() }];
                for (i, n) in schema::gpu_names_now().into_iter().take(self.hi.max(0) as usize).enumerate() {
                    list.push(GameOptionChoice { value: i as i32 + 1, label: format!("{i}: {n}") });
                }
                list
            }
            ChoiceList::Latency => (0..=schema::latency_hi(schema::latency_now()))
                .map(|v| GameOptionChoice { value: v, label: (self.format)(v, None) })
                .collect(),
        }
    }

    /// The label of a value, as the menu shows it with the other rows at their defaults.
    pub fn label(&self, value: i32) -> String {
        (self.format)(value, None)
    }

    /// The label of a value with the other rows as values has them.
    pub fn label_in(&self, value: i32, values: Option<&dyn GameOptionValues>) -> String {
        (self.format)(value, values)
    }

    /// A value as the launcher may set it: inside lo..hi, on the row's steps from lo (the nearest, the larger on a tie). The
    /// Output resolution's values past its list are its first, as the game reads them.
    pub fn clamp(&self, value: i32) -> i32 {
        if self.key == schema::OUTPUT_RES_KEY {
            return if value >= self.lo && value <= self.hi { value } else { 0 };
        }
        let mut v = value.clamp(self.lo, self.hi);
        if self.step > 1 {
            let k = (v - self.lo + self.step / 2) / self.step;
            v = (self.lo + k * self.step).min(self.hi);
        }
        v
    }

    /// A value as the game reads it from the file (menu_init): inside lo..hi, not moved onto the steps (a hand-edited 125 stays
    /// 125), except the Rumble strength (the nearest 25) and the Output resolution (past its list: its first).
    pub fn as_read(&self, value: i32) -> i32 {
        if self.key == schema::OUTPUT_RES_KEY {
            return if value >= self.lo && value <= self.hi { value } else { 0 };
        }
        let mut v = value.clamp(self.lo, self.hi);
        if self.key == schema::RUMBLE_KEY {
            v = (v.clamp(0, 300) + 12) / 25 * 25;
        }
        v
    }
}
