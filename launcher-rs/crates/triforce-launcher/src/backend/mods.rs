//! The Mods page (DESIGN 6 Mods, research/02 7): Browse = GameBanana's section for this game (public read calls only, and the
//! downloads the player asks for), Yours = the game folder's mods folder as the game finds it (ModManager). Installing,
//! updating, switching on and off and removing; a kit (Kits: Squadala only) is installed into kits\ and started. Code patches
//! are built into the game, so a change of those says the game must be built again, and how long that takes
//! (C#: App/Backend.Mods.cs).
use super::{h, Backend, Registry};
use crate::log;
use anyhow::Result;
use serde_json::{json, Value};
use std::collections::{HashMap, HashSet, VecDeque};
use std::path::{Path, MAIN_SEPARATOR};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, OnceLock};
use std::time::{Duration, Instant};
use tf_features::mods::hyrule_survivors as hs;
use tf_features::mods::{kits, GameBanana, GameBananaInstaller, GbDetails, GbFile, GbMod};
use tf_logic::build::build_times::{build_estimator, BuildHistory};
use tf_logic::gpu::gpus;
use tf_logic::guard::DownloadProgress;
use tf_logic::mods::mod_manager::ModManager;
use tf_logic::mods::mods::{self as mods_fn, Mod};
use tf_logic::Cancel;

pub(crate) struct State {
    gb: OnceLock<GameBanana>,
    /// (C#: modsGate and what it guards)
    gate: Mutex<Listing>,
    /// "browse" | "mine"
    tab: Mutex<&'static str>,
    details: Mutex<HashMap<String, GbDetails>>,
    /// What is being worked on: the item's id and the line under its name meanwhile.
    busy: Mutex<HashMap<String, String>>,
    rebuild_time: Mutex<Option<String>>,
    /// ((Triforce, 11-26) set while a GameBanana file is installed: two at once shared the mods folder's download folder,
    /// and the second took away the first one's download and the version it had moved aside)
    pub(crate) installing: AtomicBool,
}

#[derive(Default)]
struct Listing {
    query: String,
    page: i32,
    gen: i32,
    name_filter: bool,
    more: bool,
    loaded: bool,
    error: Option<String>,
    cards: Vec<GbMod>,
}

impl Default for State {
    fn default() -> State {
        State {
            gb: OnceLock::new(),
            gate: Mutex::new(Listing::default()),
            tab: Mutex::new("browse"),
            details: Mutex::new(HashMap::new()),
            busy: Mutex::new(HashMap::new()),
            rebuild_time: Mutex::new(None),
            installing: AtomicBool::new(false),
        }
    }
}

fn lock<T>(m: &Mutex<T>) -> std::sync::MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

fn s<'a>(m: &'a Value, k: &str) -> Option<&'a str> {
    m.get(k).and_then(|v| v.as_str())
}

/// GameBanana, made the first time the page asks (C#: Gb).
fn gb(b: &Backend) -> &GameBanana {
    b.mods.gb.get_or_init(|| GameBanana::new(None))
}

/// int.TryParse as the C# read an id: the number, white space around it allowed.
fn dotnet_int(s: &str) -> Option<i32> {
    s.trim_matches(|c: char| c == ' ' || ('\t'..='\r').contains(&c)).parse().ok()
}

/// A link as the page may use it: https only.
fn https(u: Option<&str>) -> Option<String> {
    u.filter(|u| u.starts_with("https://")).map(str::to_string)
}

pub(super) fn register(r: &mut Registry) {
    r.on_async("mods.list", |b, m| mods_list(b, s(m, "tab").unwrap_or("browse"), s(m, "q").unwrap_or("")));
    r.on_async("mods.more", |b, _| {
        mods_more(b);
        Ok(())
    });
    r.on_async("mods.main", |b, m| mods_main(b, s(m, "id")));
    r.on_async("mods.file", |b, m| {
        mods_file_chosen(b, s(m, "id"), s(m, "ctx"));
        Ok(())
    });
    r.on("mods.remove", |b, m| {
        mods_remove(b, s(m, "id"));
        Ok(())
    });
    r.on("mods.page", |b, m| {
        let id = s(m, "id").unwrap_or("");
        let url = card_of(b, id)
            .and_then(|c| c.page)
            .or_else(|| {
                let g = b.game_dir()?;
                b.mine_mods(&g, false).into_iter().find(|x| format!("m:{}", x.rel) == id).and_then(|x| x.info.and_then(|i| i.page))
            })
            .or_else(|| kit_info(b, id).and_then(|k| k.page));
        if let Some(url) = url {
            b.open_link(&url);
        }
        Ok(())
    });
}

impl Backend {
    /// ((Triforce, 11-26) A build or an update reads the mods folder (and records which code patches it built in): no mod
    /// changes meanwhile. Says so and is true when refused (C#: RefusedWhileBuilding).
    pub(crate) fn refused_while_building(&self) -> bool {
        if !self.work_busy() {
            return false;
        }
        self.toast("Wait for the build to end: it reads the mods folder.", Some("error"));
        send_mods(self);
        true
    }

    /// The game folder's mods (C#: MineMods; its catch has nothing to catch here: the list skips what it cannot read).
    pub(crate) fn mine_mods(&self, game: &Path, carried: bool) -> Vec<Mod> {
        ModManager::new(&self.ctx).list_game(game, carried)
    }

    /// Do the mods' code patches wait for a build (C#: SafeNeedsRebuild; nothing to catch here either).
    pub(crate) fn safe_needs_rebuild(&self, game: &Path) -> bool {
        ModManager::new(&self.ctx).needs_rebuild(game)
    }

    /// "about 12 minutes" (this PC's last update build) or a stated range, as the home says it.
    pub(crate) fn rebuild_time(&self) -> String {
        let mut kept = lock(&self.mods.rebuild_time);
        if let Some(t) = kept.as_ref() {
            return t.clone();
        }
        let t = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
            let threads = std::thread::available_parallelism().map(|n| n.get()).unwrap_or(1);
            let est = build_estimator::estimate(
                &BuildHistory::load(&self.ctx.work_folder()),
                true,
                threads,
                gpus::main().map(|g| g.vendor),
                self.ctx.is_windows(),
            );
            lower_about(&est.text())
        }))
        .unwrap_or_else(|_| "about 5 to 60 minutes".to_string());
        *kept = Some(t.clone());
        t
    }
}

/// "About 12 minutes" as the middle of a sentence: "about 12 minutes".
fn lower_about(t: &str) -> String {
    match t.strip_prefix("About ") {
        Some(rest) => format!("about {rest}"),
        None => t.to_string(),
    }
}

fn card_key(m: &GbMod) -> String {
    format!("gb:{}:{}", if m.wip { "w" } else { "m" }, m.id)
}

fn card_of(b: &Backend, id: &str) -> Option<GbMod> {
    lock(&b.mods.gate).cards.iter().find(|c| card_key(c) == id).cloned()
}

// ---------------- lists ----------------
fn mods_list(b: &Arc<Backend>, tab: &str, q: &str) -> Result<()> {
    let tab = if tab == "mine" { "mine" } else { "browse" };
    *lock(&b.mods.tab) = tab;
    if tab == "mine" {
        send_mods(b);
        return Ok(());
    }
    let (gen, query) = {
        let mut g = lock(&b.mods.gate);
        g.gen += 1;
        g.query = q.trim().to_string();
        g.error = None;
        (g.gen, g.query.clone())
    };
    // (C#: HttpRequestException, TaskCanceledException, JsonException, IOException: what asking GameBanana can meet)
    let got = if query.is_empty() { gb(b).list(1, &Cancel::none()) } else { gb(b).search(&query, 1, false, &Cancel::none()) };
    match got {
        Ok(page) => {
            let mut g = lock(&b.mods.gate);
            if gen != g.gen {
                return Ok(());
            }
            g.more = !page.complete && !page.mods.is_empty();
            g.cards = page.mods;
            g.page = 1;
            g.name_filter = page.name_filter;
            g.loaded = true;
        }
        Err(e) => {
            {
                let mut g = lock(&b.mods.gate);
                if gen != g.gen {
                    return Ok(());
                }
                g.cards = Vec::new();
                g.more = false;
                g.loaded = false;
                g.error =
                    Some(format!("GameBanana could not be reached ({e}). Check this PC's connection and open the page again."));
            }
            log::write(&format!("mods: {e}"));
        }
    }
    if *lock(&b.mods.tab) != "browse" {
        return Ok(()); // (the player went to Yours meanwhile: the cards wait for Browse)
    }
    send_mods(b);
    fetch_details(b, gen);
    Ok(())
}

fn mods_more(b: &Arc<Backend>) {
    let (gen, next, q, name_filter) = {
        let g = lock(&b.mods.gate);
        if !g.more {
            return;
        }
        (g.gen, g.page + 1, g.query.clone(), g.name_filter)
    };
    let got = if q.is_empty() { gb(b).list(next, &Cancel::none()) } else { gb(b).search(&q, next, name_filter, &Cancel::none()) };
    match got {
        Ok(page) => {
            let mut g = lock(&b.mods.gate);
            if gen != g.gen {
                return;
            }
            let mut have: HashSet<String> = g.cards.iter().map(card_key).collect();
            g.more = !page.complete && !page.mods.is_empty();
            let new: Vec<GbMod> = page.mods.into_iter().filter(|m| have.insert(card_key(m))).collect();
            g.cards.extend(new);
            g.page = next;
        }
        Err(e) => {
            b.toast(&format!("GameBanana could not be reached ({}).", h(&e.to_string())), Some("error"));
            return;
        }
    }
    send_mods(b);
    fetch_details(b, gen);
}

/// Each card's details (its description and files: what a sheet shows, and whether an installed one has a newer file), four
/// at a time, then the list again.
fn fetch_details(b: &Backend, gen: i32) {
    let cards: VecDeque<GbMod> = {
        let g = lock(&b.mods.gate);
        let known = lock(&b.mods.details);
        g.cards.iter().filter(|c| !known.contains_key(&card_key(c))).cloned().collect()
    };
    if cards.is_empty() {
        return;
    }
    let queue = Mutex::new(cards);
    std::thread::scope(|scope| {
        for _ in 0..4 {
            scope.spawn(|| loop {
                let Some(c) = lock(&queue).pop_front() else { return };
                match gb(b).details(c.id, c.wip, &Cancel::none()) {
                    Ok(d) => {
                        lock(&b.mods.details).insert(card_key(&c), d);
                    }
                    Err(e) => log::write(&format!("mods: details of {}: {e}", c.id)),
                }
            });
        }
    });
    if gen == lock(&b.mods.gate).gen && *lock(&b.mods.tab) == "browse" {
        send_mods(b);
    }
}

fn send_mods(b: &Backend) {
    let state = match mods_state(b) {
        Ok(state) => state,
        Err(e) => {
            log::write(&format!("mods: {e:?}"));
            let tab = *lock(&b.mods.tab);
            json!({"tab": tab, "items": [], "more": false, "loaded": true, "note": h(&e.to_string())})
        }
    };
    b.send_state(json!({"mods": state}));
}

fn mods_state(b: &Backend) -> Result<Value> {
    let game = b.game_dir();
    let mut items = Vec::new();
    let mut note = String::new();
    let tab = *lock(&b.mods.tab);
    let (more, loaded);
    if tab == "browse" {
        let (cards, query) = {
            let g = lock(&b.mods.gate);
            more = g.more;
            loaded = g.loaded;
            if let Some(err) = &g.error {
                note = h(err);
            }
            (g.cards.clone(), g.query.clone())
        };
        let installer = GameBananaInstaller::new(&b.ctx, None);
        let inst = match &game {
            Some(g) => installer.installed(g),
            None => Vec::new(),
        };
        let local = match &game {
            Some(g) => b.mine_mods(g, false),
            None => Vec::new(),
        };
        for c in &cards {
            if c.id == hs::GB_ID && !c.wip {
                continue; // ((Triforce, 12-07) Hyrule Survivors: the Play page's, built by its author's installer (backend/hs.rs))
            }
            let key = card_key(c);
            let d = lock(&b.mods.details).get(&key).cloned();
            let kit = kits::find(c.wip, c.id).is_some();
            let hit = inst.iter().find(|i| i.id == c.id && i.wip == c.wip);
            let mut state = if hit.is_none() && d.as_ref().is_some_and(|d| d.files.is_empty()) {
                "page" // (nothing to download: its page only, no button)
            } else if kit {
                if hit.is_some() {
                    "start"
                } else {
                    "kit"
                }
            } else if hit.is_none() {
                "get"
            } else if d.is_some() && game.as_ref().is_some_and(|g| installer.state(g, c, d.as_ref()).1) {
                "update"
            } else if local.iter().any(|m| ours(m, c) && m.on) {
                "on"
            } else {
                "off"
            };
            let mut sub = [c.author.as_str(), c.category.as_str(), if c.wip { "work in progress" } else { "" }]
                .into_iter()
                .filter(|s| !s.is_empty())
                .collect::<Vec<_>>()
                .join(" · ");
            if let Some(busy) = lock(&b.mods.busy).get(&key) {
                state = "busy";
                sub = busy.clone();
            }
            items.push(json!({
                "id": key, "name": c.name, "sub": sub, "state": state,
                "img": https(c.thumb_url.as_deref()),
                "desc": d.as_ref().map(|d| describe(d, kit)),
                "page": https(c.page.as_deref()),
                "removable": !kit && hit.is_some() && state != "busy",
            }));
        }
        if loaded && cards.iter().all(|c| c.id == hs::GB_ID) && note.is_empty() {
            note = if !query.is_empty() {
                format!("Nothing on GameBanana matches “{}”.", h(&query))
            } else {
                "GameBanana lists no mods for this game right now.".to_string()
            };
        }
    } else {
        more = false;
        loaded = true;
        if let Some(game) = &game {
            for m in b.mine_mods(game, true) {
                if hs::is_it(&m) {
                    continue; // ((Triforce, 12-07) Hyrule Survivors: switched on the Play page (backend/hs.rs))
                }
                let key = format!("m:{}", m.rel);
                let mut parts = Vec::new();
                if let Some(a) = m.info.as_ref().and_then(|i| i.author.as_deref()).filter(|a| !a.is_empty()) {
                    parts.push(a.to_string());
                }
                parts.push(mods_fn::carries(&m));
                if let Some(off) = &m.off_above {
                    parts.push(format!("off with its folder {off}"));
                }
                let mut state = if m.on { "on" } else { "off" };
                let mut sub = parts.join(" · ");
                if let Some(busy) = lock(&b.mods.busy).get(&key) {
                    state = "busy";
                    sub = busy.clone();
                }
                let name = m.info.as_ref().and_then(|i| i.name.clone()).filter(|n| !n.is_empty()).unwrap_or_else(|| m.name.clone());
                let read = if m.built() {
                    "It changes the game's code, so the game is built again for it."
                } else {
                    "Its files are read when the game starts."
                };
                items.push(json!({
                    "id": key, "name": name, "sub": sub, "state": state, "img": thumb_of(b, &m),
                    "desc": format!("Its folder: mods{MAIN_SEPARATOR}{}. {read}", m.rel.replace('/', std::path::MAIN_SEPARATOR_STR)),
                    "page": https(m.info.as_ref().and_then(|i| i.page.as_deref())),
                    "removable": state != "busy",
                }));
            }
            for k in kits::ALL.iter() {
                let Some(info) = kit_info(b, &format!("kit:{}", k.id)) else { continue };
                let key = format!("gb:{}:{}", if k.wip { "w" } else { "m" }, k.id);
                let busy = lock(&b.mods.busy).get(&key).cloned();
                items.push(json!({
                    "id": format!("kit:{}", k.id), "name": info.name,
                    "sub": busy.clone().unwrap_or_else(|| format!("A program of its own, in kits{MAIN_SEPARATOR}{}", k.folder)),
                    "state": if busy.is_some() { "busy" } else { "start" }, "img": null,
                    "desc": "It runs beside the game in a window of its own. Start it, then follow its steps there.",
                    "page": info.page, "removable": false,
                }));
            }
            if items.is_empty() {
                note = format!(
                    "There are no mods in your mods folder yet. Install one from Browse, or put a mod's folder into {}.",
                    h(&mods_fn::folder_of(game).to_string_lossy())
                );
            }
        }
    }
    match &game {
        None => note = "Build the game first: mods go into its mods folder.".to_string(),
        Some(g) if b.safe_needs_rebuild(g) => {
            note = format!("Changes take effect after the game is built again: <b>{}</b>.", h(&b.rebuild_time()))
        }
        Some(_) => {}
    }
    Ok(json!({"tab": tab, "items": items, "more": more, "loaded": loaded, "note": note}))
}

/// A mod from GameBanana: its card's picture, when Browse has shown that card.
fn thumb_of(b: &Backend, m: &Mod) -> Option<String> {
    if !m.info.as_ref().is_some_and(|i| i.game_banana_id > 0) {
        return None;
    }
    let g = lock(&b.mods.gate);
    https(g.cards.iter().find(|c| ours(m, c)).and_then(|c| c.thumb_url.as_deref()))
}

fn ours(m: &Mod, c: &GbMod) -> bool {
    m.info.as_ref().is_some_and(|i| i.game_banana_id == c.id as i64 && i.wip == c.wip)
}

fn describe(d: &GbDetails, kit: bool) -> String {
    let text = d.text.trim();
    let mut files = match d.files.len() {
        0 => "No file to download.".to_string(),
        1 => format!("One file, {}.", size(d.files[0].bytes)),
        n => format!("{n} files to choose from."),
    };
    if kit {
        files.push_str(" It is installed beside the game and started in a window of its own.");
    }
    format!("{}{files}", if !text.is_empty() { format!("{text}\n\n") } else { String::new() })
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

/// A size as the page says it: "1.4 GB" (one decimal, halves away from zero as .NET's "0.0"), "12 MB", "640 KB" (at least 1).
pub(crate) fn size(b: i64) -> String {
    const GB: i64 = 1 << 30;
    const MB: i64 = 1 << 20;
    if b >= GB {
        format!("{:.1} GB", (b as f64 / GB as f64 * 10.0).round() / 10.0)
    } else if b >= MB {
        format!("{} MB", (round_even(b as f64 / MB as f64) as i64).max(1))
    } else {
        format!("{} KB", (round_even(b as f64 / 1024.0) as i64).max(1))
    }
}

/// An installed kit's triforce_kit.json: its name and page.
struct KitFile {
    name: String,
    page: Option<String>,
}

/// An installed kit's triforce_kit.json (None when that kit is not installed).
fn kit_info(b: &Backend, id: &str) -> Option<KitFile> {
    let g = b.game_dir()?;
    let n = dotnet_int(id.strip_prefix("kit:")?)?;
    let k = kits::ALL.iter().find(|x| x.id == n)?;
    let file = g.join("kits").join(k.folder).join("triforce_kit.json");
    if !file.is_file() {
        return None;
    }
    let text = std::fs::read_to_string(&file).ok()?;
    kit_file(&text, k.folder)
}

/// A kit file's name (its folder's when it has none) and https page; None when it is not a JSON object.
fn kit_file(text: &str, folder: &str) -> Option<KitFile> {
    let r: Value = serde_json::from_str(text.trim_start_matches('\u{feff}')).ok()?;
    let r = r.as_object()?;
    let str_of = |p: &str| r.get(p).and_then(|v| v.as_str());
    let name = str_of("name").filter(|n| !n.is_empty()).unwrap_or(folder).to_string();
    Some(KitFile { name, page: https(str_of("page")) })
}

// ---------------- changes ----------------
fn mods_main(b: &Arc<Backend>, id: Option<&str>) -> Result<()> {
    let Some(id) = id else { return Ok(()) };
    let Some(game) = b.game_dir() else {
        b.toast("Build the game first: mods go into its mods folder.", Some("error"));
        return Ok(());
    };
    if lock(&b.mods.busy).contains_key(id) || b.refused_while_building() {
        return Ok(());
    }
    if id.starts_with("m:") {
        let Some(m) = b.mine_mods(&game, true).into_iter().find(|m| format!("m:{}", m.rel) == id) else {
            b.toast("That mod is no longer in the mods folder.", Some("error"));
            send_mods(b);
            return Ok(());
        };
        let on = !m.on;
        switch(b, &game, &[m], on);
        return Ok(());
    }
    let card = if let Some(n) = id.strip_prefix("kit:") {
        let Some(k) = dotnet_int(n).and_then(|n| kits::ALL.iter().find(|x| x.id == n)) else { return Ok(()) };
        let info = kit_info(b, id);
        GbMod {
            id: k.id,
            wip: k.wip,
            name: info.as_ref().map(|i| i.name.clone()).unwrap_or_else(|| k.folder.to_string()),
            author: String::new(),
            category: String::new(),
            page: info.and_then(|i| i.page),
            likes: 0,
            views: 0,
            updated: 0,
            thumb_url: None,
        }
    } else {
        match card_of(b, id) {
            Some(c) => c,
            None => return Ok(()),
        }
    };
    let key = card_key(&card);
    let kit = kits::find(card.wip, card.id).is_some();
    if !kit {
        // (installed and current: the main button switches it)
        let installer = GameBananaInstaller::new(&b.ctx, None);
        let hit = installer.installed(&game).into_iter().any(|i| i.id == card.id && i.wip == card.wip);
        let known = lock(&b.mods.details).get(&key).cloned();
        if hit && !(known.is_some() && installer.state(&game, &card, known.as_ref()).1) {
            let folders: Vec<Mod> = b.mine_mods(&game, true).into_iter().filter(|m| ours(m, &card)).collect();
            let any_on = folders.iter().any(|m| m.on);
            let list: Vec<Mod> =
                if any_on { folders.into_iter().filter(|m| m.on).collect() } else { folders.into_iter().take(1).collect() };
            switch(b, &game, &list, !any_on);
            return Ok(());
        }
    }
    let known = lock(&b.mods.details).get(&key).cloned();
    let d = match known {
        Some(d) => d,
        None => match gb(b).details(card.id, card.wip, &Cancel::none()) {
            Ok(d) => {
                lock(&b.mods.details).insert(key.clone(), d.clone());
                d
            }
            // (C#: HttpRequestException, TaskCanceledException, JsonException)
            Err(e) => {
                b.toast(&format!("GameBanana could not be reached ({}).", h(&e.to_string())), Some("error"));
                return Ok(());
            }
        },
    };
    if d.files.is_empty() {
        b.toast("This one has no file to download on GameBanana.", Some("error"));
        return Ok(());
    }
    if !kit && d.files.len() > 1 {
        let first = d.default_file(false);
        b.choice(
            "Which file?",
            Some(&format!("<b>{}</b> comes as {} files. Most players want just one.", h(&card.name), d.files.len())),
            "mods.file",
            d.files.iter().enumerate().map(|(i, f)| {
                let more = if !f.description.is_empty() { format!(" · {}", f.description) } else { String::new() };
                (i.to_string(), f.name.clone(), Some(format!("{}{more}", size(f.bytes))), i == first)
            }),
            "Install",
            Some(&key),
        );
        return Ok(());
    }
    install(b, &game, &card, &d.files[d.default_file(kit)]);
    Ok(())
}

fn mods_file_chosen(b: &Arc<Backend>, id: Option<&str>, key: Option<&str>) {
    let (Some(id), Some(key)) = (id, key) else { return };
    let Some(game) = b.game_dir() else { return };
    let Some(i) = dotnet_int(id) else { return };
    let Some(card) = card_of(b, key) else { return };
    let Some(d) = lock(&b.mods.details).get(key).cloned() else { return };
    if i < 0 || i as usize >= d.files.len() {
        return;
    }
    install(b, &game, &card, &d.files[i as usize]);
}

fn install(b: &Arc<Backend>, game: &Path, card: &GbMod, file: &GbFile) {
    let key = card_key(card);
    if b.refused_while_building() {
        return;
    }
    if b.mods.installing.compare_exchange(false, true, Ordering::SeqCst, Ordering::SeqCst).is_err() {
        b.toast("One download at a time: wait for the one on its way.", Some("error"));
        return;
    }
    {
        let mut busy = lock(&b.mods.busy);
        if busy.contains_key(&key) {
            drop(busy);
            b.mods.installing.store(false, Ordering::SeqCst);
            return;
        }
        busy.insert(key.clone(), format!("Downloading {}", size(file.bytes)));
    }
    // (C#: finally: the item and the one download free again whatever happens, a panic included, and the list again)
    struct Done<'a>(&'a Backend, &'a str);
    impl Drop for Done<'_> {
        fn drop(&mut self) {
            lock(&self.0.mods.busy).remove(self.1);
            self.0.mods.installing.store(false, Ordering::SeqCst);
            send_mods(self.0);
        }
    }
    let _done = Done(b, &key);
    send_mods(b);
    let last: Mutex<Option<Instant>> = Mutex::new(None);
    let progress = |p: DownloadProgress| {
        {
            let mut last = lock(&last);
            if last.is_some_and(|t| t.elapsed() < Duration::from_millis(700)) {
                return;
            }
            *last = Some(Instant::now());
        }
        let line = if p.fraction >= 1.0 {
            "Unpacking".to_string()
        } else {
            format!("Downloading, {} % of {}", (p.fraction * 100.0) as i32, size(if p.total > 0 { p.total } else { file.bytes }))
        };
        lock(&b.mods.busy).insert(key.clone(), line);
        send_mods(b);
    };
    let installer = GameBananaInstaller::new(&b.ctx, None);
    // (C#: ModsException, InvalidOperationException, HttpRequestException, IOException, UnauthorizedAccessException,
    // TaskCanceledException: what an install can meet)
    // (C#: the page's one HttpClient; here an agent made as GameBanana makes its own)
    match installer.install(&GameBanana::create(), card, file, game, Some(&progress), &Cancel::none()) {
        Ok(msg) => {
            b.toast(&h(&msg), Some("success"));
            b.link_colors().follow(game); // ((Triforce, 12-05) (an update of Linkle's mod: her colours as she is))
        }
        Err(e) => {
            log::write(&format!("mods: install {}: {e:?}", card.id));
            b.toast(&h(&e.to_string()), Some("error"));
        }
    }
}

/// A mod's name as the page shows it: its info's, else its folder's own.
fn mod_name(m: &Mod) -> String {
    m.info.as_ref().and_then(|i| i.name.clone()).filter(|n| !n.is_empty()).unwrap_or_else(|| m.name.clone())
}

fn switch(b: &Backend, game: &Path, list: &[Mod], on: bool) {
    if list.is_empty() {
        return;
    }
    let mm = ModManager::new(&b.ctx);
    let folder = mods_fn::folder_of(game);
    // (C#: ModsException, InvalidOperationException, IOException)
    match list.iter().try_for_each(|m| mm.set_on(&folder, m, on, None).map(|_| ())) {
        Ok(()) => b.toast(&format!("<b>{}</b> is {}.", h(&mod_name(&list[0])), if on { "on" } else { "off" }), Some("success")),
        Err(e) => b.toast(&h(&e.to_string()), Some("error")),
    }
    b.link_colors().follow(game); // ((Triforce, 12-05) Linkle's colours go off and on with her mod (LinkColors.follow))
    send_mods(b);
}

fn mods_remove(b: &Arc<Backend>, id: Option<&str>) {
    let Some(id) = id else { return };
    let Some(game) = b.game_dir() else { return };
    if b.refused_while_building() {
        return;
    }
    let all = b.mine_mods(&game, true);
    let list: Vec<Mod> = if id.starts_with("m:") {
        all.into_iter().filter(|m| format!("m:{}", m.rel) == id).collect()
    } else if let Some(card) = card_of(b, id) {
        all.into_iter().filter(|m| ours(m, &card)).collect()
    } else {
        return;
    };
    if list.is_empty() {
        b.toast("That mod is no longer in the mods folder.", Some("error"));
        send_mods(b);
        return;
    }
    let mm = ModManager::new(&b.ctx);
    let folder = mods_fn::folder_of(&game);
    // (deepest first: a mod inside another's folder goes before the folder it is in)
    let mut deepest: Vec<&Mod> = list.iter().collect();
    deepest.sort_by_key(|m| std::cmp::Reverse(m.rel.encode_utf16().count()));
    // (C#: ModsException, InvalidOperationException, IOException)
    match deepest.into_iter().try_for_each(|m| mm.remove(&folder, m).map(|_| ())) {
        Ok(()) => b.toast(
            &format!(
                "<b>{}</b> is removed. Its folder is kept in mods{MAIN_SEPARATOR}{}, should you want it back.",
                h(&mod_name(&list[0])),
                mods_fn::REMOVED
            ),
            Some("success"),
        ),
        Err(e) => b.toast(&h(&e.to_string()), Some("error")),
    }
    b.link_colors().follow(&game); // ((Triforce, 12-05) Linkle taken away: her colours go off)
    send_mods(b);
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sizes_are_said_as_the_csharp_said_them() {
        assert_eq!(size(0), "1 KB");
        assert_eq!(size(512), "1 KB", "halves to even: 0.5 is 0, then at least 1");
        assert_eq!(size(1536), "2 KB");
        assert_eq!(size(2560), "2 KB", "2.5 KB: halves to even");
        assert_eq!(size(1 << 20), "1 MB");
        assert_eq!(size(5 * (1 << 20) + (1 << 19)), "6 MB", "5.5 MB: halves to even");
        assert_eq!(size(1 << 30), "1.0 GB");
        assert_eq!(size((1i64 << 30) + (1i64 << 28)), "1.3 GB", "1.25 GB: \"0.0\" rounds halves away from zero");
        assert_eq!(size(3 * (1i64 << 30) / 2), "1.5 GB");
    }

    #[test]
    fn the_estimate_reads_in_a_sentence() {
        assert_eq!(lower_about("About 12 minutes"), "about 12 minutes");
        assert_eq!(lower_about("1 to 2 hours"), "1 to 2 hours");
    }

    #[test]
    fn kit_files_are_read_as_the_csharp_read_them() {
        let k = kit_file("\u{feff}{\"name\":\"Squadala co-op\",\"page\":\"https://gamebanana.com/wips/105323\"}", "Squadala").unwrap();
        assert_eq!(k.name, "Squadala co-op");
        assert_eq!(k.page.as_deref(), Some("https://gamebanana.com/wips/105323"));
        let k = kit_file("{\"name\":\"\",\"page\":\"http://example.com\"}", "Squadala").unwrap();
        assert_eq!(k.name, "Squadala", "an empty name: the folder's");
        assert_eq!(k.page, None, "http: no page");
        let k = kit_file("{\"name\":5}", "Squadala").unwrap();
        assert_eq!(k.name, "Squadala");
        assert!(kit_file("[1]", "Squadala").is_none(), "not an object");
        assert!(kit_file("{", "Squadala").is_none());
    }
}
