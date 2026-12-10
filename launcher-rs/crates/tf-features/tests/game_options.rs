//! launcher/LogicTests/Tests.GameOptions.cs and Tests.OutputMigration.cs: the Options rows against the game's own source
//! (gpu/vk, read only), their labels, and triforce_options.ini read and written as the game does. The checks on the owner's
//! own game folder (READ ONLY) are skipped where it is not there.

mod common;

use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex, MutexGuard};

use common::{from_latin1, new_game_folder, new_root};
use regex::Regex;
use tf_features::game_options::game_option_row::{GameOptionKind, GameOptionTab};
use tf_features::game_options::game_options_file::{self, GameOptionsFile};
use tf_features::game_options::game_options_schema::{self as schema, LatencyVendor};
use tf_logic::benchmark::{self, Benchmark, PlaceResult};

/// (READ ONLY: the owner's own game folder. Nothing here writes there; the checks that write work on a copy in a test root)
const REAL_GAME: &str = r"D:\src\triforce-game";

/// The schema's hooks (the GPU names, the low-latency vendor) are the process's: the checks here take turns.
static HOOKS: Mutex<()> = Mutex::new(());

fn hooks() -> MutexGuard<'static, ()> {
    HOOKS.lock().unwrap_or_else(|e| e.into_inner())
}

/// Puts a hook back when the check ends, failed or not (the C#'s finally).
struct Restore<F: FnMut()>(F);
impl<F: FnMut()> Drop for Restore<F> {
    fn drop(&mut self) {
        (self.0)()
    }
}

fn keep_hooks() -> Restore<impl FnMut()> {
    let gpus = schema::gpu_names();
    let vendor = schema::latency_vendor_of();
    Restore(move || {
        schema::set_gpu_names(gpus.clone());
        schema::set_latency_vendor_of(vendor.clone());
    })
}

fn text(p: &Path) -> String {
    String::from_utf8_lossy(&std::fs::read(p).unwrap_or_else(|e| panic!("{}: {e}", p.display()))).into_owned()
}

fn latin(p: &Path) -> String {
    from_latin1(&std::fs::read(p).unwrap_or_else(|e| panic!("{}: {e}", p.display())))
}

fn options(game: &Path) -> PathBuf {
    game.join(schema::FILE_NAME)
}

fn load(game: &Path) -> GameOptionsFile {
    GameOptionsFile::load(game, None).expect("loaded")
}

fn load_on(game: &Path, screen: (i32, i32)) -> GameOptionsFile {
    GameOptionsFile::load(game, Some(screen)).expect("loaded")
}

fn change(f: &GameOptionsFile, key: &str) -> Option<i32> {
    f.changes().into_iter().find(|(k, _)| k == key).map(|(_, v)| v)
}

// ---- output migration ----

#[test]
fn output_migration() {
    let _h = hooks();
    for (name, text0, output) in [
        ("launcher-profile", "handheld_profile=1\noptions_version=9\n", 7),
        ("stock-stale-profile", "output_res=1\nhandheld_profile=1\noptions_version=8\n", 1),
        ("stock-handheld", "output_res=7\noptions_version=8\n", 7),
        ("stock-wide", "output_res=4\nultrawide=2\noptions_version=8\n", 1),
        ("native-screen", "output_res=7\noutput_width=2560\noutput_height=1440\noptions_version=8\n", 8),
        ("native-wide", "output_res=4\nultrawide=2\noutput_width=2560\noutput_height=1440\noptions_version=8\n", 4),
        ("player", "output_res=8\noutput_width=3840\noutput_height=1600\noutput_custom_size=2560x1440\nultrawide=2\noptions_version=8\n", 9),
    ] {
        let folder = new_game_folder(&format!("migration-{name}"), text0);
        let mut file = load_on(&folder, (3840, 1600));
        assert_eq!(output, file.get("output_res").unwrap(), "{name} read");
        file.set("sharpness", 25).unwrap();
        file.save().unwrap();
        let again = load_on(&folder, (3840, 1600));
        assert_eq!(9, again.version(), "{name} version");
        assert_eq!(output, again.get("output_res").unwrap(), "{name} round trip");
        if name == "player" {
            assert_eq!(3840, again.get("output_width").unwrap(), "player active width");
            assert_eq!(1600, again.get("output_height").unwrap(), "player active height");
            assert!(text(again.path()).contains("output_custom_size=2560x1440"), "remembered pair retained");
        }
    }
    let hf = new_game_folder("migration-handheld", "output_res=7\nhandheld_profile=1\noptions_version=9\n");
    let mut handheld = load(&hf);
    handheld.set("output_res", 0).unwrap();
    handheld.save().unwrap();
    assert_eq!(0, load(handheld.path().parent().unwrap()).get("output_res").unwrap(), "leaving native handheld round trip");
    assert!(text(handheld.path()).contains("handheld_profile=0"), "old native profile follows the output row");
}

// ---- the schema against the game's source ----

/// gpu/vk of this source tree (the launcher's own repository), found from this crate's folder up.
fn menu_source() -> Option<PathBuf> {
    let mut d = Some(Path::new(env!("CARGO_MANIFEST_DIR")).to_path_buf());
    while let Some(dir) = d {
        if dir.join("gpu").join("vk").join("vk_menu.cpp").is_file() {
            return Some(dir.join("gpu").join("vk"));
        }
        d = dir.parent().map(Path::to_path_buf);
    }
    None
}

#[derive(Debug)]
struct MenuRow {
    tab: String,
    name: String,
    value: String,
    lo: String,
    hi: String,
    step: String,
    help: Option<String>,
    restart: bool,
    exempt: bool,
    heading: bool,
}

/// vk_menu.cpp's rows[] table, each entry's fields (comments out, adjacent string literals joined).
fn read_menu_table(cpp: &str) -> Vec<MenuRow> {
    let from = cpp.find("Row rows[] = {").expect("the table");
    let to = cpp.find("constexpr int kRowsEnd").expect("its end");
    let body = &cpp.as_bytes()[from..to];
    let mut sb: Vec<u8> = Vec::new();
    let mut in_str = false;
    let mut i = 0;
    while i < body.len() {
        let c = body[i];
        if in_str {
            sb.push(c);
            if c == b'\\' {
                i += 1;
                sb.push(body[i]);
                i += 1;
                continue;
            }
            if c == b'"' {
                in_str = false;
            }
            i += 1;
            continue;
        }
        if c == b'"' {
            in_str = true;
            sb.push(c);
            i += 1;
            continue;
        }
        if c == b'/' && i + 1 < body.len() && body[i + 1] == b'/' {
            while i < body.len() && body[i] != b'\n' {
                i += 1;
            }
            sb.push(b'\n');
            i += 1;
            continue;
        }
        sb.push(c);
        i += 1;
    }
    let body = String::from_utf8(sb).expect("UTF-8");
    // (the in-game UI merge, 11-20: section titles written as MENU_HEADING(tab, "title"), vk_menu.cpp's macro for a heading row:
    // expanded here as the compiler does, so the sections are read again)
    let heading = Regex::new(r#"MENU_HEADING\((TAB_[A-Z]+),\s*("(?:[^"\\]|\\.)*")\)"#).unwrap();
    let body = heading.replace_all(&body, "{${1}, ${2}, nullptr, 0, 0, 0, nullptr, nullptr, nullptr, false, true, -1, true}").into_owned();
    let b = body.as_bytes();
    let lit = Regex::new(r#""((?:[^"\\]|\\.)*)""#).unwrap();
    let mut rows = Vec::new();
    for m in Regex::new(r"\{(TAB_[A-Z]+),").unwrap().captures_iter(&body) {
        let whole = m.get(0).unwrap();
        let mut k = whole.end();
        let mut depth = 1;
        let mut in_s = false;
        let mut fields: Vec<String> = Vec::new();
        let mut cur: Vec<u8> = Vec::new();
        while depth > 0 {
            let c = b[k];
            if in_s {
                cur.push(c);
                if c == b'\\' {
                    k += 1;
                    cur.push(b[k]);
                    k += 1;
                    continue;
                }
                if c == b'"' {
                    in_s = false;
                }
                k += 1;
                continue;
            }
            match c {
                b'"' => {
                    in_s = true;
                    cur.push(c);
                }
                b'{' => {
                    depth += 1;
                    cur.push(c);
                }
                b'}' => {
                    depth -= 1;
                    if depth > 0 {
                        cur.push(c);
                    }
                }
                b',' => {
                    fields.push(String::from_utf8(cur.clone()).unwrap().trim().to_string());
                    cur.clear();
                }
                _ => cur.push(c),
            }
            k += 1;
        }
        let last = String::from_utf8(cur).unwrap().trim().to_string();
        if !last.is_empty() {
            fields.push(last);
        }
        let lit_of = |i: usize| -> Option<String> {
            if i < fields.len() && fields[i].starts_with('"') {
                let s: String = lit.captures_iter(&fields[i]).map(|x| x[1].to_string()).collect();
                Some(s.replace("\\\"", "\"").replace("\\\\", "\\"))
            } else {
                None
            }
        };
        let f = |i: usize, d: &str| -> String { fields.get(i).cloned().unwrap_or_else(|| d.to_string()) };
        rows.push(MenuRow {
            tab: m[1].to_string(),
            name: lit_of(0).unwrap_or_else(|| fields[0].clone()),
            value: fields[1].clone(),
            lo: fields[2].clone(),
            hi: fields[3].clone(),
            step: fields[4].clone(),
            help: lit_of(6),
            restart: f(8, "false") == "true",
            exempt: f(9, "false") == "true",
            heading: f(11, "false") == "true",
        });
    }
    rows
}

/// vk_menu.h's Options defaults, by field.
fn read_option_defaults(h: &str) -> HashMap<String, i32> {
    let s = &h[h.find("struct Options {").expect("Options")..h.find("extern Options opts;").expect("opts")];
    let mut d = HashMap::new();
    let arr_re = Regex::new(r"^\s*int\s+(\w+)\[\d+\]\s*=\s*\{([^}]*)\}\s*;").unwrap();
    let int_re = Regex::new(r"^\s*int\s+(.*);").unwrap();
    for line in s.split('\n') {
        let code = line.split("//").next().unwrap_or("");
        // ((Triforce) 11-24) arrays, pad_speaker[12] = {0, ...}: each element by its index, and the name alone where every
        // element is the same (toggle[HOS_SW_ZL]: a symbol for an index)
        if let Some(arr) = arr_re.captures(code) {
            let vals: Vec<i32> = arr[2].split(',').map(|x| x.trim().parse().expect("a number")).collect();
            for (i, v) in vals.iter().enumerate() {
                d.insert(format!("{}[{i}]", &arr[1]), *v);
            }
            if vals.iter().all(|v| *v == vals[0]) {
                d.insert(format!("{}[]", &arr[1]), vals[0]);
            }
            continue;
        }
        let Some(m) = int_re.captures(code) else { continue };
        for part in m[1].split(',') {
            let kv: Vec<&str> = part.split('=').collect();
            d.insert(kv[0].trim().to_string(), kv[1].trim().parse().expect("a number"));
        }
    }
    d
}

#[test]
fn schema_matches_menu() {
    let _h = hooks();
    let dir = menu_source().expect("gpu/vk/vk_menu.cpp is found above the test program");
    let table = read_menu_table(&std::fs::read_to_string(dir.join("vk_menu.cpp")).unwrap());
    let defaults = read_option_defaults(&std::fs::read_to_string(dir.join("vk_menu.h")).unwrap());
    assert!(table.len() > 100, "the table read: {} entries", table.len());
    let symbols: HashMap<&str, i32> = [
        ("kLastOutput", 9),
        ("OUTPUT_MIN_W", 640),
        ("OUTPUT_MAX_W", 7680),
        ("OUTPUT_MIN_H", 360),
        ("OUTPUT_MAX_H", 2880),
        ("ur::kValues - 1", 6),
        ("ur::kUpscalers - 1", 9),
        ("ur::kModels - 1", 3),
        ("aa_rows::kValues - 1", 3),
        ("2 + kMaxMics", 18),
        ("HOS_PROMPT_N", 6),
        ("mr7::FGM_LAST", 4),
        ("mr7::FGX_AUTO", 1),
        ("mr7::FGX_MAX", 8),
        ("framegen_rows::kRowMax", 9),
        // ((Triforce) 11-22..25: N64 Classic, the FPS counter's levels, Frame generation by, FSR 4 model, ReShade, Menu language)
        ("n64_rules::FAITHFUL", 1),
        ("n64_rules::REMEMBERED", 2),
        ("n64_rules::kPresets - 1", 2),
        ("fps_levels::kMax", 6),
        ("framegen_rows::kByMax", 1),
        ("ur::kFsr4Models - 1", 1),
        ("reshade::last_builtin_preset", 26),
        ("i18n::lang_count()", 14),
    ]
    .into_iter()
    .collect();
    // (an array element by a symbol's index, toggle[HOS_SW_ZL]: the array's one value)
    let index = Regex::new(r"\[.*\]$").unwrap();
    let dflt = |field: &str| -> i32 {
        match defaults.get(field) {
            Some(v) => *v,
            None => *defaults.get(&*index.replace(field, "[]")).unwrap_or_else(|| panic!("no default for {field}")),
        }
    };
    let num = |s: &str, what: &str| -> i32 {
        s.parse::<i32>().ok().or_else(|| symbols.get(s).copied()).unwrap_or_else(|| panic!("{what}: a symbol the test does not know, {s}"))
    };
    let tabs: HashMap<&str, GameOptionTab> = [
        ("TAB_DISPLAY", GameOptionTab::Display),
        ("TAB_GRAPHICS", GameOptionTab::Graphics),
        ("TAB_AUDIO", GameOptionTab::Audio),
        ("TAB_CONTROLS", GameOptionTab::Controls),
        ("TAB_SYSTEM", GameOptionTab::System),
        ("TAB_MOTION", GameOptionTab::Controls),
        ("TAB_PAGE", GameOptionTab::Controls),
        // ((Triforce, 12-06) the Performance and Gameplay tabs, and the pages a tab's row opens: under that tab)
        ("TAB_PERFORMANCE", GameOptionTab::Performance),
        ("TAB_GAMEPLAY", GameOptionTab::Gameplay),
        ("TAB_TONE", GameOptionTab::Display),
        ("TAB_HUD", GameOptionTab::Display),
        ("TAB_PADAUDIO", GameOptionTab::Audio),
        ("TAB_TOGGLES", GameOptionTab::Controls),
    ]
    .into_iter()
    .collect();
    // ((Triforce, options_version 8) the saved values the merged rows stand for: the TAB_HIDDEN rows, each a part here, with the
    // hidden row's range and vk_menu.h's default; and the merged rows' own (&merged.*): their default the view of their parts'
    // defaults, by the schema's own rules)
    // ((Triforce) 11-24/25) the game's own state among them (auto_tune, auto_for, n64_classic_last): kept keys, no part
    let hidden: Vec<&MenuRow> = table
        .iter()
        .filter(|r| r.tab == "TAB_HIDDEN" && r.value != "nullptr")
        .filter(|r| schema::kept_key(&schema::ini_key(&r.name)).is_none())
        .collect();
    let mut part_defaults: HashMap<String, i32> = HashMap::new();
    for r in &hidden {
        let key = schema::ini_key(&r.name);
        let part = schema::part(&key).unwrap_or_else(|| panic!("the hidden row \"{}\" is a merged row's part, key {key}", r.name));
        assert_eq!(num(&r.lo, &r.name), part.lo, "{} (hidden): lo", r.name);
        assert_eq!(num(&r.hi, &r.name), part.hi, "{} (hidden): hi", r.name);
        assert_eq!(defaults[&r.value["&opts.".len()..]], part.default, "{} (hidden): default", r.name);
        assert_eq!(
            1,
            schema::all().iter().filter(|m| m.parts.as_ref().is_some_and(|ps| ps.iter().any(|p| p.key == key))).count(),
            "{} (hidden): the part of one merged row",
            r.name
        );
        part_defaults.insert(key, part.default);
    }
    let mut hk: Vec<String> = hidden.iter().map(|r| schema::ini_key(&r.name)).collect();
    hk.sort();
    let mut pk: Vec<&str> = schema::PARTS.iter().map(|p| p.key).collect();
    pk.sort();
    assert_eq!(hk.join(","), pk.join(","), "the parts are the hidden rows");
    // (+ 11-24: the Output device and the User preset file, the game's own lists of this PC's devices and files) (Game language:
    // language.txt's; Layout preset: KEPT_KEYS)
    let left = ["&opts.language", "&opts.pad_layout", "&output_pick", "&reshade_menu::user_pick"];
    let mut sections: HashMap<String, String> = HashMap::new();
    let mut names: Vec<String> = Vec::new();
    for r in &table {
        if r.heading {
            sections.insert(r.tab.clone(), r.name.clone());
            continue;
        }
        if r.value == "nullptr" || r.tab == "TAB_DEBUG" || r.tab == "TAB_HIDDEN" || left.contains(&r.value.as_str()) {
            continue;
        }
        let row = schema::by_name(&r.name).unwrap_or_else(|| panic!("the menu's row \"{}\" is in the schema", r.name));
        names.push(r.name.clone());
        assert_eq!(tabs[r.tab.as_str()], row.tab, "{}: tab", r.name);
        let section = match r.tab.as_str() {
            "TAB_MOTION" => Some("Motion".to_string()),
            "TAB_PAGE" => Some("Controls".to_string()),
            t => sections.get(t).cloned(),
        };
        assert_eq!(section.as_deref(), row.section, "{}: section", r.name);
        assert_eq!(num(&r.lo, &r.name), row.lo, "{}: lo", r.name);
        assert_eq!(num(&r.hi, &r.name), row.hi, "{}: hi", r.name);
        assert_eq!(num(&r.step, &r.name), row.step, "{}: step", r.name);
        assert_eq!(r.help.as_deref(), Some(row.help), "{}: help", r.name);
        assert_eq!(r.restart, row.restart, "{}: restart", r.name);
        assert_eq!(r.exempt, row.preset_exempt, "{}: preset exempt", r.name);
        if r.value.starts_with("&merged.") {
            assert!(row.is_merged(), "{}: a merged row", r.name);
            let of: Vec<i32> = row.parts.as_ref().unwrap().iter().map(|p| part_defaults[p.key]).collect();
            assert_eq!((row.merge.as_ref().unwrap().of)(&of), row.default(), "{}: default (its parts')", r.name);
        } else {
            assert!(!row.is_merged() && schema::ini_key(&r.name) == row.key, "{}: its own line, key {}", r.name, row.key);
            assert_eq!(dflt(&r.value["&opts.".len()..]), row.default(), "{}: default", r.name);
        }
    }
    assert_eq!(names.join("|"), schema::all().iter().map(|r| r.name).collect::<Vec<_>>().join("|"), "the rows, in the menu's order");
    // (the lines the game's save drops, merged_rows.h kDropped: kept keys, read once to move them)
    let mr = std::fs::read_to_string(dir.join("merged_rows.h")).unwrap();
    assert!(mr.contains("kVersion = 8;"), "merged rows retain stock version 8");
    let sizes = std::fs::read_to_string(dir.join("output_sizes.h")).unwrap();
    assert!(sizes.contains(&format!("#define OUTPUT_OPTIONS_VERSION {}", schema::CURRENT_VERSION)), "output_sizes.h owns CURRENT_VERSION");
    let dropped = Regex::new(r"kDropped\[\]\s*=\s*\{([^}]*)\}").unwrap().captures(&mr).map(|c| c[1].to_string()).unwrap_or_default();
    for d in Regex::new(r#""([^"]+)""#).unwrap().captures_iter(&dropped) {
        assert!(schema::kept_key(&d[1]).is_some() && schema::by_key(&d[1]).is_none(), "{}: dropped by the game, a kept key here", &d[1]);
    }
    // (the Debug tab's keys, and the Layout preset's, are the KEPT_KEYS: each with its reason)
    for r in table.iter().filter(|r| r.value != "nullptr" && !r.heading && (r.tab == "TAB_DEBUG" || r.value == "&opts.pad_layout")) {
        assert!(schema::kept_key(&schema::ini_key(&r.name)).is_some(), "{}'s key {} is a kept key", r.name, schema::ini_key(&r.name));
    }
}

// ---- keys and labels ----

fn l(key: &str, v: i32) -> String {
    schema::get(key).unwrap().label(v)
}

fn cs(key: &str) -> String {
    schema::get(key).unwrap().choices().iter().map(|c| format!("{}={}", c.value, c.label)).collect::<Vec<_>>().join("|")
}

fn choices(f: &GameOptionsFile, key: &str) -> String {
    f.choices_of(key).unwrap().iter().map(|c| format!("{}={}", c.value, c.label)).collect::<Vec<_>>().join("|")
}

#[test]
fn labels() {
    let _h = hooks();
    let _keep = keep_hooks();
    let all = schema::all();
    let mut keys: Vec<&str> = all.iter().map(|r| r.key.as_str()).collect();
    keys.sort();
    keys.dedup();
    assert_eq!(all.len(), keys.len(), "keys are unique");
    assert!(all.iter().all(|r| r.key.encode_utf16().count() <= 31 && !r.key.contains(' ')), "keys as ini_key makes them");
    assert_eq!("frame_rate_cap", schema::get("frame_rate_cap").unwrap().key, "renamed row keeps its key");
    assert_eq!("Frame rate cap", schema::get("frame_rate_cap").unwrap().name, "by key");
    // ((Triforce, options_version 8) the rows renamed into their groups keep their keys; a merged row has none of its own)
    assert_eq!("ultrawide", schema::by_name("Aspect ratio").unwrap().key, "Aspect ratio's key");
    assert_eq!("hdr_paper_white", schema::by_name("Paper white").unwrap().key, "Paper white's key");
    assert_eq!("renodx_bloom", schema::by_name("Bloom").unwrap().key, "Bloom's key");
    assert_eq!(schema::LATENCY_KEY, schema::by_name("Low latency").unwrap().key, "Low latency: a merged row");
    assert_eq!(
        "nvidia_reflex,amd_anti-lag_2",
        schema::by_name("Low latency").unwrap().parts.as_ref().unwrap().iter().map(|p| p.key).collect::<Vec<_>>().join(","),
        "its parts' keys"
    );
    assert!(schema::by_key("amd_anti-lag_2").is_none(), "a part is no row");
    assert!(schema::part("amd_anti-lag_2").is_some() && schema::is_value_key("amd_anti-lag_2"), "but a value");
    assert!(!schema::is_value_key(schema::HDR_KEY), "a merged row's own key is no line's");
    for gone in ["Quality preset", "Window scaling filter", "Reflex frame limit", "Handheld profile", "Stick dead zone", "Robust buffers"] {
        assert!(schema::by_name(gone).is_none(), "{gone}: no row (options_version 8)");
    }
    assert_eq!("tail_early", schema::ini_key("Start next frame early"), "Start next frame early's key");
    assert_eq!("export_save_for_a_bug_report", schema::ini_key("Export save for a bug report"), "a long name: 28 letters");
    assert_eq!("abcdefghijklmnopqrstuvwxyzabcde", schema::ini_key("ABCDEFGHIJKLMNOPQRSTUVWXYZABCDEFGH"), "cut at 31");
    assert!(schema::by_key("Fullscreen").is_none(), "keys are exact");
    assert!(schema::get("nope").is_err(), "an unknown key");

    for r in all {
        let mut texts: Vec<String> = vec![r.name.to_string(), r.help.to_string()];
        texts.extend(r.choices().into_iter().map(|c| c.label));
        texts.extend([r.label(r.lo), r.label(r.hi), r.label(r.default())]);
        for t in &texts {
            assert!(!t.to_lowercase().contains("hookshot"), "{}: no Hookshot in \"{t}\"", r.name);
        }
        assert!(r.help.encode_utf16().count() > 10, "{}: has its help", r.name);
        assert!(r.default() >= r.lo && r.default() <= r.hi, "{}: default in range", r.name);
        assert_eq!(r.default(), r.clamp(r.default()), "{}: default on its steps", r.name);
        let ch = r.choices();
        if r.kind == GameOptionKind::Choice {
            assert!(r.key == schema::GPU_KEY || ch.len() >= 2, "{}: choices", r.name);
            assert!(r.key == schema::GPU_KEY || ch.iter().any(|c| c.value == r.default()), "{}: its default is a choice", r.name);
            let mut labels: Vec<&str> = ch.iter().map(|c| c.label.as_str()).collect();
            labels.sort();
            labels.dedup();
            assert_eq!(ch.len(), labels.len(), "{}: labels differ", r.name);
        } else {
            assert_eq!(0, ch.len(), "{}: a slider has no choice list", r.name);
        }
    }
    // ((Triforce, 12-06) the menu's groups since its rework; a page's rows (Color & tone, HUD layout, the DualSense's, Hold to
    // toggle) under their page's own headings, in their tab)
    assert_eq!(
        "Screen,HDR,Tone mapping,Adjustments,HUD layout,Hearts and magic,Buttons,Minimap,Interface,Accessibility",
        schema::sections(GameOptionTab::Display).join(","),
        "Display's sections"
    );
    assert_eq!("Quality,Resolution,Detail,Looks,Advanced", schema::sections(GameOptionTab::Graphics).join(","), "Graphics' sections");
    assert_eq!("Frame rate,Frame generation", schema::sections(GameOptionTab::Performance).join(","), "Performance's sections");
    assert_eq!(
        "Controls,Buttons,Hold to toggle,Sticks & camera,Mouse & keyboard,Vibration,Motion",
        schema::sections(GameOptionTab::Controls).join(","),
        "Controls' sections"
    );
    assert_eq!(
        "Volume,Output,Microphone,Speaker & headphones,Where each sound plays",
        schema::sections(GameOptionTab::Audio).join(","),
        "Audio's sections"
    );
    // ((Triforce) amiibo: its Unlimited amiibo uses row; the Scan amiibo row before it opens a page, not a value)
    assert_eq!("Game,Achievements,amiibo", schema::sections(GameOptionTab::Gameplay).join(","), "Gameplay's sections (with rows)");
    assert_eq!("Language,Online", schema::sections(GameOptionTab::System).join(","), "System's sections (with rows)");

    assert_eq!("-3=30|-2=40|-1=45|0=60 (the console's)|1=90|2=120|3=144|4=165|5=240|6=Monitor's rate|7=Uncapped", cs("frame_rate_cap"), "fps cap");
    assert_eq!(
        "7=1536x864 (handheld)|3=1920x1080|0=2048x1152|1=2560x1440|2=3840x2160|4=5120x1440|6=5120x2160|5=5120x2880|8=Screen|9=Custom (2560x1440)",
        cs("output_res"),
        "output sizes, smallest first, then Screen and Custom"
    );
    assert_eq!("0=Game|1=NVIDIA DLSS|3=AMD FSR 3.1|4=AMD FSR 4", cs("dlss"), "upscalers: the engines, in the menu's order");
    assert_eq!("0=Auto (dynamic)|1=100% (2048x1152)|2=75% (1536x864)|3=67% (1366x768)|4=50% (1024x576)", cs("resolution"), "render resolution, the game's own");
    assert_eq!("0=Off|1=Default", cs("microphone"), "microphone without devices");
    assert_eq!("0=Game SMAA|1=Off|2=FXAA|3=SMAA Ultra", cs("anti-aliasing"), "anti-aliasing");
    assert_eq!("0=Off|1=Triforce|2=AMD FSR 3.1|3=AMD FSR|4=NVIDIA DLSS", cs(schema::FRAME_GEN_KEY), "frame generation's methods, DLSS among them");
    assert_eq!("1=Auto|2=2x|3=3x|4=4x|5=5x|6=6x|7=7x|8=8x", cs(schema::FRAME_GEN_MULT_KEY), "frame generation's multipliers");
    assert_eq!("0=Off|1=Expanded|2=Native|3=Native + RenoDX", cs(schema::HDR_KEY), "HDR, RenoDX merged in");
    assert_eq!("0=Off|1=Even|2=Steady, any rate|3=Steady, refresh steps", cs(schema::PACING_KEY), "frame pacing, steady merged in");
    assert_eq!("0=Auto|1=Switch|2=Xbox|3=PlayStation 4|4=PlayStation 5|5=Steam Deck|6=Keyboard & mouse", cs("button_prompts"), "prompts");
    assert_eq!(
        "0=Insert or F1|1=F1 only|2=Insert, F1 or Esc|3=Insert, F1 or touchpad|4=Insert, F1, Esc or touchpad",
        cs("menu_shortcut"),
        "menu shortcut"
    );
    // (Low latency by the card's maker: NVIDIA's Reflex where it is not known)
    schema::set_latency_vendor_of(None);
    assert_eq!("0=Off|1=On|2=On + Boost", cs(schema::LATENCY_KEY), "low latency, not known: Reflex's");
    assert_eq!(2, schema::get(schema::LATENCY_KEY).unwrap().default(), "Reflex's default On + Boost");
    schema::set_latency_vendor_of(Some(Arc::new(|| LatencyVendor::Amd)));
    assert_eq!("0=Off|1=On", cs(schema::LATENCY_KEY), "AMD: Anti-Lag 2's");
    assert_eq!(0, schema::get(schema::LATENCY_KEY).unwrap().default(), "Anti-Lag 2's default Off");
    schema::set_latency_vendor_of(Some(Arc::new(|| LatencyVendor::None)));
    assert_eq!("0=Off", cs(schema::LATENCY_KEY), "neither");
    schema::set_latency_vendor_of(None);
    assert_eq!("1.25", l("mouse_sensitivity", 125), "sensitivity");
    assert_eq!("0.51", l("walk_scale", 51), "walk scale");
    assert_eq!("10000 nits", l("hdr_peak_brightness", 10000), "nits");
    assert_eq!("Muted", l("master_volume", 0), "volume 0");
    assert_eq!("85%", l("master_volume", 85), "volume");
    assert_eq!("Off", l("menu_sounds", 0), "menu sounds 0");
    assert_eq!("Off", l("rumble_strength", 0), "rumble 0");
    assert_eq!("Default (24%)", l("left_stick_dead_zone", -1), "own dead zone's default");
    assert_eq!("0%", l("right_stick_dead_zone", 0), "own dead zone 0");
    assert_eq!("50", l("renodx_bloom", 50), "grade");
    assert_eq!("Normal", l("text_speed", 7), "past the row: its first");
    assert_eq!("16:9", l("ultrawide", 0), "ultrawide");
    assert_eq!("1536x864 (handheld)", l("output_res", 7), "the handheld profile is an Output resolution");
    assert_eq!("NVIDIA DLSS", l("dlss", 2), "DLAA reads as its engine");
    assert_eq!("AMD FSR 3.1", l("dlss", 6), "FSR 3.1's native AA too");
    assert_eq!("Native (100%)", l("resolution", schema::NATIVE_STEP), "the Render resolution's Native");
    assert_eq!("3440", l("output_width", 3440), "Custom's width, in pixels");

    // (the Output resolution is the picture's size, output_sizes.h: Screen and Custom show theirs as the game takes it, a size
    // that is not 16:9 has its own shape, which the Ultrawide row then shows with nothing to choose, and the Render resolution's
    // sizes are the picture's)
    let wg = new_game_folder("game-options-wide", "output_res=8\nultrawide=2\nresolution=2\noptions_version=9\n");
    let mut wide = load_on(&wg, (3840, 1600));
    assert_eq!("Screen (3840x1600)", wide.label("output_res").unwrap(), "Screen: the main monitor's size");
    assert_eq!("2.40:1 (3840x1600)", wide.label("ultrawide").unwrap(), "its own shape, not the row's 21:9");
    assert_eq!("2=2.40:1 (3840x1600)", choices(&wide, "ultrawide"), "nothing to choose there");
    assert_eq!("75% (2880x1200)", wide.label("resolution").unwrap(), "the 3D's size is the picture's share");
    assert!(wide.choices_of("output_res").unwrap().iter().any(|c| c.label == "Custom (2560x1440)"), "Custom before its rows are set");
    wide.set("output_res", 9).unwrap();
    wide.set("output_width", 3437).unwrap();
    assert_eq!(3440, wide.get("output_width").unwrap(), "the width on its steps of 8");
    wide.set("output_height", 1440).unwrap();
    assert_eq!("Custom (3440x1440)", wide.label("output_res").unwrap(), "Custom: its rows' size");
    assert_eq!("2.39:1 (3440x1440)", wide.label("ultrawide").unwrap(), "3440x1440 is not 64:27");
    wide.set("output_width", 7680).unwrap();
    wide.set("output_height", 2880).unwrap();
    assert_eq!("Custom (6248x2344)", wide.label("output_res").unwrap(), "more pixels than 5120x2880's: smaller, in its shape");
    wide.set("output_res", 4).unwrap();
    assert_eq!("32:9 (5120x1440)", wide.label("ultrawide").unwrap(), "5120x1440 is a 32:9 picture by itself");
    wide.set("output_res", 6).unwrap();
    assert_eq!("21:9 (5120x2160)", wide.label("ultrawide").unwrap(), "5120x2160 a 21:9 one");
    assert_eq!("75% (3840x1620)", wide.label("resolution").unwrap(), "of the whole 5120x2160");
    wide.set("output_res", 2).unwrap();
    assert_eq!("21:9", wide.label("ultrawide").unwrap(), "a 16:9 size: the row's shape");
    assert_eq!(5, wide.choices_of("ultrawide").unwrap().len(), "and its five choices (4:3 since N64 Classic)");
    assert_eq!("75% (3312x1398)", wide.label("resolution").unwrap(), "the row's 21:9 at the 4K output: kept to 3840x2160's pixels");
    wide.set("ultrawide", 0).unwrap();
    assert_eq!("75% (2880x1620)", wide.label("resolution").unwrap(), "the game's own picture");
    wide.set("output_res", 8).unwrap();
    wide.set("output_res", 7).unwrap();
    assert_eq!("16:9", wide.label("ultrawide").unwrap(), "the handheld profile runs the game's own output: the row's shape");
    // (output_custom_size: the Custom size the game's menu keeps while a screen's size is in the two rows. A kept key; a Custom
    // size written here is the entered one from now on and empties it, so the menu does not offer both; another Output
    // resolution chosen takes it back into the rows, as walking the menu's row does; any other change leaves it)
    assert!(schema::is_kept("output_custom_size"), "output_custom_size is a kept key");
    const SCREEN_CHOSEN: &str = "output_res=9\noutput_width=3840\noutput_height=1600\noutput_custom_size=3437x1440\noptions_version=9\n";
    let kept = new_game_folder("game-options-kept", SCREEN_CHOSEN);
    let mut kf = load(&kept);
    assert_eq!("", kf.unknown_keys().join(","), "no key nobody knows");
    assert_eq!(Some((3437, 1440)), kf.entered_custom_size(), "the entered size, as the menu reads it");
    kf.set("sharpness", 30).unwrap();
    kf.save().unwrap();
    assert!(text(&options(&kept)).contains("output_custom_size=3437x1440\n"), "another row: the line as it was");
    kf.set("output_width", 3440).unwrap();
    kf.set("output_height", 1440).unwrap();
    assert_eq!(None, kf.entered_custom_size(), "used up by a size written here");
    kf.save().unwrap();
    assert_eq!(
        "output_res=9\noutput_width=3440\noutput_height=1440\noutput_custom_size=\nsharpness=30\noptions_version=9\n",
        text(&options(&kept)),
        "a Custom size written by the launcher: the kept one emptied"
    );
    let left = new_game_folder("game-options-left", SCREEN_CHOSEN);
    let mut lf = load(&left);
    lf.set("output_res", 1).unwrap();
    assert_eq!(3437, lf.get("output_width").unwrap(), "leaving Custom: the entered size back in the rows");
    lf.save().unwrap();
    assert_eq!(
        "output_res=1\noutput_width=3437\noutput_height=1440\noutput_custom_size=\noptions_version=9\n",
        text(&options(&left)),
        "and the line emptied"
    );
    // (read under any Output resolution, as the menu does: under a fixed size with a screen's size in the rows, Custom is the
    // size kept aside, and choosing it, or another fixed size, takes it back into the rows)
    const FIXED_CHOSEN: &str = "output_res=1\noutput_width=3840\noutput_height=1600\noutput_custom_size=3437x1440\noptions_version=9\n";
    let ffg = new_game_folder("game-options-kept-fixed", FIXED_CHOSEN);
    let mut ff = load(&ffg);
    assert_eq!(Some((3437, 1440)), ff.entered_custom_size(), "read under a fixed size too");
    assert!(
        ff.choices_of("output_res").unwrap().iter().any(|c| c.value == 9 && c.label == "Custom (3440x1440)"),
        "Custom offered as the size it takes back, not the screen's in the rows"
    );
    ff.set("output_res", 9).unwrap();
    assert_eq!("Custom (3440x1440)", ff.label("output_res").unwrap(), "chosen: that size");
    assert_eq!(3437, ff.get("output_width").unwrap(), "as entered, in the rows");
    ff.save().unwrap();
    assert_eq!("output_res=9\noutput_width=3437\noutput_height=1440\noutput_custom_size=\noptions_version=9\n", text(ff.path()), "written, the line emptied");
    let f2g = new_game_folder("game-options-kept-fixed2", FIXED_CHOSEN);
    let mut f2 = load(&f2g);
    f2.set("output_res", 3).unwrap();
    f2.save().unwrap();
    assert_eq!(
        "output_res=3\noutput_width=3437\noutput_height=1440\noutput_custom_size=\noptions_version=9\n",
        text(f2.path()),
        "another fixed size: taken back as well"
    );
    let f3g = new_game_folder("game-options-kept-fixed3", FIXED_CHOSEN);
    let mut f3 = load(&f3g);
    f3.set("sharpness", 30).unwrap();
    f3.save().unwrap();
    assert!(text(f3.path()).contains("output_width=3840\noutput_height=1600\noutput_custom_size=3437x1440\n"), "any other row: all three as they were");
    let bad = new_game_folder("game-options-kept-bad", "output_res=9\noutput_custom_size=100x100\noptions_version=9\n");
    assert_eq!(None, load(&bad).entered_custom_size(), "nor a size the rows cannot hold");
    let none = new_game_folder("game-options-kept-none", "output_res=9\noutput_width=3840\noutput_height=1600\noptions_version=9\n");
    let mut nf8 = load(&none);
    nf8.set("output_width", 3440).unwrap();
    nf8.save().unwrap();
    assert!(!text(&options(&none)).contains("output_custom_size"), "no line where the file has none");

    // (a size keeps its shape: one past the rows' ends is made smaller in it, as the game reads the file's two numbers)
    let tg = new_game_folder("game-options-tall", "output_res=9\noutput_width=10000\noutput_height=5000\noptions_version=9\n");
    let tall = load(&tg);
    assert_eq!("Custom (5424x2712)", tall.label("output_res").unwrap(), "10000x5000 is 2:1 at 5120x2880's pixels");
    assert_eq!(5424, tall.get("output_width").unwrap(), "and the rows hold that size");
    assert_eq!("2.00:1 (5424x2712)", tall.label("ultrawide").unwrap(), "its shape kept");
    // (the pair is shown as the game takes it, so one side changed is written with the other as shown: 3840 beside the file's
    // 4320 would be 16:18 by the file, 5:4 for the game, where the launcher showed 3840x2880)
    let pair = new_game_folder("game-options-pair", "output_res=9\noutput_width=7680\noutput_height=4320\noptions_version=9\n");
    let mut pf = load(&pair);
    assert_eq!("Custom (5120x2880)", pf.label("output_res").unwrap(), "7680x4320 in the file: 5120x2880");
    assert_eq!(2880, pf.get("output_height").unwrap(), "the rows hold the size taken");
    pf.set("output_width", 3840).unwrap();
    assert_eq!("Custom (3840x2880)", pf.label("output_res").unwrap(), "the width changed, beside the height shown");
    pf.save().unwrap();
    assert_eq!("output_res=9\noutput_width=3840\noutput_height=2880\noptions_version=9\n", text(&options(&pair)), "both sides written: the size shown");
    assert_eq!("Custom (3840x2880)", load(&pair).label("output_res").unwrap(), "and read back as shown");
    let one = new_game_folder("game-options-one-side", "output_res=9\noutput_height=1600\noptions_version=9\n");
    let mut of1 = load(&one);
    of1.set("output_height", 1440).unwrap();
    of1.save().unwrap();
    assert_eq!(
        "output_res=9\noutput_height=1440\noutput_width=2560\noptions_version=9\n",
        text(&options(&one)),
        "a side the file has no line for: written too"
    );
    let g8k = new_game_folder("game-options-8k", "output_res=8\noptions_version=9\n");
    assert_eq!("Screen (5120x2880)", load_on(&g8k, (7680, 4320)).label("output_res").unwrap(), "a 7680x4320 screen: 16:9 still");
    let gns = new_game_folder("game-options-nosize", "output_res=9\noutput_width=0\noutput_height=-3\noptions_version=9\n");
    assert_eq!("Custom (2560x1440)", load(&gns).label("output_res").unwrap(), "a side that is not a size: its default");
    let gnsc = new_game_folder("game-options-noscreen", "output_res=8\noptions_version=9\n");
    assert_eq!("Screen", load(&gnsc).label("output_res").unwrap(), "Screen where the launcher does not know the monitor");
    let g1366 = new_game_folder("game-options-1366", "output_res=8\noptions_version=9\n");
    assert_eq!("Screen (1368x768)", load_on(&g1366, (1366, 768)).label("output_res").unwrap(), "a 16:9 screen: the game's frame at its height");

    // (the GPU device row: the names the launcher gives it)
    schema::set_gpu_names(None);
    assert_eq!("Auto", l("gpu_device", 0), "gpu 0");
    assert_eq!("1: Device 1", l("gpu_device", 2), "gpu without names");
    assert_eq!("0=Auto", cs("gpu_device"), "gpu choices without names");
    schema::set_gpu_names(Some(Arc::new(|| vec!["NVIDIA GeForce RTX 4070".to_string(), "AMD Radeon(TM) Graphics".to_string()])));
    assert_eq!("0=Auto|1=0: NVIDIA GeForce RTX 4070|2=1: AMD Radeon(TM) Graphics", cs("gpu_device"), "gpu choices");
    assert_eq!("0: NVIDIA GeForce RTX 4070", l("gpu_device", 1), "gpu 1");
    schema::use_system_gpus(); // (not asked here: the tests do not read this PC's adapters)
    assert!(schema::gpu_names().is_some(), "the hook is set");
    // ((Triforce) 11-19) the game's own order, from its triforce_gpus.txt: Windows lists the Intel first on that laptop, Vulkan
    // the NVIDIA, and the row's values are Vulkan's
    let g = new_root("gpulist");
    std::fs::write(g.join(schema::GPU_LIST_FILE), "1\tNVIDIA GeForce RTX 3050 6GB Laptop GPU\n2\tIntel(R) UHD Graphics 770\n").unwrap();
    let gp = g.path();
    schema::use_game_gpus(move || Some(gp.clone()));
    assert_eq!("0: NVIDIA GeForce RTX 3050 6GB Laptop GPU", l("gpu_device", 1), "the game's first card is the row's 1");
    assert_eq!("1: Intel(R) UHD Graphics 770", l("gpu_device", 2), "and its second the row's 2");
    std::fs::write(g.join(schema::GPU_LIST_FILE), "garbage\n3\tout of order\n").unwrap();
    let gp = g.path();
    schema::use_game_gpus(move || Some(gp.clone()));
    let _ = schema::gpu_names().expect("the hook")(); // (a file with nothing usable: Windows' list, no panic)
    // ((Triforce) 11-20) Save writes the card's name with its number (gpu_device_name: the game finds it by the name first), and
    // an empty one for Auto
    schema::set_gpu_names(Some(Arc::new(|| vec!["AMD Radeon(TM) 860M Graphics".to_string(), "NVIDIA GeForce RTX 5060 Laptop GPU".to_string()])));
    assert_eq!(Some("NVIDIA GeForce RTX 5060 Laptop GPU".to_string()), schema::gpu_name_of(2), "the name of the row's 2");
    assert_eq!(None, schema::gpu_name_of(0), "Auto has no name");
    let nf = new_root("gpuname");
    let mut opt = load(&nf);
    opt.set(schema::GPU_KEY, 2).unwrap();
    opt.save().unwrap();
    let t = text(&options(&nf));
    assert!(
        t.contains("gpu_device=2") && t.contains("gpu_device_name=NVIDIA GeForce RTX 5060 Laptop GPU"),
        "the number and the name saved: {}",
        t.replace('\n', " | ")
    );
    opt.set(schema::GPU_KEY, 0).unwrap();
    opt.save().unwrap();
    let t = text(&options(&nf));
    assert!(
        t.contains("gpu_device=0") && t.contains("gpu_device_name=\r\n") || t.contains("gpu_device_name=\n"),
        "Auto: the name emptied: {}",
        t.replace('\n', " | ")
    );
    // ((Triforce) 11-22) a number saved before 11-20 has no name: the row's card chosen again (the same value) writes it, where
    // nothing was written and the number alone decided; chosen again with its name there: nothing to write
    schema::set_gpu_names(Some(Arc::new(|| vec!["AMD Radeon(TM) Graphics".to_string(), "AMD Radeon RX 6600".to_string()])));
    let old = new_root("gpuold");
    std::fs::write(options(&old), "gpu_device=2\r\noptions_version=8\r\n").unwrap();
    let mut opt = load(&old);
    opt.set(schema::GPU_KEY, 2).unwrap();
    assert!(change(&opt, schema::GPU_KEY).is_some(), "the same card again without its name: a change");
    opt.save().unwrap();
    let t = text(&options(&old));
    assert!(
        t.contains("gpu_device=2\r\n") && t.contains("gpu_device_name=AMD Radeon RX 6600\r\n"),
        "the name written beside the old number: {}",
        t.replace("\r\n", " | ")
    );
    let mut opt = load(&old);
    opt.set(schema::GPU_KEY, 2).unwrap();
    assert_eq!(0, opt.changes().len(), "the same card again with its name: nothing to write");
    std::fs::write(options(&old), "gpu_device=2\r\ngpu_device_name=AMD Radeon(TM) Graphics\r\noptions_version=8\r\n").unwrap();
    let mut opt = load(&old);
    opt.set(schema::GPU_KEY, 2).unwrap();
    opt.save().unwrap();
    let t = text(&options(&old));
    assert!(
        t.contains("gpu_device_name=AMD Radeon RX 6600\r\n") && !t.contains("Radeon(TM)"),
        "another card's name beside the number: the row's card's: {}",
        t.replace("\r\n", " | ")
    );
    std::fs::write(options(&old), "gpu_device=0\r\noptions_version=8\r\n").unwrap();
    let mut opt = load(&old);
    opt.set(schema::GPU_KEY, 0).unwrap();
    assert_eq!(0, opt.changes().len(), "Auto again: nothing to write");
    // ((Triforce, 12-05) the Fullscreen screen row set here empties the screen name an earlier choice in the game left: the
    // game took the name first, so Automatic chosen in Setup still opened on that screen)
    let fs = new_root("fsname");
    std::fs::write(fs.path().join(schema::FILE_NAME), "fullscreen_screen=2\r\nfullscreen_screen_name=LG TV SSCR2 3840x2160\r\noptions_version=8\r\n").unwrap();
    let mut opt = load(&fs.path());
    opt.set("fullscreen_screen", 0).unwrap();
    opt.save().unwrap();
    let t = text(&fs.path().join(schema::FILE_NAME));
    assert!(
        t.contains("fullscreen_screen=0\r\n") && t.contains("fullscreen_screen_name=\r\n") && !t.contains("LG TV"),
        "Automatic set here: the old screen's name emptied: {}",
        t.replace("\r\n", " | ")
    );
}

// ---- the real file ----

#[test]
fn real_file() {
    let _h = hooks();
    let path = Path::new(REAL_GAME).join(schema::FILE_NAME);
    if !path.is_file() {
        eprintln!("skipped: the real options file is not here ({})", path.display());
        return;
    }
    let meta = std::fs::metadata(&path).unwrap();
    let (len, time) = (meta.len(), meta.modified().unwrap());
    let f = load(Path::new(REAL_GAME));
    // (the game writes 10 since 11-24, a version the launcher leaves as it is: CURRENT_VERSION)
    assert!(f.exists() && f.version() >= schema::CURRENT_VERSION, "read, version {}", f.version());
    // (every key is a row or a kept one: these, knowingly. options_version: the format; menu_size: the old Menu size row;
    // layout_preset: rebinds the pad_ lines in the game; the Debug tab's; pad_* and key_*: the Controls page's bindings)
    assert_eq!("", f.unknown_keys().join(","), "no key nobody knows");
    for (k, _) in f.other_lines().iter().filter(|(k, _)| !k.starts_with("pad_") && !k.starts_with("key_")) {
        assert!(schema::kept_key(k).is_some(), "{k} is a kept key");
    }
    assert!(f.other_lines().iter().any(|(k, _)| k.starts_with("key_")), "the bindings are other lines");
    let slider = Regex::new(r"^(-?\d+( nits|%| ms)?|\d\.\d\d|Off|Muted|Default \(24%\)|(TV|Controller) waits \d+ ms|100% \(the game's\))$").unwrap();
    for r in schema::all() {
        let v = f.get(&r.key).unwrap();
        let label = f.label(&r.key).unwrap();
        assert!(!label.is_empty() && !label.contains("Device"), "{}: label \"{label}\"", r.name);
        if r.kind == GameOptionKind::Choice {
            assert!(f.choices_of(&r.key).unwrap().iter().any(|c| c.value == v && c.label == label), "{}: {v} = \"{label}\" is one of its choices", r.name);
        } else {
            assert!(slider.is_match(&label), "{}: a slider's label \"{label}\"", r.name);
        }
        assert!(
            r.is_merged() || v == schema::NATIVE_STEP || f.raw(&r.key).is_none() || v == r.as_read(game_options_file::atoi(f.raw(&r.key).unwrap())),
            "{}: the file's value as the game reads it",
            r.name
        );
    }
    // (the merged rows' parts: each its line's value, in its range; the game writes every one)
    for p in schema::PARTS.iter() {
        assert!(f.raw(p.key).is_some(), "{}: the game wrote its line", p.key);
        assert_eq!(p.as_read(game_options_file::atoi(f.raw(p.key).unwrap())), f.get(p.key).unwrap(), "{}: as the game reads it", p.key);
    }
    let meta = std::fs::metadata(&path).unwrap();
    assert_eq!(len, meta.len(), "the real file is not written");
    assert_eq!(time, meta.modified().unwrap(), "the real file's time is the same");
    assert!(!Path::new(&format!("{}.new", path.display())).exists(), "nothing beside it");
}

/// The real file's lines as of 11-19 (version 7, CRLF), for the exact checks: the real one changes as he plays.
const OPTIONS_FIXTURE: &str = "fullscreen=0\r\noutput_res=1\r\ngpu_device=0\r\nultrawide=0\r\nultrawide_hud=0\r\nultrawide_menus=1\r\nframe_rate_cap=0\r\n\
fps_counter=1\r\nhdr=0\r\nhdr_paper_white=400\r\nhdr_peak_brightness=4000\r\nrenodx_midgray=2\r\nrenodx_color_space=2\r\nquality_preset=0\r\n\
resolution=1\r\ntexture_detail=1\r\ndlss=0\r\ndlss_model=1\r\nanti-aliasing=1\r\nsharpness=50\r\nupscaling=2\r\nframe_pacing=1\r\nnvidia_reflex=0\r\n\
robust_buffers=1\r\nmicrophone=1\r\nmouse_sensitivity=125\r\ncontroller_in_background=1\r\nlayout_preset=1\r\nbutton_prompts=2\r\ndebug_tools=0\r\n\
replay_helper_threads=0\r\ntail_early=1\r\noptions_version=9\r\nmenu_size=1\r\npad_a=0\r\nkey_a=69,0\r\nkey_cam_right=39,76\r\n";

#[test]
fn write() {
    let _h = hooks();
    // (a copy of the real file, in a test root; skipped where the owner's game folder is not there)
    let real = Path::new(REAL_GAME).join(schema::FILE_NAME);
    if real.is_file() {
        let root = new_root("game-options");
        let game = root.join("game");
        std::fs::create_dir_all(&game).unwrap();
        let path = options(&game);
        std::fs::copy(&real, &path).unwrap();
        let original = std::fs::read(&path).unwrap();
        let mut f = load(&game);
        f.save().unwrap();
        assert_eq!(std::fs::read(&path).unwrap(), original, "nothing changed: nothing written");
        let hdr = f.get("hdr").unwrap();
        f.set("hdr", hdr).unwrap();
        assert_eq!(0, f.changes().len(), "set to what it is: no change");
        f.save().unwrap();
        assert_eq!(std::fs::read(&path).unwrap(), original, "still the same bytes");
        // (one row changed: that line alone)
        let sens = if f.get("mouse_sensitivity").unwrap() == 200 { 300 } else { 200 };
        f.set("mouse_sensitivity", sens).unwrap();
        f.save().unwrap();
        let before_text = from_latin1(&original);
        let before: Vec<&str> = before_text.split("\r\n").collect();
        let after_text = latin(&path);
        let after: Vec<&str> = after_text.split("\r\n").collect();
        assert_eq!(before.len(), after.len(), "as many lines, CRLF kept");
        for i in 0..before.len() {
            let want = if before[i].starts_with("mouse_sensitivity=") { format!("mouse_sensitivity={sens}") } else { before[i].to_string() };
            assert_eq!(want, after[i], "line {i}");
        }
        assert_eq!(sens, load(&game).get("mouse_sensitivity").unwrap(), "read back");
        assert!(!Path::new(&format!("{}.new", path.display())).exists(), "no .new left");
    } else {
        eprintln!("the copy of the real options file skipped: {} is not here", real.display());
    }

    // (exact labels on the fixture)
    let fxg = new_game_folder("game-options-fixture", OPTIONS_FIXTURE);
    let mut fx = load(&fxg);
    let lb = |f: &GameOptionsFile, k: &str| f.label(k).unwrap();
    assert_eq!("2560x1440", lb(&fx, "output_res"), "output");
    assert_eq!("100% (2560x1440)", lb(&fx, "resolution"), "render resolution at 2560x1440");
    assert_eq!("1.25", lb(&fx, "mouse_sensitivity"), "mouse sensitivity 125");
    assert_eq!("4000 nits", lb(&fx, "hdr_peak_brightness"), "peak");
    assert_eq!("400 nits", lb(&fx, "hdr_paper_white"), "paper white");
    assert_eq!("Off", lb(&fx, "anti-aliasing"), "aa");
    assert_eq!("Xbox", lb(&fx, "button_prompts"), "prompts");
    assert_eq!("On", lb(&fx, "fps_counter"), "fps counter");
    assert_eq!("DCI-P3", lb(&fx, "renodx_color_space"), "colour space");
    assert_eq!("Eye adaptation", lb(&fx, "renodx_midgray"), "midgray");
    assert_eq!("Transformer 2 (M)", lb(&fx, "dlss_model"), "dlss model");
    assert_eq!("50%", lb(&fx, "sharpness"), "sharpness");
    assert_eq!("Default", lb(&fx, "microphone"), "microphone");
    assert_eq!("Full", lb(&fx, "texture_detail"), "texture detail");
    assert_eq!("Off", lb(&fx, schema::LATENCY_KEY), "low latency: reflex 0");
    assert_eq!("Even", lb(&fx, schema::PACING_KEY), "frame pacing on, no steady");
    assert_eq!("Off", lb(&fx, schema::HDR_KEY), "hdr 0");
    assert_eq!("Off", lb(&fx, schema::FRAME_GEN_KEY), "no frame generation");
    assert_eq!("Per frame", schema::get("game_speed").unwrap().label(0), "game speed 0");
    assert_eq!("Real time", lb(&fx, "game_speed"), "game speed: its default without a line");
    assert_eq!("80%", lb(&fx, "menu_sounds"), "menu sounds' default");
    assert_eq!("Middle", lb(&fx, "ultrawide_hud"), "wide HUD");
    assert_eq!("Centred, blurred sides", lb(&fx, "ultrawide_menus"), "wide menus");
    assert_eq!("Default (24%)", lb(&fx, "left_stick_dead_zone"), "a stick's own dead zone: its default");
    // (a v0.5.1 file, options_version 7: the rows that went are other lines, kept for the game to drop)
    assert_eq!(
        "quality_preset,upscaling,robust_buffers,layout_preset,debug_tools,replay_helper_threads,tail_early,options_version,menu_size,pad_a,key_a,key_cam_right",
        fx.other_lines().iter().map(|(k, _)| k.as_str()).collect::<Vec<_>>().join(","),
        "other lines in the file's order"
    );
    assert_eq!("", fx.unknown_keys().join(","), "each one known");
    assert_eq!("69,0", fx.other_lines().iter().find(|(k, _)| k == "key_a").unwrap().1, "a binding's value as it is");
    // ((Triforce, options_version 8) the Upscaler's engines and the Render resolution's Native (upscaler_rows.h step_engine): the
    // game's own at 100% is the 3D at full size, so DLSS from it is DLSS's native AA, DLAA)
    fx.set("dlss", 1).unwrap();
    assert_eq!(2, fx.get("dlss").unwrap(), "DLSS from the game's own at 100%: DLAA");
    assert_eq!("NVIDIA DLSS", lb(&fx, "dlss"), "shown as its engine");
    assert_eq!("Native (100%)", lb(&fx, "resolution"), "at Native");
    assert_eq!(schema::NATIVE_STEP, fx.get("resolution").unwrap(), "the row's Native step");
    assert_eq!("DLSS's own", lb(&fx, "anti-aliasing"), "aa with DLSS");
    let values = |f: &GameOptionsFile, k: &str| f.choices_of(k).unwrap().iter().map(|c| c.value.to_string()).collect::<Vec<_>>().join(",");
    assert_eq!("0,-1,3,5,4,6", values(&fx, "resolution"), "DLSS's steps, Native among them");
    assert_eq!("0,2,3,4", values(&fx, "dlss"), "the engines, DLSS by its saved value");
    fx.set("resolution", 3).unwrap();
    assert_eq!(1, fx.get("dlss").unwrap(), "a mode: DLSS again");
    assert_eq!("Quality (67%)", lb(&fx, "resolution"), "DLSS's Quality");
    fx.set("resolution", schema::NATIVE_STEP).unwrap();
    assert_eq!(2, fx.get("dlss").unwrap(), "Native: DLAA");
    assert_eq!(Some(3), change(&fx, "resolution"), "the saved resolution left as it was, for the other steps");
    fx.set("dlss", 3).unwrap();
    assert_eq!(6, fx.get("dlss").unwrap(), "FSR 3.1 from DLAA: FSR 3.1's native AA");
    assert_eq!("FSR's own", lb(&fx, "anti-aliasing"), "aa with FSR");
    fx.set("dlss", 0).unwrap();
    assert_eq!(0, fx.get("dlss").unwrap(), "the game's own from a native AA");
    assert_eq!("100% (2560x1440)", lb(&fx, "resolution"), "at 100%");
    fx.set("output_res", schema::HANDHELD_OUTPUT).unwrap();
    assert_eq!("100% (1536x864)", lb(&fx, "resolution"), "the handheld profile's size");
    fx.set("resolution", 4).unwrap();
    fx.set("dlss", 4).unwrap();
    assert_eq!(4, fx.get("dlss").unwrap(), "FSR 4 from 50%: the engine");
    assert_eq!("Performance (50%)", lb(&fx, "resolution"), "its mode");

    // (the merge: a line changed outside since load stays; the launcher's own change goes in; an unknown line stays in place)
    let m = new_game_folder("game-options-merge", OPTIONS_FIXTURE);
    let mp = options(&m);
    let mut a = load(&m);
    a.set("fullscreen", 1).unwrap();
    a.set("sharpness", 70).unwrap();
    let outside = latin(&mp).replace("hdr=0\r\n", "hdr=2\r\nzz_tool_line=5\r\n").replace("sharpness=50", "sharpness=20");
    std::fs::write(&mp, common::latin1(&outside)).unwrap();
    a.save().unwrap();
    let merged = latin(&mp);
    assert!(merged.contains("\r\nhdr=2\r\nzz_tool_line=5\r\n"), "the outside change and its new line kept in place");
    assert!(merged.starts_with("fullscreen=1\r\n"), "the launcher's change in its line");
    assert!(merged.contains("\r\nsharpness=70\r\n"), "a row changed on both sides: the launcher's (the later writer)");
    assert_eq!(
        outside.replace("fullscreen=0", "fullscreen=1").replace("sharpness=20", "sharpness=70").replace("options_version=7", "options_version=9"),
        merged,
        "every other line as the file had it (the version 7 file brought up to 8: nothing of it moves)"
    );
    assert_eq!(vec!["zz_tool_line".to_string()], a.unknown_keys(), "an unknown key, kept");
    assert_eq!(2, a.get("hdr").unwrap(), "this object holds the file as written");

    // (a row with no line goes in before options_version; duplicates all take the value)
    let d = new_game_folder("game-options-dup", "sharpness=10\nsharpness=20\n#note\noptions_version=9\nmenu_size=1\n");
    let mut df = load(&d);
    assert_eq!(20, df.get("sharpness").unwrap(), "the last line wins, as the game reads it");
    df.set("sharpness", 30).unwrap();
    df.set("vsync", 0).unwrap();
    df.save().unwrap();
    assert_eq!(
        "sharpness=30\nsharpness=30\n#note\nvsync=0\noptions_version=9\nmenu_size=1\n",
        text(&options(&d)),
        "LF kept, line added, comment kept"
    );

    // (a device's name in UTF-8: its bytes as they were, its label as text)
    let mic = "microphone_device=Mikrofon (\u{c4} USB)";
    let mic_bytes = format!("microphone=2\r\n{mic}\r\noptions_version=9\r\n").into_bytes();
    let mr = new_root("game-options-mic");
    let mg = mr.join("game");
    std::fs::create_dir_all(&mg).unwrap();
    std::fs::write(options(&mg), &mic_bytes).unwrap();
    let mut mf = load(&mg);
    assert_eq!("Mikrofon (\u{c4} USB)", mf.label("microphone").unwrap(), "the device's name");
    assert_eq!("0=Off|1=Default|2=Mikrofon (\u{c4} USB)", choices(&mf, "microphone"), "its choices");
    mf.set("fullscreen", 1).unwrap();
    mf.save().unwrap();
    let mic_after = std::fs::read(options(&mg)).unwrap();
    assert!(mic_after.windows(mic.len()).any(|w| w == mic.as_bytes()), "the name's UTF-8 bytes kept");

    // (atomic: the .new cannot be made, the file is as it was and the error is the caller's)
    let w = new_game_folder("game-options-atomic", OPTIONS_FIXTURE);
    let wp = options(&w);
    let new = PathBuf::from(format!("{}.new", wp.display()));
    std::fs::create_dir_all(&new).unwrap();
    let mut wf = load(&w);
    wf.set("vsync", 0).unwrap();
    assert!(wf.save().is_err(), "a failed write fails");
    assert_eq!(OPTIONS_FIXTURE, latin(&wp), "the old file whole");
    assert_eq!(1, wf.changes().len(), "the change is still to be saved");
    std::fs::remove_dir(&new).unwrap();
    wf.save().unwrap();
    assert_eq!(0, load(&w).get("vsync").unwrap(), "saved once it can be");
    assert!(!new.exists(), "nothing left beside it");
}

fn parts(f: &GameOptionsFile, key: &str) -> String {
    schema::get(key).unwrap().parts.as_ref().unwrap().iter().map(|p| format!("{}={}", p.key, f.get(p.key).unwrap())).collect::<Vec<_>>().join(",")
}

#[test]
fn set_rules() {
    let _h = hooks();
    let _keep = keep_hooks();
    let g = new_game_folder("game-options-set", OPTIONS_FIXTURE);
    let mut f = load(&g);
    assert_eq!(10000, f.set("hdr_peak_brightness", 12345).unwrap(), "past the end: the end");
    assert_eq!(130, f.set("mouse_sensitivity", 125).unwrap(), "onto the steps: the nearest, the larger on a tie");
    assert_eq!(50, f.set("rumble_strength", 60).unwrap(), "rumble on 25s");
    assert_eq!(0, f.set("output_res", 10).unwrap(), "an output past the list: the first");
    assert_eq!(7, f.set("output_res", 7).unwrap(), "the handheld profile's output");
    assert_eq!(-1, f.set("left_stick_dead_zone", -7).unwrap(), "a range below 0");
    assert_eq!(-3, f.set("frame_rate_cap", -3).unwrap(), "the cap's 30");

    // ((Triforce) 12-02) the methods offered: DLSS with an NVIDIA card and DLSS built, AMD's (FSR 4) with an AMD card; the saved one always
    let offered = |now: i32, dlssg: bool, amd: bool| {
        (schema::FG_OFF..=schema::FG_DLSS).filter(|&m| schema::fg_method_offered(m, now, dlssg, amd)).map(|m| m.to_string()).collect::<Vec<_>>().join(",")
    };
    assert_eq!("0,1,2,4", offered(schema::FG_TRIFORCE, true, false), "an NVIDIA card with DLSS: no AMD FSR");
    assert_eq!("0,1,2", offered(schema::FG_TRIFORCE, false, false), "an NVIDIA card without DLSS built");
    assert_eq!("0,1,2,3", offered(schema::FG_OFF, false, true), "an AMD card: AMD FSR, no DLSS");
    assert_eq!("0,1,2,3", offered(schema::FG_FSR4, false, false), "a saved AMD FSR stays on the list");
    assert_eq!("0,1,2,4", offered(schema::FG_DLSS, false, false), "a saved DLSS stays on the list");

    // ((Triforce, options_version 8) a merged row sets its parts (merged_rows.h *_set): one of a pair chosen, the other Off)
    // (the frame generation rows, one part each: the method set, the multiplier as it was; DLSS holds 2x to 4x)
    f.set(schema::FRAME_GEN_MULT_KEY, 3).unwrap();
    f.set(schema::FRAME_GEN_KEY, 4).unwrap();
    assert_eq!("frame_generation_method=4", parts(&f, schema::FRAME_GEN_KEY), "NVIDIA DLSS");
    assert_eq!("frame_generation_multiplier=3", parts(&f, schema::FRAME_GEN_MULT_KEY), "3x kept");
    f.set(schema::FRAME_GEN_KEY, 1).unwrap();
    assert_eq!("frame_generation_method=1", parts(&f, schema::FRAME_GEN_KEY), "Triforce");
    assert_eq!(4, f.set(schema::FRAME_GEN_KEY, 40).unwrap(), "past the end: DLSS");
    assert_eq!(4, f.set(schema::FRAME_GEN_MULT_KEY, 40).unwrap(), "past the end under DLSS: shows 4x");
    f.set(schema::FRAME_GEN_KEY, 1).unwrap();
    assert_eq!(8, f.get(schema::FRAME_GEN_MULT_KEY).unwrap(), "past the end: 8x (the file kept it through the DLSS stay)");
    f.set(schema::HDR_KEY, 3).unwrap();
    assert_eq!("hdr=2,renodx_hdr=1", parts(&f, schema::HDR_KEY), "Native + RenoDX");
    f.set(schema::HDR_KEY, 1).unwrap();
    assert_eq!("hdr=1,renodx_hdr=0", parts(&f, schema::HDR_KEY), "Expanded, RenoDX off");
    f.set(schema::PACING_KEY, 3).unwrap();
    assert_eq!("frame_pacing=1,steady_frame_rate=2", parts(&f, schema::PACING_KEY), "Steady, refresh steps: pacing on");
    f.set(schema::PACING_KEY, 0).unwrap();
    assert_eq!("frame_pacing=0,steady_frame_rate=0", parts(&f, schema::PACING_KEY), "Off");
    schema::set_latency_vendor_of(Some(Arc::new(|| LatencyVendor::Nvidia)));
    f.set(schema::LATENCY_KEY, 1).unwrap();
    assert_eq!("nvidia_reflex=1,amd_anti-lag_2=0", parts(&f, schema::LATENCY_KEY), "NVIDIA: Reflex On");
    schema::set_latency_vendor_of(Some(Arc::new(|| LatencyVendor::Amd)));
    assert_eq!(0, f.get(schema::LATENCY_KEY).unwrap(), "AMD: Anti-Lag 2's Off (Reflex's line is NVIDIA's)");
    assert_eq!(1, f.set(schema::LATENCY_KEY, 2).unwrap(), "AMD: On, its last");
    assert_eq!("nvidia_reflex=1,amd_anti-lag_2=1", parts(&f, schema::LATENCY_KEY), "Anti-Lag 2 on, Reflex as it was");
    schema::set_latency_vendor_of(Some(Arc::new(|| LatencyVendor::None)));
    f.set(schema::LATENCY_KEY, 1).unwrap();
    assert_eq!("nvidia_reflex=1,amd_anti-lag_2=1", parts(&f, schema::LATENCY_KEY), "neither: nothing changes");
    schema::set_latency_vendor_of(None);
    assert_eq!(2, f.set("steady_frame_rate", 5).unwrap(), "a part by its own key: in its range");
    assert_eq!(3, f.get(schema::PACING_KEY).unwrap(), "and the row shows it");
    // (a pair the old launcher could save both of: the row as the game shows it)
    let bg = new_game_folder(
        "game-options-both",
        "frame_generation=3\ndlss_frame_generation=1\nhdr=1\nrenodx_hdr=1\nframe_pacing=0\nsteady_frame_rate=1\noptions_version=8\n",
    );
    let both = load(&bg);
    assert_eq!("NVIDIA DLSS", both.label(schema::FRAME_GEN_KEY).unwrap(), "DLSS's frame generation over the renderer's");
    assert_eq!("2x", both.label(schema::FRAME_GEN_MULT_KEY).unwrap(), "DLSS 2x, converted");
    assert_eq!("Expanded", both.label(schema::HDR_KEY).unwrap(), "RenoDX only with Native");
    assert_eq!("Steady, any rate", both.label(schema::PACING_KEY).unwrap(), "steady over pacing off");

    // (the Upscaler: an engine; the Render resolution's Native goes with it, upscaler_rows.h step_engine)
    let ug = new_game_folder("game-options-up", OPTIONS_FIXTURE); // (dlss=0, resolution=1: 100%)
    let mut u = load(&ug);
    u.set("dlss", 3).unwrap();
    assert_eq!(6, u.get("dlss").unwrap(), "FSR 3.1 from 100%: its native AA");
    u.set("resolution", 4).unwrap();
    assert_eq!(3, u.get("dlss").unwrap(), "a mode: FSR 3.1");
    u.set("dlss", 1).unwrap();
    assert_eq!(1, u.get("dlss").unwrap(), "DLSS from 50%: DLSS");
    assert_eq!(4, u.get("resolution").unwrap(), "50% is DLSS's Performance");
    u.set("dlss", 0).unwrap();
    u.set("resolution", 2).unwrap();
    u.set("dlss", 3).unwrap();
    assert_eq!(3, u.get("resolution").unwrap(), "75% with FSR 3.1: 67%");
    u.set("dlss", 0).unwrap();
    u.set("resolution", schema::NATIVE_STEP).unwrap();
    assert_eq!(1, u.get("resolution").unwrap(), "the game's own at Native: 100%");
    assert_eq!(2, u.set("dlss", 2).unwrap(), "DLAA by its saved value: as it is");

    // (apply: each with set's rules)
    let ag = new_game_folder("game-options-apply", OPTIONS_FIXTURE);
    let mut b = load(&ag);
    let got = b.apply(&[(schema::FRAME_GEN_KEY, 2), ("steady_frame_rate", 2), ("sharpness", 30)]).unwrap();
    let got_of = |k: &str| got.iter().find(|(x, _)| x == k).map(|(_, v)| *v);
    assert_eq!(Some(2), got_of(schema::FRAME_GEN_KEY), "frame generation set");
    assert_eq!(Some(2), got_of("steady_frame_rate"), "a part by its key");
    assert_eq!(Some(30), got_of("sharpness"), "sharpness");
    let changes = b.changes().len();
    assert!(b.apply(&[("vsync", 0), ("descriptor_reuse", 0)]).is_err(), "a key that is no row");
    assert!(b.apply(&[("quality_preset", 3)]).is_err(), "the Quality preset is gone");
    assert_eq!(changes, b.changes().len(), "nothing set then");
    assert_eq!(1, b.get("vsync").unwrap(), "vsync untouched");
    b.save().unwrap();
    let back = load(b.path().parent().unwrap());
    assert_eq!(30, back.get("sharpness").unwrap(), "saved");
    assert_eq!(2, back.get("frame_generation_method").unwrap(), "saved");
    assert_eq!("Steady, refresh steps", back.label(schema::PACING_KEY).unwrap(), "saved");
    assert_eq!(0, back.changes().len(), "a fresh read has no changes");
}

#[test]
fn old_version() {
    let _h = hooks();
    // (options_version 5: Frame pacing's and Start next frame early's old off defaults, Ultrawide's 1 the monitor's shape)
    let g = new_game_folder("game-options-v5", "frame_pacing=0\r\nultrawide=1\r\nnvidia_reflex=0\r\nsharpness=20\r\noptions_version=5\r\npad_a=0\r\n");
    let mut f = load_on(&g, (2560, 1080));
    assert_eq!(5, f.version(), "version");
    assert_eq!(1, f.get("frame_pacing").unwrap(), "pacing on, as the game reads a file before 7");
    assert_eq!(2, f.get("ultrawide").unwrap(), "the monitor's shape at 2560x1080: 21:9");
    assert_eq!(0, f.get("nvidia_reflex").unwrap(), "Reflex as saved from 5 on");
    // (without the screen, as the launcher is off Windows: the row is the game's to read, which knows its screen and reads 21:9
    // on this one. Not shown as a guess; and a save keeps the file at its version with its old lines, where it wrote
    // ultrawide=0 and the current version, which the game then took as the player's 16:9)
    let blind = new_game_folder("game-options-v5-blind", "frame_pacing=0\r\nultrawide=1\r\noutput_res=4\r\nsharpness=20\r\noptions_version=5\r\n");
    let mut bf = load(&blind);
    assert_eq!(1, bf.get("ultrawide").unwrap(), "without the screen: the row as the file has it, for the game");
    assert_eq!(4, bf.get("output_res").unwrap(), "and the 5120x1440 that depends on it");
    assert_eq!(1, bf.get("frame_pacing").unwrap(), "the file's other old rules still read");
    bf.set("sharpness", 30).unwrap();
    bf.save().unwrap();
    assert_eq!(
        "frame_pacing=0\r\nultrawide=1\r\noutput_res=4\r\nsharpness=30\r\noptions_version=5\r\n",
        text(&options(&blind)),
        "saved at its version: nothing guessed, nothing migrated"
    );
    assert_eq!(5, load(&blind).version(), "still 5");
    // (the row set here is a choice among the current shapes: the file is brought up to date with it)
    bf.set("ultrawide", 2).unwrap();
    bf.save().unwrap();
    assert_eq!(
        "frame_pacing=1\r\nultrawide=2\r\noutput_res=4\r\nsharpness=30\r\noptions_version=9\r\n",
        text(&options(&blind)).replace("tail_early=1\r\n", ""),
        "the row chosen here: up to date, beside the 5120x1440 the launcher showed"
    );
    // (with the screen known nothing waits, as before; nor from version 6 on, where 1 is 16:10)
    let v6b = new_game_folder("game-options-v6-blind", "ultrawide=1\noptions_version=6\n");
    assert_eq!(1, load(&v6b).get("ultrawide").unwrap(), "from 6 on: 16:10");
    let v6g = new_game_folder("game-options-v6-save", "ultrawide=1\nsharpness=20\noptions_version=6\n");
    let mut v6 = load(&v6g);
    v6.set("sharpness", 30).unwrap();
    v6.save().unwrap();
    assert!(text(v6.path()).contains("options_version=9"), "a version 6 file is brought up to date without a screen");
    f.set("sharpness", 30).unwrap();
    f.save().unwrap();
    assert_eq!(
        "frame_pacing=1\r\nultrawide=2\r\nnvidia_reflex=0\r\nsharpness=30\r\noptions_version=9\r\npad_a=0\r\n",
        text(&options(&g)).replace("tail_early=1\r\n", ""),
        "brought up to 8 as the game would read it"
    );
    assert!(text(&options(&g)).contains("tail_early=1\r\noptions_version=9"), "the Debug tab's tail_early too, before the version");
    let mut again = load(&g);
    assert_eq!(9, again.version(), "now 8");
    again.set(schema::PACING_KEY, 0).unwrap();
    again.save().unwrap();
    assert_eq!(0, load(&g).get("frame_pacing").unwrap(), "and from 7 on the choice is read as it is");

    // ((Triforce, options_version 8) a v0.5.1 file (7, the old rows' lines in it): the handheld profile becomes the Output
    // resolution's 1536x864, the shared stick dead zone each stick's own that had none (merged_rows.h migrate)
    let h = new_game_folder(
        "game-options-v7",
        "output_res=1\nhandheld_profile=1\nstick_dead_zone=3\nright_stick_dead_zone=12\nquality_preset=4\nupscaling=2\noptions_version=7\n",
    );
    let mut hf = load(&h);
    assert_eq!(7, hf.get("output_res").unwrap(), "the handheld profile: the handheld output");
    assert_eq!("1536x864 (handheld)", hf.label("output_res").unwrap(), "its label");
    assert_eq!(15, hf.get("left_stick_dead_zone").unwrap(), "the shared 15% into the left stick's own");
    assert_eq!(12, hf.get("right_stick_dead_zone").unwrap(), "the right stick's own kept");
    assert_eq!("", hf.unknown_keys().join(","), "the old rows' lines: known");
    hf.set("vsync", 0).unwrap();
    hf.save().unwrap();
    assert_eq!(
        "output_res=7\nhandheld_profile=1\nstick_dead_zone=3\nright_stick_dead_zone=12\nquality_preset=4\nupscaling=2\nvsync=0\nleft_stick_dead_zone=15\noptions_version=9\n",
        text(&options(&h)),
        "brought up to 8: the moved values written, the old lines left for the game to drop"
    );
    let mut h8 = load(&h);
    h8.set("output_res", 1).unwrap();
    h8.save().unwrap();
    assert_eq!(1, load(&h).get("output_res").unwrap(), "from 8 on the old handheld_profile line moves nothing");
    // (a 436f9ac-based build's 7: none of those lines, nothing moves)
    let n7g = new_game_folder("game-options-n7", "output_res=3\nleft_stick_dead_zone=-1\noptions_version=7\n");
    let n7 = load(&n7g);
    assert_eq!(3, n7.get("output_res").unwrap(), "no handheld line: the output as it is");
    assert_eq!(-1, n7.get("left_stick_dead_zone").unwrap(), "no shared line: the default");
    // (options_version 7: 5120x1440 and 5120x2160 were the game's frame, and the Ultrawide row gave the picture's shape there
    // too. With the row on another shape than theirs: the 16:9 size of their height, the same picture; else as they are)
    let w7 = new_game_folder("game-options-v7", "output_res=4\r\nultrawide=2\r\nsharpness=20\r\noptions_version=7\r\n");
    let mut wf7 = load(&w7);
    assert_eq!(1, wf7.get("output_res").unwrap(), "5120x1440 with the row on 21:9: 2560x1440, whose 21:9 picture it was");
    assert_eq!("21:9", wf7.label("ultrawide").unwrap(), "and the row's shape still");
    wf7.set("sharpness", 30).unwrap();
    wf7.save().unwrap();
    assert_eq!(
        "output_res=1\r\nultrawide=2\r\nsharpness=30\r\noptions_version=9\r\n",
        text(&options(&w7)),
        "written as the game reads it, at 8"
    );
    let get_out = |name: &str, content: &str, screen: Option<(i32, i32)>| {
        let g = new_game_folder(name, content);
        GameOptionsFile::load(&g, screen).unwrap().get("output_res").unwrap()
    };
    assert_eq!(4, get_out("game-options-v7b", "output_res=4\nultrawide=3\noptions_version=7\n", None), "its own shape: as it is");
    assert_eq!(4, get_out("game-options-v7c", "output_res=4\nultrawide=0\noptions_version=7\n", None), "16:9 there: as it is, now its picture");
    assert_eq!(2, get_out("game-options-v7d", "output_res=6\nultrawide=3\noptions_version=7\n", None), "5120x2160 with 32:9: 3840x2160");
    assert_eq!(6, get_out("game-options-v7e", "output_res=6\nultrawide=2\noptions_version=7\n", None), "5120x2160 with its 21:9");
    assert_eq!(4, get_out("game-options-v8", "output_res=4\nultrawide=2\noptions_version=9\n", None), "from 8 on as chosen: the row is not read there");
    assert_eq!(
        4,
        get_out("game-options-v5b", "output_res=4\nultrawide=1\noptions_version=5\n", Some((5120, 1440))),
        "before 6 the row's 1 was the monitor's shape: 32:9 on a 5120x1440 one, 5120x1440's own"
    );

    // (no options_version line: Game speed real time; no resolution line but the old dynamic_resolution)
    let o = new_game_folder("game-options-v0", "game_speed=0\ndynamic_resolution=0\n");
    let of = load(&o);
    assert_eq!(1, of.get("game_speed").unwrap(), "the old default real time");
    assert_eq!(1, of.get("resolution").unwrap(), "dynamic_resolution 0: 100%");
    assert_eq!(2, of.get("nvidia_reflex").unwrap(), "Reflex On + Boost before 5");

    // (no file: the defaults; a save makes it with the changed values, in the menu's order, and the version)
    let nr = new_root("game-options-new");
    let n = nr.join("game");
    std::fs::create_dir_all(&n).unwrap();
    let mut nf = load(&n);
    assert!(!nf.exists(), "no file");
    assert_eq!(1, nf.get("vsync").unwrap(), "default");
    assert_eq!("Off", nf.label("fullscreen").unwrap(), "default label");
    assert_eq!("Even", nf.label(schema::PACING_KEY).unwrap(), "frame pacing's default");
    nf.save().unwrap();
    assert!(!nf.path().exists(), "nothing to write: no file made");
    nf.set("master_volume", 83).unwrap();
    nf.set("vsync", 0).unwrap();
    nf.set(schema::PACING_KEY, 3).unwrap();
    nf.save().unwrap();
    let nl = if cfg!(windows) { "\r\n" } else { "\n" };
    assert_eq!(
        format!("vsync=0{nl}steady_frame_rate=2{nl}master_volume=85{nl}options_version=9{nl}"),
        text(nf.path()),
        "a new file: the values in the menu's order (a merged row's parts at its place; frame_pacing at its default not written), then the version"
    );
    assert!(nf.exists(), "now there");
}

/// ((Triforce, PR 3) Frame generation is two rows, Method and Multiplier, saved as frame_generation_method and
/// frame_generation_multiplier (merged_rows.h fg_convert / fg_resolve / fg_mult_under); the old three keys are read and left.)
/// (C#: GameOptionsFrameGen, "game options: frame generation's two rows, conversion, benchmark key")
#[test]
fn frame_gen() {
    let _h = hooks();
    let _keep = keep_hooks();
    const M: &str = schema::FRAME_GEN_KEY;
    const X: &str = schema::FRAME_GEN_MULT_KEY;
    let cs_of = |f: &GameOptionsFile, key: &str| choices(f, key);
    let mut folders = Vec::new();
    let mut open = |name: &str, text: &str| {
        let g = new_game_folder(&format!("game-options-fg-{name}"), text);
        let f = load(&g);
        folders.push(g);
        f
    };
    let now = |f: &GameOptionsFile| (f.get(M).unwrap(), f.get(X).unwrap());

    // the rows: the game's names, order, values, fixed help
    let row_m = schema::get(M).unwrap();
    assert_eq!(
        "0=Off|1=Triforce|2=AMD FSR 3.1|3=AMD FSR|4=NVIDIA DLSS",
        row_m.choices().iter().map(|c| format!("{}={}", c.value, c.label)).collect::<Vec<_>>().join("|"),
        "method's choices"
    );
    assert_eq!("Frame generation", row_m.name, "method's name");
    assert_eq!("Frame generation multiplier", schema::get(X).unwrap().name, "multiplier's name");
    assert!(schema::all().iter().all(|r| r.name != "Frame generation by"), "no 'Frame generation by' row");
    assert!(!row_m.help.contains("HDR") && !row_m.help.to_lowercase().contains("restart"), "method's help is fixed");

    // the conversion table (tests/test_framegen_method.py): by missing is not 1
    for (name, lines, method, mult) in [
        ("nothing", "", 0, 1),
        ("fg 0", "frame_generation=0\n", 0, 1),
        ("fg 1", "frame_generation=1\n", 1, 1),
        ("fg 1 by 1", "frame_generation=1\nframe_generation_by=1\n", 2, 1),
        ("fg 5", "frame_generation=5\n", 1, 5),
        ("fg 8 by 1", "frame_generation=8\nframe_generation_by=1\n", 2, 8),
        ("fg 9", "frame_generation=9\n", 3, 1),
        ("fg 9 by 1", "frame_generation=9\nframe_generation_by=1\n", 3, 1),
        ("fg 12 clamped", "frame_generation=12\n", 3, 1),
        ("fg -3 clamped", "frame_generation=-3\n", 0, 1),
        ("dlss 1", "dlss_frame_generation=1\n", 4, 2),
        ("dlss 3 over fg 0", "frame_generation=0\ndlss_frame_generation=3\n", 4, 4),
        ("dlss 2 over fg 5", "frame_generation=5\ndlss_frame_generation=2\n", 4, 3),
        ("dlss 4 is none", "frame_generation=4\nframe_generation_by=1\ndlss_frame_generation=4\n", 2, 4),
        ("dlss -1 is none", "frame_generation=4\ndlss_frame_generation=-1\n", 1, 4),
    ] {
        let f = open(&format!("conv-{name}"), &format!("{lines}options_version=11\n"));
        assert_eq!((method, mult), now(&f), "{name}");
    }

    // the new keys win; either one: no conversion, a missing method is Off, a missing multiplier Auto
    assert_eq!((4, 3), now(&open("win", "frame_generation=5\nframe_generation_by=1\nframe_generation_method=4\nframe_generation_multiplier=3\noptions_version=11\n")), "both new keys win");
    assert_eq!((1, 1), now(&open("only-m", "frame_generation=7\nframe_generation_by=1\ndlss_frame_generation=2\nframe_generation_method=1\noptions_version=11\n")), "the method only: multiplier Auto");
    assert_eq!((0, 6), now(&open("only-x", "frame_generation=7\nframe_generation_by=1\nframe_generation_multiplier=6\noptions_version=11\n")), "the multiplier only: method Off");
    assert_eq!((4, 4), now(&open("clamp", "frame_generation_method=9\nframe_generation_multiplier=99\n")), "out of range: clamped (the method to DLSS, the multiplier shown under DLSS's maximum)");
    assert_eq!((3, 8), now(&open("clamp-fsr", "frame_generation_method=3\nframe_generation_multiplier=99\n")), "out of range: the multiplier clamped to the row's range");
    assert_eq!((0, 1), now(&open("clamp-lo", "frame_generation_method=-2\nframe_generation_multiplier=0\n")), "below the range: clamped");

    // the multiplier follows the method
    let mut f1 = open("choices", "frame_generation_method=1\nframe_generation_multiplier=3\n");
    assert_eq!("1=Auto|2=2x|3=3x|4=4x|5=5x|6=6x|7=7x|8=8x", cs_of(&f1, X), "Triforce: Auto and 2x-8x");
    f1.set(M, 2).unwrap();
    assert_eq!("1=Auto|2=2x|3=3x|4=4x|5=5x|6=6x|7=7x|8=8x", cs_of(&f1, X), "FSR 3.1: the same");
    assert_eq!(3, f1.get(X).unwrap(), "the multiplier kept across Triforce and FSR 3.1");
    f1.set(X, 7).unwrap();
    f1.set(M, 4).unwrap();
    assert_eq!("2=2x|3=3x|4=4x", cs_of(&f1, X), "DLSS: 2x-4x");
    assert_eq!(4, f1.get(X).unwrap(), "DLSS clamps the multiplier to 4x");
    f1.set(M, 2).unwrap();
    f1.set(X, 1).unwrap();
    f1.set(M, 4).unwrap();
    assert_eq!(2, f1.get(X).unwrap(), "DLSS has no Auto: from Auto, 2x shown");
    assert_eq!(1, f1.get(schema::FG_MULT_KEY).unwrap(), "...and the file's multiplier is still Auto");
    assert_eq!("2=2x|3=3x|4=4x", cs_of(&f1, X), "DLSS from a saved Auto: no stray Auto choice");
    f1.set(M, 0).unwrap();
    assert_eq!(1, cs_of(&f1, X).split('|').count(), "Off: the multiplier does not apply");
    assert_eq!(1, f1.get(X).unwrap(), "Off leaves it as it was");
    f1.set(M, 3).unwrap();
    assert_eq!(1, cs_of(&f1, X).split('|').count(), "FSR 4: the multiplier does not apply");

    // a method change never writes the saved multiplier: both entry points (the row's key and the part's own key)
    for mk in [schema::FRAME_GEN_KEY, schema::FG_METHOD_KEY] {
        let mx = if mk == schema::FRAME_GEN_KEY { schema::FRAME_GEN_MULT_KEY } else { schema::FG_MULT_KEY };
        let mut g = open(&format!("keeps-{mk}"), "frame_generation_method=1\nframe_generation_multiplier=1\n");
        g.set(mk, 4).unwrap();
        assert_eq!((2, 1), (g.get(X).unwrap(), g.get(schema::FG_MULT_KEY).unwrap()), "{mk}: saved Auto, Triforce -> DLSS: 2x shown, Auto saved");
        g.set(mk, 2).unwrap();
        assert_eq!(1, g.get(X).unwrap(), "{mk}: back to FSR 3.1: Auto");
        assert!(!g.changes().iter().any(|(k, _)| k == schema::FG_MULT_KEY), "{mk}: the multiplier is no change");
        g.set(mx, 6).unwrap();
        g.set(mk, 4).unwrap();
        assert_eq!((4, 6), (g.get(X).unwrap(), g.get(schema::FG_MULT_KEY).unwrap()), "{mk}: saved 6x, DLSS: 4x shown, 6 saved");
        g.set(mk, 1).unwrap();
        assert_eq!(6, g.get(X).unwrap(), "{mk}: back to Triforce: 6x");
        g.set(mk, 4).unwrap();
        g.set(mx, 3).unwrap();
        assert_eq!(3, g.get(schema::FG_MULT_KEY).unwrap(), "{mk}: the multiplier picked on DLSS is saved");
        g.set(mk, 1).unwrap();
        assert_eq!(3, g.get(X).unwrap(), "{mk}: to Triforce: 3x");
        g.set(mx, 6).unwrap();
        g.set(mk, 3).unwrap();
        g.set(mk, 1).unwrap();
        assert_eq!(6, g.get(X).unwrap(), "{mk}: saved 6x, FSR 4, Triforce: 6x");
    }

    // saving: the new keys, both; the old keys stay; options_version stays
    let mut old = open("save", "frame_generation=5\nframe_generation_by=1\ndlss_frame_generation=0\noptions_version=11\n");
    assert_eq!((2, 5), now(&old), "an old file: FSR 3.1 5x");
    old.set(X, 3).unwrap();
    old.save().unwrap();
    let t = text(old.path());
    assert!(t.contains("frame_generation_method=2") && t.contains("frame_generation_multiplier=3"), "both new keys written when one changed: {t}");
    assert!(t.contains("frame_generation=5") && t.contains("frame_generation_by=1") && t.contains("dlss_frame_generation=0"), "the old keys left");
    assert!(t.contains("options_version=11") && !t.contains("options_version=12"), "options_version not raised");
    let back = load(old.path().parent().unwrap());
    assert_eq!((2, 3), now(&back), "read back: the new keys win");
    assert_eq!(0, back.changes().len(), "no changes after a fresh read");
    let mut meth = open("save-m", "frame_generation=5\noptions_version=11\n");
    meth.set(M, 4).unwrap();
    meth.save().unwrap();
    let t2 = text(meth.path());
    assert!(t2.contains("frame_generation_method=4") && t2.contains("frame_generation_multiplier=5"), "the method changed: the converted multiplier (5) written too, as it was: {t2}");
    let mut dl = open("save-d", "frame_generation_method=4\nframe_generation_multiplier=1\noptions_version=11\n");
    assert_eq!(2, dl.get(X).unwrap(), "a saved Auto on DLSS shows 2x");
    dl.set(schema::FRAME_GEN_KEY, 4).unwrap();
    dl.save().unwrap();
    assert!(text(dl.path()).contains("frame_generation_multiplier=1"), "saving without touching the multiplier row leaves it as it was");
    dl.set(X, 2).unwrap();
    dl.save().unwrap();
    assert!(text(dl.path()).contains("frame_generation_multiplier=2"), "picking a multiplier on DLSS saves it");

    // the benchmark turns frame generation off through the method key, and lists it
    assert_eq!("frame_generation_method", benchmark::K_FRAME_GEN, "the benchmark's key");
    assert!(schema::part(benchmark::K_FRAME_GEN).is_some(), "it is a saved value of the method row");
    let place = PlaceResult { place: "Hyrule Field".into(), average_fps: 60.0, one_percent_low: 50.0, ..Default::default() };
    let recs = Benchmark::recommend(&HashMap::new(), &[place], None, None, 60);
    assert!(recs.iter().any(|r| r.key == "frame_generation_method"), "the setting is listed under the method key");
    assert!(!recs.iter().any(|r| r.key == "frame_generation" || r.key == "frame_generation_multiplier"), "no other frame generation key");
}
