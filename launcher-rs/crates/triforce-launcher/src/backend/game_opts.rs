//! Settings > Display / Graphics / Performance / Audio / Controls / Gameplay / System: the game's own Options menu (tf_features game_options_schema, its
//! rows as the menu has them), read from and written to the game folder's triforce_options.ini the way the game merges it.
//! Refused while the game runs (it keeps its settings in memory and writes them back). (C#: App/Backend.GameOpts.cs)
use super::{h, Backend, Registry};
use crate::log;
use anyhow::Result;
use serde_json::{json, Value};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use tf_features::game_options::game_options_schema as schema;
use tf_features::game_options::{GameOptionKind, GameOptionTab, GameOptionsFile};
use tf_logic::game::Game;
use tf_logic::gpu::{gpus, GpuVendor};

// ((Triforce, 12-06) the game's tabs as its menu has them since then: Performance and Gameplay new; System is the game's
// language and Discord now, the game's own rules Gameplay's)
const GAME_TABS: [(GameOptionTab, &str, &str); 7] = [
    (GameOptionTab::Display, "display", "Display"),
    (GameOptionTab::Graphics, "graphics", "Graphics"),
    (GameOptionTab::Performance, "performance", "Performance"),
    (GameOptionTab::Audio, "audio", "Audio"),
    (GameOptionTab::Controls, "controls", "Controls"),
    (GameOptionTab::Gameplay, "gameplay", "Gameplay"),
    (GameOptionTab::System, "system", "System"),
];

const RUNNING: &str = "Close the game to change these: it keeps its own settings while it runs.";

#[derive(Default)]
pub(crate) struct State {
    gpus_hooked: AtomicBool,
    // ((Triforce, 11-26) one change of the options file at a time: two sliders' values sent together each read, changed and
    // wrote the file through one .new file, and one was lost or failed)
    gate: Mutex<()>,
}

fn lock<T>(m: &Mutex<T>) -> std::sync::MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

fn s<'a>(m: &'a Value, k: &str) -> Option<&'a str> {
    m.get(k).and_then(|v| v.as_str())
}

/// JsonNode.ToString(): a string as it is, anything else as its JSON; None for null or no such field.
fn node_text(v: Option<&Value>) -> Option<String> {
    match v {
        None | Some(Value::Null) => None,
        Some(Value::String(s)) => Some(s.clone()),
        Some(v) => Some(v.to_string()),
    }
}

/// int.TryParse (NumberStyles.Integer, the invariant culture): white space around (tab to CR, space), a sign, digits; it must
/// fit an int.
fn try_parse_int(text: Option<&str>) -> Option<i32> {
    text?.trim_matches(|c| matches!(c, '\t'..='\r' | ' ')).parse().ok()
}

pub(super) fn register(r: &mut Registry) {
    r.on("gopt.choose", |b, m| {
        let key = s(m, "key").unwrap_or("");
        let Some(f) = can_change_game(b)? else { return Ok(()) };
        let Some(row) = schema::by_key(key) else { return Ok(()) };
        let now = f.get(key)?;
        // ((Triforce, 12-06) the help says "Needs a restart." itself where the game's row takes one, as the game's menu has it;
        // from here every change is the next start's anyway (the page's note): no line of its own any more)
        let text = h(row.help);
        let mut choices = f.choices_of(key)?;
        if key == schema::UPSCALER_KEY {
            // (C#: Benchmark.KUpscaler, the same "dlss")
            // (as the game's menu offers them: DLSS (and DLAA, its Native) with an NVIDIA card and DLSS in the build; FSR 4 on AMD cards)
            let dlss = gpus::has_nvidia() && b.game_dir().is_some_and(|g| Game::new(&b.ctx).has_dlss(&g));
            let amd = gpus::list().iter().any(|x| x.vendor == GpuVendor::Amd);
            choices.retain(|c| c.value == now || ((!matches!(c.value, 1 | 2) || dlss) && (!matches!(c.value, 4 | 5) || amd)));
        }
        if key == schema::FRAME_GEN_KEY {
            // (NVIDIA DLSS as the method where DLSS frame generation can run, AMD's frame generation with an AMD card, as the
            // game's menu offers them: schema::fg_method_offered)
            let dlssg = gpus::has_nvidia() && b.game_dir().is_some_and(|g| Game::new(&b.ctx).has_dlss(&g));
            let amd = gpus::list().iter().any(|x| x.vendor == GpuVendor::Amd);
            choices.retain(|c| schema::fg_method_offered(c.value, now, dlssg, amd));
        }
        b.choice(
            row.name,
            Some(&text),
            "gopt.set",
            choices.into_iter().map(|c| (c.value.to_string(), c.label, None, c.value == now)),
            "Choose",
            Some(key),
        );
        Ok(())
    });
    r.on("gopt.set", |b, m| {
        let key = s(m, "ctx").or_else(|| s(m, "key")).unwrap_or("");
        let id = s(m, "id").map(str::to_string).or_else(|| node_text(m.get("value")));
        let Some(v) = try_parse_int(id.as_deref()) else { return Ok(()) };
        set_game_option(b, key, v)
    });
    r.on("gopt.value", |b, m| {
        let key = s(m, "key").unwrap_or("");
        if let Some(v) = try_parse_int(node_text(m.get("value")).as_deref()) {
            set_game_option(b, key, v)?;
        }
        Ok(())
    });
}

fn set_game_option(b: &Arc<Backend>, key: &str, v: i32) -> Result<()> {
    let _one = lock(&b.game_opts.gate);
    set_game_option_one(b, key, v)
}

fn set_game_option_one(b: &Arc<Backend>, key: &str, v: i32) -> Result<()> {
    let f = can_change_game(b)?;
    let (Some(mut f), Some(_)) = (f, schema::by_key(key)) else {
        b.refresh_settings_state();
        return Ok(());
    };
    f.set(key, v)?;
    f.save()?;
    let changes = f.changes();
    let with = if changes.len() > 1 {
        let others: Vec<String> = changes.iter().filter(|(k, _)| k != key).map(|(k, v)| format!("{k}={v}")).collect();
        format!(" (with {})", others.join(", "))
    } else {
        String::new()
    };
    log::write(&format!("game option {key}={}{with}", f.get(key)?));
    b.refresh_settings_state();
    Ok(())
}

/// The game's options may be written now: a built game, not running, and (a test run) the folder allowed. The file, read.
fn can_change_game(b: &Backend) -> Result<Option<GameOptionsFile>> {
    let Some(g) = b.game_dir() else { return Ok(None) };
    if Game::new(&b.ctx).is_running(&g) {
        b.toast(RUNNING, Some("error"));
        return Ok(None);
    }
    let path = g.join(schema::FILE_NAME);
    if !b.ctx.allowed_for_game(&path) {
        b.toast(&h(&b.ctx.test_only()), Some("error"));
        return Ok(None);
    }
    Ok(Some(GameOptionsFile::load(&g, main_screen())?))
}

impl Backend {
    /// The Settings page's game options: its tabs, each tab's sections and rows with their values now (null before the first
    /// build, or when the file cannot be read) (C#: GameOptsState).
    pub(crate) fn game_opts_state(&self) -> Value {
        let Some(g) = self.game_dir() else { return Value::Null };
        // ((Triforce) 11-19: the game's own order; options_version 8: Low latency by the card's maker)
        if !self.game_opts.gpus_hooked.swap(true, Ordering::SeqCst) {
            let ctx = self.ctx.clone();
            schema::use_game_gpus(move || Game::new(&ctx).current());
            schema::use_system_latency();
        }
        let f = match GameOptionsFile::load(&g, main_screen()) {
            Ok(f) => f,
            Err(e) => {
                log::write(&format!("game options: {e}"));
                return Value::Null;
            }
        };
        let running = Game::new(&self.ctx).is_running(&g);
        let mut tabs = Vec::new();
        let mut data = serde_json::Map::new();
        for (tab, id, name) in GAME_TABS {
            tabs.push(json!({"id": id, "name": name}));
            let mut sections: Vec<Value> = Vec::new();
            for r in schema::rows_of(tab) {
                let head = r.section.unwrap_or(name);
                if sections.last().and_then(|c| c["h"].as_str()) != Some(head) {
                    sections.push(json!({"h": head, "rows": []}));
                }
                let v = f.get(&r.key).unwrap_or_default();
                let row = json!({
                    "key": r.key, "label": r.name, "value": f.label(&r.key).unwrap_or_default(), "v": v,
                    "kind": if r.kind == GameOptionKind::Slider { "slider" } else { "choice" },
                    "lo": r.lo, "hi": r.hi, "step": r.step, "restart": r.restart, "help": r.help,
                });
                if let Some(Value::Array(rows)) = sections.last_mut().map(|c| &mut c["rows"]) {
                    rows.push(row);
                }
            }
            data.insert(id.to_string(), Value::Array(sections));
        }
        json!({
            "tabs": tabs, "data": data, "locked": running,
            "note": if running { RUNNING } else { "The same settings as the game's own menu. They take effect the next time you play." },
        })
    }
}

/// The main monitor's size in pixels (Windows only: elsewhere the game knows its screen).
fn main_screen() -> Option<(i32, i32)> {
    #[cfg(windows)]
    {
        use windows_sys::Win32::UI::WindowsAndMessaging::{GetSystemMetrics, SM_CXSCREEN, SM_CYSCREEN};
        // SAFETY: GetSystemMetrics takes an index and reads nothing of ours.
        let (w, h) = unsafe { (GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)) };
        Some((w, h))
    }
    #[cfg(not(windows))]
    {
        None
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn numbers_are_read_as_int_try_parse_reads_them() {
        assert_eq!(try_parse_int(Some("5")), Some(5));
        assert_eq!(try_parse_int(Some(" -12 ")), Some(-12));
        assert_eq!(try_parse_int(Some("+7")), Some(7));
        assert_eq!(try_parse_int(Some("0007")), Some(7));
        assert_eq!(try_parse_int(Some("2147483647")), Some(i32::MAX));
        assert_eq!(try_parse_int(Some("2147483648")), None, "past an int");
        assert_eq!(try_parse_int(Some("-2147483648")), Some(i32::MIN));
        assert_eq!(try_parse_int(Some("5.0")), None);
        assert_eq!(try_parse_int(Some("1e3")), None);
        assert_eq!(try_parse_int(Some("1 2")), None);
        assert_eq!(try_parse_int(Some("\t3\r\n")), Some(3));
        assert_eq!(try_parse_int(Some("")), None);
        assert_eq!(try_parse_int(Some("-")), None);
        assert_eq!(try_parse_int(None), None);
    }

    #[test]
    fn a_node_reads_as_its_text() {
        assert_eq!(node_text(Some(&json!("12"))), Some("12".to_string()));
        assert_eq!(node_text(Some(&json!(12))), Some("12".to_string()));
        assert_eq!(node_text(Some(&json!(true))), Some("true".to_string()));
        assert_eq!(node_text(Some(&Value::Null)), None);
        assert_eq!(node_text(None), None);
    }

    #[test]
    fn the_tabs_are_the_menus() {
        let ids: Vec<&str> = GAME_TABS.iter().map(|t| t.1).collect();
        assert_eq!(ids, ["display", "graphics", "performance", "audio", "controls", "gameplay", "system"]);
        assert_eq!(GAME_TABS[6].2, "System");
    }
}
