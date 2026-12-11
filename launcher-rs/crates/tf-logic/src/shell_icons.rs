//! Ports `launcher/Logic/ShellIcons.cs` ((Triforce, 12-05)): the owner's desktop shortcut kept the classic crest after the
//! Christmas launcher was installed: the shortcut names TriforceSetup.exe's own icon, the exe was replaced in place with the
//! Christmas crest in it, and Explorer went on showing the icon it had cached for that path. So once after the launcher
//! changed (its version or its exe's time), and after a build that updated the game, the shell is told: the launcher, its
//! two shortcuts and the game's exe.

use std::path::{Path, PathBuf};

use crate::build_info;
use crate::platform::i_platform::ShortcutPlace;
use crate::triforce_context::TriforceContext;

/// The setting that holds what the icons were last told for: "&lt;version&gt;|&lt;exe time ticks&gt;".
pub const SETTING: &str = "IconsFor";

/// .NET's ticks (100 ns since 0001-01-01) at the Unix epoch, for a stamp the C# launcher would write the same.
const TICKS_AT_EPOCH: i64 = 621_355_968_000_000_000;

/// .NET's ticks at 1601-01-01, what File.GetLastWriteTimeUtc gives for a file that is not there.
const TICKS_AT_1601: i64 = 504_911_232_000_000_000;

/// What the installed launcher's icons stand for: its version and its exe's last write (File.GetLastWriteTimeUtc's ticks:
/// 1601-01-01's when the file is not there, 0 when it cannot be read).
pub fn stamp(ctx: &TriforceContext) -> String {
    let ticks = match std::fs::metadata(ctx.self_path()) {
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => TICKS_AT_1601,
        m => m
            .and_then(|m| m.modified())
            .ok()
            .and_then(|t| t.duration_since(std::time::UNIX_EPOCH).ok())
            .map(|d| TICKS_AT_EPOCH + (d.as_nanos() / 100) as i64)
            .unwrap_or(0),
    };
    format!("{}|{}", build_info::VERSION, ticks)
}

/// The files whose icons the shell shows for Triforce: the launcher, its shortcuts, the game's exe (when built).
pub fn paths(ctx: &TriforceContext) -> Vec<PathBuf> {
    let p = ctx.platform();
    let mut list = vec![ctx.self_path().to_path_buf(), p.shortcut_path(ShortcutPlace::Desktop), p.shortcut_path(ShortcutPlace::StartMenu)];
    if let Some(g) = ctx.settings().game_folder() {
        list.push(Path::new(&g).join("Triforce.exe"));
    }
    list
}

/// (a start of the installed launcher, Windows) Once a launcher: told when the stamp is not the one told last. True when it
/// told the shell.
pub fn after_start(ctx: &TriforceContext) -> bool {
    if !ctx.is_windows() || !ctx.running_installed() {
        return false;
    }
    let stamp = stamp(ctx);
    if ctx.settings().get(SETTING).as_deref() == Some(stamp.as_str()) {
        return false;
    }
    tell(ctx, &format!("the launcher changed ({stamp})"));
    if let Err(e) = ctx.settings().set(SETTING, &stamp) {
        ctx.log().write(&format!("icons: the stamp could not be kept ({e})"));
    }
    true
}

/// (a build that updated the game ended well, Windows) The game's exe, rebuilt with the crest of its release.
pub fn after_update_build(ctx: &TriforceContext) {
    if ctx.is_windows() {
        tell(ctx, "the game was updated");
    }
}

fn tell(ctx: &TriforceContext, why: &str) {
    match ctx.platform().icons_changed(&paths(ctx), true) {
        Ok(()) => ctx.log().write(&format!("icons: the shell told to show Triforce's icons afresh: {why}")),
        Err(e) => ctx.log().write(&format!("icons: the shell could not be told ({e})")),
    }
}
