//! The parts of `System.Numerics` the C# model code uses (Bfres, Fska, LinkScene): vectors, a 4x4 matrix with row vectors
//! (a point times the matrix, `a * b` applies `a` first) and quaternions, with .NET's formulas. (Not a C# file: .NET's
//! library, written out with the same arithmetic; .NET may use SIMD for some of it, so the last bit of a float can differ.)

use std::ops::{Add, AddAssign, Div, DivAssign, Mul, Neg, Sub};

/// `System.Numerics.Vector2`.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Vector2 {
    /// X.
    pub x: f32,
    /// Y.
    pub y: f32,
}

impl Vector2 {
    /// (0, 0).
    pub const ZERO: Vector2 = Vector2 { x: 0.0, y: 0.0 };

    /// A vector of these components.
    pub const fn new(x: f32, y: f32) -> Self {
        Vector2 { x, y }
    }
}

/// `System.Numerics.Vector3`.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Vector3 {
    /// X.
    pub x: f32,
    /// Y.
    pub y: f32,
    /// Z.
    pub z: f32,
}

impl Vector3 {
    /// (0, 0, 0).
    pub const ZERO: Vector3 = Vector3 { x: 0.0, y: 0.0, z: 0.0 };
    /// (1, 0, 0).
    pub const UNIT_X: Vector3 = Vector3 { x: 1.0, y: 0.0, z: 0.0 };
    /// (0, 1, 0).
    pub const UNIT_Y: Vector3 = Vector3 { x: 0.0, y: 1.0, z: 0.0 };
    /// (0, 0, 1).
    pub const UNIT_Z: Vector3 = Vector3 { x: 0.0, y: 0.0, z: 1.0 };

    /// A vector of these components.
    pub const fn new(x: f32, y: f32, z: f32) -> Self {
        Vector3 { x, y, z }
    }

    /// Every component `v` (`new Vector3(v)`).
    pub const fn splat(v: f32) -> Self {
        Vector3 { x: v, y: v, z: v }
    }

    /// The dot product.
    pub fn dot(a: Vector3, b: Vector3) -> f32 {
        a.x * b.x + a.y * b.y + a.z * b.z
    }

    /// The squared length.
    pub fn length_squared(self) -> f32 {
        Vector3::dot(self, self)
    }

    /// The length.
    pub fn length(self) -> f32 {
        self.length_squared().sqrt()
    }

    /// The vector divided by its length.
    pub fn normalize(v: Vector3) -> Vector3 {
        v / v.length()
    }

    /// A point through a matrix (translation applied).
    pub fn transform(p: Vector3, m: &Matrix4x4) -> Vector3 {
        Vector3 {
            x: p.x * m.m11 + p.y * m.m21 + p.z * m.m31 + m.m41,
            y: p.x * m.m12 + p.y * m.m22 + p.z * m.m32 + m.m42,
            z: p.x * m.m13 + p.y * m.m23 + p.z * m.m33 + m.m43,
        }
    }

    /// A direction through a matrix (no translation).
    pub fn transform_normal(n: Vector3, m: &Matrix4x4) -> Vector3 {
        Vector3 {
            x: n.x * m.m11 + n.y * m.m21 + n.z * m.m31,
            y: n.x * m.m12 + n.y * m.m22 + n.z * m.m32,
            z: n.x * m.m13 + n.y * m.m23 + n.z * m.m33,
        }
    }

    /// The smaller of each component.
    pub fn min(a: Vector3, b: Vector3) -> Vector3 {
        Vector3::new(if a.x < b.x { a.x } else { b.x }, if a.y < b.y { a.y } else { b.y }, if a.z < b.z { a.z } else { b.z })
    }

    /// The larger of each component.
    pub fn max(a: Vector3, b: Vector3) -> Vector3 {
        Vector3::new(if a.x > b.x { a.x } else { b.x }, if a.y > b.y { a.y } else { b.y }, if a.z > b.z { a.z } else { b.z })
    }
}

impl Add for Vector3 {
    type Output = Vector3;
    fn add(self, o: Vector3) -> Vector3 {
        Vector3::new(self.x + o.x, self.y + o.y, self.z + o.z)
    }
}

impl AddAssign for Vector3 {
    fn add_assign(&mut self, o: Vector3) {
        *self = *self + o;
    }
}

impl Sub for Vector3 {
    type Output = Vector3;
    fn sub(self, o: Vector3) -> Vector3 {
        Vector3::new(self.x - o.x, self.y - o.y, self.z - o.z)
    }
}

impl Neg for Vector3 {
    type Output = Vector3;
    fn neg(self) -> Vector3 {
        Vector3::new(-self.x, -self.y, -self.z)
    }
}

impl Mul<Vector3> for f32 {
    type Output = Vector3;
    fn mul(self, v: Vector3) -> Vector3 {
        Vector3::new(self * v.x, self * v.y, self * v.z)
    }
}

impl Div<f32> for Vector3 {
    type Output = Vector3;
    fn div(self, d: f32) -> Vector3 {
        Vector3::new(self.x / d, self.y / d, self.z / d)
    }
}

impl DivAssign<f32> for Vector3 {
    fn div_assign(&mut self, d: f32) {
        *self = *self / d;
    }
}

/// `System.Numerics.Vector4`.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Vector4 {
    /// X.
    pub x: f32,
    /// Y.
    pub y: f32,
    /// Z.
    pub z: f32,
    /// W.
    pub w: f32,
}

impl Vector4 {
    /// (1, 1, 1, 1).
    pub const ONE: Vector4 = Vector4 { x: 1.0, y: 1.0, z: 1.0, w: 1.0 };

    /// A vector of these components.
    pub const fn new(x: f32, y: f32, z: f32, w: f32) -> Self {
        Vector4 { x, y, z, w }
    }

    /// A Vector3 and a fourth component.
    pub const fn from3(v: Vector3, w: f32) -> Self {
        Vector4 { x: v.x, y: v.y, z: v.z, w }
    }
}

/// `System.Numerics.Quaternion`.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Quaternion {
    /// X.
    pub x: f32,
    /// Y.
    pub y: f32,
    /// Z.
    pub z: f32,
    /// W (the real part).
    pub w: f32,
}

impl Quaternion {
    /// A quaternion of these components.
    pub const fn new(x: f32, y: f32, z: f32, w: f32) -> Self {
        Quaternion { x, y, z, w }
    }

    /// The quaternion divided by its length.
    pub fn normalize(q: Quaternion) -> Quaternion {
        let l = (q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w).sqrt();
        Quaternion::new(q.x / l, q.y / l, q.z / l, q.w / l)
    }

    /// A rotation of `angle` radians about `axis`.
    pub fn create_from_axis_angle(axis: Vector3, angle: f32) -> Quaternion {
        let half = angle * 0.5;
        let s = half.sin();
        let c = half.cos();
        Quaternion::new(axis.x * s, axis.y * s, axis.z * s, c)
    }
}

impl Mul for Quaternion {
    type Output = Quaternion;
    /// .NET's `value1 * value2`.
    fn mul(self, b: Quaternion) -> Quaternion {
        let (q1x, q1y, q1z, q1w) = (self.x, self.y, self.z, self.w);
        let (q2x, q2y, q2z, q2w) = (b.x, b.y, b.z, b.w);
        let cx = q1y * q2z - q1z * q2y;
        let cy = q1z * q2x - q1x * q2z;
        let cz = q1x * q2y - q1y * q2x;
        let dot = q1x * q2x + q1y * q2y + q1z * q2z;
        Quaternion::new(q1x * q2w + q2x * q1w + cx, q1y * q2w + q2y * q1w + cy, q1z * q2w + q2z * q1w + cz, q1w * q2w - dot)
    }
}

/// `System.Numerics.Matrix4x4`: row-major, row vectors.
#[derive(Clone, Copy, Debug, PartialEq)]
#[allow(missing_docs)]
pub struct Matrix4x4 {
    pub m11: f32,
    pub m12: f32,
    pub m13: f32,
    pub m14: f32,
    pub m21: f32,
    pub m22: f32,
    pub m23: f32,
    pub m24: f32,
    pub m31: f32,
    pub m32: f32,
    pub m33: f32,
    pub m34: f32,
    pub m41: f32,
    pub m42: f32,
    pub m43: f32,
    pub m44: f32,
}

impl Default for Matrix4x4 {
    fn default() -> Self {
        Matrix4x4::IDENTITY
    }
}

impl Matrix4x4 {
    /// The identity.
    pub const IDENTITY: Matrix4x4 = Matrix4x4::from_rows([1.0, 0.0, 0.0, 0.0], [0.0, 1.0, 0.0, 0.0], [0.0, 0.0, 1.0, 0.0], [0.0, 0.0, 0.0, 1.0]);

    /// A matrix of these rows.
    pub const fn from_rows(r1: [f32; 4], r2: [f32; 4], r3: [f32; 4], r4: [f32; 4]) -> Self {
        Matrix4x4 {
            m11: r1[0],
            m12: r1[1],
            m13: r1[2],
            m14: r1[3],
            m21: r2[0],
            m22: r2[1],
            m23: r2[2],
            m24: r2[3],
            m31: r3[0],
            m32: r3[1],
            m33: r3[2],
            m34: r3[3],
            m41: r4[0],
            m42: r4[1],
            m43: r4[2],
            m44: r4[3],
        }
    }

    fn rows(&self) -> [[f32; 4]; 4] {
        [
            [self.m11, self.m12, self.m13, self.m14],
            [self.m21, self.m22, self.m23, self.m24],
            [self.m31, self.m32, self.m33, self.m34],
            [self.m41, self.m42, self.m43, self.m44],
        ]
    }

    /// The translation row (M41, M42, M43).
    pub fn translation(&self) -> Vector3 {
        Vector3::new(self.m41, self.m42, self.m43)
    }

    /// A scaling by each axis.
    pub fn create_scale(s: Vector3) -> Matrix4x4 {
        Matrix4x4 { m11: s.x, m22: s.y, m33: s.z, ..Matrix4x4::IDENTITY }
    }

    /// A uniform scaling.
    pub fn create_scale_uniform(s: f32) -> Matrix4x4 {
        Matrix4x4::create_scale(Vector3::splat(s))
    }

    /// A translation.
    pub fn create_translation(p: Vector3) -> Matrix4x4 {
        Matrix4x4 { m41: p.x, m42: p.y, m43: p.z, ..Matrix4x4::IDENTITY }
    }

    /// A rotation of `radians` about the Y axis.
    pub fn create_rotation_y(radians: f32) -> Matrix4x4 {
        let c = radians.cos();
        let s = radians.sin();
        Matrix4x4 { m11: c, m13: -s, m31: s, m33: c, ..Matrix4x4::IDENTITY }
    }

    /// The rotation a quaternion stands for.
    pub fn create_from_quaternion(q: Quaternion) -> Matrix4x4 {
        let xx = q.x * q.x;
        let yy = q.y * q.y;
        let zz = q.z * q.z;
        let xy = q.x * q.y;
        let wz = q.z * q.w;
        let xz = q.z * q.x;
        let wy = q.y * q.w;
        let yz = q.y * q.z;
        let wx = q.x * q.w;
        Matrix4x4 {
            m11: 1.0 - 2.0 * (yy + zz),
            m12: 2.0 * (xy + wz),
            m13: 2.0 * (xz - wy),
            m14: 0.0,
            m21: 2.0 * (xy - wz),
            m22: 1.0 - 2.0 * (zz + xx),
            m23: 2.0 * (yz + wx),
            m24: 0.0,
            m31: 2.0 * (xz + wy),
            m32: 2.0 * (yz - wx),
            m33: 1.0 - 2.0 * (yy + xx),
            m34: 0.0,
            ..Matrix4x4::IDENTITY
        }
    }

    /// A rotation of `angle` radians about `axis`.
    pub fn create_from_axis_angle(axis: Vector3, angle: f32) -> Matrix4x4 {
        let (x, y, z) = (axis.x, axis.y, axis.z);
        let sa = angle.sin();
        let ca = angle.cos();
        let (xx, yy, zz) = (x * x, y * y, z * z);
        let (xy, xz, yz) = (x * y, x * z, y * z);
        Matrix4x4 {
            m11: xx + ca * (1.0 - xx),
            m12: xy - ca * xy + sa * z,
            m13: xz - ca * xz - sa * y,
            m14: 0.0,
            m21: xy - ca * xy - sa * z,
            m22: yy + ca * (1.0 - yy),
            m23: yz - ca * yz + sa * x,
            m24: 0.0,
            m31: xz - ca * xz + sa * y,
            m32: yz - ca * yz - sa * x,
            m33: zz + ca * (1.0 - zz),
            m34: 0.0,
            ..Matrix4x4::IDENTITY
        }
    }

    /// `Matrix4x4.Invert`: (true, the inverse), or (false, every element NaN, as .NET leaves it) when the matrix has none.
    pub fn invert(m: &Matrix4x4) -> (bool, Matrix4x4) {
        let (a, b, c, d) = (m.m11, m.m12, m.m13, m.m14);
        let (e, f, g, h) = (m.m21, m.m22, m.m23, m.m24);
        let (i, j, k, l) = (m.m31, m.m32, m.m33, m.m34);
        let (mm, n, o, p) = (m.m41, m.m42, m.m43, m.m44);

        let kp_lo = k * p - l * o;
        let jp_ln = j * p - l * n;
        let jo_kn = j * o - k * n;
        let ip_lm = i * p - l * mm;
        let io_km = i * o - k * mm;
        let in_jm = i * n - j * mm;

        let a11 = f * kp_lo - g * jp_ln + h * jo_kn;
        let a12 = -(e * kp_lo - g * ip_lm + h * io_km);
        let a13 = e * jp_ln - f * ip_lm + h * in_jm;
        let a14 = -(e * jo_kn - f * io_km + g * in_jm);

        let det = a * a11 + b * a12 + c * a13 + d * a14;
        if det.abs() < f32::from_bits(1) {
            let nan = f32::NAN;
            return (false, Matrix4x4::from_rows([nan; 4], [nan; 4], [nan; 4], [nan; 4]));
        }
        let inv = 1.0 / det;

        let gp_ho = g * p - h * o;
        let fp_hn = f * p - h * n;
        let fo_gn = f * o - g * n;
        let ep_hm = e * p - h * mm;
        let eo_gm = e * o - g * mm;
        let en_fm = e * n - f * mm;

        let gl_hk = g * l - h * k;
        let fl_hj = f * l - h * j;
        let fk_gj = f * k - g * j;
        let el_hi = e * l - h * i;
        let ek_gi = e * k - g * i;
        let ej_fi = e * j - f * i;

        let r = Matrix4x4 {
            m11: a11 * inv,
            m21: a12 * inv,
            m31: a13 * inv,
            m41: a14 * inv,
            m12: -(b * kp_lo - c * jp_ln + d * jo_kn) * inv,
            m22: (a * kp_lo - c * ip_lm + d * io_km) * inv,
            m32: -(a * jp_ln - b * ip_lm + d * in_jm) * inv,
            m42: (a * jo_kn - b * io_km + c * in_jm) * inv,
            m13: (b * gp_ho - c * fp_hn + d * fo_gn) * inv,
            m23: -(a * gp_ho - c * ep_hm + d * eo_gm) * inv,
            m33: (a * fp_hn - b * ep_hm + d * en_fm) * inv,
            m43: -(a * fo_gn - b * eo_gm + c * en_fm) * inv,
            m14: -(b * gl_hk - c * fl_hj + d * fk_gj) * inv,
            m24: (a * gl_hk - c * el_hi + d * ek_gi) * inv,
            m34: -(a * fl_hj - b * el_hi + d * ej_fi) * inv,
            m44: (a * fk_gj - b * ek_gi + c * ej_fi) * inv,
        };
        (true, r)
    }
}

impl Mul for Matrix4x4 {
    type Output = Matrix4x4;
    /// `a * b`: `a` applied first, then `b`.
    fn mul(self, b: Matrix4x4) -> Matrix4x4 {
        let l = self.rows();
        let r = b.rows();
        let mut o = [[0f32; 4]; 4];
        for (row, out) in l.iter().zip(o.iter_mut()) {
            for (c, cell) in out.iter_mut().enumerate() {
                *cell = row[0] * r[0][c] + row[1] * r[1][c] + row[2] * r[2][c] + row[3] * r[3][c];
            }
        }
        Matrix4x4::from_rows(o[0], o[1], o[2], o[3])
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn close(a: f32, b: f32) -> bool {
        (a - b).abs() < 1e-5
    }

    #[test]
    fn matrices_compose_as_row_vectors() {
        let s = Matrix4x4::create_scale(Vector3::new(2.0, 3.0, 4.0));
        let t = Matrix4x4::create_translation(Vector3::new(1.0, 2.0, 3.0));
        let p = Vector3::transform(Vector3::new(1.0, 1.0, 1.0), &(s * t));
        assert_eq!(p, Vector3::new(3.0, 5.0, 7.0), "scaled first, then moved");
        let (ok, inv) = Matrix4x4::invert(&(s * t));
        assert!(ok);
        let back = Vector3::transform(p, &inv);
        assert!(close(back.x, 1.0) && close(back.y, 1.0) && close(back.z, 1.0));
        let (ok, _) = Matrix4x4::invert(&Matrix4x4::create_scale(Vector3::ZERO));
        assert!(!ok, "no inverse");
    }

    #[test]
    fn rotations_agree() {
        let q = Quaternion::create_from_axis_angle(Vector3::UNIT_Z, std::f32::consts::FRAC_PI_2);
        let a = Matrix4x4::create_from_quaternion(q);
        let b = Matrix4x4::create_from_axis_angle(Vector3::UNIT_Z, std::f32::consts::FRAC_PI_2);
        let p = Vector3::transform(Vector3::UNIT_X, &a);
        let p2 = Vector3::transform(Vector3::UNIT_X, &b);
        assert!(close(p.x, 0.0) && close(p.y, 1.0), "x turns to y: {p:?}");
        assert!(close(p.x, p2.x) && close(p.y, p2.y) && close(p.z, p2.z));
        let n = Quaternion::normalize(Quaternion::new(0.0, 0.0, 2.0, 0.0));
        assert_eq!(n, Quaternion::new(0.0, 0.0, 1.0, 0.0));
    }
}
