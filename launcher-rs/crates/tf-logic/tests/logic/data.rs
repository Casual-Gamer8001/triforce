//! Ports `launcher/LogicTests/Tests.Data.cs`: saves, mods, the Linux update's rules and Steam. The C#'s listing read the owner's
//! own lab game folder (read only); here its saves are made up in the test root. GameBanana's checks test tf-features.

use std::collections::HashMap;
use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::time::{Duration, SystemTime};

use anyhow::Result;
use tf_logic::guard::partial;
use tf_logic::guard::save_lock;
use tf_logic::linux_update::{self, FormatException};
use tf_logic::mods::mod_manager::ModManager;
use tf_logic::mods::mods::{self, Mod, ModsException};
use tf_logic::platform::linux_platform::LinuxPlatform;
use tf_logic::saves::{self, Saves};
use tf_logic::steam::{self, steam_vdf, SteamException, SteamLibrary};

use crate::harness::*;

fn plus(p: &Path, s: &str) -> PathBuf {
    let mut o = p.as_os_str().to_os_string();
    o.push(s);
    o.into()
}

fn modified(p: &Path) -> Option<SystemTime> {
    std::fs::metadata(p).and_then(|m| m.modified()).ok()
}

// ---- saves ----

/// A made-up caption.sav: a header, then a JPEG's first and last bytes (FF D8 FF ... FF D9), as the game's are laid out.
fn caption(n: u8) -> Vec<u8> {
    let mut b = b"CAPTION\0".to_vec();
    b.extend_from_slice(&[0u8; 24]);
    b.extend_from_slice(&[0xFF, 0xD8, 0xFF, 0xE0, n, n, n, n, 0xFF, 0xD9]);
    b
}

pub fn saves_listing() -> Result<()> {
    // (made up here: the C# read the owner's lab game folder, read only)
    let root = new_root("saves-list");
    let c = ctx(&root);
    let saves = Saves::new(&c);
    let game = root.join("Games").join("Triforce");
    if cfg!(windows) {
        equal(game.join("user").join("save").join(saves::TRIFORCE_UID), saves.triforce_folder(&game), "Triforce's save folder")?;
    }
    let folder = saves.triforce_folder(&game);
    write(&folder.join("option.sav"), "options");
    let start = SystemTime::now() - Duration::from_secs(3600);
    for (i, slot) in [0usize, 2, 4].iter().enumerate() {
        let dir = folder.join(format!("slot_{slot:02}"));
        write(&dir.join("progress.sav"), "progress");
        let cap = dir.join("caption.sav");
        std::fs::write(&cap, caption(i as u8))?;
        std::fs::File::options().write(true).open(&cap)?.set_modified(start + Duration::from_secs(60 * i as u64))?;
    }
    let slots = saves.slots(&game);
    equal(6, slots.len(), "six files")?;
    let used: Vec<_> = slots.iter().filter(|s| s.used).collect();
    check(!used.is_empty(), "slots in use")?;
    for s in &used {
        let cap = s.caption.clone().ok_or_else(|| fail(format!("File {} has its caption.sav", s.file_number())))?;
        check(cap.is_file(), format!("File {} has its caption.sav", s.file_number()))?;
        let bytes = std::fs::read(&cap)?;
        let jpeg = bytes.windows(3).position(|w| w == [0xFF, 0xD8, 0xFF]);
        check(jpeg.is_some_and(|j| j > 0), format!("File {}'s caption holds a JPEG (at {jpeg:?})", s.file_number()))?;
        check(s.written.is_some(), "written time")?;
    }
    let newest = saves.newest(&game).ok_or_else(|| fail("the newest"))?;
    let newest_time = newest.caption.as_deref().and_then(modified);
    check(used.iter().all(|s| s.caption.as_deref().and_then(modified) <= newest_time), "the newest is the caption written last")?;
    equal(Some(4), Some(newest.index), "File 5 was saved last")?;
    let set = saves::describe("Triforce", &saves.triforce_newest(&game));
    check(!set.empty && set.slots == used.len() as i32, format!("described: {} slots", set.slots))
}

pub fn saves_copy() -> Result<()> {
    if !cfg!(windows) {
        return Ok(()); // (the emulators' Windows folders under the test root: Roaming, Local)
    }
    let root = new_root("saves-copy");
    let c = ctx(&root);
    let saves = Saves::new(&c);
    let eden = root
        .join("Roaming")
        .join("eden")
        .join("nand")
        .join("user")
        .join("save")
        .join("0000000000000000")
        .join("ABCDEF0123456789ABCDEF0123456789")
        .join(saves::TITLE_ID);
    make_save(&eden, "eden", 3);
    let ryu = root.join("Roaming").join("Ryujinx").join("bis").join("user").join("save").join("0000000000000001").join("0");
    make_save(&ryu, "ryujinx", 1);
    let navi_game = root.join("Local").join("Programs").join("NX2navi").join("game");
    let navi = navi_game.join("profile").join("save").join("0123456789abcdef0123456789abcdef");
    make_save(&navi, "navi", 1);
    let found = saves.find_emulator_saves();
    let names = found.iter().map(|f| f.name.as_str()).collect::<Vec<_>>().join(", ");
    check(found.iter().any(|f| f.name == "Eden" && f.slots == 3), format!("Eden found: {names}"))?;
    check(found.iter().any(|f| f.name == "Ryujinx") && found.iter().any(|f| f.name == "NX2navi"), "Ryujinx and NX2navi found")?;
    equal(None, saves.running_game(), "nothing runs inside the test root")?;
    let eden_set = found.iter().find(|f| f.name == "Eden").cloned().ok_or_else(|| fail("Eden"))?;
    let game = root.join("Games").join("Triforce");
    let tf = saves.triforce_folder(&game);
    make_save(&tf, "triforce", 1);
    let user = c.platform().user_folder(&game);
    std::fs::create_dir_all(user.join("save-tx").join(saves::TRIFORCE_UID).join("work"))?;
    let backup = saves.import(&eden_set, &game)?.ok_or_else(|| fail("a backup"))?;
    check(read(&backup.join("option.sav")) == "triforce", "Triforce's saves backed up first")?;
    check(
        backup.starts_with(c.save_backups_folder()) && s(&backup).ends_with("_Triforce-before-Eden"),
        format!("the backup's name: {}", backup.display()),
    )?;
    equal("eden".to_string(), read(&tf.join("option.sav")), "Eden's saves in Triforce")?;
    equal(3, saves.slots(&game).iter().filter(|s| s.used).count(), "three files now")?;
    check(!user.join("save-tx").join(saves::TRIFORCE_UID).exists(), "the old save's transaction removed")?;
    check(user.join("save.lock").is_file(), "the game's lock was taken across the copy")?;
    check(!plus(&tf, partial::SUFFIX).exists() && !plus(&tf, partial::ASIDE).exists(), "no partial left")?;
    // (out: a waiting commit is the newest save)
    let ready = user.join("save-tx").join(saves::TRIFORCE_UID).join("ready-2");
    make_save(&ready, "ready", 2);
    equal(ready.clone(), saves.triforce_newest(&game), "the waiting commit")?;
    let target = saves::describe("Ryujinx", &ryu);
    let b2 = saves.export(&game, &target)?;
    equal("ready".to_string(), read(&ryu.join("option.sav")), "Triforce's newest out to Ryujinx")?;
    check(b2.as_ref().is_some_and(|b| read(&b.join("option.sav")) == "ryujinx"), "Ryujinx's backed up")?;
    equal(Some(user.join("save.lock")), save_lock::path_of(&ready), "a commit's lock is its user folder's")?;
    let navi_profile = navi.parent().and_then(Path::parent).map(Path::to_path_buf).unwrap_or_default();
    equal(Some(navi_profile.join("instance.lock")), save_lock::path_of(&navi), "NX2navi's lock")?;
    // (only inside the test root; the C# named the owner's lab folder here, a made-up one outside the root does the same)
    let outside = base().join("outside-the-root").join("user").join("save").join(saves::TRIFORCE_UID);
    throws_any(saves.export(&game, &saves::describe("lab", &outside)), "a test run writes no save outside its root")?;
    check(!outside.exists(), "nothing written there")?;
    equal(Some(navi.clone()), saves::find_in(&navi_game), "a chosen NX2navi game folder")?;
    equal(Some(eden.clone()), saves::find_in(&root.join("Roaming").join("eden")), "a chosen emulator folder, searched down")?;
    // ((Triforce, 11-26) in again with a commit still waiting: that newest save is backed up too, before it is taken away)
    check(ready.is_dir(), "the waiting commit is still there")?;
    let b3 = saves.import(&eden_set, &game)?;
    let newest: Vec<PathBuf> = std::fs::read_dir(c.save_backups_folder())?
        .flatten()
        .map(|e| e.path())
        .filter(|p| p.is_dir() && p.file_name().is_some_and(|n| n.to_string_lossy().ends_with("-newest")))
        .collect();
    check(newest.len() == 1 && read(&newest[0].join("option.sav")) == "ready", format!("the waiting commit backed up: {newest:?}"))?;
    check(b3.as_ref().is_some_and(|b| read(&b.join("option.sav")) == "eden"), "and the save folder as before")?;
    check(!ready.exists(), "then taken away, as the game would put it over the copy")?;
    // (one save folder inside the other: refused)
    throws_any(saves.copy(&eden, &eden.join("inner"), &c.save_backups_folder(), "x"), "into a folder inside the source")?;
    // (a player's own "<save>.old" beside the save folder is theirs: a copy does not touch it)
    let mine = plus(&tf, ".old");
    make_save(&mine, "my own backup", 1);
    saves.import(&eden_set, &game)?;
    equal("my own backup".to_string(), read(&mine.join("option.sav")), "the player's .old folder kept")
}

// ---- mods ----

fn make_mod(mods: &Path, folder: &str, files: &[(&str, &str)]) -> PathBuf {
    let dir = folder.split('/').fold(mods.to_path_buf(), |d, p| d.join(p));
    for (rel, text) in files {
        write(&rel.split('/').fold(dir.clone(), |d, p| d.join(p)), text);
    }
    dir
}

fn named(list: &[Mod], name: &str) -> Result<Mod> {
    list.iter().find(|m| m.name == name).cloned().ok_or_else(|| fail(format!("no mod named {name}")))
}

fn manager(c: &tf_logic::TriforceContext, runs: bool) -> ModManager {
    let mut mm = ModManager::new(c);
    mm.game_runs = Arc::new(move |_: &Path| runs);
    mm
}

pub fn mods_folder() -> Result<()> {
    let root = new_root("mods");
    let c = ctx(&root);
    let game = root.join("Games").join("Triforce");
    let dir = mods::folder_of(&game);
    let mm = manager(&c, false);
    make_mod(&dir, "Tall grass", &[("romfs/Model/Grass.bfres", "a"), ("romfs/UI/x.bntx", "b")]);
    make_mod(&dir, "Better HUD", &[("romfs/UI/X.bntx", "c")]);
    make_mod(&dir, "-Off one", &[("romfs/Sound/a.bwav", "d")]);
    make_mod(&dir, "_pack/Inner", &[("romfs/Event/e.bin", "e")]);
    make_mod(&dir, "Code mod", &[("exefs/main.ips", "PATCH"), ("cheats/c.txt", "cheat")]);
    make_mod(&dir, ".hidden", &[("romfs/a", "x")]);
    let list = mm.list(&dir, true);
    equal(
        "Better HUD,Code mod,Off one,Inner,Tall grass".to_string(),
        list.iter().map(|m| m.name.as_str()).collect::<Vec<_>>().join(","),
        "the game's order, switches ignored, dot folders left out",
    )?;
    check(!named(&list, "Off one")?.on && named(&list, "Inner")?.off_above.as_deref() == Some("_pack"), "off, and off by its folder")?;
    let conflicts = mods::conflicts(&list);
    equal(1, conflicts.len(), "one shared file")?;
    equal("ui/x.bntx", conflicts[0].file.as_str(), "keyed in lower case with /")?;
    equal("Tall grass", conflicts[0].winner().name.as_str(), "the last one wins")?;
    equal("2 game files".to_string(), mods::carries(&named(&list, "Tall grass")?), "carries")?;
    equal("1 code patch file, 1 cheat file".to_string(), mods::carries(&named(&list, "Code mod")?), "code")?;
    // (the build mark)
    check(mm.needs_rebuild(&game), "code patches never built: build again")?;
    mm.mark_built(&game)?;
    check(!mm.needs_rebuild(&game), "marked")?;
    equal(16, mods::code_state(&list).len(), "16 hex digits")?;
    // (on/off, order, remove)
    let off = mm.set_on(&dir, &named(&list, "Better HUD")?, false, None)?;
    equal(dir.join("-Better HUD"), off, "off is a - in front")?;
    throws::<ModsException, _>(mm.set_on(&dir, &named(&mm.list(&dir, true), "Inner")?, true, None), "a folder above switches it off")?;
    mm.set_on(&dir, &named(&mm.list(&dir, true), "Code mod")?, false, None)?;
    check(mm.needs_rebuild(&game), "a code mod switched off: build again")?;
    check(mm.move_(&dir, &named(&mm.list(&dir, true), "Tall grass")?, false)?, "moved earlier")?;
    let tops = mods::tops(&mm.list(&dir, true));
    check(tops.iter().all(|t| mods::parse(t).1.is_some()), format!("every folder numbered: {}", tops.join(",")))?;
    check(
        tops.iter().any(|t| t == "-01-Better HUD") || tops.iter().any(|t| t.starts_with("-0") && t.ends_with("Better HUD")),
        format!("the switch kept in front of the number: {}", tops.join(",")),
    )?;
    let order: Vec<String> = mm.list(&dir, true).into_iter().map(|m| m.name).collect();
    let at = |n: &str| order.iter().position(|m| m == n);
    check(at("Tall grass") < at("Inner"), format!("Tall grass passed Inner: {}", order.join(",")))?;
    check(!mm.move_(&dir, &mm.list(&dir, true)[0], false)?, "the first cannot go earlier")?;
    let removed = mm.remove(&dir, &named(&mm.list(&dir, true), "Tall grass")?)?;
    check(removed.starts_with(dir.join(mods::REMOVED)) && removed.is_dir(), "removed to .removed, nothing deleted")?;
    check(mm.list(&dir, true).iter().all(|m| m.name != "Tall grass"), "out of the list")?;
    let busy = manager(&c, true);
    let e = throws::<ModsException, _>(busy.remove(&dir, &busy.list(&dir, true)[0]), "refused while the game runs")?;
    equal("Close the game first. Mods are added, switched, ordered and removed only while it is not running.", e.0.as_str(), "said so")?;
    // (the romfs file the game reads)
    make_mod(&dir, "99-Sound", &[("romfs/Sound/Resource/Stream/SE_Sys_Do00.bwav", "mod's")]);
    write(&game.join("romfs").join("Sound").join("Resource").join("Stream").join("SE_Sys_Cancel00.bwav"), "game's");
    let file = |rel: &str| mm.romfs_file(&game, rel).map(|p| read(&p));
    equal(Some("mod's".to_string()), file("Sound/Resource/Stream/SE_Sys_Do00.bwav"), "a mod's file wins")?;
    equal(Some("game's".to_string()), file("Sound/Resource/Stream/SE_Sys_Cancel00.bwav"), "else the game's")?;
    equal(None, mm.romfs_file(&game, "../secret"), "no way out")?;
    equal((true, Some(2), "Grass".to_string()), mods::parse("-02-Grass"), "parse")?;
    equal((false, None, "4K-grass".to_string()), mods::parse("4K-grass"), "4K- is a name")?;
    check(mods::compare("a", "B") < 0 && mods::compare("_", "a") < 0, "_stricmp order")
}

/// ((Triforce, 12-05) C#: Tests.Character.cs ModsReorderKeepsLauncherFolders) A reorder numbers the player's mods; the launcher's
/// own ~ folders (the colours, the seeds) keep their names, after them, and never move.
pub fn mods_reorder_keeps_launcher_folders() -> Result<()> {
    use tf_logic::mods::mod_manager::{LINKLE_COLORS_FOLDER, LINK_COLORS_FOLDER};
    let root = new_root("mods-reorder-own");
    let c = ctx(&root);
    let dir = mods::folder_of(&root.join("game"));
    let mm = manager(&c, false);
    for f in ["01-Grass", "02-HUD", "Zelda tunic"] {
        make_mod(&dir, f, &[(&format!("romfs/Tex/{f}.bntx.zs"), f)]);
    }
    let linkle_off = format!("-{LINKLE_COLORS_FOLDER}");
    let own = [LINK_COLORS_FOLDER, linkle_off.as_str(), "~Randomizer Saturday race!", "_~Randomizer Old"];
    for f in own {
        make_mod(&dir, f, &[("romfs/Event/x.bin", f)]);
    }
    check(
        own.iter().all(|f| ModManager::launcher_own(f))
            && !ModManager::launcher_own("03-~Link colors")
            && !ModManager::launcher_own("Randomizer old seed")
            && !ModManager::launcher_own("01-Grass"),
        "the launcher's own folders, by name (one numbered by hand is the player's)",
    )?;
    check(mm.move_(&dir, &named(&mm.list(&dir, true), "HUD")?, false)?, "HUD moved earlier")?;
    let tops = mods::tops(&mm.list(&dir, true));
    let mut sorted: Vec<&str> = own.to_vec();
    sorted.sort_by(|a, b| mods::compare(a.trim_start_matches(['-', '_']), b.trim_start_matches(['-', '_'])).cmp(&0));
    equal(
        format!("01-HUD,02-Grass,03-Zelda tunic,{}", sorted.join(",")),
        tops.join(","),
        "the player's mods numbered anew; the launcher's folders keep their names, after them",
    )?;
    check(!mm.move_(&dir, &named(&mm.list(&dir, true), "Zelda tunic")?, true)?, "the last numbered mod cannot pass the launcher's folders")?;
    let link = mm.list(&dir, true).into_iter().find(|m| m.folder == LINK_COLORS_FOLDER).expect("the colours' folder");
    check(!mm.move_(&dir, &link, false)?, "a launcher folder does not move")?;
    check(own.iter().all(|f| dir.join(f).is_dir()), "all still there under their names")
}

/// A zip of entries; ("@link", name) is a link entry whose target is the text.
fn zip_with(entries: &[(&str, &str)]) -> Vec<u8> {
    let mut w = zip::ZipWriter::new(std::io::Cursor::new(Vec::new()));
    let o: zip::write::SimpleFileOptions = zip::write::SimpleFileOptions::default();
    for (name, text) in entries {
        if let Some(link) = name.strip_prefix('@') {
            // (Unix's link type in the attributes' high half: 0xA1FF << 16, as the C# set it)
            w.add_symlink(link, *text, o).expect("a link entry");
        } else {
            w.start_file(*name, o).expect("entry");
            w.write_all(text.as_bytes()).expect("its bytes");
        }
    }
    w.finish().expect("zip").into_inner()
}

pub fn mods_archives() -> Result<()> {
    let root = new_root("modzip");
    let c = ctx(&root);
    let game = root.join("Games").join("Triforce");
    let dir = mods::folder_of(&game);
    let mm = manager(&c, false);
    let good = root.join("Cool Link.zip");
    std::fs::write(&good, zip_with(&[("contents/0400486024DEC000/romfs/Model/Link.bfres", "link"), ("readme.txt", "hi")]))?;
    let m = mm.add(&dir, &good, None)?;
    equal("Cool Link", m.name.as_str(), "named after the archive when its folder is generic")?;
    equal(vec!["model/link.bfres".to_string()], m.files.clone(), "its file")?;
    let adding = std::fs::read_dir(&dir)?.flatten().any(|e| e.path().is_dir() && e.file_name().to_string_lossy().starts_with(".adding-"));
    check(!adding, "the temporary folder removed")?;
    std::fs::write(&good, zip_with(&[("Hat/romfs/UI/hat.bntx", "hat")]))?;
    equal("Hat".to_string(), mm.add(&dir, &good, None)?.name, "named after its own folder")?;
    let refused = |name: &str, entries: &[(&str, &str)], words: &str| -> Result<()> {
        let f = root.join(name);
        std::fs::write(&f, zip_with(entries))?;
        let e = throws::<ModsException, _>(mm.add(&dir, &f, None), name)?;
        check(e.0.contains(words), format!("{name}: {}", e.0))
    };
    refused("escape.zip", &[("../../evil/romfs/x", "x")], "leaves its own folder")?;
    refused("device.zip", &[("m/romfs/CON.txt", "x")], "device")?;
    refused("two.zip", &[("a/romfs/x", "x"), ("b/romfs/y", "y")], "versions to choose from")?;
    refused("none.zip", &[("just/a/file.txt", "x")], "no romfs, exefs or cheats")?;
    refused("other.zip", &[("contents/0100000000010000/romfs/x", "x")], "another game")?;
    refused("link.zip", &[("@m/romfs/link", "/etc/passwd")], "link")?;
    // (the zip crate writes no two entries of one name; two that differ only in case are one file on Windows all the same)
    refused("dup.zip", &[("m/romfs/a", "1"), ("m/romfs/A", "2")], "two files of one name")?;
    let mut big = manager(&c, false);
    big.max_bytes = 10;
    std::fs::write(&good, zip_with(&[("m/romfs/big", &"x".repeat(100))]))?;
    check(throws::<ModsException, _>(big.add(&dir, &good, None), "too big")?.0.contains("more than"), "the size bound")?;
    throws::<ModsException, _>(mm.add(&dir, &root.join("x.txt"), None), "not an archive")?;
    equal("Mod".to_string(), mods::clean("..."), "clean: nothing left")?;
    equal("Mod".to_string(), mods::clean("NUL"), "clean: a device")?;
    equal("Tall grass".to_string(), mods::clean("-_Tall grass. "), "clean: switches and dots")?;
    equal(2, mm.list(&dir, true).len(), "only the two good ones added")
}

// ---- Linux update logic (tests/test_linux_update.py's cases) ----

pub fn linux_logic() -> Result<()> {
    let m = |g: Option<&str>, t: &str, l: Option<&str>, p: bool, k: bool| linux_update::choose_mode(g, Some(t), l, p, k);
    equal("update-game", m(Some("v1"), "v2", Some("v2"), false, true), "1")?;
    equal("up-to-date", m(Some("v2"), "v2", Some("v2"), false, true), "2")?;
    equal("up-to-date", m(Some("v1"), "v1", None, false, true), "3")?;
    equal("update-game", m(Some("v1"), "v1", Some("v2"), false, true), "4")?;
    equal("update-builder", m(None, "v1", Some("v2"), false, false), "5")?;
    equal("build", m(None, "v2", Some("v2"), false, false), "6")?;
    equal("build", m(Some("v2"), "v2", Some("v2"), true, true), "7")?;
    let ci = "v2.0.5-3-g1a2b3c4";
    equal("build", m(None, ci, Some("v2.0.5"), false, false), "an Actions build is not taken back")?;
    equal("build", m(None, "1a2b3c4", Some("v2.0.5"), false, false), "a bare commit")?;
    equal("build", m(None, "dev", Some("v2.0.5"), false, false), "dev")?;
    equal("build", m(None, "v2.0.6", Some("v2.0.5"), false, false), "newer")?;
    equal("build", m(None, "v2.1.0-rc.1", Some("v2.0.5"), false, false), "an rc after")?;
    equal("up-to-date", m(Some(ci), ci, Some("v2.0.5"), false, true), "its own game")?;
    equal("update-game", m(Some("v2.0.4"), ci, Some("v2.0.5"), false, true), "an older game")?;
    equal(Some(ci.to_string()), linux_update::update_target(Some("v2.0.5"), Some(ci)), "target stays")?;
    equal("update-game", m(Some("v2.0.5"), ci, Some("v2.0.5"), false, true), "the release's game is older than this builder")?;
    equal("update-builder", m(None, "v2.0.4", Some("v2.0.5"), false, false), "an older release")?;
    equal("update-builder", m(None, "v2.1.0-rc.1", Some("v2.1.0"), false, false), "rc before its release")?;
    equal("build", m(None, "v2.0.10", Some("v2.0.9"), false, false), "numbers, not text")?;
    equal("update-builder", m(None, "v2.0.4-3-g1a2b3c4", Some("v2.0.5"), false, false), "after an older release")?;
    equal("build", m(None, "v2.0.5-3-g1a2b3c4-dirty", Some("v2.0.5"), false, false), "dirty after")?;
    equal("update-builder", m(None, "v2.1.0-rc.1-2-gabc1234", Some("v2.1.0"), false, false), "rc commits before the release")?;
    let sha = "a".repeat(64);
    let list = linux_update::parse_list(
        &format!(
            "# x\ntag v0.5.2\npart {sha} 10 usr/share/hookshot https://x/a.zip\ntree\npart {sha} 5 usr/lib/hookshot https://x/b.zip\nfile hookshot_vk.so\nfile libSDL2-2.0.so.0\n"
        ),
        false,
    )?;
    equal("v0.5.2", list.tag.as_str(), "tag")?;
    check(list.parts[0].files.is_none() && list.parts[1].files.as_ref().is_some_and(|f| f.len() == 2), "tree and files")?;
    throws::<FormatException, _>(linux_update::parse_list(&format!("tag v1\npart {sha} 1 a file:///x\ntree\n"), false), "file:// only in a local list")?;
    throws::<FormatException, _>(linux_update::parse_list(&format!("tag ../x\npart {sha} 1 a https://x\ntree\n"), false), "a tag that is a path")?;
    throws::<FormatException, _>(linux_update::parse_list(&format!("tag v1\npart {sha} 1 ../a https://x\ntree\n"), false), "a part out of its folder")?;
    throws::<FormatException, _>(linux_update::parse_list("tag v1\nwhat\n", false), "unknown line")?;
    equal("\"/home/a/100%% Games/\\\\\\\\x\\\\$y\"".to_string(), LinuxPlatform::desktop_exec("/home/a/100% Games/\\x$y"), "desktop Exec escaping")
}

// ---- Steam ----

pub fn steam_shortcut() -> Result<()> {
    if !cfg!(windows) {
        return Ok(()); // (Triforce.exe and "C:\" paths: the Windows shortcut)
    }
    let root = new_root("steam");
    let c = ctx(&root);
    let steam_root = root.join("Steam");
    std::fs::create_dir_all(steam_root.join("userdata").join("1001").join("config"))?;
    std::fs::create_dir_all(steam_root.join("userdata").join("2002").join("config"))?;
    write(
        &steam_root.join("config").join("loginusers.vdf"),
        &format!("\"users\"\n{{\n\t\"{}\"\n\t{{\n\t\t\"PersonaName\"\t\t\"Link\"\n\t\t\"MostRecent\"\t\t\"1\"\n\t}}\n}}\n", 76561197960265728i64 + 2002),
    );
    let mut lib = SteamLibrary::new(&c);
    lib.running = Arc::new(|_: &Path| false);
    equal(Some(steam_root.clone()), lib.root(), "the test root's Steam only")?;
    let user = lib.user().ok_or_else(|| fail("an account"))?;
    check(user.id == "2002" && user.name == "Link", "the most recent account")?;
    // (another shortcut there first, kept byte for byte; named Triforce or not, its program is no game exe)
    let (other, _, _) = steam_vdf::with(&[], "\"C:\\Other\\other.exe\"", "\"C:\\Other\"", "")?;
    std::fs::write(user.shortcuts(), &other)?;
    let before = std::fs::read(user.shortcuts())?;
    let game = root.join("Games").join("Triforce");
    let exe = game.join("Triforce.exe");
    write(&exe, "");
    let pics: HashMap<String, Vec<u8>> = steam_vdf::PICTURES.iter().map(|p| (p.kind.to_string(), vec![0x89, b'P', b'N', b'G'])).collect();
    check(lib.add(&user, &exe, &pics)?, "added")?;
    check(lib.added(&user, &exe), "there")?;
    equal(Some(s(&exe)), lib.where_(&user, &exe), "it starts the game")?;
    let id = steam_vdf::id(&format!("\"{}\"", s(&exe)), "Triforce");
    check(id >= 0x8000_0000, "the top bit set")?;
    check(user.grid().join(format!("{id}p.png")).is_file() && user.grid().join(format!("{id}_icon.png")).is_file(), "pictures under the id")?;
    check(std::fs::read(plus(&user.shortcuts(), steam::FIRST))? == before, "the file before the first change kept")?;
    // (the game folder moved: the shortcut set to it, its pictures moved along)
    let exe2 = root.join("Games").join("Moved").join("Triforce.exe");
    write(&exe2, "");
    equal(Some(s(&exe)), lib.where_(&user, &exe2), "the old shortcut found by its name and program")?;
    check(!lib.add(&user, &exe2, &pics)?, "set, not added")?;
    let id2 = steam_vdf::id(&format!("\"{}\"", s(&exe2)), "Triforce");
    check(user.grid().join(format!("{id2}p.png")).is_file() && !user.grid().join(format!("{id}p.png")).exists(), "pictures moved to the new id")?;
    let mut busy = SteamLibrary::new(&c);
    busy.running = Arc::new(|_: &Path| true);
    equal(steam::CLOSE_FIRST, throws::<SteamException, _>(busy.remove(&user, &exe2), "Steam running")?.0.as_str(), "close Steam first")?;
    check(lib.remove(&user, &exe2)?, "removed")?;
    check(!lib.added(&user, &exe2), "gone")?;
    check(std::fs::read(user.shortcuts())? == before, "the file as it was before")?;
    std::fs::write(user.shortcuts(), [0u8, 1, 2])?;
    check(throws::<SteamException, _>(lib.add(&user, &exe, &pics), "a broken file")?.0.contains("left it alone"), "left alone")
}
