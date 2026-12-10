//! launcher/LogicTests/Tests.Data.cs, its GameBanana checks: a page and a mod's details parsed, and installs from a server on
//! 127.0.0.1 (no network). GameBananaLive, one list call to the real API, is ignored unless asked for.

mod common;

use std::path::Path;
use std::sync::Arc;

use common::{ctx, make_mod, new_root, zip_texts, FakeServer};
use tf_features::mods::game_banana::{GameBanana, GbFile, GbMod};
use tf_features::mods::game_banana_installer::GameBananaInstaller;
use tf_logic::cancel::Cancel;
use tf_logic::guard::download;
use tf_logic::mods::mod_manager::{self, ModManager};
use tf_logic::mods::mods::{self, ModsException};
use tf_logic::TriforceContext;

const PAGE_JSON: &str = r#"
{"_aMetadata":{"_nRecordCount":3,"_bIsComplete":true},"_aRecords":[
  {"_idRow":101,"_sModelName":"Mod","_sName":"Hat","_sProfileUrl":"https://gamebanana.com/mods/101","_nLikeCount":5,"_nViewCount":50,
   "_tsDateModified":1700000000,"_aSubmitter":{"_sName":"ann"},"_aRootCategory":{"_sName":"Models"},"_aGame":{"_idRow":26242},
   "_aPreviewMedia":{"_aImages":[{"_sBaseUrl":"https://images.gamebanana.com/img/ss/mods","_sFile":"a.jpg","_sFile530":"530-90_a.jpg"}]}},
  {"_idRow":105323,"_sModelName":"Wip","_sName":"Squadala!","_bHasFiles":true,"_aSubmitter":{"_sName":"daurosk"},"_aRootCategory":{"_sName":"Other"}},
  {"_idRow":7,"_sModelName":"Wip","_sName":"Showcase","_bHasFiles":false},
  {"_idRow":8,"_sModelName":"Request","_sName":"Please"},
  {"_idRow":9,"_sModelName":"Mod","_sName":"Other game","_aGame":{"_idRow":1}}
]}
"#;

#[test]
fn parse() {
    let p = GameBanana::parse_page(PAGE_JSON, None, 1, false).unwrap();
    assert_eq!(2, p.mods.len(), "a mod and a WiP with files; no showcase, request or other game");
    assert_eq!(Some("https://images.gamebanana.com/img/ss/mods/530-90_a.jpg"), p.mods[0].thumb_url.as_deref(), "the 530 picture");
    assert!(p.mods[1].is_kit() && p.mods[1].wip, "Squadala is the kit");
    assert!(p.complete && p.total == 3, "metadata");
    assert_eq!(
        "https://gamebanana.com/apiv11/Game/26242/Subfeed?_sSort=default&_csvModelInclusions=Mod,Wip&_nPage=2",
        GameBanana::list_url(2),
        "the section's URL"
    );
    assert_eq!(
        "https://gamebanana.com/apiv11/Util/Search/Results?_sModelName=Wip&_idGameRow=26242&_sOrder=best_match&_nPage=1&_sSearchString=link%20%26%20zelda%C3%A9",
        GameBanana::search_url(true, 1, "link & zelda\u{e9}"),
        "search URL, UTF-8 escaped"
    );
    // (as the game's own: </p> and <br> each a line, at most one blank line; <li> opens "- " where it stands)
    assert_eq!(
        "Line one\n\nLine two- item\nA & B",
        GameBanana::plain("<p>Line one</p><br>Line  two<ul><li>item</li></ul>A &amp; B"),
        "plain text"
    );
    let d: serde_json::Value = serde_json::from_str(
        r#"{"_sText":"<b>Hi</b>","_nDownloadCount":12,"_aFiles":[{"_idRow":1,"_sFile":"x-linux.zip","_sDownloadUrl":"https://gamebanana.com/dl/1","_nFilesize":10,"_tsDateAdded":5},{"_idRow":2,"_sFile":"x-windows.zip","_sDownloadUrl":"https://gamebanana.com/dl/2","_nFilesize":11,"_tsDateAdded":6},{"_idRow":3,"_sFile":"nolink"}]}"#,
    )
    .unwrap();
    let det = GameBanana::parse_details(&d, 105323, true);
    assert_eq!(2, det.files.len(), "files with a link");
    // (C#: a kit's Windows file first; on Linux its Linux file)
    assert_eq!(if cfg!(windows) { 1 } else { 0 }, det.default_file(true), "a kit's file for this system first");
    assert_eq!("Hi", det.text, "description");
}

#[test]
#[ignore = "network: one read-only list call to GameBanana's real API"]
fn live() {
    let gb = GameBanana::new(None);
    let page = gb.list(1, &Cancel::new()).unwrap();
    assert!(!page.mods.is_empty() && page.total > 0, "the section lists mods: {} of {}", page.mods.len(), page.total);
    assert!(page.mods.iter().all(|m| m.id > 0 && !m.name.is_empty()), "cards have ids and names");
}

fn manager(ctx: &TriforceContext) -> ModManager {
    let mut mm = ModManager::new(ctx);
    mm.game_runs = Arc::new(|_: &Path| false);
    mm
}

#[test]
fn install() {
    let s = FakeServer::new();
    let root = new_root("gbinstall");
    let ctx = ctx(&root);
    let game = root.join("Games").join("Triforce");
    let mods_dir = mods::folder_of(&game);
    make_mod(&mods_dir, "01-Old one", &[("romfs/a", "a")]);
    let inst = GameBananaInstaller::new(&ctx, Some(manager(&ctx)));
    let mm = inst.mods();
    let cancel = Cancel::new();
    s.add("/dl/1", &zip_texts(&[("Fancy Hat v2/romfs/UI/hat.bntx", "hat"), ("readme.txt", "r")]));
    let m = GbMod {
        id: 101,
        wip: false,
        name: "Fancy Hat".into(),
        author: "ann".into(),
        category: "Models".into(),
        page: Some("https://gamebanana.com/mods/101".into()),
        likes: 1,
        views: 1,
        updated: 1,
        thumb_url: None,
    };
    let file = GbFile { id: 1, name: "hat.zip".into(), description: String::new(), url: format!("{}/dl/1", s.url()), bytes: 0, added: 1700000000 };
    let http = download::create_http();
    let msg = inst.install(&http, &m, &file, &game, None, &cancel).unwrap();
    assert!(msg.contains("02-Fancy Hat"), "installed after the highest number: {msg}");
    let info = mod_manager::read_info(&mods_dir.join("02-Fancy Hat")).expect("triforce_mod.json");
    assert!(info.game_banana_id == 101 && info.author.as_deref() == Some("ann") && info.file_date == 1700000000, "triforce_mod.json");
    assert!(inst.installed(&game).iter().any(|i| i.id == 101), "listed as installed");
    assert!(!mods_dir.join(".triforce-download").exists(), "the download folder removed");
    // (switched off, then updated: the new one takes its place and its switch)
    let hat = mm.list(&mods_dir, true).into_iter().find(|x| x.name == "Fancy Hat").unwrap();
    mm.set_on(&mods_dir, &hat, false, None).unwrap();
    s.add("/dl/2", &zip_texts(&[("romfs/UI/hat2.bntx", "hat2")]));
    // ((Triforce, 11-26) a work in progress with the same number is another thing on GameBanana: the update leaves it alone)
    make_mod(
        &mods_dir,
        "05-Wip hat",
        &[("romfs/w", "w"), ("triforce_mod.json", r#"{"name":"Wip hat","gamebanana_id":101,"gamebanana_model":"Wip"}"#)],
    );
    let f2 = GbFile { url: format!("{}/dl/2", s.url()), added: 1800000000, ..file.clone() };
    let upd = inst.install(&http, &m, &f2, &game, None, &cancel).unwrap();
    let now: Vec<_> = mm
        .list(&mods_dir, true)
        .into_iter()
        .filter(|x| x.info.as_ref().is_some_and(|i| i.game_banana_id == 101 && !i.wip))
        .collect();
    assert_eq!(1, now.len(), "one folder for the mod after its update");
    assert!(now[0].folder.starts_with("_02-") && !now[0].on, "its place and its off kept: {}", now[0].folder);
    assert_eq!(vec!["ui/hat2.bntx".to_string()], now[0].files, "the new files");
    assert!(mods_dir.join("05-Wip hat").is_dir(), "the work in progress of the same number is not touched");
    let removed_kept = std::fs::read_dir(mods_dir.join(mods::REMOVED))
        .unwrap()
        .flatten()
        .any(|d| mod_manager::read_info(&d.path()).is_some_and(|i| i.game_banana_id == 101 && !i.wip));
    assert!(removed_kept && upd.contains(mods::REMOVED), "the version before is kept in mods\\.removed, and said: {upd}");
    let m7 = GbMod { id: 7, ..m.clone() };
    let not_https = GbFile { url: "http://example.invalid/hat.zip".into(), ..file.clone() };
    let e = inst.install(&http, &m7, &not_https, &game, None, &cancel).expect_err("a download address that is not https");
    assert!(e.to_string().contains("not https"), "a download address that is not https: {e}");
    s.add("/dl/3", &zip_texts(&[("docs/readme.txt", "x")]));
    let m5 = GbMod { id: 5, ..m.clone() };
    let f3 = GbFile { url: format!("{}/dl/3", s.url()), ..file.clone() };
    let e = inst.install(&http, &m5, &f3, &game, None, &cancel).expect_err("no romfs: refused");
    assert!(e.downcast_ref::<ModsException>().is_some(), "no romfs: refused as a ModsException: {e}");
    // (bare game folders, no romfs above them: wrapped)
    s.add("/dl/4", &zip_texts(&[("MyPack/Model/x.bfres", "m")]));
    let m6 = GbMod { id: 6, name: "Bare".into(), ..m.clone() };
    let f4 = GbFile { url: format!("{}/dl/4", s.url()), ..file.clone() };
    inst.install(&http, &m6, &f4, &game, None, &cancel).unwrap();
    assert!(
        mm.list(&mods_dir, true).iter().any(|x| x.name == "Bare" && x.files.iter().any(|f| f == "model/x.bfres")),
        "wrapped in a romfs"
    );
}
