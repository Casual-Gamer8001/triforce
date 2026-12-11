//! launcher/LogicTests/Tests.Character.cs: the Character page's eyes (12-05), Linkle's eyes dyed in their own formats, Link's
//! eyes applied, and Linkle's colours in "~Linkle colors". (CharBc7Encode is tf-gamefiles' bc7_encode test; the C# check
//! ModsReorderKeepsLauncherFolders, in the same C# file, is ModManager's and ported with it in tf-logic.)
//!
//! Apply runs OOTRR, so the stand-in for its program is this test program itself (as tests/randomizer does): copied into a test
//! root as ootrr.exe it answers generate and build as OOTRR 0.9.0 does for the colours (C#'s FakeOotrr, its 12-05 part: Tex
//! always; "eyes" its copy of the iris map in the colour, and Player_Child, Player_Child_Op and Player_Adult pointed at it,
//! "built for <age>" in them to tell the builds apart; any other part a file of its own for the age built), and writes what it
//! was asked to ootrr-calls.txt beside itself (one line a run, the arguments between U+001F). So the program runs as
//! `harness = false` (Cargo.toml): its main is the fake when its name is ootrr, else a small runner of the checks below. The
//! game's files are made here, small; none of the owner's are read.

#[path = "../common/mod.rs"]
mod common;

use std::panic::AssertUnwindSafe;
use std::path::{Path, PathBuf};
use std::sync::Arc;

use common::{ctx, ctx_with, new_root};
use serde_json::Value;
use tf_features::character::link_colors::{self, Choice, LinkColors, EYE_COPY, EYE_IRIS, LINKLE_FOLDER, MARKER, MOD_FOLDER};
use tf_features::character::linkle;
use tf_features::randomizer::Ootrr;
use tf_gamefiles::{bc7_encode, block_linear, texture_recolor, Bntx, FolderSource, IGameSource, Zs};
use tf_logic::cancel::Cancel;
use tf_logic::mods::mod_manager::ModManager;
use tf_logic::mods::mods;
use tf_logic::TriforceContext;

// ---------------- small game files (C#: CharFiles) ----------------

/// One texture in a BNTX (block-linear, every mip): name, size, format (0x0b06 RGBA8 sRGB, 0x1a06 BC1 sRGB, 0x2006 BC7 sRGB),
/// mip count, and the colour of each texel at each level (x, y, level).
fn bntx(name: &str, w: i32, h: i32, format: u32, mips: i32, texel: impl Fn(i32, i32, i32) -> (u8, u8, u8)) -> Vec<u8> {
    let (bw, bh, bpb) = tf_gamefiles::bntx::block_info(format).unwrap();
    const BHL: i32 = 4;
    let mut levels: Vec<Vec<u8>> = Vec::new();
    for l in 0..mips {
        let (lw, lh) = (1.max(w >> l), 1.max(h >> l));
        let (wb, hb) = ((lw + bw - 1) / bw, (lh + bh - 1) / bh);
        let mut linear = vec![0u8; (wb * hb * bpb) as usize];
        for by in 0..hb {
            for bx in 0..wb {
                let mut px = vec![0u8; (bw * bh * 4) as usize];
                for y in 0..bh {
                    for x in 0..bw {
                        let (r, g, b) = texel((bx * bw + x).min(lw - 1), (by * bh + y).min(lh - 1), l);
                        let i = ((y * bw + x) * 4) as usize;
                        px[i..i + 4].copy_from_slice(&[r, g, b, 255]);
                    }
                }
                let at = ((by * wb + bx) * bpb) as usize;
                let dst = &mut linear[at..at + bpb as usize];
                match format >> 8 {
                    0x0b => dst.copy_from_slice(&px[..4]),
                    0x1a => bc1_flat(&px, dst),
                    0x20 => dst.copy_from_slice(&bc7_encode::encode_block(&px).unwrap()),
                    _ => panic!("format"),
                }
            }
        }
        let bhl = block_linear::mip_block_height(hb, BHL);
        let mut swz = vec![0u8; block_linear::size(wb, hb, bpb, bhl) as usize];
        block_linear::swizzle(&linear, &mut swz, wb, hb, bpb, bhl).unwrap();
        levels.push(swz);
    }
    const BRTI: usize = 0x40;
    const NAME_AT: usize = 0xc0;
    const MIP_TABLE: usize = 0x100;
    const DATA_AT: usize = 0x200;
    let size = DATA_AT + levels.iter().map(|l| l.len().div_ceil(512) * 512).sum::<usize>();
    let mut f = vec![0u8; size];
    let mut put = |at: usize, b: &[u8]| f[at..at + b.len()].copy_from_slice(b);
    put(0, b"BNTX");
    put(0x24, &1u32.to_le_bytes());
    put(0x28, &0x30u64.to_le_bytes());
    put(0x30, &(BRTI as u64).to_le_bytes());
    put(BRTI, b"BRTI");
    put(BRTI + 0x12, &0u16.to_le_bytes());
    put(BRTI + 0x16, &(mips as u16).to_le_bytes());
    put(BRTI + 0x1c, &format.to_le_bytes());
    put(BRTI + 0x24, &(w as u32).to_le_bytes());
    put(BRTI + 0x28, &(h as u32).to_le_bytes());
    put(BRTI + 0x34, &(BHL as u32).to_le_bytes());
    put(BRTI + 0x50, &((size - DATA_AT) as u32).to_le_bytes());
    put(BRTI + 0x58, &[2, 3, 4, 5]);
    put(BRTI + 0x60, &(NAME_AT as u64).to_le_bytes());
    put(BRTI + 0x70, &(MIP_TABLE as u64).to_le_bytes());
    put(NAME_AT, &(name.len() as u16).to_le_bytes());
    put(NAME_AT + 2, name.as_bytes());
    let mut at = DATA_AT;
    for (l, level) in levels.iter().enumerate() {
        put(MIP_TABLE + 8 * l, &(at as u64).to_le_bytes());
        put(at, level);
        at += level.len().div_ceil(512) * 512;
    }
    f
}

/// A BC1 block of the 16 texels' mean colour (index 0 = colour 0, colour 1 below it).
fn bc1_flat(px: &[u8], dst: &mut [u8]) {
    let (mut r, mut g, mut b) = (0i32, 0i32, 0i32);
    for i in 0..16 {
        r += px[i * 4] as i32;
        g += px[i * 4 + 1] as i32;
        b += px[i * 4 + 2] as i32;
    }
    let mut c0 = (((r / 16 * 31 + 127) / 255) << 11 | ((g / 16 * 63 + 127) / 255) << 5 | ((b / 16 * 31 + 127) / 255)) as u16;
    if c0 == 0 {
        c0 = 1;
    }
    dst[0..2].copy_from_slice(&c0.to_le_bytes());
    dst[2..4].copy_from_slice(&(c0 - 1).to_le_bytes());
    dst[4..8].copy_from_slice(&0u32.to_le_bytes());
}

/// Plain zstd (the romfs's Pack/ZsDic.pack.zs here holds no dictionary).
fn zst(data: &[u8]) -> Vec<u8> {
    zstd::bulk::compress(data, 3).unwrap()
}

/// A romfs (Model, Tex, Pack with a dictionary pack that holds none) under folder.
fn romfs(folder: &Path) -> PathBuf {
    let romfs = folder.join("romfs");
    for d in ["Model", "Tex", "Pack"] {
        std::fs::create_dir_all(romfs.join(d)).unwrap();
    }
    let mut sarc = vec![0u8; 0x20];
    sarc[0..4].copy_from_slice(b"SARC");
    sarc[0x0c..0x10].copy_from_slice(&0x20i32.to_le_bytes());
    std::fs::write(romfs.join("Pack").join("ZsDic.pack.zs"), zst(&sarc)).unwrap();
    romfs
}

/// An iris map's texel: a dark pupil, a lighter ring, a dark edge (each a shade of rgb), by the 4x4 block it is in (so a flat
/// BC1 block holds it exactly).
fn iris(x: i32, y: i32, size: i32, c: (u8, u8, u8)) -> (u8, u8, u8) {
    let u = (((x / 4) * 4) as f64 + 2.0) / size as f64 - 0.5;
    let v = (((y / 4) * 4) as f64 + 2.0) / size as f64 - 0.5;
    let r = (u * u + v * v).sqrt();
    let k = if r < 0.15 {
        0.25
    } else if r < 0.38 {
        1.0
    } else {
        0.45
    };
    ((c.0 as f64 * k) as u8, (c.1 as f64 * k) as u8, (c.2 as f64 * k) as u8)
}

/// A level of a texture in a BNTX, decoded.
fn level(file: &[u8], name: &str, l: i32) -> (i32, i32, Vec<u8>) {
    let b = Bntx::new(file.to_vec()).unwrap();
    let t = b.find(name).unwrap_or_else(|| panic!("no texture {name} in the BNTX"));
    texture_recolor::decode_level(file, t, l).unwrap().0
}

fn hsv(r: u8, g: u8, b: u8) -> (f64, f64, f64) {
    let (r, g, b) = (r as f64 / 255.0, g as f64 / 255.0, b as f64 / 255.0);
    let (mx, mn) = (r.max(g.max(b)), r.min(g.min(b)));
    let d = mx - mn;
    let h = if d <= 0.0 {
        0.0
    } else if mx == r {
        60.0 * (((g - b) / d + 6.0) % 6.0)
    } else if mx == g {
        60.0 * ((b - r) / d + 2.0)
    } else {
        60.0 * ((r - g) / d + 4.0)
    };
    (h, if mx <= 0.0 { 0.0 } else { d / mx }, mx)
}

fn manager(ctx: &TriforceContext) -> ModManager {
    let mut mm = ModManager::new(ctx);
    mm.game_runs = Arc::new(|_: &Path| false);
    mm
}

/// A copy of the manager (LinkColors keeps its own; the check switches mods with another, as the C#'s shares one).
fn colors_of(ctx: &TriforceContext) -> LinkColors {
    LinkColors::new(ctx, Ootrr::new(ctx, None, None), manager(ctx))
}

// ---------------- the stand-in for OOTRR ----------------

/// OOTRR 0.9.0's answers to what the colours ask (generate, and build with --colors), as the C#'s FakeOotrr gives them.
fn fake_ootrr(a: &[String]) -> i32 {
    use std::io::Write;
    let me = std::env::current_exe().expect("this program");
    let dir = me.parent().expect("its folder");
    // ((12-05) the Character page's apply runs two builds at once: the second waits for the first's line)
    for tries in 0.. {
        let r = std::fs::OpenOptions::new()
            .create(true)
            .append(true)
            .open(dir.join("ootrr-calls.txt"))
            .and_then(|mut f| writeln!(f, "{}", a.join("\u{1f}")));
        if r.is_ok() || tries >= 50 {
            break;
        }
        std::thread::sleep(std::time::Duration::from_millis(20));
    }
    let arg = |i: usize| a.get(i).map(String::as_str).unwrap_or("");
    match arg(0) {
        "generate" => {
            let seed = arg(2);
            let settings = std::fs::read_to_string(arg(1)).unwrap_or_default();
            let file = format!(
                "{{\"format\":\"ootrr-seed\",\"version\":1,\"generator\":\"ootrr-core fake\",\"seed\":{},\"settings\":\"OOTRR1-FAKE{}\",\"placements\":{{}}}}",
                serde_json::to_string(seed).unwrap(),
                settings.encode_utf16().count()
            );
            std::fs::write(arg(3), file).unwrap();
            println!("seed file: {}", arg(3));
            0
        }
        "build" => {
            let v: Value = serde_json::from_str(&std::fs::read_to_string(arg(1)).unwrap_or_default()).unwrap_or(Value::Null);
            let seed = v.get("seed").and_then(Value::as_str).unwrap_or("").to_string();
            let root = Path::new(arg(3)).join(arg(4));
            std::fs::create_dir_all(root.join("romfs").join("Event").join("EventFlow")).unwrap();
            std::fs::create_dir_all(root.join("exefs")).unwrap();
            println!("Writing flows");
            std::fs::write(root.join("romfs").join("Event").join("EventFlow").join("Dm_Kokiri_0000.bfevfl.zs"), format!("flow of {seed}")).unwrap();
            if a.iter().any(|x| x == "--colors") {
                std::fs::create_dir_all(root.join("romfs").join("Tex")).unwrap();
                for i in 0..a.len().saturating_sub(1) {
                    if a[i] != "--color-part" {
                        continue;
                    }
                    let (part, hex) = a[i + 1].split_once('=').unwrap();
                    if part != "eyes" {
                        let age = if arg(4) == "child" { "Child" } else { "Adult" };
                        std::fs::write(root.join("romfs").join("Tex").join(format!("Fake_{part}_{age}_Alb.bntx.zs")), part).unwrap();
                        continue;
                    }
                    let h = hex.trim_start_matches('#');
                    let c: Vec<u8> = (0..3).map(|k| u8::from_str_radix(&h[2 * k..2 * k + 2], 16).unwrap()).collect();
                    std::fs::write(
                        root.join("romfs").join("Tex").join(format!("{EYE_COPY}.bntx.zs")),
                        zst(&bntx(EYE_COPY, 16, 16, 0x0b06, 1, |_, _, _| (c[0], c[1], c[2]))),
                    )
                    .unwrap();
                    std::fs::create_dir_all(root.join("romfs").join("Model")).unwrap();
                    for m in ["Player_Child.Player_Child", "Player_Child_Op.Player_Child_Op", "Player_Adult.Player_Adult"] {
                        let text = format!("FRES fake {m}, built for {}: {EYE_COPY}", arg(4));
                        std::fs::write(root.join("romfs").join("Model").join(format!("{m}.bfres.zs")), zst(text.as_bytes())).unwrap();
                    }
                }
            }
            std::fs::write(root.join("mod.json"), format!("{{\"id\":\"local/x\",\"name\":\"x\",\"version\":\"fake\",\"details\":\"OOTRR randomizer seed {seed}, built with OOTRR fake.\"}}")).unwrap();
            println!("changed 3 of 4 placed chests");
            0
        }
        other => {
            eprintln!("error: unknown command {other}");
            2
        }
    }
}

/// This program copied into dir under name: the stand-in OOTRR (CopySelf).
fn copy_self(dir: &Path, name: &str) -> PathBuf {
    std::fs::create_dir_all(dir).unwrap();
    let to = dir.join(name);
    std::fs::copy(std::env::current_exe().unwrap(), &to).unwrap();
    to
}

// ---------------- the runner ----------------

fn main() {
    let me = std::env::current_exe().expect("this program");
    let stem = me.file_stem().map(|s| s.to_string_lossy().to_lowercase()).unwrap_or_default();
    let args: Vec<String> = std::env::args().skip(1).collect();
    if stem == "ootrr" {
        std::process::exit(fake_ootrr(&args));
    }
    let checks: &[(&str, fn())] = &[
        ("char_eyes_choices", char_eyes_choices),
        ("char_linkle_eyes", char_linkle_eyes),
        ("char_link_eyes_apply", char_link_eyes_apply),
        ("char_linkle_folder", char_linkle_folder),
    ];
    if args.iter().any(|a| a == "--list") {
        for (name, _) in checks {
            println!("{name}: test");
        }
        return;
    }
    let filters: Vec<&String> = args.iter().filter(|a| !a.starts_with('-')).collect();
    let mut failed = Vec::new();
    let mut ran = 0;
    for (name, f) in checks {
        if !filters.is_empty() && !filters.iter().any(|x| name.contains(x.as_str())) {
            continue;
        }
        ran += 1;
        match std::panic::catch_unwind(AssertUnwindSafe(f)) {
            Ok(()) => println!("test {name} ... ok"),
            Err(_) => {
                println!("test {name} ... FAILED");
                failed.push(*name);
            }
        }
    }
    println!();
    if failed.is_empty() {
        println!("test result: ok. {ran} passed; 0 failed");
    } else {
        println!("test result: FAILED. {} passed; {} failed: {}", ran - failed.len(), failed.len(), failed.join(", "));
        std::process::exit(101);
    }
}

// ---------------- the eyes: a part of their own (12-05) ----------------

/// CharEyesChoices: "character: the eyes, one pick for both ages, kept, read back and reset".
fn char_eyes_choices() {
    assert!(link_colors::PARTS.iter().any(|p| p.id == "eyes" && p.ages == "child,adult"), "Link has an Eyes part for both ages");
    assert!(linkle::PARTS.iter().any(|p| p.id == "eyes" && p.ages == "child,adult"), "and so has Linkle");
    assert!(link_colors::SHARED.contains(&"eyes"), "one pick for both ages (SHARED, as Navi)");
    assert!(
        link_colors::valid_hero("link", "child", "eyes") && link_colors::valid_hero("linkle", "adult", "eyes"),
        "valid for both heroes and ages"
    );
    assert_eq!(EYE_IRIS, LinkColors::model_name(EYE_COPY), "the colour tool's copy of the iris map is shown under the map Link's models name");
    assert_eq!(EYE_IRIS.len(), EYE_COPY.len(), "the copy's name keeps the length (a same-length edit of the models)");
    let lines = "Eye_Inner_Iris_CmnTex_Plyer_Eye_Alb: eyes #00FF00, 658 of 1024 blocks changed, 366 skipped, mean error 1.52, worst 73\n";
    let pl = link_colors::preview_lines(lines);
    assert!(pl.len() == 1 && pl[0].0 == EYE_COPY && pl[0].1 == ["eyes"], "OOTRR's preview line for the eyes is read (as 0.9.0 prints it)");

    // (kept and read back: choices.json, both ages, a bad value dropped; the other hero's eyes apart)
    let root = new_root("char-eyes");
    let ctx = ctx(&root);
    let colors = colors_of(&ctx);
    let mut c = Choice::new();
    for age in ["child", "adult"] {
        c.age(age).insert("eyes", "#1fa03c".to_string());
    }
    c.age("linkle:child").insert("eyes", "#c41e1e".to_string());
    c.age("linkle:adult").insert("eyes", "#c41e1e".to_string());
    colors.save_choice(&c);
    let mut back = colors.load_choice();
    assert_eq!(Some("#1fa03c"), back.of("child").get("eyes").map(String::as_str), "young Link's eyes kept");
    assert_eq!(Some("#1fa03c"), back.of("adult").get("eyes").map(String::as_str), "adult Link's eyes kept");
    assert_eq!(Some("#c41e1e"), back.age("linkle:adult").get("eyes").map(String::as_str), "Linkle's eyes kept apart");
    assert!(back.same(&c) && !back.empty(), "the same picks, not empty");
    let mut bad = Choice::from_json(Some(&serde_json::from_str(r##"{"child":{"eyes":"green","iris":"#ffffff"},"hero":"link"}"##).unwrap()));
    assert!(
        !bad.of("child").contains_key("eyes") && !bad.of("child").contains_key("iris"),
        "a value that is no colour, and a part that is none, are dropped"
    );
    // (reset: the game's colour again)
    back.age("child").remove("eyes");
    back.age("adult").remove("eyes");
    colors.save_choice(&back);
    assert!(colors.load_choice().empty(), "the eyes reset: the game's own colours");
}

/// CharLinkleEyes: "character: Linkle's eyes dyed in their own formats (BC1, BC7), every mip, shading kept": her iris maps
/// (young BC1, adult BC7, her mod's own names) dyed in their own format, every mip, the shading kept, the file's size and layout
/// kept.
fn char_linkle_eyes() {
    let root = new_root("char-linkle-eyes");
    let romfs = romfs(&root.join("her"));
    let blue = (40u8, 120u8, 170u8);
    let child = bntx(linkle::CHILD_IRIS, 64, 64, 0x1a06, 4, |x, y, l| iris(x, y, 64 >> l, blue));
    let adult = bntx(linkle::ADULT_IRIS, 64, 64, 0x2006, 4, |x, y, l| iris(x, y, 64 >> l, blue));
    std::fs::write(romfs.join("Tex").join(format!("{}.bntx.zs", linkle::CHILD_IRIS)), zst(&child)).unwrap();
    std::fs::write(romfs.join("Tex").join(format!("{}.bntx.zs", linkle::ADULT_IRIS)), zst(&adult)).unwrap();
    let src: Arc<dyn IGameSource> = Arc::new(FolderSource::new(&romfs).unwrap());
    let zs = Zs::new(src.clone());
    let eyes = [("eyes".to_string(), "#20c040".to_string())];
    for (age, name, orig) in [("child", linkle::CHILD_IRIS, &child), ("adult", linkle::ADULT_IRIS, &adult)] {
        let dyed = linkle::dye(src.as_ref(), &zs, age, &eyes).unwrap();
        let keys: Vec<&str> = dyed.iter().map(|(k, _)| k.as_str()).collect();
        let (_, (write_name, d, _)) = dyed.iter().find(|(k, _)| k == name).unwrap_or_else(|| panic!("{age}: her iris map is dyed ({keys:?})"));
        assert_eq!(name, write_name, "{age}: written under its own name (her mod's file, no copy)");
        assert_eq!(orig.len(), d.len(), "{age}: the file keeps its size");
        let (b0, b1) = (Bntx::new(orig.to_vec()).unwrap(), Bntx::new(d.clone()).unwrap());
        let (t0, t1) = (b0.find(name).unwrap(), b1.find(name).unwrap());
        assert!(t0.format == t1.format && t0.mip_count == t1.mip_count && t0.width == t1.width, "{age}: its format, size and mips kept");
        for l in 0..4 {
            let (w, _, px) = level(d, name, l);
            let (_, _, before) = level(orig, name, l);
            let at = |x: i32, y: i32| ((y * w + x) * 4) as usize;
            let ring = at((3 * w / 4 + 2).min(w - 1), w / 2 + 1);
            let pupil = at(w / 2 + 1, w / 2 + 1);
            let (h, s, _) = hsv(px[ring], px[ring + 1], px[ring + 2]);
            assert!(h > 100.0 && h < 160.0 && s > 0.4, "{age} mip {l}: green now (hue {h:.0}, saturation {s:.2})");
            if w < 32 {
                continue; // (the pupil is a block of its own from 32 texels wide)
            }
            let y = |p: &[u8], i: usize| 0.2126 * p[i] as f64 + 0.7152 * p[i + 1] as f64 + 0.0722 * p[i + 2] as f64;
            assert!(y(&before, pupil) < y(&before, ring) * 0.5, "{age} mip {l}: (the map's pupil is darker than its ring)");
            assert!(y(&px, pupil) < y(&px, ring) * 0.6, "{age} mip {l}: the pupil stays darker than the ring (the shading kept)");
        }
    }
    assert!(linkle::dye(src.as_ref(), &zs, "child", &[]).unwrap().is_empty(), "no eye colour: nothing dyed (her own eyes)");
}

/// A test root with a built game folder (its romfs) and the stand-in OOTRR; its context.
fn game_with_ootrr(root: &Path) -> (PathBuf, PathBuf, TriforceContext) {
    let tool = root.join("fake-ootrr");
    let exe = copy_self(&tool, "ootrr.exe");
    let game = root.join("game");
    romfs(&game);
    std::fs::write(game.join("Triforce.exe"), "fake game").unwrap();
    let ctx = ctx_with(root, &[("TRIFORCE_OOTRR_EXE", Some(&exe.to_string_lossy()))]);
    (game, tool, ctx)
}

/// CharLinkEyesApply: "character: Link's eyes applied (the colour tool's copy, his models from each age's build), reset":
/// OOTRR's eyes part (the stand-in writes what 0.9.0 does: its copy of the iris map, and Player_Child, Player_Child_Op and
/// Player_Adult pointed at it) taken into the mod from each age's own build; reset takes the copy away again.
fn char_link_eyes_apply() {
    let root = new_root("char-eyes-apply");
    let (game, tool, ctx) = game_with_ootrr(&root);
    let colors = colors_of(&ctx);
    let none = Cancel::none();
    let mut c = Choice::new();
    for age in ["child", "adult"] {
        c.age(age).insert("eyes", "#1fa03c".to_string());
    }
    c.age("child").insert("hair", "#e8e8ea".to_string());
    let dest = colors.apply(&game, &c, None, &none).unwrap();
    let dest = dest.filter(|d| d.is_dir()).expect("the mod is written");
    let tex = dest.join("romfs").join("Tex").join(format!("{EYE_COPY}.bntx.zs"));
    assert!(tex.is_file(), "the recoloured iris map is in the mod");
    {
        let src: Arc<dyn IGameSource> = Arc::new(FolderSource::new(&game.join("romfs")).unwrap());
        let zs = Zs::new(src);
        let file = zs.unpack_data(&format!("Tex/{EYE_COPY}.bntx.zs"), &std::fs::read(&tex).unwrap()).unwrap();
        let (_, _, px) = level(&file, EYE_COPY, 0);
        assert_eq!(0x1f, px[0], "it decompresses and holds the colour picked (red)");
        assert_eq!(0xa0, px[1], "(green)");
        assert_eq!(0x3c, px[2], "(blue)");
        for (model, age) in [("Player_Child.Player_Child", "child"), ("Player_Child_Op.Player_Child_Op", "child"), ("Player_Adult.Player_Adult", "adult")] {
            let f = dest.join("romfs").join("Model").join(format!("{model}.bfres.zs"));
            assert!(f.is_file(), "{model} is in the mod");
            let text = String::from_utf8_lossy(&zs.unpack_data(&format!("Model/{model}.bfres.zs"), &std::fs::read(&f).unwrap()).unwrap()).into_owned();
            assert!(text.contains(EYE_COPY), "{model} points at the copy");
            assert!(text.contains(&format!("built for {age}")), "{model} is taken from the {age} build");
        }
    }
    let marker: Value = serde_json::from_str(&std::fs::read_to_string(dest.join(MARKER)).unwrap()).unwrap();
    assert_eq!(Some("#1fa03c"), marker["colors"]["child"]["eyes"].as_str(), "the marker names young Link's eyes");
    assert_eq!(Some("#1fa03c"), marker["colors"]["adult"]["eyes"].as_str(), "and adult Link's");
    let applied = colors.applied(&game);
    assert!(applied.as_ref().is_some_and(|(a, on, _)| *on && a.same(&c)), "the page reads the colours back from the mod");
    let calls = std::fs::read_to_string(tool.join("ootrr-calls.txt")).unwrap();
    assert!(calls.contains("--color-part\u{1f}eyes=#1fa03c"), "the colour tool is asked for the eyes: {calls}");

    // (reset: the eyes back to the game's; the hair stays, the copy of the iris map leaves the mod)
    c.age("child").remove("eyes");
    c.age("adult").remove("eyes");
    let dest = colors.apply(&game, &c, None, &none).unwrap().expect("the mod, with the hair");
    assert!(!dest.join("romfs").join("Tex").join(format!("{EYE_COPY}.bntx.zs")).exists(), "reset: no recoloured iris map in the mod");
    assert!(!dest.join("romfs").join("Model").join("Player_Child_Op.Player_Child_Op.bfres.zs").exists(), "reset: no model pointed at it");
    c.age("child").remove("hair");
    assert_eq!(None, colors.apply(&game, &c, None, &none).unwrap(), "nothing picked: the mod goes");
    assert!(colors.applied(&game).is_none(), "the game has its own colours");
}

/// CharLinkleFolder: "character: Linkle's colours in ~Linkle colors (after her mod, off and on with her, gone for Link's)":
/// Linkle's colours in a folder of their own, an ordinary mod to the game that sorts after hers (so her dyed files win over her
/// own; "~Link colors" gives way to another mod's files, host/mods.c 12-04), off and on with her mod, and gone when Link's
/// colours are applied or the colours are taken away.
fn char_linkle_folder() {
    let root = new_root("char-linkle-folder");
    let (game, _tool, ctx) = game_with_ootrr(&root);
    // (her mod, off, as the launcher installs it: her iris maps, her dress map and her young model naming it)
    let mods_dir = mods::folder_of(&game);
    let her_dir = mods_dir.join("-01-Playable Linkle - Total Conversion");
    let her = her_dir.join("romfs");
    for d in ["Tex", "Model", "Sound"] {
        std::fs::create_dir_all(her.join(d)).unwrap(); // (her romfs has Sound, as the real one)
    }
    std::fs::write(
        her_dir.join("triforce_mod.json"),
        format!("{{\"name\":\"{}\",\"gamebanana_id\":{}}}", linkle::NAME, linkle::GAME_BANANA_ID),
    )
    .unwrap();
    let blue = (40u8, 120u8, 170u8);
    let tex = |name: &str| her.join("Tex").join(format!("{name}.bntx.zs"));
    std::fs::write(tex(linkle::CHILD_IRIS), zst(&bntx(linkle::CHILD_IRIS, 64, 64, 0x1a06, 4, |x, y, l| iris(x, y, 64 >> l, blue)))).unwrap();
    std::fs::write(tex(linkle::ADULT_IRIS), zst(&bntx(linkle::ADULT_IRIS, 64, 64, 0x2006, 4, |x, y, l| iris(x, y, 64 >> l, blue)))).unwrap();
    const DRESS: &str = "CmnTex_Chara_Mt_Cloth_Npc_Kokiri_WC_001_Alb.01";
    const DRESS_COPY: &str = "CmnTex_Chara_Mt_Cloth_Npc_Kokiri_WC_001_Alb.09";
    std::fs::write(tex(DRESS), zst(&bntx(DRESS, 32, 32, 0x1a06, 3, |_, _, _| (60, 140, 50)))).unwrap();
    const MODEL: &str = "Npc_Kokiri_WC_002.Player_Linkle_Child.bfres.zs";
    std::fs::write(her.join("Model").join(MODEL), zst(format!("FRES her young model: {DRESS}").as_bytes())).unwrap();
    let mm = manager(&ctx);
    let colors = colors_of(&ctx);
    let none = Cancel::none();
    let her_mod = |mm: &ModManager| mm.list_game(&game, true).into_iter().find(|m| m.info.as_ref().is_some_and(|i| i.game_banana_id == linkle::GAME_BANANA_ID)).expect("her mod");

    // (apply as Linkle: green eyes, an orange dress)
    let mut c = Choice::new();
    c.hero = "linkle".into();
    for age in ["child", "adult"] {
        c.age(&format!("linkle:{age}")).insert("eyes", "#1fa03c".to_string());
    }
    c.age("linkle:child").insert("kokiri", "#c8641e".to_string());
    let dest = colors.apply(&game, &c, None, &none).unwrap().expect("her colours' folder");
    assert_eq!(mods_dir.join(LINKLE_FOLDER), dest, "her colours go into a folder of their own");
    assert!(!mods_dir.join(MOD_FOLDER).exists(), "not into ~Link colors");
    for f in [format!("Tex/{}", linkle::CHILD_IRIS), format!("Tex/{}", linkle::ADULT_IRIS), format!("Tex/{DRESS_COPY}")] {
        assert!(dest.join("romfs").join(format!("{f}.bntx.zs")).is_file(), "{f} is in her colours' folder");
    }
    assert!(dest.join("romfs").join("Model").join(MODEL).is_file(), "her young model, pointed at her dress's copy, too");
    let list = mm.list_game(&game, true);
    let hm = her_mod(&mm);
    assert!(hm.on, "her mod is on (she is played)");
    assert_eq!(Some(hm.path.clone()), linkle::find(&mm, &game).map(|m| m.path), "Linkle's mod is still hers, not her colours' folder (which carries her young model too)");
    let at = list.iter().position(|m| m.folder == LINKLE_FOLDER).expect("her colours' folder in the list");
    assert!(at > list.iter().position(|m| m.path == hm.path).unwrap(), "her colours' folder loads after her mod (the game's order)");
    assert!(
        mods::compare(LINKLE_FOLDER, &hm.folder) > 0 && mods::compare(LINKLE_FOLDER, "Playable Linkle - Total Conversion") > 0,
        "'~' sorts after her folder's name, numbered or not"
    );
    let conflicts = mods::conflicts(&list);
    let won: Vec<_> = conflicts.iter().filter(|x| x.file.starts_with("tex/") || x.file.starts_with("model/")).collect();
    assert!(
        won.len() >= 3 && won.iter().all(|x| x.winner().folder == LINKLE_FOLDER),
        "her dyed files win over her own: {:?}",
        won.iter().map(|x| format!("{} {}", x.file, x.winner().folder)).collect::<Vec<_>>()
    );
    assert!(
        !link_colors::is_colors_folder(&hm.folder)
            && link_colors::is_colors_folder(&format!("_{LINKLE_FOLDER}"))
            && link_colors::is_colors_folder(&format!("-{MOD_FOLDER}")),
        "the colours' folders, by name"
    );
    let back = colors.applied(&game);
    assert!(
        back.is_some_and(|(mut a, on, _)| on && a.hero == "linkle" && a.age("linkle:child").get("eyes").map(String::as_str) == Some("#1fa03c")),
        "the page reads her colours back"
    );

    // (her mod switched off on the Mods page: her colours go off with her ("_"), and on again with her)
    mm.set_on(&mods_dir, &hm, false, None).unwrap();
    colors.follow(&game);
    assert!(
        !mods_dir.join(LINKLE_FOLDER).exists() && mods_dir.join(format!("_{LINKLE_FOLDER}")).is_dir(),
        "Linkle off: her colours off"
    );
    assert!(colors.applied(&game).is_some_and(|(_, on, _)| !on), "and the page says they are off");
    mm.set_on(&mods_dir, &her_mod(&mm), true, None).unwrap();
    colors.follow(&game);
    assert!(mods_dir.join(LINKLE_FOLDER).is_dir(), "Linkle on: her colours on again");
    // (the player's own switch is left as it is)
    let folder_mod = |mm: &ModManager, name: &str| mm.list_game(&game, true).into_iter().find(|m| m.folder == name).expect("the colours' folder");
    mm.set_on(&mods_dir, &folder_mod(&mm, LINKLE_FOLDER), false, None).unwrap();
    colors.follow(&game);
    assert!(mods_dir.join(format!("-{LINKLE_FOLDER}")).is_dir(), "switched off by the player: stays off");
    mm.set_on(&mods_dir, &folder_mod(&mm, &format!("-{LINKLE_FOLDER}")), true, None).unwrap();

    // (back to Link: apply writes ~Link colors, her folder goes, her mod goes off)
    let mut l = Choice::new();
    for age in ["child", "adult"] {
        l.age(age).insert("eyes", "#c41e1e".to_string());
    }
    let dest = colors.apply(&game, &l, None, &none).unwrap();
    assert_eq!(Some(mods_dir.join(MOD_FOLDER)), dest, "Link's colours in ~Link colors");
    assert_eq!(1, LinkColors::folders(&game).len(), "her colours' folder is gone: {:?}", LinkColors::folders(&game));
    assert!(!her_mod(&mm).on, "her mod is off (Link is played)");

    // (as Linkle again, then the colours taken away: no colours' folder at all)
    c.hero = "linkle".into();
    colors.apply(&game, &c, None, &none).unwrap();
    assert_eq!(vec![mods_dir.join(LINKLE_FOLDER)], LinkColors::folders(&game), "as Linkle again: her folder alone (~Link colors gone)");
    colors.remove(&game).unwrap();
    assert_eq!(0, LinkColors::folders(&game).len(), "taken away: none left");
}
