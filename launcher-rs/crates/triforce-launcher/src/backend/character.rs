//! ((Triforce, 11-29) The Character page (char.js, char3d.js): Link in 3D from the player's own game files (tf_gamefiles
//! LinkScene), young and adult, in his own colours (tf_features LinkColors: OOTRR's recolouring, the randomizer's program).
//! The page is sent what it draws through Content's char/ route, made on a worker first (the route runs on the window's
//! thread and only hands over bytes that are ready):
//!   char/scene/N.json, N.bin     look N's parts and its posed mesh
//!   char/tex/NAME.bin            a texture (u32 width, u32 height, RGBA8)
//!   char/mask/NAME.bin           a colour map's calibration mask (where each of its parts lies)
//!   char/exact/N/NAME.bin        OOTRR's own recoloured colour map, from preview N
//! Picking a colour is live on the page (a tint over the mask) at once, and OOTRR's exact maps follow a moment later.
//! Apply writes the colours into the game as a mod (mods\~Link colors): every save shows them. (C#: App/Backend.Character.cs)
use super::randomizer::size;
use super::{h, Backend, Registry};
use crate::log;
use anyhow::Result;
use serde_json::{json, Map, Value};
use sha2::{Digest, Sha256};
use std::collections::{HashMap, HashSet};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicI32, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex, MutexGuard};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};
use tf_features::character::link_colors::{self, Choice, LinkColors, Picture};
use tf_features::character::linkle;
use tf_features::mods::{GameBanana, GameBananaInstaller, GbMod};
use tf_features::randomizer::{Ootrr, OotrrError};
use tf_gamefiles::error::{is as is_kind, is_io, ErrorKind};
use tf_gamefiles::link_scene;
use tf_gamefiles::{FolderSource, IGameSource, Zs};
use tf_logic::cancel::is_cancelled;
use tf_logic::guard::download::DownloadProgress;
use tf_logic::mods::mod_manager::ModManager;
use tf_logic::mods::mods::ModsException;
use tf_logic::Cancel;

/// A look built once per hero, look and game folder (C#: charScenes): its parts as the page reads them, and its posed mesh,
/// shared with every file served from it.
struct Scene {
    info: Value,
    json: Arc<Vec<u8>>,
    mesh: Arc<Vec<u8>>,
    game: PathBuf,
}

#[derive(Default)]
pub(crate) struct State {
    /// linkColors: made at first use, and anew after OOTRR changed (the Randomizer page's update, char_tool_changed).
    colors: Mutex<Option<Arc<LinkColors>>>,
    /// charChoice: the colours being picked (read at first use); charGate's part of it.
    choice: Mutex<Option<Choice>>,
    /// What the page fetches under char/ (charFiles), shared, not copied, until it is served.
    files: Mutex<HashMap<String, Arc<Vec<u8>>>>,
    scenes: Mutex<HashMap<String, Arc<Scene>>>,
    /// The calibration is made (C#: charCal != null; its masks are in files, its message in cal_msg).
    cal_done: AtomicBool,
    cal_error: Mutex<Option<String>>,
    cal_busy: AtomicBool,
    cal_msg: Mutex<Option<Value>>,
    busy: AtomicBool,
    line: Mutex<String>,
    n: AtomicI32,
    applying: AtomicBool,
    preview_cts: Mutex<HashMap<String, Cancel>>,
    apply_cts: Mutex<Option<Cancel>>,
    linkle_getting: AtomicBool,
    /// (charLinkleFrac, charLinkleLine)
    linkle_progress: Mutex<(f64, String)>,
}

fn lock<T>(m: &Mutex<T>) -> MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

fn s<'a>(m: &'a Value, k: &str) -> Option<&'a str> {
    m.get(k).and_then(|v| v.as_str())
}

fn is_ootrr(e: &anyhow::Error) -> bool {
    e.chain().any(|c| c.is::<OotrrError>())
}

impl Backend {
    /// Link's colours (C#: Colors, made at first use with the randomizer's program and mods folder: its own of each here, the
    /// same release and folder, as neither keeps anything of its own between calls).
    pub(crate) fn link_colors(&self) -> Arc<LinkColors> {
        lock(&self.character.colors)
            .get_or_insert_with(|| Arc::new(LinkColors::new(&self.ctx, Ootrr::new(&self.ctx, None, None), ModManager::new(&self.ctx))))
            .clone()
    }

    /// (C#: RandoToolChanged's linkColors = null; charCal = null) OOTRR was updated or set back: the colours are made with the
    /// release now in use, and the calibration is made again with it.
    pub(crate) fn char_tool_changed(&self) {
        *lock(&self.character.colors) = None;
        self.character.cal_done.store(false, Ordering::SeqCst);
    }

    /// (C#: charApplying == 1 || charCalBusy) The Character page is at work with OOTRR: an update waits for it.
    pub(crate) fn char_busy_with_tool(&self) -> bool {
        self.character.applying.load(Ordering::SeqCst) || self.character.cal_busy.load(Ordering::SeqCst)
    }
}

/// CharChoice under charGate: read at first use.
fn with_choice<R>(b: &Backend, f: impl FnOnce(&mut Choice) -> R) -> R {
    let mut c = lock(&b.character.choice);
    let c = c.get_or_insert_with(|| b.link_colors().load_choice());
    f(c)
}

fn hero(b: &Backend) -> String {
    with_choice(b, |c| c.hero.clone())
}

/// The choice changed: kept (one save at a time, under the gate).
fn change_choice(b: &Backend, f: impl FnOnce(&mut Choice)) {
    with_choice(b, |c| {
        f(c);
        b.link_colors().save_choice(c);
    });
}

pub(super) fn register(r: &mut Registry) {
    r.on_async("char.open", |b, _| char_open(b));
    r.on_async("char.look", |b, m| {
        let have: HashSet<String> = m
            .get("have")
            .and_then(|a| a.as_array())
            .map(|a| a.iter().filter_map(|x| x.as_str().map(str::to_string)).collect())
            .unwrap_or_default();
        char_look(b, s(m, "look").unwrap_or("child"), &have)
    });
    r.on("char.loaded", |b, m| {
        let n = m.get("n").and_then(|v| v.as_i64()).map(|v| v as i32).unwrap_or(-1);
        let scene = format!("scene/{n}.");
        lock(&b.character.files).retain(|k, _| !(k.starts_with("tex/") || k.starts_with(&scene)));
        Ok(())
    });
    r.on("char.set", |b, m| {
        char_set(b, s(m, "age"), s(m, "part"), s(m, "hex"));
        Ok(())
    });
    r.on("char.many", |b, m| {
        char_many(b, s(m, "age"), m.get("colors").and_then(|c| c.as_object()));
        Ok(())
    });
    r.on("char.revert", |b, _| {
        let applied = b.link_colors().applied(&b.game_dir().unwrap_or_default());
        change_choice(b, |c| *c = applied.map(|a| a.0).unwrap_or_default());
        char_preview_soon(b, "child", 650);
        char_preview_soon(b, "adult", 650);
        b.send_char();
        Ok(())
    });
    r.on_async("char.apply", |b, _| char_apply(b));
    r.on("char.install", |b, _| {
        char_install_ask(b);
        Ok(())
    });
    r.on("char.hero", |b, m| {
        char_hero(b, s(m, "hero"));
        Ok(())
    });
    r.on("char.linkle", |b, _| {
        char_linkle_ask(b);
        Ok(())
    });
    r.on_async("char.linkle.go", |b, m| if s(m, "id") == Some("go") { char_linkle_get(b) } else { Ok(()) });
    r.on("char.stop", |b, _| {
        if let Some(c) = lock(&b.character.apply_cts).as_ref() {
            c.cancel();
        }
        Ok(())
    });
    r.on("char.remove", |b, _| {
        let Some(g) = b.game_dir() else { return Ok(()) };
        if b.link_colors().applied(&g).is_none() {
            return Ok(());
        }
        b.ask(
            "Back to the game's own colors?",
            "<p>Link's colors leave the game. Your picks stay here, so you can apply them again.</p>",
            "char.remove.go",
            &[("no", "Keep them", false), ("go", "Use the game's colors", true)],
            None,
        );
        Ok(())
    });
    r.on("char.remove.go", |b, m| {
        if s(m, "id") != Some("go") {
            return Ok(());
        }
        let Some(g) = b.game_dir() else { return Ok(()) };
        match b.link_colors().remove(&g) {
            Ok(()) => b.toast("Link wears the game's own colors again", Some("success")),
            Err(e) if is_ootrr(&e) || is_io(&e) => b.toast(&h(&e.to_string()), Some("error")),
            Err(e) => return Err(e),
        }
        b.send_char();
        Ok(())
    });
}

/// After the Backend is made: the page's char/ files served from what the workers made, and the recolour's ASTC encoder.
pub(super) fn started(b: &Arc<Backend>) {
    tf_gamefiles::texture_recolor::set_astc(Some(Arc::new(|texels: &[u8], w: i32, h: i32| {
        tf_gamefiles::astc_encode::encode_block(texels, w, h)
    })));
    let w = Arc::downgrade(b);
    b.content.set_character(Arc::new(move |path| w.upgrade().and_then(|b| char_content(&b, path))));
}

fn char_install_ask(b: &Backend) {
    if b.link_colors().tool().have() || b.randomizer.tool_busy.load(Ordering::SeqCst) {
        return;
    }
    let f = b.link_colors().tool().file();
    b.ask(
        "Get the color tool",
        &format!(
            "<p>Link's colors are dyed by <b>OOTRR</b>, the Ocarina of Time Remake Randomizer's own program (free software, GPL-3.0, \
             as Triforce is), the one the Randomizer page uses. It recolors the game's own textures exactly, block by block, so \
             nothing is redrawn or blurred.</p><p><b>{}</b>, {}, is downloaded once from its release on GitHub and checked against \
             the fingerprint Triforce knows for it. It reads your game files on this PC only; nothing is uploaded.</p>",
            h(&f.name),
            size(f.size)
        ),
        "rando.install.go",
        &[("no", "Not now", false), ("go", "Download", true)],
        None,
    );
}

// ---------------- the page's files ----------------

/// The kinds of file the page asks for under char/.
fn served(path: &str) -> bool {
    ["scene/", "tex/", "mask/", "exact/"].iter().any(|p| path.starts_with(p))
}

fn mime_of(path: &str) -> &'static str {
    if path.ends_with(".json") {
        "application/json"
    } else {
        "application/octet-stream"
    }
}

fn char_content(b: &Backend, path: &str) -> Option<(Vec<u8>, String)> {
    // (the name part is unescaped by Content already)
    if !served(path) {
        return None;
    }
    // (the gate is held only to take the file; the copy the window gets is made outside it)
    let data = lock(&b.character.files).get(path).cloned()?;
    Some((data.as_ref().clone(), mime_of(path).to_string()))
}

/// A texture as the page reads it: u32 width, u32 height (little-endian), then RGBA8.
fn tex_file(w: i32, h: i32, rgba: &[u8]) -> Vec<u8> {
    let mut f = Vec::with_capacity(8 + rgba.len());
    f.extend_from_slice(&w.to_le_bytes());
    f.extend_from_slice(&h.to_le_bytes());
    f.extend_from_slice(rgba);
    f
}

// ---------------- state ----------------

fn char_open(b: &Arc<Backend>) -> Result<()> {
    let g = b.game_dir();
    if let Some(g) = &g {
        let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
            b.link_colors().left_overs(g);
            b.link_colors().follow(g);
        }));
    }
    b.send_char();
    // (the exact previews first, then the calibration: once per game, in the background; the page tints live once it is there)
    char_preview_soon(b, "child", 0);
    char_preview_soon(b, "adult", 0);
    let st = &b.character;
    match g {
        Some(g) if b.link_colors().tool().have() && !st.cal_done.load(Ordering::SeqCst) && !st.cal_busy.load(Ordering::SeqCst) => {
            std::thread::sleep(Duration::from_secs(6));
            if !st.cal_done.load(Ordering::SeqCst) && !st.cal_busy.load(Ordering::SeqCst) {
                char_calibrate(b, &g);
            }
        }
        _ if st.cal_done.load(Ordering::SeqCst) => send_cal(b),
        _ => {}
    }
    Ok(())
}

/// The page is opened anew in the background (the randomizer's program just came: the Character page uses it too). Nobody
/// waits for it (C#: `_ = CharOpen()`, its exception unobserved).
pub(super) fn char_open_soon(b: &Arc<Backend>) {
    let b = b.clone();
    std::thread::spawn(move || {
        let _ = char_open(&b);
    });
}

fn with_linkle_progress(b: &Backend, mut o: Value) -> Value {
    let (frac, line) = lock(&b.character.linkle_progress).clone();
    o["busy"] = b.character.linkle_getting.load(Ordering::SeqCst).into();
    o["frac"] = frac.into();
    o["line"] = line.into();
    o["name"] = linkle::NAME.into();
    o["author"] = linkle::AUTHOR.into();
    o["page"] = linkle::PAGE.into();
    o
}

impl Backend {
    /// The Character page's state (C#: SendChar).
    pub(crate) fn send_char(&self) {
        let g = self.game_dir();
        let colors = self.link_colors();
        let applied = g.as_ref().and_then(|g| colors.applied(g));
        let choice = with_choice(self, |c| c.clone());
        // (who the game shows now: Linkle when her mod is on, whatever the colours' marker says)
        let her = g.as_ref().and_then(|g| linkle::find(self.rando().manager(), g));
        let linkle_on = her.as_ref().is_some_and(|m| m.on);
        let mut in_game = applied.as_ref().map(|a| a.0.clone()).unwrap_or_default();
        in_game.hero = if linkle_on { "linkle" } else { "link" }.to_string();
        let tool = colors.tool();
        let parts = if choice.hero == "linkle" { linkle::PARTS } else { link_colors::PARTS };
        let o = json!({
            "game": g.is_some(),
            "tool": {
                "have": tool.have(), "busy": self.randomizer.tool_busy.load(Ordering::SeqCst),
                "frac": lock(&self.randomizer.tool_progress).0, "size": size(tool.file().size), "version": tool.version(),
            },
            "hero": choice.hero,
            "linkle": match (&g, &her) {
                (None, _) => Value::Null,
                (Some(_), Some(m)) => with_linkle_progress(self, json!({"have": true, "on": m.on})),
                (Some(_), None) => with_linkle_progress(self, json!({"have": false})),
            },
            "parts": parts.iter().map(|p| json!({
                "id": p.id, "label": p.label, "group": p.group, "ages": p.ages, "tunic": p.tunic, "swatch": p.swatch,
            })).collect::<Vec<_>>(),
            "colors": choice.to_json(),
            "applied": applied.as_ref().map(|a| a.0.to_json()),
            "appliedOn": applied.as_ref().is_some_and(|a| a.1),
            "same": in_game.same(&choice) || (applied.is_none() && !linkle_on && choice.empty()),
            "appliedHero": in_game.hero,
            "busy": self.character.busy.load(Ordering::SeqCst), "line": lock(&self.character.line).clone(),
            "calBusy": self.character.cal_busy.load(Ordering::SeqCst), "calError": lock(&self.character.cal_error).clone(),
            "others": g.as_ref().map(|g| colors.others(g)).unwrap_or_default(),
        });
        self.send_state(json!({"char": o}));
    }
}

// ---------------- Link in 3D ----------------

/// The texture roles of a scene's part, as the page draws them (((12-05)) an eye's sclera and iris mask too).
const ROLES: [&str; 9] = ["alb", "nrm", "nrm2", "ao", "lut", "grey", "emc", "sclera", "irismask"];

/// The textures a scene's parts name that the page does not have yet, each once, in the parts' order.
fn wanted_textures(info: &Value, have: &HashSet<String>) -> Vec<String> {
    let mut names: Vec<String> = Vec::new();
    let mut seen: HashSet<&str> = HashSet::new();
    for p in info.get("parts").and_then(|p| p.as_array()).into_iter().flatten() {
        for role in ROLES {
            if let Some(name) = p.get(role).and_then(|n| n.as_str()) {
                if !have.contains(name) && seen.insert(name) {
                    names.push(name.to_string());
                }
            }
        }
    }
    names
}

/// The largest size a texture is sent at: colour maps whole, the rest at half.
fn max_texture(name: &str) -> i32 {
    if name.ends_with("_Alb") {
        link_scene::MAX_TEXTURE
    } else {
        link_scene::MAX_TEXTURE / 2
    }
}

fn char_look(b: &Arc<Backend>, look: &str, have: &HashSet<String>) -> Result<()> {
    if !link_scene::LOOKS.contains(&look) {
        return Ok(());
    }
    let Some(g) = b.game_dir() else { return Ok(()) };
    let n = b.character.n.fetch_add(1, Ordering::SeqCst) + 1;
    let hero = hero(b);
    match char_look_files(b, &g, look, n, &hero, have) {
        Ok(data) => {
            let kept = with_choice(b, |c| {
                // ((Triforce, 12-05) a look made for the other hero while the page switched: dropped. Her textures carry Link's
                // names (her mod replaces his), so its files, kept, took the place of his and he was drawn in hers)
                if c.hero != hero {
                    return false;
                }
                lock(&b.character.files).extend(data);
                true
            });
            if !kept {
                return Ok(());
            }
            b.send(json!({"t": "charLook", "look": look, "n": n, "hero": hero}));
        }
        // (C#: IOException, InvalidDataException, NotSupportedException, DirectoryNotFoundException; the rest is the command's)
        Err(e) if is_io(&e) || is_kind(&e, ErrorKind::InvalidData) || is_kind(&e, ErrorKind::NotSupported) => {
            log::write(&format!("character: {look}: {e:?}"));
            b.send(json!({"t": "charLook", "look": look, "n": n, "error": format!("Link could not be read from your game: {e}")}));
        }
        Err(e) => return Err(e),
    }
    Ok(())
}

/// Look n's files: its scene (built once per hero, look and game) and the textures the page does not have, read on half the
/// cores (at least two).
fn char_look_files(b: &Backend, g: &Path, look: &str, n: i32, hero: &str, have: &HashSet<String>) -> Result<Vec<(String, Arc<Vec<u8>>)>> {
    let her = if hero == "linkle" { linkle::find(b.rando().manager(), g) } else { None };
    if hero == "linkle" && her.is_none() {
        return Err(std::io::Error::other("Linkle is not in the mods folder").into());
    }
    let src: Arc<dyn IGameSource> = match &her {
        Some(m) => Arc::new(linkle::source(m, g)?),
        None => Arc::new(FolderSource::new(&g.join("romfs"))?),
    };
    let zs = Zs::new(src.clone());
    let scene = {
        let mut scenes = lock(&b.character.scenes);
        let sk = format!("{hero}/{look}");
        match scenes.get(&sk) {
            Some(c) if c.game == g => c.clone(),
            _ => {
                // (Linkle's models point at her dyed copies: per model, original to copy)
                let renames: Option<link_scene::Renames> = (hero == "linkle").then(|| {
                    let table = linkle::scene_renames().iter();
                    table.map(|(m, pairs)| (m.to_string(), pairs.iter().map(|(o, c)| (o.to_string(), c.to_string())).collect())).collect()
                });
                let built = link_scene::build(src.as_ref(), &zs, look, hero, renames.as_ref())?;
                // (made once per look: its JSON and mesh are then only shared)
                let info = serde_json::to_value(built.info())?;
                let c = Arc::new(Scene {
                    json: Arc::new(serde_json::to_vec(&info)?),
                    mesh: Arc::new(built.mesh().to_vec()),
                    info,
                    game: g.to_path_buf(),
                });
                scenes.insert(sk, c.clone());
                c
            }
        }
    };
    let mut files = vec![(format!("scene/{n}.json"), scene.json.clone()), (format!("scene/{n}.bin"), scene.mesh.clone())];
    let names = wanted_textures(&scene.info, have);
    let workers = (std::thread::available_parallelism().map(|c| c.get()).unwrap_or(1) / 2).max(2).min(names.len());
    let next = AtomicUsize::new(0);
    let out = Mutex::new(Vec::with_capacity(names.len()));
    std::thread::scope(|sc| {
        for _ in 0..workers {
            sc.spawn(|| loop {
                let i = next.fetch_add(1, Ordering::SeqCst);
                let Some(name) = names.get(i) else { return };
                let read = if hero == "linkle" { linkle::original(name) } else { name.as_str() };
                let got = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
                    link_scene::texture(src.as_ref(), &zs, read, max_texture(name))
                }));
                match got {
                    Ok(Ok(Some((w, h, rgba)))) => lock(&out).push((format!("tex/{name}.bin"), Arc::new(tex_file(w, h, &rgba)))),
                    Ok(Ok(None)) => {}
                    Ok(Err(e)) => log::write(&format!("character: texture {name}: {e}")),
                    Err(_) => log::write(&format!("character: texture {name}: panicked")),
                }
            });
        }
    });
    files.extend(out.into_inner().unwrap_or_else(|e| e.into_inner()));
    Ok(files)
}

// ---------------- colours ----------------

/// The ages a part is coloured for: both for one the game has once (Navi), else the one asked.
fn ages_of<'a>(part: &str, age: &'a str) -> Vec<&'a str> {
    if link_colors::SHARED.contains(&part) {
        vec!["child", "adult"]
    } else {
        vec![age]
    }
}

/// One part's colour on a colour key: set, or (None) back to the game's.
fn put_color(c: &mut Choice, key: &str, part: &str, hex: Option<&String>) {
    let d = c.age(key);
    match hex {
        None => {
            d.remove(part);
        }
        Some(x) => d.insert(part, x.clone()),
    }
}

fn char_set(b: &Arc<Backend>, age: Option<&str>, part: Option<&str>, hex: Option<&str>) {
    let hero = hero(b);
    let (Some(age), Some(part)) = (age, part) else { return };
    if !link_colors::valid_hero(&hero, age, part) {
        return;
    }
    let clean = hex.and_then(|x| link_colors::clean_hex(Some(x)));
    let ages = ages_of(part, age);
    change_choice(b, |c| {
        for a in &ages {
            put_color(c, &link_colors::key(&hero, a), part, clean.as_ref());
        }
    });
    for a in &ages {
        char_preview_soon(b, a, 650);
    }
    b.send_char();
}

/// Several parts at once (a preset, Randomize, Reset): colors {part: hex | null}; parts not named stay.
fn char_many(b: &Arc<Backend>, age: Option<&str>, colors: Option<&Map<String, Value>>) {
    let (Some(age @ ("child" | "adult")), Some(colors)) = (age, colors) else { return };
    change_choice(b, |c| {
        for (part, v) in colors {
            let hero = c.hero.clone();
            if !link_colors::valid_hero(&hero, age, part) {
                continue;
            }
            let hex = v.as_str().and_then(|x| link_colors::clean_hex(Some(x)));
            for a in ages_of(part, age) {
                put_color(c, &link_colors::key(&hero, a), part, hex.as_ref());
            }
        }
    });
    char_preview_soon(b, "child", 650);
    char_preview_soon(b, "adult", 650);
    b.send_char();
}

fn send_cal(b: &Backend) {
    let msg = lock(&b.character.cal_msg).clone();
    if let Some(maps) = msg {
        b.send(json!({"t": "charCal", "maps": maps}));
    }
}

/// A float as .NET writes it: its shortest form that reads back as the same float (not the double it widens to).
fn float(x: f32) -> Value {
    x.to_string().parse::<f64>().ok().and_then(serde_json::Number::from_f64).map(Value::Number).unwrap_or(Value::Null)
}

fn floats(v: &[f32]) -> Value {
    Value::Array(v.iter().map(|x| float(*x)).collect())
}

fn char_calibrate(b: &Arc<Backend>, g: &Path) {
    let st = &b.character;
    st.cal_busy.store(true, Ordering::SeqCst);
    *lock(&st.cal_error) = None;
    b.send_char();
    // (C#: OotrrException, IOException, UnauthorizedAccessException, InvalidDataException and InvalidOperationException, the
    // last being what a refusal without a type of its own is: so any error here)
    let r = (|| -> Result<()> {
        let colors = b.link_colors();
        let stamp = game_stamp(g, colors.tool().version());
        let cal = colors.calibrate(g, &stamp, &Cancel::none())?;
        let mut arr = Vec::with_capacity(cal.len());
        {
            let mut files = lock(&st.files);
            for m in &cal {
                files.insert(format!("mask/{}.bin", m.texture), Arc::new(tex_file(m.width, m.height, &m.mask)));
                arr.push(json!({
                    "tex": LinkColors::model_name(&m.texture), "file": m.texture,
                    "parts": m.parts,
                    "ym": floats(&m.ym), "qm": floats(&m.qm),
                    "ty": floats(&m.ty),
                    "g": floats(&m.g),
                }));
            }
        }
        st.cal_done.store(true, Ordering::SeqCst);
        *lock(&st.cal_msg) = Some(Value::Array(arr));
        send_cal(b);
        Ok(())
    })();
    if let Err(e) = r {
        log::write(&format!("character: calibration: {e:?}"));
        *lock(&st.cal_error) = Some(e.to_string());
    }
    st.cal_busy.store(false, Ordering::SeqCst);
    b.send_char();
}

/// .NET's DateTime.Ticks of a UTC time: 100 ns since 0001-01-01.
fn utc_ticks(t: SystemTime) -> i64 {
    const EPOCH: i64 = 621_355_968_000_000_000;
    match t.duration_since(UNIX_EPOCH) {
        Ok(d) => EPOCH + (d.as_nanos() / 100) as i64,
        Err(e) => EPOCH - (e.duration().as_nanos() / 100) as i64,
    }
}

/// ToLowerInvariant: each character's simple lower case.
fn lower_invariant(s: &str) -> String {
    s.chars().map(|c| c.to_lowercase().next().unwrap_or(c)).collect()
}

/// The calibration's name from the key that says this game's files: the first 16 hex digits of its SHA-256, lower case.
fn stamp_of(key: &str) -> String {
    let d = Sha256::digest(key.as_bytes());
    d.iter().take(8).map(|b| format!("{b:02x}")).collect()
}

/// A name for this game's files (the folder and Link's model as they are): the calibration is kept under it.
fn game_stamp(g: &Path, version: &str) -> String {
    let f = g.join("romfs").join("Model").join("Player_Child.Player_Child.bfres.zs");
    let file = match std::fs::metadata(&f) {
        Ok(m) if m.is_file() => format!("{}-{}", m.len(), m.modified().map(utc_ticks).unwrap_or(0)),
        _ => "none".to_string(),
    };
    stamp_of(&format!("{}|{file}|{}", lower_invariant(&g.to_string_lossy()), version))
}

/// Puts a map in a list that keeps the order maps came in (a Dictionary's), one per texture.
fn put_map(maps: &mut Vec<(String, Picture)>, tex: String, t: Picture) {
    match maps.iter_mut().find(|(k, _)| *k == tex) {
        Some(e) => e.1 = t,
        None => maps.push((tex, t)),
    }
}

/// OOTRR's exact maps for one age, a moment after the last change (a newer change cancels a preview that runs).
fn char_preview_soon(b: &Arc<Backend>, age: &str, delay_ms: u64) {
    let Some(g) = b.game_dir() else { return };
    if !b.link_colors().tool().have() && hero(b) != "linkle" {
        return;
    }
    let cancel = Cancel::new();
    if let Some(old) = lock(&b.character.preview_cts).insert(age.to_string(), cancel.clone()) {
        old.cancel();
    }
    // (Of adds the age's colours when there are none, as the C# did)
    let (hero, colors) = with_choice(b, |c| {
        let colors: Vec<(String, String)> = c.of(age).iter().map(|(k, v)| (k.to_string(), v.clone())).collect();
        (c.hero.clone(), colors)
    });
    let key = link_colors::key(&hero, age);
    let (b, age) = (b.clone(), age.to_string());
    std::thread::spawn(move || {
        if cancel.sleep(Duration::from_millis(delay_ms)) {
            return;
        }
        let made = (|| -> Result<Vec<(String, Picture)>> {
            let maps = if hero == "linkle" {
                linkle_preview(&b, &g, &age, &colors, &cancel)?
            } else {
                let mut maps = Vec::new();
                for (tex, t) in b.link_colors().preview(&g, &colors, &cancel)? {
                    put_map(&mut maps, tex, t);
                }
                maps
            };
            cancel.check()?;
            Ok(maps)
        })();
        let maps = match made {
            Ok(maps) => maps,
            Err(e) if is_cancelled(&e) => return,
            Err(e) if is_ootrr(&e) || is_io(&e) || is_kind(&e, ErrorKind::InvalidData) || is_kind(&e, ErrorKind::NotSupported) => {
                log::write(&format!("character: preview {age}: {e}"));
                return;
            }
            // (C#: any other exception ends the task unobserved)
            Err(_) => return,
        };
        let n = b.character.n.fetch_add(1, Ordering::SeqCst) + 1;
        let texs: Vec<String> = maps.iter().map(|(t, _)| t.clone()).collect();
        {
            let prefix = format!("exact/{key}/");
            let mut files = lock(&b.character.files);
            files.retain(|k, _| !k.starts_with(&prefix));
            for (tex, (w, h, rgba)) in &maps {
                files.insert(format!("exact/{key}/{n}/{tex}.bin"), Arc::new(tex_file(*w, *h, rgba)));
            }
        }
        let shown: Map<String, Value> = colors.iter().map(|(k, v)| (k.clone(), Value::String(v.clone()))).collect();
        b.send(json!({"t": "charExact", "age": age, "hero": hero, "key": key, "n": n, "colors": shown, "tex": texs}));
    });
}

/// Linkle's dyed textures for one age (the launcher's own dye), and adult hair from the colour tool.
fn linkle_preview(b: &Backend, g: &Path, age: &str, colors: &[(String, String)], cancel: &Cancel) -> Result<Vec<(String, Picture)>> {
    let mut maps = Vec::new();
    if colors.is_empty() {
        return Ok(maps);
    }
    let Some(m) = linkle::find(b.rando().manager(), g) else { return Ok(maps) };
    cancel.check()?;
    {
        let her: Arc<dyn IGameSource> = Arc::new(linkle::source(&m, g)?);
        let zs = Zs::new(her.clone());
        for (tex, (_, _, prev)) in linkle::dye(her.as_ref(), &zs, age, colors)? {
            put_map(&mut maps, tex, prev);
        }
    }
    if age == "adult" && b.link_colors().tool().have() {
        if let Some((_, hair)) = colors.iter().find(|(k, _)| k == "hair") {
            let only = [("hair".to_string(), hair.clone())];
            for (tex, t) in b.link_colors().preview(g, &only, cancel)? {
                if tex == "Mt_Hairs_Player_Adult_Alb" {
                    put_map(&mut maps, tex, t);
                }
            }
        }
    }
    Ok(maps)
}

fn char_hero(b: &Arc<Backend>, to: Option<&str>) {
    let Some(to @ ("link" | "linkle")) = to else { return };
    if hero(b) == to {
        return;
    }
    change_choice(b, |c| c.hero = to.to_string());
    b.send_char();
    if to == "link" || b.game_dir().is_some_and(|g| linkle::find(b.rando().manager(), &g).is_some()) {
        char_preview_soon(b, "child", 0);
        char_preview_soon(b, "adult", 0);
    }
}

fn char_linkle_ask(b: &Backend) {
    b.ask(
        "Get Linkle",
        &format!(
            "<p><b>{}</b> by <b>{}</b> replaces Link with Linkle from Hyrule Warriors, young and adult, with her own voice, gear and \
             fairy, Liri.</p><p>It is downloaded from its page on GameBanana (about 320 MB) into your mods folder, as the Mods page \
             does. It is the author's work: Triforce only installs it and switches it on and off.</p>",
            h(linkle::NAME),
            h(linkle::AUTHOR)
        ),
        "char.linkle.go",
        &[("no", "Not now", false), ("go", "Download", true)],
        None,
    );
}

/// The line under Linkle's row while she downloads.
fn linkle_line(fraction: f64) -> String {
    if fraction >= 1.0 {
        "Unpacking".to_string()
    } else {
        format!("Downloading, {} %", (fraction * 100.0) as i32)
    }
}

fn char_linkle_get(b: &Arc<Backend>) -> Result<()> {
    let st = &b.character;
    let Some(g) = b.game_dir() else { return Ok(()) };
    if st.linkle_getting.compare_exchange(false, true, Ordering::SeqCst, Ordering::SeqCst).is_err() {
        return Ok(());
    }
    *lock(&st.linkle_progress) = (0.0, "Asking GameBanana".to_string());
    b.send_char();
    let r = (|| -> Result<()> {
        // (the Mods page's agent: GameBanana's API and its file server)
        let http = GameBanana::create();
        let d = GameBanana::new(Some(http.clone())).details(linkle::GAME_BANANA_ID as i32, false, &Cancel::none())?;
        if d.files.is_empty() {
            return Err(ModsException("Its GameBanana page has no file to download.".to_string()).into());
        }
        let file = &d.files[d.default_file(false)];
        let card = GbMod {
            id: linkle::GAME_BANANA_ID as i32,
            wip: false,
            name: linkle::NAME.to_string(),
            author: linkle::AUTHOR.to_string(),
            category: String::new(),
            page: Some(linkle::PAGE.to_string()),
            likes: 0,
            views: 0,
            updated: 0,
            thumb_url: None,
        };
        let last = Mutex::new(None::<Instant>);
        let progress = |p: DownloadProgress| {
            *lock(&st.linkle_progress) = (p.fraction, linkle_line(p.fraction));
            {
                let mut last = lock(&last);
                if last.is_some_and(|t| t.elapsed() < Duration::from_millis(500)) {
                    return;
                }
                *last = Some(Instant::now());
            }
            b.send_char();
        };
        GameBananaInstaller::new(&b.ctx, None).install(&http, &card, file, &g, Some(&progress), &Cancel::none())?;
        b.toast("<b>&#9670;</b> Linkle is in your mods folder", Some("success"));
        char_hero(b, Some("linkle"));
        Ok(())
    })();
    if let Err(e) = r {
        log::write(&format!("character: linkle: {e:?}"));
        b.toast(&format!("Linkle could not be downloaded: {}", h(&e.to_string())), Some("error"));
    }
    lock(&st.linkle_progress).1 = String::new();
    st.linkle_getting.store(false, Ordering::SeqCst);
    b.send_char();
    Ok(())
}

/// The toast after Apply: the colours are in, and which other mods show over them.
fn applied_text(others: &[String]) -> String {
    format!(
        "<b>&#9670;</b> Link's colors are in your game · every save, the next time you play{}",
        if others.is_empty() { String::new() } else { format!(" · they show over {}", h(&others.join(", "))) }
    )
}

fn char_apply(b: &Arc<Backend>) -> Result<()> {
    let st = &b.character;
    let Some(g) = b.game_dir() else { return Ok(()) };
    if !b.link_colors().tool().have() {
        char_install_ask(b);
        return Ok(());
    }
    if b.randomizer.updating.load(Ordering::SeqCst) {
        b.toast("Wait for OOTRR's update on the Randomizer page to finish.", Some("error"));
        return Ok(());
    }
    if st.applying.compare_exchange(false, true, Ordering::SeqCst, Ordering::SeqCst).is_err() {
        return Ok(());
    }
    let choice = with_choice(b, |c| c.clone());
    st.busy.store(true, Ordering::SeqCst);
    *lock(&st.line) = "Getting ready".to_string();
    b.send_char();
    let cancel = Cancel::new();
    *lock(&st.apply_cts) = Some(cancel.clone());
    let progress = |l: &str| {
        *lock(&st.line) = l.to_string();
        b.send_char();
    };
    match b.link_colors().apply(&g, &choice, Some(&progress), &cancel) {
        Ok(None) => b.toast("Link wears the game's own colors again", Some("success")),
        Ok(Some(_)) => {
            b.toast(&applied_text(&b.link_colors().others(&g)), Some("success"));
            b.sfx("success");
        }
        Err(e) if is_cancelled(&e) => b.toast("Stopped: your game keeps the colors it had", None),
        Err(e) => {
            log::write(&format!("character: apply: {e:?}"));
            b.toast(&format!("The colors could not be applied: {}", h(&e.to_string())), Some("error"));
        }
    }
    st.busy.store(false, Ordering::SeqCst);
    lock(&st.line).clear();
    *lock(&st.apply_cts) = None;
    st.applying.store(false, Ordering::SeqCst);
    b.send_char();
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_texture_file_is_its_size_then_its_pixels() {
        let f = tex_file(2, 1, &[1, 2, 3, 4, 5, 6, 7, 8]);
        assert_eq!(f, [2, 0, 0, 0, 1, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8]);
        assert_eq!(tex_file(0x0102, 0, &[]), [2, 1, 0, 0, 0, 0, 0, 0]);
    }

    #[test]
    fn only_the_pages_kinds_are_served() {
        assert!(served("scene/3.json") && served("tex/Mt_Body_Alb.bin") && served("mask/x.bin") && served("exact/adult/4/x.bin"));
        assert!(!served("../secret") && !served("scenes/1.json") && !served(""));
        assert_eq!(mime_of("scene/3.json"), "application/json");
        assert_eq!(mime_of("scene/3.bin"), "application/octet-stream");
    }

    #[test]
    fn the_textures_a_look_still_needs() {
        let info = json!({"parts": [
            {"alb": "A_Alb", "nrm": "A_Nrm", "ao": null},
            {"alb": "A_Alb", "emc": "B_Emc", "grey": "G_Gn3"},
            {"lut": 3},
            {"alb": "Iris_Alb", "sclera": "Sclera_Alb", "irismask": "Mask_Gn3", "iris": 1.92},
        ]});
        let have: HashSet<String> = ["A_Nrm".to_string()].into_iter().collect();
        // (in each part the roles' order, the C#'s: grey before emc; each name once; what the page has, and nulls and numbers,
        // left out; ((12-05)) an eye's sclera and iris mask)
        assert_eq!(wanted_textures(&info, &have), ["A_Alb", "G_Gn3", "B_Emc", "Iris_Alb", "Sclera_Alb", "Mask_Gn3"]);
        assert!(wanted_textures(&json!({}), &have).is_empty());
        assert_eq!(max_texture("A_Alb"), link_scene::MAX_TEXTURE);
        assert_eq!(max_texture("Mask_Gn3"), link_scene::MAX_TEXTURE / 2);
        assert_eq!(max_texture("A_Nrm"), link_scene::MAX_TEXTURE / 2);
    }

    #[test]
    fn floats_are_written_as_dotnet_writes_them() {
        assert_eq!(floats(&[0.1, 1.5, 0.62, 1.0]).to_string(), "[0.1,1.5,0.62,1.0]");
        assert_eq!(float(f32::NAN), Value::Null);
    }

    #[test]
    fn the_calibrations_name() {
        // (.NET: Convert.ToHexString(SHA256.HashData(UTF8("abc")))[..16].ToLowerInvariant())
        assert_eq!(stamp_of("abc"), "ba7816bf8f01cfea");
        assert_eq!(lower_invariant(r"C:\Games\TRIFORCE"), r"c:\games\triforce");
        assert_eq!(lower_invariant("İ"), "i", "the simple lower case");
        assert_eq!(utc_ticks(UNIX_EPOCH), 621_355_968_000_000_000);
        assert_eq!(utc_ticks(UNIX_EPOCH + Duration::from_nanos(1_234)), 621_355_968_000_000_012);
    }

    #[test]
    fn linkles_line_and_the_apply_toast() {
        assert_eq!(linkle_line(0.0), "Downloading, 0 %");
        assert_eq!(linkle_line(0.999), "Downloading, 99 %");
        assert_eq!(linkle_line(1.0), "Unpacking");
        assert_eq!(applied_text(&[]), "<b>&#9670;</b> Link's colors are in your game · every save, the next time you play");
        assert_eq!(
            applied_text(&["A & B".to_string(), "C".to_string()]),
            "<b>&#9670;</b> Link's colors are in your game · every save, the next time you play · they show over A &amp; B, C"
        );
    }

    #[test]
    fn maps_keep_their_order_and_one_per_texture() {
        let mut maps = Vec::new();
        put_map(&mut maps, "b".into(), (1, 1, vec![1]));
        put_map(&mut maps, "a".into(), (1, 1, vec![2]));
        put_map(&mut maps, "b".into(), (1, 1, vec![3]));
        assert_eq!(maps, [("b".to_string(), (1, 1, vec![3])), ("a".to_string(), (1, 1, vec![2]))]);
    }
}
