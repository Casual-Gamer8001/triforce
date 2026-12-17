/* (Triforce) First person on the screen and the aims of the C buttons (oot_first_person.h, host/radial_menu_game.c): the
   gameplay camera at Link's eyes, Link turned and held facing a way, the camera's view's height */
#include "oot_first_person.h"

#include <math.h>
#include <string.h>

#include "hos.h"
#include "oot_game.h"
#include "../gpu/vk/oot_game_data.h"
#include "../gpu/vk/vk_api.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

int rx_option(int id, int otherwise);

static uint64_t now_ns(void) { return (uint64_t)hos_now_ns(); }
static double reg_d(const Ctx *c, int r) {
    double v;
    memcpy(&v, &c->vreg[r][0], 8);
    return v;
}
static void set_d(Ctx *c, int r, double v) { memcpy(&c->vreg[r][0], &v, 8), c->vreg[r][1] = 0; }
static void set_s(Ctx *c, int r, float v) {
    c->vreg[r][0] = c->vreg[r][1] = 0;
    memcpy(&c->vreg[r][0], &v, 4);
}
static double wrap_pi(double a) {
    while (a > M_PI) a -= 2 * M_PI;
    while (a < -M_PI) a += 2 * M_PI;
    return a;
}

/* the camera's state (x19) has its actor at +0x10, the actor its name at +0x20: 1 the camera that follows Link, 2 the events'
   camera, 0 another (the interface's 3D models', the sound's) */
int oot_scene_camera(uint64_t state) {
    char name[16] = "";
    const uint64_t actor = oot_game_ptr(state + 0x10), np = actor ? oot_game_ptr(actor + 0x20) : 0;
    if (!np || !oot_game_rd(np, name, 15)) return 0;
    name[15] = 0;
    return !memcmp(name, "PlayerCamera", 13) ? 1 : !memcmp(name, "EventCamera", 12) ? 2 : 0;
}

/* First person's hiding of Link: the game fades him out when its camera comes close, through two of his components' alphas
   (the components at actor +0x270; at their +0x260 an object of vtable main+0x4b4a5a0 with its alpha at +0x118, at +0x278
   one of vtable main+0x4b4b4a8 with its alpha at +0x130). Below zero they stay hidden through the game's easing back toward
   1, every frame; what he holds is drawn by other actors and stays */
void oot_hide_link(uint64_t actor) {
    static const struct { uint32_t slot; uint64_t vtable; uint32_t field; } fades[] = {
        {0x260, OOT_DATA_MAIN + 0x4b4a5a0, 0x118}, {0x278, OOT_DATA_MAIN + 0x4b4b4a8, 0x130}};
    static const float hidden = -1.0f;
    const uint64_t components = oot_game_ptr(actor + 0x270);
    if (!oot_game_rw(components, 0x280)) return;
    for (unsigned i = 0; i < 2; i++) {
        const uint64_t object = oot_game_ptr(components + fades[i].slot);
        if (!oot_game_rw(object, fades[i].field + 4)) continue;
        if (oot_game_ptr(object) == fades[i].vtable) oot_game_poke(object + fades[i].field, &hidden, sizeof hidden);
    }
}

/* his physics body's rotation, which his facing is made from each frame (his actor's rows, his throws' way): component 506's
   +0x628 his physics object, its +0x78's +8 its id; the physics world (main's global at 0x84c9df00, +0xc0, the world its
   +0x70 bit 5 picks, +0xe0) keeps each id's record in chunks of 42 (+0x48, 0xc0 each), whose +0x80 is the body's handle in
   the world's bodies (+0x708: chunks of 64, 0x80 each), the rotation a quaternion at the body's start. 0 when not found */
uint64_t oot_link_body(uint64_t actor, uint64_t *rec_out) {
    const uint64_t components = oot_game_ptr(actor + 0x270), c506 = components ? oot_game_ptr(components + 506 * 8) : 0;
    const uint64_t obj = c506 ? oot_game_ptr(c506 + 0x628) : 0, ref = obj ? oot_game_ptr(obj + 0x78) : 0;
    uint32_t id = 0, h = 0, back_id = 0;
    uint64_t flags = 0;
    if (!ref || !oot_game_rd(ref + 8, &id, 4) || !oot_game_rd(obj + 0x70, &flags, 8)) return 0;
    const uint64_t g = oot_game_ptr(0x84c9df00ULL), mgr = g ? oot_game_ptr(g) : 0, worlds = mgr ? oot_game_ptr(mgr + 0xc0) : 0;
    const uint64_t w0 = worlds ? oot_game_ptr(worlds + ((flags >> 5) & 1) * 8 + 0xc8) : 0, world = w0 ? oot_game_ptr(w0 + 0xe0) : 0;
    if (!world || oot_game_ptr(world + 0x1098)) return 0;
    const uint32_t i = id & 0xffffff;
    const uint64_t records = oot_game_ptr(world + 0x48), chunk = records ? oot_game_ptr(records + (i / 42) * 8) : 0;
    const uint64_t record = chunk ? chunk + (uint64_t)(i % 42) * 0xc0 : 0;
    if (!record || oot_game_ptr(record + 0xb8) != obj || !oot_game_rd(record + 0x80, &h, 4)) return 0;
    const uint64_t bodies = oot_game_ptr(world + 0x708), bchunk = bodies ? oot_game_ptr(bodies + (uint64_t)(h >> 6) * 8) : 0;
    const uint64_t body = bchunk ? bchunk + (uint64_t)(h & 63) * 0x80 : 0;
    if (!body || !oot_game_rd(body + 0x60, &back_id, 4) || back_id != id || !oot_game_rw(body, 16)) return 0;
    if (rec_out) *rec_out = record;
    return body;
}
/* Link turned to face s, co (the sine and cosine of the way): his body's look (the object component 0 points at (+0x60), its
   3x4 matrix by rows at +0x1f8, the position in each row's fourth float) and his facing itself (his physics body's rotation,
   what the game makes his rotation and his throws' way from). 0 when he is not upright now */
int oot_face_link(uint64_t actor, float s, float co) {
    const uint64_t components = oot_game_ptr(actor + 0x270), c0 = components ? oot_game_ptr(components) : 0;
    const uint64_t facing = c0 ? oot_game_ptr(c0 + 0x60) : 0;
    float t[12];
    if (!oot_game_rw(facing, 0x1f8 + sizeof t)) return 0;
    oot_game_rd(facing + 0x1f8, t, sizeof t);
    if (fabsf(t[5] - 1.0f) > 0.01f) return 0;   /* not upright now */
    const float r[12] = {co, 0, s, t[3], 0, 1, 0, t[7], -s, 0, co, t[11]};
    if (!oot_game_poke(facing + 0x1f8, r, sizeof r)) return 0;
    static uint64_t was;
    const uint64_t body = oot_link_body(actor, 0);
    if (body != was) hos_log("facing: Link's physics body %#llx", (unsigned long long)body), was = body;
    if (body) {
        const double half = atan2(s, co) / 2;
        const float q[4] = {0, (float)sin(half), 0, (float)cos(half)};
        oot_game_poke(body, q, sizeof q);
    }
    return 1;
}
/* Link turned to yaw (radians, atan2 of x, z): his facing, its yaws in component 107 (+0x102c, +0x18c4, +0x18c8), his actor's
   rotation and his physics record's */
void oot_hold_link_yaw(uint64_t actor, double yaw) {
    const double fx = sin(yaw), fz = cos(yaw);
    if (!oot_face_link(actor, (float)fx, (float)fz)) return;
    const uint64_t comps = oot_game_ptr(actor + 0x270), c107 = comps ? oot_game_ptr(comps + 107 * 8) : 0;
    const float y = (float)yaw;
    if (c107) oot_game_poke(c107 + 0x102c, &y, 4), oot_game_poke(c107 + 0x18c4, &y, 4), oot_game_poke(c107 + 0x18c8, &y, 4);
    /* (and his actor's own rotation, which those are made from each frame: 3x3 by rows after his place, at +0x328 and again at
       +0x60c) */
    const float m[9] = {(float)fz, 0, (float)fx, 0, 1, 0, (float)-fx, 0, (float)fz};
    oot_game_poke(actor + 0x328, m, sizeof m), oot_game_poke(actor + 0x60c, m, sizeof m);
    /* (and his physics record's transform, 3x4 by rows, the rotation his actor's turned over: left alone, it turns him back once
       first person ends) */
    uint64_t rec = 0;
    if (oot_link_body(actor, &rec) && rec) {
        const float r[3][3] = {{(float)fz, 0, (float)-fx}, {0, 1, 0}, {(float)fx, 0, (float)fz}};
        for (int i = 0; i < 3; i++) oot_game_poke(rec + i * 16, r[i], sizeof r[i]);
    }
}

/* ---- the R Stick Mode C buttons' first person (host/radial_menu_game.c: C-up with nothing from Navi): the gameplay camera at
   Link's eyes, looking first the way he faces, its own yaw and pitch turned by the left stick (oot_fp_look); Link turned to
   face that way, and the game's own camera's yaw with him (host/mouse_native.c puts it into the player camera's +0x1a4 at
   each of its updates: oot_fp_yaw), so the third person camera is behind him when it ends and forward is his ---- */
static volatile int g_flat_fp;
static volatile int32_t g_fp_look[2];
static volatile int g_fp_fresh;   /* (turned on again: begun anew, the way he faces now) */
/* (a projectile's first person (host/radial_menu_game.c fp_hold): the view not eased back level, begun where the aim's last
   looked; the aim's view, kept by aim_fp_camera) */
static volatile int g_fp_keep;
void oot_fp_keep(int on) { g_fp_keep = on; }
static volatile double g_aim_yaw, g_aim_pitch;
static volatile uint64_t g_aim_at;
/* (the first person view's height in degrees, up positive, while it was shown in the last 200 ms: the aim steered there as it
   begins, host/radial_menu_game.c) */
static volatile double g_fp_pitch_deg;
static volatile uint64_t g_fp_pitch_at;
int oot_fp_pitch(double *deg) {
    if (now_ns() - g_fp_pitch_at > 200000000ull) return 0;
    *deg = g_fp_pitch_deg;
    return 1;
}
/* the degrees an aim turns by in an update (nx2/oot_patches.py patch_aim_step: f_80643e70 the yaw's, f_80643ac0 the pitch's, down
   positive: the stick's rate times the time, which the bow's, the hookshot's... aim adds to its angle; the player camera's turn
   does not come through them): the ones asked for in their place, each given once, so a lagging frame's several updates do not
   add them up */
static volatile float g_step[2];
static volatile int g_step_ready[2];
static volatile uint64_t g_step_at, g_step_taken;
static volatile unsigned g_step_count;
int oot_aim_step(double yaw_deg, double pitch_deg) {
    g_step[0] = (float)yaw_deg, g_step[1] = (float)pitch_deg, g_step_at = now_ns();
    __atomic_store_n(&g_step_ready[0], 1, __ATOMIC_RELEASE), __atomic_store_n(&g_step_ready[1], 1, __ATOMIC_RELEASE);
    return now_ns() - g_step_taken < 150000000ull;
}
static int aim_step(Ctx *c, int k) {
    if (!g_step_at || now_ns() - g_step_at > 150000000ull) return 0;
    const int give = __atomic_exchange_n(&g_step_ready[k], 0, __ATOMIC_ACQ_REL);
    set_s(c, 0, give ? g_step[k] : 0.0f);
    if (give && !k) g_step_taken = now_ns(), g_step_count++;
    return 1;
}
int hos_oot_aim_yaw_step(Ctx *c) { return aim_step(c, 0); }
int hos_oot_aim_pitch_step(Ctx *c) { return aim_step(c, 1); }
/* (an aim begun from first person: turned to where that looked, by the gameplay camera's own ray (the aim's) at each update, a
   few updates at most once the game takes the turns: a height past the aim's own limits is not waited for) */
static volatile int g_aim_to;
static volatile double g_aim_to_yaw, g_aim_to_up;
static volatile uint64_t g_aim_to_end;
static volatile unsigned g_aim_to_count;
static volatile double g_fp_yaw_deg;
int oot_aim_to_view(void) {
    if (now_ns() - g_fp_pitch_at > 200000000ull) return 0;
    g_aim_to_yaw = g_fp_yaw_deg, g_aim_to_up = g_fp_pitch_deg;
    g_aim_to_end = now_ns() + 700000000ull, g_aim_to_count = g_step_count;
    return g_aim_to = 1;
}
int oot_aim_to_busy(void) { return g_aim_to && now_ns() < g_aim_to_end; }
static void aim_to_update(const double v[3], double l) {
    if (!g_aim_to) return;
    const double yaw = remainder(g_aim_to_yaw - atan2(v[0], v[2]) * 180 / M_PI, 360.0);
    const double up = g_aim_to_up - asin(fmax(-1, fmin(1, v[1] / l))) * 180 / M_PI;
    if (now_ns() > g_aim_to_end || (fabs(yaw) < 0.2 && fabs(up) < 0.2) || g_step_count - g_aim_to_count >= 6) g_aim_to = 0, g_step_at = 0;
    else oot_aim_step(yaw, -up);
}
void oot_fp(int on) {
    if (on && !g_flat_fp) g_fp_fresh = 1;
    g_flat_fp = on;
}
void oot_fp_look(int32_t x, int32_t y) { g_fp_look[0] = x, g_fp_look[1] = y; }
static volatile double g_fp_view0_deg;   /* (the game camera's own way when it began) */
static volatile unsigned g_fp_begun;                     /* (counts each beginning) */
int oot_fp_yaw(double *yaw_deg, double *view0_deg, unsigned *begun) {
    if (!g_flat_fp || !g_fp_begun) return 0;
    *yaw_deg = g_fp_yaw_deg, *view0_deg = g_fp_view0_deg, *begun = g_fp_begun;
    return 1;
}
static void flat_fp_camera(Ctx *c) {
    static int started;
    static double yaw, pitch;
    static uint64_t t_last;
    const uint64_t state = c->x[19];
    if (oot_scene_camera(state) != 1 || rx_option(HOS_OPT_CHEAT_CAMERA, 0)) return;
    const uint64_t actor = oot_link_actor();
    float feet[3], rot[3];
    if (!actor || !oot_link_pos(feet) || !oot_game_rd(actor + 0x328, rot, sizeof rot)) return;
    double pos[3], at[3];
    for (int i = 0; i < 3; i++) pos[i] = reg_d(c, i), at[i] = reg_d(c, 3 + i);
    const uint64_t now = now_ns();
    /* (a projectile's first person on again: after its aim, where the aim looked; off but a moment (the projectile's use from it),
       where it looked) */
    if (g_fp_fresh && g_fp_keep && started && now - t_last < 500000000ull && !(g_aim_at > t_last)) g_fp_fresh = 0;
    if (!started || g_fp_fresh || now - t_last > 500000000ull) {
        g_fp_fresh = 0;   /* (begun: the way he faces; the game camera's own way then) */
        yaw = atan2(rot[2], rot[0]), pitch = 0;
        if (g_fp_keep && now - g_aim_at < 500000000ull) yaw = g_aim_yaw, pitch = fmax(-1.2, fmin(1.2, g_aim_pitch));
        const double cx = at[0] - pos[0], cz = at[2] - pos[2];
        g_fp_view0_deg = atan2(cx, cz) * 180 / M_PI, g_fp_begun++;
        started = 1, t_last = now;
    }
    const double dt = (now - t_last) / 1e9;
    t_last = now;
    const double lx = g_fp_look[0] / 32767.0, ly = g_fp_look[1] / 32767.0;
    if (fabs(lx) > 0.15) yaw = wrap_pi(yaw - lx * 2.1 * dt);   /* (some 120 degrees a second at the stick's edge) */
    if (fabs(ly) > 0.15) pitch = fmax(-1.2, fmin(1.2, pitch - ly * 1.6 * dt));
    else if (!g_fp_keep) pitch -= copysign(fmin(2.62 * dt, fabs(pitch) * (1 - exp(-6.0 * dt))), pitch);   /* (let go: back level) */
    const double fx = sin(yaw), fz = cos(yaw), cp = cos(pitch);
    const int child = oot_game_childhood();
    const double up = child ? 0.97 : 1.43, ahead = child ? 0.12 : 0.16;   /* (his eyes) */
    const double eye[3] = {feet[0] + ahead * fx, feet[1] + up, feet[2] + ahead * fz};
    for (int i = 0; i < 3; i++) set_d(c, i, eye[i]);
    set_d(c, 3, eye[0] + fx * cp), set_d(c, 4, eye[1] + sin(pitch)), set_d(c, 5, eye[2] + fz * cp);
    {   /* (up straight up: the game's own leans with its old view) */
        static const int up_reg[3] = {7, 16, 6};
        static const float upv[3] = {0, 1, 0};
        for (int i = 0; i < 3; i++) set_s(c, up_reg[i], upv[i]);
    }
    g_fp_yaw_deg = yaw * 180 / M_PI;
    g_fp_pitch_deg = pitch * 180 / M_PI, g_fp_pitch_at = now_ns();
    if (oot_game_paused()) return;
    oot_hide_link(actor);
    oot_hold_link_yaw(actor, yaw);
}

/* ---- the Aim view row's First person (host/radial_menu_game.c: the C buttons, aiming a ranged item without ZL): the gameplay
   camera at Link's eyes, its way the game's own (the aim's, where its shots go), Link hidden as in first person ---- */
static volatile int g_aim_fp;
void oot_aim_fp(int on) { g_aim_fp = on; }
static void aim_fp_camera(Ctx *c) {
    const uint64_t actor = oot_link_actor();
    float feet[3];
    if (!actor || !oot_link_pos(feet)) return;
    double pos[3], d[3], n = 0;
    for (int i = 0; i < 3; i++) pos[i] = reg_d(c, i), d[i] = reg_d(c, 3 + i) - pos[i], n += d[i] * d[i];
    n = sqrt(n);
    const double h = hypot(d[0], d[2]);
    if (n < 1e-6 || h < 1e-6) return;
    const int child = oot_game_childhood();
    const double up = child ? 0.97 : 1.43, ahead = child ? 0.12 : 0.16;
    const double eye[3] = {feet[0] + ahead * d[0] / h, feet[1] + up, feet[2] + ahead * d[2] / h};
    for (int i = 0; i < 3; i++) set_d(c, i, eye[i]), set_d(c, 3 + i, eye[i] + d[i]);
    g_aim_yaw = atan2(d[0], d[2]), g_aim_pitch = asin(fmax(-1.0, fmin(1.0, d[1] / n))), g_aim_at = now_ns();
    if (!oot_game_paused()) oot_hide_link(actor);
}

/* ---- the C buttons' aim with ZL: his facing held from ZL's press, so the stick's sideways strafes; at the pad's read and the
   camera's update both ---- */
static volatile int g_hold_facing;
void oot_hold_facing(int on) { g_hold_facing = on; }
void oot_hold_facing_now(void) {
    static int held;
    static double held_yaw;
    const uint64_t actor = g_hold_facing && !oot_game_paused() ? oot_link_actor() : 0;
    float rot[3];
    if (!actor || !oot_game_rd(actor + 0x328, rot, sizeof rot)) {
        held = 0;
        return;
    }
    if (!held) held_yaw = atan2(rot[2], rot[0]), held = 1;
    oot_hold_link_yaw(actor, held_yaw);
}

/* the gameplay camera's view's height in degrees (up positive), as it updates: host/radial_menu_game.c's aim back level. 1 when
   updated in the last 200 ms */
static volatile double g_view_up;
static volatile uint64_t g_view_at;
int oot_view_up(double *deg) {
    if (now_ns() - g_view_at > 200000000ull) return 0;
    *deg = g_view_up;
    return 1;
}

/* ---- what Link aims: all of component 107's names, one after another, each with a space before and after ---- */
void oot_link_names(char names[512]) {
    names[0] = ' ', names[1] = 0;
    const uint64_t c107 = oot_link_c107();
    char b[0x300];
    if (c107 && oot_game_rd(c107 + 0x200, b, sizeof b)) {
        size_t len = 1;
        for (int o = 0; o < 0x300; o++) {
            if (b[o] < 'A' || b[o] > 'Z' || (o && b[o - 1])) continue;
            int n = 0;
            while (o + n < 0x300 && b[o + n] > 32 && b[o + n] < 127) n++;
            if (n >= 4 && o + n < 0x300 && !b[o + n] && len + n + 2 < 512)
                memcpy(names + len, b + o, n), len += n, names[len++] = ' ', names[len] = 0;
        }
    }
}
/* (the aiming names (the bow's and slingshot's, the hookshot's, the boomerang's), with an item on his button) */
int oot_names_aim(const char *names, int item) {
    return (strstr(names, " BowReLoadUpper ") || strstr(names, " BowChargeUpper ") || strstr(names, " BowShootUpper ") ||
            strstr(names, " HoldItem") || strstr(names, " Hookshot") || strstr(names, " FaceBattleBoomerang ")) && item;
}
static uint32_t assigned_item(void) {
    uint32_t item = 0;
    const OotDataMem m = oot_data_host_mem();
    oot_data_enum(&m, oot_game_childhood() ? "PlayerStatus.AssignableItem.Child" : "PlayerStatus.AssignableItem.Adult", &item);
    return item;
}
int oot_aim_boomerang(void) { return assigned_item() == oot_data_hash("Boomerang"); }
int oot_aim_mode(void) {
    char names[512];
    oot_link_names(names);
    const uint32_t item = assigned_item();
    static const char *const ranged[] = {"SlingShot", "Bow", "Hookshot", "Longshot", "Boomerang"};
    int is = 0;
    for (size_t i = 0; i < sizeof ranged / sizeof *ranged; i++) is |= item == oot_data_hash(ranged[i]);
    return oot_names_aim(names, is);
}

/* ---- the camera update f_804e48c0 where its position, target and up are chosen (d0-d2, d3-d5, s7 s16 s6; x19 the camera's
   state: nx2/oot_patches.py patch_camera) ---- */
int oot_camera_owned(Ctx *c) { return g_flat_fp || (g_aim_fp && oot_scene_camera(c->x[19]) == 1); }
void hos_oot_camera(Ctx *c) {
    const int sc = oot_scene_camera(c->x[19]);
    if (sc == 1) {   /* (the game's own view, before first person's: the aim's while it is steered) */
        double v[3], n = 0;
        for (int i = 0; i < 3; i++) v[i] = reg_d(c, 3 + i) - reg_d(c, i), n += v[i] * v[i];
        if (n > 1e-9) {
            g_view_up = asin(fmax(-1, fmin(1, v[1] / sqrt(n)))) * 180 / M_PI, g_view_at = now_ns();
            aim_to_update(v, sqrt(n));
        }
    }
    if (g_flat_fp) {
        flat_fp_camera(c);
        return;
    }
    if (sc != 2) oot_hold_facing_now();
    if (g_aim_fp && sc == 1) aim_fp_camera(c);
}
