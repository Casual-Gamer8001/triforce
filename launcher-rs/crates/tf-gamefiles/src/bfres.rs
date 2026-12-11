//! Port of launcher/Core/GameFiles/Bfres.cs.
//!
//! (Triforce, 11-29) BFRES v10: the game's model files (romfs/Model/*.bfres.zs), read far enough to draw a character in
//! the launcher's Character page: the first model's skeleton, its shapes' level-of-detail 0 vertices and triangles, and
//! each material's name and texture names. Offsets as the lab's offline renders read them (export.py, 11-17),
//! little-endian:
//!
//! ```text
//!   FRES   0x28 u64 the model array (FMDL, the first one is used), 0x170 u64 where the vertex and index data starts
//!   FMDL   0x18 skeleton, 0x20 vertex buffers, 0x28 shapes (0x60 each), 0x38 materials (0xb0 each); 0x68/0x6a/0x6c counts
//!   FSKL   0x10 bones (0x58 each), 0x18 matrix-to-bone list (u16), 0x20 inverse bind matrices (3x4 f32);
//!          0x38 bone count, 0x3a smooth matrices, 0x3c rigid matrices
//!   bone   0x00 name, 0x22 parent (s16), 0x2c flags (0x1000 = the rotation is Euler XYZ, else a quaternion),
//!          0x30 scale (3 f32), 0x3c rotation (4 f32), 0x4c translation (3 f32)
//!   FVTX   0x08 attributes (0x10 each: name, 0x08 format, 0x0c offset, 0x0e buffer), 0x30 buffer sizes, 0x38 strides
//!          (0x10 each), 0x48 u32 the buffers' offset in the data, 0x4c attribute count, 0x4d buffer count, 0x50 vertex
//!          count, 0x54 skin count (0: rigid on the shape's bone, 1: rigid on one matrix with bone-local positions, 2+: smooth)
//!   FSHP   0x08 name, 0x10 vertex buffer, 0x18 meshes (the first is level of detail 0), 0x52 material, 0x58 bone
//!   mesh   0x20 index offset, 0x24 primitive (3 = triangles), 0x28 index format (0 u8, 1 u16, 2 u32), 0x2c count, 0x30 first
//!   FMAT   0x08 name, 0x10 shader info, 0x20 texture names, 0x58 shader parameter values, 0xa3 texture count
//! ```
//!
//! ((Triforce, 12-05) the shader parameters: shader info 0x00 shader assign; shader assign 0x20 the parameters (0x18 each:
//! 0x08 u64 the name's hash, 0x10 u16 offset in the values, 0x12 u16 type: 12-15 float to float4), 0x4a u16 their count.
//! Read on Player_Child / Player_Adult, the Linkle mod's models and 70 of the game's characters; names are hashes only)
//!
//! Names are inline (u16 length, then the text). Nothing is written back: the Character page only reads.

use std::collections::HashMap;

use anyhow::Result;

use crate::astc::half_to_float;
use crate::dotnet_math::clamp_int;
use crate::error::{err, invalid_data, out_of_range, ErrorKind};
use crate::numerics::{Matrix4x4, Quaternion, Vector2, Vector3, Vector4};

/// One bone of the skeleton as the file has it.
#[derive(Clone, Debug, PartialEq)]
pub struct BfresBone {
    /// The bone's name.
    pub name: String,
    /// The parent bone's index (negative for none).
    pub parent: i32,
    /// The local scale.
    pub scale: Vector3,
    /// The local rotation: a quaternion (x, y, z, w), or Euler XYZ radians when `euler`.
    pub rotation: Vector4,
    /// Whether `rotation` is Euler XYZ.
    pub euler: bool,
    /// The local translation.
    pub translation: Vector3,
}

/// One material: its name, its texture names, and ((Triforce, 12-05)) its float shader parameters by their name's hash (empty
/// when the file's layout is not the one read here).
#[derive(Clone, Debug, PartialEq)]
pub struct BfresMaterial {
    /// The material's name.
    pub name: String,
    /// The names of its textures, in the file's order.
    pub textures: Vec<String>,
    /// ((12-05)) Its float shader parameters (one to four floats) by their name's hash.
    pub params: HashMap<u64, Vec<f32>>,
}

impl BfresMaterial {
    /// A material without shader parameters.
    pub fn new(name: impl Into<String>, textures: Vec<String>) -> BfresMaterial {
        BfresMaterial { name: name.into(), textures, params: HashMap::new() }
    }

    /// A float parameter's first value, or `fallback` when the material has none of that name (or it is not finite).
    pub fn param(&self, hash: u64, fallback: f32) -> f32 {
        match self.params.get(&hash) {
            Some(v) if !v.is_empty() && v[0].is_finite() => v[0],
            _ => fallback,
        }
    }
}

/// One shape at level of detail 0, in the model's bind pose: positions, normals, tangents (w = handedness), the first UV
/// set, its bone influences (skeleton bone indices) and triangles.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct BfresShape {
    /// The shape's name.
    pub name: String,
    /// The index of its material.
    pub material: i32,
    /// The vertex buffer's skin count (0 or 1 rigid, more smooth).
    pub skin_count: i32,
    /// Positions in model space.
    pub positions: Vec<Vector3>,
    /// Unit normals in model space.
    pub normals: Vec<Vector3>,
    /// Unit tangents in model space; w is the handedness (1 or -1).
    pub tangents: Vec<Vector4>,
    /// The first UV set (zero when the shape has none).
    pub uvs: Vec<Vector2>,
    /// The second UV set (zero when the shape has none).
    pub uvs1: Vec<Vector2>,
    /// The vertex colour (_c0), white when the shape has none.
    pub colors: Vec<Vector4>,
    /// Up to 8 influences a vertex: (bone, weight); a rigid vertex has one of weight 1.
    pub influences: Vec<Vec<(i32, f32)>>,
    /// The triangles' vertex indices.
    pub indices: Vec<i32>,
}

/// A BFRES model file's first model, read.
#[derive(Clone, Debug, Default)]
pub struct Bfres {
    bones: Vec<BfresBone>,
    materials: Vec<BfresMaterial>,
    shapes: Vec<BfresShape>,
    bind_world: Vec<Matrix4x4>,
}

impl Bfres {
    /// Reads a (decompressed) BFRES file. InvalidData for a file that is not one or has parts outside it.
    pub fn new(data: &[u8]) -> Result<Bfres> {
        let r = Reader { b: data };
        let b = data;
        if b.len() < 0x180 || &b[0..4] != b"FRES" {
            return Err(invalid_data("not a BFRES file"));
        }
        let data_start = r.u64(0x170)? as i64;
        let fmdl = r.u64(0x28)? as i64;
        r.need(fmdl, 0x70)?;
        if &b[fmdl as usize..fmdl as usize + 4] != b"FMDL" {
            return Err(invalid_data("BFRES: no model"));
        }
        let skl = r.u64(fmdl + 0x18)? as i64;
        let shapes_at = r.u64(fmdl + 0x28)? as i64;
        let mats_at = r.u64(fmdl + 0x38)? as i64;
        let n_shapes = r.u16(fmdl + 0x6a)? as i32;
        let n_mats = r.u16(fmdl + 0x6c)? as i32;
        if n_shapes > 512 || n_mats > 512 {
            return Err(invalid_data("BFRES: too many shapes or materials"));
        }

        // skeleton
        r.need(skl, 0x40)?;
        let n_bones = r.u16(skl + 0x38)? as i32;
        let n_smooth = r.u16(skl + 0x3a)? as i32;
        let n_rigid = r.u16(skl + 0x3c)? as i32;
        if n_bones > 4096 || n_smooth + n_rigid > 8192 {
            return Err(invalid_data("BFRES: too many bones"));
        }
        let bones_at = r.u64(skl + 0x10)? as i64;
        let m2b_at = r.u64(skl + 0x18)? as i64;
        let mut bones = Vec::with_capacity(n_bones as usize);
        for i in 0..n_bones as i64 {
            let o = bones_at.wrapping_add(0x58 * i);
            r.need(o, 0x58)?;
            let flags = r.u32(o + 0x2c)?;
            bones.push(BfresBone {
                name: r.str(r.u64(o)? as i64)?,
                parent: r.u16(o + 0x22)? as i16 as i32,
                scale: r.v3(o + 0x30)?,
                rotation: Vector4::new(r.f(o + 0x3c)?, r.f(o + 0x40)?, r.f(o + 0x44)?, r.f(o + 0x48)?),
                euler: flags & 0x1000 != 0,
                translation: r.v3(o + 0x4c)?,
            });
        }
        let mut bind_world: Vec<Matrix4x4> = Vec::with_capacity(bones.len());
        for (i, bone) in bones.iter().enumerate() {
            let local = Bfres::local(bone, None);
            let p = bone.parent;
            let w = if p >= 0 && (p as usize) < i { local * bind_world[p as usize] } else { local };
            bind_world.push(w);
        }
        let mut m2b = vec![0i32; (n_smooth + n_rigid) as usize];
        for (i, m) in m2b.iter_mut().enumerate() {
            *m = (r.u16(m2b_at.wrapping_add(2 * i as i64))? as i32).min(n_bones - 1);
        }

        // materials
        let mut materials = Vec::with_capacity(n_mats as usize);
        for i in 0..n_mats as i64 {
            let f = mats_at.wrapping_add(0xb0 * i);
            r.need(f, 0xb0)?;
            let tp = r.u64(f + 0x20)? as i64;
            let n = r.byte(f + 0xa3)?;
            let mut textures = Vec::with_capacity(n as usize);
            for k in 0..n as i64 {
                textures.push(r.str(r.u64(tp.wrapping_add(8 * k))? as i64)?);
            }
            materials.push(BfresMaterial { name: r.str(r.u64(f + 8)? as i64)?, textures, params: params(&r, f) });
        }

        // shapes
        let mut shapes = Vec::new();
        for i in 0..n_shapes as i64 {
            let sh = shapes_at.wrapping_add(0x60 * i);
            r.need(sh, 0x60)?;
            let vb = r.u64(sh + 0x10)? as i64;
            r.need(vb, 0x58)?;
            let n_attr = r.byte(vb + 0x4c)? as i32;
            let n_buf = r.byte(vb + 0x4d)? as i32;
            let skin = r.byte(vb + 0x54)? as i32;
            let vc = r.u32(vb + 0x50)? as i32;
            if vc > 2_000_000 || n_buf > 16 {
                return Err(invalid_data("BFRES: a shape too large"));
            }
            let mut buf_start = vec![0i64; n_buf as usize];
            let mut strides = vec![0i32; n_buf as usize];
            let mut at = data_start.wrapping_add(r.u32(vb + 0x48)? as i64);
            for (k, (start, stride)) in buf_start.iter_mut().zip(strides.iter_mut()).enumerate() {
                *start = at;
                let size = r.u32((r.u64(vb + 0x30)? as i64).wrapping_add(0x10 * k as i64))?;
                *stride = r.u32((r.u64(vb + 0x38)? as i64).wrapping_add(0x10 * k as i64))? as i32;
                at = at.wrapping_add((size.wrapping_add(7) & !7u32) as i64);
            }
            let mut attrs: HashMap<String, Vec<Vector4>> = HashMap::new();
            for k in 0..n_attr as i64 {
                let a = (r.u64(vb + 8)? as i64).wrapping_add(0x10 * k);
                let name = r.str(r.u64(a)? as i64)?;
                let fmt = r.u32(a + 8)?;
                let off = r.u16(a + 0xc)? as i64;
                let bi = r.u16(a + 0xe)? as i32;
                if bi >= n_buf {
                    continue;
                }
                let (start, stride) = (buf_start[bi as usize], strides[bi as usize] as i64);
                r.need(start, (vc as i64).wrapping_mul(stride))?;
                let mut vals = vec![Vector4::default(); count(vc)?];
                let mut ok = true;
                for (v, val) in vals.iter_mut().enumerate() {
                    match r.attr(fmt, start.wrapping_add((v as i64).wrapping_mul(stride)).wrapping_add(off))? {
                        Some(x) => *val = x,
                        None => {
                            ok = false;
                            break;
                        }
                    }
                }
                if ok {
                    attrs.insert(name, vals);
                }
            }
            let Some(p0) = attrs.get("_p0") else { continue };
            let n0 = attrs.get("_n0");
            let t0 = attrs.get("_t0");
            let u0 = attrs.get("_u0");
            let u1 = attrs.get("_u1");
            let c0 = attrs.get("_c0");
            let i0 = attrs.get("_i0");
            let i1 = attrs.get("_i1");
            let w0 = attrs.get("_w0");
            let w1 = attrs.get("_w1");
            let shape_bone = (r.u16(sh + 0x58)? as i32).min(n_bones - 1);

            let n = count(vc)?;
            let mut s = BfresShape {
                name: r.str(r.u64(sh + 8)? as i64)?,
                material: r.u16(sh + 0x52)? as i32,
                skin_count: skin,
                positions: Vec::with_capacity(n),
                normals: Vec::with_capacity(n),
                tangents: Vec::with_capacity(n),
                uvs: Vec::with_capacity(n),
                uvs1: Vec::with_capacity(n),
                colors: Vec::with_capacity(n),
                influences: Vec::with_capacity(n),
                indices: Vec::new(),
            };
            let m2b_pick = |x: f32| -> Result<i32> { Ok(m2b[clamp_int(x as i32, 0, m2b.len() as i32 - 1)? as usize]) };
            for v in 0..n {
                let mut p = Vector3::new(p0[v].x, p0[v].y, p0[v].z);
                let mut nr = n0.map_or(Vector3::UNIT_Y, |a| Vector3::new(a[v].x, a[v].y, a[v].z));
                let mut t = t0.map_or(Vector3::UNIT_X, |a| Vector3::new(a[v].x, a[v].y, a[v].z));
                let inf: Vec<(i32, f32)> = if skin <= 1 {
                    // (rigid: skin 0 on the shape's own bone, skin 1 on one matrix; both store bone-local positions)
                    let bone = match i0 {
                        Some(i0) if skin != 0 => m2b_pick(i0[v].x)?,
                        _ => shape_bone,
                    };
                    let w = bind_world.get(usize::try_from(bone).map_err(|_| out_of_range())?).ok_or_else(out_of_range)?;
                    p = Vector3::transform(p, w);
                    nr = Vector3::transform_normal(nr, w);
                    t = Vector3::transform_normal(t, w);
                    vec![(bone, 1.0)]
                } else {
                    let mut l = Vec::with_capacity(8);
                    let ia = i0.map_or([0.0; 4], |a| [a[v].x, a[v].y, a[v].z, a[v].w]);
                    let wa = w0.map_or([1.0, 0.0, 0.0, 0.0], |a| [a[v].x, a[v].y, a[v].z, a[v].w]);
                    for (&i, &w) in ia.iter().zip(&wa).take(skin.min(4) as usize) {
                        l.push((m2b_pick(i)?, w));
                    }
                    if let (true, Some(i1), Some(w1)) = (skin > 4, i1, w1) {
                        let ib = [i1[v].x, i1[v].y, i1[v].z, i1[v].w];
                        let wb = [w1[v].x, w1[v].y, w1[v].z, w1[v].w];
                        for (&i, &w) in ib.iter().zip(&wb).take((skin - 4).min(4) as usize) {
                            l.push((m2b_pick(i)?, w));
                        }
                    }
                    l
                };
                s.positions.push(p);
                s.normals.push(if nr.length_squared() > 1e-12 { Vector3::normalize(nr) } else { Vector3::UNIT_Y });
                let handed = if t0.is_some_and(|a| a[v].w < 0.0) { -1.0 } else { 1.0 };
                s.tangents.push(Vector4::from3(if t.length_squared() > 1e-12 { Vector3::normalize(t) } else { Vector3::UNIT_X }, handed));
                s.uvs.push(u0.map_or(Vector2::ZERO, |a| Vector2::new(a[v].x, a[v].y)));
                s.uvs1.push(u1.map_or(Vector2::ZERO, |a| Vector2::new(a[v].x, a[v].y)));
                s.colors.push(c0.map_or(Vector4::ONE, |a| a[v]));
                s.influences.push(inf);
            }
            // level of detail 0
            let mesh = r.u64(sh + 0x18)? as i64;
            r.need(mesh, 0x34)?;
            let face_off = r.u32(mesh + 0x20)? as i64;
            let prim = r.u32(mesh + 0x24)?;
            let ifmt = r.u32(mesh + 0x28)?;
            let index_count = r.u32(mesh + 0x2c)? as i32;
            let first = r.u32(mesh + 0x30)? as i32;
            if prim != 3 || ifmt > 2 || index_count > 12_000_000 {
                continue;
            }
            let isz: i64 = match ifmt {
                0 => 1,
                1 => 2,
                _ => 4,
            };
            let faces = data_start.wrapping_add(face_off);
            r.need(faces, (index_count as i64).wrapping_mul(isz))?;
            // (Need passed, so the whole run lies in the file: read it as one slice)
            let run = r.slice(faces, (index_count as i64 * isz) as usize)?;
            s.indices = match ifmt {
                0 => run.iter().map(|&x| keep(x as i32, first, vc)).collect(),
                1 => run.chunks_exact(2).map(|c| keep(u16::from_le_bytes([c[0], c[1]]) as i32, first, vc)).collect(),
                _ => run.chunks_exact(4).map(|c| keep(u32::from_le_bytes([c[0], c[1], c[2], c[3]]) as i32, first, vc)).collect(),
            };
            shapes.push(s);
        }
        Ok(Bfres { bones, materials, shapes, bind_world })
    }

    /// The skeleton's bones.
    pub fn bones(&self) -> &[BfresBone] {
        &self.bones
    }

    /// The materials.
    pub fn materials(&self) -> &[BfresMaterial] {
        &self.materials
    }

    /// The shapes that have positions and triangles, in the file's order.
    pub fn shapes(&self) -> &[BfresShape] {
        &self.shapes
    }

    /// Each bone's bind pose in model space (parents applied).
    pub fn bind_world(&self) -> &[Matrix4x4] {
        &self.bind_world
    }

    /// A bone's local transform (scale, then rotation, then translation; row vectors as System.Numerics has them);
    /// `rotation` replaces the bone's own when given.
    pub fn local(bone: &BfresBone, rotation: Option<Quaternion>) -> Matrix4x4 {
        let q = rotation.unwrap_or_else(|| Bfres::rotation(bone));
        Matrix4x4::create_scale(bone.scale) * Matrix4x4::create_from_quaternion(q) * Matrix4x4::create_translation(bone.translation)
    }

    /// A bone's rotation as a quaternion (Euler XYZ: X first, then Y, then Z).
    pub fn rotation(bone: &BfresBone) -> Quaternion {
        let r = bone.rotation;
        if !bone.euler {
            return Quaternion::normalize(Quaternion::new(r.x, r.y, r.z, r.w));
        }
        Quaternion::normalize(
            Quaternion::create_from_axis_angle(Vector3::UNIT_Z, r.z)
                * Quaternion::create_from_axis_angle(Vector3::UNIT_Y, r.y)
                * Quaternion::create_from_axis_angle(Vector3::UNIT_X, r.x),
        )
    }

    /// The attribute formats a file uses that this reader skips (for diagnostics): "0x" and 4 hex digits.
    pub fn format_name(fmt: u32) -> String {
        format!("0x{fmt:04x}")
    }
}

/// An index plus the mesh's first, kept when below the vertex count, else 0 (int arithmetic, as C# wraps it).
#[inline]
fn keep(value: i32, first: i32, vc: i32) -> i32 {
    let x = value.wrapping_add(first);
    if x < vc {
        x
    } else {
        0
    }
}

/// `new T[n]` for a vertex count: a negative one fails as .NET's array allocation does.
/// ((Triforce, 12-05) A material's float shader parameters (types 12-15: float to float4) by their name's hash; empty when any
/// of it lies outside the file (another layout).
fn params(r: &Reader, fmat: i64) -> HashMap<u64, Vec<f32>> {
    let read = || -> Result<HashMap<u64, Vec<f32>>> {
        let mut o = HashMap::new();
        let (info, values) = (r.u64(fmat + 0x10)? as i64, r.u64(fmat + 0x58)? as i64);
        if info <= 0 || values <= 0 {
            return Ok(o);
        }
        let assign = r.u64(info)? as i64;
        if assign <= 0 {
            return Ok(o);
        }
        let count = r.u16(assign.wrapping_add(0x4a))? as i64;
        let list = r.u64(assign.wrapping_add(0x20))? as i64;
        if count > 1024 || list <= 0 {
            return Ok(o);
        }
        for k in 0..count {
            let e = list.wrapping_add(0x18 * k);
            let hash = r.u64(e.wrapping_add(8))?;
            let (off, kind) = (r.u16(e.wrapping_add(0x10))? as i64, r.u16(e.wrapping_add(0x12))?);
            if !(12..=15).contains(&kind) {
                continue;
            }
            let mut v = vec![0f32; kind as usize - 11];
            for (c, x) in v.iter_mut().enumerate() {
                *x = r.f(values.wrapping_add(off).wrapping_add(4 * c as i64))?;
            }
            o.entry(hash).or_insert(v);
        }
        Ok(o)
    };
    // (C#: InvalidDataException clears them; every read here is bounds-checked first, so any failure is one)
    read().unwrap_or_default()
}

fn count(vc: i32) -> Result<usize> {
    usize::try_from(vc).map_err(|_| err(ErrorKind::OutOfRange, "Arithmetic operation resulted in an overflow."))
}

/// The bounds-checked reads Bfres.cs makes (Need, then a read at `(int)at`).
struct Reader<'a> {
    b: &'a [u8],
}

impl Reader<'_> {
    fn need(&self, at: i64, n: i64) -> Result<()> {
        if at < 0 || n < 0 || at.wrapping_add(n) > self.b.len() as i64 {
            return Err(invalid_data("BFRES: a part lies outside the file"));
        }
        Ok(())
    }

    /// `n` bytes at `(int)at` (a span read past the array's end fails as .NET's does).
    fn slice(&self, at: i64, n: usize) -> Result<&[u8]> {
        let i = usize::try_from(at as i32).map_err(|_| out_of_range())?;
        self.b.get(i..i.checked_add(n).ok_or_else(out_of_range)?).ok_or_else(out_of_range)
    }

    /// `b[at]`.
    fn byte(&self, at: i64) -> Result<u8> {
        usize::try_from(at).ok().and_then(|i| self.b.get(i).copied()).ok_or_else(out_of_range)
    }

    fn arr<const N: usize>(&self, at: i64) -> Result<[u8; N]> {
        self.need(at, N as i64)?;
        let s = self.slice(at, N)?;
        let mut a = [0u8; N];
        a.copy_from_slice(s);
        Ok(a)
    }

    fn u16(&self, at: i64) -> Result<u16> {
        Ok(u16::from_le_bytes(self.arr(at)?))
    }

    fn u32(&self, at: i64) -> Result<u32> {
        Ok(u32::from_le_bytes(self.arr(at)?))
    }

    fn u64(&self, at: i64) -> Result<u64> {
        Ok(u64::from_le_bytes(self.arr(at)?))
    }

    fn f(&self, at: i64) -> Result<f32> {
        Ok(f32::from_le_bytes(self.arr(at)?))
    }

    fn half(&self, at: i64) -> Result<f32> {
        Ok(half_to_float(u16::from_le_bytes(self.arr(at)?)))
    }

    fn v3(&self, at: i64) -> Result<Vector3> {
        Ok(Vector3::new(self.f(at)?, self.f(at.wrapping_add(4))?, self.f(at.wrapping_add(8))?))
    }

    /// An inline name: "" when it lies (even partly) outside the file.
    fn str(&self, at: i64) -> Result<String> {
        let len = self.b.len() as i64;
        if at <= 0 || at.wrapping_add(2) > len {
            return Ok(String::new());
        }
        let n = self.u16(at)? as i64;
        if at.wrapping_add(2).wrapping_add(n) > len {
            return Ok(String::new());
        }
        Ok(String::from_utf8_lossy(self.slice(at.wrapping_add(2), n as usize)?).into_owned())
    }

    /// One vertex attribute decoded to floats (unused components 0). None for a format this reader does not know.
    fn attr(&self, fmt: u32, o: i64) -> Result<Option<Vector4>> {
        let at = |k: i64| o.wrapping_add(k);
        let v = match fmt {
            0x1805 => Vector4::new(self.f(o)?, self.f(at(4))?, self.f(at(8))?, 0.0),
            0x1905 => Vector4::new(self.f(o)?, self.f(at(4))?, self.f(at(8))?, self.f(at(12))?),
            0x1705 => Vector4::new(self.f(o)?, self.f(at(4))?, 0.0, 0.0),
            0x1205 => {
                self.need(o, 4)?;
                Vector4::new(self.half(o)?, self.half(at(2))?, 0.0, 0.0)
            }
            0x1505 => {
                self.need(o, 8)?;
                Vector4::new(self.half(o)?, self.half(at(2))?, self.half(at(4))?, self.half(at(6))?)
            }
            0x1202 => Vector4::new(
                (self.u16(o)? as i16 as f32 / 32767.0).max(-1.0),
                (self.u16(at(2))? as i16 as f32 / 32767.0).max(-1.0),
                0.0,
                0.0,
            ),
            0x1201 => Vector4::new(self.u16(o)? as f32 / 65535.0, self.u16(at(2))? as f32 / 65535.0, 0.0, 0.0),
            0x0e02 => {
                let x = self.u32(o)?;
                let c = |c: u32| -> f32 {
                    let mut q = ((x >> (10 * c)) & 0x3ff) as i32;
                    if q >= 512 {
                        q -= 1024;
                    }
                    (q as f32 / 511.0).max(-1.0)
                };
                let mut w = ((x >> 30) & 3) as i32;
                if w >= 2 {
                    w -= 4;
                }
                Vector4::new(c(0), c(1), c(2), w as f32)
            }
            0x0201 | 0x0203 | 0x0901 | 0x0903 | 0x0b01 | 0x0b03 => {
                let n = match fmt {
                    0x0201 | 0x0203 => 1,
                    0x0901 | 0x0903 => 2,
                    _ => 4,
                };
                self.need(o, n)?;
                // (unorm formats end in 01 and divide by 255, uint ones end in 03 and keep the byte)
                let unorm = fmt & 0xff == 0x01;
                let mut c = [0f32; 4];
                for (i, c) in c.iter_mut().enumerate().take(n as usize) {
                    let b = self.byte(at(i as i64))? as f32;
                    *c = if unorm { b / 255.0 } else { b };
                }
                Vector4::new(c[0], c[1], c[2], c[3])
            }
            0x0a01 => Vector4::new(self.u16(o)? as f32 / 65535.0, 0.0, 0.0, 0.0),
            0x0a03 => Vector4::new(self.u16(o)? as f32, 0.0, 0.0, 0.0),
            0x1001 => Vector4::new(self.u16(o)? as f32 / 65535.0, self.u16(at(2))? as f32 / 65535.0, 0.0, 0.0),
            0x1003 => Vector4::new(self.u16(o)? as f32, self.u16(at(2))? as f32, 0.0, 0.0),
            0x1501 | 0x1503 => {
                let k: f32 = if fmt == 0x1501 { 1.0 / 65535.0 } else { 1.0 };
                Vector4::new(self.u16(o)? as f32 * k, self.u16(at(2))? as f32 * k, self.u16(at(4))? as f32 * k, self.u16(at(6))? as f32 * k)
            }
            _ => return Ok(None),
        };
        Ok(Some(v))
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use crate::error;

    /// A little-endian file under construction, with helpers to put things at offsets.
    pub(crate) struct Blob(pub(crate) Vec<u8>);

    impl Blob {
        pub(crate) fn new(len: usize) -> Blob {
            Blob(vec![0; len])
        }
        pub(crate) fn grow(&mut self, end: usize) {
            if self.0.len() < end {
                self.0.resize(end, 0);
            }
        }
        pub(crate) fn bytes(&mut self, at: usize, v: &[u8]) {
            self.grow(at + v.len());
            self.0[at..at + v.len()].copy_from_slice(v);
        }
        pub(crate) fn u8(&mut self, at: usize, v: u8) {
            self.bytes(at, &[v]);
        }
        pub(crate) fn u16(&mut self, at: usize, v: u16) {
            self.bytes(at, &v.to_le_bytes());
        }
        pub(crate) fn u32(&mut self, at: usize, v: u32) {
            self.bytes(at, &v.to_le_bytes());
        }
        pub(crate) fn u64(&mut self, at: usize, v: u64) {
            self.bytes(at, &v.to_le_bytes());
        }
        pub(crate) fn f(&mut self, at: usize, v: f32) {
            self.bytes(at, &v.to_le_bytes());
        }
        /// An inline name (u16 length, then UTF-8).
        pub(crate) fn name(&mut self, at: usize, s: &str) {
            self.u16(at, s.len() as u16);
            self.bytes(at + 2, s.as_bytes());
        }
    }

    /// A bone for [`make_bfres`].
    pub(crate) struct TestBone {
        pub(crate) name: &'static str,
        pub(crate) parent: i16,
        pub(crate) euler: bool,
        pub(crate) rotation: [f32; 4],
        pub(crate) translation: [f32; 3],
    }

    /// A shape for [`make_bfres`]: attributes (name, format, bytes per vertex already encoded), all in one buffer.
    pub(crate) struct TestShape {
        pub(crate) name: &'static str,
        pub(crate) bone: u16,
        pub(crate) material: u16,
        pub(crate) skin: u8,
        pub(crate) vertices: u32,
        pub(crate) attrs: Vec<(&'static str, u32, Vec<u8>)>,
        pub(crate) index_format: u32,
        pub(crate) indices: Vec<u32>,
        pub(crate) first: u32,
    }

    /// A small BFRES file as Bfres.cs reads it: one model, these bones (the matrix-to-bone list is 0..n), materials
    /// and shapes.
    pub(crate) fn make_bfres(bones: &[TestBone], materials: &[(&str, &[&str])], shapes: &[TestShape]) -> Vec<u8> {
        let mut b = Blob::new(0x180);
        b.bytes(0, b"FRES");
        let data_start = 0x8000usize;
        b.u64(0x170, data_start as u64);
        let fmdl = 0x200;
        b.u64(0x28, fmdl as u64);
        b.bytes(fmdl, b"FMDL");
        let skl = 0x300;
        let shapes_at = 0x400;
        let mats_at = 0x1000;
        b.u64(fmdl + 0x18, skl as u64);
        b.u64(fmdl + 0x28, shapes_at as u64);
        b.u64(fmdl + 0x38, mats_at as u64);
        b.u16(fmdl + 0x6a, shapes.len() as u16);
        b.u16(fmdl + 0x6c, materials.len() as u16);
        // skeleton: bones at 0x2000, matrix-to-bone at 0x1f00, names at 0x6000+
        let bones_at = 0x2000;
        let m2b_at = 0x1f00;
        let mut names = 0x6000usize;
        let mut name = |b: &mut Blob, s: &str| -> u64 {
            let at = names;
            b.name(at, s);
            names += (2 + s.len() + 7) & !7;
            at as u64
        };
        b.u64(skl + 0x10, bones_at as u64);
        b.u64(skl + 0x18, m2b_at as u64);
        b.u16(skl + 0x38, bones.len() as u16);
        b.u16(skl + 0x3a, bones.len() as u16);
        b.u16(skl + 0x3c, 0);
        for (i, bone) in bones.iter().enumerate() {
            let o = bones_at + 0x58 * i;
            let n = name(&mut b, bone.name);
            b.u64(o, n);
            b.u16(o + 0x22, bone.parent as u16);
            b.u32(o + 0x2c, if bone.euler { 0x1000 } else { 0 });
            for (k, &t) in bone.translation.iter().enumerate() {
                b.f(o + 0x30 + 4 * k, 1.0);
                b.f(o + 0x4c + 4 * k, t);
            }
            for (k, &r) in bone.rotation.iter().enumerate() {
                b.f(o + 0x3c + 4 * k, r);
            }
            b.u16(m2b_at + 2 * i, i as u16);
        }
        // materials
        let tex_ptrs = 0x5000;
        let mut tp = tex_ptrs;
        for (i, (mname, textures)) in materials.iter().enumerate() {
            let f = mats_at + 0xb0 * i;
            let n = name(&mut b, mname);
            b.u64(f + 8, n);
            b.u64(f + 0x20, tp as u64);
            b.u8(f + 0xa3, textures.len() as u8);
            for t in textures.iter() {
                let n = name(&mut b, t);
                b.u64(tp, n);
                tp += 8;
            }
        }
        // shapes: FVTX at 0x3000 + 0x100 i, attributes at 0x4000 + 0x100 i, meshes at 0x4800 + 0x40 i,
        // vertex data and indices from data_start on
        let mut data = data_start;
        for (i, s) in shapes.iter().enumerate() {
            let sh = shapes_at + 0x60 * i;
            let vb = 0x3000 + 0x100 * i;
            let attrs_at = 0x4000 + 0x100 * i;
            let mesh = 0x4800 + 0x40 * i;
            let n = name(&mut b, s.name);
            b.u64(sh + 8, n);
            b.u64(sh + 0x10, vb as u64);
            b.u64(sh + 0x18, mesh as u64);
            b.u16(sh + 0x52, s.material);
            b.u16(sh + 0x58, s.bone);
            let stride: usize = s.attrs.iter().map(|a| a.2.len() / s.vertices as usize).sum();
            b.u64(vb + 8, attrs_at as u64);
            b.u64(vb + 0x30, (vb + 0x60) as u64);
            b.u64(vb + 0x38, (vb + 0x70) as u64);
            b.u32(vb + 0x60, (stride * s.vertices as usize) as u32);
            b.u32(vb + 0x70, stride as u32);
            b.u32(vb + 0x48, (data - data_start) as u32);
            b.u8(vb + 0x4c, s.attrs.len() as u8);
            b.u8(vb + 0x4d, 1);
            b.u32(vb + 0x50, s.vertices);
            b.u8(vb + 0x54, s.skin);
            let mut off = 0usize;
            for (k, (aname, fmt, bytes)) in s.attrs.iter().enumerate() {
                let a = attrs_at + 0x10 * k;
                let n = name(&mut b, aname);
                b.u64(a, n);
                b.u32(a + 8, *fmt);
                b.u16(a + 0xc, off as u16);
                b.u16(a + 0xe, 0);
                let per = bytes.len() / s.vertices as usize;
                for v in 0..s.vertices as usize {
                    b.bytes(data + v * stride + off, &bytes[v * per..(v + 1) * per]);
                }
                off += per;
            }
            data += (stride * s.vertices as usize + 7) & !7;
            b.u32(mesh + 0x20, (data - data_start) as u32);
            b.u32(mesh + 0x24, 3);
            b.u32(mesh + 0x28, s.index_format);
            b.u32(mesh + 0x2c, s.indices.len() as u32);
            b.u32(mesh + 0x30, s.first);
            for &x in &s.indices {
                match s.index_format {
                    0 => b.u8(data, x as u8),
                    1 => b.u16(data, x as u16),
                    _ => b.u32(data, x),
                }
                data += [1, 2, 4][s.index_format as usize];
            }
            data = (data + 7) & !7;
        }
        b.grow(data + 8);
        b.0
    }

    pub(crate) fn floats(v: &[f32]) -> Vec<u8> {
        v.iter().flat_map(|f| f.to_le_bytes()).collect()
    }

    fn close(a: Vector3, b: Vector3) -> bool {
        (a.x - b.x).abs() < 1e-5 && (a.y - b.y).abs() < 1e-5 && (a.z - b.z).abs() < 1e-5
    }

    /// ((12-05)) A material's shader parameters added to a file [`make_bfres`] made: (name hash, type, values), the shader info,
    /// its assign, the parameter list and the values at the end of the file.
    pub(crate) fn with_params(file: Vec<u8>, material: usize, params: &[(u64, u16, &[f32])]) -> Vec<u8> {
        let mut b = Blob(file);
        let info = (b.0.len() + 15) & !15;
        let assign = info + 0x10;
        let list = assign + 0x50;
        let values = list + 0x18 * params.len();
        b.u64(info, assign as u64);
        b.u64(assign + 0x20, list as u64);
        b.u16(assign + 0x4a, params.len() as u16);
        let mut off = 0usize;
        for (k, (hash, kind, v)) in params.iter().enumerate() {
            let e = list + 0x18 * k;
            b.u64(e + 8, *hash);
            b.u16(e + 0x10, off as u16);
            b.u16(e + 0x12, *kind);
            for (c, x) in v.iter().enumerate() {
                b.f(values + off + 4 * c, *x);
            }
            off += 4 * v.len().max(1);
        }
        b.grow(values + off);
        let f = 0x1000 + 0xb0 * material;
        b.u64(f + 0x10, info as u64);
        b.u64(f + 0x58, values as u64);
        b.0
    }

    #[test]
    fn shader_parameters() {
        let file = make_bfres(&two_bones(), &[("Mt_Eye_Inner", &["Iris_Alb"]), ("Mt_Plain", &[])], &[]);
        let nan = [f32::NAN];
        let file = with_params(
            file,
            0,
            &[(0x3851331d68fbd697, 12, &[1.92]), (7, 15, &[1.0, 2.0, 3.0, 4.0]), (8, 11, &[5.0]), (7, 12, &[9.0]), (9, 12, &nan)],
        );
        let m = Bfres::new(&file).unwrap();
        let eye = &m.materials()[0];
        assert_eq!(eye.param(0x3851331d68fbd697, 1.0), 1.92, "the iris size");
        assert_eq!(eye.params[&7], vec![1.0, 2.0, 3.0, 4.0], "a float4, the first of its name kept");
        assert!(!eye.params.contains_key(&8), "a type that is not a float is left out");
        assert_eq!(eye.param(9, 1.0), 1.0, "a value that is not finite: the fallback");
        assert_eq!(eye.param(10, 0.5), 0.5, "none of that name: the fallback");
        assert!(m.materials()[1].params.is_empty(), "a material without shader info");
        // (a list that lies outside the file: none, the material still read)
        let mut bad = file.clone();
        let info = u64::from_le_bytes(bad[0x1010..0x1018].try_into().unwrap()) as usize;
        let assign = info + 0x10;
        bad[assign + 0x20..assign + 0x28].copy_from_slice(&(file.len() as u64 - 8).to_le_bytes());
        let m = Bfres::new(&bad).unwrap();
        assert!(m.materials()[0].params.is_empty() && m.materials()[0].textures == ["Iris_Alb"]);
    }

    pub(crate) fn two_bones() -> Vec<TestBone> {
        vec![
            TestBone { name: "Root", parent: -1, euler: false, rotation: [0.0, 0.0, 0.0, 1.0], translation: [0.0, 1.0, 0.0] },
            TestBone {
                name: "Arm",
                parent: 0,
                euler: true,
                rotation: [0.0, 0.0, std::f32::consts::FRAC_PI_2, 0.0],
                translation: [1.0, 0.0, 0.0],
            },
        ]
    }

    #[test]
    fn reads_bones_materials_and_shapes() {
        let half = |f: f32| -> [u8; 2] {
            // (exact halves for the values used: 0.5, 0.25, 1)
            let bits: u16 = if f == 0.5 {
                0x3800
            } else if f == 0.25 {
                0x3400
            } else {
                0x3c00
            };
            bits.to_le_bytes()
        };
        let rigid = TestShape {
            name: "Body",
            bone: 1,
            material: 0,
            skin: 0,
            vertices: 3,
            attrs: vec![
                ("_p0", 0x1805, floats(&[0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0])),
                // normals (0x0e02): x = 511 (1.0), y = 0, z = 0, w = 0
                ("_n0", 0x0e02, [511u32, 511, 511].iter().flat_map(|x| x.to_le_bytes()).collect()),
                ("_u0", 0x1205, [0.5f32, 0.25, 1.0, 0.5, 0.25, 1.0].iter().flat_map(|&f| half(f)).collect()),
                ("_zz", 0x9999, vec![0u8; 12]),
            ],
            index_format: 1,
            indices: vec![0, 1, 2, 7],
            first: 0,
        };
        let smooth = TestShape {
            name: "Skin",
            bone: 0,
            material: 1,
            skin: 2,
            vertices: 2,
            attrs: vec![
                ("_p0", 0x1805, floats(&[5.0, 6.0, 7.0, 8.0, 9.0, 10.0])),
                ("_i0", 0x0b03, vec![0, 1, 0, 0, 1, 9, 0, 0]),
                ("_w0", 0x0b01, vec![255, 0, 0, 0, 128, 127, 0, 0]),
            ],
            index_format: 0,
            indices: vec![0, 1, 0],
            first: 1,
        };
        let no_positions = TestShape {
            name: "Ghost",
            bone: 0,
            material: 0,
            skin: 0,
            vertices: 1,
            attrs: vec![("_n0", 0x1805, floats(&[0.0, 1.0, 0.0]))],
            index_format: 2,
            indices: vec![0, 0, 0],
            first: 0,
        };
        let file = make_bfres(&two_bones(), &[("Mat", &["Alb", "Nrm"]), ("Mat2", &[])], &[rigid, smooth, no_positions]);
        let m = Bfres::new(&file).unwrap();

        assert_eq!(m.bones().len(), 2);
        assert_eq!(m.bones()[1].name, "Arm");
        assert_eq!(m.bones()[1].parent, 0);
        assert!(m.bones()[1].euler);
        assert_eq!(m.materials()[0], BfresMaterial::new("Mat", vec!["Alb".into(), "Nrm".into()]));
        assert!(m.materials()[1].textures.is_empty());
        // the arm's bind pose: turned a quarter about Z, then moved by (1, 0, 0) and the root's (0, 1, 0)
        let w = m.bind_world()[1];
        assert!(close(w.translation(), Vector3::new(1.0, 1.0, 0.0)), "{:?}", w.translation());

        assert_eq!(m.shapes().len(), 2, "the shape without positions is left out");
        let s = &m.shapes()[0];
        assert_eq!((s.name.as_str(), s.material, s.skin_count), ("Body", 0, 0));
        assert!(close(s.positions[0], Vector3::new(1.0, 1.0, 0.0)));
        assert!(close(s.positions[1], Vector3::new(1.0, 2.0, 0.0)), "x turns to y: {:?}", s.positions[1]);
        assert!(close(s.positions[2], Vector3::new(0.0, 1.0, 0.0)));
        assert!(close(s.normals[0], Vector3::new(0.0, 1.0, 0.0)), "the normal turns too: {:?}", s.normals[0]);
        assert!(close(Vector3::new(s.tangents[0].x, s.tangents[0].y, s.tangents[0].z), Vector3::new(0.0, 1.0, 0.0)));
        assert_eq!(s.tangents[0].w, 1.0);
        assert_eq!(s.uvs[0], Vector2::new(0.5, 0.25));
        assert_eq!(s.uvs[1], Vector2::new(1.0, 0.5));
        assert_eq!(s.uvs1[0], Vector2::ZERO);
        assert_eq!(s.colors[2], Vector4::ONE);
        assert_eq!(s.influences[1], vec![(1, 1.0)]);
        assert_eq!(s.indices, vec![0, 1, 2, 0], "an index past the vertices becomes 0");

        let k = &m.shapes()[1];
        assert_eq!(k.positions[1], Vector3::new(8.0, 9.0, 10.0), "smooth vertices are in model space already");
        assert_eq!(k.influences[0], vec![(0, 1.0), (1, 0.0)]);
        assert_eq!(k.influences[1], vec![(1, 128.0 / 255.0), (1, 127.0 / 255.0)], "matrix 9 clamps to the last");
        assert_eq!(k.indices, vec![1, 0, 1], "first is added; 2 is past the vertices");
    }

    #[test]
    fn rotations_and_formats() {
        let b = BfresBone {
            name: String::new(),
            parent: -1,
            scale: Vector3::new(2.0, 2.0, 2.0),
            rotation: Vector4::new(0.0, 0.0, 0.0, 2.0),
            euler: false,
            translation: Vector3::new(0.0, 0.0, 3.0),
        };
        assert_eq!(Bfres::rotation(&b), Quaternion::new(0.0, 0.0, 0.0, 1.0), "a quaternion is normalized");
        let p = Vector3::transform(Vector3::new(1.0, 0.0, 0.0), &Bfres::local(&b, None));
        assert!(close(p, Vector3::new(2.0, 0.0, 3.0)), "scaled, then moved: {p:?}");
        let q = Quaternion::create_from_axis_angle(Vector3::UNIT_Y, std::f32::consts::PI);
        let p = Vector3::transform(Vector3::new(1.0, 0.0, 0.0), &Bfres::local(&b, Some(q)));
        assert!(close(p, Vector3::new(-2.0, 0.0, 3.0)), "the given rotation replaces the bone's: {p:?}");
        assert_eq!(Bfres::format_name(0x1805), "0x1805");
        assert_eq!(Bfres::format_name(0xe02), "0x0e02");
        assert_eq!(Bfres::format_name(0x123456), "0x123456");
    }

    #[test]
    fn refusals() {
        let msg = |d: &[u8]| Bfres::new(d).unwrap_err().to_string();
        assert_eq!(msg(&[0u8; 0x100]), "not a BFRES file");
        let mut d = vec![0u8; 0x200];
        d[0..4].copy_from_slice(b"FRES");
        assert_eq!(msg(&d), "BFRES: no model", "the model at 0 is the header itself");
        d[0x28..0x30].copy_from_slice(&0x1000u64.to_le_bytes());
        assert_eq!(msg(&d), "BFRES: a part lies outside the file");
        d[0x28..0x30].copy_from_slice(&u64::MAX.to_le_bytes());
        let e = Bfres::new(&d).unwrap_err();
        assert!(error::is(&e, ErrorKind::InvalidData));

        // too many shapes, too many bones, a shape too large
        let file = make_bfres(&two_bones(), &[], &[]);
        let mut f = file.clone();
        f[0x200 + 0x6a..0x200 + 0x6c].copy_from_slice(&513u16.to_le_bytes());
        assert_eq!(msg(&f), "BFRES: too many shapes or materials");
        let mut f = file.clone();
        f[0x300 + 0x38..0x300 + 0x3a].copy_from_slice(&4097u16.to_le_bytes());
        assert_eq!(msg(&f), "BFRES: too many bones");
        let big = TestShape {
            name: "Big",
            bone: 0,
            material: 0,
            skin: 0,
            vertices: 1,
            attrs: vec![("_p0", 0x1805, floats(&[0.0, 0.0, 0.0]))],
            index_format: 0,
            indices: vec![0, 0, 0],
            first: 0,
        };
        let mut f = make_bfres(&two_bones(), &[], &[big]);
        f[0x3000 + 0x50..0x3000 + 0x54].copy_from_slice(&2_000_001u32.to_le_bytes());
        assert_eq!(msg(&f), "BFRES: a shape too large");
        // a skin-1 vertex with no matrices at all: Math.Clamp(x, 0, -1)
        let lone = TestShape {
            name: "Lone",
            bone: 0,
            material: 0,
            skin: 1,
            vertices: 1,
            attrs: vec![("_p0", 0x1805, floats(&[0.0, 0.0, 0.0])), ("_i0", 0x0203, vec![0])],
            index_format: 0,
            indices: vec![0, 0, 0],
            first: 0,
        };
        let mut f = make_bfres(&two_bones(), &[], &[lone]);
        f[0x300 + 0x3a..0x300 + 0x3c].copy_from_slice(&0u16.to_le_bytes());
        let e = Bfres::new(&f).unwrap_err();
        assert_eq!(e.to_string(), "'0' cannot be greater than -1.");
        assert!(error::is(&e, ErrorKind::Argument));
    }
}
