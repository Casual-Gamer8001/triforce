/* (Triforce) Right handed Link (the Controls tab's row, oot_right_handed.h): Link's pose mirrored left for right as the
   animation leaves it (after the late bone pass, before the world pass), his body itself not: each bone given its partner's
   (Wrist_L for Wrist_R; a centre bone its own) pose reflected in his model's x, through the two bones' rest frames, so the
   mesh is never turned inside out; what he holds and carries mirrored with him (a table of things and the axis each is
   reflected in), the renderer turning the faces of what is reflected (gpu/vk/vk_draw.cpp mirror_draw_reflected) and the
   effects laid out in his centre bones' frames (mirror_effect_frame_fix). VR's own steps are its hooks (oot_rh_vr) */
#include "oot_right_handed.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "oot_game.h"
#include "../gpu/vk/vk_api.h"

static OotRhVr vr;   /* (VR's hooks: none without it) */

static struct {
    uint64_t actor, model;
    MaPart part[MA_PARTS];
    int parts;
    int64_t told_at, runs;
} ma;
static SRWLOCK ma_lock = SRWLOCK_INIT;
static int ma_wanted(void) {
    const int64_t now = hos_now_ns();
    static int64_t paused_at;
    static int paused;
    if (now - paused_at > 100000000LL) {   /* (the menus show him posed as the game has him) */
        paused_at = now;
        paused = oot_game_paused();
    }
    if (paused) return 0;
    const char *e = getenv("RX_MIRROR_ANIM");
    if (e && *e) return *e == '1';
    static int64_t opt_at;
    static int opt, file = -1;
    if (now - opt_at > 250000000LL) {   /* (the Controls tab's Right handed Link row, asked four times a second) */
        int rx_option(int id, int otherwise);
        int hos_ini_option(const char *key, int otherwise);
        opt_at = now;
        if (file < 0) file = hos_ini_option("right_handed_link", 0);
        opt = rx_option(HOS_OPT_RIGHT_HANDED, file) != 0;
    }
    /* (a quest item shown is held in the other hand from the sword's: the mirror the other way meanwhile) */
    static int64_t show_at;
    static int showing;
    if (now - show_at > 50000000LL) show_at = now, showing = oot_game_showing_item();
    int r = vr.choice ? vr.choice(showing) : -1;   /* (VR's hands' own choice first) */
    if (r < 0) r = (opt || (vr.sword_right && vr.sword_right())) != showing;
    static int r_was = -1;   /* (logged when it changes) */
    if (r != r_was) r_was = r, hos_log("right handed: mirror %s (an item shown %d)", r ? "on" : "off", showing);
    return r;
}
static int ma_name(Ctx *c, uint64_t e, char *out, int cap) {
    const uint64_t p = recomp_load64(c, e);
    if (!plausible(p, 2)) return 0;
    const int n = recomp_load16(c, p);
    if (n <= 0 || n >= cap || !plausible(p + 2, (uint64_t)n)) return 0;
    for (int i = 0; i < n; i++) out[i] = (char)recomp_load8(c, p + 2 + i);
    out[n] = 0;
    return 1;
}
static int ma_side_swap(const char *in, char *out, int at) {   /* (_L <-> _R at a token's end: end, '_' or a digit after) */
    const size_t n = strlen(in);
    if (at < 0 || (size_t)at + 2 > n || in[at] != '_' || (in[at + 1] != 'L' && in[at + 1] != 'R')) return 0;
    const char next = in[at + 2];
    if (next && next != '_' && !(next >= '0' && next <= '9')) return 0;
    memcpy(out, in, n + 1);
    out[at + 1] = in[at + 1] == 'L' ? 'R' : 'L';
    return 1;
}
static int ma_part_load(Ctx *c, uint64_t bones, MaPart *mp) {
    static char names[MA_BONES][64];
    const uint64_t res = recomp_load64(c, bones);
    if (!plausible(res, 0x40)) return 0;
    const int n = recomp_load16(c, res + 0x38);
    const uint64_t arr = recomp_load64(c, res + 0x10);
    if (n <= 0 || n > MA_BONES || !plausible(arr, (uint64_t)n * 0x58)) return 0;
    static Xf B[MA_BONES];
    for (int i = 0; i < n; i++) {
        const uint64_t e = arr + (uint64_t)i * 0x58;
        if (!ma_name(c, e, names[i], 64)) return 0;
        mp->par[i] = (int16_t)recomp_load16(c, e + 0x22);
        if (mp->par[i] >= i) return 0;   /* (parents first, as the world pass wants them) */
        Xf L;
        ma_rest_local(c, e, &L);
        if (mp->par[i] < 0) B[i] = L;
        else xf_mul(&B[mp->par[i]], &L, &B[i]);
    }
    int paired = 0;
    for (int i = 0; i < n; i++) {
        mp->mate[i] = (int16_t)i;
        char other[64];
        for (int at = 0; names[i][at] && mp->mate[i] == i; at++)
            if (ma_side_swap(names[i], other, at))
                for (int j = 0; j < n; j++)
                    if (!strcmp(names[j], other)) {
                        mp->mate[i] = (int16_t)j, paired++;
                        break;
                    }
        Xf S, Bi, t;
        xf_id(&S);
        S.m[0][0] = -1;
        if (!xf_inv(&B[mp->mate[i]], &Bi)) return 0;
        xf_mul(&Bi, &S, &t);
        xf_mul(&t, &B[i], &mp->F[i]);
    }
    for (int i = 0; i < n; i++) mp->leg[i] = !strcmp(names[i], "Waist") || (mp->par[i] >= 0 && mp->leg[mp->par[i]]);
    for (int i = 0; i < n; i++) mp->head[i] = !strcmp(names[i], "Neck") || (mp->par[i] >= 0 && mp->head[mp->par[i]]);
    mp->hand_l = mp->hand_r = mp->strap = mp->bangle = -1;
    for (int i = 0; i < n; i++) {
        if (!strcmp(names[i], "Ph_ArmStrap")) mp->strap = (int16_t)i;
        if (!strcmp(names[i], "Ph_Bangle") && mp->par[i] >= 0) {
            mp->bangle = (int16_t)i;
            ma_rest_local(c, arr + (uint64_t)i * 0x58, &mp->bangle_rest);
        }
    }
    for (int i = 0; i < n; i++) {
        if (!strcmp(names[i], "Weapon_L")) mp->hand_l = (int16_t)i;
        if (!strcmp(names[i], "Weapon_R")) mp->hand_r = (int16_t)i;
    }
    mp->bones = bones, mp->res = res, mp->n = n, mp->written = 0;
    hos_log("right handed: a skeleton of %d bones, %d of them in left/right pairs (%s, %s...); hands %d/%d", n, paired,
            names[0], n > 1 ? names[1] : "", mp->hand_l, mp->hand_r);
    return 1;
}
static void ma_snap(Ctx *c, uint64_t slots, MaPart *mp, int b) {
    for (int k = 0; k < 12; k++) mp->last[b][k] = ld_f(c, slots + (uint64_t)b * 0x60 + 0x20 + (k / 3) * 16 + (k % 3) * 4);
}
static int ma_same(Ctx *c, uint64_t slots, MaPart *mp, int b) {
    for (int k = 0; k < 12; k++)
        if (ld_f(c, slots + (uint64_t)b * 0x60 + 0x20 + (k / 3) * 16 + (k % 3) * 4) != mp->last[b][k]) return 0;
    return 1;
}
static int64_t ma_done, ma_skipped;
static void ma_part_mirror(Ctx *c, int part, MaPart *mp) {
    const uint64_t slots = recomp_load64(c, mp->bones + 0x18);
    if (!plausible(slots, (uint64_t)mp->n * 0x60)) return;
    static Xf M[MA_BONES], Mm[MA_BONES];
    for (int b = 0; b < mp->n; b++) {   /* (a bone the animation wrote anew: its local as made; one it left: the last made) */
        if (!mp->written || !ma_same(c, slots, mp, b)) xf_load(c, slots + (uint64_t)b * 0x60 + 0x20, &mp->orig[b]);
        if (mp->par[b] < 0) M[b] = mp->orig[b];
        else xf_mul(&M[mp->par[b]], &mp->orig[b], &M[b]);
    }
    Xf S;
    xf_id(&S);
    S.m[0][0] = -1;
    for (int b = 0; b < mp->n; b++) {
        Xf t;
        xf_mul(&S, &M[mp->mate[b]], &t);
        xf_mul(&t, &mp->F[b], &Mm[b]);
    }
    {   /* (moving sideways (VR's): from his waist down as the animation made it, not mirrored, so his legs go the way he goes */
        if (vr.sidestep && vr.sidestep()) {
            int waist = -1;
            for (int b = 0; b < mp->n && waist < 0; b++)
                if (mp->leg[b]) waist = b;
            double d[3] = {0, 0, 0};   /* (moved so his waist stays where the mirrored body has it) */
            if (waist >= 0)
                for (int r = 0; r < 3; r++) d[r] = Mm[waist].m[r][3] - M[waist].m[r][3];
            for (int b = 0; b < mp->n; b++)
                if (mp->leg[b]) {
                    Mm[b] = M[b];
                    for (int r = 0; r < 3; r++) Mm[b].m[r][3] += d[r];
                }
            /* ((Triforce) and from his neck up as the animation made it too: the game turns his head the way he goes, or to what he
               is locked on to, which the mirror turned the other way; moved so his neck stays where the mirrored body has it) */
            int neck = -1;
            for (int b = 0; b < mp->n && neck < 0; b++)
                if (mp->head[b]) neck = b;
            if (neck >= 0) {
                double h[3];
                for (int r = 0; r < 3; r++) h[r] = Mm[neck].m[r][3] - M[neck].m[r][3];
                for (int b = 0; b < mp->n; b++)
                    if (mp->head[b]) {
                        Mm[b] = M[b];
                        for (int r = 0; r < 3; r++) Mm[b].m[r][3] += h[r];
                    }
            }
        }
    }
    memcpy(mp->Mo, M, sizeof(Xf) * mp->n), memcpy(mp->Mmir, Mm, sizeof(Xf) * mp->n);
    if (mp->hand_l >= 0 && mp->hand_r >= 0) {   /* (what he holds in a hand to the other: his mirrored pose's sword hand is the right) */
        const Xf t = Mm[mp->hand_l];
        Mm[mp->hand_l] = Mm[mp->hand_r], Mm[mp->hand_r] = t;
        for (int h = 0; h < 2; h++) {   /* (each where its own pose is, reflected: the rest frames' reflection moves it when the two
                                           hands' rest places are not each other's mirror, as the child's are not) */
            const int b = h ? mp->hand_r : mp->hand_l;
            for (int r = 0; r < 3; r++) Mm[b].m[r][3] = r ? M[b].m[r][3] : -M[b].m[r][3];
        }
        const int ax = 2;   /* (z: a half turn about that axis of the hand's, so what he holds faces the right way, found in the headset) */
        if (ax >= 0)
            for (int h = 0; h < 2; h++) {
                Xf *x = &Mm[h ? mp->hand_r : mp->hand_l];
                for (int r = 0; r < 3; r++)
                    for (int k = 0; k < 3; k++)
                        if (k != ax) x->m[r][k] = -x->m[r][k];
            }
        if (vr.hands) vr.hands(mp, Mm);   /* (VR: what is in his hands turned further) */
    }
    for (int b = 0; b < mp->n; b++) {
        Xf L, pi;
        if (mp->par[b] < 0) L = Mm[b];
        else {
            if (!xf_inv(&Mm[mp->par[b]], &pi)) continue;
            xf_mul(&pi, &Mm[b], &L);
        }
        bone_write(c, ma.model, (uint32_t)part | ((uint32_t)b << 16), L.m);
    }
    for (int b = 0; b < mp->n; b++) ma_snap(c, slots, mp, b);
    if (vr.mirrored) vr.mirrored(c, ma.model);   /* (VR: his arms and head as mirrored taken as its arms' hook's own) */
    mp->written = 1;
    ma_done++;
}
static void ma_seen(Ctx *c, uint64_t actor) {   /* (his movement update: his model noted, for the late bone pass's hook;
                                                    with the mirror off too, for the things fixed always) */
    const uint64_t model = oot_call(c, 0x80994de0ULL, actor, 0, 0, 0);
    if (model == ma.model && actor == ma.actor) return;
    AcquireSRWLockExclusive(&ma_lock);
    ma.actor = actor, ma.model = model, ma.parts = 0;
    if (model && plausible(model, 0x30)) {
        const int np = (int)recomp_load32(c, model + 0x20);
        const uint64_t parts = recomp_load64(c, model + 0x28);
        for (int k = 0; k < np && k < 16 && ma.parts < MA_PARTS && plausible(parts, 8); k++) {
            const uint64_t pk = recomp_load64(c, parts + (uint64_t)k * 8);
            if (!plausible(pk, 8)) continue;
            const uint64_t inst = recomp_load64(c, pk);
            if (!plausible(inst + 0xf8, 8)) continue;
            const uint64_t bones = recomp_load64(c, inst + 0xf8);
            int seen = 0;
            for (int i = 0; i < ma.parts; i++) seen |= ma.part[i].bones == bones;
            if (seen || !plausible(bones, 0x28)) continue;
            if (ma_part_load(c, bones, &ma.part[ma.parts])) ma.part[ma.parts].written = 0, ma.parts++;
            else hos_log("right handed: part %d's skeleton not read", k);
        }
    }
    hos_log("right handed: Link %#llx, model %#llx: %d skeletons", (unsigned long long)actor, (unsigned long long)model, ma.parts);
    ReleaseSRWLockExclusive(&ma_lock);
}
static int ma_part_index(Ctx *c, uint64_t bones) {   /* (the part of the model with these bones, for its bone ids) */
    const int np = (int)recomp_load32(c, ma.model + 0x20);
    const uint64_t parts = recomp_load64(c, ma.model + 0x28);
    for (int k = 0; k < np && k < 16; k++) {
        const uint64_t pk = recomp_load64(c, parts + (uint64_t)k * 8);
        if (plausible(pk, 8) && plausible(recomp_load64(c, pk) + 0xf8, 8) && recomp_load64(c, recomp_load64(c, pk) + 0xf8) == bones) return k;
    }
    return -1;
}
/* the shield's placing (f_81500960: its bones from the base matrix x1, the skeleton x0): with his pose mirrored, a left arm's
   shield is mirrored too (the handle on its other side), its base reflected in one of its own axes and the placing run with
   that; the renderer turns its faces (gpu/vk mirror_draw_reflected). 1: done here, the game's own run skipped */
static __thread int shield_inside;
/* what is mirrored besides his pose: a table of actor name prefixes and the axis of each one's own base it is reflected in,
   read once a second from a file (lines "<prefix> <x|y|z>"; without one: the shield in x), so a thing's axis can be found
   while she watches. Their skeletons found again every half second among the actors near him (his list at +0x1b0) */
typedef struct {
    char prefix[40];
    int age;   /* (prefix@child or prefix@adult: that age's only, 1 child 2 adult; 0 both) */
    int always;   /* (a line ending in "always": put away, its K with the mirror off too: a fix of the game's own) */
    int hand, back;   /* (axes to reflect, bits x 1 y 2 z 4: in a hand, put away; back -1: the matrix K instead) */
    float K[12];      /* (put away: the base taken through this, rows of a 3x4 in the thing's own frame: the measured mirror) */
} MirItem;
static MirItem mir_items[32] = {{"Weapon_Shield_", 0, 1, 0, {0}}};
static int mir_items_n = 1;
/* the table as measured in the headset (2026-11-23/24): each thing's mirror in a hand and put away, by age */
static const char mir_items_builtin[] =
    "Weapon_Shield_Hylian@adult x K -0.8537 0.1319 -0.5042 0.1943 0.1245 0.9911 0.0505 -0.0093 -0.5058 0.0202 0.8626 0.0520\n"
    "Weapon_Shield_Hylian@child - -\n"
    "Weapon_Shield_Mirror@adult x K -0.8556 0.1269 -0.5020 0.1826 0.1202 0.9918 0.0476 -0.0128 -0.5034 0.0198 0.8629 0.0460\n"
    "Weapon_Shield_Mirror@child - K 0.8659 -0.0098 -0.5015 0.0305 0.0004 1.0001 -0.0182 0.0090 0.5006 0.0151 0.8652 -0.0416 always\n"
    "Weapon_Shield_Deku@adult x K -0.8663 0.0531 -0.4964 0.0428 0.0497 0.9983 0.0195 -0.0072 -0.4968 0.0083 0.8680 0.0094\n"
    "Weapon_Shield_Deku@child x K -0.4725 0.1887 -0.8605 0.1641 0.1693 0.9782 0.1214 -0.0221 -0.8654 0.0885 0.4936 0.0915\n"
    "Weapon_Shield_ x -\n"
    "Weapon_Sword_Kokiri@adult - K -0.8134 0.0477 0.5798 -0.2143 0.0584 0.9980 -0.0021 -0.0006 0.5782 -0.0320 0.8153 0.0690\n"
    "Weapon_Sheath_Kokiri@adult - K -0.8134 0.0477 0.5798 -0.2143 0.0584 0.9980 -0.0021 -0.0006 0.5782 -0.0320 0.8153 0.0690\n"
    "Weapon_Sword_Kokiri@child - K -0.4102 0.1057 0.9053 -0.2055 0.0925 0.9932 -0.0745 0.0162 0.9075 -0.0524 0.4175 0.1304\n"
    "Weapon_Sheath_Kokiri@child - K -0.4102 0.1057 0.9053 -0.2055 0.0925 0.9932 -0.0745 0.0162 0.9075 -0.0524 0.4175 0.1304\n"
    "Item_Ocarina_ x -\n"
    "Item_Hammer xy -\n"
    "Weapon_Sword_Master@adult - K -0.8716 0.0385 0.4883 -0.2508 0.0537 0.9978 0.0167 -0.0055 0.4867 -0.0405 0.8723 0.0735\n"
    "Weapon_Sheath_070@adult - K -0.8716 0.0385 0.4883 -0.2508 0.0537 0.9978 0.0167 -0.0055 0.4867 -0.0405 0.8723 0.0735\n"
    "Weapon_Sword_Biggoron@adult - K -0.7472 -0.1872 -0.6373 0.2956 -0.1369 0.9819 -0.1291 0.0316 -0.6508 0.0091 0.7598 0.1289\n"
    "Weapon_Sword_Biggoron@child - K -0.3239 0.0716 -0.9434 0.3341 0.0688 0.9969 0.0516 -0.0140 -0.9437 0.0485 0.3272 0.2375\n"
    "Weapon_Range_Hookshot x -\n"
    "Weapon_Range_Bow x -\n"
    "Weapon_Range_SlingShot xy -\n"
    "Item_Boomerang xy -\n"
    "Item_CojiroCucco - P\n"
    "Weapon_Sword_Master@child - K -0.4960 0.1490 0.8549 -0.3230 0.1267 0.9869 -0.0988 0.0337 0.8584 -0.0595 0.5087 0.1821\n"
    "Weapon_Sheath_070@child - K -0.4960 0.1490 0.8549 -0.3230 0.1267 0.9869 -0.0988 0.0337 0.8584 -0.0595 0.5087 0.1821\n"
    "Item_AlarmCucco - P\n"
    "Item_ZeldaLetter - P\n"
    "Item_WeirdEgg - P\n"
    "Item_ScrubBusinessSeed - P\n"
    "Item_MagicBean - P\n"
    "Item_PocketCucco - P\n"
    "Item_OddMushroom - P\n"
    "Item_OddPowder - P\n"
    "Item_PoacherSaw - P\n"
    "Item_EyeballFrog - P\n"
    "Item_EyeDrop - P\n"
    "Item_ClaimCheck - P\n"
    "Item_Prescription - P\n"
    "Item_RutoLetter - P\n";
static void mir_items_read(void) {   /* (the table, once) */
    static int done;
    if (done) return;
    done = 1;
    char line[256];
    const char *text = mir_items_builtin;
    static MirItem t[32];
    int n = 0;
    for (const char *q = text; n < 32 && *q;) {
        const char *e = strchr(q, '\n');
        size_t l = e ? (size_t)(e - q) : strlen(q);
        if (l >= sizeof line) l = sizeof line - 1;
        memcpy(line, q, l), line[l] = 0;
        q = e ? e + 1 : q + strlen(q);
        char pre[40], a[8] = "-", b[8] = "-";
        int used = 0;
        if (sscanf(line, "%39s %7s %7s%n", pre, a, b, &used) >= 2) {
            char *tag = strchr(pre, '@');
            t[n].age = 0;
            if (tag) {
                t[n].age = !strcmp(tag, "@child") ? 1 : !strcmp(tag, "@adult") ? 2 : 0;
                *tag = 0;
            }
            snprintf(t[n].prefix, sizeof t[n].prefix, "%s", pre);
            t[n].always = strstr(line, " always") != NULL;
            t[n].hand = t[n].back = 0;
            memset(t[n].K, 0, sizeof t[n].K);
            for (const char *p = a; *p; p++) t[n].hand |= *p == 'x' ? 1 : *p == 'y' ? 2 : *p == 'z' ? 4 : 0;
            if (!strcmp(b, "K")) {   /* (then 12 numbers: rows of the 3x4) */
                const char *p = line + used;
                int got = 0;
                for (; got < 12; got++) {
                    char *e;
                    t[n].K[got] = strtof(p, &e);
                    if (e == p) break;
                    p = e;
                }
                t[n].back = got == 12 ? -1 : 0;
            } else if (!strcmp(b, "P"))   /* (its place alone reflected through his body, in a hand or not: what he holds up) */
                t[n].back = -2;
            else
                for (const char *p = b; *p; p++) t[n].back |= *p == 'x' ? 1 : *p == 'y' ? 2 : *p == 'z' ? 4 : 0;
            n++;
        }
    }
    int changed = n != mir_items_n;
    for (int k = 0; !changed && k < n; k++) changed = strcmp(t[k].prefix, mir_items[k].prefix) || t[k].hand != mir_items[k].hand || t[k].age != mir_items[k].age || t[k].always != mir_items[k].always || t[k].back != mir_items[k].back || memcmp(t[k].K, mir_items[k].K, sizeof t[k].K);
    if (changed) memcpy(mir_items, t, sizeof t[0] * n), mir_items_n = n;
}
/* (the table's entry for a thing of this name at an age (1 child, 2 adult): the first that matches, -1 none) */
static int item_for(const char *name, int age) {
    for (int k = 0; k < mir_items_n; k++)
        if ((!mir_items[k].age || mir_items[k].age == age) && !strncmp(name, mir_items[k].prefix, strlen(mir_items[k].prefix))) return k;
    return -1;
}
#define MI_MAX 256
typedef struct { uint64_t bones, inst; char name[48]; } Found;   /* (a found thing's skeleton, its instance, its name) */
static Found mi_found[MI_MAX];
static int mi_n;
static SRWLOCK mi_lock = SRWLOCK_INIT;   /* (the found things: made anew aside, put here whole; a placing's look-up copies its own) */
static int mirrored_item(Ctx *c, uint64_t bones, Found *out) {   /* (this skeleton's thing among the found ones: 1, its copy in out) */
    static int64_t at;
    static SRWLOCK lock = SRWLOCK_INIT;
    const int64_t now = hos_now_ns();
    static uint64_t link_was;
    if (ma.actor != link_was) {
        AcquireSRWLockExclusive(&mi_lock);
        mi_n = 0, at = 0, link_was = ma.actor;
        ReleaseSRWLockExclusive(&mi_lock);
    }   /* (a new Link (an age switch, an area): his
                                                                         old things' skeletons are being deleted, found again now */
    if (now - at > 500000000LL && TryAcquireSRWLockExclusive(&lock)) {
        at = now;
        mir_items_read();
        static Found made[MI_MAX];
        int n = 0;
        const uint64_t link = ma.actor;
        const uint64_t list = plausible(link + 0x1b0, 8) ? recomp_load64(c, link + 0x1b0) : 0;
        char name[48];
        for (int i = 0; plausible(list, 1024 * 0x60) && i < 1024 && n < MI_MAX; i++) {
            const uint64_t w = recomp_load64(c, list + (uint64_t)i * 0x60 + 0x40);
            if (!w || !plausible(w, 0x40) || recomp_load64(c, w) != 0x84b45e18ULL || !actor_name(c, w, name)) continue;
            if (!strncmp(name, "NetGear", 7) && name[7] >= '0' && name[7] <= '9' && name[8] == '_')   /* (a NetPlay puppet's character's */
                memmove(name, name + 9, strlen(name + 9) + 1);                                          /* own copy: as the thing it is) */
            int any = 0;   /* (a thing the table mirrors at either age: whose it is, and so its age, is asked as it is placed) */
            for (int age = 1; age <= 2 && !any; age++) {
                const int it = item_for(name, age);
                any = it >= 0 && (mir_items[it].hand | mir_items[it].back);
            }
            if (!any) continue;
            const uint64_t model = oot_call(c, 0x80994de0ULL, w, 0, 0, 0);
            if (!plausible(model, 0x30)) continue;
            const uint64_t parts = recomp_load64(c, model + 0x28);
            const int np = (int)recomp_load32(c, model + 0x20);
            for (int k = 0; k < np && k < 8 && n < MI_MAX && plausible(parts, 8); k++) {
                const uint64_t pk = recomp_load64(c, parts + (uint64_t)k * 8);
                if (!plausible(pk, 8) || !plausible(recomp_load64(c, pk) + 0xf8, 8)) continue;
                made[n].inst = recomp_load64(c, pk), made[n].bones = recomp_load64(c, made[n].inst + 0xf8);
                snprintf(made[n++].name, sizeof made[0].name, "%s", name);
            }
        }
        AcquireSRWLockExclusive(&mi_lock);
        memcpy(mi_found, made, sizeof made[0] * (size_t)n), mi_n = n;
        ReleaseSRWLockExclusive(&mi_lock);
        ReleaseSRWLockExclusive(&lock);
    }
    /* (the thing still the one found: its instance's skeleton this one, not a deleted thing's place used again) */
    int got = 0;
    AcquireSRWLockShared(&mi_lock);
    for (int i = 0; i < mi_n && !got; i++)
        if (mi_found[i].bones == bones) *out = mi_found[i], got = 1;
    ReleaseSRWLockShared(&mi_lock);
    return got && plausible(out->inst + 0xf8, 8) && recomp_load64(c, out->inst + 0xf8) == bones;
}
/* his strap (Ph_ArmStrap, a physics bone whose simulation goes astray with the arm mirrored under it) where the mirror wants
   it: his own pose's strap reflected in his model's x, placed through his root's world as mirrored. Into his world entry and,
   when given, a thing's bone (the shield's ArmStrap, which follows his) relative to that thing's origin */
static void strap_place(Ctx *c, uint64_t thing_bones, uint64_t thing_inst, int reflected) {
    const MaPart *mp = &ma.part[0];
    const int part = ma_part_index(c, mp->bones);
    if (mp->strap < 0 || part < 0 || !mp->written) return;
    const uint64_t link_inst = recomp_load64(c, recomp_load64(c, recomp_load64(c, ma.model + 0x28) + (uint64_t)part * 8));
    const uint64_t worlds = recomp_load64(c, mp->bones + 0x20);
    if (!plausible(link_inst + 0x2d0, 12) || !plausible(worlds, (uint64_t)mp->n * 64)) return;
    Xf root, mi, T, S, t, want;
    xf_load(c, worlds, &root);
    if (!xf_inv(&mp->Mmir[0], &mi)) return;
    xf_mul(&root, &mi, &T);   /* (model to world, relative to his origin) */
    xf_id(&S);
    S.m[0][0] = -1;
    xf_mul(&T, &S, &t);
    xf_mul(&t, &mp->Mo[mp->strap], &want);   /* (reflected: the mirrored shield's strap) */
    Xf his;
    xf_mul(&T, &mp->Mmir[mp->strap], &his);   /* (his own, not turned inside out: the reflection through the bone's rest frames) */
    const uint64_t e = worlds + (uint64_t)mp->strap * 64;
    for (int k = 0; k < 4; k++)
        for (int r = 0; r < 3; r++) st_f(c, e + k * 16 + r * 4, his.m[r][k]);
    if (!thing_bones || !plausible(thing_inst + 0x2d0, 12)) return;
    const int strap_his = reflected ? 0 : 2;   /* (a shield only turned, or left as it is, keeps its strap on itself) */
    if (strap_his == 2) return;
    const uint64_t res = recomp_load64(c, thing_bones), tw = recomp_load64(c, thing_bones + 0x20);
    const int n = plausible(res + 0x38, 2) ? (int)recomp_load16(c, res + 0x38) : 0;
    const uint64_t arr = plausible(res + 0x10, 8) ? recomp_load64(c, res + 0x10) : 0;
    for (int b = 0; b < n && b < 16 && plausible(arr, (uint64_t)(b + 1) * 0x58) && plausible(tw, (uint64_t)(b + 1) * 64); b++) {
        char nm[64];
        if (!ma_name(c, arr + (uint64_t)b * 0x58, nm, 64) || strcmp(nm, "ArmStrap")) continue;
        for (int k = 0; k < 4; k++)
            for (int r = 0; r < 3; r++) {
                double v = k == 3 && strap_his ? his.m[r][3] : want.m[r][k];   /* (the child's: where his own strap is) */
                if (k == 3) v += ld_f(c, link_inst + 0x2d0 + r * 4) - ld_f(c, thing_inst + 0x2d0 + r * 4);
                st_f(c, tw + (uint64_t)b * 64 + k * 16 + r * 4, v);
            }
    }
}
/* his bracelet's bone (Ph_Bangle, a physics bone whose simulation goes astray with the arm mirrored under it): at rest on the
   wrist it hangs from, that wrist as mirrored, through his root's world as mirrored. Into his world entry */
static void bangle_place(Ctx *c) {
    const MaPart *mp = &ma.part[0];
    if (mp->bangle < 0 || !mp->written || ma_part_index(c, mp->bones) < 0) return;
    const uint64_t worlds = recomp_load64(c, mp->bones + 0x20);
    if (!plausible(worlds, (uint64_t)mp->n * 64)) return;
    Xf root, mi, T, t, want;
    xf_load(c, worlds, &root);
    if (!xf_inv(&mp->Mmir[0], &mi)) return;
    xf_mul(&root, &mi, &T);
    xf_mul(&T, &mp->Mmir[mp->par[mp->bangle]], &t);
    xf_mul(&t, &mp->bangle_rest, &want);
    const uint64_t e = worlds + (uint64_t)mp->bangle * 64;
    for (int k = 0; k < 4; k++)
        for (int r = 0; r < 3; r++) st_f(c, e + k * 16 + r * 4, want.m[r][k]);
}
/* whose things are mirrored: our Link, or another player's puppet (oot_rh_others: NetPlay's), each with its skeleton (the
   model's part with its hands), its age and whether its pose is mirrored now */
typedef struct {
    uint64_t actor, model, bones;
    int n, hand_l, hand_r, age, wanted, link;
} Owner;
static OotRhOthers others;   /* (NetPlay's puppets: none without it) */
void oot_rh_others(OotRhOthers fn) { others = fn; }
static int part_of(Ctx *c, uint64_t model, uint64_t bones) {   /* (the part of a model with these bones, -1 none) */
    if (!plausible(model, 0x30)) return -1;
    const int np = (int)recomp_load32(c, model + 0x20);
    const uint64_t parts = recomp_load64(c, model + 0x28);
    for (int k = 0; k < np && k < 16 && plausible(parts, (uint64_t)(k + 1) * 8); k++) {
        const uint64_t pk = recomp_load64(c, parts + (uint64_t)k * 8);
        if (plausible(pk, 8) && plausible(recomp_load64(c, pk) + 0xf8, 8) && recomp_load64(c, recomp_load64(c, pk) + 0xf8) == bones) return k;
    }
    return -1;
}
static uint64_t owner_inst(Ctx *c, const Owner *o) {   /* (the instance of the owner's part: its origin at +0x2d0) */
    const int part = part_of(c, o->model, o->bones);
    return part < 0 ? 0 : recomp_load64(c, recomp_load64(c, recomp_load64(c, o->model + 0x28) + (uint64_t)part * 8));
}
/* ((Scout, 11-26) how far a thing's base (its place in the world: base +0x30 and its instance's origin) is from the nearest of the
   owner's bones, metres: -1 not known. The things to mirror are found by name in the game's list of every actor (mirrored_item),
   so a thing of the same name elsewhere was mirrored too: Kakariko's Hylian Shield on show (0.8 scale, 7.6 m from him) was
   reflected and given his strap (strap_place), its strap mesh stretched from that shield across tens of metres, the long orange
   rod by his left arm. His own things are placed on him (hands, back, belt); another's from its own holder */
static double owner_dist(Ctx *c, const Owner *o, const Found *fd, uint64_t base) {
    const uint64_t inst = fd->inst, own = owner_inst(c, o);
    if (!own || !plausible(inst + 0x2d0, 12)) return -1;
    const uint64_t worlds = recomp_load64(c, o->bones + 0x20);
    if (!plausible(own + 0x2d0, 12) || !plausible(worlds, (uint64_t)o->n * 64)) return -1;
    double at[3];
    for (int r = 0; r < 3; r++)
        at[r] = ld_f(c, base + 0x30 + (uint64_t)r * 4) + ld_f(c, inst + 0x2d0 + (uint64_t)r * 4) - ld_f(c, own + 0x2d0 + (uint64_t)r * 4);
    double best = 1e18;
    for (int b = 0; b < o->n; b++) {
        double d2 = 0;
        for (int r = 0; r < 3; r++) {
            const double d = ld_f(c, worlds + (uint64_t)b * 64 + 0x30 + (uint64_t)r * 4) - at[r];
            d2 += d * d;
        }
        if (d2 < best) best = d2;
    }
    return sqrt(best);
}
/* a thing placed in one of the owner's hands (its base within 12 cm of Weapon_L's or Weapon_R's place, in the world): mirrored
   only there; put away (the back, the belt) it sits on the body, which is not mirrored */
static int in_owner_hand(Ctx *c, const Owner *o, const Found *fd, uint64_t base) {
    const uint64_t inst = fd->inst, own = owner_inst(c, o);
    if (!plausible(inst + 0x2d0, 12) || !own || o->hand_l < 0 || o->hand_r < 0) return 0;
    const uint64_t worlds = recomp_load64(c, o->bones + 0x20);
    if (!plausible(own + 0x2d0, 12) || !plausible(worlds, (uint64_t)o->n * 64)) return 0;
    double at[3];
    for (int k = 0; k < 3; k++) at[k] = ld_f(c, base + 0x30 + k * 4) + ld_f(c, inst + 0x2d0 + k * 4);
    for (int h = 0; h < 2; h++) {
        const uint64_t e = worlds + (uint64_t)(h ? o->hand_r : o->hand_l) * 64;
        double d2 = 0;
        for (int k = 0; k < 3; k++) {
            const double d = ld_f(c, e + 0x30 + k * 4) + ld_f(c, own + 0x2d0 + k * 4) - at[k];
            d2 += d * d;
        }
        if (d2 < 0.12 * 0.12) return 1;
    }
    return 0;
}
/* the owner of a found thing placed at base: whose bones it is nearest, within 0.75 m (our Link's when his are not known, as
   before); 0 nobody's (another player's puppet stands beside him: its things are near his bones too) */
static int owner_of(Ctx *c, const Found *fd, uint64_t base, int wanted, Owner *o) {
    const MaPart *mp = &ma.part[0];
    const Owner link = {ma.actor, ma.model, mp->bones, mp->n, mp->hand_l, mp->hand_r, oot_game_childhood() ? 1 : 2, wanted, 1};
    double best = owner_dist(c, &link, fd, base);
    if (best < 0) return *o = link, 1;
    *o = link;
    OotRhOther p[16];
    const int n = others ? others(c, p, 16) : 0;
    for (int i = 0; i < n; i++) {
        const Owner q = {p[i].actor, p[i].model, p[i].bones, p[i].n, p[i].hand_l, p[i].hand_r, p[i].child ? 1 : 2, p[i].mirrored, 0};
        const double d = owner_dist(c, &q, fd, base);
        if (d >= 0 && d < best) best = d, *o = q;
    }
    if (best < 0.75) return 1;
    static int told;   /* (the first few) */
    if (told < 10) told++, hos_log("right handed: a %s placed %.1f m from his bones and any puppet's: not mirrored", fd->name, best);
    return 0;
}
/* a thing's placing (f_81500960, f_81500720: its bones from the base matrix x1, the skeleton x0), for a thing in the table:
   its base reflected in its axis and the placing run with that; the renderer turns its faces. 1: done here */
/* ((Scout, 11-26) right-handed Link: an effect laid out in the frame of one of his center bones (no left/right mate: the spine,
   neck, head...; the sword's slash trail, Wpn_Sword_Slash_00's SwordBlur drawn by the game's WeaponBlurRenderer, is laid out
   in Spine_2's frame) followed the mirror's turn of that bone (S M F, F = B^-1 S B: kept a turn by the axis along his x turned
   round), so the trail's sideways axis pointed the other way and the slash arced over and behind him. Measured against the
   game's own swing: x and y the reflection's, z dot -1. Each such bone's world as the GPU will see it (his origin added) and
   that frame times F, the exact reflection of the game's own (F is its own inverse), to the renderer, which draws an effect
   whose emitter frame is the first in the second (gpu/vk/vk_draw.cpp mirror_effect_frame_fix). After his world pass, as the
   things he holds are placed (mirror_attach), once a pass */
static void mirror_frames_publish(Ctx *c) {
    static SRWLOCK lk = SRWLOCK_INIT;
    static float pairs[MA_BONES][24], last[MA_BONES][12];
    static int last_n;
    const MaPart *mp = &ma.part[0];
    const int part = ma_part_index(c, mp->bones);
    if (!mp->written || part < 0 || !TryAcquireSRWLockExclusive(&lk)) return;
    const uint64_t link_inst = recomp_load64(c, recomp_load64(c, recomp_load64(c, ma.model + 0x28) + (uint64_t)part * 8));
    const uint64_t worlds = recomp_load64(c, mp->bones + 0x20);
    int n = 0;
    if (plausible(link_inst + 0x2d0, 12) && plausible(worlds, (uint64_t)mp->n * 64)) {
        double org[3];
        for (int r = 0; r < 3; r++) org[r] = ld_f(c, link_inst + 0x2d0 + (uint64_t)r * 4);
        for (int b = 0; b < mp->n; b++) {
            if (mp->mate[b] != b) continue;
            Xf W, T;
            xf_load(c, worlds + (uint64_t)b * 64, &W);
            for (int r = 0; r < 3; r++) W.m[r][3] += org[r];
            xf_mul(&W, &mp->F[b], &T);
            for (int k = 0; k < 4; k++)
                for (int r = 0; r < 3; r++) pairs[n][k * 3 + r] = (float)W.m[r][k], pairs[n][12 + k * 3 + r] = (float)T.m[r][k];
            n++;
        }
    }
    int same = n == last_n;   /* (this pass's already sent: the same frames as last time) */
    for (int i = 0; i < n && same; i++) same = !memcmp(pairs[i], last[i], sizeof last[i]);
    if (n && !same) {
        void hos_vk_mirror_frames_publish(const float *pairs, int n);
        hos_vk_mirror_frames_publish(&pairs[0][0], n);
        for (int i = 0; i < n; i++) memcpy(last[i], pairs[i], sizeof last[i]);
        last_n = n;
    }
    ReleaseSRWLockExclusive(&lk);
}
static int mirror_attach(Ctx *c, uint64_t fn) {
    /* (never on the game's thread that makes and deletes things (BaseProcCreateAndDeleteThread): it places a
       thing as it is made, its skeleton and his not all there yet at a load or an age switch, and putting ours in there
       crashed the game; the game places those itself, ours from the next frame on */
    static __thread int maker = -1;
    if (maker < 0) {
        HosThread *t = hos_self();
        const char *n = t ? hos_thread_name(t) : NULL;
        maker = n && strstr(n, "CreateAndDelete") != NULL;
    }
    if (maker) return 0;
    if (vr.attach && vr.attach(c, fn)) return 1;   /* (VR's own placing first: its slingshot, its arrow, its cap) */
    if (shield_inside || !ma.parts) return 0;
    const int wanted = ma_wanted();
    if (wanted) bangle_place(c), mirror_frames_publish(c);
    Found fd;
    const uint64_t base = c->x[1];
    if (!mirrored_item(c, c->x[0], &fd) || !plausible(base, 64)) return 0;
    Owner o;
    if (!owner_of(c, &fd, base, wanted, &o)) return 0;   /* ((Scout, 11-26) a thing of the same name placed elsewhere: not his */
    const int it = item_for(fd.name, o.age);
    if (it < 0) return 0;
    const MirItem *mi = &mir_items[it];
    if (mi->back == -2 && vr.quest && o.link) vr.quest(mi->prefix);   /* (a thing only ever in his hand: a trade item) */
    const int hand = mi->back == -2 ? 0 : in_owner_hand(c, &o, &fd, base);
    if (!o.wanted && (hand || !mi->always || mi->back != -1)) return 0;   /* (the mirror off: only the always-fixed, put away) */
    const int axes = hand ? mi->hand : mi->back;
    if (!axes) return 0;
    const uint64_t m = (c->x[31] - 256) & ~15ULL;   /* (the reflected base on the guest's stack, the call's frame below it) */
    int odd;
    if (axes == -2) {   /* (its place reflected in his x, through his place; its turn as the game has it) */
        const uint64_t inst = fd.inst;
        if (!plausible(inst + 0x2d0, 12) || !plausible(o.actor + 0x328, 36)) return 0;
        double nx[3], d = 0, w[3];
        for (int r = 0; r < 3; r++) {
            nx[r] = ld_f(c, o.actor + 0x328 + (uint64_t)r * 12);   /* (the owner's x in the world: the first column of its rows) */
            w[r] = ld_f(c, base + 0x30 + (uint64_t)r * 4) + ld_f(c, inst + 0x2d0 + (uint64_t)r * 4);
            d += (w[r] - ld_f(c, o.actor + 0x31c + (uint64_t)r * 4)) * nx[r];
        }
        for (int k = 0; k < 16; k++) {
            uint32_t v = recomp_load32(c, base + (uint64_t)k * 4);
            if (k >= 12 && k < 15) {
                const float f = (float)(ld_f(c, base + (uint64_t)k * 4) - 2 * d * nx[k - 12]);
                memcpy(&v, &f, 4);
            }
            recomp_store32_sp(c, m + (uint64_t)k * 4, v);
        }
        odd = 0;
    } else if (axes > 0) {
        for (int k = 0; k < 16; k++) {
            uint32_t v = recomp_load32(c, base + (uint64_t)k * 4);
            if (k / 4 < 3 && (axes >> (k / 4) & 1) && k % 4 < 3) v ^= 0x80000000u;   /* (those columns: their axes turned round) */
            recomp_store32_sp(c, m + (uint64_t)k * 4, v);
        }
        odd = __builtin_popcount((unsigned)axes) & 1;
    } else {   /* (the base through K: base K, columns: the base's axes mixed by K's, its place moved by K's) */
        const float *K = mi->K;
        float B[4][4];   /* (column k, row r) */
        for (int k = 0; k < 4; k++)
            for (int r = 0; r < 4; r++) B[k][r] = ld_f(c, base + (uint64_t)(k * 16 + r * 4));
        for (int j = 0; j < 4; j++)
            for (int r = 0; r < 4; r++) {
                float v = j == 3 ? B[3][r] : 0;
                for (int i = 0; i < 3; i++) v += B[i][r] * K[i * 4 + j];
                if (r == 3) v = B[j][3];
                uint32_t bits;
                memcpy(&bits, &v, 4);
                recomp_store32_sp(c, m + (uint64_t)(j * 16 + r * 4), bits);
            }
        const double det = K[0] * (K[5] * K[10] - K[6] * K[9]) - K[1] * (K[4] * K[10] - K[6] * K[8]) + K[2] * (K[4] * K[9] - K[5] * K[8]);
        odd = det < 0;
    }
    Ctx call = *c;
    call.x[31] = m;
    shield_inside = 1;
    oot_call(&call, fn, c->x[0], m, c->x[2], c->x[8]);
    /* (his strap and the shield's where the mirrored shield's would hang, not with a bow or the slingshot in his hand: the shield
       is on his back then, and its strap put at the animation's arm stretched from there to his hand, which the controller
       drawing it has elsewhere) */
    const char *held = vr.held ? vr.held() : "";
    if (o.link && wanted && !strstr(held, "Bow") && !strstr(held, "SlingShot")) strap_place(c, c->x[0], fd.inst, odd);
    shield_inside = 0;
    if (odd) {   /* (reflected: its bones' turns, rows, to the renderer: the draws it turns the faces of) */
        extern void hos_vk_mirror_publish(const float *turns, int n);
        const uint64_t worlds = recomp_load64(c, c->x[0] + 0x20);
        const uint64_t head = recomp_load64(c, c->x[0]);
        int n = plausible(head + 56, 2) ? (int)recomp_load16(c, head + 56) : 0;
        if (n > 8) n = 8;
        float t[16 * 12];
        int got = 0;
        for (int b = 0; b < n && got < 16 && plausible(worlds, (uint64_t)(b + 1) * 64); b++)   /* (rows of the 3x4, the place last in each: as */
            for (int q = 0, g = got++; q < 12; q++)                                             /* kept, relative to its origin) */
                t[g * 12 + q] = ld_f(c, worlds + (uint64_t)b * 64 + (q % 4) * 16 + (q / 4) * 4);
        if (got) hos_vk_mirror_publish(t, got);
    }
    return 1;
}
int hos_oot_shield_attach(Ctx *c) { return mirror_attach(c, 0x81500960ULL); }
int hos_oot_sword_attach(Ctx *c) { return mirror_attach(c, 0x81500720ULL); }

/* ((Scout, 11-26) right-handed: the charged spin turned the same way as the left-handed game's. The game picks between its two
   charged spins (states ChargeAttack and ChargeAttackReverse: the spin and the same spin the other way round) from his pose as
   he charges, and that pose is the mirrored one, so it picked the reverse spin, which the mirror turned round again: the
   left-handed game's way. Measured: the game picks ChargeAttack mirror off, ChargeAttackReverse mirror on; with the mirror
   held off only while he charges (state ChargeWait) it picks ChargeAttack again. Its list of the spins' names (pointers in
   its data: "ChargeAttackReverse", "ChargeAttack", "RotationCut_ChargeNoMP", "RotationCut_Charge", "RotationCut_ChargeFull";
   found once by those values) has its first two swapped while the mirror is on: the game's pick, made from the mirrored pose,
   asks for the other spin, and the mirror makes that the right-handed one. Swapped back when the mirror goes off */
static void spin_names_place(Ctx *c, int mirrored) {
    static SRWLOCK lk = SRWLOCK_INIT;
    static int looked, swapped;
    static uint64_t table;
    if (!TryAcquireSRWLockExclusive(&lk)) return;
    if (!looked && mirrored) {   /* (looked for once, the first time the mirror is on: no cost left-handed) */
        looked = 1;
        static const char rev[] = "ChargeAttackReverse", norm[] = "ChargeAttack";
        uint64_t s_rev = 0, s_norm[4] = {0};
        int nn = 0;
        for (uint64_t a = hos_image_base + 1; a + sizeof rev <= hos_image_end; a++) {   /* (the strings, NUL before and after) */
            if (recomp_load8(c, a) != 'C' || recomp_load8(c, a - 1) != 0) continue;
            int k = 0;
            while (k < (int)sizeof rev && recomp_load8(c, a + (uint64_t)k) == (uint8_t)rev[k]) k++;
            if (k == (int)sizeof rev && !s_rev) s_rev = a;
            if (k == (int)sizeof norm - 1 && recomp_load8(c, a + sizeof norm - 1) == 0 && nn < 4) s_norm[nn++] = a;
        }
        for (uint64_t a = (hos_image_base + 7) & ~7ULL; s_rev && !table && a + 16 <= hos_image_end; a += 8)
            if (recomp_load64(c, a) == s_rev)
                for (int k = 0; k < nn; k++)
                    if (recomp_load64(c, a + 8) == s_norm[k]) table = a;
        hos_log("right handed: the charged spins' names %s%#llx", table ? "at " : "not found ", (unsigned long long)table);
    }
    if (table && mirrored != swapped) {
        const uint64_t a = recomp_load64(c, table), b = recomp_load64(c, table + 8);
        recomp_store64(c, table, b), recomp_store64(c, table + 8, a);
        swapped = mirrored;
        static int told;
        if (told < 4) told++, hos_log("right handed: the charged spins' names %s", mirrored ? "swapped (right-handed)" : "as the game has them");
    }
    ReleaseSRWLockExclusive(&lk);
}
/* the world pass's start (f_81501400, x0 the skeleton, x1..x2 its bones: its ranges may run on several workers): his
   locals mirrored before any of his worlds is made from them; the lock waited for, so no range reads them half done */
void hos_oot_world_pass(Ctx *c) {
    if (!ma.parts) return;
    const uint64_t bones = c->x[0];
    int i = 0;
    while (i < ma.parts && ma.part[i].bones != bones) i++;
    if (i == 0) spin_names_place(c, ma_wanted());
    if (i == ma.parts || !ma_wanted()) return;
    /* (VR's arms hook and the mirror as one step (host/vr_body.c): its lock held across both, its hook only for the
       animation's new write in the first range of his world pass to get here; the other ranges find the mirror done and leave
       his locals alone while they make their worlds from them) */
    static __thread int inside;   /* (a world pass started by the guest calls below: no lock taken twice) */
    if (inside) return;
    inside = 1;
    if (vr.pass_lock) vr.pass_lock(1);
    AcquireSRWLockExclusive(&ma_lock);
    MaPart *mp = &ma.part[i];
    if (i < ma.parts && mp->bones == bones && recomp_load64(c, bones) == mp->res && plausible(ma.actor, 0x330) &&
        recomp_load64(c, ma.actor) == 0x84b45e18ULL) {
        const uint64_t slots = recomp_load64(c, bones + 0x18);
        int fresh = !mp->written;
        for (int b = 0; !fresh && b < mp->n; b++) fresh = !ma_same(c, slots, mp, b);
        if (fresh) {
            if (i == 0 && vr.pass_arms) vr.pass_arms(c);   /* (VR: this write's arms on the controllers first) */
            const int part = ma_part_index(c, bones);
            if (part >= 0) ma_part_mirror(c, part, mp);
        } else ma_skipped++;
    }
    const int64_t now = hos_now_ns();
    if (now - ma.told_at > 5000000000LL) {
        ma.told_at = now, ma_done = ma_skipped = 0;
    }
    ReleaseSRWLockExclusive(&ma_lock);
    if (vr.pass_lock) vr.pass_lock(0);
    inside = 0;
}


/* ---- for VR (host/vr_body.c) ---- */
void oot_rh_vr(const OotRhVr *hooks) { vr = *hooks; }
void oot_rh_lift(Ctx *c, uint64_t actor) { ma_seen(c, actor); }
int oot_rh_on(void) { return ma.parts && ma_wanted(); }
uint64_t oot_rh_model(void) { return ma.model; }
const MaPart *oot_rh_part0(void) { return &ma.part[0]; }   /* (zeroed until his model is found) */
int oot_rh_part_index(Ctx *c, uint64_t bones) { return ma.model ? ma_part_index(c, bones) : -1; }
int *oot_rh_placing(void) { return &shield_inside; }
/* Weapon_L's and Weapon_R's world matrices now (rows of a 3x4, metres, his model's origin added): bits of the ones known */
int oot_rh_hand_worlds(Ctx *c, float m[24]) {
    int ok = 0;
    memset(m, 0, 24 * sizeof *m);
    const MaPart *mp = &ma.part[0];
    const int part = ma.model ? ma_part_index(c, mp->bones) : -1;
    const uint64_t inst = part >= 0 ? recomp_load64(c, recomp_load64(c, recomp_load64(c, ma.model + 0x28) + (uint64_t)part * 8)) : 0;
    const uint64_t worlds = part >= 0 ? recomp_load64(c, mp->bones + 0x20) : 0;
    if (part >= 0 && plausible(inst + 0x2d0, 12) && plausible(worlds, (uint64_t)mp->n * 64))
        for (int h = 0; h < 2; h++) {
            const int b = h ? mp->hand_r : mp->hand_l;
            if (b < 0 || b >= mp->n) continue;
            const uint64_t e = worlds + (uint64_t)b * 64;   /* (columns of 4 floats: the place last, from his model's origin) */
            for (int r = 0; r < 3; r++) {
                for (int k = 0; k < 4; k++) m[h * 12 + r * 4 + k] = ld_f(c, e + (uint64_t)k * 16 + (uint64_t)r * 4);
                m[h * 12 + r * 4 + 3] += ld_f(c, inst + 0x2d0 + (uint64_t)r * 4);
            }
            int finite = 1;
            for (int k = 0; k < 12; k++) finite &= isfinite(m[h * 12 + k]) != 0;
            if (finite) ok |= 1 << h;
        }
    return ok;
}
