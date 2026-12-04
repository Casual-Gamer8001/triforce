/* (Triforce VR) VR's side in the game (vr_game.h), Ocarina of Time 1.1.1, for the renderer's VR (gpu/vk/vk_xr.cpp, through
   its table: rx_xr).

   The camera update (f_804e48c0) chooses its position, target and up, then builds the look-at camera from them and, further
   on, the perspective projection from the camera's vertical angle. Its site where every path of that choice joins
   (0x804e4e50, nx2/oot_patches.py patch_vr) has them in d0-d2, d3-d5 and s7, s16, s6: for the gameplay camera the head's
   pose is put on them there (hos_vr_camera). The site after the angle's load (0x804e52f8, ldr s0, [x19, #0x13c]) puts the
   headset's lens in its place for the same camera (hos_vr_lens). Rendering and the game's culling both follow, as they read
   what the update made. While an event plays (a cutscene, a conversation) the events' camera follows the head instead, from
   where the event puts it. In first person Link faces where the head looks (turn_link) and strafes when moved sideways or
   back (vr_pad_read). The Debug tab's free camera, when on, has the camera to itself.

   Reads of the game's memory go through oot_game_data.h, which answers 0 for a page that is not committed; writes only into
   memory committed read-write (poke). */
#include "vr_game.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "../gpu/vk/oot_game_data.h"
#include "../gpu/vk/vk_api.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

const MkwVkXr *rx_xr(void);   /* (rx_backend.c) */
int rx_option(int id, int otherwise);

static const uint8_t *gw(void) { return (const uint8_t *)GP(0); }
static int rd(uint64_t a, void *out, size_t n) { return oot_data_rd(gw(), a, out, n); }
static uint64_t rd_ptr(uint64_t a) { return oot_data_ptr(gw(), a); }
static uint64_t now_ns(void) { return (uint64_t)hos_now_ns(); }

/* n bytes at a are committed read-write memory of the game's */
static int game_rw(uint64_t a, size_t n) {
    /* (the game's heap is committed read-write whole (host/hos_mem.c): no VirtualQuery there, which costs milliseconds a
       call in this address space (gpu/vk/oot_game_data.h oot_data_rd); first person's poke runs every frame) */
    if (a >= HOS_HEAP_BASE && a - HOS_HEAP_BASE < hos_heap_size && n <= hos_heap_size - (a - HOS_HEAP_BASE)) return 1;
    MEMORY_BASIC_INFORMATION mi;
    if (!a || a >= OOT_DATA_SPACE || n > OOT_DATA_SPACE - a || !VirtualQuery(GP(a), &mi, sizeof mi) || mi.State != MEM_COMMIT ||
        !(mi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) || (mi.Protect & PAGE_GUARD))
        return 0;
    return (const uint8_t *)GP(a) + n <= (const uint8_t *)mi.BaseAddress + mi.RegionSize;
}
static int poke(uint64_t a, const void *from, size_t n) {
    if (!game_rw(a, n)) return 0;
    memcpy(GP(a), from, n);
    HOS_WRITTEN(GP(a), n);
    return 1;
}

/* the renderer's VR, NULL without it; and a VR row's value (gpu/vk/vk_menu.cpp vk_xr_cfg) */
static const MkwVkXr *xr(void) { return rx_xr(); }
static const char *cfg_value(const char *key) {
    const MkwVkXr *x = xr();
    return x && x->cfg ? x->cfg(key) : "";
}
static int cfg_int(const char *key) { return atoi(cfg_value(key)); }
static int head_active(void) {
    const MkwVkXr *x = xr();
    return x && x->head_active();
}

static double reg_d(const Ctx *c, int r) {
    double v;
    memcpy(&v, &c->vreg[r][0], 8);
    return v;
}
static void set_d(Ctx *c, int r, double v) { memcpy(&c->vreg[r][0], &v, 8), c->vreg[r][1] = 0; }
static float reg_s(const Ctx *c, int r) {
    float v;
    memcpy(&v, &c->vreg[r][0], 4);
    return v;
}
static void set_s(Ctx *c, int r, float v) {
    c->vreg[r][0] = c->vreg[r][1] = 0;
    memcpy(&c->vreg[r][0], &v, 4);
}

/* Link: his actor, his feet and his rotation (nine floats, a 3x3 matrix by rows) beside them */
static uint64_t player(void) {
    /* ((Triforce VR) the game's own pointer to him, else Link as vr_body.c found him: at a start from a file the pointer is
       filled only after its first event, which began third person) */
    const uint64_t a = oot_data_player(gw());
    return a ? a : vr_body_link();
}
static int player_pos(float xyz[3]) {
    const uint64_t a = player();
    return a && rd(a + 0x31c, xyz, 12) && isfinite(xyz[0]) && isfinite(xyz[1]) && isfinite(xyz[2]);
}
static int player_rot(float m[9]) {
    const uint64_t a = player();
    if (!a || !rd(a + 0x328, m, 36)) return 0;
    for (int i = 0; i < 9; i++)
        if (!isfinite(m[i])) return 0;
    return 1;
}

/* an event plays (a cutscene, a conversation): the event manager's singleton (main+0x4c7e090) holds the manager, whose +104
   is the event running, 0 when none. The event camera updates every frame whether one plays or not. */
static uint64_t oot_event(void) {
    const uint64_t singleton = rd_ptr(OOT_DATA_MAIN + 0x4c7e090), events = singleton ? rd_ptr(singleton) : 0;
    return events ? rd_ptr(events + 104) : 0;
}
static int oot_event_playing(void) { return oot_event() != 0; }
/* ((Triforce VR) the event's name, kept in the event at +0x14: "Dm_SY_BancChangeGo", "Npc_Hylia_Talon_Child_D_T"...) */
static void oot_event_name(uint64_t event, char out[64]) {
    out[0] = 0;
    if (!event || !rd(event + 0x14, out, 63)) out[0] = 0;
    out[63] = 0;
}
/* Link's state's name (his component 107's name at +at: 0x244 his state, "Wait", "CrouchGuard"...; 0x34c his upper body's,
   "BowChargeUpper"...), "" when there is none */
static void oot_link_state_at(char out[48], uint32_t at) {
    out[0] = 0;
    const uint64_t actor = player(), components = actor ? rd_ptr(actor + 0x270) : 0;
    const uint64_t c107 = components ? rd_ptr(components + 107 * 8) : 0;
    if (!c107 || !rd(c107 + at, out, 47)) out[0] = 0;
    out[47] = 0;
}
static int oot_childhood(void) {
    int child = 1;
    oot_data_flag(gw(), "Sequence_IsChildhood", &child);
    return child;
}
/* the game paused by its own menus (its three pause steps' flags) */
static int oot_paused(void) {
    int p = 0, pre = 0, post = 0;
    oot_data_flag(gw(), "Sequence_IsPause", &p), oot_data_flag(gw(), "Sequence_IsPreGamePause", &pre);
    oot_data_flag(gw(), "Sequence_IsPostGamePause", &post);
    return p || pre || post;
}

int vr_game_paused(void) { return oot_paused(); }
/* ((Triforce) host/oot_b_extra.c: Link's component 107 (his states, his action masks), 0 when he is not there; and whether
   the game is in free play: not paused, no event (a conversation, a cutscene, an item got), Link not in a scripted state */
uint64_t vr_game_link_c107(void) {
    const uint64_t actor = player(), components = actor ? rd_ptr(actor + 0x270) : 0;
    return components ? rd_ptr(components + 107 * 8) : 0;
}
int vr_game_rd(uint64_t a, void *out, size_t n) { return rd(a, out, n); }
uint64_t vr_game_link_actor(void) { return player(); }
uint64_t vr_game_link_component(int n) {   /* (host/oot_shield_button.c: component 109, the shield's aim) */
    const uint64_t actor = player(), components = actor ? rd_ptr(actor + 0x270) : 0;
    return components ? rd_ptr(components + (uint64_t)n * 8) : 0;
}
int vr_game_poke(uint64_t a, const void *from, size_t n) { return poke(a, from, n); }
int vr_game_free_play(void) {
    if (oot_paused() || oot_event_playing()) return 0;
    char st[48];
    oot_link_state_at(st, 0x244);
    return st[0] && strncmp(st, "Demo", 4) && strncmp(st, "Evt", 3);
}
/* ((Triforce VR) Link moving sideways: sidehops and walking locked on (vr_body.c: his legs left as the animation makes them) */
static volatile int g_sidestep;
static uint64_t g_throw_until;   /* (Link turned the way of a throw until then, not the head's way) */
static double g_throw_power = 1;   /* (hos_vr_throw_velocity: the throw's speed scale, until then) */
static uint64_t g_power_until;
static int face_link(uint64_t actor, float s, float co);
int vr_game_sidestep(void) { return g_sidestep; }
void hos_vr_screen(Ctx *c, int open) {
    if (!xr()) return;
    const uint64_t param = oot_data_ptr(gw(), c->x[0] + 32) & ~3ULL, text = param ? oot_data_ptr(gw(), param) : 0;
    char name[16] = "";
    if (!text || !oot_data_rd(gw(), text, name, sizeof name - 1)) return;
    name[sizeof name - 1] = 0;
    if (strncmp(name, "ShortCutBG_00", 13)) return;
    xr()->item_bar(open);
    hos_log("vr: the item bar %s", open ? "opened" : "closed");
}
static volatile int g_item_out;   /* (vr_tick: an item in his hand, not the sword) */
static char g_held[96];          /* (vr_tick: the item in his hand, its model's name; "" none) */
const char *vr_game_held(void) { return g_held; }
int vr_game_two_handed(void) {
    if (g_item_out) return 0;
    char weapon[64] = "";
    oot_data_text(gw(), "PlayerStatus.EquipWeapon", weapon);
    return strstr(weapon, "Biggoron") != NULL;
}

/* ---- ((Triforce VR) his head's item for the gestures: a mask or the Lens of Truth, worn by a flag of the game data beside
   PlayerStatus.EquipHeadArmor, which keeps the item while it is off (the game's own D-pad up sets and clears it). The flag set
   through the game's setter for a Bool (f_806a2b20: the manager, the value, the hash); another item put in the member through
   the game's setter for a struct's text member (f_80464840), and the pouch then takes the equipment again (f_80f401b0), as the
   game's own Equipment page does ---- */
#define WORN_HEAD 0xc27c80fbu
static int worn_head(void) {
    const uint64_t e = oot_data_entry(gw(), 0, 0x18, WORN_HEAD);
    uint8_t b = 0;
    return e && rd(e + 0x16, &b, 1) && (b & 1);
}
static void game_call(Ctx *c, uint64_t fn, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    A64Fn f = a64_lookup(fn);
    if (!f) return;
    const Ctx saved = *c;
    c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
    c->x[0] = a0, c->x[1] = a1, c->x[2] = a2, c->x[3] = a3;
    f(c);
    *c = saved;
}
static void worn_head_set(Ctx *c, int on) {
    const uint64_t mgr = oot_data_gdm(gw());
    if (mgr) game_call(c, 0x806a2b20ULL, mgr, (uint64_t)(on != 0), WORN_HEAD, 0);
}
static void head_item_set(Ctx *c, const char *value) {
    A64Fn set = a64_lookup(0x80464840ULL);
    const uint64_t mgr = oot_data_gdm(gw()), desc = oot_data_entry(gw(), 32, 0x20, oot_data_hash("PlayerStatus"));
    const size_t n = strlen(value) + 1;
    if (!set || !mgr || !desc || n > 64) return;
    const Ctx saved = *c;
    c->x[31] = (c->x[31] - 0x100) & ~0xfULL;
    const uint64_t handle = c->x[31] + 0x80, ptr = handle + 0x10, text = ptr + 0x10;
    recomp_store64(c, handle, desc), recomp_store64(c, handle + 8, 0);
    for (size_t i = 0; i < n; i++) recomp_store8(c, text + i, (uint8_t)value[i]);
    recomp_store64(c, ptr, text);
    c->x[0] = mgr, c->x[1] = ptr, c->x[2] = handle, c->x[3] = oot_data_hash("EquipHeadArmor");
    set(c);
    *c = saved;
}
/* an item got once (struct 0xade0ef78's Bool of its name): the Lens of Truth only once it is his */
static int got_once(const char *name) {
    const uint64_t desc = oot_data_entry(gw(), 32, 0x20, 0xade0ef78u), members = desc ? rd_ptr(desc + 8) : 0;
    uint32_t size = 0;
    if (!members || !rd(desc + 20, &size, 4) || !size) return 0;
    const uint32_t h = oot_data_hash(name);
    for (uint32_t k = 0, i = h % size; k < size; k++, i = (i + 1) % size) {
        uint32_t pair[2];
        if (!rd(members + (uint64_t)i * 8, pair, 8) || !pair[0]) return 0;
        if (pair[0] != h) continue;
        const uint64_t e = oot_data_entry(gw(), 0, 0x18, pair[1]);
        uint8_t b = 0;
        return e && rd(e + 0x16, &b, 1) && (b & 1);
    }
    return 0;
}
static int head_sync;   /* (pad reads left to wait for the manager to take the new item: then the pouch takes it) */
static char head_want[64];   /* (the item head_sync waits for) */
static char last_mask[64];   /* (the last mask in the member: dragged on again after the Lens of Truth took its place) */
static void head_take(Ctx *c, int request) {
    char now[64] = "";
    oot_data_text(gw(), "PlayerStatus.EquipHeadArmor", now);
    if (request == 3) worn_head_set(c, 0), hos_log("vr: head: off");
    else if (request == 1 && strstr(now, "Mask")) worn_head_set(c, 1), hos_log("vr: head: %s on", now);
    else if (request == 1 && last_mask[0]) {   /* (the Lens in its place: the last mask back) */
        head_item_set(c, last_mask), snprintf(head_want, sizeof head_want, "%s", last_mask), head_sync = 60;
        worn_head_set(c, 1), hos_log("vr: head: %s on (in place of the Lens of Truth)", last_mask);
    }
    else if (request == 2) {
        static const char lens[] = "Armor_GlassTruth";
        if (!got_once(lens)) {
            hos_log("vr: head: the Lens of Truth asked for, not his yet");
            return;
        }
        if (strcmp(now, lens)) head_item_set(c, lens), snprintf(head_want, sizeof head_want, "%s", lens), head_sync = 60;
        worn_head_set(c, 1), hos_log("vr: head: the Lens of Truth on%s", strcmp(now, lens) ? " (in place of the mask)" : "");
    }
}
static void head_sync_step(Ctx *c) {
    if (head_sync <= 0) return;
    char now[64] = "";
    oot_data_text(gw(), "PlayerStatus.EquipHeadArmor", now);
    if (!strcmp(now, head_want) || --head_sync == 0) {
        head_sync = 0;
        const uint64_t ps = rd_ptr(0x84c9e0d0ULL), pch = ps ? rd_ptr(ps) : 0;   /* (the pouch at [[main 0x84c9e0d0]]) */
        if (pch) game_call(c, 0x80f401b0ULL, pch, 0, 0, 0);
    }
}
/* ((Triforce VR) Link shows an item (a quest item: EvtShowItemSuccess, EvtShowItemFailure, and putting it back, EvtGet, in
   the ShowItem event) */
int vr_game_showing_item(void) {
    char state[48];
    oot_link_state_at(state, 0x244);
    if (!strncmp(state, "EvtShowItem", 11)) return 1;
    if (!strcmp(state, "EvtGet")) {
        char name[64];
        oot_event_name(oot_event(), name);
        return !strcmp(name, "ShowItem");
    }
    return 0;
}
int vr_game_childhood(void) { return oot_childhood(); }

static uint64_t head_camera;   /* x19 of the update the head's view was put on (0: none); the game's thread alone */


/* First person's hiding of Link: the game fades him out when its camera comes close, through two of his components'
   alphas (the components at actor +0x270; at their +0x260 an object of vtable main+0x4b4a5a0 with its alpha at +0x118, at
   +0x278 one of vtable main+0x4b4b4a8 with its alpha at +0x130). Below zero they stay hidden through the game's easing back
   toward 1, every frame; what he holds is drawn by other actors and stays. Written while first person is on. */
static void hide_link(uint64_t actor) {
    static const struct { uint32_t slot; uint64_t vtable; uint32_t field; } fades[] = {
        {0x260, OOT_DATA_MAIN + 0x4b4a5a0, 0x118}, {0x278, OOT_DATA_MAIN + 0x4b4b4a8, 0x130}};
    static const float hidden = -1.0f;
    const uint64_t components = rd_ptr(actor + 0x270);
    if (!game_rw(components, 0x280)) return;
    for (unsigned i = 0; i < 2; i++) {
        const uint64_t object = rd_ptr(components + fades[i].slot);
        if (!game_rw(object, fades[i].field + 4)) continue;
        if (rd_ptr(object) == fades[i].vtable) poke(object + fades[i].field, &hidden, sizeof hidden);
    }
}

/* First person (VR_CAMERA first): the camera at Link's eyes, from his feet, his facing and his age; the offsets VR_EYE_UP,
   _SIDE and _FORWARD (centimetres, -30..30) move it from the place found right in a Quest 3 (below). 0 while there is no Link. */
static double base_s, base_c;   /* (below: the game's own camera's level way) */
static double head_s, head_c;   /* (below: the head's view's level way, set by turn_link at head_at) */
static volatile uint64_t head_at;
static int first_person_eye(double eye[3]) {
    if (strcmp(cfg_value("VR_CAMERA"), "first")) return 0;
    const uint64_t actor = player();
    float feet[3], m[9];
    if (!actor || !player_pos(feet) || !player_rot(m)) return 0;
    double fx = m[2], fz = m[8], n = sqrt(fx * fx + fz * fz);   /* his facing: the rotation's third column, level */
    if (!(n > 1e-4)) fx = base_s, fz = base_c, n = 1;   /* ((Triforce VR) his rotation not set yet: the camera's level way */
    /* ((Triforce VR) the eyes put ahead of him the way the view looks (the head and the right stick's turn), not the way he
       faces: turned past him (the stick's half turn before he follows, or the game holding his facing) the view pivots over
       his body instead of looking back into it from in front of his face */
    if (now_ns() - head_at < 200000000ull) fx = head_s, fz = head_c, n = 1;
    fx /= n, fz /= n;
    /* (the eyes on Link whatever the headset's own place (vk_xr_camera in_place): adult 1.43 m and 16 cm ahead of his feet, young
       Link 0.97 m and 12 cm, both found right in a Quest 3) */
    const int child = oot_childhood();
    double up = (child ? 0.97 : 1.43) + cfg_int("VR_EYE_UP") / 100.0;
    double crawl_ahead = 0;   /* ((Triforce VR) crawling: the eyes 10 cm further ahead, eased as the crouch's drop (below) */
    {   /* ((Triforce VR) crouched (a crawlspace too: Crouch, CrouchLockOnMove...): the eyes down by as much as his neck is
           below its height standing still, eased over about a tenth of a second) */
        static double stand = -1, drop, target;
        static int stand_child = -1;
        static uint64_t at;
        char state[48];
        oot_link_state_at(state, 0x244);
        const int crouch = !strncmp(state, "Crouch", 6);
        double neck;
        const int have = vr_body_neck_height(&neck);
        if (child != stand_child) stand = -1, stand_child = child;
        if (have && !strcmp(state, "Wait")) stand = stand < 0 ? neck : stand + 0.05 * (neck - stand);
        if (!crouch) target = 0;
        else if (have && stand > 0) target = fmax(0.0, stand - neck);
        const uint64_t t = now_ns();
        const double dt = at ? (t - at) / 1e9 : 0;
        at = t;
        drop += (target - drop) * (dt > 0 && dt < 0.5 ? 1.0 - exp(-dt / 0.1) : 1.0);
        up -= drop;
        /* (crawling, his origin is about at his hips: the eyes there would sit in his body) */
        static double crawl_fwd;
        const double crawl_target = !strncmp(state, "Crawl", 5) ? 0.10 : 0.0;
        crawl_fwd += (crawl_target - crawl_fwd) * (dt > 0 && dt < 0.5 ? 1.0 - exp(-dt / 0.1) : 1.0);
        crawl_ahead = crawl_fwd;
    }
    const double ahead = (child ? 0.12 : 0.16) + cfg_int("VR_EYE_FORWARD") / 100.0 + crawl_ahead, side = cfg_int("VR_EYE_SIDE") / 100.0;
    eye[0] = feet[0] + ahead * fx - side * fz;   /* his right: (-fz, 0, fx) */
    eye[1] = feet[1] + up;
    eye[2] = feet[2] + ahead * fz + side * fx;
    /* (VR_BODY arms: he stays drawn, his arms on the controllers and his head hidden by vr_body.c; hidden: all of him) */
    if (strcmp(cfg_value("VR_BODY"), "arms") && !oot_paused()) hide_link(actor);   /* ((Triforce VR) whole in the menus) */
    return 1;
}

static volatile uint64_t fp_eye_at;   /* when first person's eyes were last put on the gameplay camera */
static SRWLOCK anchor_lock = SRWLOCK_INIT;
static double anchor_feet[3];       /* Link's feet at the gameplay camera's last update with the head's view (anchor_lock) */
static uint64_t anchor_at;
int vr_first_person_now(void) { return now_ns() - fp_eye_at < 200000000ull; }
int vr_play_anchor(double feet[3]) {
    AcquireSRWLockShared(&anchor_lock);
    const int ok = anchor_at && now_ns() - anchor_at < 200000000ull;
    if (ok) memcpy(feet, anchor_feet, sizeof anchor_feet);
    ReleaseSRWLockShared(&anchor_lock);
    return ok;
}

static volatile uint64_t fp_at;     /* when Link was last turned to the head in first person */
static volatile uint64_t play_at;   /* when the gameplay camera last updated outside an event */
static volatile int hooks_on;       /* the camera hook has run with a session: play_at is kept */


/* Link aims a ranged item: his upper body in the bow's (the slingshot's too) or the hookshot's states */
static int link_aims(void) {
    char upper[48];
    oot_link_state_at(upper, 0x34c);
    return !strncmp(upper, "Bow", 3) || !strncmp(upper, "Hookshot", 8);
}


static volatile int g_hand_out;
int vr_game_hand_held(void) { return g_hand_out; }
static volatile int g_ocarina;   /* (vr_tick: Link plays the ocarina) */
int vr_game_ocarina(void) { return g_ocarina; }
static volatile int g_carry;   /* (vr_tick: 1 lifting something of the world's, 2 carrying it, 0 neither or throwing it) */
int vr_game_carry(void) { return g_carry; }
static volatile int g_held_boomerang;    /* (vr_tick: the boomerang in his hand) */
static volatile int g_held_hookshot;     /* (vr_tick: the hookshot or the longshot in his hand) */
static volatile int32_t stick_aim[2];       /* ((Triforce VR) steer_aim: the right stick that turns the aim onto the pointer */
static volatile uint64_t stick_aim_at;      /* (when it was made; used for 150 ms) */
static int g_aiming;           /* hand_item: Link aims or holds a ranged item ready now (the bow, slingshot, hookshot, boomerang) */
int vr_game_aiming(void) { return g_aiming; }
/* ((Triforce VR) nn_hid.c vibration_send: the game's rumble on a side (0 left, 1 right), 0 to 1, to the hand controllers */
void vr_rumble(int side, float strength) {
    const MkwVkXr *x = xr();
    if (!x || !x->rumble || !x->active || !x->active()) return;
    /* (as the gamepads have it, host/pad_sdl.c: the Controls tab's Rumble strength (option 9, percent, 0 Off) and Vibration
       curve, a power on the strength) */
    const int percent = rx_option(9, 100), curve = rx_option(HOS_OPT_RUMBLE_CURVE, 100);
    if (percent <= 0 || !(strength > 0.0f)) {
        x->rumble(side, 0.0f);
        return;
    }
    const double power = curve <= 0 || curve == 100 ? 1.0 : (curve < 20 ? 20 : curve > 150 ? 150 : curve) / 100.0;
    x->rumble(side, (float)fmin(1.0, pow(fmin(1.0, strength), power) * percent / 100.0));
}
/* ((Triforce VR) nn_hid.c: a VR session in focus, so the gamepad counts beside the hand controllers with the window behind */
/* ((Triforce VR) a VR session whose controllers have a pad's buttons (the Steam Frame's): the D-pad rows honoured there */
int vr_session_pad_buttons(void) {
    const MkwVkXr *x = xr();
    return x && x->pad_buttons && x->pad_buttons();
}
int vr_session_on(void) {
    const MkwVkXr *x = xr();
    return x && x->active && x->active() && x->head_active && x->head_active();
}   /* ((Triforce VR) vr_body.c: the arms put on the controllers again before the mirror */
/* ((Triforce VR) prompts.c: the hand controllers' icons while a VR session plays: 1 Full Gesture, 2 Simplified; 0 none */
static int pad_last(void);
int vr_prompts_scheme(void) {
    if (!vr_session_on() || pad_last()) return 0;   /* (a gamepad used after the hand controllers: its own icons) */
    return strcmp(cfg_value("VR_CONTROLS"), "simplified") ? 1 : 2;
}
/* ((Triforce VR) oot_sprint.c: VR plays Simplified, whose left stick click is the sprint's toggle (vk_xr.cpp) */
int vr_simplified_sprint(void) {
    const MkwVkXr *x = xr();
    return x && x->active && x->active() && !strcmp(cfg_value("VR_CONTROLS"), "simplified");
}
static uint64_t zr_at, y_at;   /* the item button's (ZR) and the sword's (Y) last presses, vr_pad_read */
static int sword_in_hand;      /* (Triforce VR) a sword's attack, or its draw just after Y, seen since it was last put away */

/* Whether Link holds something out, and the item in his hand as VR's hands draw it (a model of the game's files), "" for
   the sword. His state's names (all of component 107's, one after another) tell it: a weapon or item out (CommonUpper,
   WeaponEquipOnUpper), aiming or throwing (the bow's and slingshot's Bow...Upper, the hookshot's and boomerang's HoldItem,
   Hookshot..., FaceBattleBoomerang), a bottle's use, a swing; out until half a second without, or at once when he puts it
   away (WeaponEquipOff). The item button with a hand item on it puts that item in his hand, the sword's button followed by a
   sword's attack the sword again; aiming puts the item aimed. A bottle's model shows what it holds now (its BottleItem enum). */
/* all of component 107's names, one after another, each with a space before and after */
static void link_names(char names[512]) {
    names[0] = ' ', names[1] = 0;
    const uint64_t actor = player(), components = actor ? rd_ptr(actor + 0x270) : 0;
    const uint64_t c107 = components ? rd_ptr(components + 107 * 8) : 0;
    char b[0x300];
    if (c107 && rd(c107 + 0x200, b, sizeof b)) {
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
/* the aiming names (the bow's and slingshot's, the hookshot's, the boomerang's), with an item on his button */
static int names_aim(const char *names, int item) {
    return (strstr(names, " BowReLoadUpper ") || strstr(names, " BowChargeUpper ") || strstr(names, " BowShootUpper ") ||
            strstr(names, " HoldItem") || strstr(names, " Hookshot") || strstr(names, " FaceBattleBoomerang ")) && item;
}
/* ((Triforce) Link aims a ranged item now (as hand_item's g_aiming, without a VR session): host/radial_menu_game.c */
/* ((Triforce) the item on his button is the boomerang: host/radial_menu_game.c, its aim the game's own view) */
int vr_game_aim_boomerang(void) {
    uint32_t item = 0;
    oot_data_enum(gw(), oot_childhood() ? "PlayerStatus.AssignableItem.Child" : "PlayerStatus.AssignableItem.Adult", &item);
    return item == oot_data_hash("Boomerang");
}
int vr_game_aim_mode(void) {
    char names[512];
    link_names(names);
    uint32_t item = 0;
    oot_data_enum(gw(), oot_childhood() ? "PlayerStatus.AssignableItem.Child" : "PlayerStatus.AssignableItem.Adult", &item);
    static const char *const ranged[] = {"SlingShot", "Bow", "Hookshot", "Longshot", "Boomerang"};
    int is = 0;
    for (size_t i = 0; i < sizeof ranged / sizeof *ranged; i++) is |= item == oot_data_hash(ranged[i]);
    return names_aim(names, is);
}
static int hand_item(char out[96]) {
    out[0] = 0;
    char names[512];
    link_names(names);
    const uint64_t actor = player();
    const int child = oot_childhood();
    uint32_t item = 0;
    oot_data_enum(gw(), child ? "PlayerStatus.AssignableItem.Child" : "PlayerStatus.AssignableItem.Adult", &item);
    /* the hand items by their AssignableItem value; a bottle 'A'..'E' by its slot */
    static const struct { const char *value, *model; } items[] = {
        {"SlingShot", "Weapon_Range_SlingShot"}, {"Bow", "Weapon_Range_Bow"}, {"Hookshot", "Item_Hookshot.Item_Hookshot_Body"},
        {"Longshot", "Item_Hookshot.Item_Hookshot_Body"}, {"Boomerang", "Item_Boomerang"}, {"Hammer", "Item_Hammer"},
        {"DekuStick", "Item_DekuStick"}, {"BottleA", "A"}, {"BottleB", "B"}, {"BottleC", "C"}, {"BottleD", "D"},
        {"BottleE", "E"}, {"Bomb", "Item_Bomb"}, {"Bombchu", "Item_Bombchu"},
        /* ((Triforce VR) the trade items, for the hand that pulled them and the mirror (names as the game's own models)) */
        {"PocketCucco", "Item_PocketCucco"}, {"Cojiro", "Item_CojiroCucco"}, {"OddMushroom", "Item_OddMushroom"},
        {"OddPowder", "Item_OddPowder"}, {"OddPotion", "Item_OddPowder"}, {"PoacherSaw", "Item_PoacherSaw"},
        {"Prescription", "Item_Prescription"}, {"EyeballFrog", "Item_EyeballFrog"}, {"EyeDrop", "Item_EyeDrop"},
        {"EyeDrops", "Item_EyeDrop"}, {"ClaimCheck", "Item_ClaimCheck"}, {"WeirdEgg", "Item_WeirdEgg"},
        {"Chicken", "Item_AlarmCucco"}, {"ZeldaLetter", "Item_ZeldaLetter"}, {"MagicBean", "Item_MagicBean"},
        {"DekuNut", "Item_DekuNut"}};
    const char *now_item = NULL;
    for (size_t i = 0; i < sizeof items / sizeof *items && !now_item; i++)
        if (item == oot_data_hash(items[i].value)) now_item = items[i].model;
    static const char *held;   /* what the last button put in his hand (NULL the sword) */
    int quest_now = 0;
    {   /* ((Triforce VR) a trade item (not on the item slot this reads: it shows Empty) seen in his hand: that one held, until gone */
        int vr_body_held_quest(char out[48]);
        static char quest[48];
        char now_q[48];
        if (vr_body_held_quest(now_q)) snprintf(quest, sizeof quest, "%s", now_q), held = quest, quest_now = 1;
        else if (held == quest) held = NULL;
    }
    static uint64_t seen_zr, seen_y;
    if (zr_at != seen_zr) {
        seen_zr = zr_at;
        if (now_item) held = now_item;
    } else if (now_item && held && held != now_item && now_ns() - zr_at < 500000000ull) {
        held = now_item;   /* (an item set just before the press is equipped a few reads after it) */
    }
    /* the sword's button takes the sword back (as the game does); with a bottle out only when a sword's attack follows (the
       game ignores the button then); the hammer's own swing puts the hammer back */
    const uint64_t t0 = now_ns();
    if (y_at != seen_y && y_at < zr_at) seen_y = y_at;   /* (the item's button after it: the item's) */
    if (y_at != seen_y && t0 - zr_at > 400000000ull) {
        const int bottle = held && !held[1];
        if (!bottle) seen_y = y_at, held = NULL;
        else if (t0 - y_at < 400000000ull && (strstr(names, " Cut") || strstr(names, " Charge")) && !strstr(names, "Hammer"))
            seen_y = y_at, held = NULL;
    }
    {   /* an area entered (a new Link): everything put away */
        static uint64_t was;
        if (actor != was) was = actor, held = NULL, sword_in_hand = 0;
    }
    if (strstr(names, "Hammer") && now_item && !strcmp(now_item, "Item_Hammer")) held = now_item;
    /* ((Triforce VR) a sword's attack: the sword is in his hand, so nothing else is (an item kept from a press the game took no
       further, such as the bow at a trigger pressed by accident); not the hammer's, the Deku Stick's or a bottle's swing) */
    if (held && held[1] && strstr(names, " Cut") && !strstr(names, "Hammer") && !strstr(held, "Hammer") && !strstr(held, "DekuStick"))
        held = NULL;
    const int aiming = names_aim(names, now_item != NULL);
    if (aiming) held = now_item;
    g_aiming = aiming;
    /* ((Triforce VR) the fishing pond's rod: a state of his own, not an item on a button. His states' names tell it */
    const int fishing = strstr(names, "Fish") || strstr(names, "Lure");
    if (fishing) held = "Weapon_FishingRod";
    static uint64_t out_at;
    const uint64_t t = now_ns();
    if (fishing || aiming || strstr(names, " CommonUpper ") || strstr(names, " WeaponEquipOnUpper ") || strstr(names, "Bottle") ||
        strstr(names, "Drink") || strstr(names, " Cut") || strstr(names, " DemoShield") || strstr(names, "Hammer") || quest_now)
        out_at = t;
    /* put away: when he puts it away; otherwise what was brought out last stays his (no timer: an item held still shows
       none of those names, and a swing taken as the sword's would swap it for the sword) */
    const int away = strstr(names, " WeaponEquipOff") != NULL;
    if (away) held = NULL;
    if (!held && ((strstr(names, " Cut") && !strstr(names, "Hammer")) || strstr(names, " Charge") ||
                  (strstr(names, " WeaponEquipOnUpper ") && t - y_at < 600000000ull)))
        sword_in_hand = 1;
    if (away || held || t - out_at > 500000000ull) sword_in_hand = 0;
    if (away || t - out_at > 500000000ull) return 0;
    if (!held) return 1;
    if (held[1]) {
        snprintf(out, 96, "%s", held);
        return 1;
    }
    static const struct { const char *value, *model; } bottles[] = {
        {"RedPotion", "Item_Bottle_RedPotion"}, {"Fish", "Item_Bottle_Fish"}, {"Letter", "Item_Bottle_Letter"},
        {"BigPoe", "Item_Bottle_Poe"}, {"Poe", "Item_Bottle_Poe"}, {"Bug", "Item_Bottle_Bug"},
        {"Fairy", "Item_Bottle_Fairy"}, {"MaxMilk", "Item_Bottle_Milk"}, {"HalfMilk", "Item_Bottle_HalfMilk"}};
    char key[96];
    uint32_t what = 0;
    snprintf(key, sizeof key, "PlayerStatus.AssignableItem.BottleInfo.Bottle%c.BottleItem", held[0]);
    oot_data_enum(gw(), key, &what);
    snprintf(out, 96, "Item_Bottle");   /* empty, or what has no model of its own (the potions' other colours, fire) */
    for (size_t i = 0; i < sizeof bottles / sizeof *bottles; i++)
        if (what == oot_data_hash(bottles[i].value)) snprintf(out, 96, "%s", bottles[i].model);
    return 1;
}


// (VR_CONTROLS=simplified) the item panel's boxes, as romfs UI/Pouch/PouchTable's ItemArray: each box's actors (the first owned shows)
static const struct {
    const char *actors[13];
    unsigned char adult, child;
    const char *count, *bag;   // (the count shown: an item's, and the bag whose size makes it green)
    int bottles;
} item_boxes[] = {
    {{"Item_DekuStick"}, 0, 1, "Item_DekuStick", "DekuStick", 0},
    {{"Weapon_Range_SlingShot"}, 0, 1, "Item_DekuSeed", "DekuSeed", 0},
    {{"Item_Boomerang"}, 0, 1, 0, 0, 0},
    {{"Item_DekuNut"}, 1, 1, "Item_DekuNut", "DekuNut", 0},
    {{"Item_Bomb"}, 1, 1, "Item_Bomb", "Bomb", 0},
    {{"Item_Bombchu"}, 1, 1, "Item_Bombchu", 0, 0},
    {{"Item_Hammer"}, 1, 0, 0, 0, 0},
    {{"Item_Longshot", "Item_Hookshot"}, 1, 0, 0, 0, 0},
    {{"Item_Arrow_Normal", "Weapon_Range_Bow"}, 1, 0, "Item_Arrow_Normal", "Arrow", 0},
    {{"Item_Arrow_Fire", "Pouch_Range_BowAndArrow_Fire"}, 1, 0, 0, 0, 0},
    {{"Item_Arrow_Ice", "Pouch_Range_BowAndArrow_Ice"}, 1, 0, 0, 0, 0},
    {{"Item_Arrow_Light", "Pouch_Range_BowAndArrow_Light"}, 1, 0, 0, 0, 0},
    {{"Item_MagicBean"}, 0, 1, "Item_MagicBean", 0, 0},
    {{"Item_DinFire"}, 1, 1, 0, 0, 0},
    {{"Item_FaroreWind"}, 1, 1, 0, 0, 0},
    {{"Item_NayruLove"}, 1, 1, 0, 0, 0},
    {{"Item_Bottle", "Item_Bottle_BigPoe", "Item_Bottle_BlueFire", "Item_Bottle_BluePotion", "Item_Bottle_Bug", "Item_Bottle_Fairy",
      "Item_Bottle_Fish", "Item_Bottle_GreenPotion", "Item_Bottle_HalfMilk", "Item_Bottle_Letter", "Item_Bottle_Milk",
      "Item_Bottle_Poe", "Item_Bottle_RedPotion"}, 1, 1, 0, 0, 5},
    {{"Item_ScrubBusinessSeed"}, 1, 1, 0, 0, 0},
    {{"Item_ClaimCheck", "Item_EyeDrop", "Item_EyeballFrog", "Item_Prescription", "Item_BrokenSword", "Item_PoacherSaw",
      "Item_OddPowder", "Item_OddMushroom", "Item_CojiroCucco", "Item_PocketCucco", "Item_PocketEgg"}, 1, 0, 0, 0, 0},
    {{"Item_ZeldaLetter", "Item_AlarmCucco", "Item_WeirdEgg"}, 0, 1, 0, 0, 0},
};
int hos_oot_pouch_count(Ctx *c, const char *name);
const char *vr_body_sword(void);
int hos_oot_capacity(Ctx *c, const char *what);
const char *hos_mals_language(void);

// a game function called with up to five arguments, its stack at sp (below what the caller keeps there)
static uint64_t game_call5(Ctx *c, uint64_t fn, uint64_t sp, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
    const A64Fn f = a64_lookup(fn);
    if (!f) return 0;
    const Ctx saved = *c;
    c->x[31] = sp, c->x[0] = a0, c->x[1] = a1, c->x[2] = a2, c->x[3] = a3, c->x[4] = a4;
    f(c);
    const uint64_t r = c->x[0];
    *c = saved;
    return r;
}
static void store_bytes(Ctx *c, uint64_t at, const void *v, size_t n) {
    for (size_t k = 0; k < n; k++) recomp_store8_sp(c, at + k, ((const uint8_t *)v)[k]);
}
// the game data [[main+0x4c7e0d0]] and the item button [[main+0x4c7e2a8]]+0x5c0, as the game's panel puts its pick on (main+0x33c98f0)
static uint64_t items_data(void) {
    const uint64_t slot = rd_ptr(OOT_DATA_MAIN + 0x4c7e0d0);
    return slot ? rd_ptr(slot) : 0;
}
static int item_button(void) {
    const uint64_t slot = rd_ptr(OOT_DATA_MAIN + 0x4c7e2a8), ui = slot ? rd_ptr(slot) : 0;
    uint8_t b = 0;
    return ui && rd(ui + 0x5c0, &b, 1) ? b : -1;
}
// an actor's index for the item button: its name object (char* +0, size +8) to main+0x58ed10, the index from its +0x28 (main+0xa668c0)
static int item_index(Ctx *c, const char *actor, uint64_t frame) {
    const size_t n = strlen(actor);
    if (n >= 0x60) return -1;
    const uint64_t text = frame + 0x40, size = 0x60;
    const int32_t none = -1;
    store_bytes(c, text, actor, n + 1);
    store_bytes(c, frame, &text, 8);
    store_bytes(c, frame + 8, &size, 4);
    store_bytes(c, frame + 0x20, &none, 4);
    const uint64_t info = game_call5(c, OOT_DATA_MAIN + 0x58ed10, frame, frame, 0, 0, 0, 0);
    if (!info) return -1;
    game_call5(c, OOT_DATA_MAIN + 0xa668c0, frame, frame + 0x20, info + 0x28, 0, 0, 0);
    int32_t index = -1;
    rd(frame + 0x20, &index, 4);
    return index;
}
// (once) the names and indexes in the game's bottle list (main+0xa6fae0 of [[gd+0x10]+0x150]; nodes +0x18 next, +8 count, +0x10 entries; main+0xa6fb40 an entry's name object; its index at +0x40)
static void bottle_list_log(Ctx *c, uint64_t gd, uint64_t frame) {
    static int done;
    const uint64_t holder = gd ? rd_ptr(gd + 0x10) : 0, from = holder ? rd_ptr(holder + 0x150) : 0;
    if (done || !from || !a64_lookup(OOT_DATA_MAIN + 0xa6fae0) || !a64_lookup(OOT_DATA_MAIN + 0xa6fb40)) return;
    done = 1;
    uint64_t node = game_call5(c, OOT_DATA_MAIN + 0xa6fae0, frame, from, 0, 0, 0, 0);
    for (int k = 0; node && k < 32; k++, node = rd_ptr(node + 0x18)) {
        int32_t n = 0;
        rd(node + 8, &n, 4);
        const uint64_t list = rd_ptr(node + 0x10);
        for (int i = 0; list && i < n && i < 64; i++) {
            const uint64_t e = rd_ptr(list + 8ull * i), obj = e ? game_call5(c, OOT_DATA_MAIN + 0xa6fb40, frame, e, 0, 0, 0, 0) : 0;
            const uint64_t text = obj ? rd_ptr(obj) : 0;
            char name[64] = "";
            if (text) rd(text, name, sizeof name - 1);
            int32_t index = -1;
            rd(e + 0x40, &index, 4);
            hos_log("vr: the bottle list: node %d entry %d: %s, index %d", k, i, name, index);
        }
    }
}
// an owned bottle's content (BottleInfo.Bottle<slot>.IsValid, .BottleItem) as its picture's actor, NULL not owned or not known
static const char *bottle_actor(char slot, uint32_t *what) {
    static const struct { const char *value, *actor; } contents[] = {
        {"Empty", "Item_Bottle"}, {"RedPotion", "Item_Bottle_RedPotion"}, {"GreenPotion", "Item_Bottle_GreenPotion"},
        {"BluePotion", "Item_Bottle_BluePotion"}, {"Fish", "Item_Bottle_Fish"}, {"BlueFire", "Item_Bottle_BlueFire"},
        {"Bug", "Item_Bottle_Bug"}, {"Poe", "Item_Bottle_Poe"}, {"BigPoe", "Item_Bottle_BigPoe"}, {"Fairy", "Item_Bottle_Fairy"},
        {"MaxMilk", "Item_Bottle_Milk"}, {"HalfMilk", "Item_Bottle_HalfMilk"}, {"Letter", "Item_Bottle_Letter"}};
    char key[96];
    int owned = 0;
    *what = 0;
    snprintf(key, sizeof key, "PlayerStatus.AssignableItem.BottleInfo.Bottle%c.IsValid", slot);
    if (!oot_data_flag(gw(), key, &owned) || !owned) return NULL;
    snprintf(key, sizeof key, "PlayerStatus.AssignableItem.BottleInfo.Bottle%c.BottleItem", slot);
    oot_data_enum(gw(), key, what);
    for (size_t i = 0; i < sizeof contents / sizeof *contents; i++)
        if (*what == oot_data_hash(contents[i].value)) return contents[i].actor;
    return NULL;
}
static MkwVkItemMenu item_menu;
static int item_menu_index[MKWVK_ITEM_MENU_MAX];
static int item_on, item_was_on;   // the pick on the button now; the one on it at the open, -1 none of the list
static void item_panel_open(Ctx *c, const MkwVkXr *x) {
    const int child = oot_childhood(), button = item_button();
    const uint64_t gd = items_data(), frame = (c->x[31] - 0x200) & ~0xfULL;
    const int current = gd && button >= 0 ? (int)(int32_t)game_call5(c, OOT_DATA_MAIN + 0x17b6e0, frame, gd, (uint64_t)button, 0, 0, 0) : -1;
    memset(&item_menu, 0, sizeof item_menu);
    snprintf(item_menu.item_mals, sizeof item_menu.item_mals, "%s", hos_mals_language());
    snprintf(item_menu.item_sword, sizeof item_menu.item_sword, "%s", vr_body_sword());
    item_menu.item_pick = 0;
    for (size_t b = 0; b < sizeof item_boxes / sizeof *item_boxes; b++) {
        if (!(child ? item_boxes[b].child : item_boxes[b].adult)) continue;
        if (item_boxes[b].bottles) {
            bottle_list_log(c, gd, frame);
            for (char slot = 'A'; slot <= 'E' && item_menu.item_n < MKWVK_ITEM_MENU_MAX; slot++) {
                uint32_t what = 0;
                const char *actor = bottle_actor(slot, &what);
                if (!actor) continue;
                char name[16];
                snprintf(name, sizeof name, "Bottle%c", slot);
                /* a bottle's index for the item button is its item slot, whatever it holds: A..D 0xe..0x11, E 0x32 (the game's
                   own item menu put 0xf on the button for bottle B; main+0x33c3f60 reads the bottles from these slots;
                   notes/ghidra/link-skeleton-equipment.md). The bottle list's indexes are its contents', not the button's */
                const int index = slot == 'E' ? 0x32 : 0xe + (slot - 'A');
                hos_log("vr: the item panel: %s holds %s (%#x): index %#x", name, actor, what, index);
                const int i = item_menu.item_n++;
                snprintf(item_menu.item_list[i].item_actor, sizeof item_menu.item_list[i].item_actor, "%s", actor);
                item_menu.item_list[i].item_count = -1;
                item_menu_index[i] = index;
                if (current >= 0 && item_menu_index[i] == current) item_menu.item_pick = i;
            }
            continue;
        }
        int shown = 0;
        for (int a = 0; a < 13 && item_boxes[b].actors[a] && item_menu.item_n < MKWVK_ITEM_MENU_MAX; a++) {
            const char *actor = item_boxes[b].actors[a];
            const int have = hos_oot_pouch_count(c, actor);
            for (int k = 0; k < (item_boxes[b].bottles ? have : have > 0) && shown < (item_boxes[b].bottles ? item_boxes[b].bottles : 1); k++, shown++) {
                const int i = item_menu.item_n++;
                snprintf(item_menu.item_list[i].item_actor, sizeof item_menu.item_list[i].item_actor, "%s", actor);
                item_menu.item_list[i].item_count = item_boxes[b].count ? hos_oot_pouch_count(c, item_boxes[b].count) : -1;
                const int most = item_boxes[b].bag ? hos_oot_capacity(c, item_boxes[b].bag) : 0;
                item_menu.item_list[i].item_full = most > 0 && item_menu.item_list[i].item_count >= most;
                item_menu_index[i] = item_index(c, actor, frame);
                if (current >= 0 && item_menu_index[i] == current) item_menu.item_pick = i;
            }
            if (shown && !item_boxes[b].bottles) break;
        }
    }
    item_on = item_menu.item_pick, item_was_on = current >= 0 && item_menu.item_n && item_menu_index[item_menu.item_pick] == current ? item_menu.item_pick : -1;
    hos_log("vr: the item panel opened: %d items (%s, the button %d holds %d), the sword %s", item_menu.item_n, child ? "child" : "adult",
            button, current, item_menu.item_sword[0] ? item_menu.item_sword : "not known");
    for (int i = 0; i < item_menu.item_n; i++)
        hos_log("vr: the item panel: %s, count %d, index %d", item_menu.item_list[i].item_actor, item_menu.item_list[i].item_count, item_menu_index[i]);
    x->item_menu(&item_menu);
}
static void item_put_on(Ctx *c, int pick) {
    const int button = item_button();
    const uint64_t gd = items_data(), frame = (c->x[31] - 0x200) & ~0xfULL;
    if (pick < 0 || pick >= item_menu.item_n) return;
    item_on = pick;
    const char *actor = item_menu.item_list[pick].item_actor;
    const int index = item_menu_index[pick];
    if (!gd || button < 0 || index < 0) {
        hos_log("vr: the item panel: %s not put on (game data %s, button %d, index %d)", actor, gd ? "yes" : "no", button, index);
        return;
    }
    game_call5(c, OOT_DATA_MAIN + 0x1211c00, frame, gd, (uint64_t)button, (uint64_t)(uint32_t)index, 1, 1);
    const int now_on = (int)(int32_t)game_call5(c, OOT_DATA_MAIN + 0x17b6e0, frame, gd, (uint64_t)button, 0, 0, 0);
    hos_log("vr: the item panel: %s (index %d) put on button %d, which now holds %d", actor, index, button, now_on);
}
static void item_panel(Ctx *c, const MkwVkXr *x, int want) {
    static int was, warmed;
    if (!warmed && x->item_menu) {   // (the pictures and texts read ahead, before the first open)
        MkwVkItemMenu none;
        memset(&none, 0, sizeof none);
        snprintf(none.item_mals, sizeof none.item_mals, "%s", hos_mals_language());
        x->item_menu(&none);
        warmed = 1;
    }
    if (want && !was) item_panel_open(c, x);
    const int pick = was || want ? x->item_pick() : -1;
    if (want && pick >= 0 && pick != item_on) item_put_on(c, pick);
    if (!want && was && pick < 0 && item_was_on >= 0 && item_on != item_was_on) item_put_on(c, item_was_on), hos_log("vr: the item panel: Back");
    was = want;
}

/* The game's thread at each pad read: whether Link plays the ocarina (a DemoOcarina state, a lesson's too), what he holds,
   and whether the game is in play (the gameplay camera updated a moment ago, not the title, a load or an event; Link there and
   not in one of his scripted Demo states; the game not paused by its menus), for the controllers' play roles */
static void vr_tick(Ctx *c, const MkwVkXr *x) {
    char state[48];
    oot_link_state_at(state, 0x244);
    g_ocarina = !strncmp(state, "DemoOcarina", 11);
    x->ocarina(g_ocarina);   /* playing the ocarina (a lesson's too) */
    {   /* what he holds out, for the controllers' gestures */
        char item[96] = "";
        x->child(oot_childhood());
        const int out = hand_item(item);
        x->weapon_out(out && !item[0] && sword_in_hand ? 2 : out);   /* 2: the sword seen in his hand */
        x->hand_item(item);
        g_hand_out = !out ? VR_HELD_NONE : !item[0] ? VR_HELD_SWORD : !strcmp(item, "Item_DekuStick") ? VR_HELD_DEKU_STICK
                   : !strcmp(item, "Item_Hammer") ? VR_HELD_HAMMER : VR_HELD_OTHER;
        g_item_out = item[0] != 0;
        if (strcmp(g_held, item)) hos_log("vr: in his hand: %s (was %s) at %llu ms", item[0] ? item : "-", g_held[0] ? g_held : "-", (unsigned long long)(now_ns() / 1000000));
        snprintf(g_held, sizeof g_held, "%s", item);
        if (x->two_handed_sword) x->two_handed_sword(vr_game_two_handed());
        if (x->airborne) x->airborne((!strncmp(state, "Jump", 4) || !strncmp(state, "Fall", 4)) && !strstr(state, "Land"));
        if (x->game_paused) x->game_paused(oot_paused());   /* (no full-picture fade looked for in its menus: vk_xr.cpp) */   /* (the head tilt's Z-target: vk_xr.cpp) */
        g_held_boomerang = strstr(item, "Boomerang") != NULL;
        g_held_hookshot = strstr(item, "Hookshot") != NULL;
    }
    if (x->carrying) {   /* ((Triforce VR) something of the world's in his hands: from its lift (LiftReady, LiftUp) while his arms carry
                            it (CommonUpper among his states' names, an item's too: so only after a lift), through LiftThrow or LiftPut */
        static int carry, ending;   /* (ending: thrown or put down: over with that state, whatever his arms hold next) */
        static uint64_t arms_at;
        int arms = 0;
        char b[0x300];
        const uint64_t actor = player(), comps = actor ? rd_ptr(actor + 0x270) : 0, c107 = comps ? rd_ptr(comps + 107 * 8) : 0;
        if (c107 && rd(c107 + 0x200, b, sizeof b))
            for (int o = 0; o + 12 <= (int)sizeof b && !arms; o++) arms = !memcmp(b + o, "CommonUpper", 12);
        if (arms) arms_at = now_ns();
        if (!strcmp(state, "LiftReady") || !strcmp(state, "LiftUp") || (carry && !strncmp(state, "Lift", 4)))   /* (a pulled bomb's throw is LiftThrow too) */
            carry = 1, arms_at = now_ns(), ending = !strcmp(state, "LiftThrow") || !strcmp(state, "LiftPut") || !strcmp(state, "LiftStand");
        else if (ending || now_ns() - arms_at > 300000000ull) carry = ending = 0;
        x->carrying(carry);
        if (x->throw_at) {   /* ((Triforce VR) both hands' throw (something carried, a bomb): Link faced the way the hands went for
                                0.4 s, the way the game throws it (his own facing, not the head's turn of the body) */
            static uint64_t seen;
            static float fs, fc;
            const uint64_t t = x->throw_at();
            static int sped;   /* (the hands' speed taken once its first 150 ms are over) */
            if (t != seen) sped = 0;
            if (t && !sped && x->throw_speed && now_ns() - t > 150000000ull && now_ns() - t < 1000000000ull) {
                sped = 1;
                const double v = x->throw_speed();
                g_throw_power = fmax(0.5, fmin(1.6, 0.5 + (v - 1.0) / 3.0)), g_power_until = now_ns() + 1000000000ull;
                hos_log("vr: throw: the hands at %.2f m/s ahead: x%.2f", v, g_throw_power);
            }
            if (t != seen) {
                seen = t;
                double d[3];
                int vr_body_throw_dir(double out[3]);
                if (t && vr_body_throw_dir(d)) {
                    const double n = sqrt(d[0] * d[0] + d[2] * d[2]);
                    fs = (float)(d[0] / n), fc = (float)(d[2] / n), g_throw_until = now_ns() + 400000000ull;
                    hos_log("vr: throw: toward %.2f %.2f (the hands at %.1f m/s)", fs, fc, n);
                }
            }
            if (now_ns() < g_throw_until) face_link(player(), fs, fc);
        }
        g_carry = !carry || ending ? 0 : !strcmp(state, "LiftReady") || !strcmp(state, "LiftUp") ? 1 : 2;
    }
    if (x->head_worn) {   /* his head's item and whether it is worn: the mask's and the Lens of Truth's gestures */
        char head[64] = "";
        oot_data_text(gw(), "PlayerStatus.EquipHeadArmor", head);
        if (strstr(head, "Mask")) snprintf(last_mask, sizeof last_mask, "%s", head);
        if (!last_mask[0]) {   /* ((Triforce VR) none in the member since the load (the Lens of Truth there, or nothing): the mask he
                                  holds, the one with stock in the pouch (the Equipment page's single mask slot), checked twice a second */
            static uint64_t looked;
            if (now_ns() - looked > 500000000ull) {
                looked = now_ns();
                /* (the shop's later masks first: the one carried is the latest borrowed; every one's stock logged once) */
                static const char *const masks[] = {"Armor_Child_Mask_Truth", "Armor_Child_Mask_Gerudo", "Armor_Child_Mask_Zora",
                                                    "Armor_Child_Mask_Goron", "Armor_Child_Mask_Bunny", "Armor_Child_Mask_Spooky",
                                                    "Armor_Child_Mask_Skull", "Armor_Child_Mask_Keaton"};
                static int told;
                char stocks[256];
                int so = 0;
                for (size_t i = 0; i < sizeof masks / sizeof *masks; i++) {
                    char key[96];
                    int32_t stock = 0;
                    snprintf(key, sizeof key, "PouchData.%s.StockNum", masks[i]);
                    const int ok = oot_data_int(gw(), key, &stock);
                    so += snprintf(stocks + so, sizeof stocks - so, " %s=%d", masks[i] + 17, ok ? stock : -1);
                    if (ok && stock > 0 && !last_mask[0])
                        snprintf(last_mask, sizeof last_mask, "%s", masks[i]), hos_log("vr: head: the mask held: %s", masks[i]);
                }
                if (!told++) hos_log("vr: head: the masks' stock:%s", stocks);
            }
        }
        x->head_worn((strstr(head, "Mask") ? 1 : strstr(head, "GlassTruth") ? 2 : 0) | (worn_head() ? 4 : 0) | (last_mask[0] ? 8 : 0));
    }
    head_sync_step(c);
    if (x->head_request) {
        const int request = x->head_request();
        if (request) head_take(c, request);
    }
    const int camera = !hooks_on || now_ns() - play_at < 200000000ull;   /* (without the hooks: Link's state alone) */
    /* ((Triforce VR) aiming counts as play whatever camera the aim has: the hookshot's trigger is its aim, not an item bar) */
    const int play = (camera || link_aims()) && !oot_event_playing() && state[0] && strncmp(state, "Demo", 4);
    x->in_play(play && !oot_paused());
    /* ((Triforce VR) the Item menu overlay row's VR Item Bar, either scheme) */
    if (!strcmp(cfg_value("ITEM_OVERLAY"), "vr") && x->item_menu) item_panel(c, x, x->holds_time && x->holds_time() == 2);
}

// first person: the left stick outside RUN_CONE strafes through the game's own strafe test (hos_oot_strafe_yes)
#define RUN_CONE (45.0 * M_PI / 180.0)   // each side of the head's forward
static double head_s, head_c = 1;   /* the head's view's level direction (sin, cos of its yaw), from the last camera update */
static double base_s, base_c = 1;   /* the game's own camera's, before the head turned it */
static double run_s, run_c = 1;     /* the way a run straight ahead takes */
static uint64_t run_at;             /* when the stick last ran him straight ahead */
static volatile uint64_t strafe_at; /* when the stick last pointed outside RUN_CONE */
/* ((Triforce) host/oot_shield_button.c: Link strafes as now, his strafe and move tests and side hops as with ZL (hos_oot_strafe_yes,
   test_with_zl), without the Z stance */
void vr_game_strafe(void) { strafe_at = now_ns(); }
void vr_game_strafe_off(void) { strafe_at = 0; }   /* ((Triforce) host/radial_menu_game.c: the C buttons' aim with ZL) */

static void vr_pad(uint64_t *buttons, int32_t *lx, int32_t *ly) {
    {   /* the item button's and the sword's presses, for the item in hand (hand_item) */
        static int zr_was, y_was;
        const int zr = (int)(*buttons >> HOS_SW_ZR & 1), y = (int)(*buttons >> HOS_SW_Y & 1);
        if (zr && !zr_was) zr_at = now_ns();
        if (y && !y_was) y_at = now_ns();
        zr_was = zr, y_was = y;
    }
    if (now_ns() - fp_at > 200000000ull) return;
    const int64_t m2 = (int64_t)*lx * *lx + (int64_t)*ly * *ly;
    if (m2 < (int64_t)8000 * 8000) return;
    if (!g_aiming && atan2(fabs((double)*lx), (double)*ly) > RUN_CONE) {
        strafe_at = now_ns();
        return;
    }
    /* the stick's way from the head's forward (head_s, head_c) and right (-head_c, head_s) */
    const double wx = head_s * *ly - head_c * *lx, wz = head_c * *ly + head_s * *lx;
    const double n = sqrt(wx * wx + wz * wz);
    run_s = wx / n, run_c = wz / n, run_at = now_ns();
}

static double wrap_pi(double a);
static double turn_w;      /* the view's yaw while the right stick has turned it: atan2(x, z) of its level forward */
static int turn_on;
static uint64_t turn_t;

static void vr_turn(int32_t *rx) {
    const uint64_t now = now_ns();
    const double dt = turn_t && now - turn_t < 100000000ull ? (now - turn_t) / 1e9 : 0;
    turn_t = now;
    if (now - fp_at > 1000000000ull || g_aiming) {
        turn_on = 0;
        return;
    }
    if (!turn_on) turn_w = atan2(base_s, base_c), turn_on = 1;
    {   /* ((Triforce VR) locked on (his lock-on component, 43, its +0x108 2 or 3): the turn follows the way he faces, which the
           game keeps on what he is locked on to, so he circles it and the view with him; the head still looks around */
        const uint64_t actor = player(), comps = actor ? rd_ptr(actor + 0x270) : 0, c43 = comps ? rd_ptr(comps + 43 * 8) : 0;
        int32_t lock = 0;
        float rot[3];
        if (c43 && rd(c43 + 0x108, &lock, 4) && (lock == 2 || lock == 3) && rd(actor + 0x328, rot, sizeof rot)) {
            const double want = atan2(rot[2], rot[0]);
            turn_w = wrap_pi(turn_w + wrap_pi(want - turn_w) * (1.0 - exp(-8.0 * dt)));
            *rx = 0;
            return;
        }
    }
    if (!strcmp(cfg_value("VR_TURN"), "snap")) {   /* ((Triforce VR) Snap: one turn a push, again once the stick is back near the middle */
        static int armed = 1;
        const int push = abs(*rx);
        if (push < 9000) armed = 1;
        else if (armed && push > 22000) {
            const double a = cfg_int("VR_SNAP_ANGLE") * M_PI / 180.0;
            turn_w = wrap_pi(turn_w - (*rx > 0 ? a : -a)), armed = 0;
            const MkwVkXr *x = xr();
            if (x && x->turning) x->turning(1.0f);   /* (the Comfort vignette: a pulse at each snap) */
        }
        *rx = 0;
        return;
    }
    {   /* ((Triforce VR) Smooth: how hard the stick turns, for the Turn vignette (vk_xr.cpp) */
        const MkwVkXr *x = xr();
        if (x && x->turning) x->turning(abs(*rx) < 1000 ? 0.0f : (float)abs(*rx) / 32767.0f);
    }
    if (abs(*rx) < 1000) return;
    const double deg_per_second = 150.0 * cfg_int("VR_TURN_SPEED") / 10.0;   /* ((Triforce VR) Turn Speed, tenths */
    turn_w = wrap_pi(turn_w - *rx / 32767.0 * deg_per_second * M_PI / 180.0 * dt);
    *rx = 0;
}

/* ((Triforce VR) Immersive: the right stick's up and down are a zoom toward Link, not the game's camera swinging above and below
   him (far above or below him in a headset, seeing what it should not): the camera's distance from what it looks at, at least
   kZoomLeast and at most kZoomMost times the game's own (beyond the game's own nothing keeps it out of walls). Pushed up nearer,
   down farther, kZoomRate a second times Zoom Speed */
static volatile double zoom_d = 0, zoom_game = 0;   /* (the zoom's distance, 0 the game's own until the stick moves it; the game's own last) */
static const double kZoomLeast = 0.8, kZoomMost = 2.0, kZoomRate = 1.2;
static void immersive_zoom(int32_t *ry) {
    static uint64_t at;
    const uint64_t now = now_ns();
    const double dt = at && now - at < 100000000ull ? (now - at) / 1e9 : 0.0;
    at = now;
    const double push = abs(*ry) < 3000 ? 0.0 : *ry / 32767.0;
    *ry = 0;
    if (push == 0.0 || !(zoom_game > 0.0)) return;
    double d = zoom_d > 0.0 ? fmin(zoom_d, zoom_game * kZoomMost) : zoom_game;
    d *= exp(-push * kZoomRate * (cfg_int("VR_ZOOM_SPEED") / 10.0) * dt);
    zoom_d = fmax(kZoomLeast, d);
}
/* ((Triforce) N64's notes: the Controls tab's Ocarina style row's (HOS_OPT_OCARINA_STICK), or VR's hand controllers' always (no
   pad's buttons for the game's own: all but the Steam Frame's) unless a gamepad was used after them; chosen while the
   ocarina is put away, kept while it is out. While Link plays
   the ocarina the right stick's left, up, right and down play the game's Y, X, A and R notes and A its L (the game's
   Normal controls), the game's own L, R, X, Y and A none and the right stick no turn; the hint's icons follow
   (the game's own RS and A: hos_oot_ocarina_keys). Once a read, after the hand controllers', before VR's turn */
static volatile int g_ocarina_stick, g_n64;
/* (the last use of a gamepad (host/nn_hid.c hos_input_uses: a button, a stick past a third) and of the hand controllers:
   vr_pad_read) */
static volatile uint64_t g_pad_at, g_hands_at;
static int pad_last(void) { return g_pad_at > g_hands_at; }
/* ((Triforce VR) the D-pad directions the hand controllers pressed at this read (their gestures: the ocarina, Navi, the mask),
   which an Assignable D-Pad leaves to the game (host/radial_menu_game.c) */
static uint64_t g_vr_dpad;
uint64_t vr_pad_dpad(void) { return g_vr_dpad; }
int hos_ocarina_stick_on(void) { return g_n64; }
/* (the game's own Ocarina controls option, OptionData.OcarinaKeyAssign: its values "Game" (Normal, L R Y X A, the default)
   and "Performance" (Classic, R Y X A B). N64 plays on Normal's buttons: held there while it is on (chosen there, it is
   Game already); the player's own put back once the hand controllers' N64 is over; looked at twice a second) */
static void ocarina_keys_normal(int n64, int chosen) {
    static uint32_t theirs;
    static uint64_t at;
    if (now_ns() - at < 500000000ull) return;
    at = now_ns();
    const uint64_t e = oot_data_entry(gw(), 6, 0x38, oot_data_hash("OptionData.OcarinaKeyAssign"));
    uint32_t v = 0;
    if (!e || !rd(e + 0x1c, &v, 4)) return;
    const uint32_t normal = oot_data_hash("Game");
    if (n64 && v != normal) theirs = chosen ? 0 : v, poke(e + 0x1c, &normal, 4);
    else if (!n64 && theirs) {
        if (v == normal) poke(e + 0x1c, &theirs, 4);
        theirs = 0;
    }
}
/* ((Triforce) N64 a choice of the game's own Ocarina Controls option: its record in the options' list ([[[main's
   0x84c9e2a8]]+0x500]: a count, then 0x28-byte records: +0 the option (13 OcarinaKeyAssign), +0x10 its choices' count, +0x18
   their value ids (24 Game, 25 Performance)) given a third, Game's again, in memory of our own: the game plays Normal under
   N64. Its label OcarinaKeyAssign_02 is ours (scripts/vr_text/all) */
uint64_t hos_region_alloc(uint64_t size, uint64_t align);   /* hos_mem.c: guest memory of our own */
static void option_list_n64(void) {
    static uint64_t ids;
    const uint64_t g = rd_ptr(0x84c9e2a8ULL), m = g ? rd_ptr(g) : 0, list = m ? rd_ptr(m + 0x500) : 0;
    int32_t n = 0;
    if (!list || !rd(list, &n, 4) || n <= 0 || n > 64) return;
    const uint64_t recs = rd_ptr(list + 8);
    for (int i = 0; recs && i < n; i++) {
        const uint64_t r = recs + (uint64_t)i * 0x28;
        int32_t id = -1, count = 0;
        if (!rd(r, &id, 4) || id != 13 || !rd(r + 0x10, &count, 4)) continue;
        if (count != 2) return;
        if (!ids) {
            const uint64_t a = hos_region_alloc(0x10000, 0x10000);
            if (!a) return;
            static const int32_t three[3] = {24, 25, 24};
            if (!poke(a, three, sizeof three)) return;
            ids = a;
        }
        const int32_t three_n = 3;
        poke(r + 0x18, &ids, 8), poke(r + 0x10, &three_n, 4);
        hos_log("vr: options: Ocarina Controls has N64 (its third choice)");
        return;
    }
}
/* nx2/oot_patches.py patch_option_label: f_833ef7f0, an option's choice labelled (x0 the item: +0x58 the option, +0x5c its
   choice). Ocarina Controls' N64 chosen or left: the Ocarina style (HOS_OPT_OCARINA_STICK); the game keeps Game for it, so
   shown anew (its choice back to 0, Normal: from N64 no step goes there) it is put back on N64 */
void hos_oot_option_label(Ctx *c) {
    const uint64_t item = c->x[0];
    uint32_t id = 0;
    int32_t at = 0;
    if (!rd(item + 0x58, &id, 4) || id != 13 || !rd(item + 0x5c, &at, 4)) return;
    static uint64_t was_item;
    static int32_t was = -1;
    const int fresh = item != was_item || was == 2;
    if (at == 0 && fresh && rx_option(HOS_OPT_OCARINA_STICK, 0)) {
        at = 2;
        poke(item + 0x5c, &at, 4);
    } else {
        void rx_option_set(int id, int value);
        if ((at == 2) != (rx_option(HOS_OPT_OCARINA_STICK, 0) != 0)) rx_option_set(HOS_OPT_OCARINA_STICK, at == 2);
    }
    was_item = item, was = at;
}
/* (nx2/oot_patches.py patch_ocarina_keys: f_833db570, the ocarina hint's five icons set, x1..x5 GuideKeyIcon's keys (0 None,
   1 A, 3 X, 4 Y, 5 L, 7 R, 27 RS): Normal's L R Y X A, with N64 none, none, none, RS and A, the game's own icons) */
/* (the ocarina's screen, as it opens the notes' hint (from 0x8341086c, in x19): +0x278 1 while its songbook is open, which has
   its own controls, as the game has them and its hint says, not N64's) */
static volatile uint64_t g_ocarina_screen;
void hos_oot_ocarina_keys(Ctx *c) {
    if (c->x[1] != 5 || c->x[2] != 7 || c->x[3] != 4 || c->x[4] != 3 || c->x[5] != 1) return;
    if (c->x[30] == 0x8341086cULL) g_ocarina_screen = c->x[19];
    if (g_n64) c->x[1] = c->x[2] = c->x[3] = 0, c->x[4] = 27, c->x[5] = 1;
}
static void ocarina_notes(uint64_t *buttons, int32_t stick[4]) {
    const MkwVkXr *x = xr();
    const int hands = x && x->active && x->active() && !(x->pad_buttons && x->pad_buttons()) && !pad_last();
    char st[48] = "";
    if (!rx_option(1, 0)) oot_link_state_at(st, 0x244);
    const int playing = !strncmp(st, "DemoOcarina", 11);
    static int was;
    if (!playing || !was) g_n64 = rx_option(HOS_OPT_OCARINA_STICK, 0) || hands;
    was = playing;
    ocarina_keys_normal(g_n64, rx_option(HOS_OPT_OCARINA_STICK, 0));
    option_list_n64();
    uint8_t songbook = 0;
    if (!playing) g_ocarina_screen = 0;
    else if (g_ocarina_screen) rd(g_ocarina_screen + 0x278, &songbook, 1);
    /* (and while the game waits for a note (host/nn_hid.c hos_oc_wait): a warp's question after a song takes A as A) */
    extern volatile int hos_oc_wait;
    g_ocarina_stick = g_n64 && playing && songbook != 1 && hos_oc_wait == 1;
    if (!g_ocarina_stick) return;
    const int a = (int)(*buttons >> HOS_SW_A & 1);
    *buttons &= ~(1ull << HOS_SW_A | 1ull << HOS_SW_X | 1ull << HOS_SW_Y | 1ull << HOS_SW_L | 1ull << HOS_SW_R);
    if (a) *buttons |= 1ull << HOS_SW_L;
    const int32_t sx = stick[2], sy = stick[3];
    if ((int64_t)sx * sx + (int64_t)sy * sy > (int64_t)16384 * 16384)
        *buttons |= 1ull << (abs(sx) > abs(sy) ? (sx < 0 ? HOS_SW_Y : HOS_SW_A) : (sy > 0 ? HOS_SW_X : HOS_SW_R));
    stick[2] = stick[3] = 0;
}
static volatile int g_game_b, g_game_a;
int vr_game_b_raw(void) { return g_game_b; }   /* ((Triforce VR) host/oot_sword_button.c: B as the game's own */
int vr_game_a_raw(void) { return g_game_a; }   /* ((Triforce VR) and A (a bomb's drop) */
void vr_pad_read(Ctx *c, uint64_t *buttons, int32_t stick[4]) {
    const MkwVkXr *x = xr();
    /* (no session, VR off or no headset: nothing of VR's here, which runs on every pad read the game makes) */
    {
        unsigned hos_input_uses(int device);
        static unsigned pad_uses;
        const unsigned u = hos_input_uses(2);
        if (u != pad_uses) pad_uses = u, g_pad_at = now_ns();
    }
    if (!x || !x->active || !x->active()) {   /* (the ZL split there: the Shield button row's, host/oot_shield_button.c) */
        g_game_b = g_game_a = 0;
        ocarina_notes(buttons, stick);
        return;
    }
    const uint64_t before = *buttons;
    if (!rx_option(1, 0) && x->pad(buttons, stick, stick + 2)) g_hands_at = now_ns();   /* the hand controllers, as the pad (the Insert menu's own while it is open) */
    {   /* ((Triforce VR) the ZL split (hos_oot_lock_button): Full Gesture's hands always have it on, their lock-on button with it
           (vk_xr.cpp bits 41 and 42, taken off here); a gamepad used after them has the game's own ZL again */
        const uint64_t lock = 1ull << 41, split = 1ull << 42, jump = 1ull << 43, game_b = 1ull << 44, game_a = 1ull << 45;
        g_game_b = (*buttons & game_b) != 0;   /* ((Triforce VR) a gesture's B or A: the game's own (vr_game_b_raw, vr_game_a_raw) */
        g_game_a = (*buttons & game_a) != 0;
        vr_game_zl_split((*buttons & split) && !pad_last());
        vr_game_lock_button((*buttons & lock) != 0);
        /* ((Triforce VR) Standard's right stick click (bit 43): the game's jump, X, or B with its Swap Jump Controls */
        extern volatile int hos_oot_jump_swapped;
        if (*buttons & jump) *buttons |= hos_oot_jump_swapped > 0 ? 1ull << 1 : 1ull << 2;
        *buttons &= ~(lock | split | jump | game_b | game_a);
    }
    g_vr_dpad = *buttons & ~before & (0xfull << 12);   /* ((Triforce VR) the D-pad the hands' gestures press: the game's own */
    ocarina_notes(buttons, stick);
    if (x->combo_want) {   /* ((Triforce VR) the gesture-chosen slash: Link's combo counter (component 107 +0x177c: n-1 plays CutSn next,
                              5 its finisher) set at each read for up to 200 ms, until that slash begins (the game puts it back to the
                              start as it takes a press after the combo's time ran out) */
        static int want = -1;
        static uint64_t want_until;
        const int v = x->combo_want();
        const uint64_t t = now_ns();
        if (v >= 0) want = v, want_until = t + 200000000ull;
        if (want >= 0 && t < want_until) {
            char st[48], target[16];
            oot_link_state_at(st, 0x244);
            if (want == 5) snprintf(target, sizeof target, "CutSF");
            else snprintf(target, sizeof target, "CutS%d", want + 1);
            if (!strcmp(st, target)) want = -1;
            else {
                const uint64_t actor = player(), comps = actor ? rd_ptr(actor + 0x270) : 0;
                const uint64_t c107 = comps ? rd_ptr(comps + 107 * 8) : 0;
                if (c107) poke(c107 + 0x177c, &want, 4);
            }
        } else want = -1;
    }
    const int wheel = !strcmp(cfg_value("ITEM_OVERLAY"), "vr") && x->holds_time && x->holds_time() == 2;   // (the item panel's pick)
    if (!rx_option(1, 0) && !wheel) vr_pad(buttons, &stick[0], &stick[1]), vr_turn(&stick[2]);   /* (not while the Insert menu is open) */
    if (!rx_option(1, 0) && now_ns() - __atomic_load_n(&stick_aim_at, __ATOMIC_ACQUIRE) < 150000000ull) {
        stick[2] = stick_aim[0], stick[3] = stick_aim[1];   /* ((Triforce VR) the pointed aim's stick: steer_aim */
        /* (the game's own camera inversions turned back: the steering pushes the way the pointer is) */
        int rev_x = 0, rev_y = 0;
        oot_data_flag(gw(), "OptionData.IsCameraRightLeftReverse", &rev_x), oot_data_flag(gw(), "OptionData.IsCameraUpDownReverse", &rev_y);
        if (rev_x) stick[2] = stick[2] == INT32_MIN ? INT32_MAX : -stick[2];
        if (rev_y) stick[3] = stick[3] == INT32_MIN ? INT32_MAX : -stick[3];
    }
    /* ((Triforce VR) Immersive: the right stick turns the camera as in Theater and on a flat screen (the game's own horizontal
       camera inversion the same in all) */
    const int immersive = !rx_option(1, 0) && !g_aiming && !strcmp(cfg_value("VR_VIEW"), "head") && !strcmp(cfg_value("VR_CAMERA"), "third");
    {   /* ((Triforce VR) Immersive, aiming: the game's own horizontal camera inversion turned back, so the aim goes the way it is pushed */
        const int imm_aim = !rx_option(1, 0) && g_aiming && !strcmp(cfg_value("VR_VIEW"), "head") && !strcmp(cfg_value("VR_CAMERA"), "third");
        int reversed = 0;
        if (imm_aim) oot_data_flag(gw(), "OptionData.IsCameraRightLeftReverse", &reversed);
        if (imm_aim && reversed) stick[2] = stick[2] == INT32_MIN ? INT32_MAX : -stick[2];
    }
    if (immersive) {   /* (Turn Speed, tenths: the orbit's push scaled, the stick's range kept) */
        const double v = stick[2] * (cfg_int("VR_TURN_SPEED") / 10.0);
        stick[2] = (int32_t)fmax(-32767.0, fmin(32767.0, v));
    }
    if (immersive && !g_ocarina && !oot_paused()) immersive_zoom(&stick[3]);   /* (the notes and the menus keep the stick) */
    /* (the game reads the pad several times a frame, on its workers: what vr_tick tells VR changes at most once a frame,
       so it runs once in 4 ms, whichever reader comes first) */
    static uint64_t tick_at;
    const uint64_t now = now_ns();
    uint64_t was = __atomic_load_n(&tick_at, __ATOMIC_RELAXED);
    if (now - was >= 4000000ull && __atomic_compare_exchange_n(&tick_at, &was, now, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
        vr_tick(c, x);
}

// main+0x7f9d40 (nx2/oot_patches.py patch_strafe): the strafe test, x0 the actor, answers 1 to move as a strafe
int hos_oot_strafe_yes(Ctx *c) {
    if (now_ns() - strafe_at > 100000000ull || !c->x[0] || c->x[0] != player()) return 0;
    c->x[0] = 1;
    return 1;
}

// while strafing, the game test at fn sees ZL (bit 2 of [comp107+0x50]) held for its own call
static int test_with_zl(Ctx *c, uint64_t fn) {
    static __thread int inside;
    if (inside || now_ns() - strafe_at > 100000000ull || !c->x[0] || c->x[0] != player()) return 0;
    const uint64_t comps = rd_ptr(c->x[0] + 0x270), state = comps ? rd_ptr(comps + 107 * 8) : 0;
    const uint64_t flag = state ? rd_ptr(state + 0x50) : 0;
    const A64Fn test = a64_lookup(fn);
    uint8_t b = 0;
    if (!flag || !test || !rd(flag, &b, 1) || b & 4) return 0;
    const uint8_t held = b | 4;
    if (!poke(flag, &held, 1)) return 0;
    inside = 1;
    test(c);
    inside = 0;
    if (rd(flag, &b, 1) && b & 4) b &= ~4, poke(flag, &b, 1);
    return 1;
}
// patch_strafe: main+0x7f8f30 the move test; main+0x7fb860 and main+0x7fbbb0 the lock-on jumps (the side hop)
int hos_oot_move_test(Ctx *c) { return test_with_zl(c, 0x80818f30ULL); }
int hos_oot_jump_test_a(Ctx *c) { return test_with_zl(c, 0x8081b860ULL); }
int hos_oot_jump_test_b(Ctx *c) { return test_with_zl(c, 0x8081bbb0ULL); }

/* ((Triforce VR) 12-01) The ZL split: the lock-on apart from the shield, so VR can give each its own control. ZL is both in
   the game: Link's pad reading (f_80594ab0) puts it in his held buttons (bit 2 of [component 107 +0x50]), which his Z stance
   follows (LockOnWait, LockOnMove: the sword and shield out, the strafe), and, each frame it is held, in his lock-on
   component's flags (component 43, his [components +0x158], +0x1bc bit 3: the lock-on's button), whose update (f_80608d00,
   this hook at its head: nx2/oot_patches.py patch_lock_button) locks on, holds and lets go from it. With the split on
   (vr_game_zl_split: the Shield button row's ZR, host/oot_shield_button.c, a gamepad's ZL the lock-on and ZR the shield; Full
   Gesture's hands always, the shield hand's trigger the lock-on), bit 3 is the lock-on button's (vr_game_lock_button), so
   ZL without it is the stance alone, nothing locked on; held together they are ZL as before. While neither is
   held bit 3 stays as the game set it. Found from outside on a flat screen (12-01, a withered Deku Baba ahead): bit 3 set
   alone locked on (component 43's +0x108 to 2, then 3) and Link walked freely; ZL held with bit 3 cleared kept the stance and
   strafed with nothing locked on. 0: the game's update goes on */
static int g_zl_split, g_lock_button;
void vr_game_zl_split(int on) { __atomic_store_n(&g_zl_split, on != 0, __ATOMIC_RELAXED); }
void vr_game_lock_button(int held) { __atomic_store_n(&g_lock_button, held != 0, __ATOMIC_RELAXED); }
static int zl_split(void) { return __atomic_load_n(&g_zl_split, __ATOMIC_RELAXED); }
int hos_oot_lock_button(Ctx *c) {
    static __thread int inside;
    if (inside || !zl_split() || !c->x[0]) return 0;
    const uint64_t actor = player(), comps = actor ? rd_ptr(actor + 0x270) : 0;
    if (!comps || rd_ptr(comps + 0x158) != c->x[0]) return 0;   /* (his lock-on alone, not another actor's) */
    const uint64_t c107 = rd_ptr(comps + 107 * 8), held = c107 ? rd_ptr(c107 + 0x50) : 0;
    uint32_t state[2] = {0, 0};   /* (component 107 +0x28, +0x2c) */
    uint16_t flags = 0;
    uint8_t buttons = 0;
    if (!c107 || !rd(c->x[0] + 0x1bc, &flags, 2) || !rd(c107 + 0x28, state, 8) || (held && !rd(held, &buttons, 1))) return 0;
    /* (the gates the game's own ZL passes, f_80594ab0 +0x400..+0x42c and +0xd78: no lock-on while the manager at 0x84eb4840
       has its +0x68 (an event), nor while component 107 has +0x2c bit 11 or 12 or +0x28 bit 18; +0x2c bit 28 is the game's
       own lock-on, which ZL alone does not undo here) */
    const uint64_t mgr = rd_ptr(0x84eb4840ULL);
    const int open = !(mgr && rd_ptr(mgr + 0x68)) && !(state[1] & 0x1800) && !(state[0] & 0x40000);
    const int lock = open && __atomic_load_n(&g_lock_button, __ATOMIC_RELAXED) && !g_ocarina_stick;   /* (L is a note on the ocarina) */
    uint16_t want = flags;
    if (lock) want |= 8;
    else if (buttons & 4 && !(state[1] >> 28 & 1)) want &= (uint16_t)~8;
    if (want != flags) poke(c->x[0] + 0x1bc, &want, 2);
    static int told;
    if (!told && (lock || buttons & 4)) told = 1, hos_log("ZL split on: the shield and the Z stance apart from the lock-on");
    /* ((Triforce) the shield alone (ZL held for the guard, no lock-on button): nothing is to be locked on, so the update's targets
       this frame are none (its request slots +0x38..+0x60 -1, their count +0x78 and its next state +0xc8 0), as where none is
       near: the game raises the shield only with no target at hand, and a friendly one (a sign, a Kokiri) kept it down */
    if (!(buttons & 4) || lock || state[1] >> 28 & 1) return 0;
    const A64Fn update = a64_lookup(0x80608d00ULL);
    if (!update) return 0;
    const uint64_t comp = c->x[0];
    inside = 1;
    update(c);
    inside = 0;
    /* (the frame's target entries given back to the update's free list first, as its own next update gives them back before
       it gathers again (f_80608d00 +0x5e8: each of the +0x78 entries of +0x80's list put at the head of +0x88's, an entry's
       first word the next): with their count cleared while they were still taken they were lost for good, the guard held at
       a target used up all 64 in about a second, and the gather then wrote through the empty list's null head
       (f_80609ac0 +0x198), a crash) */
    int32_t count = 0;
    const uint64_t list = rd_ptr(comp + 0x80);
    uint64_t head = rd_ptr(comp + 0x88);
    if (list && rd(comp + 0x78, &count, 4))
        for (int32_t k = 0; k < count && k < 64; k++) {
            const uint64_t entry = rd_ptr(list + 8 * (uint64_t)k);
            if (!entry || !poke(entry, &head, 8)) break;
            head = entry;
        }
    poke(comp + 0x88, &head, 8);
    static const int32_t none[11] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    const uint32_t zero = 0;
    poke(comp + 0x38, none, sizeof none), poke(comp + 0x78, &zero, 4), poke(comp + 0xc8, &zero, 4);
    return 1;
}

/* his physics body's rotation, which his facing is made from each frame (his actor's rows, his throws' way): component 506's
   +0x628 his physics object, its +0x78's +8 its id; the physics world (main's global at 0x84c9df00, +0xc0, the world its
   +0x70 bit 5 picks, +0xe0) keeps each id's record in chunks of 42 (+0x48, 0xc0 each), whose +0x80 is the body's handle in
   the world's bodies (+0x708: chunks of 64, 0x80 each), the rotation a quaternion at the body's start. 0 when not found */
static uint64_t link_body_rec(uint64_t actor, uint64_t *rec_out) {
    const uint64_t components = rd_ptr(actor + 0x270), c506 = components ? rd_ptr(components + 506 * 8) : 0;
    const uint64_t obj = c506 ? rd_ptr(c506 + 0x628) : 0, ref = obj ? rd_ptr(obj + 0x78) : 0;
    uint32_t id = 0, h = 0, back_id = 0;
    uint64_t flags = 0;
    if (!ref || !rd(ref + 8, &id, 4) || !rd(obj + 0x70, &flags, 8)) return 0;
    const uint64_t g = rd_ptr(0x84c9df00ULL), mgr = g ? rd_ptr(g) : 0, worlds = mgr ? rd_ptr(mgr + 0xc0) : 0;
    const uint64_t w0 = worlds ? rd_ptr(worlds + ((flags >> 5) & 1) * 8 + 0xc8) : 0, world = w0 ? rd_ptr(w0 + 0xe0) : 0;
    if (!world || rd_ptr(world + 0x1098)) return 0;
    const uint32_t i = id & 0xffffff;
    const uint64_t records = rd_ptr(world + 0x48), chunk = records ? rd_ptr(records + (i / 42) * 8) : 0;
    const uint64_t record = chunk ? chunk + (uint64_t)(i % 42) * 0xc0 : 0;
    if (!record || rd_ptr(record + 0xb8) != obj || !rd(record + 0x80, &h, 4)) return 0;
    const uint64_t bodies = rd_ptr(world + 0x708), bchunk = bodies ? rd_ptr(bodies + (uint64_t)(h >> 6) * 8) : 0;
    const uint64_t body = bchunk ? bchunk + (uint64_t)(h & 63) * 0x80 : 0;
    if (!body || !rd(body + 0x60, &back_id, 4) || back_id != id || !game_rw(body, 16)) return 0;
    if (rec_out) *rec_out = record;
    return body;
}
static uint64_t link_body(uint64_t actor) { return link_body_rec(actor, 0); }
/* ((Triforce VR) a throw's power from the hands: what he throws is launched from 0x804f6698 (nx2/oot_patches.py
   patch_throw_velocity) within 1 s of both hands' throw, its speed ahead scaled by the hands' (g_throw_power), up by its root */
void hos_vr_throw_velocity(Ctx *c) {
    if (c->x[30] != 0x804f6698ULL || now_ns() >= g_power_until) return;
    float v[3];
    if (!rd(c->x[2], v, sizeof v)) return;
    const float f = (float)g_throw_power, up = sqrtf(f);
    const float w[3] = {v[0] * f, v[1] * up, v[2] * f};
    if (poke(c->x[2], w, sizeof w))
        hos_log("vr: throw: launched at %.1f %.1f %.1f, made %.1f %.1f %.1f (x%.2f)", v[0], v[1], v[2], w[0], w[1], w[2], f);
}
/* Link turned to face s, co (the sine and cosine of the way): his body's look (the object component 0 points at (+0x60), its
   3x4 matrix by rows at +0x1f8, the position in each row's fourth float) and his facing itself (his physics body's rotation,
   what the game makes his rotation and his throws' way from). 0 when he is not upright now */
static int face_link(uint64_t actor, float s, float co) {
    const uint64_t components = rd_ptr(actor + 0x270), c0 = components ? rd_ptr(components) : 0;
    const uint64_t facing = c0 ? rd_ptr(c0 + 0x60) : 0;
    float t[12];
    if (!game_rw(facing, 0x1f8 + sizeof t)) return 0;
    rd(facing + 0x1f8, t, sizeof t);
    if (fabsf(t[5] - 1.0f) > 0.01f) return 0;   /* not upright now */
    const float r[12] = {co, 0, s, t[3], 0, 1, 0, t[7], -s, 0, co, t[11]};
    if (!poke(facing + 0x1f8, r, sizeof r)) return 0;
    static uint64_t was;
    const uint64_t body = link_body(actor);
    if (body != was) hos_log("vr: facing: Link's physics body %#llx", (unsigned long long)body), was = body;
    if (body) {
        const double half = atan2(s, co) / 2;
        const float q[4] = {0, (float)sin(half), 0, (float)cos(half)};
        poke(body, q, sizeof q);
    }
    return 1;
}
static void turn_link(const double ahead[3]) {
    const uint64_t actor = player();
    if (!actor || strcmp(cfg_value("VR_CAMERA"), "first") || now_ns() < g_throw_until) return;
    const double n = sqrt(ahead[0] * ahead[0] + ahead[2] * ahead[2]);
    if (!(n > 1e-4)) return;
    head_s = ahead[0] / n, head_c = ahead[2] / n, head_at = now_ns();
    if (now_ns() - strafe_at < 100000000ull) {   /* strafing: the game holds his facing */
        fp_at = now_ns();
        return;
    }
    {   /* ((Triforce VR) not while he attacks: the game ends a combo when he is turned, and the head's every small turn did;
           ((Triforce VR) nor in the Z stance (LockOn...): the game faces him to what he is locked on to, so he circles it) */
        char st[48];
        oot_link_state_at(st, 0x244);
        if (!strncmp(st, "Cut", 3) || !strcmp(st, "ChargeWait") || !strncmp(st, "ChargeAttack", 12)) return;
        if (!strncmp(st, "LockOn", 6)) {
            fp_at = now_ns();
            return;
        }
    }
    const int straight = now_ns() - run_at < 100000000ull;   /* running straight ahead: that way */
    const float s = (float)(straight ? run_s : head_s), co = (float)(straight ? run_c : head_c);
    if (!face_link(actor, s, co)) return;
    fp_at = now_ns();
}

static double wrap_pi(double a) {
    while (a > M_PI) a -= 2 * M_PI;
    while (a < -M_PI) a += 2 * M_PI;
    return a;
}


/* ((Triforce VR) the aim set where the pointer is, in the gameplay camera's state (x19) while Link aims: the angles it turns
   toward (+0xa384, and again at +0xa38c) and its own (+0x1178), in degrees, the way's height's asin held to the game's -85
   to 70. The yaw beside them (+0xa388, +0x117c) is made again each update, and in third person turns the camera itself.
   1 when it is set */
static int set_aim(uint64_t state, const double t[3]) {
    /* (the game's pitch is down positive: the height's asin taken the other way) */
    const double pitch = fmax(-85.0, fmin(70.0, -asin(fmax(-1, fmin(1, t[1]))) * 180 / M_PI));
    /* (the pitch alone: the yaw written there turns the camera itself in third person, not the aim) */
    const float target = (float)pitch;
    if (!state || !poke(state + 0xa384, &target, 4) || !poke(state + 0xa38c, &target, 4) || !poke(state + 0x1178, &target, 4)) return 0;
    return 1;
}
/* (the degrees the game's aim is still off the pointer, -1 when it is not steered onto one) */
static double steer_aim(const MkwVkXr *x, const double d[3], uint64_t state, const double pos[3]) {
    /* ((Triforce VR) not in Immersive (third person): there the right stick aims, as on a gamepad) */
    const int immersive_view = !strcmp(cfg_value("VR_VIEW"), "head") && !strcmp(cfg_value("VR_CAMERA"), "third");
    /* ((Triforce VR) Simplified too: the item's hand points it (vk_xr_pointer, its hand g_item_hand) */
    const int pointed = d && g_aiming && !strcmp(cfg_value("VR_PLAY"), "motion") && x->head_active() && !immersive_view;
    x->aim_freeze(pointed);
    double t[3];
    const int pointer = pointed && x->pointer(t);
    if (!pointer) return -1;
    {   /* ((Triforce VR) the aim onto the pointer: the bow's and the slingshot's pitch set in the camera's state (set_aim); the
           rest through the right stick, which the game's aim always takes (its own yaw, the hookshot's and the boomerang's
           aim are made again each update from a state not found): full past kStickFull degrees off, in proportion below,
           none within kStickDead. A full push turns the aim some 49 degrees a second */
        /* (kStickLeast: the least push off kStickDead, past the game's own dead zone, so the last degrees close too) */
        static const double kStickFull = 10.0, kStickDead = 0.3, kStickLeast = 0.25;
        char upper[48];
        oot_link_state_at(upper, 0x34c);
        const int pose = link_aims(), boomerang = g_held_boomerang, hookshot = g_held_hookshot || !strncmp(upper, "Hookshot", 8);
        if (!pose && !boomerang && !hookshot) return -1;
        if (boomerang && !pose) {   /* (the boomerang's aim is the game's camera's, behind and above him: in first person that
                                       camera is turned onto the point 15 m out along the gaze from his eyes) */
            double eye[3];
            if (first_person_eye(eye)) {
                double v[3], n = 0;
                for (int i = 0; i < 3; i++) v[i] = eye[i] + 15.0 * t[i] - pos[i], n += v[i] * v[i];
                n = sqrt(n);
                if (n > 1e-3) for (int i = 0; i < 3; i++) t[i] = v[i] / n;
            }
        }
        const int pitch_set = pose && !hookshot && set_aim(state, t);
        const double yaw_err = wrap_pi(atan2(t[0], t[2]) - atan2(d[0], d[2])) * 180 / M_PI;
        const double up_err = (asin(fmax(-1, fmin(1, t[1]))) - asin(fmax(-1, fmin(1, d[1])))) * 180 / M_PI;
#define STICK_PUSH(e) (fabs(e) < kStickDead ? 0 : copysign(fmax(kStickLeast, fmin(1, fabs(e) / kStickFull)), (e)))
        const double sx = STICK_PUSH(-yaw_err);
        /* (out of the aiming pose (the boomerang, the hookshot held) the aim is the third-person camera's, whose up and down go
           the other way from the aiming pose's) */
        const double sy = pitch_set ? 0 : STICK_PUSH(pose ? -up_err : up_err);
#undef STICK_PUSH
        stick_aim[0] = (int32_t)(sx * 32767), stick_aim[1] = (int32_t)(sy * 32767);
        __atomic_store_n(&stick_aim_at, now_ns(), __ATOMIC_RELEASE);
        return fmax(fabs(yaw_err), pitch_set ? 0.0 : fabs(up_err));
    }
}

/* the camera's state (x19) has its actor at +0x10, the actor its name at +0x20: 1 the camera that follows Link, 2 the
   events' camera, 0 another (the interface's 3D models', the sound's) */
static int scene_camera(uint64_t state) {
    char name[16] = "";
    const uint64_t actor = rd_ptr(state + 0x10), np = actor ? rd_ptr(actor + 0x20) : 0;
    if (!np || !rd(np, name, 15)) return 0;
    name[15] = 0;
    return !memcmp(name, "PlayerCamera", 13) ? 1 : !memcmp(name, "EventCamera", 12) ? 2 : 0;
}

static volatile double step_seconds = -1;   /* (nn_vi.c realtime_step: the seconds the next update steps, -1 the game's own) */
extern volatile uint64_t hos_step_probe;   /* (nn_vi.c: the frame step's object, its game clock at +0xd58 in 1/60 s) */
/* the seconds this update stepped, from the game clock's move since the camera's last update: the step it really took
   (realtime_step runs on the presenting thread, and may already have given the next update's while this one runs); the
   step given last when the clock is not there or did not move */
static double update_seconds(void) {
    static double last;
    static int have;
    double clock;
    const uint64_t probe = hos_step_probe;
    if (!probe || !rd(probe + 0xd58, &clock, sizeof clock) || !isfinite(clock)) return have = 0, step_seconds;
    const double moved = clock - last;
    const int ok = have && moved > 0 && moved < 8;
    last = clock, have = 1;
    return ok ? moved / 60.0 : step_seconds;
}
void vr_update_step(double seconds) { step_seconds = seconds; }
/* ((Triforce VR) Stereo Balanced's hold of the game's time (one update a shortest step, the next the two frames' time) let go
   while the game moves Link along a path of its own and for a second after: a block grabbed, pushed or pulled, a door, a
   climb, a ladder, a ledge. Its odd steps through those put him metres away as they ended (behind him or into the block,
   through the floor at a door), which Stereo Performant, the time never held, never did. By the start of his state's name */
static int game_steers(void) {
    static const char *const steered[] = {"Grab", "PrePush", "Push", "Pull", "OpenDoor", "Door", "Shutter", "Climb", "Clamber",
                                          "Cliff", "Ladder"};
    static uint64_t at;
    char st[48];
    oot_link_state_at(st, 0x244);
    for (unsigned i = 0; st[0] && i < sizeof steered / sizeof *steered; i++)
        if (!strncmp(st, steered[i], strlen(steered[i]))) {
            at = now_ns();
            break;
        }
    return at && now_ns() - at < 1000000000ull;
}
int vr_holds_time(void) {
    const MkwVkXr *x = xr();
    const int holds = x ? x->holds_time() : 0;
    return holds == 1 && game_steers() ? 0 : holds;
}

/* ((Triforce VR) how the event playing is seen, by its name and Link's state: from Link's eyes always (load zones, a void out,
   the castle guards' throw-out, a conversation, getting an item, showing one), with the HUD panel hidden for a transition,
   or as the Cutscenes row says (classic: the events' camera) */
enum { EV_CUTSCENE, EV_EYES, EV_EYES_NO_HUD };
static int event_view(uint64_t event) {
    static uint64_t was;
    static char name[64];
    static int shot, flinched;   /* (this event: Link has been in a directed shot's state; in the guards' flinch) */
    if (event != was) {
        oot_event_name(event, name);
        was = event, shot = flinched = 0;
        (void)name;   /* ((Triforce VR) its name: logged on the vr-debug branch */
    }
    char state[48];
    oot_link_state_at(state, 0x244);
    const size_t n = strlen(name);
    /* a load zone's two halves (Dm_SY_BancChangeGo and ..._Arrive_<place>) and a void out (DmF_SY_FallDown): no HUD; the system's
       others (the ocarina, Dm_SY_Ocarina) with it */
    if (strstr(name, "BancChange") || strstr(name, "FallDown")) return EV_EYES_NO_HUD;
    if (strstr(name, "_SY_")) return EV_EYES;
    /* caught by the castle's guards: the talk, then the throw-out to the gate (from his flinch's end on) */
    if (!strcmp(name, "HyruleCastle_FoundBySecurity")) {
        if (!strcmp(state, "EvtFlinchLong")) flinched = 1;
        else if (flinched) return EV_EYES_NO_HUD;
        return EV_EYES;
    }
    /* showing an item (ShowItem with no one to show it to; EvtShowItemSuccess at the start of the one it is shown to) */
    if (!strcmp(name, "ShowItem") || !strncmp(state, "EvtShowItem", 11)) return EV_EYES;
    /* getting an item (an event of its own, its name ending _D_S) */
    if (n > 4 && !strcmp(name + n - 4, "_D_S")) return EV_EYES;
    /* a conversation (_D_T), until Link is in a directed shot's state (C and a number: C06, C08_Loop...): a lesson's
       cutscene from there on */
    if (n > 4 && !strcmp(name + n - 4, "_D_T")) {
        if (state[0] == 'C' && state[1] >= '0' && state[1] <= '9') shot = 1;
        if (!shot) return EV_EYES;
    }
    return strcmp(cfg_value("VR_CUTSCENES"), "first") ? EV_CUTSCENE : EV_EYES;
}

/* ((Triforce) the R Stick Mode C buttons' first person, on the screen (host/radial_menu_game.c: C-up with nothing from Navi): the
   gameplay camera at Link's eyes, looking first the way he faces, its own yaw and pitch turned by the left stick
   (vr_game_flat_fp_look); Link turned to face that way (his facing and its yaw in component 107, +0x102c, +0x18c4, +0x18c8,
   radians, which his rotation is made again from), and the game's own camera's yaw with him (host/mouse_native.c puts it into
   the player camera's +0x1a4 at each of its updates: vr_game_flat_fp_yaw), so the third person camera is behind him when it
   ends and forward is his */
static volatile int g_flat_fp;
static volatile int32_t g_fp_look[2];
void vr_game_flat_fp(int on) { g_flat_fp = on; }
void vr_game_flat_fp_look(int32_t x, int32_t y) { g_fp_look[0] = x, g_fp_look[1] = y; }
static volatile double g_fp_yaw_deg, g_fp_view0_deg;   /* (the view's yaw; the game camera's own way when it began) */
static volatile unsigned g_fp_begun;                     /* (counts each beginning) */
/* first person's yaw in degrees and the game camera's way at its beginning (both atan2 of x, z); begun counts beginnings */
int vr_game_flat_fp_yaw(double *yaw_deg, double *view0_deg, unsigned *begun) {
    if (!g_flat_fp || !g_fp_begun) return 0;
    *yaw_deg = g_fp_yaw_deg, *view0_deg = g_fp_view0_deg, *begun = g_fp_begun;
    return 1;
}
static void hold_link_yaw(uint64_t actor, double yaw);
static void flat_fp_camera(Ctx *c) {
    static int started;
    static double yaw, pitch;
    static uint64_t t_last;
    const uint64_t state = c->x[19];
    if (scene_camera(state) != 1 || rx_option(HOS_OPT_CHEAT_CAMERA, 0)) return;
    const uint64_t actor = player();
    float feet[3], rot[3];
    if (!actor || !player_pos(feet) || !rd(actor + 0x328, rot, sizeof rot)) return;
    double pos[3], at[3];
    for (int i = 0; i < 3; i++) pos[i] = reg_d(c, i), at[i] = reg_d(c, 3 + i);
    const uint64_t now = now_ns();
    if (!started || now - t_last > 500000000ull) {   /* (begun: the way he faces; the game camera's own way then) */
        yaw = atan2(rot[2], rot[0]), pitch = 0;
        const double cx = at[0] - pos[0], cz = at[2] - pos[2];
        g_fp_view0_deg = atan2(cx, cz) * 180 / M_PI, g_fp_begun++;
        started = 1, t_last = now;
    }
    const double dt = (now - t_last) / 1e9;
    t_last = now;
    const double lx = g_fp_look[0] / 32767.0, ly = g_fp_look[1] / 32767.0;
    if (fabs(lx) > 0.15) yaw = wrap_pi(yaw - lx * 2.1 * dt);   /* (some 120 degrees a second at the stick's edge) */
    if (fabs(ly) > 0.15) pitch = fmax(-1.2, fmin(1.2, pitch + ly * 1.6 * dt));
    else pitch -= copysign(fmin(2.62 * dt, fabs(pitch) * (1 - exp(-6.0 * dt))), pitch);   /* (let go: back level, half the shield aim's) */
    const double fx = sin(yaw), fz = cos(yaw), cp = cos(pitch);
    const int child = oot_childhood();
    const double up = child ? 0.97 : 1.43, ahead = child ? 0.12 : 0.16;   /* (the eyes, as first person's in VR) */
    const double eye[3] = {feet[0] + ahead * fx, feet[1] + up, feet[2] + ahead * fz};
    for (int i = 0; i < 3; i++) set_d(c, i, eye[i]);
    set_d(c, 3, eye[0] + fx * cp), set_d(c, 4, eye[1] + sin(pitch)), set_d(c, 5, eye[2] + fz * cp);
    {   /* (up straight up: the game's own leans with its old view) */
        static const int up_reg[3] = {7, 16, 6};
        static const float up[3] = {0, 1, 0};
        for (int i = 0; i < 3; i++) set_s(c, up_reg[i], up[i]);
    }
    g_fp_yaw_deg = yaw * 180 / M_PI;
    if (oot_paused()) return;
    hide_link(actor);
    hold_link_yaw(actor, yaw);
}
/* Link turned to yaw (radians, atan2 of x, z): his facing, its yaws in component 107 (+0x102c, +0x18c4, +0x18c8), his actor's
   rotation and his physics record's */
static void hold_link_yaw(uint64_t actor, double yaw) {
    const double fx = sin(yaw), fz = cos(yaw);
    if (face_link(actor, (float)fx, (float)fz)) {
        const uint64_t comps = rd_ptr(actor + 0x270), c107 = comps ? rd_ptr(comps + 107 * 8) : 0;
        const float y = (float)yaw;
        if (c107) poke(c107 + 0x102c, &y, 4), poke(c107 + 0x18c4, &y, 4), poke(c107 + 0x18c8, &y, 4);
        /* (and his actor's own rotation, which those are made from each frame: 3x3 by rows after his place, at +0x328 and
           again at +0x60c) */
        const float m[9] = {(float)fz, 0, (float)fx, 0, 1, 0, (float)-fx, 0, (float)fz};
        poke(actor + 0x328, m, sizeof m), poke(actor + 0x60c, m, sizeof m);
        /* (and his physics record's transform, 3x4 by rows, the rotation his actor's turned over: left alone, it turns him back
           once first person ends) */
        uint64_t rec = 0;
        if (link_body_rec(actor, &rec) && rec) {
            const float r[3][3] = {{(float)fz, 0, (float)-fx}, {0, 1, 0}, {(float)fx, 0, (float)fz}};
            for (int i = 0; i < 3; i++) poke(rec + i * 16, r[i], sizeof r[i]);
        }
    }
}
/* ((Triforce) the Aim view row's First person (host/radial_menu_game.c: the C buttons, aiming a ranged item without ZL): the
   gameplay camera at Link's eyes, its way the game's own (the aim's, where its shots go), Link hidden as in first person */
static volatile int g_aim_fp;
void vr_game_aim_fp(int on) { g_aim_fp = on; }
static void aim_fp_camera(Ctx *c) {
    const uint64_t actor = player();
    float feet[3];
    if (!actor || !player_pos(feet)) return;
    double pos[3], d[3], n = 0;
    for (int i = 0; i < 3; i++) pos[i] = reg_d(c, i), d[i] = reg_d(c, 3 + i) - pos[i], n += d[i] * d[i];
    n = sqrt(n);
    const double h = hypot(d[0], d[2]);
    if (n < 1e-6 || h < 1e-6) return;
    const int child = oot_childhood();
    const double up = child ? 0.97 : 1.43, ahead = child ? 0.12 : 0.16;   /* (the eyes, as first person's) */
    const double eye[3] = {feet[0] + ahead * d[0] / h, feet[1] + up, feet[2] + ahead * d[2] / h};
    for (int i = 0; i < 3; i++) set_d(c, i, eye[i]), set_d(c, 3 + i, eye[i] + d[i]);
    if (!oot_paused()) hide_link(actor);
}
static volatile int g_hold_facing;   /* (host/radial_menu_game.c: the C buttons' aim with ZL) */
void vr_game_hold_facing(int on) { g_hold_facing = on; }
/* (the C buttons' aim with ZL: his facing held from ZL's press, so the stick's sideways strafes; at the pad's read and the
   camera's update both) */
void vr_game_hold_facing_now(void) {
    static int held;
    static double held_yaw;
    const uint64_t actor = g_hold_facing && !oot_paused() ? player() : 0;
    float rot[3];
    if (!actor || !rd(actor + 0x328, rot, sizeof rot)) {
        held = 0;
        return;
    }
    if (!held) held_yaw = atan2(rot[2], rot[0]), held = 1;
    hold_link_yaw(actor, held_yaw);
}
/* ((Triforce) the gameplay camera's view's height in degrees (up positive), as it updates: host/radial_menu_game.c's aim back
   level. 1 when updated in the last 200 ms */
static volatile double g_view_up;
static volatile uint64_t g_view_at;
int vr_game_view_up(double *deg) {
    if (now_ns() - g_view_at > 200000000ull) return 0;
    *deg = g_view_up;
    return 1;
}
void hos_vr_physics(Ctx *c);   /* (vr_physics.c) */
void hos_vr_camera(Ctx *c) {
    hos_vr_physics(c);
    if (!g_flat_fp) {
        const int sc = scene_camera(c->x[19]);
        if (sc == 1) {
            double v[3], n = 0;
            for (int i = 0; i < 3; i++) v[i] = reg_d(c, 3 + i) - reg_d(c, i), n += v[i] * v[i];
            if (n > 1e-9) g_view_up = asin(fmax(-1, fmin(1, v[1] / sqrt(n)))) * 180 / M_PI, g_view_at = now_ns();
        }
        if (sc != 2) vr_game_hold_facing_now();
        if (g_aim_fp && sc == 1) {
            aim_fp_camera(c);
            return;
        }
    }
    if (g_flat_fp) {
        flat_fp_camera(c);
        return;
    }
    static const int up_reg[3] = {7, 16, 6};
    const MkwVkXr *x = xr();
    const int scene = x ? scene_camera(c->x[19]) : 0;
    if (scene != 1 && scene != 2) return;
    if (rx_option(HOS_OPT_CHEAT_CAMERA, 0)) return;   /* (the Debug tab's free camera has it) */
    hooks_on = 1;
    const uint64_t event_now = oot_event();
    const int event = event_now != 0;
    const int view = event ? event_view(event_now) : EV_CUTSCENE;
    if (x->hud_hidden) x->hud_hidden(view == EV_EYES_NO_HUD);
    {   /* (a sideways step: vr_body.c's legs) */
        char st[48];
        oot_link_state_at(st, 0x244);
        g_sidestep = !strcmp(st, "SideStep") || !strcmp(st, "SideStepLand") || !strcmp(st, "LockOnMove");
    }
    const int k = scene - 1;
    if (scene == 1) head_camera = 0;
    /* the camera that shows: Link's in play, the events' in an event. ((Triforce VR) An event with no camera of its own (the
       game's start from a file, DefaultBootEvent, keeps Link's): Link's while the events' has not updated for 200 ms, from his
       eyes as in play; it began third person until the event ended) */
    static uint64_t event_cam_at;
    if (scene == 2) event_cam_at = now_ns();
    if (scene == 2 ? !event : event && now_ns() - event_cam_at < 200000000ull) return;
    if (scene == 1) play_at = now_ns();
    double pos[3], at[3];
    float up[3];
    for (int i = 0; i < 3; i++) pos[i] = reg_d(c, i), at[i] = reg_d(c, 3 + i), up[i] = reg_s(c, up_reg[i]);
    /* the view put on last time handed back as it was (the game did not choose its camera again): the game's own from before
       it is used, so the head is never put on twice */
    static double in_pos[2][3], in_at[2][3], out_pos[2][3], out_at[2][3];
    static float in_up[2][3];
    static int have_out[2];
    static unsigned fed_back;
    if (have_out[k] && !memcmp(pos, out_pos[k], sizeof pos) && !memcmp(at, out_at[k], sizeof at)) {
        memcpy(pos, in_pos[k], sizeof pos), memcpy(at, in_at[k], sizeof at), memcpy(up, in_up[k], sizeof up);
        if (!fed_back++) hos_log("vr: the game's camera handed back the head's view: its own view from before used");
    }
    memcpy(in_pos[k], pos, sizeof pos), memcpy(in_at[k], at, sizeof at), memcpy(in_up[k], up, sizeof up);
    have_out[k] = 0;
    if (scene == 1 && turn_on) {
        const double dx = at[0] - pos[0], dz = at[2] - pos[2], n = sqrt(dx * dx + dz * dz);
        if (n > 1e-6) at[0] = pos[0] + n * sin(turn_w), at[2] = pos[2] + n * cos(turn_w);
    }
    if (scene == 1) {   /* the game's own camera's level way: the head's rest, for a run straight ahead */
        const double fx = at[0] - pos[0], fz = at[2] - pos[2], n = sqrt(fx * fx + fz * fz);
        if (n > 1e-6) base_s = fx / n, base_c = fz / n;
    }
    if (scene == 1) {   /* aiming: the game's own camera's ray, where its shots go, for the head's view's reticle */
        const int aims = link_aims();
        double d[3] = {at[0] - pos[0], at[1] - pos[1], at[2] - pos[2]};
        const double l = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (l > 1e-6) d[0] /= l, d[1] /= l, d[2] /= l;
        /* ((Triforce VR) the boomerang's and the slingshot's too. 2: aiming, the game's aim still turning onto the pointer from
           where the camera faced (the stick's turn, some 49 degrees a second): its reticle not shown yet. Shown once within
           4 degrees of it, or 1.5 s on, and kept until the aim ends */
        const int aiming_now = (aims || g_aiming) && l > 1e-6;
        static int aim_shown;
        static uint64_t aim_from;
        if (!aiming_now) aim_shown = 0, aim_from = 0;
        else if (!aim_from) aim_from = now_ns();
        const double off = steer_aim(x, l > 1e-6 ? d : NULL, c->x[19], pos);
        /* (not steered (-1) counts only after 250 ms: the steering can start a few frames after the aim, once the item is known) */
        const uint64_t aim_for = now_ns() - aim_from;
        if (aiming_now && !aim_shown && ((off >= 0 ? off < 4.0 : aim_for > 250000000ull) || aim_for > 1500000000ull)) {
            aim_shown = 1;
            hos_log("vr: aim: the reticle shown %.0f ms in (%.1f degrees off the pointer; -1 not steered)", aim_for / 1e6, off);
        }
        x->aim(aiming_now ? (aim_shown ? 1 : 2) : 0, pos, d);
    }
    double eye[3];
    int fp_eye = 0;
    if (scene == 1 && x->head_active() && first_person_eye(eye)) {   /* the game's camera's direction kept, from his eyes */
        for (int i = 0; i < 3; i++) at[i] += eye[i] - pos[i], pos[i] = eye[i];
        fp_eye = 1;
    }
    if (scene == 2 && view != EV_CUTSCENE && x->head_active() && first_person_eye(eye)) {
        /* ((Triforce VR) an event seen from Link's eyes: facing as the gameplay camera last did, the head turning from there.
           A load zone's or a void out's (no HUD): the way Link faces, the new place's entrance, not the old place's way, and
           play goes on from it) */
        float m[9];
        if (view == EV_EYES_NO_HUD && player_rot(m)) {
            const double fx = m[2], fz = m[8], n = sqrt(fx * fx + fz * fz);
            if (n > 1e-4) base_s = fx / n, base_c = fz / n, turn_on = 0;
        }
        for (int i = 0; i < 3; i++) pos[i] = eye[i];
        at[0] = eye[0] + base_s, at[1] = eye[1], at[2] = eye[2] + base_c;
        up[0] = 0, up[1] = 1, up[2] = 0;
        fp_eye = 1;
    } else if (scene == 2) {   /* an event's camera, VR_EVENT_UP cm up */
        const double lift = cfg_int("VR_EVENT_UP") / 100.0;
        pos[1] += lift, at[1] += lift;
    }
    if (scene == 1 && !fp_eye && x->head_active() && !strcmp(cfg_value("VR_CAMERA"), "third") && !g_aiming) {
        /* ((Triforce VR) Immersive's zoom (immersive_zoom): the camera moved toward what it looks at, never past the game's own */
        const double v[3] = {pos[0] - at[0], pos[1] - at[1], pos[2] - at[2]};
        const double len = sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (len > 1e-3) {
            zoom_game = len;
            const double want = zoom_d > 0.0 ? fmin(zoom_d, len * kZoomMost) : len;
            if (fabs(want - len) > 1e-4)
                for (int i = 0; i < 3; i++) pos[i] = at[i] + v[i] * (want / len);
        }
    }
    x->update_step(step_seconds < 0 ? -1 : update_seconds());
    if (!x->camera(pos, at, up, fp_eye)) return;
    for (int i = 0; i < 3; i++) set_d(c, i, pos[i]), set_d(c, 3 + i, at[i]), set_s(c, up_reg[i], up[i]);
    memcpy(out_pos[k], pos, sizeof pos), memcpy(out_at[k], at, sizeof at), have_out[k] = 1;
    head_camera = c->x[19];
    if (fp_eye) fp_eye_at = now_ns();   /* (vr_body.c: his head hidden; his arms on the controllers in play alone: the anchor) */
    if (scene != 1) return;   /* Link turns in play alone */
    {   /* (vr_body.c: where Link stood for this view, the hands' anchor; and first person's eyes on him) */
        float feet[3];
        if (player_pos(feet)) {
            AcquireSRWLockExclusive(&anchor_lock);
            for (int i = 0; i < 3; i++) anchor_feet[i] = feet[i];
            anchor_at = now_ns();
            ReleaseSRWLockExclusive(&anchor_lock);
        }
    }
    const double ahead[3] = {at[0] - pos[0], at[1] - pos[1], at[2] - pos[2]};
    turn_link(ahead);
}

void hos_vr_lens(Ctx *c) {
    const MkwVkXr *x = xr();
    float headset;
    if (x && head_camera && c->x[19] == head_camera && x->lens(&headset) && isfinite(headset) && headset > 0.05f &&
        headset < 3.0f)
        set_s(c, 0, headset);
}
