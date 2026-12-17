/* (Triforce VR) Link's body in first person (vr_game.h): his arms on the hand controllers and his head hidden, VR_BODY "arms"
   (the VR tab's Body row; "hidden" keeps first person's fade of all of him, vr_game.c hide_link).

   - The arms: a two-bone IK per arm (upper arm, forearm, wrist) to where the controller is in the game's world
     (gpu/vk/vk_xr.cpp vk_xr_hands: the LOCAL space as the head's view maps it at the last camera update), the elbow toward a
     pole down, out and back, the hand turned as the controller is held. Written as the bones' local matrices right after
     the late bone pass f_8030a320 (nx2/oot_patches.py patch_after_anim: hos_oot_after_anim), the last to write them before
     the model's world matrices are made from them (f_801d7ac0); found with a guard-page watch on Arm_1_L's slot.
   - The head: its bone scaled to a thousandth and sunk into his chest (his hair's and hat's physics strands start there and
     keep their length; inside the body they are hidden), and the head's and shoulders' materials hidden the game's way
     (the model's part instance: find +0xd0, set visible +0x1c8, as OneshotModelSetMaterialVisible f_829837f0).

   Layouts (learned with dumps of the bones): a bone's local slot ([instance +0xf8] +0x18, 0x60 bytes a bone) and world
   entry ([instance +0xf8] +0x20, 64 bytes a bone, relative to the instance's origin at +0x2d0) are column-major 3x4 (the X,
   Y, Z axes, then the place), in metres; the arm bones run along their own +X on the left, -X on the right (upper arm
   0.236 m, forearm 0.245 m on adult Link); the model's +x is Link's left, +y up, +z ahead. A bone's id comes from
   f_801d3620(model, &name) (x8: {s16 part, s16 bone}); a local is set with f_80e6a110(model, &id, &matrix). Link's model:
   f_80994de0(actor). Ported from Ezra's Triforce VR mod (v0.4.0), 2026-11-19. */
#include "vr_game.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "../gpu/vk/vk_api.h"
#include "oot_body.h"
#include "oot_game.h"
#include "oot_right_handed.h"

const MkwVkXr *rx_xr(void);   /* (rx_backend.c) */

static const char *body_cfg(const char *key) {
    const MkwVkXr *x = rx_xr();
    return x && x->cfg ? x->cfg(key) : "";
}
static int body_arms(void) { return !strcmp(body_cfg("VR_BODY"), "arms"); }
/* the sword's hand in VR: the last two-grip draw's (VR_SWORD_HAND), else Controls' Right handed Link; 1 right */
static int vr_sword_right(void) {
    const char *live = body_cfg("VR_SWORD_HAND");
    return live[0] ? !strcmp(live, "right") : !strcmp(body_cfg("VR_HANDEDNESS"), "right");
}

/* Two-bone IK, all in the shoulder's parent's (the clavicle's) frame: L1 the upper arm's local, L2 the forearm's, L3 the
   wrist's. The wrist to T (clamped to the arm's reach, or both bones stretched alike up to `stretch` times), the elbow
   toward the pole P, and, when D (the controller's pointing) and N (its palm) are given, the hand turned as the controller
   is held, then by `off` in the hand's own frame. Only the rotations change (and the stretch); rest[] the bones' own
   lengths, the shortest seen, so a second pass in a frame cannot stretch a stretched arm. */
static void ik_arm(Xf *L1, Xf *L2, Xf *L3, const double T[3], const double P[3], const double *D, double side, const double *N,
                   M3 off, double stretch, const double rest[2]) {
    const double S[3] = {L1->m[0][3], L1->m[1][3], L1->m[2][3]};
    double t2[3] = {L2->m[0][3], L2->m[1][3], L2->m[2][3]}, t3[3] = {L3->m[0][3], L3->m[1][3], L3->m[2][3]};
    double a = v3_len(t2), b = v3_len(t3);
    if (a < 1e-4 || b < 1e-4) return;
    if (rest && rest[0] > 0.01 && rest[1] > 0.01) {   /* (back to the bones' own lengths first: idempotent passes) */
        for (int i = 0; i < 3; i++) t2[i] *= rest[0] / a, t3[i] *= rest[1] / b, L2->m[i][3] = t2[i], L3->m[i][3] = t3[i];
        a = rest[0], b = rest[1];
    }
    {   /* (a target past his reach stretches both bones alike, up to `stretch` times their length, so the hand still meets
           the controller: his arms are shorter than a player's) */
        const double dv0[3] = {T[0] - S[0], T[1] - S[1], T[2] - S[2]};
        const double reach = (a + b) * 0.995, d0 = v3_len(dv0);
        if (stretch > 1 && d0 > reach) {
            const double k = d0 / reach < stretch ? d0 / reach : stretch;
            for (int i = 0; i < 3; i++) t2[i] *= k, t3[i] *= k, L2->m[i][3] = t2[i], L3->m[i][3] = t3[i];
            a *= k, b *= k;
        }
    }
    M3 R1, R2, R3, Rn, tmp, R1t;
    m3_of(L1, R1), m3_of(L2, R2), m3_of(L3, R3);
    double dv[3] = {T[0] - S[0], T[1] - S[1], T[2] - S[2]};
    const double d = v3_len(dv);
    const double lo = fabs(a - b) + 0.01, hi = (a + b) * 0.995;
    if (d < 1e-6) return;
    const double dc = d < lo ? lo : d > hi ? hi : d;
    /* 1. the elbow's bend: the angle at the elbow that puts the wrist dc from the shoulder */
    double e[3], w[3], u[3], v[3], n[3];
    m3_v(R1, t2, e);   /* (the elbow, from the shoulder) */
    m3_mul(R1, R2, tmp);
    m3_v(tmp, t3, w);
    w[0] += e[0], w[1] += e[1], w[2] += e[2];   /* (the wrist, from the shoulder) */
    u[0] = -e[0], u[1] = -e[1], u[2] = -e[2];   /* (elbow to shoulder) */
    v[0] = w[0] - e[0], v[1] = w[1] - e[1], v[2] = w[2] - e[2];   /* (elbow to wrist) */
    v3_cross(u, v, n);
    if (!v3_norm(n)) {   /* (a straight arm: bend it in the plane of the arm and the pole) */
        v3_cross(u, P, n);
        if (!v3_norm(n)) return;
    }
    double cu = v3_dot(u, v) / (v3_len(u) * v3_len(v));
    cu = cu > 1 ? 1 : cu < -1 ? -1 : cu;
    double cd = (a * a + b * b - dc * dc) / (2 * a * b);
    cd = cd > 1 ? 1 : cd < -1 ? -1 : cd;
    m3_axis(n, acos(cd) - acos(cu), Rn);   /* (in the clavicle's frame, about the elbow) */
    m3_t(R1, R1t);
    m3_mul(Rn, R1, tmp), m3_mul(R1t, tmp, tmp), m3_mul(tmp, R2, R2);   /* (R2 = R1^T Rn R1 R2) */
    /* 2. the swing: the shoulder turned so the wrist lies along the way to the target */
    m3_mul(R1, R2, tmp);
    m3_v(tmp, t3, w);
    m3_v(R1, t2, e);
    w[0] += e[0], w[1] += e[1], w[2] += e[2];
    m3_between(w, dv, Rn);
    m3_mul(Rn, R1, R1);
    /* 3. the elbow turned about the shoulder-to-target line toward the pole */
    double ax[3] = {dv[0], dv[1], dv[2]};
    v3_norm(ax);
    m3_v(R1, t2, e);
    double ep[3], pp[3];
    const double de = v3_dot(e, ax), dp = v3_dot(P, ax);
    for (int i = 0; i < 3; i++) ep[i] = e[i] - ax[i] * de, pp[i] = P[i] - ax[i] * dp;
    if (v3_norm(ep) && v3_norm(pp)) {
        double cr[3];
        v3_cross(ep, pp, cr);
        m3_axis(ax, atan2(v3_dot(cr, ax), v3_dot(ep, pp)), Rn);
        m3_mul(Rn, R1, R1);
    }
    /* 4. the hand as the controller is held: its own axis (+X the left, -X the right) along D, its Z along the palm's facing
       on the left, against it on the right (the bones are mirrored), then `off` in the hand's own frame. Without N, only the
       least turn onto D. */
    if (D && N) {
        double x[3] = {side * D[0], side * D[1], side * D[2]}, z[3] = {side * N[0], side * N[1], side * N[2]}, y[3];
        if (v3_norm(x)) {
            const double dz = v3_dot(z, x);
            for (int i = 0; i < 3; i++) z[i] -= x[i] * dz;
            if (v3_norm(z)) {
                v3_cross(z, x, y);   /* (right-handed: x cross y = z) */
                M3 W = {{x[0], y[0], z[0]}, {x[1], y[1], z[1]}, {x[2], y[2], z[2]}}, R12, R12t;
                m3_mul(W, off, W);
                m3_mul(R1, R2, R12);
                m3_t(R12, R12t);
                m3_mul(R12t, W, R3);   /* (R1 R2 R3 = W: the hand's turn in the clavicle's frame) */
                D = NULL;
            }
        }
    }
    if (D) {
        M3 R12, R12t;
        m3_mul(R1, R2, R12);
        m3_mul(R12, R3, tmp);
        double h[3];
        m3_v(tmp, (double[3]){side, 0, 0}, h);
        m3_between(h, D, Rn);
        m3_t(R12, R12t);
        m3_mul(Rn, R12, tmp), m3_mul(R12t, tmp, tmp), m3_mul(tmp, R3, R3);   /* (R3 = R12^T Rn R12 R3) */
    }
    m3_set(L1, R1), m3_set(L2, R2), m3_set(L3, R3);
}

/* ---- Link's bones, found in his movement update (vr_body_lift) and cached ---- */
enum { OB_ROOT, OB_CLAV_L, OB_ARM1_L, OB_ARM2_L, OB_WRIST_L, OB_CLAV_R, OB_ARM1_R, OB_ARM2_R, OB_WRIST_R, OB_HEAD, OB_N };
static const char *const ob_names[OB_N] = {"Root",       "Clavicle_L", "Arm_1_L", "Arm_2_L", "Wrist_L",
                                           "Clavicle_R", "Arm_1_R",    "Arm_2_R", "Wrist_R", "Head"};
static struct {
    uint64_t actor, model, origin;   /* (origin: the instance's +0x2d0, the world entries' zero) */
    uint32_t id[OB_N];
    uint64_t slot[OB_N], world[OB_N];
    uint64_t neck_world;   /* (the head's parent, Neck: its world entry, for sinking the head; 0 if none) */
    uint64_t spine_world;  /* ((Triforce VR) his chest (the highest Spine_ bone): its world entry, the view's tilt; 0 if none */
    uint32_t weap_id[2];   /* ((Triforce VR) Weapon_L, Weapon_R: what his hands hold hangs from them; weap_slot 0 if none */
    uint64_t weap_slot[2], weap_world[2];
    uint64_t cap_world[7];   /* ((Triforce VR) the cap's physics bones Ph_Cap_1..7: their world entries, 0 for one not found */
    double rest[2][2];     /* (each arm's forearm and hand offsets' own lengths (side 0 left), the shortest seen) */
    int valid;
} ob;
static SRWLOCK ob_lock = SRWLOCK_INIT;
static void pose_cache(Ctx *c, uint64_t actor) {
    const uint64_t model = oot_call(c, 0x80994de0ULL, actor, 0, 0, 0);
    static int64_t tried;   /* (a model whose bones were not all found: looked at again every 2 s) */
    const int64_t now = hos_now_ns();
    if (model == ob.model && actor == ob.actor && (ob.valid || now - tried < 2000000000LL)) return;
    if (!TryAcquireSRWLockExclusive(&ob_lock)) return;
    tried = now;
    ob.valid = 0, ob.actor = actor, ob.model = model;
    int ok = model && plausible(model, 0x30);
    for (int i = 0; ok && i < OB_N; i++) {
        ok = bone_id(c, model, ob_names[i], &ob.id[i]);
        const uint64_t slot = ok ? bone_slot(c, model, ob.id[i]) : 0;
        ok = slot != 0;
        if (!ok) break;
        uint64_t inst = recomp_load64(c, recomp_load64(c, model + 0x28) + (int16_t)(ob.id[i] & 0xffff) * 8);
        inst = recomp_load64(c, inst);
        ob.slot[i] = slot;
        ob.world[i] = recomp_load64(c, recomp_load64(c, inst + 0xf8) + 0x20) + (uint64_t)(int16_t)(ob.id[i] >> 16) * 64;
        ob.origin = inst + 0x2d0;
        ok = plausible(ob.world[i], 64);
    }
    memset(ob.rest, 0, sizeof ob.rest);
    ob.neck_world = 0;
    for (int n = 0; n < 7; n++) {   /* (optional: the cap, collapsed into the hidden head in first person, cap_hide) */
        char name[16];
        uint32_t id;
        snprintf(name, sizeof name, "Ph_Cap_%d", n + 1);
        ob.cap_world[n] = 0;
        if (!ok || !bone_id(c, model, name, &id)) continue;
        uint64_t inst = recomp_load64(c, recomp_load64(c, model + 0x28) + (int16_t)(id & 0xffff) * 8);
        inst = recomp_load64(c, inst);
        const uint64_t w = recomp_load64(c, recomp_load64(c, inst + 0xf8) + 0x20) + (uint64_t)(int16_t)(id >> 16) * 64;
        if (plausible(w, 64)) ob.cap_world[n] = w;
    }
    for (int h = 0; h < 2; h++) {   /* (optional: the Bombchu turned in his hand, chu_turn) */
        ob.weap_slot[h] = 0;
        ob.weap_world[h] = 0;
        if (ok && bone_id(c, model, h ? "Weapon_R" : "Weapon_L", &ob.weap_id[h])) {
            ob.weap_slot[h] = bone_slot(c, model, ob.weap_id[h]);
            uint64_t inst = recomp_load64(c, recomp_load64(c, model + 0x28) + (int16_t)(ob.weap_id[h] & 0xffff) * 8);
            inst = recomp_load64(c, inst);
            const uint64_t w = recomp_load64(c, recomp_load64(c, inst + 0xf8) + 0x20) + (uint64_t)(int16_t)(ob.weap_id[h] >> 16) * 64;
            if (plausible(w, 64)) ob.weap_world[h] = w;
        }
    }
    for (int n = 0; ok && n < 3 && !ob.neck_world; n++) {   /* (optional: without it the head is only shrunk; Link has "Neck") */
        uint32_t nid;
        if (!bone_id(c, model, n == 0 ? "Neck" : n == 1 ? "Neck_2" : "Neck_1", &nid) || !bone_slot(c, model, nid)) continue;
        uint64_t inst = recomp_load64(c, recomp_load64(c, model + 0x28) + (int16_t)(nid & 0xffff) * 8);
        inst = recomp_load64(c, inst);
        const uint64_t w = recomp_load64(c, recomp_load64(c, inst + 0xf8) + 0x20) + (uint64_t)(int16_t)(nid >> 16) * 64;
        if (plausible(w, 64)) ob.neck_world = w;
    }
    ob.spine_world = 0;
    for (int n = 6; ok && n >= 0 && !ob.spine_world; n--) {   /* (the chest: the highest spine bone there is) */
        char name[16];
        uint32_t sid;
        snprintf(name, sizeof name, n ? "Spine_%d" : "Spine", n);
        if (!bone_id(c, model, name, &sid) || !bone_slot(c, model, sid)) continue;
        uint64_t inst = recomp_load64(c, recomp_load64(c, model + 0x28) + (int16_t)(sid & 0xffff) * 8);
        inst = recomp_load64(c, inst);
        const uint64_t w = recomp_load64(c, recomp_load64(c, inst + 0xf8) + 0x20) + (uint64_t)(int16_t)(sid >> 16) * 64;
        if (plausible(w, 64)) ob.spine_world = w, hos_log("vr: body: the chest's bone for the view's tilt: %s", name);
    }
    ob.valid = ok;
    hos_log("vr: body: Link %#llx, model %#llx: %s%s", (unsigned long long)actor, (unsigned long long)model,
            ok ? "bones found" : "bones not all found (the arms wait)", ok && !ob.neck_world ? " (no neck bone: the head not sunk)" : "");
    ReleaseSRWLockExclusive(&ob_lock);
}
static float ob_last[OB_N][12];   /* (each watched slot's matrix as the hook last left it) */
static int ob_owned[OB_N];
static int ob_unchanged(Ctx *c, int i) {   /* (the slot as the hook left it: the animation has not been back) */
    if (!ob_owned[i]) return 0;
    for (int k = 0; k < 12; k++)
        if (ld_f(c, ob.slot[i] + 0x20 + (k / 3) * 16 + (k % 3) * 4) != ob_last[i][k]) return 0;
    return 1;
}
static void ob_snap(Ctx *c, int i) {   /* (what the slot holds now, to tell the animation's next write) */
    for (int k = 0; k < 12; k++) ob_last[i][k] = ld_f(c, ob.slot[i] + 0x20 + (k / 3) * 16 + (k % 3) * 4);
    ob_owned[i] = 1;
}
static void ob_write(Ctx *c, int i, Xf *x) { bone_write(c, ob.model, ob.id[i], x->m); }

/* ---- the head's and shoulders' materials ---- */
/* (names from romfs Model/Player_Adult and Player_Child .bfres, whose meshes are named mesh__material; a name a model lacks
   is skipped. The hair and the cap are physics-driven bones the head's own bone does not carry: they stay at the eyes'
   height with the head sunk, so hiding them by material is the sure way. Adult: the cap is Hood_A (Mt_Vest) and Hood_B
   (Mt_Angin), with Feather (Mt_Feather) on it, which swung across the view running, turning and rolling (found with a
   watch of his bones in front of the eyes: the cap's Ph_Cap_1..7 came within 6-26 cm); the shoulders' cape, collar and belts
   (Mt_Angin_Acs*, Mt_Leater_Upper, Mt_Leather_Upper_Metal) sat at the view's lower edge. Young Link: the cap Head_Band
   (Mt_Cloth) and its knot, the collar Angin_Parts_Collar_R (Mt_Cloth_Parts), the feather, the shoulder belt).
   ((Triforce VR, 11-26) Only the head's own now: the adult's tunic is the cap's meshes (Hood_A Mt_Vest, Hood_B Mt_Angin), so
   hiding those hid his whole tunic; the cap goes by its bones instead (cap_hide). Young Link's back lacing (String_Back_1,
   Mt_Vest), collar and shoulder belt shown too, the tunic whole) */
static const char *const head_materials[] = {
    "Mt_Hairs",        "Mt_Face",         "Mt_Face_SoftEdge", "Mt_Face_Eyelid", "Mt_Eye_Outer", "Mt_Eye_Inner",
    "Mt_Eyelashes",    "Mt_Eyelashes_01", "Mt_Eyelashes_02",  "Mt_Eyelashes_03", "Mt_Eyeshadow", "Mt_EyeShadow_test",
    "Mt_Eyebrow",      "Mt_Teeth",        "Mt_Cloth",         "Mt_Cloth_Parts_AlphaMask", "Mt_Feather"};
/* hidden (want) or shown again: every part of Link's model, each material by name the first time; kept hidden after that by
   setting the same slots (part instance, its set method, the index) again at every update of Link, one call each (the game
   may show them again; redone a part at a time, what it showed stayed seen until its turn: flashing cloth) */
static void head_materials_set(Ctx *c, int want) {
    static int hidden;
    static uint64_t hidden_model;
    static struct { uint64_t inst, set; int32_t idx; } kept[64];
    static int n_kept;
    static SRWLOCK lock = SRWLOCK_INIT;   /* (two workers updating Link at once: one does it) */
    if (!ob.valid || (!want && !hidden)) return;
    if (!TryAcquireSRWLockExclusive(&lock)) return;
    if (want && hidden && hidden_model == ob.model && n_kept) {
        const uint64_t ksp = (c->x[31] - 256) & ~15ULL;
        for (int k = 0; k < n_kept; k++) {
            Ctx call = *c;
            call.x[31] = ksp - 64;
            oot_call(&call, kept[k].set, kept[k].inst, (uint64_t)kept[k].idx, 0, 0);
        }
        ReleaseSRWLockExclusive(&lock);
        return;
    }
    if (!want && hidden_model != ob.model) {   /* (another model since: nothing of ours on this one) */
        hidden = 0;
        ReleaseSRWLockExclusive(&lock);
        return;
    }
    const uint64_t parts = recomp_load64(c, ob.model + 0x28);
    const uint32_t nparts = recomp_load32(c, ob.model + 0x20);
    if (!plausible(parts, 8) || nparts == 0 || nparts > 16) {
        ReleaseSRWLockExclusive(&lock);
        return;
    }
    const uint64_t sp = (c->x[31] - 256) & ~15ULL;
    int done = 0;
    n_kept = 0;
    for (uint32_t part = 0; part < nparts; part++) {
        const uint64_t pp = recomp_load64(c, parts + part * 8);
        const uint64_t inst = plausible(pp, 8) ? recomp_load64(c, pp) : 0;
        if (!inst || !plausible(inst, 0x300)) continue;
        const uint64_t vt = recomp_load64(c, inst);
        if (vt < hos_image_base || vt >= hos_image_end) continue;
        const uint64_t find = recomp_load64(c, vt + 0xd0), set = recomp_load64(c, vt + 0x1c8);
        if (find < hos_image_base || find >= hos_image_end || set < hos_image_base || set >= hos_image_end) continue;
        for (unsigned i = 0; i < sizeof head_materials / sizeof *head_materials; i++) {
            const char *name = head_materials[i];
            const size_t n = strlen(name);
            for (size_t k = 0; k <= n; k++) recomp_store8_sp(c, sp + 16 + k, (uint8_t)name[k]);
            recomp_store64_sp(c, sp, sp + 16);
            Ctx call = *c;
            call.x[31] = sp - 64;
            const int32_t idx = (int32_t)oot_call(&call, find, inst, sp, 0, 0);
            if (idx < 0 || idx > 4096) continue;
            call = *c;
            call.x[31] = sp - 64;
            oot_call(&call, set, inst, (uint64_t)idx, want ? 0 : 1, 0);
            if (want && n_kept < 64) kept[n_kept].inst = inst, kept[n_kept].set = set, kept[n_kept].idx = idx, n_kept++;
            done++;
        }
    }
    static int logs;
    if (logs < 10) logs++, hos_log("vr: body: %d of his head's and shoulders' materials %s", done, want ? "hidden (first person)" : "shown again");
    hidden = want, hidden_model = ob.model;
    ReleaseSRWLockExclusive(&lock);
}

/* ---- what Link carries on his back, hidden in first person ---- */
/* (In first person the eyes stand where his head was, and what hangs on his back swung over his shoulders into the view
   jumping, rolling and running: the sheath, the quiver, and the sword and shield while put away (the Biggoron's Sword is
   longer than he is tall). Each is an actor of its own, drawn whatever Body says, so this applies to both. The sheaths and
   the quiver are hidden always, the sword and the shield while put away: drawn they are in his hands. Material names from
   romfs Model/Weapon_*.bfres, every mesh's: the Master Sword's grip wrap (Grip_Coart, Mt_Weapon_Sword_Master_Coat) left
   alone, a dark red strip swung up over his shoulder into the view jumping) */
#define BACK_MATS 8
static const struct { const char *prefix; int when_put_away; const char *mats[BACK_MATS]; } back_items[] = {
    {"Weapon_Sheath_", 0, {"Mt_Weapon_Sheath_Kokiri", "Mt_Weapon_Sheath_Master", "Mt_Weapon_Sheath_Biggoron", "Mt_Weapon_Sheath_Master_Dark",
                           "Mt_Player_Adult_Dark_Emc"}},
    {"Weapon_Lsheath_", 0, {"Mt_Weapon_Sheath_Biggoron"}},
    {"Weapon_Quiver_", 0, {"Mt_Leather", "Mt_Arrow_002"}},
    {"Weapon_Sword_", 1, {"Mt_Weapon_Sword_Biggoron", "Mt_Weapon_Sword_Master", "Mt_Weapon_Sword_Master_Metal", "Mt_Weapon_Sword_Master_Coat",
                          "Mt_Weapon_Sword_Master_Cav", "Mt_Weapon_Sword_Kokiri", "Mt_Weapon_Sword_Master_Dark", "Mt_Weapon_Sword_Master_Metal_Dark"}},
    {"Weapon_Shield_", 1, {"Mt_Weapon_Shield_Hylian", "Mt_Weapon_Shield_Mirror", "Mt_Weapon_Shield_Mirror_Sphere_Emc",
                           "Mt_Wespon_Shield_Mirror_Parts", "Mt_Body", "Mt_Weapon_Shield_Hylian_Dark", "Mt_Player_Adult_Dark_Emc"}},
    /* (what he wears is an actor of its own too, drawn over his own model (romfs Model/Armor_*.bfres): the Goron and Zora
       tunics bring their own hood, cape and belts, which flapped in front of the eyes as his own did (the Goron tunic's
       hood, Pg_Hood_low1 on Mt_Leather, the red strip seen jumping); hidden as his own are, the shirt and sleeves (Mt_Inner)
       kept for the arms. The Lens of Truth's glasses and young Link's masks sit on his face, at the eyes) */
    /* ((Triforce VR, 11-26) the tunic is the hood's meshes there too (romfs Model/Armor_Adult_*.bfres: Pg_Hood_low1 with the
       Goron vest and belts, the Zora's Hood_Base with its pattern): only the Zora's feather hidden; the hood goes by its cap's
       bones, as his own (cap_hide)) */
    {"Armor_Adult_Goron", 0, {NULL}},
    {"Armor_Adult_Zora", 0, {"Mt_Feather"}},
    {"Armor_Adult_GlassTruth", 0, {"Mt_GlassTruth", "Mt_Lenses", "Mt_LensesSpecular"}},
    {"Armor_Child_GlassTruth", 0, {"Mt_GlassTruth", "Mt_Lenses", "Mt_LensesSpecular"}},
    {"Armor_Child_Mask_", 0, {"Mt_Mask", "Mt_Body", "Mt_Body_AlphaMask", "Mt_Parts"}},
};
/* one material shown or hidden on every part of a model (part instance: find +0xd0, set +0x1c8); how many parts had it */
static int model_material_vis(Ctx *c, uint64_t model, const char *name, int visible) {
    if (!model || !plausible(model, 0x30)) return 0;
    const uint64_t parts = recomp_load64(c, model + 0x28);
    const uint32_t nparts = recomp_load32(c, model + 0x20);
    if (!plausible(parts, 8) || nparts == 0 || nparts > 16) return 0;
    const uint64_t sp = (c->x[31] - 256) & ~15ULL;
    const size_t n = strlen(name);
    int done = 0;
    for (uint32_t part = 0; part < nparts; part++) {
        const uint64_t pp = recomp_load64(c, parts + part * 8);
        const uint64_t inst = plausible(pp, 8) ? recomp_load64(c, pp) : 0;
        if (!inst || !plausible(inst, 0x300)) continue;
        const uint64_t vt = recomp_load64(c, inst);
        if (vt < hos_image_base || vt >= hos_image_end) continue;
        const uint64_t find = recomp_load64(c, vt + 0xd0), set = recomp_load64(c, vt + 0x1c8);
        if (find < hos_image_base || find >= hos_image_end || set < hos_image_base || set >= hos_image_end) continue;
        for (size_t k = 0; k <= n; k++) recomp_store8_sp(c, sp + 16 + k, (uint8_t)name[k]);
        recomp_store64_sp(c, sp, sp + 16);
        Ctx call = *c;
        call.x[31] = sp - 64;
        const int32_t idx = (int32_t)oot_call(&call, find, inst, sp, 0, 0);
        if (idx < 0 || idx > 4096) continue;
        call = *c, call.x[31] = sp - 64;
        oot_call(&call, set, inst, (uint64_t)idx, visible ? 1 : 0, 0);
        done++;
    }
    return done;
}
/* the sword and the shield drawn: the game's QueryPlayerIsEquipStateDrawnAny (evaluate f_82ae4c10) asks f_80f760a0(actor),
   which needs his equipment component ([actor +0x270] +0x200) and its drawn state (+0x358). 1 drawn, 0 put away, -1 not known */
static int weapons_drawn(Ctx *c, uint64_t actor) {
    const uint64_t comps = plausible(actor + 0x270, 8) ? recomp_load64(c, actor + 0x270) : 0;
    if (!comps || !plausible(comps + 0x358, 8) || !recomp_load64(c, comps + 0x200) || !recomp_load64(c, comps + 0x358)) return -1;
    return (int)(oot_call(c, 0x80f760a0ULL, actor, 0, 0, 0) & 1);
}
/* his weapons, from the game's list of actors ([link +0x1b0]: an entry each 0x60 bytes, its actor at +0x40; ~300 in use of
   1024), walked every 2 s (a weapon changed in the menu is found within that); each Link update each one's materials are
   hidden again while they should be (the game may show them again), and shown once when they should not */
#define WORN_MAX 16
static char sword_actor[48];   /* (the last walk's Weapon_Sword_* actor) */
const char *vr_body_sword(void) { return sword_actor; }
static volatile float sword_scale;   // drawn size over mesh size; 0 not known
float vr_body_sword_scale(void) { return sword_scale; }
static float model_scale(Ctx *c, uint64_t model) {
    const uint64_t parts = model && plausible(model + 0x28, 8) ? recomp_load64(c, model + 0x28) : 0;
    const uint64_t pp = plausible(parts, 8) ? recomp_load64(c, parts) : 0;
    const uint64_t inst = plausible(pp, 8) ? recomp_load64(c, pp) : 0;
    const uint64_t bones = inst && plausible(inst + 0xf8, 8) ? recomp_load64(c, inst + 0xf8) : 0;
    const uint64_t w = bones && plausible(bones + 0x20, 8) ? recomp_load64(c, bones + 0x20) : 0;
    if (!plausible(w, 64)) return 0;
    double s = 0;
    for (int col = 0; col < 3; col++) {
        double l = 0;
        for (int r = 0; r < 3; r++) l += (double)ld_f(c, w + col * 16 + r * 4) * ld_f(c, w + col * 16 + r * 4);
        s += sqrt(l) / 3;
    }
    return isfinite(s) ? (float)s : 0;
}
static volatile int weapon_drawn;   /* (the sword out, as hide_back_items last asked) */
static void armor_caps_find(Ctx *c, uint64_t list, const uint64_t *actors, int n);   /* (below, by cap_hide) */
static volatile int64_t armor_gone_at;
static void hide_back_items(Ctx *c, uint64_t link, int first_person) {
    static uint64_t found[WORN_MAX];
    static int n, hidden[WORN_MAX], logs, any_hidden;
    static int64_t walked_at;
    static SRWLOCK lock = SRWLOCK_INIT;   /* (two workers updating Link at once: one does it) */
    if (!first_person && !any_hidden) return;   /* (not first person and nothing of ours hidden: no walk, nothing to do) */
    if (!TryAcquireSRWLockExclusive(&lock)) return;
    const int64_t now = hos_now_ns();
    /* (a tunic just gone: the next one looked for every 0.1 s for 3 s, its cap soon hidden too) */
    if (now - walked_at > (now - armor_gone_at < 3000000000LL ? 100000000LL : 2000000000LL)) {
        walked_at = now;
        const uint64_t list = plausible(link + 0x1b0, 8) ? recomp_load64(c, link + 0x1b0) : 0;
        uint64_t got[WORN_MAX];
        int m = 0;
        char name[48];
        for (int i = 0; plausible(list, 1024 * 0x60) && i < 1024 && m < WORN_MAX; i++) {
            const uint64_t w = recomp_load64(c, list + (uint64_t)i * 0x60 + 0x40);
            if (!w || !plausible(w, 0x40) || recomp_load64(c, w) != 0x84b45e18ULL || !actor_name(c, w, name)) continue;
            if (!strncmp(name, "Weapon_Sword_", 13)) snprintf(sword_actor, sizeof sword_actor, "%s", name);
            for (unsigned k = 0; k < sizeof back_items / sizeof *back_items; k++)
                if (!strncmp(name, back_items[k].prefix, strlen(back_items[k].prefix))) {
                    got[m++] = w;
                    break;
                }
        }
        int changed = m != n;
        for (int i = 0; !changed && i < m; i++) changed = got[i] != found[i];
        armor_caps_find(c, list, got, m);
        if (changed) {
            for (int i = 0; i < m; i++) hidden[i] = -1;
            memcpy(found, got, sizeof got[0] * m), n = m;
            if (logs < 20) logs++, hos_log("vr: body: %d things he carries or wears found (weapons, tunic, glasses, mask)", m);
        }
    }
    const int drawn = first_person ? weapons_drawn(c, link) : -1;
    weapon_drawn = drawn == 1;
    any_hidden = 0;
    for (int i = 0; i < n; i++) {
        char name[48];
        if (!plausible(found[i], 0x40) || recomp_load64(c, found[i]) != 0x84b45e18ULL || !actor_name(c, found[i], name)) continue;
        int kind = -1;
        for (unsigned k = 0; k < sizeof back_items / sizeof *back_items; k++)
            if (!strncmp(name, back_items[k].prefix, strlen(back_items[k].prefix))) kind = (int)k;
        if (kind < 0) continue;
        const int is_sword = !strcmp(name, sword_actor);
        uint64_t model = is_sword ? oot_call(c, 0x80994de0ULL, found[i], 0, 0, 0) : 0;
        if (is_sword) {
            const float s = model_scale(c, model);
            static float told;
            if (s > 0 && fabsf(s - told) > 0.02f && logs < 40) logs++, told = s, hos_log("vr: body: %s drawn at %.3f of its mesh's size", name, s);
            sword_scale = s;
        }
        // young Link never holds the Hylian Shield: it stays on his back
        const int back_only = vr_game_childhood() && strstr(name, "Shield_Hylian") != NULL;
        const int hide = first_person && (!back_items[kind].when_put_away || drawn == 0 || back_only);
        any_hidden |= hide;
        if (!hide && hidden[i] == 0) continue;   /* (shown already: nothing to do) */
        if (!model) model = oot_call(c, 0x80994de0ULL, found[i], 0, 0, 0);
        int done = 0;
        for (int k = 0; k < BACK_MATS && back_items[kind].mats[k]; k++) done += model_material_vis(c, model, back_items[kind].mats[k], !hide);
        if (hide != hidden[i] && logs < 40)
            logs++, hos_log("vr: body: %s %s (%d materials)", name, hide ? "hidden (first person)" : "shown", done);
        hidden[i] = hide;
    }
    ReleaseSRWLockExclusive(&lock);
}

/* ((Triforce VR) a Bombchu out: turned upside down in his hand (a half turn about the hand's side-to-side axis, its bone's parent's x),
   so held overhead it is upside down and only lowered to the ground is it upright, set down there to steer (let go overhead it runs
   off to the side). The mirror turns it in its own pass (ma_part_mirror), without it chu_turn */
#define CHU_TURN_DEG 180.0
static volatile int chu_turn_on, chu_axes_learning;
/* (the axis turned about: Link's side-to-side as the game's own hold has it (the Bombchu upright, facing ahead), in each hand bone's
   own frame, learnt while that hold shows: chu_axis without the mirror, chu_axis_mm the mirrored pose's) */
static double chu_axis[2][3] = {{1, 0, 0}, {1, 0, 0}}, chu_axis_mm[2][3] = {{1, 0, 0}, {1, 0, 0}};
/* (and its up, his root's y there, the same way: the Bombchu slid CHU_SLIDE toward its own bottom, so his hands hold it higher up
   than the game's hold (turned over, its body otherwise reaches back into the head)) */
#define CHU_SLIDE 0.30
static double chu_up[2][3] = {{0, 1, 0}, {0, 1, 0}}, chu_up_mm[2][3] = {{0, 1, 0}, {0, 1, 0}};
static void axis_in(M3 bone, const double side[3], double out[3]) {   /* (side, a direction, in the bone's own frame) */
    M3 t;
    m3_t(bone, t);
    m3_v(t, side, out);
    v3_norm(out);
}

static __thread int arms_forced;   /* ((Triforce VR) the world pass's arms call while aiming: past the "unchanged" check */
/* ((Triforce VR) the world pass holds ob_lock (then ma_lock) across the arms' hook it calls and the mirror after it: the hook
   then neither tries for the lock nor lets it go */
static __thread int ob_held;
static void ob_unlock(void) {
    if (!ob_held) ReleaseSRWLockExclusive(&ob_lock);
}

/* ((Triforce VR) the Goron or Zora tunic worn (an actor of its own over his model): its cap's physics bones (Ph_Cap_1..7)
   and its model's origin, for cap_hide; looked for at each walk of what he carries (hide_back_items). With them what shows
   the tunic is still there (its place in his list, its model, each bone's part), asked before every write: a tunic changed in
   the menu is deleted at once, its memory given to something else */
static struct {
    uint64_t world[7], part[7], inst[7];   /* (part: where the part's instance is read from) */
    uint32_t id[7];
    uint64_t origin, actor, slot, model;
} armor_cap;
static SRWLOCK armor_lock = SRWLOCK_INIT;
static volatile int64_t armor_gone_at;   /* (when the tunic was last seen gone: its successor looked for often a while) */
static int armor_cap_there(Ctx *c) {
    if (!plausible(armor_cap.slot, 8) || recomp_load64(c, armor_cap.slot) != armor_cap.actor || !plausible(armor_cap.actor, 0x330) ||
        recomp_load64(c, armor_cap.actor) != 0x84b45e18ULL || oot_call(c, 0x80994de0ULL, armor_cap.actor, 0, 0, 0) != armor_cap.model)
        return 0;
    for (int n = 0; n < 7; n++) {
        if (!armor_cap.world[n]) continue;
        const uint64_t inst = armor_cap.inst[n];
        if (!plausible(armor_cap.part[n], 8) || recomp_load64(c, armor_cap.part[n]) != inst || !plausible(inst, 0x300)) return 0;
        const uint64_t bones = recomp_load64(c, inst + 0xf8);
        if (!plausible(bones + 0x20, 8) || !plausible(armor_cap.world[n], 64) ||
            recomp_load64(c, bones + 0x20) + (uint64_t)(int16_t)(armor_cap.id[n] >> 16) * 64 != armor_cap.world[n])
            return 0;
    }
    return 1;
}
static void armor_caps_find(Ctx *c, uint64_t list, const uint64_t *actors, int n) {
    AcquireSRWLockExclusive(&armor_lock);
    memset(&armor_cap, 0, sizeof armor_cap);
    char name[48];
    for (int i = 0; i < n; i++) {
        if (!plausible(actors[i], 0x330) || !actor_name(c, actors[i], name) || strncmp(name, "Armor_Adult_", 12) ||
            (strncmp(name + 12, "Goron", 5) && strncmp(name + 12, "Zora", 4)))
            continue;
        const uint64_t model = oot_call(c, 0x80994de0ULL, actors[i], 0, 0, 0);
        if (!plausible(model, 0x30)) continue;
        uint64_t slot = 0;
        for (int k = 0; k < 1024 && !slot; k++)
            if (recomp_load64(c, list + (uint64_t)k * 0x60 + 0x40) == actors[i]) slot = list + (uint64_t)k * 0x60 + 0x40;
        if (!slot) continue;
        for (int k = 0; k < 7; k++) {
            char bone[16];
            uint32_t id;
            snprintf(bone, sizeof bone, "Ph_Cap_%d", k + 1);
            if (!bone_id(c, model, bone, &id)) continue;
            const uint64_t parts = recomp_load64(c, model + 0x28) + (int16_t)(id & 0xffff) * 8;
            const uint64_t part = plausible(parts, 8) ? recomp_load64(c, parts) : 0;
            const uint64_t inst = plausible(part, 8) ? recomp_load64(c, part) : 0;
            const uint64_t bones = plausible(inst, 0x300) ? recomp_load64(c, inst + 0xf8) : 0;
            if (!plausible(bones + 0x20, 8)) continue;
            const uint64_t w = recomp_load64(c, bones + 0x20) + (uint64_t)(int16_t)(id >> 16) * 64;
            if (!plausible(w, 64)) continue;
            armor_cap.world[k] = w, armor_cap.part[k] = part, armor_cap.inst[k] = inst, armor_cap.id[k] = id;
            armor_cap.origin = inst + 0x2d0;
        }
        armor_cap.actor = actors[i], armor_cap.slot = slot, armor_cap.model = model;
        break;
    }
    ReleaseSRWLockExclusive(&armor_lock);
}
/* ((Triforce VR) his cap in first person with his head hidden: its physics bones (Ph_Cap_1..7, which the head's own bone does
   not carry) given the head's world entry, shrunk and sunk, so the cap goes with it and the tunic of the same meshes stays.
   After his skeleton's world pass, as the things he holds are placed (mirror_attach) */
static void cap_hide(Ctx *c) {
    if (!ob.valid || !vr_first_person_now() || !body_arms() || !plausible(ob.world[OB_HEAD], 64)) return;
    /* (the cache still Link's, as the arms' hook asks: never write a freed model) */
    if (!plausible(ob.actor, 0x330) || recomp_load64(c, ob.actor) != 0x84b45e18ULL || oot_call(c, 0x80994de0ULL, ob.actor, 0, 0, 0) != ob.model) return;
    uint32_t head[16];
    for (int k = 0; k < 16; k++) head[k] = recomp_load32(c, ob.world[OB_HEAD] + (uint64_t)k * 4);
    for (int n = 0; n < 7; n++)
        if (ob.cap_world[n] && plausible(ob.cap_world[n], 64))
            for (int k = 0; k < 16; k++) recomp_store32_sp(c, ob.cap_world[n] + (uint64_t)k * 4, head[k]);
    /* (the tunic's cap the same, its place moved from his model's origin to the tunic's) */
    if (!TryAcquireSRWLockExclusive(&armor_lock)) return;
    if (armor_cap.origin && !armor_cap_there(c)) {
        memset(&armor_cap, 0, sizeof armor_cap);
        armor_gone_at = hos_now_ns();
        static int logs;
        if (logs < 20) logs++, hos_log("vr: body: the tunic he wore is gone: its cap let go, the next one looked for");
    }
    if (armor_cap.origin && plausible(ob.origin, 12)) {
        float at[3];
        for (int k = 0; k < 3; k++) {
            float hp;
            memcpy(&hp, &head[12 + k], 4);
            at[k] = (float)(hp + ld_f(c, ob.origin + (uint64_t)k * 4) - ld_f(c, armor_cap.origin + (uint64_t)k * 4));
        }
        for (int n = 0; n < 7; n++)
            if (armor_cap.world[n]) {
                for (int k = 0; k < 12; k++) recomp_store32_sp(c, armor_cap.world[n] + (uint64_t)k * 4, head[k]);
                for (int k = 0; k < 3; k++) st_f(c, armor_cap.world[n] + 48 + (uint64_t)k * 4, at[k]);
                recomp_store32_sp(c, armor_cap.world[n] + 60, head[15]);
            }
    }
    ReleaseSRWLockExclusive(&armor_lock);
}

/* ((Triforce VR) the trade item last placed in his hand, and when (vr_body_held_quest) */
static char quest_name[48];
static int64_t quest_at;
int vr_body_held_quest(char out[48]) {
    if (hos_now_ns() - __atomic_load_n(&quest_at, __ATOMIC_ACQUIRE) > 400000000LL) return 0;
    snprintf(out, 48, "%s", quest_name);
    return out[0] != 0;
}

static struct { float m[24]; int ok; int64_t at; } bones_pub[2];
static int bones_pub_i;
static void hand_bones_publish(Ctx *c, const MkwVkXr *x) {
    float m[24];
    const int ok = oot_rh_hand_worlds(c, m);
    x->hand_bones(m, ok);
    {   /* (for vr_physics.c on other threads: two copies, the one last written named by an index set after it) */
        const int next = __atomic_load_n(&bones_pub_i, __ATOMIC_RELAXED) ^ 1;
        memcpy(bones_pub[next].m, m, sizeof m), bones_pub[next].ok = ok, bones_pub[next].at = hos_now_ns();
        __atomic_store_n(&bones_pub_i, next, __ATOMIC_RELEASE);
    }
}
/* (Triforce VR) Weapon_L's and Weapon_R's world matrices as hand_bones_publish last gave them (rows of a 3x4, metres):
   bits of the ones known, 0 none or older than 0.2 s */
int vr_body_hand_bones(float m[24]) {
    const int i = __atomic_load_n(&bones_pub_i, __ATOMIC_ACQUIRE);
    if (hos_now_ns() - bones_pub[i].at > 200000000LL) return 0;
    memcpy(m, bones_pub[i].m, sizeof bones_pub[i].m);
    return bones_pub[i].ok;
}

static void rh_hooks(void);
void vr_body_lift(Ctx *c, uint64_t actor) {
    static int hooked;
    if (!hooked) hooked = 1, rh_hooks();
    const MkwVkXr *x = rx_xr();
    if (!x || !x->hands || !x->active) return;
    vr_link_updated();
    const int on = x->active();   /* (no session: no bones looked for; what was hidden is shown again) */
    if (on) pose_cache(c, actor);
    const int fp = on && vr_first_person_now() && !vr_game_paused();   /* ((Triforce VR) the menus show him whole) */
    head_materials_set(c, fp && body_arms());
    hide_back_items(c, actor, fp);
    if (on && x->hand_bones) hand_bones_publish(c, x);
}

/* (the One-Euro filter (Casiez, Roussel, Vogel 2012) on a 3-vector, in place: a low-pass whose cut-off rises with the
   speed: min_cut Hz when still, plus beta per unit a second of movement; the speed itself low-passed at 1 Hz. A gap
   (dt not between 1 ms and 0.2 s) starts it again) */
typedef struct { double x[3], dx[3]; int init; } Euro;
static void euro3(Euro *f, double v[3], double dt, double min_cut, double beta) {
    if (f->init && dt >= 0 && dt < 0.002) {   /* (a second pass in the same frame: this frame's value again) */
        memcpy(v, f->x, sizeof f->x);
        return;
    }
    if (!f->init || dt > 0.2) {
        memcpy(f->x, v, sizeof f->x), memset(f->dx, 0, sizeof f->dx), f->init = 1;
        return;
    }
    const double pi2 = 6.283185307179586;
    const double ad = 1.0 / (1.0 + 1.0 / (pi2 * 1.0 * dt));
    double speed = 0;
    for (int k = 0; k < 3; k++) {
        f->dx[k] += ad * ((v[k] - f->x[k]) / dt - f->dx[k]);
        speed += f->dx[k] * f->dx[k];
    }
    const double a = 1.0 / (1.0 + 1.0 / (pi2 * (min_cut + beta * sqrt(speed)) * dt));
    for (int k = 0; k < 3; k++) f->x[k] += a * (v[k] - f->x[k]), v[k] = f->x[k];
}

/* the hand's grip: turned -90 degrees about its palm's axis, so what it holds stands out of the fist as from a held
   controller (without it the sword and the shield, which Link holds across his fist, pointed back at the player) */
#define HAND_GRIP_DEG (-90.0)
/* the hands' distance on a two-handed hilt (metres) */
#define HILT_SPACING 0.10
/* ((Triforce VR) what both hands hold, as the game's own animation holds it (Link left-handed, the mirror off): the holding
   (left) wrist's turn in his root's frame (rows), the other (right) wrist's place in the holding wrist's frame (metres), and
   its turn in that frame (rows). In VR the thing points from the holding hand's controller to the other's, the holding wrist
   turned the least from the game's hold that does it, and the other wrist set where the game has it on the thing */
typedef struct { double L[9], o[3], R[9]; } Grip;
/* (generated from vr_research/hand_capture/*.txt, 2026-11-26: Link hidden, the mirror off, the game's own hold) */
static const Grip GRIP_BIGGORON_CHILD = {{0.3071, -0.3371, -0.8900, -0.9143, 0.1550, -0.3742, 0.2641, 0.9286, -0.2606}, {-0.1372, 0.1506, 0.3991}, {-0.8102, -0.2075, -0.5483, -0.2055, -0.7753, 0.5972, -0.5490, 0.5965, 0.5855}};
static const Grip GRIP_STICK_CHILD = {{-0.2794, 0.3076, -0.9096, 0.1452, 0.9499, 0.2767, 0.9491, -0.0548, -0.3101}, {0.0188, -0.0655, 0.0932}, {-0.8138, -0.1347, 0.5653, 0.0676, -0.9881, -0.1381, 0.5772, -0.0742, 0.8132}};
static const Grip GRIP_BIGGORON_ADULT = {{-0.3929, 0.4328, -0.8114, -0.0885, 0.8605, 0.5018, 0.9153, 0.2689, -0.2998}, {0.0511, -0.2393, 0.1344}, {-0.7637, 0.0385, 0.6445, -0.0131, -0.9989, 0.0442, 0.6455, 0.0253, 0.7633}};
static const Grip GRIP_HAMMER_ADULT = {{0.0503, 0.2819, 0.9581, -0.9330, -0.3290, 0.1459, 0.3564, -0.9012, 0.2465}, {0.0151, -0.5284, -0.0191}, {-0.3324, 0.0127, -0.9431, 0.0052, -0.9999, -0.0153, -0.9431, -0.0100, 0.3323}};
/* ((Triforce VR) something of the world's carried: its hold as the game's lift leaves his hands on it, learnt while it lifts; a
   Bombchu's or a bomb's (chu_grip) as the game holds it out, learnt the moment after it is taken out */
static Grip carry_grip, chu_grip;
static int carry_ok, chu_ok;
static int chu_pending;   /* (a Bombchu's hold being learnt: the game's arms held still then are not "unchanged", or it never ends) */
static void grip_learn(Ctx *c, Grip *g, int *ok, const char *what) {
    Xf rt, wl, wr;
    const MaPart *mp = oot_rh_part0();
    const int br = (int16_t)(ob.id[OB_ROOT] >> 16), bl = (int16_t)(ob.id[OB_WRIST_L] >> 16), bw = (int16_t)(ob.id[OB_WRIST_R] >> 16);
    if (oot_rh_on()) {   /* (mirrored: the animation's own pose, as the arms are written) */
        if (!mp->written || br < 0 || bl < 0 || bw < 0 || br >= mp->n || bl >= mp->n || bw >= mp->n) return;
        rt = mp->Mo[br], wl = mp->Mo[bl], wr = mp->Mo[bw];
    } else
        xf_load(c, ob.world[OB_ROOT], &rt), xf_load(c, ob.world[OB_WRIST_L], &wl), xf_load(c, ob.world[OB_WRIST_R], &wr);
    M3 Rr, Rl, Rw, T, A;
    m3_of(&rt, Rr), m3_of(&wl, Rl), m3_of(&wr, Rw);
    double d[3] = {wr.m[0][3] - wl.m[0][3], wr.m[1][3] - wl.m[1][3], wr.m[2][3] - wl.m[2][3]}, o[3];
    m3_t(Rl, T), m3_v(T, d, o);
    const double apart = sqrt(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
    if (!(apart > 0.05 && apart < 0.8)) return;
    m3_mul(T, Rw, A);
    for (int i = 0; i < 9; i++) g->R[i] = A[i / 3][i % 3];
    m3_t(Rr, T), m3_mul(T, Rl, A);
    for (int i = 0; i < 9; i++) g->L[i] = A[i / 3][i % 3];
    memcpy(g->o, o, sizeof o);
    if (!*ok && what) hos_log("vr: body: %s: his hands' hold learnt from the game's (%.2f m apart)", what, apart);
    *ok = 1;
}
/* (the Bombchu taken out: his arms the game's this long, its hold the one with his hands closest together (both on it) */
#define CHU_LEARN_NS 700000000LL
/* (1: both hands hold and aim it (the game's hold turned onto the controllers' line, tipped by both controllers' pointing);
   0: the hand that took it out holds it as one-handed, the other only put on it) */
#define CHU_BOTH_AIM 1
/* (without the mirror: both hands' bones written turned, the animation's own kept and put back when none is out) */
static void chu_learn_axes(Ctx *c) {   /* (without the mirror: from the world entries as the game's hold left them) */
    Xf rt, w;
    xf_load(c, ob.world[OB_ROOT], &rt);
    double side[3] = {rt.m[0][0], rt.m[1][0], rt.m[2][0]}, up[3] = {rt.m[0][1], rt.m[1][1], rt.m[2][1]};
    if (!v3_norm(side) || !v3_norm(up)) return;
    for (int h = 0; h < 2; h++) {
        if (!ob.weap_world[h]) continue;
        xf_load(c, ob.weap_world[h], &w);
        M3 R;
        m3_of(&w, R);
        axis_in(R, side, chu_axis[h]);
        axis_in(R, up, chu_up[h]);
    }
}
static void chu_turn(Ctx *c, int on) {
    static float orig[2][12], wrote[2][12];
    static int turned[2];
    for (int h = 0; h < 2; h++) {
        if (!ob.weap_slot[h]) continue;
        const uint64_t a = ob.weap_slot[h] + 0x20;
        float now[12];
        for (int k = 0; k < 12; k++) now[k] = ld_f(c, a + (k / 3) * 16 + (k % 3) * 4);
        const int ours = turned[h] && !memcmp(now, wrote[h], sizeof now);   /* (still as written here: the animation not back) */
        if (!ours) memcpy(orig[h], now, sizeof now), turned[h] = 0;
        if (!on && !ours) continue;
        Xf x;
        for (int r = 0; r < 3; r++)
            for (int k = 0; k < 4; k++) x.m[r][k] = orig[h][k * 3 + r];
        if (on) {
            M3 R, T;
            m3_of(&x, R);
            m3_axis(chu_axis[h], CHU_TURN_DEG * 3.14159265358979 / 180, T);
            m3_mul(R, T, R);
            m3_set(&x, R);
            double d[3];   /* (slid toward its own bottom, CHU_SLIDE: its up in the parent's frame, R chu_up) */
            m3_v(R, chu_up[h], d);
            for (int r = 0; r < 3; r++) x.m[r][3] -= CHU_SLIDE * d[r];
        }
        bone_write(c, ob.model, ob.weap_id[h], x.m);
        if (on) for (int k = 0; k < 12; k++) wrote[h][k] = ld_f(c, a + (k / 3) * 16 + (k % 3) * 4);
        turned[h] = on;
    }
}
/* the head sunk this far into the chest (metres), in the neck's frame */
#define HEAD_SINK 0.25

static struct {
    volatile uint32_t seq;
    int64_t at[2];
    float p[2][3][3];   // world: shoulder, elbow, wrist
} arm_pub;
static void arm_publish(int s, const double j[3][3]) {
    __atomic_add_fetch(&arm_pub.seq, 1, __ATOMIC_ACQ_REL);
    for (int i = 0; i < 3; i++)
        for (int k = 0; k < 3; k++) arm_pub.p[s][i][k] = (float)j[i][k];
    arm_pub.at[s] = hos_now_ns();
    __atomic_add_fetch(&arm_pub.seq, 1, __ATOMIC_ACQ_REL);
}
int vr_body_arm_joints(float p[2][3][3], int ok[2]) {
    for (int tries = 0; tries < 4; tries++) {
        const uint32_t s0 = __atomic_load_n(&arm_pub.seq, __ATOMIC_ACQUIRE);
        if (s0 & 1) continue;
        int64_t at[2];
        memcpy(p, arm_pub.p, sizeof arm_pub.p), memcpy(at, arm_pub.at, sizeof at);
        if (__atomic_load_n(&arm_pub.seq, __ATOMIC_ACQUIRE) != s0) continue;
        const int64_t now = hos_now_ns();
        for (int s = 0; s < 2; s++) ok[s] = at[s] && now - at[s] < 200000000LL;
        return ok[0] || ok[1];
    }
    return 0;
}
int vr_body_sword_right(void) { return vr_sword_right(); }

static volatile double neck_height;
static volatile double neck_rel[3];   /* ((Triforce VR) his neck from his feet, in the world's axes: first person's eyes on it */
static volatile int64_t neck_at;
static double spine_rot[9];   /* ((Triforce VR) his chest's rotation in the world, by rows, unit columns (spine_at) */
static volatile int64_t spine_at;
/* ((Triforce VR) vr_game.c: Link as his movement update found him, 0 before (the game's own pointer to him is filled later at a
   start from a file) */
uint64_t vr_body_link(void) { return ob.valid ? ob.actor : 0; }
/* ((Triforce VR) the hands' world places as the arms were last put on them (both tracked), for a throw's way: vr_body_throw_dir */
#define HAND_HIST 32
static struct { int64_t t; double p[6]; } hand_hist[HAND_HIST];
static volatile int hand_hist_n;
static void hand_hist_add(const double hand[6], int64_t t) {
    for (int k = 0; k < 6; k += 3)
        if (hand[k] == 0 && hand[k + 1] == 0 && hand[k + 2] == 0) return;
    const int i = hand_hist_n % HAND_HIST;
    hand_hist[i].t = t, memcpy(hand_hist[i].p, hand, sizeof hand_hist[i].p);
    hand_hist_n++;
}
/* both hands' mean motion over the last 120 ms, level (the world's x and z), the way something thrown goes; 0 if too little */
int vr_body_throw_dir(double out[3]) {
    const int n = hand_hist_n;
    if (n < 2) return 0;
    const int last = (n - 1) % HAND_HIST;
    int first = last;
    for (int k = 1; k < HAND_HIST && k < n; k++) {
        const int i = (n - 1 - k) % HAND_HIST;
        if (hand_hist[last].t - hand_hist[i].t > 120000000LL) break;
        first = i;
    }
    const double dt = (hand_hist[last].t - hand_hist[first].t) / 1e9;
    if (first == last || dt <= 0) return 0;
    for (int k = 0; k < 3; k++)
        out[k] = 0.5 * ((hand_hist[last].p[k] - hand_hist[first].p[k]) + (hand_hist[last].p[3 + k] - hand_hist[first].p[3 + k])) / dt;
    out[1] = 0;
    return out[0] * out[0] + out[2] * out[2] > 0.3 * 0.3;   /* (at least 0.3 m/s level) */
}
int vr_body_neck_height(double *height) {
    if (!neck_at || hos_now_ns() - neck_at > 200000000LL) return 0;
    *height = neck_height;
    return isfinite(*height);
}
int vr_body_spine(double r[9]) {
    if (!spine_at || hos_now_ns() - spine_at > 200000000LL) return 0;
    memcpy(r, spine_rot, sizeof spine_rot);
    return 1;
}
int vr_body_neck(double rel[3]) {
    if (!neck_at || hos_now_ns() - neck_at > 200000000LL) return 0;
    for (int i = 0; i < 3; i++) rel[i] = neck_rel[i];
    return isfinite(rel[0]) && isfinite(rel[1]) && isfinite(rel[2]) && fabs(rel[0]) < 3 && fabs(rel[1]) < 3 && fabs(rel[2]) < 3;
}

/* ---- ((Triforce VR) the fingers: on a hand that holds nothing, Finger_A (the thumb) to Finger_E (the little finger), three
   joints each, curled as that controller is held (vk_xr_fingers: each finger where the controller senses them (Index, Frame),
   else the thumb on a button or the stick, the index finger on the trigger, the others by the grip). Each joint turns from its rest pose about its own axis across the finger, found from the
   rest pose: the palm's side is where Weapon_ (in the fist) is, else the thumb. Written as the arms are, before the mirror
   (each side its mirrored controller); blended in and out over FG_FADE_NS. VR_FINGER_FLIP=1 curls the other way ---- */
#define FG_FADE_NS 150000000LL
static const double FG_DEG[2][3] = {{20, 40, 50}, {75, 95, 70}};   /* (the thumb's joints, a finger's, at a full curl) */
static struct {
    uint64_t model;
    int ok;
    int64_t tried;
    uint32_t id[2][5][3];
    uint64_t slot[2][5][3];
    Xf rest[2][5][3];
    double axis[2][5][3][3];   /* (each joint's curl axis in its own frame, unit) */
    double w[2];               /* (each side's blend now, 0 the animation's) */
    int64_t at;
} fg;
static int fg_res(Ctx *c, uint64_t model, uint32_t id, uint64_t *arr, int *n) {   /* (the bone's part's ResBone array) */
    const int part = (int16_t)(id & 0xffff);
    if (part < 0 || part >= (int)recomp_load32(c, model + 0x20)) return 0;
    uint64_t p = recomp_load64(c, model + 0x28);
    if (!plausible(p + part * 8, 8)) return 0;
    p = recomp_load64(c, p + part * 8);
    if (!plausible(p, 8)) return 0;
    const uint64_t inst = recomp_load64(c, p);
    if (!plausible(inst + 0xf8, 8)) return 0;
    const uint64_t bones = recomp_load64(c, inst + 0xf8);
    if (!plausible(bones, 8)) return 0;
    const uint64_t res = recomp_load64(c, bones);
    if (!plausible(res, 0x40)) return 0;
    *n = recomp_load16(c, res + 0x38), *arr = recomp_load64(c, res + 0x10);
    return *n > 0 && *n <= MA_BONES && plausible(*arr, (uint64_t)*n * 0x58);
}
static int fg_bind(Ctx *c, uint64_t arr, int n, int i, Xf *out) {   /* (bone i's rest frame in its skeleton's: its parents' rests) */
    Xf L;
    int chain[64], k = 0;
    for (int b = i; b >= 0 && k < 64; b = (int16_t)recomp_load16(c, arr + (uint64_t)b * 0x58 + 0x22)) {
        if (b >= n) return 0;
        chain[k++] = b;
    }
    xf_id(out);
    for (int j = k - 1; j >= 0; j--) ma_rest_local(c, arr + (uint64_t)chain[j] * 0x58, &L), xf_mul(out, &L, out);
    return 1;
}
static int fg_side(Ctx *c, uint64_t model, int s) {
    const char side = s ? 'R' : 'L';
    uint64_t arr = 0;
    int n = 0;
    Xf B[5][3];
    for (int f = 0; f < 5; f++)
        for (int j = 0; j < 3; j++) {
            char name[24];
            snprintf(name, sizeof name, "Finger_%c_%d_%c", 'A' + f, j + 1, side);
            if (!bone_id(c, model, name, &fg.id[s][f][j]) || !(fg.slot[s][f][j] = bone_slot(c, model, fg.id[s][f][j]))) return 0;
            if (!fg_res(c, model, fg.id[s][f][j], &arr, &n)) return 0;
            const int b = (int16_t)(fg.id[s][f][j] >> 16);
            if (b >= n || !fg_bind(c, arr, n, b, &B[f][j])) return 0;
            ma_rest_local(c, arr + (uint64_t)b * 0x58, &fg.rest[s][f][j]);
        }
    double dir[5][3], across[3], palm[3];
    for (int f = 0; f < 5; f++) {
        for (int k = 0; k < 3; k++) dir[f][k] = B[f][1].m[k][3] - B[f][0].m[k][3];
        if (!v3_norm(dir[f])) return 0;
    }
    for (int k = 0; k < 3; k++) across[k] = B[1][0].m[k][3] - B[4][0].m[k][3];
    v3_cross(dir[2], across, palm);
    if (!v3_norm(palm)) return 0;
    {   /* (which side of the knuckles the palm is: Weapon_ in the fist, else the thumb's tip) */
        double to[3] = {0, 0, 0}, sd = 0;
        char wn[16];
        uint32_t wid;
        snprintf(wn, sizeof wn, "Weapon_%c", side);
        Xf W;
        if (bone_id(c, model, wn, &wid) && fg_res(c, model, wid, &arr, &n) && fg_bind(c, arr, n, (int16_t)(wid >> 16), &W)) {
            for (int k = 0; k < 3; k++) to[k] = W.m[k][3] - B[2][0].m[k][3];
            sd = v3_dot(to, palm);
        }
        if (fabs(sd) < 0.002) {
            for (int k = 0; k < 3; k++) to[k] = B[0][2].m[k][3] - B[2][0].m[k][3];
            sd = v3_dot(to, palm);
        }
        if (sd < 0) palm[0] = -palm[0], palm[1] = -palm[1], palm[2] = -palm[2];
        if (body_cfg("VR_FINGER_FLIP")[0] == '1') palm[0] = -palm[0], palm[1] = -palm[1], palm[2] = -palm[2];
    }
    for (int f = 0; f < 5; f++) {
        double u[3];
        v3_cross(dir[f], palm, u);   /* (a turn about dir x palm takes the finger toward the palm) */
        if (!v3_norm(u)) return 0;
        for (int j = 0; j < 3; j++) {
            Xf inv;
            if (!xf_inv(&B[f][j], &inv)) return 0;
            xf_dir(&inv, u, fg.axis[s][f][j]);
            if (!v3_norm(fg.axis[s][f][j])) return 0;
        }
    }
    return 1;
}
static void fg_load(Ctx *c) {
    const int64_t now = hos_now_ns();
    if (fg.model == ob.model && (fg.ok || now - fg.tried < 2000000000LL)) return;
    fg.model = ob.model, fg.tried = now, fg.w[0] = fg.w[1] = 0;
    fg.ok = fg_side(c, ob.model, 0) && fg_side(c, ob.model, 1);
    hos_log("vr: body: the fingers %s", fg.ok ? "found (Finger_A..E, three joints each, both hands)" : "not found: the animation's");
}
static void fg_orthonormal(M3 R) {   /* (Gram-Schmidt on the columns, each keeping its length) */
    double c[3][3], len[3];
    for (int k = 0; k < 3; k++) {
        for (int r = 0; r < 3; r++) c[k][r] = R[r][k];
        len[k] = v3_len(c[k]);
    }
    v3_norm(c[0]);
    const double d = v3_dot(c[0], c[1]);
    for (int r = 0; r < 3; r++) c[1][r] -= d * c[0][r];
    v3_norm(c[1]);
    double z[3];
    v3_cross(c[0], c[1], z);
    if (v3_dot(z, c[2]) < 0) z[0] = -z[0], z[1] = -z[1], z[2] = -z[2];
    for (int r = 0; r < 3; r++) R[r][0] = c[0][r] * len[0], R[r][1] = c[1][r] * len[1], R[r][2] = z[r] * len[2];
}
/* side s's hand holds nothing (as posed before the mirror, Link left-handed: the left the sword's and the item's, the right
   the shield's) */
static int fg_free(int s) {
    const int held = vr_game_hand_held();
    if (vr_game_ocarina() || vr_game_showing_item() || vr_game_two_handed()) return 0;
    if (held == VR_HELD_HAMMER || held == VR_HELD_DEKU_STICK) return 0;   /* (both hands on it) */
    return s == 0 ? held == VR_HELD_NONE : held != VR_HELD_SWORD;
}
/* ((Triforce VR) the slingshot's stone gripped (vk_xr_sling_held): its pouch Ph_Belt (the bands and the seed hang from it) at
   the drawing hand, Link's hand (Weapon_L or _R) farther from the slingshot's Skl_Root, its parent; its turn the animation's.
   Written as locals at the slingshot's placing in his hand (mirror_attach), just before its world is made of them, through
   the frame before's world of Skl_Root. World entries are their instance's, relative to its origin (+0x2d0) */
static void sling_pouch(Ctx *c, int held, uint64_t bones) {
    static uint64_t model, inst, world, parent, slot, actor_was, band_slot[2][4];
    static uint32_t id, pid, band_id[2][4], arm_id[2];
    static int64_t looked;
    static int have_left;
    if (!held || !ob.valid) {
        have_left = 0;
        return;
    }
    const int64_t now = hos_now_ns();
    if (now - looked > 500000000LL || ob.actor != actor_was) {   /* (the slingshot found again twice a second) */
        looked = now, actor_was = ob.actor, model = 0;
        const uint64_t list = plausible(ob.actor + 0x1b0, 8) ? recomp_load64(c, ob.actor + 0x1b0) : 0;
        char name[48];
        for (int i = 0; plausible(list, 1024 * 0x60) && i < 1024 && !model; i++) {
            const uint64_t w = recomp_load64(c, list + (uint64_t)i * 0x60 + 0x40);
            if (!w || !plausible(w, 0x40) || recomp_load64(c, w) != 0x84b45e18ULL || !actor_name(c, w, name)) continue;
            if (strncmp(name, "Weapon_Range_SlingShot", 22)) continue;
            const uint64_t m = oot_call(c, 0x80994de0ULL, w, 0, 0, 0);
            if (!plausible(m, 0x30) || !bone_id(c, m, "Ph_Belt", &id) || !bone_id(c, m, "Skl_Root", &pid)) continue;
            const uint64_t parts = recomp_load64(c, m + 0x28);
            if (!plausible(parts + (uint64_t)(int16_t)(id & 0xffff) * 8, 8)) continue;
            inst = recomp_load64(c, recomp_load64(c, parts + (uint64_t)(int16_t)(id & 0xffff) * 8));
            if (!plausible(inst + 0xf8, 8) || !plausible(inst + 0x2d0, 12)) continue;
            world = recomp_load64(c, recomp_load64(c, inst + 0xf8) + 0x20) + (uint64_t)(int16_t)(id >> 16) * 64;
            parent = world + ((int64_t)(int16_t)(pid >> 16) - (int16_t)(id >> 16)) * 64;   /* (Skl_Root: the pouch's parent) */
            slot = bone_slot(c, m, id);
            static const char *const band[2][4] = {{"Ph_Belt_1_L", "Ph_String_1_L", "Ph_String_2_L", "Ph_String_3_L"},
                                                   {"Ph_Belt_1_R", "Ph_String_1_R", "Ph_String_2_R", "Ph_String_3_R"}};
            int bands = bone_id(c, m, "Arm_2_L", &arm_id[0]) && bone_id(c, m, "Arm_2_R", &arm_id[1]);
            for (int sd = 0; sd < 2; sd++)
                for (int j = 0; j < 4 && bands; j++)
                    bands = bone_id(c, m, band[sd][j], &band_id[sd][j]) && (band_slot[sd][j] = bone_slot(c, m, band_id[sd][j]));
            if (!bands) band_slot[0][0] = 0;
            if (plausible(world, 64) && slot) {
                model = m;
                static int told;
                if (!told++) hos_log("vr: body: the slingshot's pouch (Ph_Belt) found: it follows the drawing hand");
            }
        }
    }
    if (!model || !plausible(world, 64) || !plausible(parent, 64) || !slot) return;
    if (!plausible(inst + 0xf8, 8) || bones != recomp_load64(c, inst + 0xf8)) return;   /* (the slingshot's own world pass alone) */
    double so[3], lo[3], hand[2][3];
    for (int k = 0; k < 3; k++) so[k] = ld_f(c, inst + 0x2d0 + k * 4), lo[k] = ld_f(c, ob.origin + k * 4);
    /* (the drawing hand: the one farther from the slingshot's own bone, the other holds it) */
    Xf P, Pi, want, out;
    xf_load(c, parent, &P);
    int pull = -1;
    double farthest = -1;
    for (int h = 0; h < 2; h++) {
        if (!ob.weap_world[h]) return;
        Xf H;
        xf_load(c, ob.weap_world[h], &H);
        double d = 0;
        for (int k = 0; k < 3; k++) {
            hand[h][k] = H.m[k][3] + lo[k] - so[k];
            const double e = hand[h][k] - P.m[k][3];
            d += e * e;
        }
        if (d > farthest) farthest = d, pull = h;
    }
    if (!xf_inv(&P, &Pi)) return;
    xf_load(c, world, &want);
    for (int k = 0; k < 3; k++) want.m[k][3] = hand[pull][k];
    xf_mul(&Pi, &want, &out);
    bone_write(c, model, id, out.m);
    /* (each band straight from the pouch to its arm's tip: Ph_Belt_1 turned onto the tip, the three Ph_String bones straight
       on its x, their lengths stretched to reach it (moved, not scaled) */
    if (band_slot[0][0]) {
        Xf B, Bi;
        xf_mul(&P, &out, &B);
        if (xf_inv(&B, &Bi)) {
            const uint64_t base = world - (uint64_t)(int16_t)(id >> 16) * 64;
            for (int sd = 0; sd < 2; sd++) {
                Xf L1, A, Wd, loc;
                xf_load(c, band_slot[sd][0] + 0x20, &L1);
                xf_load(c, base + (uint64_t)(int16_t)(arm_id[sd] >> 16) * 64, &A);
                xf_mul(&B, &L1, &Wd);
                static const double seg[3] = {0.0939, 0.0735, 0.0828};   /* (Ph_String_1..3's lengths, the model's) */
                const double len = seg[0] + seg[1] + seg[2];
                double to[3], xw[3];
                for (int k = 0; k < 3; k++) to[k] = A.m[k][3] - Wd.m[k][3], xw[k] = Wd.m[k][0];
                const double dist = v3_len(to) / v3_len(xw);
                if (len < 1e-4 || dist < 1e-4) continue;
                M3 Q, R, Rn;
                m3_between(xw, to, Q);
                m3_of(&Wd, R);
                m3_mul(Q, R, Rn);
                m3_set(&Wd, Rn);
                xf_mul(&Bi, &Wd, &loc);
                /* (the animation's stretch of the bands, a scale kept apart from the local that writing the local leaves on: the
                   world the game made of the last frame's lengths over those lengths) */
                static double wrote[2], k_was[2] = {1, 1};
                double k = k_was[sd];
                if (have_left && wrote[sd] > 1e-4) {
                    Xf G0, G1;
                    xf_load(c, base + (uint64_t)(int16_t)(band_id[sd][0] >> 16) * 64, &G0);
                    xf_load(c, base + (uint64_t)(int16_t)(band_id[sd][1] >> 16) * 64, &G1);
                    double g[3] = {G1.m[0][3] - G0.m[0][3], G1.m[1][3] - G0.m[1][3], G1.m[2][3] - G0.m[2][3]};
                    const double m = v3_len(g) / wrote[sd];
                    if (m > 0.9 && m < 3) k = m;   /* (about 2.1 drawn; a grab's first frames, the animation's own still, read wild) */
                }
                k_was[sd] = k, wrote[sd] = seg[0] * dist / len / k;
                bone_write(c, model, band_id[sd][0], loc.m);
                for (int j = 1; j < 4; j++) {
                    Xf S = {{{1, 0, 0, seg[j - 1] * dist / len / k}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
                    bone_write(c, model, band_id[sd][j], S.m);
                }
            }
        }
    }
    have_left = 1;
}
/* ((Triforce VR) the bow's string gripped (vk_xr_sling_held): its middle (String_2_L and _R, on one point) at the drawing
   controller (the other than the one that took the bow out), no further from the string's rest (the middle of its ends,
   String_1_L and _R, the limbs' tips) than a full draw, and at rest while the hand is in front of it; Link's drawing hand kept
   on it (the arms' placing), past a full draw too, still turned with the controller. Written as locals
   at the bow's placing in his hand (mirror_attach), through the frame before's worlds of the limbs' tips; the animation's
   own stretch of the string, kept apart from the local as the slingshot's bands' is, measured and taken off. The nocked arrow
   (the one Item_Arrow_ placed in a hand) is placed from there to the grip (arrow_attach) */
/* (the controllers' places for Link's hands this frame, in the world, before any hold moves them: the bow's string follows
   the drawing hand's own, not his hand that it holds) */
static double ctrl_hand[2][3];
static int64_t ctrl_at;
static struct {
    uint64_t model, inst, worlds, actor_was;
    uint32_t grip, s1[2], s2[2];
    int pull;   /* (the controller drawing it) */
    uint64_t slot2[2];
    int64_t looked;
    int ok;
    double wrote[2], k[2];
    int n_arrows;
    uint64_t arrow_bones[32], arrow_inst[32];
    double nock[3], grip_at[3];   /* (this frame's, in the world: the arrow's) */
    int64_t at;
} bw;
static void bow_find(Ctx *c) {
    const int64_t now = hos_now_ns();
    if (now - bw.looked < 500000000LL && ob.actor == bw.actor_was) return;
    bw.looked = now, bw.actor_was = ob.actor, bw.ok = 0, bw.n_arrows = 0;
    const uint64_t list = plausible(ob.actor + 0x1b0, 8) ? recomp_load64(c, ob.actor + 0x1b0) : 0;
    char name[48];
    for (int i = 0; plausible(list, 1024 * 0x60) && i < 1024; i++) {
        const uint64_t w = recomp_load64(c, list + (uint64_t)i * 0x60 + 0x40);
        if (!w || !plausible(w, 0x40) || recomp_load64(c, w) != 0x84b45e18ULL || !actor_name(c, w, name)) continue;
        const int bow = !strncmp(name, "Weapon_Range_Bow", 16), arrow = !strncmp(name, "Item_Arrow_", 11);
        if (!bow && !(arrow && bw.n_arrows < 32)) continue;
        const uint64_t m = oot_call(c, 0x80994de0ULL, w, 0, 0, 0);
        if (!plausible(m, 0x30)) continue;
        const uint64_t parts = recomp_load64(c, m + 0x28);
        if (!plausible(parts, 8)) continue;
        const uint64_t inst = recomp_load64(c, recomp_load64(c, parts));
        if (!plausible(inst + 0xf8, 8) || !plausible(inst + 0x2d0, 12)) continue;
        if (arrow) {
            bw.arrow_bones[bw.n_arrows] = recomp_load64(c, inst + 0xf8), bw.arrow_inst[bw.n_arrows++] = inst;
            continue;
        }
        if (bw.ok || !bone_id(c, m, "Skl_Root", &bw.grip) || !bone_id(c, m, "String_1_L", &bw.s1[0]) ||
            !bone_id(c, m, "String_1_R", &bw.s1[1]) || !bone_id(c, m, "String_2_L", &bw.s2[0]) || !bone_id(c, m, "String_2_R", &bw.s2[1]))
            continue;
        bw.slot2[0] = bone_slot(c, m, bw.s2[0]), bw.slot2[1] = bone_slot(c, m, bw.s2[1]);
        bw.worlds = recomp_load64(c, recomp_load64(c, inst + 0xf8) + 0x20);
        if (!bw.slot2[0] || !bw.slot2[1] || !plausible(bw.worlds, 64 * 10)) continue;
        bw.model = m, bw.inst = inst, bw.ok = 1;
        static int told;
        if (!told++) hos_log("vr: body: the bow's string (String_2_L, _R) found: it follows the drawing hand");
    }
}
static void bone_pos(Ctx *c, uint64_t worlds, uint32_t id, double p[3]) {
    for (int k = 0; k < 3; k++) p[k] = ld_f(c, worlds + (uint64_t)(int16_t)(id >> 16) * 64 + 48 + k * 4);
}
static void bow_string(Ctx *c, int held, uint64_t bones) {
    if (!held || !ob.valid) {
        bw.at = 0, bw.wrote[0] = bw.wrote[1] = 0;
        return;
    }
    bow_find(c);
    if (!bw.ok || !plausible(bw.inst + 0xf8, 8) || bones != recomp_load64(c, bw.inst + 0xf8)) return;
    double so[3], g[3], t1[2][3], mid[3], back[3], hand[2][3];
    for (int k = 0; k < 3; k++) so[k] = ld_f(c, bw.inst + 0x2d0 + k * 4);
    bone_pos(c, bw.worlds, bw.grip, g);
    bone_pos(c, bw.worlds, bw.s1[0], t1[0]);
    bone_pos(c, bw.worlds, bw.s1[1], t1[1]);
    for (int k = 0; k < 3; k++) mid[k] = 0.5 * (t1[0][k] + t1[1][k]), back[k] = mid[k] - g[k];
    if (!v3_norm(back)) return;
    if (!ctrl_at || hos_now_ns() - ctrl_at > 200000000LL) return;
    int pull = -1;
    double farthest = -1;
    for (int h = 0; h < 2; h++) {   /* (else the controller farther from the grip draws) */
        double d = 0;
        for (int k = 0; k < 3; k++) hand[h][k] = ctrl_hand[h][k] - so[k], d += (hand[h][k] - g[k]) * (hand[h][k] - g[k]);
        if (d > farthest) farthest = d, pull = h;
    }
    {   /* (the hand that took the bow out holds it: the other draws, never the bow's own (its hand kept on the string would carry
           the bow back with it, and the grip with it, each frame further) */
        const MkwVkXr *x = rx_xr();
        const int by = x && x->held_by ? x->held_by() : -1;
        if (by == 0 || by == 1) pull = 1 - by;
    }
    bw.pull = pull;
    /* (a full draw: half the bow's length, its tips 1.094 of the model apart) */
    double tips[3] = {t1[0][0] - t1[1][0], t1[0][1] - t1[1][1], t1[0][2] - t1[1][2]}, v[3], target[3];
    const double most = 0.5 * v3_len(tips);
    for (int k = 0; k < 3; k++) v[k] = hand[pull][k] - mid[k];
    const double along = v3_dot(v, back), len = v3_len(v);
    for (int k = 0; k < 3; k++) target[k] = mid[k] + (along <= 0 ? 0 : v[k] * (len > most ? most / len : 1));
    for (int sd = 0; sd < 2; sd++) {
        Xf P, Pi, L;
        xf_load(c, bw.worlds + (uint64_t)(int16_t)(bw.s1[sd] >> 16) * 64, &P);
        if (!xf_inv(&P, &Pi)) return;
        if (bw.wrote[sd] > 1e-4) {   /* (the animation's stretch: the world the game made of the last frame's local over it) */
            double s2[3], e[3];
            bone_pos(c, bw.worlds, bw.s2[sd], s2);
            for (int k = 0; k < 3; k++) e[k] = s2[k] - P.m[k][3];
            const double m = v3_len(e) / bw.wrote[sd];
            if (m > 0.5 && m < 4) bw.k[sd] = m;
        }
        if (!(bw.k[sd] > 0)) bw.k[sd] = 1;
        xf_load(c, bw.slot2[sd] + 0x20, &L);
        double t[3];
        for (int r = 0; r < 3; r++) t[r] = (Pi.m[r][0] * target[0] + Pi.m[r][1] * target[1] + Pi.m[r][2] * target[2] + Pi.m[r][3]) / bw.k[sd];
        for (int r = 0; r < 3; r++) L.m[r][3] = t[r];
        bw.wrote[sd] = v3_len(t);
        bone_write(c, bw.model, bw.s2[sd], L.m);
    }
    for (int k = 0; k < 3; k++) bw.nock[k] = target[k] + so[k], bw.grip_at[k] = g[k] + so[k];
    bw.at = hos_now_ns();
}
/* the nocked arrow placed from the string's middle toward the grip, its own z (its length) along that line: its base matrix
   (x1, columns of 4) made so on the guest's stack and the placing run with it; 1 when done here */
static int arrow_attach(Ctx *c, uint64_t fn) {
    if (*oot_rh_placing() || !bw.at || hos_now_ns() - bw.at > 100000000LL) return 0;   /* (oot_rh_placing: our own run of the placing) */
    int i = 0;
    while (i < bw.n_arrows && bw.arrow_bones[i] != c->x[0]) i++;
    if (i == bw.n_arrows || !plausible(bw.arrow_inst[i] + 0x2d0, 12)) return 0;
    const uint64_t base = c->x[1];
    if (!plausible(base, 64)) return 0;
    double B[4][3], z[3], x[3], y[3], len[3];
    for (int k = 0; k < 4; k++)
        for (int r = 0; r < 3; r++) B[k][r] = ld_f(c, base + (uint64_t)(k * 16 + r * 4));
    for (int k = 0; k < 3; k++) len[k] = v3_len(B[k]);
    for (int r = 0; r < 3; r++) z[r] = bw.grip_at[r] - bw.nock[r], x[r] = B[0][r];
    if (!v3_norm(z)) return 0;
    const double dx = v3_dot(x, z);
    for (int r = 0; r < 3; r++) x[r] -= dx * z[r];
    if (!v3_norm(x)) return 0;
    v3_cross(z, x, y);
    const uint64_t m = (c->x[31] - 256) & ~15ULL;
    for (int k = 0; k < 16; k++) {
        const int col = k / 4, r = k % 4;
        float f = r == 3 ? (col == 3 ? 1.0f : 0.0f)
                : col == 0 ? (float)(x[r] * len[0]) : col == 1 ? (float)(y[r] * len[1]) : col == 2 ? (float)(z[r] * len[2])
                : (float)(bw.nock[r] - ld_f(c, bw.arrow_inst[i] + 0x2d0 + (uint64_t)r * 4));
        if (r == 3) f = ld_f(c, base + (uint64_t)k * 4);
        uint32_t bits;
        memcpy(&bits, &f, 4);
        recomp_store32_sp(c, m + (uint64_t)k * 4, bits);
    }
    static int told;
    if (!told++) hos_log("vr: body: the nocked arrow placed from the bow's string to its grip");
    Ctx call = *c;
    call.x[31] = m;
    *oot_rh_placing() = 1;
    oot_call(&call, fn, c->x[0], m, c->x[2], c->x[8]);
    *oot_rh_placing() = 0;
    return 1;
}
int arrow_place(Ctx *c, uint64_t fn) { return arrow_attach(c, fn); }
void sling_attach(Ctx *c) {
    const MkwVkXr *x = rx_xr();
    if (!x || !x->hands || !vr_first_person_now()) return;
    const int held = x->sling_held && x->sling_held();
    sling_pouch(c, held, c->x[0]);
    bow_string(c, held, c->x[0]);
}
static void fingers_pose(Ctx *c, const MkwVkXr *x, int mirrored) {
    if (!x->fingers) return;
    fg_load(c);
    if (!fg.ok) return;
    float curl[10];
    const int tracked = x->fingers(curl);
    const int64_t now = hos_now_ns();
    const double step = fg.at ? (double)(now - fg.at) / FG_FADE_NS : 0;
    fg.at = now;
    for (int s = 0; s < 2; s++) {
        const int h = mirrored ? 1 - s : s;   /* (the controller this side ends on once mirrored) */
        const int on = (tracked >> h & 1) && fg_free(s);
        fg.w[s] = on ? fmin(1.0, fg.w[s] + step) : fmax(0.0, fg.w[s] - step);
        if (fg.w[s] <= 0) continue;
        const double w = fg.w[s] * fg.w[s] * (3 - 2 * fg.w[s]);
        for (int f = 0; f < 5; f++) {
            const double amt = curl[h * 5 + f];
            for (int j = 0; j < 3; j++) {
                Xf anim, mine = fg.rest[s][f][j];
                xf_load(c, fg.slot[s][f][j] + 0x20, &anim);
                M3 R0, T, R;
                m3_of(&mine, R0);
                m3_axis(fg.axis[s][f][j], amt * FG_DEG[f == 0 ? 0 : 1][j] * 3.14159265358979 / 180.0, T);
                m3_mul(R0, T, R);
                for (int r = 0; r < 3; r++)
                    for (int k = 0; k < 4; k++)
                        mine.m[r][k] = k < 3 ? anim.m[r][k] + (R[r][k] - anim.m[r][k]) * w : anim.m[r][k];
                m3_of(&mine, R), fg_orthonormal(R), m3_set(&mine, R);
                bone_write(c, ob.model, fg.id[s][f][j], mine.m);
            }
        }
    }
}

void hos_oot_after_anim(Ctx *c) {
    /* (it follows every model's late bone pass, hundreds a frame: the cheapest checks first) */
    if (!ob.valid || !vr_first_person_now()) return;
    const MkwVkXr *x = rx_xr();
    if (!x || !x->hands) return;
    /* ((Triforce VR) Link hidden: only his neck's height, for the eyes while he crouches, a few times a frame at most) */
    const int arms = body_arms();
    if (!arms && hos_now_ns() - neck_at < 4000000LL) return;
    /* (quick, for every model's pass: Link's slots as this hook left them: the animation has not been back, leave) */
    if (arms && !arms_forced && !chu_pending && ob_unchanged(c, OB_ARM1_L) && ob_unchanged(c, OB_ARM1_R) && ob_unchanged(c, OB_HEAD)) return;
    if (!ob_held && !TryAcquireSRWLockExclusive(&ob_lock)) return;   /* (held already when the world pass calls) */
    /* (the cache still Link's: a level change frees his model before the movement update notices; never write a freed one) */
    if (!ob.valid || !plausible(ob.actor, 0x330) || recomp_load64(c, ob.actor) != 0x84b45e18ULL ||
        oot_call(c, 0x80994de0ULL, ob.actor, 0, 0, 0) != ob.model) {
        ob.valid = 0;
        ob_unlock();
        return;
    }
    static int64_t runs;
    if (runs++ == 0) hos_log("vr: body: the arms' hook after the late bone pass runs");
    if (ob.neck_world) {   /* (his neck's height over his feet, before the head is sunk: first person's eyes while he crouches) */
        Xf nk;
        xf_load(c, ob.neck_world, &nk);
        neck_height = nk.m[1][3] + ld_f(c, ob.origin + 4) - ld_f(c, ob.actor + 0x31c + 4);
        for (int i = 0; i < 3; i++) neck_rel[i] = nk.m[i][3] + ld_f(c, ob.origin + 4 * i) - ld_f(c, ob.actor + 0x31c + 4 * i);
        neck_at = hos_now_ns();
    }
    if (ob.spine_world) {   /* ((Triforce VR) his chest's turn: first person's view tilts with his body (a backflip, a lean) */
        Xf sp;
        xf_load(c, ob.spine_world, &sp);
        double r[9];
        int good = 1;
        for (int k = 0; k < 3; k++) {
            const double n = sqrt(sp.m[0][k] * sp.m[0][k] + sp.m[1][k] * sp.m[1][k] + sp.m[2][k] * sp.m[2][k]);
            if (!(n > 1e-6) || !isfinite(n)) good = 0;
            for (int i = 0; i < 3; i++) r[i * 3 + k] = good ? sp.m[i][k] / n : 0;
        }
        if (good) memcpy(spine_rot, r, sizeof r), spine_at = hos_now_ns();
    }
    if (!arms) {
        ob_unlock();
        return;
    }
    /* the head to a thousandth, sunk into the chest. Not twice: a second pass in the same frame finds it shrunk already */
    Xf head_now;
    xf_load(c, ob.slot[OB_HEAD] + 0x20, &head_now);
    const double head_scale = sqrt(head_now.m[0][0] * head_now.m[0][0] + head_now.m[1][0] * head_now.m[1][0] + head_now.m[2][0] * head_now.m[2][0]);
    if (!ob_unchanged(c, OB_HEAD) && head_scale > 0.01) {
        Xf h = head_now, neck, neck_inv;
        for (int r = 0; r < 3; r++)
            for (int k = 0; k < 3; k++) h.m[r][k] *= 0.001;
        if (ob.neck_world) {
            xf_load(c, ob.neck_world, &neck);
            if (xf_inv(&neck, &neck_inv)) {
                double down[3] = {0, -HEAD_SINK, 0};
                xf_dir(&neck_inv, down, down);
                for (int r = 0; r < 3; r++) h.m[r][3] += down[r];
            }
        }
        ob_write(c, OB_HEAD, &h);
    }
    double hand[6], point[6], palm[6], cam_feet[3];
    /* ((Triforce VR) a bow or slingshot drawn, a hammer swing: his arms the game's animation for now (the shot's own pose),
       his head still hidden */
    const int carry = vr_game_carry();
    if (carry == 1) grip_learn(c, &carry_grip, &carry_ok, "carried");
    else if (!carry) carry_ok = 0;
    static int64_t chu_at;   /* ((Triforce VR) a Bombchu in his hand since, 0 none */
    int chu_learning = 0;
    static int chu_is_chu;   /* ((Triforce VR) the held in both hands learnt below: 1 a Bombchu, 0 a bomb (the same hold, none of the
                                Bombchu's own turn, slide or aim) */
    const char *two_item = vr_game_held();
    const int two_chu = strstr(two_item, "Bombchu") != NULL, two_bomb = !two_chu && strstr(two_item, "Item_Bomb") != NULL;
    if (chu_at && (two_chu || two_bomb) && two_chu != chu_is_chu) chu_at = 0;   /* (the other one out now: learnt anew) */
    if (two_chu || two_bomb) {
        const int64_t now_c = hos_now_ns();
        static Grip best;
        static double best_d;
        static char seen[160];
        static int64_t seen_at;
        if (!chu_at) {
            chu_at = now_c, chu_ok = 0, best_d = 1e9, seen[0] = 0, seen_at = 0, chu_is_chu = two_chu;
            hos_log("vr: body: a %s out: learning its hold", two_chu ? "Bombchu" : "bomb");
        }
        if (now_c - chu_at < CHU_LEARN_NS) {
            chu_learning = 1;
            int ok = 0;
            grip_learn(c, &chu_grip, &ok, NULL);
            const double d = ok ? sqrt(chu_grip.o[0] * chu_grip.o[0] + chu_grip.o[1] * chu_grip.o[1] + chu_grip.o[2] * chu_grip.o[2]) : 0;
            if (ok && d < best_d && now_c - chu_at > 60000000LL) best_d = d, best = chu_grip;   /* (not the first frames: the arms there are still the controllers') */
            if (ok && now_c - seen_at >= 50000000LL && strlen(seen) + 6 < sizeof seen)
                seen_at = now_c, snprintf(seen + strlen(seen), sizeof seen - strlen(seen), " %.2f", d);
        } else if (!chu_ok && best_d >= 1e9) {
            chu_ok = -1;
            hos_log("vr: body: the %s: no hold seen in %d ms (%s)", chu_is_chu ? "Bombchu" : "bomb", (int)(CHU_LEARN_NS / 1000000), seen[0] ? seen : "no pass");
        } else if (!chu_ok && best_d < 1e9) {
            chu_grip = best, chu_ok = 1;
            hos_log("vr: body: the %s: its hold, his hands %.2f m apart (every 50 ms:%s)", chu_is_chu ? "Bombchu" : "bomb", best_d, seen);
        }
    } else
        chu_at = 0;
    chu_pending = chu_at && !chu_ok;
    chu_axes_learning = chu_learning && chu_is_chu;
    if (chu_axes_learning && !(oot_rh_on())) chu_learn_axes(c);
    if (!chu_at || chu_ok <= 0 || !chu_is_chu) chu_turn_on = 0;
    /* (the lift his own, the Bombchu's first moment too: they show where his hands go on it) */
    const int arms_own = (x->arms_own && x->arms_own()) || carry == 1 || chu_learning;
    if (!arms_own && x->hands(hand, point, palm) && vr_play_anchor(cam_feet)) {
        /* the hands were placed from where Link stood at the camera update: moved by however far he has gone since (a
           run's frame is ~8 cm), and smoothed relative to him, so only the hand's own motion is smoothed (One-Euro: still
           hands lose their tremor, moving ones keep up) */
        static Euro f_pos[2], f_point[2], f_palm[2];
        static int64_t smoothed_at;
        const int64_t now_s = hos_now_ns();
        const double dt = smoothed_at ? (now_s - smoothed_at) / 1e9 : 0;
        smoothed_at = now_s;
        double link_now[3];
        for (int k = 0; k < 3; k++) link_now[k] = ld_f(c, ob.actor + 0x31c + k * 4);
        const int anchored = fabs(link_now[0] - cam_feet[0]) + fabs(link_now[2] - cam_feet[2]) < 2.0;
        for (int h = 0; h < 2; h++) {
            if (hand[h * 3] == 0 && hand[h * 3 + 1] == 0 && hand[h * 3 + 2] == 0) {
                f_pos[h].init = f_point[h].init = f_palm[h].init = 0;
                continue;
            }
            if (anchored)
                for (int k = 0; k < 3; k++) hand[h * 3 + k] += link_now[k] - cam_feet[k];
            double rel[3];
            for (int k = 0; k < 3; k++) rel[k] = hand[h * 3 + k] - link_now[k];
            euro3(&f_pos[h], rel, dt, 1.0, 0.8);
            for (int k = 0; k < 3; k++) hand[h * 3 + k] = rel[k] + link_now[k];
            euro3(&f_point[h], point + h * 3, dt, 1.5, 0.4);
            euro3(&f_palm[h], palm + h * 3, dt, 1.5, 0.4);
        }
        hand_hist_add(hand, now_s);
        for (int h = 0; h < 2; h++)
            for (int k = 0; k < 3; k++) ctrl_hand[h][k] = hand[h * 3 + k];
        ctrl_at = now_s;
        if (bw.at && now_s - bw.at < 100000000LL && bw.pull >= 0)   /* ((Triforce VR) the bow drawn: that hand on its string */
            for (int k = 0; k < 3; k++) hand[bw.pull * 3 + k] = bw.nock[k];
        const Grip *grip = NULL;   /* ((Triforce VR) the game's own hold of what both hands hold, NULL: the old placing below */
        {   /* ((Triforce VR) held in both hands: the Biggoron's Sword out (not while it is the shield alone that is), the hammer, the Deku
               Stick: the other hand on its handle under the holding one (along where that one points, the handle's way), its palm
               to it from the other side, wherever its controller is */
            static int64_t asked_at;
            static int big;
            if (now_s - asked_at > 100000000LL) asked_at = now_s, big = vr_game_two_handed();
            const char *item = body_cfg("VR_TWO_HANDS");
            const int by_item = !strcmp(item, "left") || !strcmp(item, "right");
            const int both = by_item || (big && weapon_drawn && strcmp(item, "alone"));
            if (both) {
                const char *held = vr_game_held();
                grip = strstr(held, "Hammer") ? &GRIP_HAMMER_ADULT : strstr(held, "DekuStick") ? &GRIP_STICK_CHILD
                       : vr_game_childhood() ? &GRIP_BIGGORON_CHILD : &GRIP_BIGGORON_ADULT;
            }
            const int sw = by_item ? !strcmp(item, "right") : vr_sword_right() ? 1 : 0, o = 1 - sw;
            double along[3] = {point[sw * 3], point[sw * 3 + 1], point[sw * 3 + 2]};
            if (both && !grip && (hand[sw * 3] != 0 || hand[sw * 3 + 1] != 0 || hand[sw * 3 + 2] != 0) && v3_norm(along))
                for (int k = 0; k < 3; k++) {
                    hand[o * 3 + k] = hand[sw * 3 + k] - along[k] * HILT_SPACING;
                    point[o * 3 + k] = along[k], palm[o * 3 + k] = -palm[sw * 3 + k];
                }
        }
        if (carry == 2 && carry_ok) grip = &carry_grip;   /* (carried: his hands kept on it as the lift left them, the controllers moving it) */
        else if (chu_at && chu_ok > 0) grip = &chu_grip;   /* (the Bombchu: the other hand on it as well) */
        {   /* ((Triforce VR) which two-handed hold, when it changes (logged) */
            static const Grip *was = (const Grip *)1;
            if (grip != was) {
                was = grip;
                hos_log("vr: body: both hands: %s (in his hand: %s)", !grip ? "none" : grip == &carry_grip ? "carried" : grip == &chu_grip ? "bomb/Bombchu"
                        : grip == &GRIP_HAMMER_ADULT ? "hammer" : grip == &GRIP_STICK_CHILD ? "Deku Stick" : "Biggoron's Sword", vr_game_held()[0] ? vr_game_held() : "-");
            }
        }
        M3 off;
        m3_axis((double[3]){0, 0, 1}, HAND_GRIP_DEG * 3.14159265358979 / 180, off);
        double stretch = atoi(body_cfg("VR_ARM_REACH")) / 100.0;
        if (!(stretch >= 1.0 && stretch <= 2.0)) stretch = 1.35;
        /* Link's frame now: the root's last world entry turned as it was, at his place now (the origin's offset taken off) */
        Xf root, root_now, root_inv;
        xf_load(c, ob.world[OB_ROOT], &root);
        root_now = root;
        const double origin[3] = {ld_f(c, ob.origin), ld_f(c, ob.origin + 4), ld_f(c, ob.origin + 8)};
        for (int r = 0; r < 3; r++) root_now.m[r][3] = link_now[r] - origin[r];
        /* each arm its own side's controller; with his animation mirrored (ma_wanted) each arm as posed here becomes the
           other side's once mirrored, so it takes the other controller reflected through his body, and ends on its own */
        const int mirrored = oot_rh_on();
        Xf root_now_inv;
        const int have_inv = xf_inv(&root_now, &root_now_inv);
        /* ((Triforce VR) a grip: both arms' targets first (as below), the thing's way between them, then each wrist's turn and
           the other wrist's place (gripped: the wrists' turns in the world, set after each arm's reach) */
        int gripped = 0;
        M3 grip_turn[2];
        double grip_off[3];
        /* ((Triforce VR) the Bombchu (gripped 2): the holding arm its controller's alone, as one-handed (it goes where that hand
           sets it down); the other wrist put on it after, where the game's two-handed hold has it */
        int chu_placed = 0, chu_arm = 0;   /* (the Bombchu: Link's arm on the controller that took it out, the other placed on it) */
        if (grip == &chu_grip && chu_is_chu && have_inv && !CHU_BOTH_AIM) {
            gripped = 2;
            const int by = x->held_by ? x->held_by() : -1;
            if (by >= 0) chu_arm = mirrored ? 1 - by : by;
        }
        else if (grip && have_inv) {
            double Tg[2][3];
            int ok = 1;
            for (int s = 0; s < 2 && ok; s++) {
                const int h = mirrored ? 1 - s : s;
                if (hand[h * 3] == 0 && hand[h * 3 + 1] == 0 && hand[h * 3 + 2] == 0) ok = 0;
                double pt[3] = {point[h * 3], point[h * 3 + 1], point[h * 3 + 2]};
                const int have_pt = v3_norm(pt);
                for (int k = 0; k < 3; k++) Tg[s][k] = hand[h * 3 + k] - origin[k] - (have_pt ? pt[k] * 0.03 : 0);
                if (mirrored) xf_pt(&root_now_inv, Tg[s], Tg[s]), Tg[s][0] = -Tg[s][0], xf_pt(&root_now, Tg[s], Tg[s]);
            }
            double u[3] = {Tg[1][0] - Tg[0][0], Tg[1][1] - Tg[0][1], Tg[1][2] - Tg[0][2]};
            if (ok && v3_norm(u)) {
                M3 Rr, Lr, RL, S, relR;
                m3_of(&root_now, Rr);
                for (int i = 0; i < 9; i++) Lr[i / 3][i % 3] = grip->L[i], relR[i / 3][i % 3] = grip->R[i];
                m3_mul(Rr, Lr, RL);
                double oh[3] = {grip->o[0], grip->o[1], grip->o[2]}, a[3];
                v3_norm(oh);
                m3_v(RL, oh, a);
                if (grip == &chu_grip && chu_is_chu) {   /* ((Triforce VR) the Bombchu: its hands' line in the game's hold runs partly along his
                                              forward; that part kept out of what turns onto the controllers' line */
                    double fw[3] = {Rr[0][2], Rr[1][2], Rr[2][2]}, side_only[3];
                    const double d = a[0] * fw[0] + a[1] * fw[1] + a[2] * fw[2];
                    for (int k = 0; k < 3; k++) side_only[k] = a[k] - d * fw[k];
                    if (v3_norm(side_only)) memcpy(a, side_only, sizeof a);
                }
                m3_between(a, u, S);
                m3_mul(S, RL, grip_turn[0]);
                double F[3] = {point[0] + point[3], point[1] + point[4], point[2] + point[5]};
                if (grip == &chu_grip && chu_is_chu && v3_norm(F)) {   /* ((Triforce VR) the Bombchu: turned about the line between the hands until the
                                                            holding hand points the way both controllers point (a controller's way is the
                                                            wrist's +y, ik_arm with the grip's turn) */
                    if (mirrored) xf_dir(&root_now_inv, F, F), F[0] = -F[0], xf_dir(&root_now, F, F);
                    double fc[3], y[3] = {0, 1, 0};
                    m3_v(grip_turn[0], y, fc);
                    const double du = fc[0] * u[0] + fc[1] * u[1] + fc[2] * u[2], dF = F[0] * u[0] + F[1] * u[1] + F[2] * u[2];
                    double a1[3], b1[3];
                    for (int k = 0; k < 3; k++) a1[k] = fc[k] - du * u[k], b1[k] = F[k] - dF * u[k];
                    const double cr[3] = {a1[1] * b1[2] - a1[2] * b1[1], a1[2] * b1[0] - a1[0] * b1[2], a1[0] * b1[1] - a1[1] * b1[0]};
                    const double ang = atan2(cr[0] * u[0] + cr[1] * u[1] + cr[2] * u[2], a1[0] * b1[0] + a1[1] * b1[1] + a1[2] * b1[2]);
                    M3 tw;
                    m3_axis(u, ang, tw);
                    m3_mul(tw, grip_turn[0], grip_turn[0]);
                }
                m3_mul(grip_turn[0], relR, grip_turn[1]);
                m3_v(grip_turn[0], grip->o, grip_off);
                for (int k = 0; k < 3; k++) grip_off[k] += Tg[0][k];
                gripped = 1;
            }
        }
        if (xf_inv(&root, &root_inv))
            for (int si = 0; si < 2; si++) {   /* (s 0: Link's left arm; 1: his right; the Bombchu's own arm first) */
                const int s = gripped == 2 && chu_arm == 1 ? 1 - si : si;
                const int h = mirrored ? 1 - s : s;   /* (the controller: 0 left, 1 right) */
                if (hand[h * 3] == 0 && hand[h * 3 + 1] == 0 && hand[h * 3 + 2] == 0) continue;   /* (not tracked: his own) */
                const int clav = s ? OB_CLAV_R : OB_CLAV_L, b1 = s ? OB_ARM1_R : OB_ARM1_L;
                const double side = s ? -1 : 1;
                /* the clavicle now: its last frame in Link's frame, carried to where he is now */
                Xf cw, cm, cn, cinv, L1, L2, L3;
                xf_load(c, ob.world[clav], &cw);
                xf_mul(&root_inv, &cw, &cm);
                xf_mul(&root_now, &cm, &cn);
                {   /* ((Triforce VR) mirrored: the worlds are the mirrored pose's, the other side's clavicle reflected, off by any
                       turn of his upper body (the aim's) the other way; the clavicle as the animation has it instead (MaPart Mo),
                       through his root as the animation has it (the mirrored root's world taken back through Mmir, on through Mo) */
                    const MaPart *mp = oot_rh_part0();
                    const int bc = (int16_t)(ob.id[clav] >> 16), br = (int16_t)(ob.id[OB_ROOT] >> 16);
                    Xf mri, base, rpre, moi;
                    if (mirrored && mp->written && bc >= 0 && bc < mp->n && br >= 0 && br < mp->n && xf_inv(&mp->Mmir[br], &mri) &&
                        xf_inv(&mp->Mo[br], &moi)) {
                        xf_mul(&root, &mri, &base);   /* (model to world, relative to the origin) */
                        xf_mul(&base, &mp->Mo[br], &rpre);
                        for (int r = 0; r < 3; r++) rpre.m[r][3] = root_now.m[r][3];
                        xf_mul(&moi, &mp->Mo[bc], &cm);
                        xf_mul(&rpre, &cm, &cn);
                    }
                }
                if (!xf_inv(&cn, &cinv)) continue;
                /* the wrist's target: the controller, a little back from it along where it points */
                double pt[3] = {point[h * 3], point[h * 3 + 1], point[h * 3 + 2]};
                const int have_pt = v3_norm(pt);
                double T[3];
                for (int k = 0; k < 3; k++) T[k] = hand[h * 3 + k] - origin[k] - (have_pt ? pt[k] * 0.03 : 0);
                double Nm[3] = {palm[h * 3], palm[h * 3 + 1], palm[h * 3 + 2]};
                if (mirrored && have_inv) {   /* (the target, its pointing and its palm reflected in his x) */
                    xf_pt(&root_now_inv, T, T), T[0] = -T[0], xf_pt(&root_now, T, T);
                    xf_dir(&root_now_inv, pt, pt), pt[0] = -pt[0], xf_dir(&root_now, pt, pt);
                    xf_dir(&root_now_inv, Nm, Nm), Nm[0] = -Nm[0], xf_dir(&root_now, Nm, Nm);
                }
                if ((gripped == 1 && s == 1) || (gripped == 2 && s != chu_arm && chu_placed)) for (int k = 0; k < 3; k++) T[k] = grip_off[k];   /* (the other wrist where the game grips) */
                xf_pt(&cinv, T, T);
                /* the elbow's pole in Link's frame: down, out to his side and a little back; then in the clavicle's */
                double P[3] = {side * 0.35, -1, -0.3}, D[3], N[3] = {Nm[0], Nm[1], Nm[2]};
                xf_dir(&root_now, P, P), xf_dir(&cinv, P, P);
                if (have_pt) xf_dir(&cinv, pt, D);
                const int have_palm = v3_norm(N);
                if (have_palm) xf_dir(&cinv, N, N);
                xf_load(c, ob.slot[b1] + 0x20, &L1);
                xf_load(c, ob.slot[b1 + 1] + 0x20, &L2);
                xf_load(c, ob.slot[b1 + 2] + 0x20, &L3);
                for (int j = 0; j < 2; j++) {   /* (the bones' own lengths: the shortest seen, never a stretched one) */
                    const Xf *L = j ? &L3 : &L2;
                    const double len = sqrt(L->m[0][3] * L->m[0][3] + L->m[1][3] * L->m[1][3] + L->m[2][3] * L->m[2][3]);
                    if (len > 0.01 && (ob.rest[s][j] <= 0 || len < ob.rest[s][j])) ob.rest[s][j] = len;
                }
                ik_arm(&L1, &L2, &L3, T, P, have_pt ? D : NULL, side, have_pt && have_palm ? N : NULL, off, stretch, ob.rest[s]);
                if (gripped == 1 || (gripped == 2 && s != chu_arm && chu_placed)) {   /* (the wrist turned as the grip has it: its local = (clavicle arm forearm)^-1 the turn) */
                    M3 Rc, R1, R2, P12, Pc, Pt, W;
                    m3_of(&cn, Rc), m3_of(&L1, R1), m3_of(&L2, R2);
                    m3_mul(R1, R2, P12), m3_mul(Rc, P12, Pc), m3_t(Pc, Pt);
                    m3_mul(Pt, grip_turn[s], W);
                    m3_set(&L3, W);
                }
                ob_write(c, b1, &L1), ob_write(c, b1 + 1, &L2), ob_write(c, b1 + 2, &L3);
                {
                    Xf a1, a2, a3;
                    xf_mul(&cn, &L1, &a1), xf_mul(&a1, &L2, &a2), xf_mul(&a2, &L3, &a3);
                    double j[3][3];
                    for (int k = 0; k < 3; k++) j[0][k] = a1.m[k][3], j[1][k] = a2.m[k][3], j[2][k] = a3.m[k][3];
                    for (int i = 0; i < 3; i++) {
                        if (mirrored && have_inv) xf_pt(&root_now_inv, j[i], j[i]), j[i][0] = -j[i][0], xf_pt(&root_now, j[i], j[i]);
                        for (int k = 0; k < 3; k++) j[i][k] += origin[k];
                    }
                    arm_publish(mirrored ? 1 - s : s, j);
                    if (gripped == 2 && s == chu_arm) {   /* (the Bombchu: the other wrist's place and turn from this one's as it is now) */
                        M3 Rw, relR, Rl;
                        m3_of(&a3, Rw);
                        for (int i = 0; i < 9; i++) relR[i / 3][i % 3] = chu_grip.R[i];
                        double oo[3] = {chu_grip.o[0], chu_grip.o[1], chu_grip.o[2]};
                        if (s == 0) {   /* (the hold learnt from his left wrist: the right one at o in its frame, turned relR) */
                            m3_v(Rw, oo, grip_off);
                            for (int k = 0; k < 3; k++) grip_off[k] += a3.m[k][3];
                            m3_mul(Rw, relR, grip_turn[1]);
                        } else {   /* (held by his right: the left wrist the other way round) */
                            M3 relRt;
                            m3_t(relR, relRt), m3_mul(Rw, relRt, Rl);
                            m3_v(Rl, oo, grip_off);
                            for (int k = 0; k < 3; k++) grip_off[k] = a3.m[k][3] - grip_off[k];
                            memcpy(grip_turn[0], Rl, sizeof(M3));
                        }
                        chu_placed = 1;
                    }
                }
            }
        chu_turn_on = grip == &chu_grip && chu_is_chu && gripped;
        chu_turn(c, chu_turn_on && !mirrored);
        fingers_pose(c, x, oot_rh_on());
        static int arms_logged;
        if (!arms_logged++) hos_log("vr: body: Link's arms follow the controllers");
    }
    ob_snap(c, OB_ARM1_L), ob_snap(c, OB_ARM1_R), ob_snap(c, OB_HEAD);
    ob_unlock();
}


/* ---- (Triforce VR) VR's steps in Right handed Link's mirror (host/oot_right_handed.c) ---- */
static int rh_choice(int showing) {   /* (what the hands last did decides: the sword's hand, an item's, the ocarina's pointing) */
    int r = -1;
    const char *m = body_cfg("VR_MIRROR");
    if (m[0]) r = !strcmp(m, "on") != showing;
    /* (an item shown that a hand pulled from behind (the bean, a trade item: the show begins before the pull reaches the hands'
       choice) is in that hand: the right mirrored) */
    const MkwVkXr *xx = rx_xr();
    const int pulled = showing && xx && xx->last_pull ? xx->last_pull() : -1;
    if (pulled >= 0) r = pulled == 1;
    return r;
}
static void rh_hands(const MaPart *mp, Xf *Mm) {   /* (the Bombchu upside down in the hand) */
    for (int h = 0; h < 2 && (chu_axes_learning || chu_turn_on); h++) {
        const int b = h ? mp->hand_r : mp->hand_l;
        M3 R;
        m3_of(&Mm[b], R);
        if (chu_axes_learning) {
            double side[3] = {Mm[0].m[0][0], Mm[0].m[1][0], Mm[0].m[2][0]};   /* (his root's x: side to side) */
            double up[3] = {Mm[0].m[0][1], Mm[0].m[1][1], Mm[0].m[2][1]};
            if (v3_norm(side)) axis_in(R, side, chu_axis_mm[h]);
            if (v3_norm(up)) axis_in(R, up, chu_up_mm[h]);
        } else {
            M3 T;
            m3_axis(chu_axis_mm[h], CHU_TURN_DEG * 3.14159265358979 / 180, T);
            m3_mul(R, T, R), m3_set(&Mm[b], R);
            double d[3];
            m3_v(R, chu_up_mm[h], d);
            for (int r = 0; r < 3; r++) Mm[b].m[r][3] -= CHU_SLIDE * d[r];
        }
    }
}
/* (his arms and head as mirrored taken as the arms' hook's own: the hook runs on every model's late bone pass, and one after
   the mirror (another thread's, while his world pass is under way) took the mirror's write for the animation's and put the arms
   back unmirrored, so the world pass sometimes made them so (an arm following the other controller, mirrored). Now only the
   animation's next write sets the hook going again) */
static void rh_mirrored(Ctx *c, uint64_t model) {
    if (ob.valid && model == ob.model) ob_snap(c, OB_ARM1_L), ob_snap(c, OB_ARM1_R), ob_snap(c, OB_HEAD);
}
static int rh_attach(Ctx *c, uint64_t fn) {   /* (the slingshot's pouch and bands at the drawing hand, the arrow, the cap) */
    void sling_attach(Ctx *c);
    int arrow_place(Ctx *c, uint64_t fn);
    sling_attach(c);
    if (arrow_place(c, fn)) return 1;
    cap_hide(c);
    return 0;
}
static void rh_quest(const char *name) {   /* (a trade item in his hand: which, for the hands (vr_game.c)) */
    snprintf(quest_name, sizeof quest_name, "%s", name);
    __atomic_store_n(&quest_at, hos_now_ns(), __ATOMIC_RELEASE);
}
static void rh_pass_lock(int on) {
    if (on) AcquireSRWLockExclusive(&ob_lock);
    else ReleaseSRWLockExclusive(&ob_lock);
}
/* (the arms' hook and the mirror as one step, ob_lock then the mirror's lock: no other thread's arms hook under way while his
   locals are mirrored, none started between the two (the mirror's ob_snap then turns the later ones away); forced while
   aiming: the game turns his upper body to the aim after the arms' hook, which the mirror would turn the other way. Before,
   each range's aiming call put the arms back unmirrored over the mirror another range was making its worlds from, and a hook
   under way on another thread could land its arms in the middle of the mirror: with an item out and Right handed Link (or the
   hand that pulled it the right), his arm flashed to the other side) */
static void rh_pass_arms(Ctx *c) {
    int vr_game_aiming(void);
    const int aiming = vr_game_aiming();
    static int told;
    if (aiming && !told++) hos_log("vr: body: aiming: the arms put on the controllers again before the mirror");
    ob_held = 1, arms_forced = aiming, hos_oot_after_anim(c), arms_forced = 0, ob_held = 0;
}
static int rh_sidestep(void) {
    int vr_game_sidestep(void);
    return vr_game_sidestep();
}
static void rh_hooks(void) {
    static const OotRhVr hooks = {rh_choice, vr_sword_right, rh_sidestep, rh_hands, rh_mirrored, rh_attach, rh_quest, vr_game_held,
                                  rh_pass_lock, rh_pass_arms};
    oot_rh_vr(&hooks);
}
