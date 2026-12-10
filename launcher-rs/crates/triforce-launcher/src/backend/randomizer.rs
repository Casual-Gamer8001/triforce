//! ((Triforce, 11-25) The Randomizer page: OOTRR (tf_features Ootrr, downloaded on first use and checked against its pinned
//! SHA-256) makes seeds of the game that can be beaten, from OOTRR's own settings (its settings-dump: groups, presets, what
//! depends on what), into the game folder's mods folder (tf_features Randomizer). New seed: a preset or any setting, the
//! seed's text, cosmetics, a pasted settings string. Your seeds: one on at a time, its spoiler log (asked first), its settings
//! string, removed to mods\.removed as the Mods page does. ((Triforce, 12-05) And OOTRR's own updates: the page asks GitHub for
//! its newest release (once a day when it opens, or when asked) and offers it; Update takes it in place of the one in use
//! (tf_features OotrrUpdates), and the built-in one stays the way back.) (C#: App/Backend.Randomizer.cs)
use super::core::refresh_home;
use super::{character, h, Backend, Registry};
use crate::log;
use anyhow::Result;
use serde_json::{json, Map, Value};
use std::path::Path;
use std::sync::atomic::{AtomicBool, AtomicI32, Ordering};
use std::sync::{Arc, Mutex, MutexGuard, OnceLock, TryLockError};
use std::time::{Duration, Instant};
use tf_features::randomizer::randomizer::MAX_SEED;
use tf_features::randomizer::{
    JsonObject, Ootrr, OotrrError, OotrrRelease, OotrrUpdates, RandoChoices, RandoCosmetics, RandoSchema, RandoSeed, RandoState,
    Randomizer,
};
use tf_logic::cancel::is_cancelled;
use tf_logic::guard::download::{create_http, DownloadProgress};
use tf_logic::mods::mods::{folder_of, REMOVED};
use tf_logic::Cancel;

#[derive(Default)]
pub(crate) struct State {
    /// The randomizer (C#: rando, made at first use; made anew when OOTRR changes).
    rando: Mutex<Option<Arc<Randomizer>>>,
    schema: Mutex<Option<Arc<RandoSchema>>>,
    choices: Mutex<RandoChoices>,
    /// randoGate: the settings' values as the page has them, and one save of the choices at a time.
    values: Mutex<JsonObject>,
    schema_v: AtomicI32,
    loaded: AtomicBool,
    schema_sent: AtomicBool,
    /// A seed being made: its Stop.
    cts: Mutex<Option<Cancel>>,
    line: Mutex<String>,
    /// OOTRR being downloaded (randoToolBusy; the Character page shows it too).
    pub(crate) tool_busy: AtomicBool,
    /// (randoToolFrac, randoToolLine)
    pub(crate) tool_progress: Mutex<(f64, String)>,
    /// What OOTRR says against the settings as they are (Randomizer::check), None when it can make them.
    problem: Mutex<Option<String>>,
    check_cts: Mutex<Option<Cancel>>,
    check_gate: Mutex<()>,
    /// Why OOTRR's settings could not be read (the page offers to try again), None when they were or no try was made.
    schema_error: Mutex<Option<String>>,
    schema_gate: Mutex<()>,
    /// Set while a seed is made / OOTRR is downloaded: two clicks (each command runs on a worker of its own) start one.
    making: AtomicBool,
    installing: AtomicBool,
    // ((Triforce, 12-05) OOTRR's updates: the newest release known (asked, or the kept answer), when it was asked, and an update
    // as it runs (one at a time), its line and its result)
    updates: OnceLock<OotrrUpdates>,
    latest: Mutex<Option<OotrrRelease>>,
    checked: Mutex<Option<chrono::DateTime<chrono::Utc>>>,
    checked_read: AtomicBool,
    checking: AtomicBool,
    upd_bad: AtomicBool,
    pub(crate) updating: AtomicBool,
    /// (randoUpdFrac, randoUpdLine)
    upd_progress: Mutex<(f64, String)>,
    upd_result: Mutex<String>,
    upd_cts: Mutex<Option<Cancel>>,
}

fn lock<T>(m: &Mutex<T>) -> MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

fn s<'a>(m: &'a Value, k: &str) -> Option<&'a str> {
    m.get(k).and_then(|v| v.as_str())
}

/// SemaphoreSlim.WaitAsync(token): the gate, or None once the work is stopped while it waits.
fn lock_cancellable<'a>(m: &'a Mutex<()>, cancel: &Cancel) -> Option<MutexGuard<'a, ()>> {
    loop {
        if cancel.is_cancelled() {
            return None;
        }
        match m.try_lock() {
            Ok(g) => return Some(g),
            Err(TryLockError::Poisoned(p)) => return Some(p.into_inner()),
            Err(TryLockError::WouldBlock) => std::thread::sleep(Duration::from_millis(20)),
        }
    }
}

/// Math.Round: a half goes to the even neighbour.
fn round_even(x: f64) -> f64 {
    let r = x.round();
    if (x - x.trunc()).abs() == 0.5 && r % 2.0 != 0.0 {
        r - x.signum()
    } else {
        r
    }
}

/// A size as the pages say it (C#: Backend.Mods' Size, shared with the Character page): "1.4 GB" (one decimal, halves away
/// from zero as .NET's "0.0"), "12 MB", "640 KB" (at least 1).
pub(super) fn size(b: i64) -> String {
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

/// A text's length as .NET counts it (UTF-16 units).
fn units(s: &str) -> usize {
    s.encode_utf16().count()
}

/// Substring(0, max) in UTF-16 units (a pair is not split).
fn cut(s: &str, max: usize) -> &str {
    let mut n = 0;
    for (i, c) in s.char_indices() {
        n += c.len_utf16();
        if n > max {
            return &s[..i];
        }
    }
    s
}

/// The seed's text as typed: no control characters, no longer than a seed may be; true when it was cut.
fn seed_text(text: &str) -> (String, bool) {
    let t: String = text.chars().filter(|c| !c.is_control()).collect();
    let t = t.trim();
    if units(t) > MAX_SEED {
        return (cut(t, MAX_SEED).trim().to_string(), true);
    }
    (t.to_string(), false)
}

fn is_ootrr(e: &anyhow::Error) -> bool {
    e.chain().any(|c| c.is::<OotrrError>())
}

/// What a seed's line under its name says: on or off, its preset, when it was made, OOTRR's version, the folder that switches
/// it off.
fn seed_sub(x: &RandoSeed) -> String {
    let mut parts = vec![if x.mod_.on { "On" } else { "Off" }.to_string()];
    if !x.preset.is_empty() {
        parts.push(x.preset.clone());
    }
    if let Some(d) = x.made {
        parts.push(format!("made {}", d.with_timezone(&chrono::Local).format("%-d %b %Y, %H:%M")));
    }
    if !x.version.is_empty() {
        parts.push(format!("OOTRR {}", x.version));
    }
    if let Some(above) = &x.mod_.off_above {
        parts.push(format!("off with its folder {above}"));
    }
    parts.join(" · ")
}

fn seed_cos(c: &RandoCosmetics) -> String {
    let parts = [
        if c.music != "off" { format!("music {}", c.music) } else { String::new() },
        if c.sfx != "off" { format!("sounds {}", c.sfx) } else { String::new() },
        if c.colors != "off" { format!("colors {}", c.colors) } else { String::new() },
    ];
    parts.into_iter().filter(|t| !t.is_empty()).collect::<Vec<_>>().join(", ")
}

/// The toast after a seed is made: it is on, and which mods that are on win some of its files.
fn made_text(seed: &str, wins: &[&str]) -> String {
    let mut msg = format!("<b>&#9670;</b> Seed <b>{}</b> is on · start a <b>new game</b> in an empty file", h(seed));
    if !wins.is_empty() {
        let one = wins.len() == 1;
        msg.push_str(&format!(
            " · {} {} some of the same files and {} them: the seed may not work (chests that stay shut) while {} on (Mods page)",
            h(&wins.join(", ")),
            if one { "changes" } else { "change" },
            if one { "wins" } else { "win" },
            if one { "it is" } else { "they are" }
        ));
    }
    msg
}

/// The toast after a settings string is read: what it warned about, three at most.
fn decoded_text(warnings: &[String]) -> String {
    if warnings.is_empty() {
        return "Settings taken from the string".to_string();
    }
    let first: Vec<&str> = warnings.iter().take(3).map(String::as_str).collect();
    format!(
        "Settings taken from the string · {}{}",
        h(&first.join("; ")),
        if warnings.len() > 3 { format!(" · and {} more (the launcher's log has them)", warnings.len() - 3) } else { String::new() }
    )
}

/// Uri.EscapeDataString: every byte but the unreserved ones (A-Z a-z 0-9 - _ . ~) as %XX.
fn escape_data(s: &str) -> String {
    s.bytes()
        .map(|b| if b.is_ascii_alphanumeric() || b"-_.~".contains(&b) { (b as char).to_string() } else { format!("%{b:02X}") })
        .collect()
}

/// When GitHub was last asked, as the page says it: "today, 14:05", else "4 Dec, 14:05" (the PC's time).
fn when(utc: &chrono::DateTime<chrono::Utc>) -> String {
    let l = utc.with_timezone(&chrono::Local);
    let day = if l.date_naive() == chrono::Local::now().date_naive() { "today".to_string() } else { l.format("%-d %b").to_string() };
    format!("{day}, {}", l.format("%H:%M"))
}

impl Backend {
    /// The randomizer's manager (C#: Rando, made at first use, and anew once OOTRR changed).
    pub(crate) fn rando(&self) -> Arc<Randomizer> {
        lock(&self.randomizer.rando).get_or_insert_with(|| Arc::new(Randomizer::new(&self.ctx, None, None))).clone()
    }

    /// OOTRR's updates (C#: RandoUpdates).
    fn rando_updates(&self) -> &OotrrUpdates {
        self.randomizer.updates.get_or_init(|| OotrrUpdates::new(&self.ctx, None))
    }

    /// Some(true): a seed is being made; Some(false): OOTRR is being downloaded; None: neither.
    pub(crate) fn rando_busy(&self) -> Option<bool> {
        if lock(&self.randomizer.cts).is_some() {
            Some(true)
        } else if self.randomizer.tool_busy.load(Ordering::SeqCst) {
            Some(false)
        } else {
            None
        }
    }

    /// Stops a seed being made (OOTRR ended, its half-made folder taken away).
    pub(crate) fn rando_cancel(&self) {
        if let Some(c) = lock(&self.randomizer.cts).as_ref() {
            c.cancel();
        }
    }

    /// The seed text of the seed that is on in a game folder, or None (the home screen's line) (C#: RandoSeedOn).
    pub(crate) fn rando_seed_on(&self, game: &Path) -> Option<String> {
        self.rando().seeds(game).into_iter().find(|x| x.mod_.on).map(|x| x.seed)
    }
}

pub(super) fn register(r: &mut Registry) {
    r.on_async("rando.open", |b, _| rando_open(b));
    r.on_async("rando.install", |b, _| {
        rando_install_ask(b);
        Ok(())
    });
    r.on_async("rando.install.go", |b, m| if s(m, "id") == Some("go") { rando_install(b) } else { Ok(()) });
    r.on("rando.set", |b, m| {
        rando_set(b, s(m, "id"), m.get("value").filter(|v| !v.is_null()));
        Ok(())
    });
    // (the page's choice sheets answer {id: the choice, ctx: what it was for})
    r.on("rando.pick", |b, m| {
        let v = s(m, "id").map(|x| Value::String(x.to_string()));
        rando_set(b, s(m, "ctx"), v.as_ref());
        Ok(())
    });
    r.on("rando.preset", |b, m| rando_preset(b, s(m, "id")));
    r.on("rando.preset.pick", |b, m| rando_preset(b, s(m, "id")));
    r.on("rando.cos.pick", |b, m| {
        rando_cos(b, s(m, "ctx"), s(m, "id"));
        Ok(())
    });
    r.on("rando.reset", |b, _| {
        if let Some(sc) = lock(&b.randomizer.schema).clone() {
            *lock(&b.randomizer.values) = sc.defaults();
            rando_keep(b);
            rando_check_soon(b);
        }
        send_rando(b, false);
        Ok(())
    });
    r.on("rando.seed", |b, m| {
        rando_seed_text(b, s(m, "text").unwrap_or(""));
        Ok(())
    });
    r.on("rando.reseed", |b, _| {
        lock(&b.randomizer.choices).seed = Randomizer::random_seed();
        rando_keep(b);
        send_rando(b, false);
        Ok(())
    });
    r.on("rando.cos", |b, m| {
        rando_cos(b, s(m, "key"), s(m, "value"));
        Ok(())
    });
    r.on_async("rando.decode", |b, m| rando_decode(b, s(m, "text").unwrap_or("")));
    r.on_async("rando.make", |b, _| rando_make(b));
    r.on("rando.stop", |b, _| {
        b.rando_cancel();
        Ok(())
    });
    r.on("rando.use", |b, m| rando_seed_do(b, s(m, "id"), "use"));
    r.on("rando.off", |b, _| rando_all_off(b));
    r.on("rando.remove", |b, m| rando_seed_do(b, s(m, "id"), "remove"));
    r.on("rando.copy", |b, m| rando_seed_do(b, s(m, "id"), "copy"));
    r.on("rando.folder", |b, m| rando_seed_do(b, s(m, "id"), "folder"));
    r.on("rando.spoiler", |b, m| {
        let id = s(m, "id");
        if rando_find(b, id).is_none() {
            return Ok(());
        }
        b.ask(
            "Open the spoiler log?",
            "<p>It lists where every item of this seed is, and one way through the game. Open it only if you want to know.</p>",
            "rando.spoiler.go",
            &[("no", "Keep it closed", false), ("go", "Open it", true)],
            id,
        );
        Ok(())
    });
    r.on("rando.spoiler.go", |b, m| {
        if s(m, "id") == Some("go") {
            rando_seed_do(b, s(m, "ctx"), "spoiler")?;
        }
        Ok(())
    });
    r.on("rando.page", |b, _| {
        b.open_link(Ootrr::REPO);
        Ok(())
    });
    r.on_async("rando.update.check", |b, _| rando_check_update(b, true));
    r.on_async("rando.update", |b, _| rando_update(b));
    r.on("rando.update.stop", |b, _| {
        if let Some(c) = lock(&b.randomizer.upd_cts).as_ref() {
            c.cancel();
        }
        Ok(())
    });
    r.on("rando.update.notes", |b, _| {
        let latest = lock(&b.randomizer.latest).clone();
        if let Some(r) = OotrrUpdates::newer(latest.as_ref(), b.rando().tool().version()) {
            b.open_link(&format!("{}/releases/tag/{}", Ootrr::REPO, escape_data(&r.tag)));
        }
        Ok(())
    });
    r.on("rando.builtin", |b, _| {
        let rando = b.rando();
        let tool = rando.tool();
        if tool.is_builtin() || b.randomizer.updating.load(Ordering::SeqCst) {
            return Ok(());
        }
        let (keep, go) = (format!("Keep {}", tool.version()), format!("Use {}", Ootrr::BUILTIN));
        b.ask(
            "Use the built-in OOTRR?",
            &format!(
                "<p>The launcher goes back to <b>OOTRR {}</b>, the version this Triforce release comes with, and forgets <b>OOTRR {}</b>. \
                 Your seeds stay as they are. The Update button can take the newer one again.</p>",
                h(Ootrr::BUILTIN),
                h(tool.version())
            ),
            "rando.builtin.go",
            &[("no", &keep, false), ("go", &go, true)],
            None,
        );
        Ok(())
    });
    r.on_async("rando.builtin.go", |b, m| if s(m, "id") == Some("go") { rando_use_builtin(b) } else { Ok(()) });
}

// ---------------- state ----------------

/// The page's state. The settings' descriptions (labels, tips, choices) go once per program, the values each time.
fn rando_page_state(b: &Backend, with_schema: bool) -> Value {
    let st = &b.randomizer;
    let g = b.game_dir();
    let rando = b.rando();
    let tool = rando.tool();
    let (frac, tool_line) = lock(&st.tool_progress).clone();
    let (seed, cos) = {
        let c = lock(&st.choices);
        (c.seed.clone(), c.cosmetics.clone())
    };
    let mut o = json!({
        "tool": {
            "have": tool.have(), "version": tool.version(), "size": size(tool.file().size),
            "busy": st.tool_busy.load(Ordering::SeqCst), "frac": frac, "line": tool_line, "upd": rando_upd_state(b, tool),
        },
        "game": g.is_some(), "busy": lock(&st.cts).is_some(), "line": lock(&st.line).clone(),
        "schemaV": st.schema_v.load(Ordering::SeqCst), "problem": lock(&st.problem).clone(),
        "schemaError": lock(&st.schema_error).clone(), "maxSeed": MAX_SEED,
        "seed": seed,
        "cos": {"music": cos.music, "sfx": cos.sfx, "colors": cos.colors, "title": cos.title},
    });
    let schema = lock(&st.schema).clone();
    // ((Triforce, 12-05) none read yet (or OOTRR just changed): the page forgets the one it had)
    if schema.is_none() && with_schema {
        o["schema"] = Value::Null;
    }
    if let Some(sc) = schema {
        let values = lock(&st.values).clone();
        let eff = sc.effective(&values);
        let mut rows = Map::new();
        for x in sc.settings.iter().filter(|x| !x.legacy) {
            let state = sc.state_of(x, &eff);
            let v = eff.get(&x.id);
            let mut row = json!({
                "st": match state { RandoState::Open => "open", RandoState::Held => "held", _ => "hidden" },
                "v": v.cloned().unwrap_or(Value::Null), "show": RandoSchema::show(x, v),
            });
            if x.kind == "number" {
                row["max"] = sc.max_of(x, &eff).into();
            }
            if state == RandoState::Held {
                let mut by: Vec<String> = Vec::new();
                for d in &x.deps {
                    let label = sc.find(&d.on).map(|f| f.label.clone()).unwrap_or_else(|| d.on.clone());
                    if !by.contains(&label) {
                        by.push(label);
                    }
                }
                row["why"] = format!("Set by {}", by.join(", ")).into();
            }
            rows.insert(x.id.clone(), row);
        }
        o["rows"] = Value::Object(rows);
        o["preset"] = sc.preset_of(&values).into();
        o["changed"] = sc.for_ootrr(&values).len().into();
        if with_schema {
            let settings: Vec<Value> = sc
                .settings
                .iter()
                .filter(|x| !x.legacy && x.kind != "list")
                .map(|x| {
                    let mut j = json!({
                        "id": x.id, "label": x.label, "group": x.group, "kind": x.kind, "tip": x.tip, "tag": x.tag,
                        "unsupported": x.unsupported,
                    });
                    if !x.choices.is_empty() {
                        j["choices"] = x
                            .choices
                            .iter()
                            .map(|c| json!({"id": c.id, "label": c.label, "tip": c.tip, "live": x.is_live(&c.id)}))
                            .collect::<Vec<_>>()
                            .into();
                    }
                    if x.kind == "toggle" && !x.is_live("true") {
                        j["noOn"] = true.into();
                    }
                    if x.kind == "number" {
                        j["min"] = x.min.into();
                        j["max"] = x.max.into();
                        j["step"] = x.step.into();
                        if x.times > 0 {
                            j["times"] = x.times.into();
                        }
                    }
                    j
                })
                .collect();
            o["schema"] = json!({
                "prefix": sc.string_prefix,
                "groups": sc.groups.iter().map(|x| json!({"id": x.id, "label": x.label, "tip": x.tip})).collect::<Vec<_>>(),
                "presets": sc.presets.iter().map(|x| json!({"id": x.id, "name": x.name, "tip": x.tip})).collect::<Vec<_>>(),
                "settings": settings,
            });
            st.schema_sent.store(true, Ordering::SeqCst);
        }
    }
    o["seeds"] = rando_seeds_state(b, g.as_deref());
    o["note"] = if g.is_none() { "Build the game first: seeds go into its mods folder." } else { "" }.into();
    o
}

fn rando_seeds_state(b: &Backend, g: Option<&Path>) -> Value {
    let Some(g) = g else { return json!([]) };
    let mut seeds = b.rando().seeds(g);
    // (OrderByDescending: stable, a seed with no date last)
    seeds.sort_by_key(|x| std::cmp::Reverse(x.made));
    let arr: Vec<Value> = seeds
        .iter()
        .map(|x| {
            json!({
                "id": x.mod_.rel, "seed": x.seed, "on": x.mod_.on, "sub": seed_sub(x),
                "settings": x.settings, "spoiler": x.spoiler().is_file(), "cos": seed_cos(&x.cosmetics),
            })
        })
        .collect();
    Value::Array(arr)
}

pub(crate) fn send_rando(b: &Backend, with_schema: bool) {
    let with = with_schema || !b.randomizer.schema_sent.load(Ordering::SeqCst);
    let state = match std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| rando_page_state(b, with))) {
        Ok(state) => state,
        Err(p) => {
            // (the note is text: the page escapes it)
            let text = p
                .downcast_ref::<&str>()
                .map(|s| s.to_string())
                .or_else(|| p.downcast_ref::<String>().cloned())
                .unwrap_or_else(|| "a panic".to_string());
            log::write(&format!("randomizer: {text}"));
            json!({"note": text, "seeds": []})
        }
    };
    b.send_state(json!({"rando": state}));
}

fn rando_keep(b: &Backend) {
    // ((Triforce, 11-26) one save at a time: the page's commands run on workers of their own, and two saves wrote one .new file)
    let values = lock(&b.randomizer.values);
    let schema = lock(&b.randomizer.schema).clone();
    let mut c = lock(&b.randomizer.choices);
    if let Some(sc) = schema {
        c.values = Some(sc.for_ootrr(&values));
    }
    b.rando().save_choices(&c);
}

/// The page opened: the kept choices, and OOTRR's settings once it is installed (read once a run).
fn rando_open(b: &Arc<Backend>) -> Result<()> {
    {
        let mut c = lock(&b.randomizer.choices);
        if !b.randomizer.loaded.load(Ordering::SeqCst) {
            *c = b.rando().load_choices();
            if c.seed.is_empty() {
                c.seed = Randomizer::random_seed();
            }
            b.randomizer.loaded.store(true, Ordering::SeqCst);
        }
    }
    // (a seed stopped by the launcher's close left its hidden build folder: it goes now, while no seed is made)
    if let Some(g) = b.game_dir() {
        if !b.randomizer.making.load(Ordering::SeqCst) {
            b.rando().left_overs(&folder_of(&g));
        }
    }
    rando_load_schema(b)?;
    send_rando(b, true);
    rando_auto_check(b);
    Ok(())
}

fn rando_load_schema(b: &Arc<Backend>) -> Result<()> {
    let st = &b.randomizer;
    if lock(&st.schema).is_some() || !b.rando().tool().have() {
        return Ok(());
    }
    // (the page opened twice at once, or the download's end and an open: one read)
    let _one = lock(&st.schema_gate);
    if lock(&st.schema).is_some() {
        return Ok(());
    }
    let r = (|| -> Result<()> {
        let sc = Arc::new(b.rando().schema(&Cancel::none())?);
        {
            let mut values = lock(&st.values);
            *lock(&st.schema) = Some(sc.clone());
            // (the kept values are the ones that differed from the defaults: they go over this release's defaults; the first
            // time, OOTRR's first preset)
            let kept = lock(&st.choices).values.clone();
            *values = match (&kept, sc.presets.first()) {
                (None, Some(first)) => sc.with_preset(&first.id)?,
                _ => sc.adopt(kept.as_ref()),
            };
            st.schema_v.fetch_add(1, Ordering::SeqCst);
            *lock(&st.schema_error) = None;
        }
        rando_check_soon(b);
        Ok(())
    })();
    match r {
        Ok(()) => Ok(()),
        Err(e) if is_cancelled(&e) => Err(e),
        Err(e) => {
            log::write(&format!("randomizer: settings: {e:?}"));
            *lock(&st.schema_error) = Some(e.to_string());
            b.toast(&format!("The randomizer's settings could not be read: {}", h(&e.to_string())), Some("error"));
            Ok(())
        }
    }
}

/// The seed's text, as typed: no longer than a seed may be, no line breaks.
fn rando_seed_text(b: &Backend, text: &str) {
    let (t, cut_short) = seed_text(text);
    if cut_short {
        b.toast(&format!("A seed is {MAX_SEED} letters at most: the rest was left out."), None);
    }
    lock(&b.randomizer.choices).seed = t;
    rando_keep(b);
    send_rando(b, false);
}

// ---------------- installing OOTRR ----------------

fn rando_install_ask(b: &Backend) {
    if b.rando().tool().have() || b.randomizer.tool_busy.load(Ordering::SeqCst) {
        return;
    }
    let f = b.rando().tool().file();
    b.ask(
        "Get the randomizer",
        &format!(
            "<p>Triforce's randomizer is <b>OOTRR</b>, the Ocarina of Time Remake Randomizer by its own team (free software, GPL-3.0, \
             as Triforce is).</p><p><b>{}</b>, {}, is downloaded from its release on GitHub, checked against the fingerprint \
             Triforce knows for it, and unpacked into the launcher's tools folder. It reads your game files on this PC only; nothing \
             is uploaded.</p>",
            h(&f.name),
            size(f.size)
        ),
        "rando.install.go",
        &[("no", "Not now", false), ("go", "Download", true)],
        None,
    );
}

fn on_char_page(b: &Backend) -> bool {
    lock(&b.page_screen).as_deref() == Some("char")
}

fn rando_install(b: &Arc<Backend>) -> Result<()> {
    let st = &b.randomizer;
    if b.rando().tool().have()
        || st.updating.load(Ordering::SeqCst)
        || st.installing.compare_exchange(false, true, Ordering::SeqCst, Ordering::SeqCst).is_err()
    {
        return Ok(());
    }
    st.tool_busy.store(true, Ordering::SeqCst);
    *lock(&st.tool_progress) = (0.0, "Downloading".to_string());
    send_rando(b, false);
    let last = Mutex::new(None::<Instant>);
    let progress = |p: DownloadProgress| {
        *lock(&st.tool_progress) = (p.fraction, format!("Downloading, {} %", (p.fraction * 100.0) as i32));
        {
            let mut last = lock(&last);
            if last.is_some_and(|t| t.elapsed() < Duration::from_millis(400)) {
                return;
            }
            *last = Some(Instant::now());
        }
        send_rando(b, false);
        if on_char_page(b) {
            b.send_char();
        }
    };
    let r = (|| -> Result<()> {
        b.rando().tool().install(&create_http(), Some(&progress), &Cancel::none())?;
        lock(&st.tool_progress).1 = "Reading its settings".to_string();
        send_rando(b, false);
        // ((Triforce, 12-05) the folders of OOTRR versions no longer used (an older built-in one) go)
        b.rando_updates().tidy(b.rando().tool().version());
        rando_load_schema(b)?;
        b.toast(&format!("<b>&#9670;</b> The randomizer is ready · OOTRR {}", h(b.rando().tool().version())), Some("success"));
        b.sfx("success");
        Ok(())
    })();
    if let Err(e) = r {
        log::write(&format!("randomizer: install: {e:?}"));
        b.toast(&format!("The randomizer could not be installed: {}", h(&e.to_string())), Some("error"));
    }
    st.tool_busy.store(false, Ordering::SeqCst);
    lock(&st.tool_progress).1 = String::new();
    st.installing.store(false, Ordering::SeqCst);
    send_rando(b, true);
    // ((Triforce, 11-29) the Character page uses the same program for Link's colors)
    if on_char_page(b) {
        character::char_open_soon(b);
    } else {
        b.send_char();
    }
    Ok(())
}

// ---------------- OOTRR's updates ----------------

/// ((Triforce, 12-05) The update line's state: the newer release (None when none is known), whether the built-in one is in
/// use, an update as it runs, the last result, and when GitHub was last asked.
fn rando_upd_state(b: &Backend, tool: &Ootrr) -> Value {
    let st = &b.randomizer;
    if !st.checked_read.swap(true, Ordering::SeqCst) {
        // (the kept answer, once a run: the page shows what is known before it asks again)
        let c = b.rando_updates().cached();
        let mut latest = lock(&st.latest);
        if latest.is_none() {
            *latest = c.latest;
        }
        let mut checked = lock(&st.checked);
        if checked.is_none() {
            *checked = c.checked;
        }
    }
    let latest = lock(&st.latest).clone();
    let newer = OotrrUpdates::newer(latest.as_ref(), tool.version()).map(|r| r.version.clone());
    let (frac, line) = lock(&st.upd_progress).clone();
    json!({
        "latest": newer, "builtin": Ootrr::BUILTIN, "isBuiltin": tool.is_builtin(), "busy": st.updating.load(Ordering::SeqCst),
        "frac": frac, "line": line, "checking": st.checking.load(Ordering::SeqCst), "result": lock(&st.upd_result).clone(),
        "bad": st.upd_bad.load(Ordering::SeqCst), "checked": lock(&st.checked).as_ref().map(when).unwrap_or_default(),
    })
}

/// When the page opens: GitHub is asked by itself at most once a day (OotrrUpdates::due), in the background, once OOTRR is
/// there to be updated.
fn rando_auto_check(b: &Arc<Backend>) {
    let st = &b.randomizer;
    if !b.rando().tool().have() || st.checking.load(Ordering::SeqCst) || st.updating.load(Ordering::SeqCst) {
        return;
    }
    if !b.rando_updates().due(chrono::Utc::now()) {
        return;
    }
    let b = b.clone();
    std::thread::spawn(move || {
        if let Err(e) = rando_check_update(&b, false) {
            log::write(&format!("randomizer: update check: {e:?}"));
        }
    });
}

/// Asks GitHub for OOTRR's newest release. asked: the player pressed Check for updates (the result line says what came of it;
/// a check of its own says nothing when it fails, as a PC offline is no news).
fn rando_check_update(b: &Arc<Backend>, asked: bool) -> Result<()> {
    let st = &b.randomizer;
    if st.updating.load(Ordering::SeqCst) || st.checking.compare_exchange(false, true, Ordering::SeqCst, Ordering::SeqCst).is_err() {
        return Ok(());
    }
    if asked {
        lock(&st.upd_result).clear();
        st.upd_bad.store(false, Ordering::SeqCst);
    }
    send_rando(b, false);
    let r = match b.rando_updates().check(&create_http(), &Cancel::none()) {
        Ok(r) => {
            *lock(&st.latest) = Some(r.clone());
            *lock(&st.checked) = Some(chrono::Utc::now());
            let in_use = b.rando().tool().version().to_string();
            if asked {
                *lock(&st.upd_result) = match OotrrUpdates::newer(Some(&r), &in_use) {
                    Some(n) => format!("OOTRR {} is out.", n.version),
                    None if r.prerelease => {
                        format!("OOTRR {in_use} is the newest release ({} is a pre-release, which the launcher leaves out).", r.version)
                    }
                    None => format!("OOTRR {in_use} is the newest."),
                };
            }
            Ok(())
        }
        Err(e) => match e.downcast_ref::<OotrrError>() {
            Some(o) => {
                log::write(&format!("randomizer: update check: {o}"));
                if asked {
                    *lock(&st.upd_result) = format!("Could not check: {o}");
                    st.upd_bad.store(true, Ordering::SeqCst);
                }
                Ok(())
            }
            None => Err(e),
        },
    };
    st.checking.store(false, Ordering::SeqCst);
    send_rando(b, false);
    r
}

/// The Character page shown anew, or its state sent: OOTRR changed under it.
fn char_after_tool(b: &Arc<Backend>) {
    if on_char_page(b) {
        character::char_open_soon(b);
    } else {
        b.send_char();
    }
}

/// Update: the newer release downloaded, checked, tried and taken in place of the one in use; the page's settings read again
/// from it. Not while a seed is made. (C#: also not while the Character page applies Link's colors or calibrates them: its
/// state is the Character page's own, see rando_tool_changed)
fn rando_update(b: &Arc<Backend>) -> Result<()> {
    let st = &b.randomizer;
    let rando = b.rando();
    let tool = rando.tool();
    let latest = lock(&st.latest).clone();
    let Some(r) = OotrrUpdates::newer(latest.as_ref(), tool.version()).cloned() else {
        b.toast(&format!("OOTRR {} is the newest Triforce knows of. Check for updates to ask again.", h(tool.version())), None);
        return Ok(());
    };
    if lock(&st.cts).is_some() || st.making.load(Ordering::SeqCst) {
        b.toast("Wait for the seed being made.", Some("error"));
        return Ok(());
    }
    if st.installing.load(Ordering::SeqCst) {
        return Ok(());
    }
    if b.char_busy_with_tool() {
        b.toast("Wait for the Character page to finish with Link's colors.", Some("error"));
        return Ok(());
    }
    if st.updating.compare_exchange(false, true, Ordering::SeqCst, Ordering::SeqCst).is_err() {
        return Ok(());
    }
    let old = tool.version().to_string();
    drop(rando);
    let cancel = Cancel::new();
    *lock(&st.upd_cts) = Some(cancel.clone());
    *lock(&st.upd_progress) = (0.0, "Starting".to_string());
    lock(&st.upd_result).clear();
    st.upd_bad.store(false, Ordering::SeqCst);
    send_rando(b, false);
    let last = Mutex::new(None::<Instant>);
    let progress = |p: DownloadProgress| {
        *lock(&st.upd_progress) = (p.fraction, format!("Downloading OOTRR {}, {} %", r.version, (p.fraction * 100.0) as i32));
        {
            let mut last = lock(&last);
            if last.is_some_and(|t| t.elapsed() < Duration::from_millis(400)) {
                return;
            }
            *last = Some(Instant::now());
        }
        send_rando(b, false);
    };
    let step = |s: &str| {
        lock(&st.upd_progress).1 = match s {
            "Downloading" => format!("Downloading OOTRR {}", r.version),
            "Trying it" => format!("Trying OOTRR {}", r.version),
            _ => s.to_string(),
        };
        send_rando(b, false);
    };
    let done = (|| -> Result<()> {
        let pin = b.rando_updates().update(&create_http(), &r, Some(&progress), Some(&step), &cancel)?;
        rando_tool_changed(b);
        lock(&st.upd_progress).1 = "Reading its settings".to_string();
        send_rando(b, false);
        rando_load_schema(b)?;
        *lock(&st.upd_result) = format!("Updated from {old}. Seeds you made before keep the OOTRR they were made with.");
        b.toast(&format!("<b>&#9670;</b> OOTRR {} is in use", h(&pin.version)), Some("success"));
        b.sfx("success");
        Ok(())
    })();
    match done {
        Ok(()) => {}
        Err(e) if is_cancelled(&e) => {
            *lock(&st.upd_result) = "Stopped. The download goes on from where it stopped next time.".to_string();
        }
        Err(e) => {
            log::write(&format!("randomizer: update: {e:?}"));
            *lock(&st.upd_result) = format!("Not updated: {e} OOTRR {old} stays in use.");
            st.upd_bad.store(true, Ordering::SeqCst);
            b.toast(&format!("OOTRR was not updated · {}", h(&e.to_string())), Some("error"));
        }
    }
    *lock(&st.upd_cts) = None;
    *lock(&st.upd_progress) = (0.0, String::new());
    st.updating.store(false, Ordering::SeqCst);
    send_rando(b, true);
    char_after_tool(b);
    Ok(())
}

/// Back to the built-in OOTRR: the kept one forgotten, the page's settings read again from the built-in one (its download
/// first, when it is not there: the page offers it).
fn rando_use_builtin(b: &Arc<Backend>) -> Result<()> {
    let st = &b.randomizer;
    if b.rando().tool().is_builtin() {
        return Ok(());
    }
    if lock(&st.cts).is_some() || st.making.load(Ordering::SeqCst) {
        b.toast("Wait for the seed being made.", Some("error"));
        return Ok(());
    }
    if b.char_busy_with_tool() {
        b.toast("Wait for the Character page to finish with Link's colors.", Some("error"));
        return Ok(());
    }
    if st.updating.compare_exchange(false, true, Ordering::SeqCst, Ordering::SeqCst).is_err() {
        return Ok(());
    }
    let r = (|| -> Result<()> {
        let was = b.rando().tool().version().to_string();
        rando_tool_changed(b);
        // (the next Randomizer made reads the settings: the built-in release from now on)
        b.rando_updates().use_builtin()?;
        *lock(&st.upd_result) = format!("Back to the built-in OOTRR {} (from {was}).", Ootrr::BUILTIN);
        st.upd_bad.store(false, Ordering::SeqCst);
        rando_load_schema(b)?;
        Ok(())
    })();
    if let Err(e) = r {
        log::write(&format!("randomizer: built-in: {e:?}"));
        *lock(&st.upd_result) = e.to_string();
        st.upd_bad.store(true, Ordering::SeqCst);
    }
    st.updating.store(false, Ordering::SeqCst);
    send_rando(b, true);
    char_after_tool(b);
    Ok(())
}

/// OOTRR changed: what was read from the old one goes (its settings, its check); the settings as they are are kept first, as
/// the differences from the old defaults, and go over the new ones; the Character page's LinkColors and calibration go too
/// (char_tool_changed).
fn rando_tool_changed(b: &Backend) {
    let st = &b.randomizer;
    if let Some(c) = lock(&st.check_cts).as_ref() {
        c.cancel();
    }
    rando_keep(b);
    {
        let _values = lock(&st.values);
        *lock(&st.schema) = None;
    }
    *lock(&st.rando) = None;
    st.schema_sent.store(false, Ordering::SeqCst);
    *lock(&st.problem) = None;
    *lock(&st.schema_error) = None;
    b.char_tool_changed();
}

// ---------------- the settings ----------------

fn rando_set(b: &Arc<Backend>, id: Option<&str>, value: Option<&Value>) {
    let Some(sc) = lock(&b.randomizer.schema).clone() else { return };
    let Some(id) = id else { return };
    let Some(x) = sc.find(id) else { return };
    if x.legacy {
        return;
    }
    let Some(mut v) = RandoSchema::clean(x, value) else {
        let asked = match value {
            Some(Value::String(t)) => t.clone(),
            Some(v) => v.to_string(),
            None => String::new(),
        };
        let text = if !x.is_live(&asked) {
            format!("OOTRR {} cannot apply <b>{}</b> for {} yet.", h(b.rando().tool().version()), h(&RandoSchema::show(x, value)), h(&x.label))
        } else {
            format!("That value does not fit {}.", h(&x.label))
        };
        b.toast(&text, Some("error"));
        send_rando(b, false);
        return;
    };
    if x.kind == "number" {
        if let Some(n) = RandoSchema::whole(Some(&v)) {
            let now = sc.effective(&lock(&b.randomizer.values));
            let max = sc.max_of(x, &now);
            if n > max {
                v = RandoSchema::snap(x, max).into();
            }
        }
    }
    lock(&b.randomizer.values).insert(id.to_string(), v);
    rando_keep(b);
    rando_check_soon(b);
    send_rando(b, false);
}

/// Asks OOTRR, a moment after the last change, whether it can make the settings as they are; the card says what it refuses
/// and Make the seed waits until it can.
fn rando_check_soon(b: &Arc<Backend>) {
    let Some(sc) = lock(&b.randomizer.schema).clone() else { return };
    if !b.rando().tool().have() {
        return;
    }
    let cancel = Cancel::new();
    if let Some(old) = lock(&b.randomizer.check_cts).replace(cancel.clone()) {
        old.cancel();
    }
    let values = lock(&b.randomizer.values).clone();
    let b = b.clone();
    std::thread::spawn(move || {
        if cancel.sleep(Duration::from_millis(250)) {
            return;
        }
        let says = {
            let Some(_one) = lock_cancellable(&b.randomizer.check_gate, &cancel) else { return };
            b.rando().check(&sc, &values, &cancel)
        };
        match says {
            Ok(says) => {
                if cancel.is_cancelled() {
                    return;
                }
                let changed = {
                    let mut p = lock(&b.randomizer.problem);
                    let changed = *p != says;
                    *p = says;
                    changed
                };
                if changed {
                    send_rando(&b, false);
                }
            }
            Err(e) if is_cancelled(&e) => {}
            Err(e) => log::write(&format!("randomizer: check: {e}")),
        }
    });
}

fn rando_preset(b: &Arc<Backend>, id: Option<&str>) -> Result<()> {
    let Some(sc) = lock(&b.randomizer.schema).clone() else { return Ok(()) };
    let Some(p) = id.and_then(|id| sc.preset(id)) else { return Ok(()) };
    {
        let mut values = lock(&b.randomizer.values);
        *values = sc.with_preset(&p.id)?;
    }
    rando_keep(b);
    rando_check_soon(b);
    let gaps = sc.gaps(&p.settings);
    let said: Vec<String> =
        gaps.iter().map(|(setting, asked, gets)| format!("{setting} is {gets} ({asked} needs a newer OOTRR)")).collect();
    b.toast(
        &format!("Settings: <b>{}</b>{}", h(&p.name), if said.is_empty() { String::new() } else { format!(" · {}", h(&said.join("; "))) }),
        None,
    );
    send_rando(b, false);
    Ok(())
}

fn rando_cos(b: &Backend, key: Option<&str>, value: Option<&str>) {
    {
        let mut ch = lock(&b.randomizer.choices);
        let c = ch.cosmetics.clone();
        let off = || value.unwrap_or("off").to_string();
        ch.cosmetics = match key {
            Some("music") => RandoCosmetics { music: off(), ..c },
            Some("sfx") => RandoCosmetics { sfx: off(), ..c },
            Some("colors") => RandoCosmetics { colors: off(), ..c },
            Some("title") => RandoCosmetics { title: value == Some("on"), ..c },
            _ => c,
        }
        .clean();
    }
    rando_keep(b);
    send_rando(b, false);
}

fn rando_decode(b: &Arc<Backend>, text: &str) -> Result<()> {
    let Some(sc) = lock(&b.randomizer.schema).clone() else {
        b.toast("Get the randomizer first.", Some("error"));
        return Ok(());
    };
    match b.rando().decode(&sc, text, &Cancel::none()) {
        Ok((values, warnings)) => {
            *lock(&b.randomizer.values) = values;
            rando_keep(b);
            rando_check_soon(b);
            b.toast(&decoded_text(&warnings), if warnings.is_empty() { Some("success") } else { None });
            for w in &warnings {
                log::write(&format!("randomizer: settings string: {w}"));
            }
        }
        Err(e) => match e.chain().find_map(|c| c.downcast_ref::<OotrrError>()) {
            Some(o) => b.toast(&h(&o.to_string()), Some("error")),
            None => return Err(e),
        },
    }
    send_rando(b, false);
    Ok(())
}

// ---------------- making a seed ----------------

fn rando_make(b: &Arc<Backend>) -> Result<()> {
    let Some(sc) = lock(&b.randomizer.schema).clone() else {
        b.toast("Get the randomizer first.", Some("error"));
        return Ok(());
    };
    let Some(game) = b.game_dir() else {
        b.toast("Build the game first: seeds go into its mods folder.", Some("error"));
        return Ok(());
    };
    // ((Triforce, 11-26) a build or an update rewrites the romfs a seed is made from, and reads the mods folder)
    if b.refused_while_building() {
        send_rando(b, false);
        return Ok(());
    }
    if b.randomizer.updating.load(Ordering::SeqCst) {
        b.toast("Wait for OOTRR's update to finish.", Some("error"));
        return Ok(());
    }
    if b.randomizer.making.compare_exchange(false, true, Ordering::SeqCst, Ordering::SeqCst).is_err() {
        return Ok(());
    }
    let r = rando_make_one(b, &sc, &game);
    b.randomizer.making.store(false, Ordering::SeqCst);
    r
}

fn rando_make_one(b: &Arc<Backend>, sc: &RandoSchema, game: &Path) -> Result<()> {
    let st = &b.randomizer;
    {
        let mut c = lock(&st.choices);
        if c.seed.is_empty() {
            c.seed = Randomizer::random_seed();
        }
    }
    let values = lock(&st.values).clone();
    // (what OOTRR says now, not what an earlier check said: a check may be on its way)
    let says = {
        let _one = lock(&st.check_gate);
        match b.rando().check(sc, &values, &Cancel::none()) {
            Ok(says) => says,
            Err(e) if is_ootrr(&e) || tf_gamefiles::error::is_io(&e) => {
                log::write(&format!("randomizer: check before make: {e}"));
                None
            }
            Err(e) => return Err(e),
        }
    };
    if let Some(says) = says {
        *lock(&st.problem) = Some(says.clone());
        b.toast(&format!("OOTRR cannot make these settings yet: {}", h(&says)), Some("error"));
        send_rando(b, false);
        return Ok(());
    }
    let preset = sc.preset_of(&values).and_then(|id| sc.preset(&id).map(|p| p.name.clone())).unwrap_or_else(|| "Custom".to_string());
    let (used, cos) = {
        let c = lock(&st.choices);
        (c.seed.clone(), c.cosmetics.clone())
    };
    let cancel = Cancel::new();
    *lock(&st.cts) = Some(cancel.clone());
    *lock(&st.line) = "Starting".to_string();
    send_rando(b, false);
    let last = Mutex::new(None::<Instant>);
    let progress = |l: &str| {
        *lock(&st.line) = l.to_string();
        {
            let mut last = lock(&last);
            if last.is_some_and(|t| t.elapsed() < Duration::from_millis(300)) {
                return;
            }
            *last = Some(Instant::now());
        }
        send_rando(b, false);
    };
    match b.rando().make(game, sc, &values, &used, &cos, Some(&progress), &cancel, Some(&preset)) {
        Ok(made) => {
            let wins: Vec<&str> = made.shared.iter().filter(|x| x.2).map(|x| x.0.as_str()).collect();
            b.toast(&made_text(&made.seed.seed, &wins), Some("success"));
            b.sfx("success");
            // (the next seed gets a new text: the one just used is kept with its seed. One typed while this one was made stays)
            {
                let mut c = lock(&st.choices);
                if c.seed == used {
                    c.seed = Randomizer::random_seed();
                }
            }
            rando_keep(b);
            b.send_state(json!({"randoMade": made.seed.mod_.rel}));
        }
        Err(e) if is_cancelled(&e) => b.toast("Stopped · no seed was made", None),
        Err(e) => {
            log::write(&format!("randomizer: make: {e:?}"));
            b.toast(&h(&e.to_string()), Some("error"));
        }
    }
    *lock(&st.cts) = None;
    lock(&st.line).clear();
    send_rando(b, false);
    refresh_home(b);
    Ok(())
}

// ---------------- your seeds ----------------

fn rando_find(b: &Backend, id: Option<&str>) -> Option<RandoSeed> {
    let id = id?;
    let g = b.game_dir()?;
    b.rando().seeds(&g).into_iter().find(|x| x.mod_.rel == id)
}

fn rando_seed_do(b: &Arc<Backend>, id: Option<&str>, what: &str) -> Result<()> {
    let Some(game) = b.game_dir() else { return Ok(()) };
    if matches!(what, "use" | "remove") && b.refused_while_building() {
        send_rando(b, false);
        return Ok(());
    }
    let Some(x) = rando_find(b, id) else {
        b.toast("That seed is no longer in the mods folder.", Some("error"));
        send_rando(b, false);
        return Ok(());
    };
    // (Ok(false): said why not, and nothing more)
    let r = (|| -> Result<bool> {
        match what {
            "use" => {
                b.rando().use_(&game, &x)?;
                b.toast(&format!("Seed <b>{}</b> is on · its saves are the ones you make with it on", h(&x.seed)), Some("success"));
            }
            "remove" => {
                if lock(&b.randomizer.cts).is_some() {
                    b.toast("Wait for the seed being made.", Some("error"));
                    return Ok(false);
                }
                b.rando().remove(&game, &x)?;
                b.toast(
                    &format!("Seed <b>{}</b> is removed. Its folder is kept in mods{}{REMOVED}.", h(&x.seed), std::path::MAIN_SEPARATOR),
                    Some("success"),
                );
            }
            "copy" => {
                if x.settings.is_empty() {
                    b.toast("This seed has no settings string.", Some("error"));
                    return Ok(false);
                }
                b.copy(&x.settings);
            }
            "folder" => b.open_place(Path::new(&x.mod_.path)),
            "spoiler" => rando_open_file(b, &x.spoiler()),
            _ => {}
        }
        Ok(true)
    })();
    match r {
        Ok(true) => {}
        Ok(false) => return Ok(()),
        Err(e) => b.toast(&h(&e.to_string()), Some("error")),
    }
    send_rando(b, false);
    if matches!(what, "use" | "remove") {
        refresh_home(b); // (the Play screen says which seed is on)
    }
    Ok(())
}

fn rando_all_off(b: &Arc<Backend>) -> Result<()> {
    let game = match b.game_dir() {
        Some(g) if !b.refused_while_building() => g,
        _ => {
            send_rando(b, false);
            return Ok(());
        }
    };
    match b.rando().off(&game) {
        Ok(()) => b.toast("Every seed is off: the game is the game as it comes", Some("success")),
        Err(e) => b.toast(&h(&e.to_string()), Some("error")),
    }
    send_rando(b, false);
    refresh_home(b);
    Ok(())
}

/// A text file in the system's own program for it. A test run opens nothing: it says so instead.
fn rando_open_file(b: &Backend, file: &Path) {
    let shown = file.to_string_lossy();
    if !file.is_file() {
        b.toast(&format!("That file is not there: {}", h(&shown)), Some("error"));
        return;
    }
    if b.ctx.test_root().is_some() {
        b.toast(&format!("Test run: no window opens. {}", h(&shown)), None);
        log::write(&format!("open file (test run, not opened): {shown}"));
        return;
    }
    if let Err(e) = shell_open(file) {
        log::write(&format!("open {shown}: {e}"));
        b.toast(&format!("The file could not be opened: {}", h(&shown)), Some("error"));
    }
}

/// The system's own opening of a file (C#: Process.Start with UseShellExecute on Windows; xdg-open, not through a shell, on
/// Linux).
#[cfg(windows)]
fn shell_open(file: &Path) -> Result<()> {
    use std::os::windows::ffi::OsStrExt;
    let wide: Vec<u16> = file.as_os_str().encode_wide().chain(Some(0)).collect();
    // SAFETY: a NUL-terminated wide string that lives across the call; the other pointers are null as the API allows.
    let r = unsafe {
        windows_sys::Win32::UI::Shell::ShellExecuteW(
            std::ptr::null_mut(),
            std::ptr::null(),
            wide.as_ptr(),
            std::ptr::null(),
            std::ptr::null(),
            windows_sys::Win32::UI::WindowsAndMessaging::SW_SHOWNORMAL,
        )
    };
    // (ShellExecute's answer: above 32 when it started something)
    if r as isize <= 32 {
        anyhow::bail!("{}", std::io::Error::last_os_error());
    }
    Ok(())
}

#[cfg(unix)]
fn shell_open(file: &Path) -> Result<()> {
    let xdg = tf_logic::platform::linux_platform::LinuxPlatform::xdg_open();
    std::process::Command::new(xdg).arg(file).spawn()?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_seeds_text_is_cut_as_the_csharp_cut_it() {
        assert_eq!(seed_text("  ABC\n DEF\t "), ("ABC DEF".to_string(), false));
        assert_eq!(seed_text("\u{7}x\u{85}"), ("x".to_string(), false), "control characters out");
        let long = format!("{} {}", "a".repeat(MAX_SEED - 1), "b".repeat(10));
        assert_eq!(seed_text(&long), ("a".repeat(MAX_SEED - 1).to_string(), true), "cut, then trimmed");
        let pairs = "😀".repeat(MAX_SEED);
        let (t, cut_short) = seed_text(&pairs);
        assert!(cut_short);
        assert_eq!(units(&t), MAX_SEED, "UTF-16 units, a pair kept whole");
        assert_eq!(seed_text(&"x".repeat(MAX_SEED)), ("x".repeat(MAX_SEED), false));
    }

    #[test]
    fn sizes_are_said_as_the_mods_page_says_them() {
        assert_eq!(size(0), "1 KB");
        assert_eq!(size(2560), "2 KB", "2.5 KB: halves to even");
        assert_eq!(size(5 * (1 << 20) + (1 << 19)), "6 MB", "5.5 MB: halves to even");
        assert_eq!(size(87 * (1 << 20)), "87 MB");
        assert_eq!(size((1i64 << 30) + (1i64 << 28)), "1.3 GB", "1.25 GB: \"0.0\" rounds halves away from zero");
    }

    #[test]
    fn cuts_count_utf16_units() {
        assert_eq!(cut("abc", 2), "ab");
        assert_eq!(cut("a😀b", 2), "a", "a pair is not split");
        assert_eq!(cut("a😀b", 3), "a😀");
        assert_eq!(cut("abc", 10), "abc");
    }

    #[test]
    fn the_cosmetics_line() {
        assert_eq!(seed_cos(&RandoCosmetics::default()), "");
        assert_eq!(seed_cos(&RandoCosmetics::new("grouped", "off", "random", true)), "music grouped, colors random");
        assert_eq!(seed_cos(&RandoCosmetics::new("off", "anywhere", "off", false)), "sounds anywhere");
    }

    #[test]
    fn the_made_toast_names_the_mods_that_win() {
        assert_eq!(made_text("AB<C", &[]), "<b>&#9670;</b> Seed <b>AB&lt;C</b> is on · start a <b>new game</b> in an empty file");
        assert!(made_text("S", &["Tall grass"]).ends_with(
            " · Tall grass changes some of the same files and wins them: the seed may not work (chests that stay shut) while it is on (Mods page)"
        ));
        assert!(made_text("S", &["A", "B"]).ends_with(
            " · A, B change some of the same files and win them: the seed may not work (chests that stay shut) while they are on (Mods page)"
        ));
    }

    #[test]
    fn the_decode_toast_says_three_warnings_at_most() {
        assert_eq!(decoded_text(&[]), "Settings taken from the string");
        let w: Vec<String> = ["a", "b", "c", "d", "e"].iter().map(|s| s.to_string()).collect();
        assert_eq!(decoded_text(&w[..1]), "Settings taken from the string · a");
        assert_eq!(decoded_text(&w), "Settings taken from the string · a; b; c · and 2 more (the launcher's log has them)");
    }

    #[test]
    fn a_waiting_gate_hears_stop() {
        let gate = Mutex::new(());
        let held = gate.lock().unwrap();
        let c = Cancel::new();
        let c2 = c.clone();
        let t = std::thread::spawn(move || {
            std::thread::sleep(Duration::from_millis(60));
            c2.cancel();
        });
        assert!(lock_cancellable(&gate, &c).is_none());
        t.join().unwrap();
        drop(held);
        assert!(lock_cancellable(&gate, &Cancel::new()).is_some());
    }
}
