//! Port of launcher/Core/GameFiles/Fska.cs.
//!
//! (Triforce, 11-29) FSKA, a skeletal animation inside a BFRES v10 animation file
//! (romfs/Model/*_Animation.anim.bfres.zs), read far enough to pose a model at one frame: each bone track's base values
//! (frame 0) and its curves sampled at the frame. Layout as the lab's offline renders read it (export.py anim_base, 11-17),
//! little-endian:
//!
//! ```text
//!   FSKA     0x04 flags (0x1000: rotations are Euler XYZ), 0x08 name, 0x28 bone tracks (0x38 each), 0x4c track count
//!   track    0x00 bone name, 0x08 curves (0x30 each), 0x10 base data, 0x28 flags (0x08 scale, 0x10 rotation, 0x20 translation
//!            in the base data), 0x2e curve count
//!   base     scale (3 f32), rotation (4 f32: Euler XYZ and a pad, or a quaternion), translation (3 f32), each when flagged
//!   curve    0x00 frames, 0x08 keys, 0x10 flags (bits 0-1 frame type: 0 f32, 1 s16/32, 2 u8; bits 2-3 key type: 0 f32,
//!            1 u16, 2 u8), 0x12 key count, 0x14 target offset (0x04.. scale, 0x10.. translation, 0x20.. rotation),
//!            0x18 start, 0x1c end, 0x24 scale, 0x28 offset (a key is offset + value * scale); keys are sampled with a
//!            Catmull-Rom spline through them
//! ```

use std::collections::HashMap;

use anyhow::Result;

use crate::dotnet_math::clamp_float;
use crate::error::out_of_range;
use crate::numerics::{Vector3, Vector4};

/// One bone's pose in an animation: each part the track has (None: the bone keeps its own), and whether the rotation is
/// Euler XYZ (else a quaternion x, y, z, w).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct FskaPose {
    /// The scale, when the track has one.
    pub scale: Option<Vector3>,
    /// The rotation (Euler XYZ radians and a pad, or a quaternion), when the track has one.
    pub rotation: Option<Vector4>,
    /// The translation, when the track has one.
    pub translation: Option<Vector3>,
    /// Whether `rotation` is Euler XYZ.
    pub euler: bool,
}

/// The bytes of an animation file, read as Fska.cs reads them: a value outside the file reads as 0 (an offset as -1, a
/// name as ""); a byte read at a negative offset fails as C#'s array index does.
struct Reader<'a> {
    a: &'a [u8],
}

impl Reader<'_> {
    fn fits(&self, o: i64, n: i64) -> Option<usize> {
        (o >= 0 && o.wrapping_add(n) <= self.a.len() as i64).then_some(o as usize)
    }

    fn u16(&self, o: i64) -> u16 {
        self.fits(o, 2).map_or(0, |i| u16::from_le_bytes([self.a[i], self.a[i + 1]]))
    }

    fn u32(&self, o: i64) -> u32 {
        self.fits(o, 4).map_or(0, |i| u32::from_le_bytes(self.a[i..i + 4].try_into().unwrap()))
    }

    fn u64(&self, o: i64) -> i64 {
        self.fits(o, 8).map_or(-1, |i| u64::from_le_bytes(self.a[i..i + 8].try_into().unwrap()) as i64)
    }

    fn f(&self, o: i64) -> f32 {
        self.fits(o, 4).map_or(0.0, |i| f32::from_le_bytes(self.a[i..i + 4].try_into().unwrap()))
    }

    /// `o < a.Length ? a[o] : 0`: a negative offset is an index outside the array.
    fn byte_or_0(&self, o: i64) -> Result<u8> {
        if o >= self.a.len() as i64 {
            return Ok(0);
        }
        usize::try_from(o).map(|i| self.a[i]).map_err(|_| out_of_range())
    }

    fn s(&self, o: i64) -> String {
        let len = self.a.len() as i64;
        if o <= 0 || o.wrapping_add(2) > len {
            return String::new();
        }
        let n = self.u16(o) as i64;
        if o + 2 + n <= len {
            String::from_utf8_lossy(&self.a[o as usize + 2..(o + 2 + n) as usize]).into_owned()
        } else {
            String::new()
        }
    }
}

/// Where `needle` first occurs in `hay` at or after `from`.
fn index_of(hay: &[u8], needle: &[u8; 4], from: usize) -> Option<usize> {
    hay.get(from..)?.windows(4).position(|w| w == needle).map(|p| p + from)
}

/// The bone poses of animation `name` in this file at `frame` (None when the file has no such animation).
pub fn pose(a: &[u8], name: &str, frame: f32) -> Result<Option<HashMap<String, FskaPose>>> {
    let r = Reader { a };
    let magic = b"FSKA";
    let mut at = index_of(a, magic, 0);
    while let Some(f) = at {
        let fo = f as i64;
        if r.s(r.u64(fo + 8)) == name {
            let euler = r.u32(fo + 4) & 0x1000 != 0;
            let tracks = r.u64(fo + 0x28);
            let n = r.u16(fo + 0x4c) as i64;
            let mut poses = HashMap::new();
            for i in 0..n.min(4096) {
                let o = tracks.wrapping_add(0x38 * i);
                let bone = r.s(r.u64(o));
                let mut k = r.u64(o.wrapping_add(0x10));
                let fl = r.u32(o.wrapping_add(0x28));
                let mut sc: Option<[f32; 3]> = None;
                let mut rot: Option<[f32; 4]> = None;
                let mut tr: Option<[f32; 3]> = None;
                if fl & 0x08 != 0 {
                    sc = Some([r.f(k), r.f(k.wrapping_add(4)), r.f(k.wrapping_add(8))]);
                    k = k.wrapping_add(12);
                }
                if fl & 0x10 != 0 {
                    rot = Some([r.f(k), r.f(k.wrapping_add(4)), r.f(k.wrapping_add(8)), r.f(k.wrapping_add(12))]);
                    k = k.wrapping_add(16);
                }
                // (a file may mix them: an Euler track keeps 1 in its fourth value, a quaternion track does not unless it is
                // the identity, which reads the same either way)
                let track_euler = match rot {
                    None => euler,
                    Some(q) => euler || (q[3] - 1.0).abs() < 1e-6,
                };
                if fl & 0x20 != 0 {
                    tr = Some([r.f(k), r.f(k.wrapping_add(4)), r.f(k.wrapping_add(8))]);
                }
                let nc = r.byte_or_0(o.wrapping_add(0x2e))? as i64;
                let cv = r.u64(o.wrapping_add(8));
                for c in 0..nc {
                    let co = cv.wrapping_add(0x30 * c);
                    let frames = r.u64(co);
                    let keys = r.u64(co.wrapping_add(8));
                    let cfl = r.u16(co.wrapping_add(0x10)) as i32;
                    let nk = r.u16(co.wrapping_add(0x12)) as usize;
                    let target = r.u32(co.wrapping_add(0x14));
                    let scale = r.f(co.wrapping_add(0x24));
                    let offset = r.f(co.wrapping_add(0x28));
                    if nk == 0 || nk > 100_000 {
                        continue;
                    }
                    let ft = cfl & 3;
                    let kt = (cfl >> 2) & 3;
                    let mut fr = vec![0f32; nk];
                    let mut val = vec![0f32; nk];
                    let kp = keys.wrapping_add(8);
                    for j in 0..nk {
                        let jj = j as i64;
                        fr[j] = match ft {
                            2 => r.byte_or_0(frames.wrapping_add(jj))? as f32,
                            1 => r.u16(frames.wrapping_add(2 * jj)) as i16 as f32 / 32.0,
                            _ => r.f(frames.wrapping_add(4 * jj)),
                        };
                        val[j] = match kt {
                            2 => offset + r.byte_or_0(kp.wrapping_add(2 * jj))? as f32 * scale,
                            1 => offset + r.u16(kp.wrapping_add(4 * jj)) as f32 * scale,
                            _ => r.f(kp.wrapping_add(8 * jj)),
                        };
                    }
                    let v = sample(&fr, &val, frame)?;
                    if let (true, Some(s)) = ((0x04..=0x0c).contains(&target), sc.as_mut()) {
                        s[((target - 0x04) / 4) as usize] = v;
                    } else if let (true, Some(t)) = ((0x10..=0x18).contains(&target), tr.as_mut()) {
                        t[((target - 0x10) / 4) as usize] = v;
                    } else if let (true, Some(q)) = ((0x20..=0x2c).contains(&target), rot.as_mut()) {
                        q[((target - 0x20) / 4) as usize] = v;
                    }
                }
                poses.insert(
                    bone,
                    FskaPose {
                        scale: sc.map(|s| Vector3::new(s[0], s[1], s[2])),
                        rotation: rot.map(|q| Vector4::new(q[0], q[1], q[2], q[3])),
                        translation: tr.map(|t| Vector3::new(t[0], t[1], t[2])),
                        euler: track_euler,
                    },
                );
            }
            return Ok(Some(poses));
        }
        at = index_of(a, magic, f + 4);
    }
    Ok(None)
}

/// A Catmull-Rom spline through the keys, at frame t (held at the ends).
fn sample(fr: &[f32], v: &[f32], t: f32) -> Result<f32> {
    let n = fr.len();
    if n == 1 {
        return Ok(v[0]);
    }
    let t = clamp_float(t, fr[0], fr[n - 1])?;
    let mut i = 0;
    while i < n - 2 && fr[i + 1] < t {
        i += 1;
    }
    let (f0, f1) = (fr[i], fr[i + 1]);
    let u = if f1 == f0 { 0.0 } else { (t - f0) / (f1 - f0) };
    let p0 = if i > 0 { v[i - 1] } else { v[i] };
    let p1 = v[i];
    let p2 = v[i + 1];
    let p3 = if i + 2 < n { v[i + 2] } else { v[i + 1] };
    Ok(0.5 * (2.0 * p1 + (-p0 + p2) * u + (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * u * u + (-p0 + 3.0 * p1 - 3.0 * p2 + p3) * u * u * u))
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use crate::bfres::tests::Blob;

    /// A curve for [`make_fska`]: frame type, key type, target, (frames, keys) already encoded, key count, scale, offset.
    pub(crate) struct TestCurve {
        pub(crate) flags: u16,
        pub(crate) target: u32,
        pub(crate) count: u16,
        pub(crate) frames: Vec<u8>,
        pub(crate) keys: Vec<u8>,
        pub(crate) scale: f32,
        pub(crate) offset: f32,
    }

    /// A bone track for [`make_fska`]: its base values (each when given) and curves.
    pub(crate) struct TestTrack {
        pub(crate) bone: &'static str,
        pub(crate) scale: Option<[f32; 3]>,
        pub(crate) rotation: Option<[f32; 4]>,
        pub(crate) translation: Option<[f32; 3]>,
        pub(crate) curves: Vec<TestCurve>,
    }

    /// An animation file holding these FSKA sections (name, Euler flag, tracks), after a little of something else.
    pub(crate) fn make_fska(anims: &[(&str, bool, Vec<TestTrack>)]) -> Vec<u8> {
        let mut b = Blob::new(0x40);
        b.bytes(0, b"FRES (an animation file)");
        let mut free = 0x100 + 0x60 * anims.len();
        let mut alloc = |n: usize| {
            let at = free;
            free += (n + 15) & !15;
            at
        };
        for (ai, (name, euler, tracks)) in anims.iter().enumerate() {
            let f = 0x100 + 0x60 * ai;
            b.bytes(f, b"FSKA");
            b.u32(f + 4, if *euler { 0x1000 } else { 0 });
            let n = alloc(2 + name.len());
            b.name(n, name);
            b.u64(f + 8, n as u64);
            let ta = alloc(0x38 * tracks.len());
            b.u64(f + 0x28, ta as u64);
            b.u16(f + 0x4c, tracks.len() as u16);
            for (ti, t) in tracks.iter().enumerate() {
                let o = ta + 0x38 * ti;
                let n = alloc(2 + t.bone.len());
                b.name(n, t.bone);
                b.u64(o, n as u64);
                let mut base = Vec::new();
                let mut fl = 0u32;
                if let Some(s) = t.scale {
                    fl |= 0x08;
                    base.extend(s);
                }
                if let Some(q) = t.rotation {
                    fl |= 0x10;
                    base.extend(q);
                }
                if let Some(p) = t.translation {
                    fl |= 0x20;
                    base.extend(p);
                }
                let k = alloc(4 * base.len().max(1));
                for (i, v) in base.iter().enumerate() {
                    b.f(k + 4 * i, *v);
                }
                b.u64(o + 0x10, k as u64);
                b.u32(o + 0x28, fl);
                b.u8(o + 0x2e, t.curves.len() as u8);
                let cv = alloc(0x30 * t.curves.len().max(1));
                b.u64(o + 8, cv as u64);
                for (ci, c) in t.curves.iter().enumerate() {
                    let co = cv + 0x30 * ci;
                    let fa = alloc(c.frames.len().max(1));
                    b.bytes(fa, &c.frames);
                    let ka = alloc(8 + c.keys.len().max(1));
                    b.bytes(ka + 8, &c.keys);
                    b.u64(co, fa as u64);
                    b.u64(co + 8, ka as u64);
                    b.u16(co + 0x10, c.flags);
                    b.u16(co + 0x12, c.count);
                    b.u32(co + 0x14, c.target);
                    b.f(co + 0x24, c.scale);
                    b.f(co + 0x28, c.offset);
                }
            }
        }
        b.u8(free, 0);
        b.0
    }

    pub(crate) fn f32s(v: &[f32]) -> Vec<u8> {
        v.iter().flat_map(|f| f.to_le_bytes()).collect()
    }

    /// Keys of type 0 (f32): 8 bytes a key, the value first.
    pub(crate) fn f32_keys(v: &[f32]) -> Vec<u8> {
        v.iter().flat_map(|f| f.to_le_bytes().into_iter().chain([0; 4])).collect()
    }

    #[test]
    fn poses_at_a_frame() {
        let root = TestTrack {
            bone: "Root",
            scale: Some([1.0, 1.0, 1.0]),
            rotation: Some([0.0, 0.0, 0.0, 1.0]),
            translation: Some([0.0, 0.0, 0.0]),
            curves: vec![TestCurve {
                flags: 0,
                target: 0x14,
                count: 4,
                frames: f32s(&[0.0, 10.0, 20.0, 30.0]),
                keys: f32_keys(&[0.0, 10.0, 20.0, 30.0]),
                scale: 1.0,
                offset: 0.0,
            }],
        };
        let arm = TestTrack {
            bone: "Arm",
            scale: None,
            rotation: Some([0.0, 0.0, 0.5, 0.5]),
            translation: None,
            curves: vec![
                // s16 frames (/32), u16 keys: offset + value * scale
                TestCurve { flags: 1 | (1 << 2), target: 0x20, count: 1, frames: 32i16.to_le_bytes().to_vec(), keys: [4u8, 0, 0, 0].to_vec(), scale: 0.5, offset: 1.0 },
                // u8 frames, u8 keys (2 bytes a key)
                TestCurve { flags: 2 | (2 << 2), target: 0x28, count: 2, frames: vec![0, 4], keys: vec![2, 0, 6, 0], scale: 1.0, offset: 0.0 },
                // a scale curve on a track without scale: left out
                TestCurve { flags: 0, target: 0x04, count: 1, frames: f32s(&[0.0]), keys: f32_keys(&[9.0]), scale: 1.0, offset: 0.0 },
            ],
        };
        let file = make_fska(&[("Idle", false, vec![]), ("Wait", false, vec![root, arm])]);
        assert!(pose(&file, "Walk", 0.0).unwrap().is_none());
        assert!(pose(&file, "Idle", 0.0).unwrap().unwrap().is_empty());

        let at15 = pose(&file, "Wait", 15.0).unwrap().unwrap();
        let r = at15["Root"];
        assert_eq!(r.translation, Some(Vector3::new(0.0, 15.0, 0.0)), "a straight line through the keys");
        assert_eq!(r.scale, Some(Vector3::new(1.0, 1.0, 1.0)));
        assert!(r.euler, "an identity rotation reads as Euler too");
        let a = at15["Arm"];
        assert!(!a.euler);
        assert_eq!(a.scale, None);
        assert_eq!(a.rotation, Some(Vector4::new(3.0, 0.0, 6.0, 0.5)), "1 + 4 * 0.5; the u8 keys' last (frame 15 held at 4)");
        let at0 = pose(&file, "Wait", 0.0).unwrap().unwrap();
        assert_eq!(at0["Root"].translation.unwrap().y, 0.0);
        assert_eq!(at0["Arm"].rotation.unwrap().z, 2.0);
        assert_eq!(pose(&file, "Wait", 99.0).unwrap().unwrap()["Root"].translation.unwrap().y, 30.0, "held at the end");
    }

    #[test]
    fn samples_and_refusals() {
        assert_eq!(sample(&[3.0], &[7.0], 100.0).unwrap(), 7.0);
        // (Catmull-Rom through 0, 0, 1, 1 at the middle segment's half: 0.5)
        assert_eq!(sample(&[0.0, 1.0, 2.0, 3.0], &[0.0, 0.0, 1.0, 1.0], 1.5).unwrap(), 0.5);
        assert_eq!(sample(&[0.0, 0.0], &[1.0, 2.0], 0.0).unwrap(), 1.0, "two keys on one frame");
        let e = sample(&[10.0, 0.0], &[1.0, 2.0], 5.0).unwrap_err();
        assert_eq!(e.to_string(), "'10' cannot be greater than 0.");

        // a curve whose frames lie at a negative offset (u8 frames read by index)
        let bad = TestTrack {
            bone: "B",
            scale: None,
            rotation: None,
            translation: Some([0.0; 3]),
            curves: vec![TestCurve { flags: 2, target: 0x10, count: 1, frames: vec![0], keys: f32_keys(&[1.0]), scale: 1.0, offset: 0.0 }],
        };
        let mut file = make_fska(&[("Wait", false, vec![bad])]);
        let f = index_of(&file, b"FSKA", 0).unwrap();
        let tracks = u64::from_le_bytes(file[f + 0x28..f + 0x30].try_into().unwrap()) as usize;
        let cv = u64::from_le_bytes(file[tracks + 8..tracks + 16].try_into().unwrap()) as usize;
        file[cv..cv + 8].copy_from_slice(&(-5i64).to_le_bytes());
        assert!(crate::error::is(&pose(&file, "Wait", 0.0).unwrap_err(), crate::ErrorKind::OutOfRange));
        // the same at an offset past the file: the frame reads as 0, the key is still read
        file[cv..cv + 8].copy_from_slice(&(1u64 << 40).to_le_bytes());
        assert_eq!(pose(&file, "Wait", 0.0).unwrap().unwrap()["B"].translation, Some(Vector3::new(1.0, 0.0, 0.0)));
    }
}
