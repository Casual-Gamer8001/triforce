//! Ports launcher/Logic/Character/Linkle.cs.
//!
//! (Triforce, 11-29) Linkle on the Character page: "Playable Linkle - Total Conversion" by ThatGuyOnCops
//! (https://gamebanana.com/mods/746375), a mod the launcher downloads from its GameBanana page on the player's word and installs
//! into the mods folder like any other (its license allows downloading and installing it; nothing of it ships with Triforce).
//! Choosing Link or Linkle switches that mod off or on.
//!
//! Her colours: the randomizer's colour tool cannot read her textures (some are uncompressed, the rest it does not edit), so the
//! launcher dyes them itself (tf-gamefiles' texture_recolor: the same colour-band rule). Each part names the textures it dyes and
//! the band of each; a texture she shares with the game's other characters is dyed as a copy of her own (a name of the same
//! length, her model pointed at it). Adult hair is the game's own BC7 texture, which the colour tool does dye (link_colors).
use std::path::Path;
use std::sync::{Arc, LazyLock};

use tf_gamefiles::texture_recolor::{self, ColorBand};
use tf_gamefiles::{FolderSource, IGameSource, OverlaySource, Zs};
use tf_logic::mods::mod_manager::ModManager;
use tf_logic::mods::mods::Mod;

use super::link_colors::{is_colors_folder, LinkPart};

/// A texture a part dyes: its name, the band of the part on it, and the name of her own copy when the texture is shared (the
/// copy is written under that name and model is pointed at it).
#[derive(Clone, Debug)]
pub struct LinklePiece {
    /// The texture.
    pub texture: &'static str,
    /// The part's colour band on it.
    pub band: ColorBand,
    /// Her own copy's name, for a shared texture.
    pub copy: Option<&'static str>,
    /// The model pointed at the copy.
    pub model: Option<&'static str>,
}

/// GameBanana's id of the mod.
pub const GAME_BANANA_ID: i64 = 746375;
/// The mod's name.
pub const NAME: &str = "Playable Linkle - Total Conversion";
/// Its author.
pub const AUTHOR: &str = "ThatGuyOnCops";
/// Its page.
pub const PAGE: &str = "https://gamebanana.com/mods/746375";
/// A file only this mod has (young Linkle's model), as the Mods list keeps file names.
pub const SIGNATURE: &str = "model/npc_kokiri_wc_002.player_linkle_child.bfres.zs";

const CHILD_MODEL: &str = "Model/Npc_Kokiri_WC_002.Player_Linkle_Child.bfres.zs";
/// ((Triforce, 12-05) Her young iris map, as her mod names it.
pub const CHILD_IRIS: &str = "Mt_Feather_Player_Child_Alb";
/// ((Triforce, 12-05) Her adult iris map, as her mod names it.
pub const ADULT_IRIS: &str = "Mt_EyeIris_Linkle_Adult_Alb";
const ADULT_MODEL: &str = "Model/Player_Adult.Player_Adult.bfres.zs";

const fn part(id: &'static str, label: &'static str, group: &'static str, ages: &'static str, tunic: &'static str, swatch: &'static str) -> LinkPart {
    LinkPart { id, label, group, ages, tunic, swatch }
}

/// Her parts (ids as Link's where they mean the same, so a look can dress either).
pub static PARTS: &[LinkPart] = &[
    part("kokiri", "Outfit", "Outfit", "child", "", "#4f7d2f"),
    part("kokiri", "Tunic and hood", "Outfit", "adult", "kokiri", "#3f8a2c"),
    part("skirt", "Skirt (every outfit)", "Outfit", "adult", "", "#c8641e"),
    part("kokiri_shirt", "Shirt and sleeves", "Outfit", "adult", "kokiri", "#d8d1bd"),
    part("goron", "Goron Tunic", "Outfit", "adult", "goron", "#b3262c"),
    part("zora", "Zora Tunic", "Outfit", "adult", "zora", "#2a4fb0"),
    part("flowers", "Flowers", "Outfit", "child", "", "#e0b84a"),
    part("shoes", "Shoes", "Leather", "child", "", "#8a7a3a"),
    part("kokiri_belt", "Belts and straps", "Leather", "adult", "", "#5b3f26"),
    part("boots", "Boots", "Leather", "adult", "", "#5b3f26"),
    part("gloves", "Gloves", "Leather", "adult", "", "#7a5534"),
    part("hair", "Hair", "Hair", "child,adult", "", "#e0b84a"),
    part("eyes", "Eyes", "Eyes", "child,adult", "", "#0e4459"), // ((Triforce, 12-05) one colour for both ages, as Link's
    part("navi", "Liri", "Navi", "child,adult", "", "#d8e070"),
];

/// A band: hues lo..hi, saturation from sat, value from val up to max, on rects (None: anywhere).
fn band(lo: f32, hi: f32, sat: f32, val: f32, max: f32, rects: Option<&[[f32; 4]]>) -> ColorBand {
    let b = ColorBand::with_limits(lo, hi, sat, val, max);
    match rects {
        Some(r) => b.with_rects(r.to_vec()),
        None => b,
    }
}

/// Her adult outfit sheets (Kokiri, Goron and Zora tunics share one layout): face and hair at the top left, the cape at the top
/// right, the vest in the middle left, the shirt in the middle, the hood at the bottom left, the skirt panel below the shirt. The
/// tunic is the vest, cape and hood; the skirt its panel.
const TUNIC_RECTS: [[f32; 4]; 4] = [[0.0, 0.24, 0.47, 0.55], [0.62, 0.0, 0.97, 0.25], [0.0, 0.55, 0.29, 0.88], [0.29, 0.55, 0.50, 0.80]];
const SKIRT_RECTS: [[f32; 4]; 1] = [[0.48, 0.55, 0.85, 0.68]];
const SHIRT_RECTS: [[f32; 4]; 2] = [[0.46, 0.25, 0.68, 0.55], [0.68, 0.35, 0.85, 0.55]];

/// (age, part) to the textures it dyes, in the C# dictionary's order.
pub type PieceTable = Vec<((&'static str, &'static str), Vec<LinklePiece>)>;

static PIECES: LazyLock<PieceTable> = LazyLock::new(|| {
    let green = || band(70.0, 130.0, 0.15, 0.04, 1.01, None);
    let brown = || band(8.0, 42.0, 0.18, 0.04, 0.6, None);
    let all = || band(0.0, 360.0, 0.0, 0.0, 1.01, None);
    let skirt = || band(0.0, 50.0, 0.3, 0.1, 1.01, Some(&SKIRT_RECTS));
    let piece = |texture, band, copy, model| LinklePiece { texture, band, copy, model };
    let plain = |texture, band| LinklePiece { texture, band, copy: None, model: None };
    vec![
        (
            ("child", "kokiri"),
            vec![piece(
                "CmnTex_Chara_Mt_Cloth_Npc_Kokiri_WC_001_Alb.01",
                green(),
                Some("CmnTex_Chara_Mt_Cloth_Npc_Kokiri_WC_001_Alb.09"),
                Some(CHILD_MODEL),
            )],
        ),
        (("child", "flowers"), vec![plain("Mt_PantsParts_Player_Child_Alb", band(28.0, 62.0, 0.25, 0.04, 1.01, None))]),
        (
            ("child", "shoes"),
            vec![piece(
                "CmnTex_Chara_Mt_Shoes_Npc_Kokiri_WC_001_Alb.03",
                all(),
                Some("CmnTex_Chara_Mt_Shoes_Npc_Kokiri_WC_001_Alb.08"),
                Some(CHILD_MODEL),
            )],
        ),
        (("child", "hair"), vec![plain("Mt_Cloth_Parts_Player_Child_Alb", band(30.0, 62.0, 0.15, 0.04, 1.01, None))]),
        (
            ("adult", "kokiri"),
            vec![
                plain("Mt_Vest_Player_Adult_Alb", band(70.0, 130.0, 0.15, 0.04, 1.01, Some(&TUNIC_RECTS))),
                piece("Angin_Tile_A_Alb", all(), Some("Angin_Tile_K_Alb"), Some(ADULT_MODEL)),
            ],
        ),
        // (the skirt panel in every outfit's sheet: she wears it with each tunic)
        (
            ("adult", "skirt"),
            vec![
                plain("Mt_Vest_Player_Adult_Alb", skirt()),
                plain("Mt_Vest_Armor_Adult_Goron_Alb", skirt()),
                plain("Mt_Angin_Armor_Adult_Zora_Alb", skirt()),
            ],
        ),
        // (her shirt and sleeves: the white panel of the Kokiri outfit's own sheet; the game's Mt_Inner she wears is not it)
        (("adult", "kokiri_shirt"), vec![plain("Mt_Vest_Player_Adult_Alb", band(0.0, 360.0, 0.0, 0.1, 1.01, Some(&SHIRT_RECTS)))]),
        (("adult", "goron"), vec![plain("Mt_Vest_Armor_Adult_Goron_Alb", band(335.0, 22.0, 0.3, 0.04, 1.01, Some(&TUNIC_RECTS)))]),
        (("adult", "zora"), vec![plain("Mt_Angin_Armor_Adult_Zora_Alb", band(185.0, 250.0, 0.15, 0.04, 1.01, Some(&TUNIC_RECTS)))]),
        (("adult", "kokiri_belt"), vec![plain("Mt_Leater_Upper_Player_Adult_Alb", band(20.0, 50.0, 0.2, 0.04, 0.45, None))]),
        (("adult", "boots"), vec![plain("Mt_Boots_Player_Adult_Alb", brown())]),
        (("adult", "gloves"), vec![plain("Mt_Glove_Player_Adult_Alb", brown())]),
        // ((Triforce, 12-05) her eyes: the iris maps her models' Mt_Eye_Inner read first, her mod's own pictures, dyed whole (the
        // pupil and the dark around the iris keep their darkness, as OOTRR's eyes part does Link's): young, the mod's
        // Mt_Feather_Player_Child_Alb (BC1, its iris under that name); adult (and her Goron and Zora outfits),
        // Mt_EyeIris_Linkle_Adult_Alb (BC7)
        (("child", "eyes"), vec![plain(CHILD_IRIS, all())]),
        (("adult", "eyes"), vec![plain(ADULT_IRIS, all())]),
        (("child", "navi"), vec![plain("Npc_Liri_Wings_Alb.00", band(48.0, 88.0, 0.12, 0.04, 1.01, None))]),
        (("adult", "navi"), vec![plain("Npc_Liri_Wings_Alb.00", band(48.0, 88.0, 0.12, 0.04, 1.01, None))]),
        // (adult hair: the game's own Mt_Hairs_Player_Adult_Alb, dyed by the colour tool: link_colors)
    ]
});

/// (age, part) to the textures it dyes.
pub fn pieces() -> &'static PieceTable {
    &PIECES
}

/// The pieces of an (age, part).
pub fn pieces_of(age: &str, part: &str) -> Option<&'static [LinklePiece]> {
    PIECES.iter().find(|((a, p), _)| *a == age && *p == part).map(|(_, v)| v.as_slice())
}

static COPIES: LazyLock<Vec<(&'static str, (&'static str, &'static str))>> = LazyLock::new(|| {
    let mut o: Vec<(&'static str, (&'static str, &'static str))> = Vec::new();
    for p in PIECES.iter().flat_map(|(_, v)| v.iter()) {
        if let (Some(copy), Some(model)) = (p.copy, p.model) {
            if !o.iter().any(|(c, _)| *c == copy) {
                o.push((copy, (model, p.texture)));
            }
        }
    }
    o
});

/// Her copies: the copy's name to (the model that points at it, the texture it is a copy of).
pub fn copies() -> &'static [(&'static str, (&'static str, &'static str))] {
    &COPIES
}

/// Per model, (original, copy): what that model is pointed at.
pub type SceneRenameTable = Vec<(&'static str, Vec<(&'static str, &'static str)>)>;

static SCENE_RENAMES: LazyLock<SceneRenameTable> = LazyLock::new(|| {
    let mut o: SceneRenameTable = Vec::new();
    for (copy, (model, original)) in COPIES.iter() {
        match o.iter_mut().find(|(m, _)| m == model) {
            Some((_, v)) => v.push((original, copy)),
            None => o.push((model, vec![(original, copy)])),
        }
    }
    o
});

/// For the preview's scene: per model, the texture names her models will point at once dyed (original to copy).
pub fn scene_renames() -> &'static SceneRenameTable {
    &SCENE_RENAMES
}

/// The texture to read for a name (a copy reads its original).
pub fn original(name: &str) -> &str {
    COPIES.iter().find(|(c, _)| *c == name).map(|(_, (_, o))| *o).unwrap_or(name)
}

/// The Linkle mod in this game's mods folder (on or off), or None.
pub fn find(mods: &ModManager, game: &Path) -> Option<Mod> {
    // ((Triforce, 12-05) never her colours' folder, which may carry her young model too)
    mods.list_game(game, true).into_iter().find(|m| {
        !is_colors_folder(&m.folder)
            && (m.info.as_ref().is_some_and(|i| i.game_banana_id == GAME_BANANA_ID) || m.files.iter().any(|f| f == SIGNATURE))
    })
}

/// Her files over the game's: what the game shows when the mod is on.
pub fn source(m: &Mod, game: &Path) -> anyhow::Result<OverlaySource> {
    let top: Arc<dyn IGameSource> = Arc::new(FolderSource::new(&Path::new(&m.path).join("romfs"))?);
    let bottom: Arc<dyn IGameSource> = Arc::new(FolderSource::new(&game.join("romfs"))?);
    Ok(OverlaySource::new(top, bottom))
}

/// A dyed texture: the name it is written under, the dyed BNTX, its level 0 (width, height, RGBA8) for the preview.
pub type Dyed = (String, Vec<u8>, (i32, i32, Vec<u8>));

/// The colour bands one texture is dyed with (band, #rrggbb).
type Bands = Vec<(ColorBand, String)>;

/// Her textures dyed for one age's colours (part, #rrggbb): texture name (as her models name it) to what was dyed. A texture none
/// of the colours touch is left out; one the recolouring cannot write too.
pub fn dye(src: &dyn IGameSource, zs: &Zs, age: &str, colors: &[(String, String)]) -> anyhow::Result<Vec<(String, Dyed)>> {
    let mut by_tex: Vec<(&'static str, &LinklePiece, Bands)> = Vec::new();
    for (part, hex) in colors {
        let Some(pieces) = pieces_of(age, part) else { continue };
        for p in pieces {
            match by_tex.iter_mut().find(|(t, _, _)| *t == p.texture) {
                Some((_, _, bands)) => bands.push((p.band.clone(), hex.clone())),
                None => by_tex.push((p.texture, p, vec![(p.band.clone(), hex.clone())])),
            }
        }
    }
    let mut out: Vec<(String, Dyed)> = Vec::new();
    for (tex, piece, bands) in by_tex {
        let path = format!("Tex/{tex}.bntx.zs");
        if !src.exists(&path)? {
            continue;
        }
        let r = zs.unpack(&path).and_then(|b| texture_recolor::recolor(&b, tex, &bands, piece.copy));
        match r {
            Ok(texture_recolor::Recolored { bntx, preview: prev, .. }) => {
                let name = piece.copy.unwrap_or(tex).to_string();
                match out.iter_mut().find(|(k, _)| *k == name) {
                    Some((_, v)) => *v = (name.clone(), bntx, prev),
                    None => out.push((name.clone(), (name, bntx, prev))),
                }
            }
            Err(e) if tf_gamefiles::error::is(&e, tf_gamefiles::ErrorKind::NotSupported) => {}
            Err(e) => return Err(e),
        }
    }
    Ok(out)
}

/// Her models pointed at her copies (only for the copies written): model path to its new packed bytes.
pub fn patch_models(src: &dyn IGameSource, zs: &Zs, written: &[LinklePiece]) -> anyhow::Result<Vec<(String, Vec<u8>)>> {
    let mut groups: Vec<(&'static str, Vec<&LinklePiece>)> = Vec::new();
    for p in written.iter().filter(|p| p.copy.is_some() && p.model.is_some()) {
        let model = p.model.expect("filtered");
        match groups.iter_mut().find(|(m, _)| *m == model) {
            Some((_, v)) => v.push(p),
            None => groups.push((model, vec![p])),
        }
    }
    let mut out = Vec::new();
    for (model, ps) in groups {
        if !src.exists(model)? {
            continue;
        }
        let mut data = zs.unpack(model)?;
        let mut n = 0;
        let mut seen: Vec<&str> = Vec::new();
        for p in ps {
            if seen.contains(&p.texture) {
                continue;
            }
            seen.push(p.texture);
            n += texture_recolor::replace_all(&mut data, p.texture, p.copy.expect("filtered"))?;
        }
        if n > 0 {
            out.push((model.to_string(), pack(zs, model, &data)?));
        }
    }
    Ok(out)
}

/// A romfs file packed again with the game's dictionary for it.
pub fn pack(zs: &Zs, romfs_path: &str, data: &[u8]) -> anyhow::Result<Vec<u8>> {
    let dicts = zs.dictionaries()?;
    let dict = dicts.get(tf_gamefiles::zs::dictionary_for(romfs_path));
    let mut c = match dict {
        Some(d) => zstd::bulk::Compressor::with_dictionary(9, d)?,
        None => zstd::bulk::Compressor::new(9)?,
    };
    Ok(c.compress(data)?)
}
