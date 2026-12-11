//! Ports `launcher/Logic/LauncherColor.cs`: the launcher page's color scheme (Settings > Launcher > Color scheme): one color in
//! place of Triforce gold. The page draws it (ui/app.js, "settings: Color scheme") and sends {t:'cmd', c:'color',
//! hex:'#rrggbb'}; the launcher keeps it with its other settings (Settings::color) and sends it back as state.color at start
//! and when the Settings page asks for its list.

use std::sync::Mutex;

use serde_json::Value;

use crate::platform::settings::Settings;

/// Triforce gold, the look as it was: the page's GOLD, and what Reset to gold sends.
pub const DEFAULT: &str = "#e0b23e";

/// "#rrggbb" (six hex digits, either case) as "#rrggbb" in lower case; None for anything else (no "#", three digits, a name,
/// spaces around it, an alpha).
pub fn parse(s: Option<&str>) -> Option<String> {
    let s = s?;
    let b = s.as_bytes();
    if b.len() != 7 || b[0] != b'#' || !b[1..].iter().all(u8::is_ascii_hexdigit) {
        return None;
    }
    Some(s.to_ascii_lowercase())
}

/// The page's 'color' command: its "hex" when that is a JSON string parse takes, else None (no object, no hex, a number, an
/// array, an object, a bad string).
pub fn from_command(message: Option<&Value>) -> Option<String> {
    match message?.as_object()?.get("hex")? {
        Value::String(s) => parse(Some(s)),
        _ => None,
    }
}

/// The launcher's color while it runs: the last one the page sent, else the kept one (Settings::color). It is held here and
/// not only in the settings because a run that writes nothing (NoWrites, --snapshot) must still send back the color the
/// player chose, not the old kept one, and because the page's commands run on worker threads in any order: take is called as
/// each 'color' arrives, in the order the page sent it, so a 'settings.list' handled after it sends the new color, and keep
/// writes the newest choice whichever of its workers runs last.
pub struct LauncherColorChoice {
    settings: Settings,
    keeping: Mutex<()>,
    chosen: Mutex<Option<String>>,
}

impl LauncherColorChoice {
    /// The choice over these settings.
    pub fn new(settings: Settings) -> Self {
        Self { settings, keeping: Mutex::new(()), chosen: Mutex::new(None) }
    }

    fn chosen(&self) -> Option<String> {
        self.chosen.lock().map(|c| c.clone()).unwrap_or(None)
    }

    /// What state.color says: the page's last color, or the kept one before the page has sent any.
    pub fn current(&self) -> String {
        self.chosen().unwrap_or_else(|| self.settings.color())
    }

    /// The page's 'color' command, as it arrives: its color (from_command) becomes current; None when it is not a #rrggbb,
    /// and current stays.
    pub fn take(&self, message: Option<&Value>) -> Option<String> {
        let hex = from_command(message);
        if let Some(h) = &hex {
            if let Ok(mut c) = self.chosen.lock() {
                *c = Some(h.clone());
            }
        }
        hex
    }

    /// Writes current as Settings::color when the page has sent one and it differs (dropped under NoWrites).
    pub fn keep(&self) {
        let _g = self.keeping.lock();
        if let Some(hex) = self.chosen() {
            if hex != self.settings.color() {
                let _ = self.settings.set_color(&hex);
            }
        }
    }
}
