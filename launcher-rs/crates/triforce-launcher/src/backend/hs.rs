//! ((Triforce, 12-07) The Play page's Hyrule Survivors switch: Hyraald's fan-made expansion for Ocarina of Time
//! (gamebanana.com/mods/743269, github.com/raald/hyrule-survivors, CC BY-NC-ND 4.0), switched on and off on the line under
//! Play (first a row under Evil HD: the owner found the page cluttered with it).
//! tf-features mods::hyrule_survivors says why it is built on the player's PC by Hyraald's own installer and never carried
//! or changed by Triforce. The owner: "add it to our launcher as a toggle people can turn on to play in the main game, also
//! i'd like it to be able to be updated. Make sure to give credit though before they even download", then "I dont want it
//! in the mods tab" (the Mods page leaves it out: mods.rs).
//!
//! The page's sheet (app.js openHsSheet) names Hyraald, his page, his source and his license before Get it downloads
//! anything. Commands: hs.main (the sheet's Get it, Update, Turn on or off), hs.switch (the page's switch: on or off only),
//! hs.remove, hs.check (by_hand: says what it found), hs.stop, hs.page, hs.source, hs.license.
use super::{h, mods, Backend, Registry};
use crate::log;
use serde_json::{json, Value};
use std::path::Path;
use std::sync::atomic::Ordering;
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};
use tf_features::mods::hyrule_survivors::{self as hs, HsInstalled, HsStep, HyruleSurvivors};
use tf_features::mods::GameBanana;
use tf_logic::mods::mod_manager::ModManager;
use tf_logic::mods::mods::{self as mods_fn, Mod};
use tf_logic::Cancel;

/// GameBanana asked, a build under way (its line, its share done, its Stop), the last problem.
#[derive(Default)]
pub(crate) struct State {
    checking: Mutex<bool>,
    line: Mutex<Option<String>>,
    cancel: Mutex<Option<Cancel>>,
    problem: Mutex<Option<String>>,
}

fn lock<T>(m: &Mutex<T>) -> std::sync::MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

pub(super) fn register(r: &mut Registry) {
    r.on_async("hs.main", |b, _| {
        hs_main(b);
        Ok(())
    });
    r.on_async("hs.switch", |b, _| {
        flip(b);
        Ok(())
    });
    r.on_async("hs.check", |b, m| {
        check(b, !m.get("quiet").and_then(Value::as_bool).unwrap_or(false));
        Ok(())
    });
    r.on("hs.remove", |b, _| {
        remove(b);
        Ok(())
    });
    r.on("hs.stop", |b, _| {
        if let Some(c) = lock(&b.hs.cancel).as_ref() {
            c.cancel();
        }
        Ok(())
    });
    r.on("hs.page", |b, _| {
        b.open_link(hs::PAGE);
        Ok(())
    });
    r.on("hs.source", |b, _| {
        b.open_link(hs::SOURCE);
        Ok(())
    });
    r.on("hs.license", |b, _| {
        b.open_link(hs::LICENSE_PAGE);
        Ok(())
    });
}

impl Backend {
    /// The row and its sheet: installed, on, versions, the last check, a build's line, a problem.
    pub(crate) fn hs_state(&self) -> Value {
        let hsv = HyruleSurvivors::new(&self.ctx);
        let game = self.game_dir();
        let latest = hsv.latest_known();
        let inst = game.as_deref().and_then(|g| hsv.installed(g));
        let update = matches!((&inst, &latest), (Some(i), Some((r, _))) if HyruleSurvivors::update_for(i, r));
        let line = lock(&self.hs.line).clone();
        json!({
            "author": hs::AUTHOR, "subtitle": hs::SUBTITLE, "license": hs::LICENSE,
            "installed": inst.as_ref().map(|i| if i.version.is_empty() { "an earlier version".to_string() } else { i.version.clone() }),
            "on": inst.as_ref().is_some_and(|i| i.on),
            "folder": inst.as_ref().and_then(|i| i.folders.first()).map(|f| format!("mods{}{}", std::path::MAIN_SEPARATOR, tf_logic::paths::file_name(f))),
            "latest": latest.as_ref().map(|(r, _)| r.version.clone()),
            "bytes": latest.as_ref().map(|(r, _)| mods::size(r.bytes)),
            "picture": latest.as_ref().and_then(|(r, _)| r.picture.clone()),
            "checked": latest.as_ref().map(|(_, when)| when.clone()),
            "due": hsv.due(),
            "checking": *lock(&self.hs.checking), "busy": line.is_some(), "line": line, "update": update,
            "problem": lock(&self.hs.problem).clone(), "supported": hsv.supported(), "game": game.is_some(),
        })
    }

    fn send_hs(&self) {
        self.send_state(json!({"hs": self.hs_state()}));
    }
}

/// Asks GameBanana for Hyraald's newest installer (by_hand: Check for updates, which says what it found; else the page's own
/// ask when the row shows, at most every 6 hours, which says nothing).
fn check(b: &Backend, by_hand: bool) {
    let hsv = HyruleSurvivors::new(&b.ctx);
    if !by_hand && !hsv.due() {
        return;
    }
    {
        let mut c = lock(&b.hs.checking);
        if *c {
            return;
        }
        *c = true;
    }
    b.send_hs();
    let got = hsv.check(&GameBanana::create(), &Cancel::none());
    *lock(&b.hs.checking) = false;
    match got {
        Ok(r) if by_hand => {
            let inst = b.game_dir().and_then(|g| hsv.installed(&g));
            let msg = match &inst {
                Some(i) if HyruleSurvivors::update_for(i, &r) => format!("<b>{}</b> {} is out: Update builds it again.", hs::NAME, h(&r.version)),
                Some(_) => format!("You have the newest <b>{}</b> ({}).", hs::NAME, h(&r.version)),
                None => format!("<b>{}</b> {} is the newest on Hyraald's page.", hs::NAME, h(&r.version)),
            };
            b.toast(&msg, Some("success"));
        }
        Ok(_) => {}
        Err(e) => {
            log::write(&format!("hs: check: {e}"));
            if by_hand {
                b.toast(&format!("GameBanana could not be reached ({}).", h(&e.to_string())), Some("error"));
            }
        }
    }
    b.send_hs();
}

/// Its folders switched on or off (the Mods page's rename: "-" in front).
fn switch(b: &Backend, game: &Path, list: &[Mod], on: bool) {
    let mm = ModManager::new(&b.ctx);
    let folder = mods_fn::folder_of(game);
    match list.iter().try_for_each(|m| mm.set_on(&folder, m, on, None).map(|_| ())) {
        Ok(()) => b.toast(
            &format!(
                "<b>{}</b> is {}.",
                hs::NAME,
                if on { "on: it is there the next time you play" } else { "off: your game is as it was" }
            ),
            Some("success"),
        ),
        Err(e) => b.toast(&h(&e.to_string()), Some("error")),
    }
    b.send_hs();
}

/// The Play page's switch (on the line under Play): on or off as it is, a newer version out or not (the sheet's Update
/// builds that one). Not there yet, or being built: nothing here (the page opens its sheet instead).
fn flip(b: &Backend) {
    let Some(game) = b.game_dir() else { return };
    if lock(&b.hs.line).is_some() || b.refused_while_building() {
        return;
    }
    let hsv = HyruleSurvivors::new(&b.ctx);
    match hsv.installed(&game) {
        Some(i) => flip_installed(b, &hsv, &game, &i),
        None => b.send_hs(),
    }
}

/// On: every folder of it switched off. Off: the first one switched on (an older one left beside it stays off).
fn flip_installed(b: &Backend, hsv: &HyruleSurvivors, game: &Path, i: &HsInstalled) {
    let all = hsv.mods_of(game);
    let list: Vec<Mod> = if i.on { all.into_iter().filter(|m| m.on).collect() } else { all.into_iter().take(1).collect() };
    switch(b, game, &list, !i.on);
}

/// The sheet's main action: switches it when it is there and current, else builds it (Get it, Update) with the newest
/// installer (GameBanana asked first when it was not asked in the last 6 hours).
fn hs_main(b: &Arc<Backend>) {
    let Some(game) = b.game_dir() else {
        b.toast("Build the game first: Hyrule Survivors is built from its game files.", Some("error"));
        return;
    };
    if lock(&b.hs.line).is_some() || b.refused_while_building() {
        return;
    }
    let hsv = HyruleSurvivors::new(&b.ctx);
    let inst = hsv.installed(&game);
    let mut latest = hsv.latest_known().map(|(r, _)| r);
    if let Some(i) = &inst {
        let update = latest.as_ref().is_some_and(|r| HyruleSurvivors::update_for(i, r));
        if !update || !hsv.supported() {
            flip_installed(b, &hsv, &game, i);
            return;
        }
    }
    if !hsv.supported() {
        b.toast(&format!("{} is built by the launcher on Windows for now. Hyraald's page has his own installers.", hs::NAME), Some("error"));
        return;
    }
    if b.mods.installing.compare_exchange(false, true, Ordering::SeqCst, Ordering::SeqCst).is_err() {
        b.toast("One download at a time: wait for the one on its way.", Some("error"));
        return;
    }
    let cancel = Cancel::new();
    *lock(&b.hs.line) = Some("Asking GameBanana for the newest version".into());
    *lock(&b.hs.cancel) = Some(cancel.clone());
    *lock(&b.hs.problem) = None;
    // (whatever happens, a panic included: the row and the one download free again, and the row again)
    struct Done<'a>(&'a Backend);
    impl Drop for Done<'_> {
        fn drop(&mut self) {
            *lock(&self.0.hs.line) = None;
            *lock(&self.0.hs.cancel) = None;
            self.0.mods.installing.store(false, Ordering::SeqCst);
            self.0.send_hs();
        }
    }
    let _done = Done(b);
    b.send_hs();
    let http = GameBanana::create();
    if latest.is_none() || hsv.due() {
        match hsv.check(&http, &cancel) {
            Ok(r) => latest = Some(r),
            Err(e) if latest.is_none() => {
                b.toast(&format!("GameBanana could not be reached ({}).", h(&e.to_string())), Some("error"));
                return;
            }
            Err(e) => log::write(&format!("hs: check: {e}")),
        }
    }
    let Some(rel) = latest else { return };
    // (the line: what his installer does now and the time since the build began, again every few seconds while it is quiet)
    let start = Instant::now();
    let step: Mutex<String> = Mutex::new(String::new());
    let show = || {
        let s = start.elapsed().as_secs();
        let text = lock(&step).clone();
        *lock(&b.hs.line) = Some(format!("{text} · {}:{:02}", s / 60, s % 60));
        b.send_hs();
    };
    let say = |s: HsStep| {
        {
            let mut now = lock(&step);
            if *now == s.text {
                return;
            }
            *now = s.text;
        }
        show();
    };
    let ticking = Cancel::new();
    let built = std::thread::scope(|scope| {
        scope.spawn(|| {
            while !ticking.sleep(Duration::from_secs(5)) {
                if !lock(&step).is_empty() {
                    show();
                }
            }
        });
        let r = hsv.build(&http, &game, &rel, &say, &cancel);
        ticking.cancel();
        r
    });
    match built {
        Ok(msg) => b.toast(&msg, Some("success")),
        Err(e) if tf_logic::cancel::is_cancelled(&e) => b.toast(&format!("Stopped. <b>{}</b> is as it was before.", hs::NAME), None),
        Err(e) => {
            log::write(&format!("hs: build: {e:?}"));
            *lock(&b.hs.problem) = Some(e.to_string());
            b.toast(&h(&e.to_string()), Some("error"));
        }
    }
}

/// Removes it (to mods\.removed, as the Mods page's Remove does).
fn remove(b: &Backend) {
    let Some(game) = b.game_dir() else { return };
    if lock(&b.hs.line).is_some() || b.refused_while_building() {
        return;
    }
    let list = HyruleSurvivors::new(&b.ctx).mods_of(&game);
    if list.is_empty() {
        b.send_hs();
        return;
    }
    let mm = ModManager::new(&b.ctx);
    let folder = mods_fn::folder_of(&game);
    match list.iter().try_for_each(|m| mm.remove(&folder, m).map(|_| ())) {
        Ok(()) => b.toast(
            &format!(
                "<b>{}</b> is removed. Its folder is kept in mods{}{}, should you want it back.",
                hs::NAME,
                std::path::MAIN_SEPARATOR,
                mods_fn::REMOVED
            ),
            Some("success"),
        ),
        Err(e) => b.toast(&h(&e.to_string()), Some("error")),
    }
    b.send_hs();
}
