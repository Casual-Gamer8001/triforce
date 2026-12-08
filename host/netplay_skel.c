/* ((Triforce) NetPlay, the skeleton) A puppet posed by its player's skeleton, not by playing Link's animations: each bone's local
   pose (the world pass's input, after the animation, the late bone pass and Right handed Link's mirror) taken from the player's
   Link, sent, and put on the puppet's own skeleton at its world pass, so the puppet stands exactly as he does, his face too,
   whatever the animation; a puppet loads no animations of its own (host/netplay_chars.c anims_shared). The physics bones (Ph_*:
   hair, cloth, straps, the skirt) are not sent: the puppet's own simulation moves them.

   Each bone goes as its turn as the animation leaves it and its place's change from its rest, put on the puppet's own rest: a
   character whose bones rest elsewhere (Linkle's face on Link) keeps its own shape; a puppet of another rig (young Linkle's,
   shown as Link) takes the bones it shares with it by name (pup_map). The whole pose in every packet (a lost one leaves nothing
   behind), ~870 bytes as an adult stands: NP_MOTION's tail (host/netplay.c), SK_TAG first:
     u8 SK_TAG, u8 n (the bones sent: the skeleton's non-physics bones, in its order), u32 the hash of their names (a puppet of
     another rig maps them by name, pup_map), u8 flags (SK_MIRRORED: Right handed Link's mirror on, what the puppet holds and
     carries mirrored as his are: host/oot_right_handed.c oot_rh_others), n u32 rotations (the smallest three of the turn's
     quaternion, 10 bits each, the largest's index in the top 2), (n + 7) / 8 bytes of which bones moved off their rest, then
     3 i16 for each (SK_STEP a step)

   A skeleton (the world pass's x0): [+0] its BFRES skeleton (+4 its flags: SK_EULER the rest's rotations as angles; +0x38 the
   bones' count; +0x10 their entries, 0x58 each: +0 the name, a u16 length and its bytes, +0x3c the rest's rotation, +0x4c its
   translation); [+0x18] the bones' slots, 0x60 each, the local at +0x20: four columns of three floats, 16 bytes apart. Link's
   world pass is f_81501400 (in bone ranges on several workers); a puppet's one of its forms (nx2/oot_patches.py WORLD_FORM_HEADS) */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "hos.h"
#include "netplay_proto.h"
#include "oot_body.h"
#include "oot_game.h"
#include "oot_right_handed.h"

#define SKEL_BONES 512
#define SKEL_SLOTS 17
#define SK_SENT 255
#define SK_TAG 0x82
#define SK_STEP 1e-4f
#define SK_EULER 0x1000
#define SK_HEAD 7
#define SK_MIRRORED 1

uint64_t hos_netplay_live_actor(int slot);   /* host/netplay_puppet.c: a puppet while it is LIVE, 0 none */
size_t hos_netplay_peer_skel(int id, uint8_t *out, size_t cap, uint32_t *seq);   /* host/netplay.c: a player's last pose */

int hos_netplay_skel_on(void) {   /* (1: puppets posed by their players' skeletons; HOS_NETPLAY_SKEL=0 by their animations) */
    static int on = -1;
    if (on < 0) on = !getenv("HOS_NETPLAY_SKEL") || atoi(getenv("HOS_NETPLAY_SKEL")) != 0;
    return on;
}

static int loopback_on(void) {
    static int on = -1;
    if (on < 0) on = getenv("HOS_NETPLAY_LOOPBACK") && atoi(getenv("HOS_NETPLAY_LOOPBACK")) == 1;
    return on;
}

/* an actor's skeleton: its model (f_80994de0), the model's first part's instance, its +0xf8 */
static uint64_t skeleton_of(Ctx *c, uint64_t actor) {
    if (!plausible(actor, 0x30)) return 0;
    const uint64_t model = oot_call(c, 0x80994de0ULL, actor, 0, 0, 0);
    if (!plausible(model, 0x30) || recomp_load32(c, model + 0x20) < 1) return 0;
    const uint64_t parts = recomp_load64(c, model + 0x28), pk = plausible(parts, 8) ? recomp_load64(c, parts) : 0;
    const uint64_t inst = plausible(pk, 8) ? recomp_load64(c, pk) : 0;
    return plausible(inst + 0xf8, 8) ? recomp_load64(c, inst + 0xf8) : 0;
}

/* a skeleton's bones as sent: its non-physics bones, their names' hash, each one's rest */
typedef struct {
    uint64_t res;
    int n, sent;
    int16_t bone[SK_SENT];   /* (the sent bone's index in the skeleton) */
    float rest_q[SK_SENT][4], rest_t[SK_SENT][3];
    uint32_t name_h[SK_SENT];   /* (each sent bone's name's hash: a pose of another rig's put on this one by name) */
    uint32_t all_h[SKEL_BONES]; /* (and every bone's, by its index: what a player holds hangs from one, host/netplay_puppet.c) */
    uint32_t hash;
} Rig;

static uint32_t name_hash(const char *s, int len) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < len; i++) h = (h ^ (uint8_t)s[i]) * 16777619u;
    return h;
}

static int bone_name(Ctx *c, uint64_t res, int i, char out[48]) {
    const uint64_t arr = recomp_load64(c, res + 0x10), p = plausible(arr, 0x58) ? recomp_load64(c, arr + (uint64_t)i * 0x58) : 0;
    if (!plausible(p, 2)) return 0;
    const int len = recomp_load16(c, p);
    if (len <= 0 || len >= 48 || !plausible(p + 2, (uint64_t)len)) return 0;
    for (int k = 0; k < len; k++) out[k] = (char)recomp_load8(c, p + 2 + k);
    out[len] = 0;
    return 1;
}

/* a rotation's quaternion from its matrix's columns (m[col * 3 + row]) and back */
static void q_of(const float *m, float q[4]) {
#define M(r, cc) m[(cc) * 3 + (r)]
    const float tr = M(0, 0) + M(1, 1) + M(2, 2);
    if (tr > 0) {
        const float s = sqrtf(tr + 1.0f) * 2;
        q[3] = 0.25f * s, q[0] = (M(2, 1) - M(1, 2)) / s, q[1] = (M(0, 2) - M(2, 0)) / s, q[2] = (M(1, 0) - M(0, 1)) / s;
    } else if (M(0, 0) > M(1, 1) && M(0, 0) > M(2, 2)) {
        const float s = sqrtf(1.0f + M(0, 0) - M(1, 1) - M(2, 2)) * 2;
        q[3] = (M(2, 1) - M(1, 2)) / s, q[0] = 0.25f * s, q[1] = (M(0, 1) + M(1, 0)) / s, q[2] = (M(0, 2) + M(2, 0)) / s;
    } else if (M(1, 1) > M(2, 2)) {
        const float s = sqrtf(1.0f + M(1, 1) - M(0, 0) - M(2, 2)) * 2;
        q[3] = (M(0, 2) - M(2, 0)) / s, q[0] = (M(0, 1) + M(1, 0)) / s, q[1] = 0.25f * s, q[2] = (M(1, 2) + M(2, 1)) / s;
    } else {
        const float s = sqrtf(1.0f + M(2, 2) - M(0, 0) - M(1, 1)) * 2;
        q[3] = (M(1, 0) - M(0, 1)) / s, q[0] = (M(0, 2) + M(2, 0)) / s, q[1] = (M(1, 2) + M(2, 1)) / s, q[2] = 0.25f * s;
    }
#undef M
    const float l = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (int k = 0; k < 4; k++) q[k] = l > 0 ? q[k] / l : (k == 3);
}

static void m_of(const float q[4], float *m) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    m[0] = 1 - 2 * (y * y + z * z), m[1] = 2 * (x * y + z * w), m[2] = 2 * (x * z - y * w);
    m[3] = 2 * (x * y - z * w), m[4] = 1 - 2 * (x * x + z * z), m[5] = 2 * (y * z + x * w);
    m[6] = 2 * (x * z + y * w), m[7] = 2 * (y * z - x * w), m[8] = 1 - 2 * (x * x + y * y);
}

static int rig_read(Ctx *c, uint64_t res, Rig *r) {
    const int n = plausible(res, 0x40) ? recomp_load16(c, res + 0x38) : 0;
    if (n <= 0 || n > SKEL_BONES) return 0;
    const int euler = (recomp_load32(c, res + 4) & SK_EULER) != 0;
    const uint64_t arr = recomp_load64(c, res + 0x10);
    if (!plausible(arr, (uint64_t)n * 0x58)) return 0;
    uint32_t h = 2166136261u;
    int sent = 0;
    for (int i = 0; i < n; i++) {
        char nm[48];
        if (!bone_name(c, res, i, nm)) return 0;
        r->all_h[i] = name_hash(nm, (int)strlen(nm));
        if (!strncmp(nm, "Ph_", 3)) continue;
        if (sent == SK_SENT) return 0;
        r->name_h[sent] = name_hash(nm, (int)strlen(nm));
        for (const char *p = nm;; p++) {
            h = (h ^ (uint8_t)*p) * 16777619u;
            if (!*p) break;
        }
        const uint64_t e = arr + (uint64_t)i * 0x58;
        float v[4], *q = r->rest_q[sent];
        for (int k = 0; k < 4; k++) v[k] = ld_f(c, e + 0x3c + 4 * k);
        for (int k = 0; k < 3; k++) r->rest_t[sent][k] = ld_f(c, e + 0x4c + 4 * k);
        if (euler) {   /* (X, then Y, then Z) */
            const float cx = cosf(v[0] / 2), sx = sinf(v[0] / 2), cy = cosf(v[1] / 2), sy = sinf(v[1] / 2), cz = cosf(v[2] / 2),
                        sz = sinf(v[2] / 2);
            q[0] = sx * cy * cz - cx * sy * sz, q[1] = cx * sy * cz + sx * cy * sz, q[2] = cx * cy * sz - sx * sy * cz;
            q[3] = cx * cy * cz + sx * sy * sz;
        } else
            memcpy(q, v, sizeof v);
        r->bone[sent++] = (int16_t)i;
    }
    r->res = res, r->n = n, r->sent = sent, r->hash = h;
    return 1;
}

/* our Link's pose as last taken, each bone's local (12 floats, the slot's columns), under pose_lock */
static SRWLOCK pose_lock = SRWLOCK_INIT;
static Rig link_rig;
static float link_local[SKEL_BONES][12];
static uint64_t link_seq;

static void pose_take(Ctx *c, uint64_t bones) {
    const uint64_t res = recomp_load64(c, bones), slots = recomp_load64(c, bones + 0x18);
    const int n = plausible(res, 0x40) ? recomp_load16(c, res + 0x38) : 0;
    if (n <= 0 || n > SKEL_BONES || !plausible(slots, (uint64_t)n * 0x60)) return;
    if (!TryAcquireSRWLockExclusive(&pose_lock)) return;   /* (another range takes it this frame) */
    if (link_rig.res != res || link_rig.n != n) {
        if (rig_read(c, res, &link_rig))
            hos_log("netplay: skeleton: Link's, %d bones, %d of them sent (the others physics bones, left to the puppet's own)", n,
                    link_rig.sent);
        else link_rig.res = 0, link_rig.n = 0, link_rig.sent = 0;
    }
    for (int i = 0; i < link_rig.n; i++)
        for (int k = 0; k < 12; k++) link_local[i][k] = ld_f(c, slots + (uint64_t)i * 0x60 + 0x20 + (k / 3) * 16 + (k % 3) * 4);
    link_seq++;
    ReleaseSRWLockExclusive(&pose_lock);
}

/* our Link's pose as NP_MOTION's tail: its length, 0 none yet */
size_t hos_netplay_skel_encode(uint8_t *out, size_t cap) {
    AcquireSRWLockShared(&pose_lock);
    const Rig *r = &link_rig;
    const int n = r->sent;
    size_t at = SK_HEAD + 4 * (size_t)n;
    const size_t mask = at;
    at += (size_t)(n + 7) / 8;
    if (!n || !link_seq || at > cap) {
        ReleaseSRWLockShared(&pose_lock);
        return 0;
    }
    out[0] = SK_TAG, out[1] = (uint8_t)n, memcpy(out + 2, &r->hash, 4), out[6] = oot_rh_on() ? SK_MIRRORED : 0;
    memset(out + mask, 0, (size_t)(n + 7) / 8);
    for (int j = 0; j < n; j++) {
        const float *m = link_local[r->bone[j]];
        float d[4];
        q_of(m, d);   /* (its turn as the animation leaves it: another rig of the same animations (Linkle's) takes it as it is) */
        int big = 0;
        for (int k = 1; k < 4; k++) if (fabsf(d[k]) > fabsf(d[big])) big = k;
        const float sign = d[big] < 0 ? -1.0f : 1.0f;
        uint32_t v = (uint32_t)big << 30;
        for (int k = 0, sh = 20; k < 4; k++) {
            if (k == big) continue;
            int b = (int)lrintf((d[k] * sign * 0.70710678f * 2.0f + 1.0f) * 511.5f);
            b = b < 0 ? 0 : b > 1023 ? 1023 : b;
            v |= (uint32_t)b << sh, sh -= 10;
        }
        memcpy(out + SK_HEAD + 4 * j, &v, 4);
        int16_t t[3];
        int moved = 0;
        for (int k = 0; k < 3; k++) {
            float s = (m[9 + k] - r->rest_t[j][k]) / SK_STEP;
            s = s < -32767 ? -32767 : s > 32767 ? 32767 : s;
            t[k] = (int16_t)lrintf(s), moved |= t[k] != 0;
        }
        if (!moved) continue;
        if (at + 6 > cap) {
            ReleaseSRWLockShared(&pose_lock);
            return 0;
        }
        out[mask + j / 8] |= (uint8_t)(1 << (j % 8));
        memcpy(out + at, t, 6), at += 6;
    }
    ReleaseSRWLockShared(&pose_lock);
    return at;
}

/* a puppet: its skeleton, the bones it is sent, and the pose last read for it (each sent bone's local) */
static struct {
    uint64_t actor, bones;
    Rig rig;
    uint32_t seq;
    int have, said, mirrored, hand_l, hand_r;
    uint64_t model;
    float local[SK_SENT][12];
    uint32_t map_for;          /* (the player's rig, by its hash, that map is for: 0 none) */
    int16_t map[SK_SENT];      /* (each of its sent bones' bone in this rig, by name; -1 none) */
    uint32_t from_all[SKEL_BONES];   /* (the player's rig's every bone's name's hash, by its index) */
    int from_n;
} pup[SKEL_SLOTS];

/* a model's skeleton's sent bones (not Ph_) from its BFRES (its first FSKL: +0x10 the bones, 0x58 each, the name's offset first;
   +0x38 their count): each one's name's hash, how many, and the rig's hash as rig_read makes it; 0 not read */
static int bfres_bones(const uint8_t *d, size_t n, uint32_t *name_h, uint32_t *rig_h, uint32_t *all_h, int *all_n) {
    size_t f = 0;
    while (f + 0x40 <= n && memcmp(d + f, "FSKL", 4)) f++;
    if (f + 0x40 > n) return 0;
    uint64_t arr;
    uint16_t count;
    memcpy(&arr, d + f + 0x10, 8), memcpy(&count, d + f + 0x38, 2);
    if (!count || count > SKEL_BONES || arr + (uint64_t)count * 0x58 > n) return 0;
    uint32_t h = 2166136261u;
    int sent = 0;
    for (int b = 0; b < count; b++) {
        uint64_t so;
        uint16_t len;
        memcpy(&so, d + arr + (uint64_t)b * 0x58, 8);
        if (so + 2 > n) return 0;
        memcpy(&len, d + so, 2);
        if (!len || len >= 48 || so + 2 + len > n) return 0;
        const char *nm = (const char *)d + so + 2;
        all_h[b] = name_hash(nm, len);
        if (len >= 3 && !memcmp(nm, "Ph_", 3)) continue;
        if (sent == SK_SENT) return 0;
        name_h[sent++] = name_hash(nm, len);
        for (int k = 0; k < len; k++) h = (h ^ (uint8_t)nm[k]) * 16777619u;
        h *= 16777619u;   /* (its end: the 0 rig_read hashes too) */
    }
    *rig_h = h, *all_n = count;
    return sent;
}

uint8_t *hos_netplay_char_model(const char *hero, int child, size_t *n);   /* host/netplay_chars.c */
void hos_netplay_slot_hero(int slot, char *out, size_t cap);                /* host/netplay_puppet.c */
int hos_netplay_slot_child(int slot);

/* puppet s's map from its player's rig (hash h, count bones) to its own, by the bones' names: our own Link's for the loopback's,
   else its player's character's model of its age (host/netplay_chars.c); 1 made */
static int pup_map(int s, uint32_t h, int count) {
    if (pup[s].map_for == h) return 1;
    uint32_t names[SK_SENT], all[SKEL_BONES], got_h = 0;
    int got = 0, all_n = 0;
    if (loopback_on() && s == 0) {
        AcquireSRWLockShared(&pose_lock);
        got = link_rig.sent, got_h = link_rig.hash, all_n = link_rig.n;
        memcpy(names, link_rig.name_h, sizeof(uint32_t) * (size_t)got);
        memcpy(all, link_rig.all_h, sizeof(uint32_t) * (size_t)all_n);
        ReleaseSRWLockShared(&pose_lock);
    } else {
        char hero[32];
        size_t mn = 0;
        hos_netplay_slot_hero(s, hero, sizeof hero);
        uint8_t *m = hos_netplay_char_model(hero, hos_netplay_slot_child(s), &mn);
        if (m) got = bfres_bones(m, mn, names, &got_h, all, &all_n), free(m);
    }
    if (got != count || got_h != h) return 0;
    const Rig *r = &pup[s].rig;
    int mapped = 0;
    for (int j = 0; j < count; j++) {
        pup[s].map[j] = -1;
        for (int i = 0; i < r->sent && pup[s].map[j] < 0; i++)
            if (r->name_h[i] == names[j]) pup[s].map[j] = (int16_t)i, mapped++;
    }
    for (int i = 0; i < r->sent; i++) {   /* (its own bones the player's rig has none of: at their rest) */
        m_of(r->rest_q[i], pup[s].local[i]);
        for (int k = 0; k < 3; k++) pup[s].local[i][9 + k] = r->rest_t[i][k];
    }
    memcpy(pup[s].from_all, all, sizeof(uint32_t) * (size_t)all_n), pup[s].from_n = all_n;
    pup[s].map_for = h;
    hos_log("netplay: skeleton: puppet %d is another rig than its player's: %d of their %d bones put on its %d by name", s, mapped,
            count, r->sent);
    return 1;
}

static int pup_read(int s, const uint8_t *p, size_t n) {
    const Rig *r = &pup[s].rig;
    if (n < SK_HEAD || p[0] != SK_TAG) return 0;
    const int count = p[1];
    uint32_t h;
    memcpy(&h, p + 2, 4);
    const int same = count == r->sent && h == r->hash;
    if (!same && !pup_map(s, h, count)) {
        if (!pup[s].said++) hos_log("netplay: skeleton: puppet %d's bones are not its player's (%d sent, %d of its own) and their "
                                    "rig is not known here: left as it is", s, count, r->sent);
        return 0;
    }
    const size_t mask = SK_HEAD + 4 * (size_t)count;
    size_t at = mask + (size_t)(count + 7) / 8;
    if (at > n) return 0;
    for (int j = 0; j < count; j++) {
        uint32_t v;
        memcpy(&v, p + SK_HEAD + 4 * j, 4);
        const int big = (int)(v >> 30);
        float d[4], sum = 0;
        for (int k = 0, sh = 20; k < 4; k++) {
            if (k == big) continue;
            d[k] = ((float)((v >> sh) & 1023) / 511.5f - 1.0f) / (0.70710678f * 2.0f), sum += d[k] * d[k], sh -= 10;
        }
        d[big] = sqrtf(sum < 1 ? 1 - sum : 0);
        const int i = same ? j : pup[s].map[j];   /* (its bone in this rig: -1 none, its moves read past) */
        int16_t t[3] = {0, 0, 0};
        if (p[mask + j / 8] & (1 << (j % 8))) {
            if (at + 6 > n) return 0;
            memcpy(t, p + at, 6), at += 6;
        }
        if (i < 0) continue;
        float *m = pup[s].local[i];
        m_of(d, m);
        for (int k = 0; k < 3; k++) m[9 + k] = r->rest_t[i][k] + t[k] * SK_STEP;
    }
    pup[s].mirrored = (p[6] & SK_MIRRORED) != 0;
    return 1;
}

static void pup_write(Ctx *c, int s, uint64_t bones) {
    const uint64_t res = recomp_load64(c, bones), slots = recomp_load64(c, bones + 0x18);
    const int n = plausible(res, 0x40) ? recomp_load16(c, res + 0x38) : 0;
    if (n <= 0 || n > SKEL_BONES || !plausible(slots, (uint64_t)n * 0x60)) return;
    if (pup[s].rig.res != res || pup[s].rig.n != n) {
        pup[s].have = 0, pup[s].said = 0, pup[s].seq = 0, pup[s].map_for = 0;
        if (!rig_read(c, res, &pup[s].rig)) {
            pup[s].rig.res = res, pup[s].rig.n = n, pup[s].rig.sent = 0;
            return;
        }
        pup[s].hand_l = pup[s].hand_r = -1;
        for (int i = 0; i < n; i++) {
            char nm[48];
            if (!bone_name(c, res, i, nm)) continue;
            if (!strcmp(nm, "Weapon_L")) pup[s].hand_l = i;
            if (!strcmp(nm, "Weapon_R")) pup[s].hand_r = i;
        }
        hos_log("netplay: skeleton: puppet %d, %d bones, %d of them posed by its player's; hands %d/%d", s, n, pup[s].rig.sent,
                pup[s].hand_l, pup[s].hand_r);
    }
    if (!pup[s].rig.sent) return;
    uint8_t buf[2048];
    uint32_t seq = 0;
    size_t len = 0;
    if (loopback_on() && s == 0) len = hos_netplay_skel_encode(buf, sizeof buf), seq = pup[s].seq + 1;   /* (our own, through the wire's form) */
    else if (s > 0) len = hos_netplay_peer_skel(s, buf, sizeof buf, &seq);
    if (len && seq != pup[s].seq && pup_read(s, buf, len)) pup[s].have = 1;
    pup[s].seq = seq;
    if (!pup[s].have) return;
    for (int j = 0; j < pup[s].rig.sent; j++) {
        const uint64_t at = slots + (uint64_t)pup[s].rig.bone[j] * 0x60 + 0x20;
        for (int k = 0; k < 12; k++) st_f(c, at + (k / 3) * 16 + (k % 3) * 4, pup[s].local[j][k]);
    }
    static int64_t said;
    if (loopback_on() && s == 0 && hos_now_ns() - said > 5000000000LL)
        said = hos_now_ns(), hos_log("netplay: skeleton: loopback, %zu bytes a pose", len);
}

/* host/netplay_puppet.c: the bone of puppet slot's own skeleton that its player's bone (by its index in their rig) is, by name:
   the same index while their rigs are one; -1 one it has none of */
int hos_netplay_skel_bone(int slot, int bone) {
    if (slot < 0 || slot >= SKEL_SLOTS || !pup[slot].map_for) return bone;
    if (bone < 0 || bone >= pup[slot].from_n) return -1;
    const uint32_t h = pup[slot].from_all[bone];
    for (int i = 0; i < pup[slot].rig.n; i++)
        if (pup[slot].rig.all_h[i] == h) return i;
    return -1;
}

/* (host/oot_right_handed.c: the puppets whose players' mirror is on, what they hold and carry mirrored as theirs) */
int hos_netplay_slot_child(int slot);   /* host/netplay_puppet.c */
static int mirrored_puppets(Ctx *c, OotRhOther *out, int cap) {
    (void)c;
    int n = 0;
    for (int s = 0; s < SKEL_SLOTS && n < cap; s++) {
        if (!pup[s].actor || !pup[s].have || !pup[s].bones || hos_netplay_live_actor(s) != pup[s].actor) continue;
        out[n++] = (OotRhOther){pup[s].actor, pup[s].model, pup[s].bones, pup[s].rig.n, pup[s].hand_l, pup[s].hand_r,
                                hos_netplay_slot_child(s), pup[s].mirrored};
    }
    return n;
}

/* the world pass's start (x0 the skeleton), after the mirror's hook: our Link's pose taken; a puppet's put on it */
void hos_netplay_piece_place(Ctx *c);   /* host/netplay_puppet.c: a puppet's Ocarina in its hands */
void hos_netplay_world_pass(Ctx *c) {
    hos_netplay_piece_place(c);
    if (!hos_netplay_skel_on()) return;
    static volatile LONG told_mirror;
    if (!InterlockedCompareExchange(&told_mirror, 1, 0)) oot_rh_others(mirrored_puppets);
    const uint64_t bones = c->x[0];
    static __thread int inside;
    if (inside || !bones) return;
    inside = 1;
    for (int s = 0; s < SKEL_SLOTS; s++) {
        const uint64_t a = hos_netplay_live_actor(s);
        if (!a) {
            pup[s].actor = 0;
            continue;
        }
        if (pup[s].actor != a)
            pup[s].actor = a, pup[s].bones = skeleton_of(c, a), pup[s].rig.res = 0, pup[s].mirrored = 0,
            pup[s].model = oot_call(c, 0x80994de0ULL, a, 0, 0, 0);
        if (pup[s].bones == bones) {
            pup_write(c, s, bones);
            inside = 0;
            return;
        }
    }
    static uint64_t link_actor, link_bones;
    const uint64_t me = oot_link_actor();
    if (me != link_actor) link_actor = me, link_bones = me ? skeleton_of(c, me) : 0;
    if (link_bones && link_bones == bones) pose_take(c, bones);
    inside = 0;
}
