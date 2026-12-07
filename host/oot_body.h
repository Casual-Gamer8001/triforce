/* (Triforce) Link's bones and the matrices the gameplay features and VR pose him with (host/oot_right_handed.c, host/vr_body.c):
   the game's memory through the recompiled code's loads and stores, the game's own calls, a bone's id and local slot, 3x4
   transforms and 3x3 turns */
#ifndef OOT_BODY_H
#define OOT_BODY_H
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "hos.h"

/* ---- the game's memory, and calls into its code ---- */
static inline int plausible(uint64_t a, uint64_t n) {
    /* ((Triforce VR) no wrap-around in either: a pointer of -1 (a thing half made, as at an age switch) passed the image's test) */
    return (a >= HOS_HEAP_BASE && a + n > a && a + n <= (uint64_t)HOS_SPACE_END) || (a >= hos_image_base && a + n > a && a + n <= hos_image_end);
}
static inline float ld_f(Ctx *c, uint64_t a) {
    const uint32_t b = recomp_load32(c, a);
    float f;
    memcpy(&f, &b, 4);
    return f;
}
static inline void st_f(Ctx *c, uint64_t a, double v) {
    const float f = (float)v;
    uint32_t b;
    memcpy(&b, &f, 4);
    recomp_store32(c, a, b);
}
static inline uint64_t oot_call(Ctx *c, uint64_t fn, uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x8) {
    const A64Fn f = a64_lookup(fn);
    if (!f) return 0;
    const Ctx saved = *c;
    c->x[0] = x0, c->x[1] = x1, c->x[2] = x2, c->x[8] = x8;
    f(c);
    const uint64_t r = c->x[0];
    *c = saved;
    return r;
}
static inline int bone_id(Ctx *c, uint64_t model, const char *name, uint32_t *id) {
    const uint64_t sp = (c->x[31] - 128) & ~15ULL;   /* (the name, a pointer to it and the result, on the guest's stack) */
    const size_t n = strlen(name);
    if (n > 40) return 0;
    for (size_t i = 0; i <= n; i++) recomp_store8_sp(c, sp + 16 + i, (uint8_t)name[i]);
    recomp_store64_sp(c, sp, sp + 16);
    recomp_store64_sp(c, sp + 8, 0xffffffffffffffffULL);
    Ctx call = *c;
    call.x[31] = sp;   /* (the callee's frame below ours) */
    oot_call(&call, 0x801d3620ULL, model, sp, 0, sp + 8);
    *id = recomp_load32(c, sp + 8);
    return *id != 0xffffffffu;
}
static inline uint64_t bone_slot(Ctx *c, uint64_t model, uint32_t id) {   /* (the bone's 0x60-byte local slot, or 0) */
    const int part = (int16_t)(id & 0xffff), bone = (int16_t)(id >> 16);
    if (part < 0 || bone < 0 || bone > 400 || part >= (int)recomp_load32(c, model + 0x20)) return 0;
    uint64_t p = recomp_load64(c, model + 0x28);
    if (!plausible(p + part * 8, 8)) return 0;
    p = recomp_load64(c, p + part * 8);
    if (!plausible(p, 8)) return 0;
    const uint64_t instance = recomp_load64(c, p);
    if (!plausible(instance + 0xf8, 8)) return 0;
    p = recomp_load64(c, instance + 0xf8);
    if (!plausible(p + 0x18, 8)) return 0;
    p = recomp_load64(c, p + 0x18);
    return plausible(p + bone * 0x60, 0x60) ? p + bone * 0x60 : 0;
}
static inline void bone_write(Ctx *c, uint64_t model, uint32_t id, double out[3][4]) {
    const uint64_t sp = (c->x[31] - 128) & ~15ULL;
    recomp_store32_sp(c, sp, id);
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 4; k++) {
            const float f = (float)out[r][k];
            uint32_t b;
            memcpy(&b, &f, 4);
            recomp_store32_sp(c, sp + 16 + (r * 4 + k) * 4, b);
        }
    Ctx call = *c;
    call.x[31] = sp;
    oot_call(&call, 0x80e6a110ULL, model, sp, sp + 16, 0);
}

/* ---- 3x4 transforms (m[r][k]: column k: 0..2 the axes, 3 the place) and 3x3 turns ---- */
typedef struct { double m[3][4]; } Xf;
static inline void xf_load(Ctx *c, uint64_t a, Xf *x) {
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 4; k++) x->m[r][k] = ld_f(c, a + k * 16 + r * 4);
}
static inline void xf_mul(const Xf *a, const Xf *b, Xf *o) {   /* (o = a b) */
    Xf t;
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 4; k++) {
            double s = k == 3 ? a->m[r][3] : 0;
            for (int j = 0; j < 3; j++) s += a->m[r][j] * b->m[j][k];
            t.m[r][k] = s;
        }
    *o = t;
}
static inline int xf_inv(const Xf *a, Xf *o) {   /* (any invertible 3x3, not only a rotation) */
    const double (*m)[4] = a->m;
    const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                       m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    if (fabs(det) < 1e-12) return 0;
    Xf t;
    t.m[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) / det, t.m[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) / det;
    t.m[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) / det, t.m[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) / det;
    t.m[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) / det, t.m[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) / det;
    t.m[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) / det, t.m[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) / det;
    t.m[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) / det;
    for (int r = 0; r < 3; r++) t.m[r][3] = -(t.m[r][0] * m[0][3] + t.m[r][1] * m[1][3] + t.m[r][2] * m[2][3]);
    *o = t;
    return 1;
}
static inline void xf_pt(const Xf *a, const double p[3], double o[3]) {
    double t[3];
    for (int r = 0; r < 3; r++) t[r] = a->m[r][0] * p[0] + a->m[r][1] * p[1] + a->m[r][2] * p[2] + a->m[r][3];
    memcpy(o, t, sizeof t);
}
static inline void xf_dir(const Xf *a, const double p[3], double o[3]) {
    double t[3];
    for (int r = 0; r < 3; r++) t[r] = a->m[r][0] * p[0] + a->m[r][1] * p[1] + a->m[r][2] * p[2];
    memcpy(o, t, sizeof t);
}
static inline double v3_dot(const double a[3], const double b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static inline double v3_len(const double a[3]) { return sqrt(v3_dot(a, a)); }
static inline void v3_cross(const double a[3], const double b[3], double o[3]) {
    const double t[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    memcpy(o, t, sizeof t);
}
static inline int v3_norm(double a[3]) {
    const double l = v3_len(a);
    if (l < 1e-9) return 0;
    a[0] /= l, a[1] /= l, a[2] /= l;
    return 1;
}
typedef double M3[3][3];
static inline void m3_axis(const double n[3], double ang, M3 R) {   /* (Rodrigues: about the unit axis n) */
    const double c = cos(ang), s = sin(ang), t = 1 - c;
    R[0][0] = t * n[0] * n[0] + c, R[0][1] = t * n[0] * n[1] - s * n[2], R[0][2] = t * n[0] * n[2] + s * n[1];
    R[1][0] = t * n[0] * n[1] + s * n[2], R[1][1] = t * n[1] * n[1] + c, R[1][2] = t * n[1] * n[2] - s * n[0];
    R[2][0] = t * n[0] * n[2] - s * n[1], R[2][1] = t * n[1] * n[2] + s * n[0], R[2][2] = t * n[2] * n[2] + c;
}
static inline void m3_between(const double from[3], const double to[3], M3 R) {   /* (the shortest turn taking from onto to) */
    double a[3] = {from[0], from[1], from[2]}, b[3] = {to[0], to[1], to[2]}, n[3];
    if (!v3_norm(a) || !v3_norm(b)) {
        m3_axis((double[3]){1, 0, 0}, 0, R);
        return;
    }
    v3_cross(a, b, n);
    const double s = v3_len(n), cth = v3_dot(a, b);
    if (s < 1e-9) {   /* (parallel: nothing; opposite: half a turn about any perpendicular) */
        double p[3] = {0, 1, 0};
        if (fabs(a[1]) > 0.9) p[0] = 1, p[1] = 0;
        v3_cross(a, p, n), v3_norm(n);
        m3_axis(n, cth > 0 ? 0 : 3.14159265358979, R);
        return;
    }
    n[0] /= s, n[1] /= s, n[2] /= s;
    m3_axis(n, atan2(s, cth), R);
}
static inline void m3_of(const Xf *x, M3 R) {
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++) R[r][k] = x->m[r][k];
}
static inline void m3_set(Xf *x, M3 R) {
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++) x->m[r][k] = R[r][k];
}
static inline void m3_mul(M3 a, M3 b, M3 o) {
    M3 t;
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++) t[r][k] = a[r][0] * b[0][k] + a[r][1] * b[1][k] + a[r][2] * b[2][k];
    memcpy(o, t, sizeof t);
}
static inline void m3_t(M3 a, M3 o) {
    M3 t;
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++) t[r][k] = a[k][r];
    memcpy(o, t, sizeof t);
}
static inline void m3_v(M3 a, const double v[3], double o[3]) {
    double t[3];
    for (int r = 0; r < 3; r++) t[r] = a[r][0] * v[0] + a[r][1] * v[1] + a[r][2] * v[2];
    memcpy(o, t, sizeof t);
}

/* an actor's name (+0x20 points at it), "" when it is not a printable name of 3 to 47 characters */
static inline int actor_name(Ctx *c, uint64_t actor, char out[48]) {
    out[0] = 0;
    const uint64_t p = plausible(actor + 0x20, 8) ? recomp_load64(c, actor + 0x20) : 0;
    if (!plausible(p, 48)) return 0;
    int n = 0;
    for (; n < 47; n++) {
        const char ch = (char)recomp_load8(c, p + n);
        if (!ch) break;
        if (ch < 32 || ch > 126) return out[0] = 0, 0;
        out[n] = ch;
    }
    out[n] = 0;
    return n >= 3 && n < 47;
}

static inline void xf_id(Xf *x) {
    memset(x, 0, sizeof *x);
    x->m[0][0] = x->m[1][1] = x->m[2][2] = 1;
}
static inline void ma_rest_local(Ctx *c, uint64_t e, Xf *x) {   /* (a ResBone's rest scale, turn and place as a 3x4) */
    const uint32_t fl = recomp_load32(c, e + 0x2c);
    double sc[3], r[4], t[3];
    for (int k = 0; k < 3; k++) sc[k] = ld_f(c, e + 0x30 + k * 4), t[k] = ld_f(c, e + 0x4c + k * 4);
    for (int k = 0; k < 4; k++) r[k] = ld_f(c, e + 0x3c + k * 4);
    M3 R;
    if (fl & 0x1000) {   /* (Euler XYZ: X first, R = Rz Ry Rx) */
        const double cx = cos(r[0]), sx = sin(r[0]), cy = cos(r[1]), sy = sin(r[1]), cz = cos(r[2]), sz = sin(r[2]);
        R[0][0] = cz * cy, R[0][1] = cz * sy * sx - sz * cx, R[0][2] = cz * sy * cx + sz * sx;
        R[1][0] = sz * cy, R[1][1] = sz * sy * sx + cz * cx, R[1][2] = sz * sy * cx - cz * sx;
        R[2][0] = -sy, R[2][1] = cy * sx, R[2][2] = cy * cx;
    } else {   /* (a quaternion x y z w) */
        const double qx = r[0], qy = r[1], qz = r[2], qw = r[3];
        R[0][0] = 1 - 2 * (qy * qy + qz * qz), R[0][1] = 2 * (qx * qy - qz * qw), R[0][2] = 2 * (qx * qz + qy * qw);
        R[1][0] = 2 * (qx * qy + qz * qw), R[1][1] = 1 - 2 * (qx * qx + qz * qz), R[1][2] = 2 * (qy * qz - qx * qw);
        R[2][0] = 2 * (qx * qz - qy * qw), R[2][1] = 2 * (qy * qz + qx * qw), R[2][2] = 1 - 2 * (qx * qx + qy * qy);
    }
    for (int i = 0; i < 3; i++) {
        for (int k = 0; k < 3; k++) x->m[i][k] = R[i][k] * sc[k];
        x->m[i][3] = t[i];
    }
}

#endif
