//! Port of launcher/Core/GameFiles/LinkScene.cs.
//!
//! (Triforce, 11-29) Link as the launcher's Character page draws him, from the player's own game files: young Link
//! (Player_Child) or adult Link (Player_Adult) in the Kokiri, Goron or Zora tunic (Armor_Adult_Goron / _Zora drawn over
//! Player_Adult with the shapes they replace hidden), posed from the models' A-pose to a relaxed stand (arms lowered) by
//! skinning on the CPU. The result is one binary of interleaved vertices and triangles plus a JSON description of each
//! part (its material, its textures and how it is drawn). Textures are decoded here too ([`texture`]), at most
//! [`MAX_TEXTURE`] wide. Nothing of the game is kept by the launcher beyond its own cache; nothing is written into the game.
//!
//! The C# class's statics are this module's items: `LinkScene.Build` is [`build`], `LinkScene.Texture` [`texture`],
//! `LinkScene.Half` [`half`]; its `Mesh` and `Info` are [`LinkScene::mesh`] and [`LinkScene::info`]. The C# thread-static
//! `Renames` is `build`'s `renames`, handed down. JSON numbers: a float is written with its shortest digits as .NET writes
//! it (serde_json may spell an exponent "1e20" where .NET writes "1E+20"; JSON reads them the same). A float that is not
//! finite (no vertices at all) is `null` where .NET's serializer would refuse the object.

use std::collections::HashMap;

use anyhow::Result;
use serde_json::{Map, Value};

use crate::bfres::{Bfres, BfresMaterial, BfresShape};
use crate::bntx::Bntx;
use crate::dotnet_math::clamp_int;
use crate::error::{argument, is, is_io, out_of_range, ErrorKind};
use crate::fska::{self, FskaPose};
use crate::i_game_source::IGameSource;
use crate::numerics::{Matrix4x4, Quaternion, Vector3, Vector4};
use crate::zs::Zs;

/// The looks the page offers: young Link and adult Link in each tunic.
pub const LOOKS: [&str; 4] = ["child", "adult", "adult-goron", "adult-zora"];

/// The widest a texture is sent to the page: the preview is never larger on screen.
pub const MAX_TEXTURE: i32 = 2048;

/// Linkle (the Playable Linkle mod, read through an OverlaySource of its romfs over the game's): her models, by the names
/// the mod's packs give them. Her Goron and Zora outfits are whole bodies of their own.
pub const LINKLE_CHILD: &str = "Model/Npc_Kokiri_WC_002.Player_Linkle_Child.bfres.zs";
const LINKLE_CHILD_ANIM: &str = "Model/Linkl__Child_04_Animation.anim.bfres.zs";
const LINKLE_ZORA: &str = "Model/Npc_Hylia_WU_Zelda_Adult.Player_Zelda_Adult_Zora.bfres.zs";
const LINKLE_FAIRY: &str = "Model/Npc_Navi.Dm_Npc_Liri.bfres.zs";
const NAVI: &str = "Model/Npc_Navi.Npc_Navi.bfres.zs";
const ADULT_BODY: &str = "Model/Player_Adult.Player_Adult.bfres.zs";
const ADULT_ANIM: &str = "Model/Player_Adult_04_Animation.anim.bfres.zs";
const GORON_ARMOUR: &str = "Model/Armor_Adult_Goron.Armor_Adult_Goron.bfres.zs";
const ZORA_ARMOUR: &str = "Model/Armor_Adult_Zora.Armor_Adult_Zora.bfres.zs";

/// Materials whose shapes an armour model replaces on Player_Adult (the armour brings its own).
const ARMOUR_HIDES: [&str; 7] =
    ["Mt_Angin", "Mt_Angin_Acs", "Mt_Angin_Acs_AlphaMask", "Mt_Vest", "Mt_Inner", "Mt_Leater_Upper", "Mt_Leather_Upper_Metal"];

/// The relaxed stand: (bone, axis in model space, degrees), applied from the root out. The models' A-pose holds the arms
/// 45 degrees out; these bring them down beside the body with a slight bend at the elbow.
const STAND: [(&str, Vector3, f32); 10] = [
    ("Arm_1_L", Vector3::UNIT_Z, -36.0),
    ("Arm_1_R", Vector3::UNIT_Z, 36.0),
    ("Arm_1_L", Vector3::UNIT_X, -8.0),
    ("Arm_1_R", Vector3::UNIT_X, -8.0),
    ("Arm_2_L", Vector3::UNIT_X, -14.0),
    ("Arm_2_R", Vector3::UNIT_X, -14.0),
    ("Arm_2_L", Vector3::UNIT_Y, 10.0),
    ("Arm_2_R", Vector3::UNIT_Y, -10.0),
    ("Wrist_L", Vector3::UNIT_Z, 10.0),
    ("Wrist_R", Vector3::UNIT_Z, -10.0),
];

/// Per model file, texture names to show under another name (`build`'s `renames`).
pub type Renames = HashMap<String, HashMap<String, String>>;

/// Link posed for the page: the vertices and triangles, and their description.
#[derive(Clone, Debug, Default)]
pub struct LinkScene {
    mesh: Vec<u8>,
    info: Map<String, Value>,
}

impl LinkScene {
    /// The binary: each part's vertices (64 bytes each: position, normal, tangent and its handedness, UV, colour; f32
    /// little-endian) then its triangles (i32 indices), at the offsets the info gives.
    pub fn mesh(&self) -> &[u8] {
        &self.mesh
    }

    /// The description: look, parts (name, mat, src, kind, voff, vcount, ioff, icount and the textures by role), stride,
    /// min, max, navi (where the fairy is, or null).
    pub fn info(&self) -> &Map<String, Value> {
        &self.info
    }

    /// The mesh and the info, taken apart.
    pub fn into_parts(self) -> (Vec<u8>, Map<String, Value>) {
        (self.mesh, self.info)
    }
}

/// Link in a look ("child", "adult", "adult-goron", "adult-zora"; ArgumentException "no such look: ..." for another) as
/// `hero` ("link", or "linkle" for the Playable Linkle mod's models). `renames`: per model file, texture names to show
/// under another name (Linkle's copies: her model will point at them once dyed, so the preview's dyed maps reach only the
/// outfit that wears them).
pub fn build(src: &dyn IGameSource, zs: &Zs, look: &str, hero: &str, renames: Option<&Renames>) -> Result<LinkScene> {
    if !LOOKS.contains(&look) {
        return Err(argument(format!("no such look: {look}")));
    }
    if hero == "linkle" {
        return build_linkle(src, zs, look, renames);
    }
    let child = look == "child";
    build2(
        src,
        zs,
        look,
        "link",
        if child { "Model/Player_Child.Player_Child.bfres.zs" } else { ADULT_BODY },
        if child { "Model/Player_Child_04_Animation.anim.bfres.zs" } else { ADULT_ANIM },
        renames,
    )
}

/// Linkle: young (her own model, posed by her own Wait), adult (the mod's Player_Adult), or her Goron / Zora outfit (whole
/// bodies, posed by adult Link's Wait where their bones carry his names).
fn build_linkle(src: &dyn IGameSource, zs: &Zs, look: &str, renames: Option<&Renames>) -> Result<LinkScene> {
    let body = match look {
        "child" => LINKLE_CHILD,
        "adult-goron" => GORON_ARMOUR,
        "adult-zora" => LINKLE_ZORA,
        _ => ADULT_BODY,
    };
    build2(src, zs, look, "linkle", body, if look == "child" { LINKLE_CHILD_ANIM } else { ADULT_ANIM }, renames)
}

/// The parts written so far: the binary, each part's description, and the bounds of the vertices.
struct Scene<'a> {
    src: &'a dyn IGameSource,
    bin: Vec<u8>,
    parts: Vec<Part>,
    min: Vector3,
    max: Vector3,
}

struct Part {
    json: Map<String, Value>,
    voff: i64,
    vcount: i32,
}

fn build2(
    src: &dyn IGameSource,
    zs: &Zs,
    look: &str,
    hero: &str,
    body_file: &str,
    anim_file: &str,
    renames: Option<&Renames>,
) -> Result<LinkScene> {
    let body = Bfres::new(&zs.unpack(body_file)?)?;
    let rename = renames.and_then(|r| r.get(body_file));
    let armour = if hero == "linkle" {
        None
    } else {
        match look {
            "adult-goron" => Some(Bfres::new(&zs.unpack(GORON_ARMOUR)?)?),
            "adult-zora" => Some(Bfres::new(&zs.unpack(ZORA_ARMOUR)?)?),
            _ => None,
        }
    };

    // the pose: the game's own standing animation ("Wait") at its first frame, on the body's skeleton; an armour's bones
    // follow the body's bone of the same name. A game without it: the bind pose with the arms lowered by hand
    let wait = (|| -> Result<Option<HashMap<String, FskaPose>>> {
        if src.exists(anim_file)? {
            fska::pose(&zs.unpack(anim_file)?, "Wait", 0.0)
        } else {
            Ok(None)
        }
    })();
    let wait = match wait {
        Ok(w) => w,
        Err(e) if is_io(&e) || is(&e, ErrorKind::InvalidData) => None,
        Err(e) => return Err(e),
    };
    let posed = pose(&body, wait.as_ref());
    let mut by_name: HashMap<&str, usize> = HashMap::new();
    for (i, b) in body.bones().iter().enumerate() {
        by_name.entry(b.name.as_str()).or_insert(i);
    }
    let skin_of = |m: &Bfres, own: Option<&[Matrix4x4]>| -> Vec<Matrix4x4> {
        (0..m.bones().len())
            .map(|i| {
                let (_, inv) = Matrix4x4::invert(&m.bind_world()[i]);
                if let Some(own) = own {
                    inv * own[i]
                } else if let Some(&j) = by_name.get(m.bones()[i].name.as_str()) {
                    // (the armour's bind may differ from the body's by a little: carry its bone as the body's moves)
                    let (_, inv_body) = Matrix4x4::invert(&body.bind_world()[j]);
                    inv_body * posed[j]
                } else {
                    Matrix4x4::IDENTITY
                }
            })
            .collect()
    };
    let body_skin = skin_of(&body, Some(&posed));

    let mut scene = Scene { src, bin: Vec::new(), parts: Vec::new(), min: Vector3::splat(f32::MAX), max: Vector3::splat(f32::MIN) };
    let keep_body = |s: &BfresShape| -> Result<bool> {
        if armour.is_none() {
            return Ok(true);
        }
        let mat = &body.materials()[clamp_int(s.material, 0, body.materials().len() as i32 - 1)? as usize].name;
        if ARMOUR_HIDES.contains(&mat.as_str()) {
            return Ok(false);
        }
        // (the Zora tunic brings its own feather)
        Ok(!(look == "adult-zora" && mat == "Mt_Feather"))
    };
    scene.add(&body, &body_skin, "body", rename, &keep_body)?;
    if let Some(armour) = &armour {
        scene.add(armour, &skin_of(armour, None), &look[6..], None, &|_| Ok(true))?;
    }

    // Navi, at his shoulder (her own bind pose, a little larger than life so she reads beside him)
    let mut navi_at: Option<Vector3> = None;
    if let Some(fairy) = fairy_of(src, hero)? {
        let placed = (|| -> Result<()> {
            let navi = Bfres::new(&zs.unpack(fairy)?)?;
            let (min, max) = (scene.min, scene.max);
            let h = max.y - min.y;
            let at = Vector3::new((min.x + max.x) / 2.0 + h * 0.3, min.y + h * 0.86, (min.z + max.z) / 2.0 + h * 0.1);
            let place = Matrix4x4::create_scale_uniform(1.5) * Matrix4x4::create_rotation_y(-0.5) * Matrix4x4::create_translation(at);
            let ns: Vec<Matrix4x4> = navi
                .bind_world()
                .iter()
                .map(|bw| {
                    let (_, inv) = Matrix4x4::invert(bw);
                    inv * *bw * place
                })
                .collect();
            scene.add(&navi, &ns, "navi", None, &|_| Ok(true))?;
            // (Link's bounds frame the view, not hers)
            scene.min = min;
            scene.max = max;
            navi_at = Some(at);
            Ok(())
        })();
        if let Err(e) = placed {
            if !(is_io(&e) || is(&e, ErrorKind::InvalidData)) {
                return Err(e);
            }
        }
    }

    // (the animation may stand him a little off the origin: his feet on the floor, centred on it)
    let Scene { bin: mut mesh, parts, mut min, mut max, .. } = scene;
    let shift = Vector3::new(-(min.x + max.x) / 2.0, -min.y, -(min.z + max.z) / 2.0);
    for p in &parts {
        for i in 0..p.vcount as i64 {
            let at = (p.voff + 64 * i) as i32;
            for (c, d) in [shift.x, shift.y, shift.z].into_iter().enumerate() {
                let o = usize::try_from(at).map_err(|_| out_of_range())? + 4 * c;
                let cell = mesh.get_mut(o..o + 4).ok_or_else(out_of_range)?;
                let v = f32::from_le_bytes([cell[0], cell[1], cell[2], cell[3]]) + d;
                cell.copy_from_slice(&v.to_le_bytes());
            }
        }
    }
    min += shift;
    max += shift;
    let navi = navi_at.map_or(Value::Null, |at| floats(&[at.x + shift.x, at.y + shift.y, at.z + shift.z]));

    let mut info = Map::new();
    info.insert("look".into(), look.into());
    info.insert("parts".into(), Value::Array(parts.into_iter().map(|p| Value::Object(p.json)).collect()));
    info.insert("stride".into(), Value::from(64i32));
    info.insert("min".into(), floats(&[min.x, min.y, min.z]));
    info.insert("max".into(), floats(&[max.x, max.y, max.z]));
    info.insert("navi".into(), navi);
    Ok(LinkScene { mesh, info })
}

impl Scene<'_> {
    /// A model's shapes (those `keep` keeps) skinned by `skin` into the binary, each with its description.
    fn add(
        &mut self,
        m: &Bfres,
        skin: &[Matrix4x4],
        source: &str,
        rename: Option<&HashMap<String, String>>,
        keep: &dyn Fn(&BfresShape) -> Result<bool>,
    ) -> Result<()> {
        for s in m.shapes() {
            if !keep(s)? {
                continue;
            }
            let mat = &m.materials()[clamp_int(s.material, 0, m.materials().len() as i32 - 1)? as usize];
            let mut kind = kind(&mat.name, &s.name);
            if kind == "skip" {
                continue;
            }
            if source == "navi" && matches!(kind, "cloth" | "hair" | "skin") {
                kind = "fairy"; // (Linkle's Liri: a little lit figure)
            }
            let n = s.positions.len();
            let voff = self.bin.len() as i64;
            self.bin.reserve(n * 64 + s.indices.len() * 4);
            let mut v = [0u8; 64];
            for i in 0..n {
                let tangent = Vector3::new(s.tangents[i].x, s.tangents[i].y, s.tangents[i].z);
                let (mut p, mut nr, mut t) = (Vector3::ZERO, Vector3::ZERO, Vector3::ZERO);
                let mut total = 0f32;
                for &(bone, w) in &s.influences[i] {
                    if w <= 0.0 {
                        continue;
                    }
                    let k = &skin[clamp_int(bone, 0, skin.len() as i32 - 1)? as usize];
                    p += w * Vector3::transform(s.positions[i], k);
                    nr += w * Vector3::transform_normal(s.normals[i], k);
                    t += w * Vector3::transform_normal(tangent, k);
                    total += w;
                }
                if total <= 0.0 {
                    p = s.positions[i];
                    nr = s.normals[i];
                    t = tangent;
                } else if (total - 1.0).abs() > 1e-3 {
                    p /= total;
                }
                nr = if nr.length_squared() > 1e-12 { Vector3::normalize(nr) } else { Vector3::UNIT_Y };
                t = if t.length_squared() > 1e-12 { Vector3::normalize(t) } else { Vector3::UNIT_X };
                self.min = Vector3::min(self.min, p);
                self.max = Vector3::max(self.max, p);
                let c = s.colors.get(i).copied().unwrap_or(Vector4::ONE);
                let values = [
                    p.x,
                    p.y,
                    p.z,
                    nr.x,
                    nr.y,
                    nr.z,
                    t.x,
                    t.y,
                    t.z,
                    s.tangents[i].w,
                    s.uvs[i].x,
                    s.uvs[i].y,
                    c.x,
                    c.y,
                    c.z,
                    c.w,
                ];
                for (cell, f) in v.chunks_exact_mut(4).zip(values) {
                    cell.copy_from_slice(&f.to_le_bytes());
                }
                self.bin.extend_from_slice(&v);
            }
            let ioff = self.bin.len() as i64;
            for &x in &s.indices {
                self.bin.extend_from_slice(&x.to_le_bytes());
            }
            let src = self.src;
            let mut tex = textures(mat, kind, &|name| src.exists(&format!("Tex/{name}.bntx.zs")))?;
            if let (true, Some(rename)) = (source == "body", rename) {
                for (_, v) in tex.iter_mut() {
                    // (a name only: the eye's iris size is a number)
                    if let Some(to) = v.as_str().and_then(|name| rename.get(name)) {
                        *v = Value::String(to.clone());
                    }
                }
            }
            let mut part = Map::new();
            part.insert("name".into(), s.name.clone().into());
            part.insert("mat".into(), mat.name.clone().into());
            part.insert("src".into(), source.into());
            part.insert("kind".into(), kind.into());
            part.insert("voff".into(), voff.into());
            part.insert("vcount".into(), (n as i32).into());
            part.insert("ioff".into(), ioff.into());
            part.insert("icount".into(), (s.indices.len() as i32).into());
            for (k, v) in tex {
                part.insert(k.into(), v);
            }
            self.parts.push(Part { json: part, voff, vcount: n as i32 });
        }
        Ok(())
    }
}

/// The fairy's model: Linkle's Liri when the mod has her, else Navi; None when the game has neither.
fn fairy_of(src: &dyn IGameSource, hero: &str) -> Result<Option<&'static str>> {
    if hero == "linkle" && src.exists(LINKLE_FAIRY)? {
        return Ok(Some(LINKLE_FAIRY));
    }
    Ok(if src.exists(NAVI)? { Some(NAVI) } else { None })
}

/// Floats as a JSON array, each with the shortest digits that read back as that float (as .NET writes a float).
fn floats(v: &[f32]) -> Value {
    Value::Array(v.iter().map(|&f| json_float(f)).collect())
}

fn json_float(f: f32) -> Value {
    if !f.is_finite() {
        return Value::Null;
    }
    let d: f64 = format!("{f}").parse().unwrap_or(f as f64);
    serde_json::Number::from_f64(d).map_or(Value::Null, Value::Number)
}

/// The posed model-space matrix of each bone: the animation's pose where it has the bone, else the bind pose; without an
/// animation, Stand's rotations about the joints.
fn pose(m: &Bfres, anim: Option<&HashMap<String, FskaPose>>) -> Vec<Matrix4x4> {
    let bones = m.bones();
    let bind = m.bind_world();
    let mut posed: Vec<Matrix4x4> = Vec::with_capacity(bones.len());
    for (i, b) in bones.iter().enumerate() {
        let parent = b.parent;
        let has_parent = parent >= 0 && (parent as usize) < i;
        let local = if let Some(a) = anim.and_then(|a| a.get(&b.name)) {
            let r = match a.rotation {
                Some(q) if a.euler => Quaternion::normalize(
                    Quaternion::create_from_axis_angle(Vector3::UNIT_Z, q.z)
                        * Quaternion::create_from_axis_angle(Vector3::UNIT_Y, q.y)
                        * Quaternion::create_from_axis_angle(Vector3::UNIT_X, q.x),
                ),
                Some(q) => Quaternion::normalize(Quaternion::new(q.x, q.y, q.z, q.w)),
                None => Bfres::rotation(b),
            };
            Matrix4x4::create_scale(a.scale.unwrap_or(b.scale))
                * Matrix4x4::create_from_quaternion(r)
                * Matrix4x4::create_translation(a.translation.unwrap_or(b.translation))
        } else if has_parent {
            let (_, inv_parent) = Matrix4x4::invert(&bind[parent as usize]);
            bind[i] * inv_parent
        } else {
            bind[i]
        };
        let mut p = if has_parent { local * posed[parent as usize] } else { local };
        if anim.is_none() {
            for (bone, axis, deg) in STAND {
                if b.name != bone {
                    continue;
                }
                let o = p.translation();
                p = p
                    * Matrix4x4::create_translation(-o)
                    * Matrix4x4::create_from_axis_angle(axis, deg * std::f32::consts::PI / 180.0)
                    * Matrix4x4::create_translation(o);
            }
        }
        posed.push(p);
    }
    posed
}

/// `char.ToUpperInvariant` for one character (a character whose upper case is several stays as it is).
fn upper(c: char) -> char {
    let mut u = c.to_uppercase();
    match (u.next(), u.next()) {
        (Some(x), None) => x,
        _ => c,
    }
}

/// `Contains(needle, StringComparison.OrdinalIgnoreCase)`.
fn contains_ignore_case(hay: &str, needle: &str) -> bool {
    let h: Vec<char> = hay.chars().map(upper).collect();
    let n: Vec<char> = needle.chars().map(upper).collect();
    n.is_empty() || h.windows(n.len()).any(|w| w == n.as_slice())
}

/// How a material is drawn: cloth (the default), skin, hair, eye, metal, lash (soft-edged cards), fur, or skip.
fn kind(mat: &str, shape: &str) -> &'static str {
    if mat == "Mt_Wings" {
        return "wing";
    }
    if mat.starts_with("Mt_Body") && shape.contains("Fur") {
        return "navifur";
    }
    if mat == "Mt_Body" {
        return "navi";
    }
    if mat.contains("Eye_Outer") {
        return "glint"; // (the wet film over the eye: its highlights)
    }
    if mat.contains("Eye_Inner") {
        return "eye";
    }
    if contains_ignore_case(mat, "EyeShadow") {
        return "shade"; // (a soft shadow over the eye: its map is a mask)
    }
    if mat.contains("Eyelash") || mat.contains("Eyebrow") {
        return "lash";
    }
    if mat.contains("Hair") {
        return "hair";
    }
    if matches!(mat, "Mt_Skin" | "Mt_Face" | "Mt_Hand" | "Mt_Face_Eyelid" | "Mt_Face_SoftEdge") || mat.starts_with("Mt_Skin") {
        return "skin";
    }
    if mat.contains("Teeth") {
        return "skin";
    }
    if mat.contains("Fur") || mat.contains("Far") {
        return "fur";
    }
    if mat.contains("Metal") {
        return "metal";
    }
    "cloth"
}

const ADULT_HAIR: &str = "Mt_Hairs_Player_Adult";

/// ((Triforce, 12-05) Mt_Eye_Inner's iris size, by its name's hash (these files keep hashes, not names): the game reads the
/// iris mask and the cornea's depth map at (uv - 0.5) * size + 0.5, so a larger size is a smaller iris. Young Link 1.92, adult
/// Link 1.3, Linkle 1.1; the eye's wet film (Mt_Eye_Outer) carries the same value for its cornea on most characters, and the
/// characters with 0 (a Zora, a townsman) have the iris's middle over the whole eye.
pub const IRIS_SIZE: u64 = 0x3851331d68fbd697;

/// Whether a texture name is of a kind: it ends with the suffix, or with the suffix and a variant number ("..._Alb.01").
fn is_kind(x: &str, suffix: &str) -> bool {
    if x.ends_with(suffix) {
        return true;
    }
    let b = x.as_bytes();
    let n = b.len();
    x.encode_utf16().count() > suffix.encode_utf16().count() + 3
        && b[n - 3] == b'.'
        && b[n - 2].is_ascii_digit()
        && b[n - 1].is_ascii_digit()
        && x[..n - 3].ends_with(suffix)
}

/// `o[key] = value` on an insertion-ordered dictionary: a key already there keeps its place.
fn set(o: &mut Vec<(&'static str, Value)>, key: &'static str, value: impl Into<Value>) {
    let value = value.into();
    match o.iter_mut().find(|(k, _)| *k == key) {
        Some((_, v)) => *v = value,
        None => o.push((key, value)),
    }
}

/// A part's textures by role: alb (colour), nrm (normal map), ao, mask (alpha cut), lut (a colour ramp read by a grey
/// map: young Link's hair has no colour map of its own); an eye's alb is its iris map, with sclera, irismask and iris (the
/// material's iris size, a number). Only the textures the game has (`exists`) count.
fn textures(mat: &BfresMaterial, kind: &str, exists: &dyn Fn(&str) -> Result<bool>) -> Result<Vec<(&'static str, Value)>> {
    let mut t: Vec<&str> = Vec::new();
    for x in &mat.textures {
        if exists(x)? {
            t.push(x);
        }
    }
    let first = |suffix: &str, not: Option<&dyn Fn(&str) -> bool>| -> Option<&str> {
        t.iter().copied().find(|x| is_kind(x, suffix) && not.is_none_or(|f| !f(x)))
    };
    let find = |f: &dyn Fn(&str) -> bool| -> Option<&str> { t.iter().copied().find(|x| f(x)) };
    let mut o = Vec::new();
    if kind == "eye" {
        // ((Triforce, 12-05) the eye as the game draws it, on the page (char3d.js): the sclera over the whole eye, and the iris
        // map inside the iris mask's circle, both read at the material's own iris size. The iris map is the material's first
        // colour map that is not the sclera's (Link's Eye_Inner_Iris_CmnTex_Chara_Eye_Alb, Linkle's own pictures, whatever their
        // names), so a recoloured iris map reaches the eye by its own name. Before, one composite at one fixed scale made young
        // Link's eye all iris: his eye's UVs hold about 1.5 times the eyeball adult Link's do, and the game makes his iris that
        // much smaller (1.92 against 1.3))
        let sclera = find(&|x| x.contains("Sclera") && is_kind(x, "_Alb"));
        let iris = find(&|x| Some(x) != sclera && is_kind(x, "_Alb"));
        let mask = find(&|x| x.contains("Mask") && is_kind(x, "_Gn3"));
        if let Some(iris) = iris {
            set(&mut o, "alb", iris);
        }
        if let (Some(_), Some(sclera), Some(mask)) = (iris, sclera, mask) {
            set(&mut o, "sclera", sclera);
            set(&mut o, "irismask", mask);
            set(&mut o, "iris", json_float(mat.param(IRIS_SIZE, 1.0)));
        }
        return Ok(o);
    }
    if kind == "glint" {
        if let Some(emc) = first("_Emc", None) {
            set(&mut o, "alb", emc);
        }
        return Ok(o);
    }
    if matches!(kind, "navi" | "navifur" | "wing") {
        if let Some(na) = find(&|x| x.contains("_Alb")) {
            set(&mut o, "alb", na);
        }
        if let Some(ne) = find(&|x| x.contains("_Emc")) {
            set(&mut o, "emc", ne);
        }
        if let Some(nn) = first("_Nrm", None) {
            set(&mut o, "nrm", nn);
        }
        return Ok(o);
    }
    let alb = first("_Alb", None);
    if alb.is_none() && kind == "hair" && exists(&format!("{ADULT_HAIR}_Alb"))? {
        // (young Link's hair maps are not in the game: his hair cards are laid out on the same strand sheet as adult
        // Link's, whose maps give them their strands)
        set(&mut o, "alb", format!("{ADULT_HAIR}_Alb"));
        if exists(&format!("{ADULT_HAIR}_Nrm"))? {
            set(&mut o, "nrm", format!("{ADULT_HAIR}_Nrm"));
        }
        if exists(&format!("{ADULT_HAIR}_AO"))? {
            set(&mut o, "ao", format!("{ADULT_HAIR}_AO"));
        }
        return Ok(o);
    }
    if let Some(alb) = alb {
        set(&mut o, "alb", alb);
    } else if let (true, Some(lut), Some(grey)) = (kind == "hair", first("_Gn0", None), first("_Gn3", None)) {
        set(&mut o, "lut", lut);
        set(&mut o, "grey", grey);
    } else if let (true, Some(g3)) = (kind == "shade", first("_Gn3", None)) {
        set(&mut o, "alb", g3);
    }
    let not_detail = |x: &str| x.starts_with("Skin_Detail") || x.contains("Flatten");
    if let Some(nrm) = first("_Nrm", Some(&not_detail)) {
        set(&mut o, "nrm", nrm);
    }
    // (Mt_Cloth's tile normal is the first; the garment's own shape normal is the second _Nrm)
    let nrms: Vec<&str> = t.iter().copied().filter(|x| x.ends_with("_Nrm") && !x.starts_with("Skin_Detail")).collect();
    if nrms.len() > 1 && nrms[0].starts_with("Angin_Tile") {
        set(&mut o, "nrm", nrms[1]);
        set(&mut o, "nrm2", nrms[0]);
    }
    if let Some(ao) = t.iter().copied().rfind(|x| x.ends_with("_AO")) {
        set(&mut o, "ao", ao);
    }
    Ok(o)
}

// ---------------- textures ----------------

/// A texture for the page: (width, height, RGBA8), its channel sources applied, box-shrunk to at most `max` wide (`max`
/// at least 1): Tex/&lt;name&gt;.bntx.zs. None when the game has no such file.
pub fn texture(src: &dyn IGameSource, zs: &Zs, name: &str, max: i32) -> Result<Option<(i32, i32, Vec<u8>)>> {
    let path = format!("Tex/{name}.bntx.zs");
    if !src.exists(&path)? {
        return Ok(None);
    }
    let b = Bntx::new(zs.unpack(&path)?)?;
    let Some(t) = b.find(name).or_else(|| b.textures().first()) else {
        return Ok(None);
    };
    let mut rgba = b.decode_rgba(t, true)?;
    let (mut w, mut h) = (t.width, t.height);
    while w > max || h > max {
        (rgba, w, h) = half(&rgba, w, h)?;
    }
    Ok(Some((w, h, rgba)))
}

/// An image at half the size (2x2 boxes): (RGBA8, width, height). OutOfRange when `src` is smaller than the boxes read.
pub fn half(src: &[u8], w: i32, h: i32) -> Result<(Vec<u8>, i32, i32)> {
    let nw = 1.max(w / 2);
    let nh = 1.max(h / 2);
    // (the last texel a box reads, as C#'s index checks it)
    let last = ((2 * nh - 1).min(h - 1) as i64 * w as i64 + (2 * nw - 1).min(w - 1) as i64) * 4 + 3;
    if w < 1 || h < 1 || last >= src.len() as i64 {
        return Err(out_of_range());
    }
    let (w, nwu) = (w as usize, nw as usize);
    let mut o = vec![0u8; nwu * nh as usize * 4];
    for y in 0..nh as usize {
        let r0 = (2 * y).min(h as usize - 1) * w;
        let r1 = (2 * y + 1).min(h as usize - 1) * w;
        for x in 0..nwu {
            let x0 = (2 * x).min(w - 1);
            let x1 = (2 * x + 1).min(w - 1);
            let (a, b, c, d) = ((r0 + x0) * 4, (r0 + x1) * 4, (r1 + x0) * 4, (r1 + x1) * 4);
            let out = (y * nwu + x) * 4;
            for k in 0..4 {
                o[out + k] = ((src[a + k] as u32 + src[b + k] as u32 + src[c + k] as u32 + src[d + k] as u32 + 2) >> 2) as u8;
            }
        }
    }
    Ok((o, nw, nh))
}

#[cfg(test)]
mod tests {
    use std::sync::Arc;

    use super::*;
    use crate::bfres::tests::{floats as float_bytes, make_bfres, TestBone, TestShape};
    use crate::bntx::tests::make_bntx;
    use crate::folder_source::FolderSource;
    use crate::fska::tests::{make_fska, TestTrack};
    use crate::zs::tests::make_sarc;

    fn zst(b: &[u8]) -> Vec<u8> {
        zstd::bulk::compress(b, 3).unwrap()
    }

    fn game(name: &str) -> std::path::PathBuf {
        let root = std::env::temp_dir().join(format!("tf-gamefiles-link-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        for d in ["Pack", "Model", "Tex"] {
            std::fs::create_dir_all(root.join("romfs").join(d)).unwrap();
        }
        std::fs::write(root.join("romfs/Pack/ZsDic.pack.zs"), zst(&make_sarc(&[("pack.zsdic", b"unused")]))).unwrap();
        root
    }

    fn put(root: &std::path::Path, romfs_path: &str, data: &[u8]) {
        std::fs::write(root.join("romfs").join(romfs_path), zst(data)).unwrap();
    }

    fn rgba(w: usize, h: usize, px: [u8; 4]) -> Vec<u8> {
        px.repeat(w * h)
    }

    fn child_model() -> Vec<u8> {
        let bones = vec![
            TestBone { name: "Root", parent: -1, euler: false, rotation: [0.0, 0.0, 0.0, 1.0], translation: [0.0, 0.0, 0.0] },
            TestBone { name: "Arm_1_L", parent: 0, euler: false, rotation: [0.0, 0.0, 0.0, 1.0], translation: [1.0, 1.0, 0.0] },
        ];
        let arm = TestShape {
            name: "Arm",
            bone: 1,
            material: 0,
            skin: 0,
            vertices: 3,
            attrs: vec![("_p0", 0x1805, float_bytes(&[0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0]))],
            index_format: 1,
            indices: vec![0, 1, 2],
            first: 0,
        };
        let foot = TestShape {
            name: "Foot",
            bone: 0,
            material: 0,
            skin: 0,
            vertices: 1,
            attrs: vec![("_p0", 0x1805, float_bytes(&[0.0, 0.0, 0.0]))],
            index_format: 0,
            indices: vec![0, 0, 0],
            first: 0,
        };
        make_bfres(&bones, &[("Mt_Skin_Body", &["Body_Alb", "Body_Nrm", "Skin_Detail_Nrm", "Body_AO", "Gone_Alb"])], &[arm, foot])
    }

    fn v3(mesh: &[u8], vertex: usize) -> Vector3 {
        let f = |k: usize| f32::from_le_bytes(mesh[vertex * 64 + 4 * k..vertex * 64 + 4 * k + 4].try_into().unwrap());
        Vector3::new(f(0), f(1), f(2))
    }

    fn arr(v: &Value) -> Vec<f64> {
        v.as_array().unwrap().iter().map(|x| x.as_f64().unwrap()).collect()
    }

    #[test]
    fn builds_young_link_posed_and_described() {
        let root = game("child");
        put(&root, "Model/Player_Child.Player_Child.bfres.zs", &child_model());
        for t in ["Body_Alb", "Body_Nrm", "Skin_Detail_Nrm", "Body_AO"] {
            put(&root, &format!("Tex/{t}.bntx.zs"), &make_bntx(t, 0x0b01, 4, 4, 1, 0, &[rgba(4, 4, [40, 80, 120, 255])]));
        }
        let src: Arc<dyn IGameSource> = Arc::new(FolderSource::new(&root).unwrap());
        let zs = Zs::new(src.clone());

        let e = build(src.as_ref(), &zs, "nope", "link", None).unwrap_err();
        assert_eq!(e.to_string(), "no such look: nope");
        assert!(is(&e, ErrorKind::Argument));
        assert!(is_io(&build(src.as_ref(), &zs, "child", "linkle", None).unwrap_err()), "Linkle's model is not there");

        let renames: Renames =
            HashMap::from([("Model/Player_Child.Player_Child.bfres.zs".into(), HashMap::from([("Body_Alb".into(), "Linkle_Body_Alb".into())]))]);
        let scene = build(src.as_ref(), &zs, "child", "link", Some(&renames)).unwrap();
        let info = scene.info();
        assert_eq!(info.keys().collect::<Vec<_>>(), ["look", "parts", "stride", "min", "max", "navi"]);
        assert_eq!(info["look"], "child");
        assert_eq!(info["stride"], 64);
        assert_eq!(info["navi"], Value::Null);
        let parts = info["parts"].as_array().unwrap();
        assert_eq!(parts.len(), 2);
        let arm = parts[0].as_object().unwrap();
        assert_eq!(
            arm.keys().collect::<Vec<_>>(),
            ["name", "mat", "src", "kind", "voff", "vcount", "ioff", "icount", "alb", "nrm", "ao"]
        );
        assert_eq!((arm["name"].as_str(), arm["kind"].as_str(), arm["src"].as_str()), (Some("Arm"), Some("skin"), Some("body")));
        assert_eq!((arm["voff"].as_i64(), arm["vcount"].as_i64(), arm["ioff"].as_i64(), arm["icount"].as_i64()), (Some(0), Some(3), Some(192), Some(3)));
        assert_eq!(arm["alb"], "Linkle_Body_Alb", "renamed");
        assert_eq!(arm["nrm"], "Body_Nrm", "not the skin detail");
        assert_eq!(arm["ao"], "Body_AO");
        assert_eq!(parts[1]["voff"], 204, "after the arm's vertices and indices");
        assert_eq!(scene.mesh().len(), 3 * 64 + 3 * 4 + 64 + 3 * 4);
        assert_eq!(&scene.mesh()[192..204], &[0, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0]);

        // the arm lowered about its joint: the joint stays, the hand goes down, lengths stay
        let (joint, hand, foot) = (v3(scene.mesh(), 0), v3(scene.mesh(), 1), v3(&scene.mesh()[204..], 0));
        assert!((((hand - joint).length()) - 1.0).abs() < 1e-5);
        assert!(hand.y < joint.y, "{hand:?} {joint:?}");
        let (min, max) = (arr(&info["min"]), arr(&info["max"]));
        assert_eq!(min[1], 0.0, "feet on the floor");
        assert!((min[0] + max[0]).abs() < 1e-6, "centred: {min:?} {max:?}");
        assert_eq!(foot.y, 0.0);
        assert!((joint.x - foot.x - 1.0).abs() < 1e-6 && (joint.y - 1.0).abs() < 1e-6);
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn the_wait_pose_and_navi() {
        let root = game("wait");
        put(&root, "Model/Player_Child.Player_Child.bfres.zs", &child_model());
        let wait = TestTrack { bone: "Root", scale: Some([2.0, 2.0, 2.0]), rotation: None, translation: None, curves: vec![] };
        put(&root, "Model/Player_Child_04_Animation.anim.bfres.zs", &make_fska(&[("Wait", false, vec![wait])]));
        let navi_bones = [TestBone { name: "Root", parent: -1, euler: false, rotation: [0.0, 0.0, 0.0, 1.0], translation: [0.0, 0.0, 0.0] }];
        let navi_shape = TestShape {
            name: "Body",
            bone: 0,
            material: 0,
            skin: 0,
            vertices: 1,
            attrs: vec![("_p0", 0x1805, float_bytes(&[0.0, 0.0, 0.0]))],
            index_format: 0,
            indices: vec![0, 0, 0],
            first: 0,
        };
        put(&root, "Model/Npc_Navi.Npc_Navi.bfres.zs", &make_bfres(&navi_bones, &[("Mt_Body", &["Navi_Alb"])], &[navi_shape]));
        put(&root, "Tex/Navi_Alb.bntx.zs", b"present");
        let src: Arc<dyn IGameSource> = Arc::new(FolderSource::new(&root).unwrap());
        let zs = Zs::new(src.clone());
        let scene = build(src.as_ref(), &zs, "child", "link", None).unwrap();
        let info = scene.info();
        let (min, max) = (arr(&info["min"]), arr(&info["max"]));
        assert!((max[0] - min[0] - 4.0).abs() < 1e-5, "the root scaled twice: the hand at x 4 ({min:?} {max:?})");
        assert!((max[1] - 4.0).abs() < 1e-5);
        let parts = info["parts"].as_array().unwrap();
        assert_eq!(parts.len(), 3);
        assert_eq!((parts[2]["src"].as_str(), parts[2]["kind"].as_str(), parts[2]["alb"].as_str()), (Some("navi"), Some("navi"), Some("Navi_Alb")));
        // Navi at his shoulder: x past the middle by 0.3 of his height, at 0.86 of it
        let at = arr(&info["navi"]);
        assert!((at[0] - 0.3 * 4.0).abs() < 1e-5 && (at[1] - 0.86 * 4.0).abs() < 1e-5, "{at:?}");
        assert_eq!(v3(&scene.mesh()[(parts[2]["voff"].as_i64().unwrap()) as usize..], 0), Vector3::new(at[0] as f32, at[1] as f32, at[2] as f32));
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn textures_for_the_page() {
        let root = game("tex");
        let px: Vec<u8> = (0..4 * 4 * 4).map(|i| (i * 3) as u8).collect();
        put(&root, "Tex/Body_Alb.bntx.zs", &make_bntx("Body_Alb", 0x0b01, 4, 4, 1, 0, std::slice::from_ref(&px)));
        let src: Arc<dyn IGameSource> = Arc::new(FolderSource::new(&root).unwrap());
        let zs = Zs::new(src.clone());

        let (w, h, full) = texture(src.as_ref(), &zs, "Body_Alb", MAX_TEXTURE).unwrap().unwrap();
        assert_eq!((w, h, full), (4, 4, px.clone()));
        let (w, h, small) = texture(src.as_ref(), &zs, "Body_Alb", 2).unwrap().unwrap();
        assert_eq!((w, h), (2, 2));
        assert_eq!(small, half(&px, 4, 4).unwrap().0);
        assert_eq!(texture(src.as_ref(), &zs, "Nothing", 2).unwrap(), None);
        // ((12-05) no eye composite any more: an "eye:" name is a texture name like any other, which the game has not)
        assert_eq!(texture(src.as_ref(), &zs, "eye:Iris|Sclera|Mask", MAX_TEXTURE).unwrap(), None);

        // half: 2x2 boxes, rounded; an odd edge repeats
        let (o, w, h) = half(&[0, 0, 0, 0, 10, 10, 10, 10, 255, 255, 255, 255], 3, 1).unwrap();
        assert_eq!((o, w, h), (vec![5, 5, 5, 5], 1, 1));
        assert!(is(&half(&[0; 8], 2, 2).unwrap_err(), ErrorKind::OutOfRange));
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn kinds_and_texture_roles() {
        assert_eq!(kind("Mt_Wings", ""), "wing");
        assert_eq!(kind("Mt_Body", "Fur_1"), "navifur");
        assert_eq!(kind("Mt_Body", "Body"), "navi");
        assert_eq!(kind("Mt_Eye_Outer_L", ""), "glint");
        assert_eq!(kind("Mt_EYESHADOW", ""), "shade");
        assert_eq!(kind("Mt_Eyebrow", ""), "lash");
        assert_eq!(kind("Mt_Hair_Front", ""), "hair");
        assert_eq!(kind("Mt_Skin_Arm", ""), "skin");
        assert_eq!(kind("Mt_Teeth", ""), "skin");
        assert_eq!(kind("Mt_Collar_Far", ""), "fur");
        assert_eq!(kind("Mt_Buckle_Metal", ""), "metal");
        assert_eq!(kind("Mt_Angin", ""), "cloth");

        let mat = |t: &[&str]| BfresMaterial::new("", t.iter().map(|s| s.to_string()).collect());
        let all = |_: &str| -> Result<bool> { Ok(true) };
        let roles = |t: &[&str], kind: &str| textures(&mat(t), kind, &all).unwrap();
        let own = |v: Vec<(&'static str, Value)>| {
            v.into_iter().map(|(k, v)| format!("{k}={}", v.as_str().map_or_else(|| v.to_string(), str::to_string))).collect::<Vec<_>>().join(" ")
        };
        // ((12-05) the eye: its iris map (the first colour map that is not the sclera's), the sclera, the iris mask, and the
        // material's iris size (1 when it has none))
        assert_eq!(own(roles(&["Eye_Sclera_Alb", "Eye_Iris_Alb", "Eye_Mask_Gn3"], "eye")), "alb=Eye_Iris_Alb sclera=Eye_Sclera_Alb irismask=Eye_Mask_Gn3 iris=1.0");
        assert_eq!(own(roles(&["Linkle_Eye_Alb.01"], "eye")), "alb=Linkle_Eye_Alb.01", "no sclera or mask: the iris map alone");
        assert_eq!(own(roles(&["Mt_Feather_Player_Child_Alb", "Eye_Sclera_Alb.01", "Eye_Mask_Gn3"], "eye")), "alb=Mt_Feather_Player_Child_Alb sclera=Eye_Sclera_Alb.01 irismask=Eye_Mask_Gn3 iris=1.0", "an iris map under any name");
        let mut sized = mat(&["Eye_Inner_Iris_CmnTex_Chara_Eye_Alb", "Eye_Sclera_Alb", "Eye_Mask_Gn3"]);
        sized.params.insert(IRIS_SIZE, vec![1.92]);
        assert_eq!(own(textures(&sized, "eye", &all).unwrap()), "alb=Eye_Inner_Iris_CmnTex_Chara_Eye_Alb sclera=Eye_Sclera_Alb irismask=Eye_Mask_Gn3 iris=1.92", "(the float's shortest digits, as .NET writes it)");
        assert_eq!(own(roles(&["Cloth_Alb.02", "Angin_Tile_Nrm", "Cloth_Nrm", "A_AO", "B_AO"], "cloth")), "alb=Cloth_Alb.02 nrm=Cloth_Nrm nrm2=Angin_Tile_Nrm ao=B_AO");
        assert_eq!(own(roles(&["Hair_Gn0", "Hair_Gn3"], "hair")), "alb=Mt_Hairs_Player_Adult_Alb nrm=Mt_Hairs_Player_Adult_Nrm ao=Mt_Hairs_Player_Adult_AO");
        let only = |t: &[&str], kind: &str| {
            let names: Vec<String> = t.iter().map(|s| s.to_string()).collect();
            textures(&mat(t), kind, &|x| Ok(names.iter().any(|n| n == x))).unwrap()
        };
        assert_eq!(own(only(&["Hair_Gn0", "Hair_Gn3"], "hair")), "lut=Hair_Gn0 grey=Hair_Gn3");
        assert_eq!(own(only(&["Shadow_Gn3", "Skin_Detail_Nrm", "Flatten_Nrm"], "shade")), "alb=Shadow_Gn3");
        assert_eq!(own(only(&["Navi_Alb", "Navi_Emc", "Navi_Nrm"], "wing")), "alb=Navi_Alb emc=Navi_Emc nrm=Navi_Nrm");
        assert!(is_kind("A_Alb.01", "_Alb") && !is_kind("_Alb.1", "_Alb") && !is_kind("A_Alb.0x", "_Alb"));
    }
}
