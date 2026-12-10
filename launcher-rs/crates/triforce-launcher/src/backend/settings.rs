//! The Settings page (DESIGN 6 Settings): a plain list in groups, Launcher, Game, Shortcuts, Help, Remove. The page draws the
//! list the launcher sends (state "settings"); pressing a row sends cmd 'setting' {id}. The two volume sliders are the page's
//! and the core's ('sound'); they are only listed here. The Color scheme row under them is the page's own (ui/app.js adds
//! it): its 'color' {hex} is kept by the core (LauncherColorChoice, Settings.Color) and comes back as state.color at start
//! and with the list. The benchmark (bench.rs) is offered once a game is built (C#: App/Backend.Settings.cs).
use super::core::{answered, ask_key, start_rebuild};
use super::{h, Backend, Registry};
use crate::log;
use anyhow::Result;
use serde_json::{json, Value};
use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::sync::Arc;
use tf_logic::build_info;
use tf_logic::game::{self, Game};
use tf_logic::gpu::{gpus, Dlss};
use tf_logic::guard::report;
use tf_logic::install::Uninstaller;
use tf_logic::languages;
use tf_logic::paths;
use tf_logic::platform::i_platform::{Shortcut, ShortcutPlace};
use tf_logic::steam::{steam_vdf, SteamLibrary};
use tf_logic::tools::Tools;

const DISCORD_URL: &str = "https://discord.gg/triforce";

fn s<'a>(m: &'a Value, k: &str) -> Option<&'a str> {
    m.get(k).and_then(|v| v.as_str())
}

/// A path as the page shows it.
fn ps(p: impl AsRef<Path>) -> String {
    p.as_ref().to_string_lossy().into_owned()
}

pub(super) fn register(r: &mut Registry) {
    r.on("settings.list", |b, _| {
        send_settings(b, true);
        Ok(())
    });
    r.on("setting", |b, m| setting_pressed(b, s(m, "id").or_else(|| s(m, "arg"))));
    r.on("settings.lang", |b, m| language_chosen(b, s(m, "id")));
    r.on("settings.dlss", |b, m| {
        if s(m, "id") != Some("yes") || !answered(b.dlss_key(), m) {
            return Ok(());
        }
        Dlss::new(&b.ctx).accept()?;
        b.toast("NVIDIA DLSS is included from the next build.", Some("success"));
        send_settings(b, false);
        Ok(())
    });
    r.on("settings.uninstall", |b, m| {
        if s(m, "id") != Some("yes") || !answered(b.uninstall_key(), m) {
            return Ok(());
        }
        log::write("uninstall from Settings");
        // (C#: catch (Exception): Uninstaller::run takes its own errors; what is left to catch is a panic)
        if let Err(p) = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| Uninstaller::new(&b.ctx).run())) {
            let e = p
                .downcast_ref::<&str>()
                .map(|s| s.to_string())
                .or_else(|| p.downcast_ref::<String>().cloned())
                .unwrap_or_else(|| "a panic".to_string());
            log::write(&format!("uninstall: {e}"));
            b.toast(&format!("Triforce could not be removed: {}", h(&e)), Some("error"));
            return Ok(());
        }
        b.host.close();
        Ok(())
    });
}

impl Backend {
    /// The Settings page's parts of a state message (C#: AddSettingsState).
    pub(crate) fn add_settings_state(&self, state: &mut Value) {
        state["settings"] = settings_rows(self);
        state["bench"] = self.bench_state();
        state["gameopts"] = self.game_opts_state();
        state["texpack"] = self.pack_state(); // ((Triforce, 11-25) the Play screen's Remastered textures row)
        state["hs"] = self.hs_state(); // ((Triforce, 12-07) the Play screen's Hyrule Survivors row
    }

    /// The Settings page's parts again, as they are now (C#: RefreshSettingsState).
    pub(crate) fn refresh_settings_state(&self) {
        let mut s = json!({});
        self.add_settings_state(&mut s);
        self.send_state(s);
    }
}

/// The list again. color: the kept color too, as at start (only when the page asks for the list, which it does each time the
/// Settings page opens; not after a row's change, so a color still being chosen there is not set back).
fn send_settings(b: &Backend, color: bool) {
    let mut o = json!({});
    b.add_settings_state(&mut o);
    if color {
        o["color"] = b.color_current().into();
    }
    b.send_state(o);
}

// ---------------- the list ----------------
fn head(h: &str) -> Value {
    json!({"h": h})
}

fn row(id: &str, label: &str, value: &str, act: &str) -> Value {
    json!({"id": id, "label": label, "value": value, "actLabel": act})
}

/// A row that cannot be pressed now.
fn row_off(id: &str, label: &str, value: &str, act: &str, off: bool) -> Value {
    let mut o = row(id, label, value, act);
    if off {
        o["off"] = true.into();
    }
    o
}

fn row_danger(id: &str, label: &str, value: &str, act: &str) -> Value {
    let mut o = row(id, label, value, act);
    o["danger"] = true.into();
    o
}

fn settings_rows(b: &Backend) -> Value {
    let ctx = &b.ctx;
    let game = b.game_dir();
    let mut rows = vec![
        head("Launcher"),
        json!({"id": "music", "label": "Music", "kind": "slider"}),
        json!({"id": "sfx", "label": "Sounds", "kind": "slider"}),
        head("Game"),
        row_off("folder", "Game folder", &game.as_ref().map(ps).unwrap_or_else(|| "Not built yet".into()), "Open", game.is_none()),
    ];

    // language: the one chosen, and whether the game folder was built in it
    let chosen = chosen_language(b, game.as_deref());
    let built = game.as_ref().and_then(|g| game::folder_language(g));
    let again = game.is_some() && built.is_some() && built.as_deref() != Some(chosen.code);
    rows.push(row(
        "lang",
        "Game language",
        &format!("{}{}", chosen.native_name, if again { " · needs a build again" } else { "" }),
        "Change",
    ));

    let dlss = Dlss::new(ctx);
    if dlss.available() {
        let in_game = game.as_ref().is_some_and(|g| Game::new(ctx).has_dlss(g));
        let value = if dlss.chosen() {
            if game.is_some() && !in_game {
                "Included · needs a build again"
            } else {
                "Included"
            }
        } else if in_game {
            "Left out · needs a build again"
        } else {
            "Left out"
        };
        rows.push(row("dlss", "NVIDIA DLSS", value, if dlss.chosen() { "Leave out" } else { "Include" }));
    }
    let rebuild = if game.is_some() { capital(&b.rebuild_time()) } else { "Build the game first".to_string() };
    rows.push(row_off("rebuild", "Build the game again", &rebuild, "Build", game.is_none()));

    rows.push(head("Shortcuts"));
    let desktop = has_shortcut(b, ShortcutPlace::Desktop);
    rows.push(row("desktop", "Desktop shortcut", if desktop { "On" } else { "Off" }, if desktop { "Remove" } else { "Make" }));
    let menu = if ctx.is_windows() { "Start menu" } else { "Applications menu" };
    let start_menu = has_shortcut(b, ShortcutPlace::StartMenu);
    rows.push(row("startmenu", menu, if start_menu { "On" } else { "Off" }, if start_menu { "Remove" } else { "Make" }));
    rows.push(steam_row(b, game.as_deref()));

    rows.push(head("Help"));
    // ((Triforce) 11-20, ticket "The log button brings me to the wrong folder": the game writes triforce_log.txt (and .1 to
    // .4) beside its program in the game folder, which is what a bug report asks for; the launcher's own log is elsewhere)
    let game_logs = game_log_folder(b, game.as_deref());
    rows.push(row_off(
        "gamelog",
        "Game logs",
        &game_logs.as_ref().map(ps).unwrap_or_else(|| "Build the game first".into()),
        "Open",
        game_logs.is_none(),
    ));
    rows.push(row("log", "Launcher log", &ps(ctx.platform().log_folder(&ctx.home())), "Open"));
    rows.push(row("report", "Report", "What to paste when you ask for help", "Copy"));
    rows.push(row("discord", "Discord", "discord.gg/triforce", "Open"));
    rows.push(row("versions", "Versions", &versions_line(b, game.as_deref()), "Copy"));

    rows.push(head("Remove"));
    rows.push(row_danger("uninstall", "Uninstall Triforce", "Your game folders and saves stay", "Uninstall"));
    Value::Array(rows)
}

/// The language chosen: the setting's, else the game folder's, else the system's.
fn chosen_language(b: &Backend, game: Option<&Path>) -> languages::GameLanguage {
    languages::find(b.ctx.settings().language().as_deref())
        .or_else(|| game.and_then(|g| languages::find(game::folder_language(g).as_deref())))
        .unwrap_or_else(|| languages::default(None))
}

/// The first letter in capitals (char.ToUpperInvariant: a letter whose capital is more than one letter stays).
fn capital(s: &str) -> String {
    let mut chars = s.chars();
    let Some(first) = chars.next() else { return String::new() };
    let mut up = first.to_uppercase();
    let c = match (up.next(), up.next()) {
        (Some(u), None) => u,
        _ => first,
    };
    format!("{c}{}", chars.as_str())
}

/// ((Triforce) 11-20) The folder the game writes triforce_log.txt in: the game folder itself. ((Triforce, 11-23) Not the
/// folder of Game::find_exe's program: on Linux that is bin/, and the game writes its log beside image.bin, a folder up
/// (host/hos_paths.h hos_game_path_a), so the row opened a bin/ with no log in it.) None without a built game.
fn game_log_folder(b: &Backend, game: Option<&Path>) -> Option<PathBuf> {
    let g = game?;
    Game::new(&b.ctx).find_exe(Some(g)).map(|_| g.to_path_buf())
}

fn versions_line(b: &Backend, game: Option<&Path>) -> String {
    format!(
        "launcher {} · tools {} · game {}",
        build_info::VERSION,
        Tools::new(&b.ctx).installed_version().unwrap_or_else(|| "none".into()),
        match game {
            Some(g) => game::built_version(g).unwrap_or_else(|| "unknown".into()),
            None => "not built".into(),
        }
    )
}

fn has_shortcut(b: &Backend, place: ShortcutPlace) -> bool {
    b.ctx.platform().shortcut_path(place).is_file()
}

fn steam_row(b: &Backend, game: Option<&Path>) -> Value {
    let steam = SteamLibrary::new(&b.ctx);
    let Some(root) = steam.root() else { return row_off("steam", "Steam", "Steam is not on this PC", "Add", true) };
    let Some(game) = game else { return row_off("steam", "Steam", "Build the game first", "Add", true) };
    let Some(user) = steam.user() else { return row_off("steam", "Steam", "Sign in to Steam once first", "Add", true) };
    let running = if (steam.running)(&root) { " · close Steam first" } else { "" };
    let exe = steam.shortcut_target(game);
    if steam.added(&user, &exe) {
        row("steam", "Steam", &format!("In your library{running}"), "Remove")
    } else {
        row("steam", "Steam", &format!("Not in your library{running}"), "Add")
    }
}

// ---------------- a row pressed ----------------
fn setting_pressed(b: &Arc<Backend>, id: Option<&str>) -> Result<()> {
    let ctx = &b.ctx;
    let game = b.game_dir();
    match id {
        Some("folder") => {
            let Some(g) = game else {
                b.toast("There is no game folder yet. Build the game first.", Some("error"));
                return Ok(());
            };
            b.open_place(&g);
        }
        Some("lang") => {
            let cur = chosen_language(b, game.as_deref());
            b.choice(
                "Game language",
                Some("The game's text and voices. A change takes effect when the game is built again."),
                "settings.lang",
                languages::ALL.iter().map(|l| {
                    let sub = (l.native_name != l.english_name).then(|| l.english_name.to_string());
                    (l.code.to_string(), l.native_name.to_string(), sub, l.code == cur.code)
                }),
                "Choose",
                None,
            );
        }
        Some("dlss") => {
            let dlss = Dlss::new(ctx);
            if dlss.chosen() {
                dlss.turn_off()?;
                b.toast("NVIDIA DLSS is left out from the next build.", Some("success"));
                send_settings(b, false);
                return Ok(());
            }
            let html = license_html(&dlss.license_text());
            let key = ask_key(b.dlss_key());
            b.ask(
                "NVIDIA DLSS",
                &html,
                "settings.dlss",
                &[("no", "Cancel", false), ("yes", tf_logic::gpu::ACCEPT_LABEL, true)],
                Some(&key),
            );
        }
        Some("rebuild") => {
            if game.is_none() {
                b.toast("Build the game first.", Some("error"));
                return Ok(());
            }
            start_rebuild(b);
        }
        Some(place @ ("desktop" | "startmenu")) => {
            toggle_shortcut(b, if place == "desktop" { ShortcutPlace::Desktop } else { ShortcutPlace::StartMenu });
        }
        Some("steam") => steam_pressed(b, game.as_deref()),
        Some("log") => b.open_place(&ctx.platform().log_folder(&ctx.home())),
        Some("gamelog") => {
            if let Some(logs) = game_log_folder(b, game.as_deref()) {
                b.open_place(&logs);
            }
        }
        Some("report") => b.copy(&settings_report(b, game.as_deref())),
        Some("discord") => b.open_link(DISCORD_URL),
        Some("versions") => b.copy(&format!("Triforce {}", versions_line(b, game.as_deref()))),
        Some("uninstall") => {
            let plan = Uninstaller::new(ctx).describe();
            let list = |l: &[String]| {
                let items: String = l.iter().map(|x| format!("<li>{}</li>", h(&capital(x)))).collect();
                format!("<ul style=\"margin:4px 0 0 20px\">{items}</ul>")
            };
            let key = ask_key(b.uninstall_key());
            b.ask(
                "Uninstall Triforce",
                &format!("<p>This removes:</p>{}<p>This keeps:</p>{}", list(&plan.removes), list(&plan.keeps)),
                "settings.uninstall",
                &[("no", "Keep Triforce", false), ("yes", "Uninstall", true)],
                Some(&key),
            );
        }
        _ => {}
    }
    Ok(())
}

/// The licence's text as the question shows it: a paragraph for each part between blank lines, its line breaks kept.
fn license_html(text: &str) -> String {
    text.split("\n\n").map(|p| format!("<p>{}</p>", h(p).replace('\n', "<br>"))).collect()
}

fn language_chosen(b: &Arc<Backend>, code: Option<&str>) -> Result<()> {
    let Some(lang) = languages::find(code) else { return Ok(()) };
    b.ctx.settings().set_language(Some(lang.code))?;
    let game = b.game_dir();
    if game.as_ref().is_some_and(|g| game::folder_language(g).as_deref() != Some(lang.code)) {
        b.toast(&format!("{} is used from the next build. Build the game again to play in it.", h(lang.native_name)), Some("success"));
    } else {
        b.toast(&format!("The game's language is {}.", h(lang.native_name)), Some("success"));
    }
    send_settings(b, false);
    Ok(())
}

fn toggle_shortcut(b: &Backend, place: ShortcutPlace) {
    let ctx = &b.ctx;
    let path = ctx.platform().shortcut_path(place);
    let changed = (|| -> Result<()> {
        ctx.require(&path)?;
        if path.is_file() {
            std::fs::remove_file(&path)?;
            match place {
                ShortcutPlace::Desktop => ctx.settings().set_desktop(false)?,
                ShortcutPlace::StartMenu => ctx.settings().set_start_menu(false)?,
            }
            b.toast("The shortcut is removed.", Some("success"));
        } else {
            let exe: PathBuf = if ctx.is_windows() {
                match ctx.installed_dir() {
                    Some(d) => d.join(build_info::SETUP_ASSET),
                    None => ctx.self_path().to_path_buf(),
                }
            } else {
                ctx.env("APPIMAGE").map(PathBuf::from).unwrap_or_else(|| ctx.self_path().to_path_buf())
            };
            let dir = exe.parent().map(ps).unwrap_or_default();
            let exe = ps(&exe);
            ctx.platform().create_shortcut(place, &Shortcut::new(exe.clone(), "", dir, exe, "Play Triforce"))?;
            match place {
                ShortcutPlace::Desktop => ctx.settings().set_desktop(true)?,
                ShortcutPlace::StartMenu => ctx.settings().set_start_menu(true)?,
            }
            let made = path.is_file();
            b.toast(
                if made { "The shortcut is made." } else { "The shortcut could not be made." },
                Some(if made { "success" } else { "error" }),
            );
        }
        Ok(())
    })();
    if let Err(e) = changed {
        log::write(&format!("shortcut: {e}"));
        b.toast(&format!("The shortcut could not be changed: {}", h(&e.to_string())), Some("error"));
    }
    send_settings(b, false);
}

fn steam_pressed(b: &Backend, game: Option<&Path>) {
    let steam = SteamLibrary::new(&b.ctx);
    let Some(root) = steam.root() else {
        b.toast("Steam is not on this PC.", Some("error"));
        return;
    };
    let Some(game) = game else {
        b.toast("Build the game first, then add it to Steam.", Some("error"));
        return;
    };
    let Some(user) = steam.user() else {
        b.toast("Start Steam, sign in once, close it, then try again.", Some("error"));
        return;
    };
    if (steam.running)(&root) {
        b.toast(&h(tf_logic::steam::CLOSE_FIRST), Some("error"));
        return;
    }
    let exe = steam.shortcut_target(game);
    // (C#: SteamException, InvalidOperationException, IOException)
    let done = (|| -> Result<()> {
        if steam.added(&user, &exe) {
            steam.remove(&user, &exe)?;
            b.toast("Triforce is out of your Steam library.", Some("success"));
        } else {
            steam.add(&user, &exe, &steam_pictures(b))?;
            b.toast("Triforce is in your Steam library. Start Steam to see it.", Some("success"));
        }
        Ok(())
    })();
    if let Err(e) = done {
        b.toast(&h(&e.to_string()), Some("error"));
    }
    send_settings(b, false);
}

/// Steam's pictures, made from the game's own title logo: the logo centred on the launcher's dark (the "logo" kind, drawn
/// over Steam's own hero picture, without the dark). None when the game's art is not read.
fn steam_pictures(b: &Backend) -> HashMap<String, Vec<u8>> {
    let mut pics = HashMap::new();
    let made = (|| -> Result<()> {
        let Some(png) = b.media_for("png", "Logo_USEU_00") else { return Ok(()) };
        let (lw, lh, rgba) = tf_gamefiles::png::decode(&png)?;
        if lw <= 0 || lh <= 0 {
            anyhow::bail!("the logo has no pixels");
        }
        for p in steam_vdf::PICTURES.iter() {
            let (kind, w, ht) = (p.kind, p.width, p.height);
            let clear = kind == "logo";
            let fill = match kind {
                "icon" => 0.92,
                "logo" => 0.96,
                _ => 0.72,
            };
            let pic = compose(&rgba, lw as usize, lh as usize, w as usize, ht as usize, fill, clear);
            pics.insert(kind.to_string(), tf_gamefiles::png::encode(&pic, w as i32, ht as i32)?);
        }
        Ok(())
    })();
    if let Err(e) = made {
        log::write(&format!("steam art: {e}"));
    }
    pics
}

/// Math.Round(x): to the nearest, halves to even.
fn round_even(x: f64) -> f64 {
    let r = x.round();
    if (x - x.trunc()).abs() == 0.5 && r % 2.0 != 0.0 {
        r - x.signum()
    } else {
        r
    }
}

/// A w x h picture: #0a0908 (or clear), the logo scaled to fit fill of it, centred (bilinear, over the background).
fn compose(src: &[u8], sw: usize, sh: usize, w: usize, h: usize, fill: f64, clear: bool) -> Vec<u8> {
    let mut o = vec![0u8; w * h * 4];
    if !clear {
        for p in o.chunks_exact_mut(4) {
            p.copy_from_slice(&[0x0a, 0x09, 0x08, 255]);
        }
    }
    let k = f64::min(w as f64 * fill / sw as f64, h as f64 * fill / sh as f64);
    let dw = ((sw as f64 * k) as i64).max(1) as usize;
    let dh = ((sh as f64 * k) as i64).max(1) as usize;
    let (x0, y0) = ((w as i64 - dw as i64) / 2, (h as i64 - dh as i64) / 2);
    for y in 0..dh {
        let fy = ((y as f64 + 0.5) / k - 0.5).clamp(0.0, (sh - 1) as f64);
        let (ya, ty) = (fy as usize, fy - fy.trunc());
        let yb = (sh - 1).min(ya + 1);
        for x in 0..dw {
            let fx = ((x as f64 + 0.5) / k - 0.5).clamp(0.0, (sw - 1) as f64);
            let (xa, tx) = (fx as usize, fx - fx.trunc());
            let xb = (sw - 1).min(xa + 1);
            // (premultiplied, so the edges of the logo do not take on the colour of its clear pixels)
            let (mut r, mut g, mut bl, mut a) = (0.0, 0.0, 0.0, 0.0);
            let mut tap = |px: usize, py: usize, wt: f64| {
                let p = (py * sw + px) * 4;
                let al = src[p + 3] as f64 / 255.0 * wt;
                r += src[p] as f64 * al;
                g += src[p + 1] as f64 * al;
                bl += src[p + 2] as f64 * al;
                a += al;
            };
            tap(xa, ya, (1.0 - tx) * (1.0 - ty));
            tap(xb, ya, tx * (1.0 - ty));
            tap(xa, yb, (1.0 - tx) * ty);
            tap(xb, yb, tx * ty);
            let q = (((y0 + y as i64) * w as i64 + x0 + x as i64) * 4) as usize;
            if clear {
                if a > 0.0 {
                    o[q] = round_even(r / a) as u8;
                    o[q + 1] = round_even(g / a) as u8;
                    o[q + 2] = round_even(bl / a) as u8;
                }
                o[q + 3] = round_even(a * 255.0) as u8;
            } else {
                o[q] = round_even(r + o[q] as f64 * (1.0 - a)) as u8;
                o[q + 1] = round_even(g + o[q + 1] as f64 * (1.0 - a)) as u8;
                o[q + 2] = round_even(bl + o[q + 2] as f64 * (1.0 - a)) as u8;
            }
        }
    }
    o
}

/// The account's own folder (Environment.SpecialFolder.UserProfile), which the report reads as %USERPROFILE%.
fn user_profile() -> String {
    #[cfg(windows)]
    {
        use windows_sys::Win32::System::Com::CoTaskMemFree;
        use windows_sys::Win32::UI::Shell::{FOLDERID_Profile, SHGetKnownFolderPath};
        let mut p: *mut u16 = std::ptr::null_mut();
        let hr = unsafe { SHGetKnownFolderPath(&FOLDERID_Profile, 0, std::ptr::null_mut(), &mut p) };
        let mut out = String::new();
        if hr >= 0 && !p.is_null() {
            let mut n = 0usize;
            while unsafe { *p.add(n) } != 0 {
                n += 1;
            }
            out = String::from_utf16_lossy(unsafe { std::slice::from_raw_parts(p, n) });
        }
        if !p.is_null() {
            unsafe { CoTaskMemFree(p as *const _) };
        }
        out
    }
    #[cfg(unix)]
    {
        std::env::var("HOME").unwrap_or_default()
    }
}

/// What a player pastes where they ask for help: versions, system, the game folder, the graphics card, the choices, the
/// mods, then setup.log's last lines; the account's folder reads %USERPROFILE%.
fn settings_report(b: &Backend, game: Option<&Path>) -> String {
    let ctx = &b.ctx;
    let game_line = match game {
        Some(g) => format!(
            "{} (language {}{})",
            ps(g),
            game::folder_language(g).unwrap_or_else(|| "unknown".into()),
            if Game::new(ctx).has_dlss(g) { ", with NVIDIA DLSS" } else { "" }
        ),
        None => ctx.settings().game_folder().unwrap_or_else(|| "none".into()),
    };
    let gpus = gpus::list().into_iter().map(|g| g.name).collect::<Vec<_>>().join(", ");
    let mut known = vec![
        format!("Triforce {}, {}", versions_line(b, game), report::os_version_string()),
        format!("Game folder: {game_line}"),
        format!("Graphics: {}", if gpus.is_empty() { "unknown" } else { &gpus }),
        format!(
            "Launcher: {}{}",
            ps(ctx.home()),
            ctx.test_root().map(|t| format!(" (test run in {})", ps(t))).unwrap_or_default()
        ),
    ];
    if let Some(g) = game {
        let mods = b.mine_mods(g, false);
        let on = mods.iter().filter(|m| m.on).count();
        let names: Vec<String> = mods.iter().map(|m| format!("{}{}", if m.on { "" } else { "off " }, m.rel)).collect();
        let listed = if mods.is_empty() { String::new() } else { format!(": {}", names.join(", ")) };
        known.push(format!("Mods: {} ({on} on){listed}", mods.len()));
    }
    let nl = paths::NEWLINE;
    let text = format!(
        "{}{nl}{nl}---- setup.log's last lines ----{nl}{}",
        known.join(nl),
        report::tail(&ctx.log().read_all(), report::LINES)
    );
    let profile = user_profile();
    report::no_name(&text, &[Some(&profile)])
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rows_are_the_csharp_rows() {
        assert_eq!(
            row("log", "Launcher log", "C:\\x", "Open").to_string(),
            r#"{"id":"log","label":"Launcher log","value":"C:\\x","actLabel":"Open"}"#
        );
        assert_eq!(
            row_off("folder", "Game folder", "Not built yet", "Open", true).to_string(),
            r#"{"id":"folder","label":"Game folder","value":"Not built yet","actLabel":"Open","off":true}"#
        );
        assert_eq!(row_off("folder", "Game folder", "x", "Open", false).get("off"), None);
        assert_eq!(
            row_danger("uninstall", "Uninstall Triforce", "Your game folders and saves stay", "Uninstall").to_string(),
            r#"{"id":"uninstall","label":"Uninstall Triforce","value":"Your game folders and saves stay","actLabel":"Uninstall","danger":true}"#
        );
        assert_eq!(head("Help").to_string(), r#"{"h":"Help"}"#);
    }

    #[test]
    fn capitals_and_the_licence() {
        assert_eq!(capital("about 12 minutes"), "About 12 minutes");
        assert_eq!(capital(""), "");
        assert_eq!(capital("élan"), "Élan");
        assert_eq!(capital("ßx"), "ßx", "one letter for one, as char.ToUpperInvariant");
        assert_eq!(license_html("a <b>\nc\n\nd"), "<p>a &lt;b&gt;<br>c</p><p>d</p>");
    }

    #[test]
    fn a_logo_is_composed_as_the_csharp_composed_it() {
        // (one opaque red pixel, scaled to fill a 4 x 4 dark picture whole)
        let o = compose(&[255, 0, 0, 255], 1, 1, 4, 4, 1.0, false);
        assert!(o.chunks_exact(4).all(|p| p == [255, 0, 0, 255]));
        // (half the size: a 2 x 2 red square in the middle, the dark around it)
        let o = compose(&[255, 0, 0, 255], 1, 1, 4, 4, 0.5, false);
        let px = |x: usize, y: usize| &o[(y * 4 + x) * 4..(y * 4 + x) * 4 + 4];
        assert_eq!(px(1, 1), [255, 0, 0, 255]);
        assert_eq!(px(2, 2), [255, 0, 0, 255]);
        assert_eq!(px(0, 0), [0x0a, 0x09, 0x08, 255]);
        assert_eq!(px(3, 3), [0x0a, 0x09, 0x08, 255]);
        // (clear: a clear pixel stays clear, a half-clear one keeps its colour, not darkened)
        let o = compose(&[10, 20, 30, 0], 1, 1, 2, 2, 1.0, true);
        assert!(o.iter().all(|&v| v == 0));
        let o = compose(&[200, 100, 50, 128], 1, 1, 2, 2, 1.0, true);
        assert!(o.chunks_exact(4).all(|p| p == [200, 100, 50, 128]));
        // (half clear over the dark: blended)
        let o = compose(&[255, 255, 255, 51], 1, 1, 1, 1, 1.0, false);
        assert_eq!(&o[..], [59, 58, 57, 255]);
    }
}
