/* ((Triforce) NetPlay, the puppets) The other players shown as actors of their own (scripts/netplay/puppet_pack.py:
   NetPuppet_Adult, NetPuppet_Child), made by the game's own create call from the frame's head (f_83b6e300, which
   ModuleSystem::moduleCalc_ calls once a frame: nx2/oot_patches.py patch_netplay_frame, hos_netplay_frame).

   - The create: f_80392a70 requestCreateActorAsync(the actor manager [0x84eb1888], &name {char *, capacity}, &argument,
     &handle slot, 1, 0, 0, 0), three zero arguments on the stack. The argument as the game fills it in play: position at
     +0x0, rotation by rows at +0xc, scale at +0x30, the default string pointer [0x84c9dad0] at +0x40, byte 1 at +0x98.
   - The handle slot gets a create request: +0 its state (low 16 bits), +8 the actor. 3 ready: taken with f_8038fbd0(request,
     1, 0); 4 dropped (f_8038fde0(request)); 5, 6 failed. The actor alive: +0x2c 4 (7 to 11 gone). Deleted with
     f_800c6490(actor, 0) (OneShotGenericDeleteThisActor's).
   - The place: +0x31c and the rotation's rows at +0x328, and as the game's setter leaves them for the actor's calc,
     +0x358 and +0x364.
   Read from the same game build's notes in Squadala's co-op mod (docs/puppet.md); its addresses are main + 0x80020000 here.

   A puppet per player whose poses come (the server sends them only while we share a map), of their age, made 1 s after our
   map is steady, eased toward their newest pose each frame, deleted 2 s after their poses stop. A map change takes every
   puppet with it (the game deletes them) and they are made again in the new one.
   HOS_NETPLAY_TEST_ACTOR=<an actor's name>: one more, of that actor, 2 m beside Link, kept there (a test of the create) */
#include "hos.h"
#include "netplay_proto.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint64_t oot_link_actor(void);
int oot_link_pose(float pos[3], float rot[9]);
int hos_oot_discord_map(char *out, size_t cap);
int hos_oot_discord_state(int *event, int *loading, int *child);
int hos_netplay_peer_pose(int id, NpPose *out, int64_t *at);   /* host/netplay.c */

#define CREATE_FN 0x80392a70ULL
#define TAKE_FN 0x8038fbd0ULL
#define DROP_FN 0x8038fde0ULL
#define DELETE_FN 0x800c6490ULL
#define MANAGER_AT 0x84eb1888ULL
#define DEFAULT_STRING_AT 0x84c9dad0ULL
#define SLOTS (NP_MAX_PLAYERS + 1)   /* (a slot per player id; slot 0 the test actor) */

/* (a slot's block of guest memory: the argument, the name and its text, the handle slot) */
enum { B_ARG = 0x0, B_NAME = 0x100, B_HANDLE = 0x110, B_TEXT = 0x120, B_SIZE = 0x200 };
enum { FREE, ASKED, LIVE, FAILED };

typedef struct {
    uint64_t block, actor;
    int phase, age;
    int64_t asked_at, said_at, failed_at;
    float pos[3], rot[9];   /* (where it is shown now) */
} Slot;
static Slot slots[SLOTS];
static char map_now[96];
static int64_t map_since;

static int ok(uint64_t a, uint64_t n) { return a >= 0x10000 && hos_guest_range(a, n); }   /* (the image's data as well as the heap) */
static uint64_t ld64(uint64_t a) { return ok(a, 8) ? *(const uint64_t *)GP(a) : 0; }
static uint32_t ld32(uint64_t a) { return ok(a, 4) ? *(const uint32_t *)GP(a) : 0; }

/* a game function called with x0..x4 and three zero stack arguments, from a frame of its own below ours */
static uint64_t call5(Ctx *c, uint64_t fn, uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3, uint64_t x4) {
    const A64Fn f = a64_lookup(fn);
    if (!f) return 0;
    const Ctx saved = *c;
    const uint64_t sp = (c->x[31] - 0x200) & ~15ULL;
    for (int i = 0; i < 4; i++) recomp_store64_sp(c, sp + 8 * (uint64_t)i, 0);
    c->x[31] = sp;
    c->x[0] = x0, c->x[1] = x1, c->x[2] = x2, c->x[3] = x3, c->x[4] = x4, c->x[5] = c->x[6] = c->x[7] = 0;
    f(c);
    const uint64_t r = c->x[0];
    *c = saved;
    return r;
}

static void put_pose(uint64_t actor, const float pos[3], const float rot[9]) {
    memcpy(GP(actor + 0x31c), pos, 12), memcpy(GP(actor + 0x328), rot, 36);
    memcpy(GP(actor + 0x358), pos, 12), memcpy(GP(actor + 0x364), rot, 36);
}

static int ask(Ctx *c, Slot *s, int i, const char *name, const float pos[3], const float rot[9]) {
    const uint64_t manager = ld64(MANAGER_AT), dflt = ld64(DEFAULT_STRING_AT);
    if (!manager || (!s->block && !(s->block = hos_region_alloc(B_SIZE, 0x1000)))) return 0;
    const uint64_t b = s->block;
    memset(GP(b), 0, B_SIZE);
    const float scale[3] = {1, 1, 1};
    memcpy(GP(b + B_ARG + 0x0), pos, 12), memcpy(GP(b + B_ARG + 0xc), rot, 36), memcpy(GP(b + B_ARG + 0x30), scale, 12);
    memcpy(GP(b + B_ARG + 0x40), &dflt, 8);
    *(uint8_t *)GP(b + B_ARG + 0x98) = 1;
    snprintf((char *)GP(b + B_TEXT), B_SIZE - B_TEXT, "%s", name);
    const uint64_t text = b + B_TEXT, cap = B_SIZE - B_TEXT;
    memcpy(GP(b + B_NAME), &text, 8), memcpy(GP(b + B_NAME + 8), &cap, 8);
    call5(c, CREATE_FN, manager, b + B_NAME, b + B_ARG, b + B_HANDLE, 1);
    s->phase = ASKED, s->asked_at = hos_now_ns(), s->actor = 0;
    memcpy(s->pos, pos, sizeof s->pos), memcpy(s->rot, rot, sizeof s->rot);
    hos_log("netplay: puppet %d: %s asked for at %.2f %.2f %.2f", i, name, pos[0], pos[1], pos[2]);
    return 1;
}

static void poll_asked(Ctx *c, Slot *s, int i) {
    const uint64_t req = ld64(s->block + B_HANDLE);
    const uint32_t st = req ? ld32(req) & 0xffff : 0;
    const int64_t now = hos_now_ns();
    if (st == 3) {
        s->actor = ld64(req + 8);
        call5(c, TAKE_FN, req, 1, 0, 0, 0);
        memset(GP(s->block + B_HANDLE), 0, 8);
        s->phase = LIVE;
        hos_log("netplay: puppet %d: made after %lld ms", i, (long long)((now - s->asked_at) / 1000000));
    } else if (st == 4 || st == 5 || st == 6 || now - s->asked_at > 10000000000LL) {
        if (st == 4) call5(c, DROP_FN, req, 0, 0, 0, 0);
        s->phase = FAILED, s->failed_at = now;
        hos_log("netplay: puppet %d: not made (request state %u%s)", i, st, st ? "" : ", no answer in 10 s");
    }
}

static int alive(const Slot *s) {
    const uint32_t st = ok(s->actor + 0x2c, 4) ? ld32(s->actor + 0x2c) : 0;
    return ok(s->actor + 0x330, 0x60) && !(st >= 7 && st <= 11);
}

static void drop(Ctx *c, Slot *s, int i, const char *why) {
    if (s->phase == LIVE && alive(s)) call5(c, DELETE_FN, s->actor, 0, 0, 0, 0);
    if (s->phase != FREE) hos_log("netplay: puppet %d: away (%s)", i, why);
    s->phase = FREE, s->actor = 0;
}

/* each frame: toward the newest pose, a third of the way (20 poses a second shown smooth at 60 frames) */
static void ease(Slot *s, const NpPose *p) {
    for (int k = 0; k < 3; k++) s->pos[k] += (p->pos[k] - s->pos[k]) * 0.35f;
    const float d = fabsf(p->pos[0] - s->pos[0]) + fabsf(p->pos[1] - s->pos[1]) + fabsf(p->pos[2] - s->pos[2]);
    if (d > 8.0f) memcpy(s->pos, p->pos, sizeof s->pos);   /* (a warp or a void-out: there at once) */
    memcpy(s->rot, p->rot, sizeof s->rot);
}

/* f_82e16c80's head, the game's equip from the save (x0 an EquipmentUser, +0x18 its actor): 1 for a puppet of ours, made or
   being made, which then wears nothing of this save's (its player's gear is put on it from the network) */
int hos_netplay_equip_skip(Ctx *c) {
    const uint64_t actor = ld64(c->x[0] + 0x18);
    if (!actor) return 0;
    for (int i = 0; i < SLOTS; i++) {
        const Slot *s = &slots[i];
        if (s->phase == LIVE && s->actor == actor) return 1;
        if (s->phase == ASKED && s->block) {
            const uint64_t req = ld64(s->block + B_HANDLE);
            if (req && ld64(req + 8) == actor) return 1;
        }
    }
    return 0;
}

/* the frame's head (f_83b6e300), the game's thread, once a frame */
void hos_netplay_frame(Ctx *c) {
    static int checked;
    static const char *test_name;
    if (!checked) checked = 1, test_name = getenv("HOS_NETPLAY_TEST_ACTOR");
    char map[96] = "";
    int event = 0, loading = 0, child = 1;
    const int in_map = hos_oot_discord_map(map, sizeof map) && hos_oot_discord_state(&event, &loading, &child) && !loading && map[0];
    const int64_t now = hos_now_ns();
    if (!in_map || strcmp(map, map_now)) {   /* (a new map, or none: its actors went with the old one) */
        for (int i = 0; i < SLOTS; i++) slots[i].phase = FREE, slots[i].actor = 0;
        snprintf(map_now, sizeof map_now, "%s", in_map ? map : "");
        map_since = now;
        return;
    }
    float link[3], link_rot[9];
    if (!oot_link_pose(link, link_rot) || now - map_since < 1000000000LL) return;   /* (the map steady a second first) */
    for (int i = 0; i < SLOTS; i++) {
        Slot *s = &slots[i];
        if (s->phase == ASKED) poll_asked(c, s, i);
        if (s->phase == LIVE && !alive(s)) s->phase = FREE, s->actor = 0;   /* (the game deleted it: made again) */
        NpPose p;
        int64_t at = 0;
        int want;
        if (i == 0) {   /* (the test actor) */
            want = test_name && *test_name && now - map_since > 3000000000LL;
            if (want && s->phase == FREE) {
                memcpy(p.pos, link, sizeof p.pos), p.pos[0] += 2.0f, memcpy(p.rot, link_rot, sizeof p.rot);
                ask(c, s, i, test_name, p.pos, p.rot);
            }
            if (s->phase == LIVE) put_pose(s->actor, s->pos, s->rot);
            continue;
        }
        want = hos_netplay_peer_pose(i, &p, &at) && now - at < 2000000000LL;
        if (!want) {
            if (s->phase == LIVE || s->phase == ASKED) drop(c, s, i, "no poses for 2 s");
            if (s->phase == FAILED) s->phase = FREE;
            continue;
        }
        const int age = p.age ? 1 : 0;
        if (s->phase == LIVE && s->age != age) drop(c, s, i, "another age");
        if (s->phase == FAILED && now - s->failed_at > 5000000000LL) s->phase = FREE;
        if (s->phase == FREE) {
            s->age = age;
            ask(c, s, i, age ? "NetPuppet_Child" : "NetPuppet_Adult", p.pos, p.rot);
            continue;
        }
        if (s->phase == LIVE) {
            ease(s, &p);
            put_pose(s->actor, s->pos, s->rot);
            if (now - s->said_at > 5000000000LL) {
                s->said_at = now;
                hos_log("netplay: puppet %d at %.2f %.2f %.2f", i, s->pos[0], s->pos[1], s->pos[2]);
            }
        }
    }
}
