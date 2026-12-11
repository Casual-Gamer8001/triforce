//! The launcher's side of the page (C#: App/Backend.cs): takes the page's messages (JSON with a "t" type; commands are
//! {t:'cmd', c:name, ...}) and answers with state. The logic lives in tf-logic (install, release, build, saves, mods),
//! tf-features (the pages' features) and tf-gamefiles (the game's files). Each area is its own module and registers its
//! commands:
//!   core.rs         first run, build, home, update, Play                (C#: Backend.Core.cs)
//!   saves.rs        the Saves page                                       (Backend.Saves.cs)
//!   mods.rs         the Mods page                                        (Backend.Mods.cs)
//!   settings.rs     the Settings page, sound, uninstall                  (Backend.Settings.cs)
//!   bench.rs        the benchmark                                        (Backend.Bench.cs)
//!   game_opts.rs    the game's options                                   (Backend.GameOpts.cs)
//!   texture_pack.rs the texture pack                                     (Backend.TexturePack.cs)
//!   randomizer.rs   the Randomizer page (OOTRR's seeds)                  (Backend.Randomizer.cs)
//!   character.rs    the Character page (Link in 3D, his colors)          (Backend.Character.cs)
//!   media.rs        the game's art and music for the page                (Backend.Media.cs)
use crate::content::Content;
use crate::host::{self, HostHandle};
use crate::log;
use serde_json::{json, Map, Value};
use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use tf_logic::startup::StartupResult;
use tf_logic::TriforceContext;

mod bench;
mod character;
mod core;
mod game_opts;
mod hs;   // ((Triforce, 12-07) the Play page's Hyrule Survivors switch (Hyraald's fan-made expansion)
mod media;
mod mods;
mod randomizer;
mod saves;
mod settings;
mod texture_pack;
mod ticker;
mod vr;   // ((Triforce, 12-06) the VR tab

/// A command's handler: the message, the paths of files dropped with it. Runs on a worker thread of its own; anything slow
/// is fine. An error is logged and shown to the player as "Something went wrong: <its message>".
pub(crate) type Handler = Arc<dyn Fn(&Arc<Backend>, &Value, &[String]) -> anyhow::Result<()> + Send + Sync>;

/// The commands, by name, as each area registers them (C#: On / OnAsync).
#[derive(Default)]
pub(crate) struct Registry {
    cmds: HashMap<String, (Handler, bool)>,
}

impl Registry {
    /// A command (C#: On): an error is logged as "cmd <name>: ...".
    pub fn on(&mut self, name: &str, f: impl Fn(&Arc<Backend>, &Value) -> anyhow::Result<()> + Send + Sync + 'static) {
        self.cmds.insert(name.to_string(), (Arc::new(move |b, m, _| f(b, m)), false));
    }


    /// A long command (C#: OnAsync): an error is logged as "<name>: ...".
    pub fn on_async(&mut self, name: &str, f: impl Fn(&Arc<Backend>, &Value) -> anyhow::Result<()> + Send + Sync + 'static) {
        self.cmds.insert(name.to_string(), (Arc::new(move |b, m, _| f(b, m)), true));
    }
}

pub struct Backend {
    pub(crate) host: HostHandle,
    pub(crate) content: Arc<Content>,
    pub(crate) data_dir: PathBuf,
    pub(crate) ctx: TriforceContext,
    pub(crate) start: StartupResult,
    cmds: HashMap<String, (Handler, bool)>,
    /// The screen the page shows (its 'screen' message).
    pub(crate) page_screen: Mutex<Option<String>>,
    pub(crate) core: core::State,
    pub(crate) saves: saves::State,
    pub(crate) mods: mods::State,
    pub(crate) bench: bench::State,
    pub(crate) game_opts: game_opts::State,
    pub(crate) texture_pack: texture_pack::State,
    pub(crate) randomizer: randomizer::State,
    pub(crate) character: character::State,
    pub(crate) media: media::State,
    pub(crate) vr_state: vr::State,
    pub(crate) hs: hs::State,
}

impl Backend {
    pub fn new(
        host: HostHandle,
        content: Arc<Content>,
        ctx: TriforceContext,
        start: StartupResult,
        data_dir: PathBuf,
    ) -> Arc<Backend> {
        let mut reg = Registry::default();
        core::register(&mut reg);
        saves::register(&mut reg);
        mods::register(&mut reg);
        settings::register(&mut reg);
        bench::register(&mut reg);
        game_opts::register(&mut reg);
        texture_pack::register(&mut reg);
        randomizer::register(&mut reg);
        character::register(&mut reg);
        vr::register(&mut reg);
        hs::register(&mut reg);
        let b = Arc::new(Backend {
            core: core::State::new(&ctx),
            saves: Default::default(),
            mods: Default::default(),
            bench: Default::default(),
            game_opts: Default::default(),
            texture_pack: Default::default(),
            randomizer: Default::default(),
            character: Default::default(),
            media: Default::default(),
            vr_state: Default::default(),
            hs: Default::default(),
            host,
            content,
            data_dir,
            ctx,
            start,
            cmds: reg.cmds,
            page_screen: Mutex::new(None),
        });
        // (the page's sources: the game's art and music, the saves' pictures, the Character page's Link)
        let w = Arc::downgrade(&b);
        b.content.set_media(Arc::new(move |kind, name| w.upgrade().and_then(|b| b.media_for(kind, name))));
        let w = Arc::downgrade(&b);
        b.content.set_save_picture(Arc::new(move |slot| w.upgrade().and_then(|b| b.save_picture(slot))));
        // (a benchmark run cut off last time: the player's options back first, as the C# RegisterBench did at construction)
        b.bench_restore_if_left();
        core::started(&b);
        character::started(&b);
        b
    }

    /// A message from the page, on the window's thread: quick, the work goes to workers.
    pub fn on_message(self: &Arc<Self>, json: String, files: Vec<String>) {
        let m: Value = match serde_json::from_str(&json) {
            Ok(m) => m,
            Err(_) => {
                let cut: String = json.chars().take(200).collect();
                let shown = if json.chars().count() > 200 { format!("{cut}...") } else { json.clone() };
                log::write(&format!("bad message {shown}"));
                return;
            }
        };
        // ((Triforce, 11-26) only an object with a string t: an array or a number threw out of the window's message event)
        let Some(t) = m.as_object().and_then(|o| o.get("t")).and_then(|t| t.as_str()).map(str::to_string) else {
            log::write("bad message (not a command)");
            return;
        };
        match t.as_str() {
            // (on a worker, as commands are: reading the game's art and music, the saves and the settings rows took the
            // window's own thread, and the window hung until they were done)
            "ready" => self.guarded("ready", core::on_ready),
            "win" => match m.get("a").and_then(|a| a.as_str()) {
                Some("min") => self.host.minimize(),
                Some("max") => self.host.toggle_maximize(),
                Some("close") => core::request_close(self),
                _ => {}
            },
            "log" => log::write(&format!("page: {}", m.get("s").and_then(|s| s.as_str()).unwrap_or(""))),
            "pick" => self.on_pick(m.get("kind").and_then(|k| k.as_str()) == Some("folder")),
            "drop" => {
                if let Some(f) = files.first().cloned() {
                    self.guarded("intake", move |b| core::intake(b, &f));
                }
            }
            "cmd" => {
                let c = m.get("c").and_then(|c| c.as_str()).unwrap_or("").to_string();
                // (a color is taken here, in the order the page sent it, so a 'settings.list' after it sends it back)
                if c == "color" {
                    core::color_arrived(self, &m);
                }
                match self.cmds.get(&c) {
                    Some((h, long)) => {
                        let (h, long, b) = (h.clone(), *long, self.clone());
                        std::thread::spawn(move || {
                            let what = if long { c.clone() } else { format!("cmd {c}") };
                            b.catching(&what, || h(&b, &m, &files));
                        });
                    }
                    None => log::write(&format!("unhandled cmd {c}")),
                }
            }
            _ => {}
        }
    }

    /// Runs `f` on a worker of its own; an error (or a panic) is logged and shown (C#: Guarded).
    pub(crate) fn guarded(self: &Arc<Self>, what: &str, f: impl FnOnce(&Arc<Backend>) -> anyhow::Result<()> + Send + 'static) {
        let (b, what) = (self.clone(), what.to_string());
        std::thread::spawn(move || b.catching(&what, || f(&b)));
    }

    /// `f` here, its error (or panic) logged as "<what>: ..." and shown as "Something went wrong: <message>".
    pub(crate) fn catching(&self, what: &str, f: impl FnOnce() -> anyhow::Result<()>) {
        let message = match std::panic::catch_unwind(std::panic::AssertUnwindSafe(f)) {
            Ok(Ok(())) => return,
            Ok(Err(e)) => {
                log::write(&format!("{what}: {e:?}"));
                e.to_string()
            }
            Err(p) => {
                let text = p
                    .downcast_ref::<&str>()
                    .map(|s| s.to_string())
                    .or_else(|| p.downcast_ref::<String>().cloned())
                    .unwrap_or_else(|| "a panic".to_string());
                log::write(&format!("{what}: panicked: {text}"));
                text
            }
        };
        self.toast(&format!("Something went wrong: {}", h(&message)), Some("error"));
    }

    // ---------------- talking to the page ----------------
    pub fn send(&self, n: Value) {
        self.host.post(n.to_string());
    }

    /// Parts of the page's state, e.g. send_state(json!({"saves": ...})).
    pub fn send_state(&self, parts: Value) {
        let mut o = match parts {
            Value::Object(o) => o,
            _ => Map::new(),
        };
        o.insert("t".into(), "state".into());
        self.send(Value::Object(o));
    }

    pub fn go(&self, screen: &str) {
        self.send(json!({"t": "go", "s": screen}));
    }

    pub fn sfx(&self, id: &str) {
        self.send(json!({"t": "sfx", "id": id}));
    }

    /// A short line at the top (HTML: keep it to b/em/span; encode anything from outside with h()).
    pub fn toast(&self, html: &str, sfx: Option<&str>) {
        let mut o = json!({"t": "toast", "html": html});
        if let Some(s) = sfx {
            o["sfx"] = s.into();
        }
        self.send(o);
    }

    pub fn copy(&self, text: &str) {
        self.send(json!({"t": "copy", "text": text}));
    }

    /// A list to choose one from. The choice comes back as the command `reply` with {id, ctx}.
    pub fn choice(
        &self,
        title: &str,
        text_html: Option<&str>,
        reply: &str,
        options: impl IntoIterator<Item = (String, String, Option<String>, bool)>,
        ok: &str,
        context: Option<&str>,
    ) {
        let arr: Vec<Value> = options
            .into_iter()
            .map(|(id, name, sub, sel)| json!({"id": id, "name": name, "sub": sub, "sel": sel}))
            .collect();
        self.send(json!({"t": "choice", "title": title, "text": text_html, "reply": reply, "options": arr, "ok": ok, "ctx": context}));
    }

    /// A question with buttons. The pressed button's id comes back as the command `reply` with {id, ctx}. One button at
    /// most is the main (gold) one.
    pub fn ask(&self, title: &str, html: &str, reply: &str, buttons: &[(&str, &str, bool)], context: Option<&str>) {
        let arr: Vec<Value> = buttons.iter().map(|(id, label, main)| json!({"id": id, "label": label, "main": main})).collect();
        self.send(json!({"t": "ask", "title": title, "html": html, "reply": reply, "buttons": arr, "ctx": context}));
    }

    /// The built game folder (None before the first build).
    pub fn game_dir(&self) -> Option<PathBuf> {
        tf_logic::game::Game::new(&self.ctx).current()
    }

    /// A file / folder picker on the window's thread (it must be), then the answer on a worker.
    pub fn pick_then(
        self: &Arc<Self>,
        folder: bool,
        title: &str,
        then: impl FnOnce(&Arc<Backend>, &Path) -> anyhow::Result<()> + Send + 'static,
        filter_name: &str,
        pattern: &str,
    ) {
        let b = self.clone();
        self.host.pick(folder, title, filter_name, pattern, move |path| b.catching("pick", || then(&b, &path)));
    }

    fn on_pick(self: &Arc<Self>, folder: bool) {
        let title = if folder { "Choose the folder with romfs and exefs in it" } else { "Choose your game" };
        self.pick_then(
            folder,
            title,
            |b, p| {
                let p = p.to_string_lossy().into_owned();
                b.guarded("intake", move |b| core::intake(b, &p));
                Ok(())
            },
            "Game file (*.nup)",
            "*.nup",
        );
    }

    pub fn shutdown(&self) {
        let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| core::stop_everything(self)));
        if let Some(lock) = self.start.lock.as_ref() {
            let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| lock.release()));
        }
    }

    pub(crate) fn custom_chrome(&self) -> bool {
        host::CUSTOM_CHROME
    }
}

/// WebUtility.HtmlEncode: < > & " ' as entities, and the characters 160..255 and those past the BMP as numeric ones.
pub fn h(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    for c in s.chars() {
        match c {
            '<' => out.push_str("&lt;"),
            '>' => out.push_str("&gt;"),
            '&' => out.push_str("&amp;"),
            '"' => out.push_str("&quot;"),
            '\'' => out.push_str("&#39;"),
            c if (c as u32) >= 160 && (c as u32) < 256 => out.push_str(&format!("&#{};", c as u32)),
            c if (c as u32) > 0xFFFF => out.push_str(&format!("&#{};", c as u32)),
            c => out.push(c),
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn html_is_encoded_as_webutility_does() {
        assert_eq!(h("<b>Tom & \"Jerry\"'s</b>"), "&lt;b&gt;Tom &amp; &quot;Jerry&quot;&#39;s&lt;/b&gt;");
        assert_eq!(h("café"), "caf&#233;");
        assert_eq!(h("·"), "&#183;");
        assert_eq!(h("…"), "…", "past 255 in the BMP: as it is");
        assert_eq!(h("🎮"), "&#127918;");
    }
}
