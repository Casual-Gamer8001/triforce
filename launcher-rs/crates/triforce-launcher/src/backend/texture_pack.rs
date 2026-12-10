//! ((Triforce, 11-25) The Play screen's Remastered textures row, under the Evil HD switch: Evil HD's texture pack downloaded
//! into the game folder (tf_features TexturePack), stopped and gone on with, or removed. The pack is hosted apart from the
//! release; the game shows it while Evil HD is on, from its next start. (C#: App/Backend.TexturePack.cs)
use super::{h, Backend, Registry};
use crate::log;
use anyhow::Result;
use serde_json::{json, Value};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};
use tf_features::texture_pack::{TexturePack, TexturePackHave, TexturePackManifest, TexturePackProgress};
use tf_logic::game::Game;
use tf_logic::guard::download::create_http;
use tf_logic::guard::space::NoRoom;
use tf_logic::Cancel;

#[derive(Default)]
pub(crate) struct State {
    cts: Mutex<Option<Cancel>>,
    manifest: Mutex<Option<Arc<TexturePackManifest>>>,
    /// (packFrac, packLine)
    progress: Mutex<(f64, String)>,
    // ((Triforce, 11-26) set while the pack downloads: two clicks started two installs into one folder)
    busy: AtomicBool,
}

fn lock<T>(m: &Mutex<T>) -> std::sync::MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

pub(super) fn register(r: &mut Registry) {
    r.on_async("texpack", |b, _| pack_ask(b));
    r.on_async("texpack.go", |b, m| match m.get("id").and_then(|v| v.as_str()) {
        Some("go") => run_pack(b),
        Some("rm") => remove_pack(b),
        _ => Ok(()),
    });
    r.on("texpackstop", |b, _| {
        if let Some(c) = lock(&b.texture_pack.cts).as_ref() {
            c.cancel();
        }
        Ok(())
    });
}

/// (bytes / 2^30).ToString("0.0") + " GB" (the invariant culture: halves away from zero; a size over 2^30 is exact in tenths).
fn pack_gb(bytes: i64) -> String {
    let tenths = (bytes as f64 / (1i64 << 30) as f64 * 10.0).round() as i64;
    format!("{}{}.{} GB", if tenths < 0 { "-" } else { "" }, tenths.abs() / 10, tenths.abs() % 10)
}

/// n.ToString("N0") in the invariant culture: thousands separated by commas.
fn n0(n: i64) -> String {
    let digits = n.unsigned_abs().to_string();
    let mut out = String::with_capacity(digits.len() + digits.len() / 3 + 1);
    if n < 0 {
        out.push('-');
    }
    for (i, c) in digits.chars().enumerate() {
        if i > 0 && (digits.len() - i) % 3 == 0 {
            out.push(',');
        }
        out.push(c);
    }
    out
}

/// The minutes a download takes at 100 Mbit/s, rounded up.
fn minutes_at_100_mbit(bytes: i64) -> i32 {
    (bytes as f64 / (100e6 / 8.0) / 60.0).ceil() as i32
}

impl Backend {
    /// The row's state for the Play screen (C#: PackState).
    pub(crate) fn pack_state(&self) -> Value {
        let Some(g) = self.game_dir() else { return json!({"have": "nogame"}) };
        let m = lock(&self.texture_pack.manifest).clone();
        let have = TexturePack::new(&self.ctx, None).have(&g, m.as_deref());
        let busy = lock(&self.texture_pack.cts).is_some();
        let (frac, line) = lock(&self.texture_pack.progress).clone();
        json!({
            "have": match have { TexturePackHave::Installed => "installed", TexturePackHave::Partial => "partial", _ => "none" },
            "busy": busy, "frac": frac, "line": line,
            "size": m.map(|m| pack_gb(m.download)).unwrap_or_else(|| "18 GB".to_string()),
        })
    }

    fn send_pack(&self) {
        self.send_state(json!({"texpack": self.pack_state()}));
    }
}

fn pack_ask(b: &Arc<Backend>) -> Result<()> {
    let Some(g) = b.game_dir() else {
        b.toast("Build the game first.", Some("error"));
        return Ok(());
    };
    if lock(&b.texture_pack.cts).is_some() {
        return Ok(());
    }
    let tp = TexturePack::new(&b.ctx, None);
    let m = match tp.manifest(&create_http(), &Cancel::none()) {
        Ok(m) => Arc::new(m),
        Err(e) => {
            log::write(&format!("texture pack: no manifest from {}: {e}", tp.base_url()));
            b.toast(
                if tp.have(&g, None) == TexturePackHave::Installed {
                    "The remastered textures are installed. (The download page could not be reached to check for a newer pack.)"
                } else {
                    "The remastered textures could not be reached. Check your internet connection and try again."
                },
                Some("error"),
            );
            return Ok(());
        }
    };
    *lock(&b.texture_pack.manifest) = Some(m.clone());
    let have = tp.have(&g, Some(&m));
    b.send_pack();
    if have == TexturePackHave::Installed {
        b.ask(
            "Remastered textures",
            &format!(
                "<p>Evil HD's remastered textures are installed in your game folder. The game shows them while <b>Evil HD</b> is on.</p>\
                 <p>Remove them to free {}. You can download them again any time.</p>",
                pack_gb(m.unpacked)
            ),
            "texpack.go",
            &[("no", "Keep them", true), ("rm", "Remove", false)],
            None,
        );
        return Ok(());
    }
    let left = tp.remaining(&g, &m);
    let partial = have == TexturePackHave::Partial;
    b.ask(
        "Remastered textures",
        &format!(
            "<p>{} of the game's textures, remastered at twice the detail with their own grain kept. \
             The game shows them while <b>Evil HD</b> is on, from its next start.</p>\
             <p><b>{} to download</b>{} (about {} minutes at 100 Mbit/s), unpacked into your game folder as it comes. \
             You can stop any time: it goes on where it stopped.</p>\
             <p>They take more video memory: best with a graphics card of 10 GB or more.</p>",
            n0(m.textures as i64),
            pack_gb(left),
            if partial { " to finish" } else { "" },
            minutes_at_100_mbit(left)
        ),
        "texpack.go",
        &[("no", "Not now", false), ("go", if partial { "Continue" } else { "Download" }, true)],
        None,
    );
    Ok(())
}

fn run_pack(b: &Arc<Backend>) -> Result<()> {
    if b.texture_pack.busy.compare_exchange(false, true, Ordering::SeqCst, Ordering::SeqCst).is_err() {
        return Ok(());
    }
    let r = run_pack_one(b);
    b.texture_pack.busy.store(false, Ordering::SeqCst);
    r
}

fn run_pack_one(b: &Arc<Backend>) -> Result<()> {
    let Some(g) = b.game_dir() else { return Ok(()) };
    let Some(m) = lock(&b.texture_pack.manifest).clone() else { return Ok(()) };
    if lock(&b.texture_pack.cts).is_some() {
        return Ok(());
    }
    if Game::new(&b.ctx).is_running(&g) {
        b.toast("Close the game first: it reads the textures when it starts.", Some("error"));
        return Ok(());
    }
    let cancel = Cancel::new();
    *lock(&b.texture_pack.cts) = Some(cancel.clone());
    *lock(&b.texture_pack.progress) = (0.0, "Starting the download".to_string());
    b.send_pack();
    let last = Mutex::new(None::<Instant>);
    let progress = |p: TexturePackProgress| {
        *lock(&b.texture_pack.progress) = (p.fraction, p.text.clone());
        let mut last = lock(&last);
        if last.is_some_and(|t| t.elapsed() < Duration::from_millis(500)) {
            return;
        }
        *last = Some(Instant::now());
        drop(last);
        b.send_pack();
    };
    match TexturePack::new(&b.ctx, None).install(&create_http(), &g, &m, Some(&progress), &cancel) {
        Ok(()) => {
            b.toast("<b>&#9670;</b> Remastered textures installed · turn on <b>Evil HD</b> to see them", Some("success"));
            b.sfx("success");
        }
        Err(e) if tf_logic::cancel::is_cancelled(&e) => b.toast("Download stopped · it goes on where it stopped next time", None),
        Err(e) => match e.chain().find_map(|c| c.downcast_ref::<NoRoom>()) {
            Some(room) => b.toast(&h(&room.to_string()), Some("error")),
            None => {
                log::write(&format!("texture pack: {e:?}"));
                b.toast(&format!("The textures' download stopped: {}", h(&e.to_string())), Some("error"));
            }
        },
    }
    *lock(&b.texture_pack.cts) = None;
    lock(&b.texture_pack.progress).1 = String::new();
    b.send_pack();
    Ok(())
}

fn remove_pack(b: &Arc<Backend>) -> Result<()> {
    let Some(g) = b.game_dir() else { return Ok(()) };
    if lock(&b.texture_pack.cts).is_some() {
        return Ok(());
    }
    if Game::new(&b.ctx).is_running(&g) {
        b.toast("Close the game first.", Some("error"));
        return Ok(());
    }
    match TexturePack::new(&b.ctx, None).remove(&g) {
        Ok(()) => b.toast("Remastered textures removed", None),
        Err(e) => {
            log::write(&format!("texture pack: remove: {e:?}"));
            b.toast(&format!("Could not remove them: {}", h(&e.to_string())), Some("error"));
        }
    }
    b.send_pack();
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sizes_read_as_the_csharp_wrote_them() {
        assert_eq!(pack_gb(0), "0.0 GB");
        assert_eq!(pack_gb(18 * (1 << 30)), "18.0 GB");
        assert_eq!(pack_gb(1_342_177_280), "1.3 GB", "1.25 exactly: a half goes away from zero");
        assert_eq!(pack_gb(1_288_490_189), "1.2 GB");
        assert_eq!(pack_gb(19_864_223_334), "18.5 GB");
        assert_eq!(pack_gb(100 << 20), "0.1 GB");
    }

    #[test]
    fn counts_have_thousands_separators() {
        assert_eq!(n0(0), "0");
        assert_eq!(n0(999), "999");
        assert_eq!(n0(1000), "1,000");
        assert_eq!(n0(12_345), "12,345");
        assert_eq!(n0(1_234_567), "1,234,567");
        assert_eq!(n0(-4200), "-4,200");
    }

    #[test]
    fn minutes_round_up() {
        assert_eq!(minutes_at_100_mbit(0), 0);
        assert_eq!(minutes_at_100_mbit(1), 1);
        assert_eq!(minutes_at_100_mbit(750_000_000), 1, "a minute at 12.5 MB/s");
        assert_eq!(minutes_at_100_mbit(750_000_001), 2);
    }
}
