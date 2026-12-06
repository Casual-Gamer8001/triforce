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
   HOS_NETPLAY_TEST_ACTOR=<an actor's name>: one more, of that actor, 2 m beside Link, kept there (a test of the create).

   The animation (minimal data): a puppet runs Link's own AS (AS/Player_<Age>.root.asb), so what it needs is what drives it:
   each slot's command and the AS blackboard its commands read. AS controller ctl = [[[[actor+0x270]+0x40]+0x18]+0x18]:
   slot count at +0x18, slots at +0x20 (0x48 each, the slot's pointer first; its command's name at slot +0x10). Its blackboard
   [ctl+0x40]: the live values by type at +0x10 (7 string pointers), +0x18 (37 ints), +0x28 (100 floats), +0x30 (94 bools),
   +0x38 (a vector), in the same order in every game (the same ASB). A command is played with f_802222a0(request): +0 the
   actor, +8 its name, +0x10 the slot, +0x14 the rate, +0x18 and +0x1c -1, +0x20 skip if the slot plays it already.
   HOS_NETPLAY_LOOPBACK=1: a puppet of Link's age 1.5 m beside him, given his commands and blackboard each frame, and wearing
   what he wears (his gear as it is sent) */
#include "hos.h"
#include "netplay_proto.h"
#include "netplay_anim.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint64_t oot_link_actor(void);
int oot_link_pose(float pos[3], float rot[9]);
int hos_oot_discord_map(char *out, size_t cap);
int hos_oot_discord_state(int *event, int *loading, int *child);
int hos_netplay_peer_pose(int id, float pos[3], float rot[9], int *age, int64_t *at);   /* host/netplay.c */
int hos_netplay_anim_wanted(void);
void hos_netplay_anim_local(const NetAnim *a);
int hos_netplay_peer_anim(int id, NetAnim *out);
int hos_netplay_peer_gear(int id, char out[][64], int kinds);
void hos_netplay_gear_local(const char g[][64], int kinds);
void hos_netplay_save_frame(Ctx *c, int event, int64_t map, uint32_t scene);   /* host/netplay_save.c */
void hos_netplay_autoconnect(void);   /* host/netplay.c: connected again at the start when left connected */
int oot_paused(void);   /* host/radial_menu_game.c: the pause menu open (or the game's own pause before or after it) */

#define CREATE_FN 0x80392a70ULL
#define TAKE_FN 0x8038fbd0ULL
#define DROP_FN 0x8038fde0ULL
#define DELETE_FN 0x800c6490ULL
#define PLAY_FN 0x802222a0ULL
#define SYNC_FN 0x83adec10ULL   /* (ExecuteASSyncPartialAnimation's: actor, from slot, to slot, 0, 0) */
#define EQUIP_FN 0x82e17b20ULL  /* (wear a named piece: EquipmentUser, slot kind, &char *, 2, -1, 1, 0) */
/* (take a piece off: EquipmentUser, its slot less 8 (the slots 8 to 20), 0; 0 refused. The head's (0) first puts the hair back
   as it is without a head piece (f_804d8240), which reads a component of Link's a puppet has not (+0x270, +0x50) and faults
   there; any index from 13 is the head's slot too (its kind 7), with no hair to put back: a puppet's hair was never changed,
   that is the pouch's for Link alone) */
#define UNEQUIP_FN 0x810cceb0ULL
#define UNEQUIP_HEAD 13
#define MANAGER_AT 0x84eb1888ULL
#define DEFAULT_STRING_AT 0x84c9dad0ULL
#define SLOTS (NP_MAX_PLAYERS + 1)   /* (a slot per player id; slot 0 the test actor) */
#define GEAR_PERIOD_NS 250000000LL   /* (the gear read, our Link's and put on each puppet: 4 times a second by the clock, at any frame rate) */

/* (a slot's block of guest memory: the argument, the name and its text, the handle slot) */
enum { B_ARG = 0x0, B_NAME = 0x100, B_HANDLE = 0x110, B_TEXT = 0x120, B_PLAY = 0x200, B_CMDS = 0x300, CMD_CAP = 0x40, CMD_SLOTS = 16,
       GEAR_KINDS = 18, B_GEAR = B_CMDS + CMD_CAP * CMD_SLOTS * 2, B_GEAR_PTRS = B_GEAR + 0x40 * GEAR_KINDS,
       B_SIZE = B_GEAR_PTRS + 8 * GEAR_KINDS };   /* (the commands' names, two buffers a slot in turn; the gear's names and their pointers) */
enum { FREE, ASKED, LIVE, FAILED };

typedef struct {
    uint64_t block, actor;
    int phase, age, cmd_turn[CMD_SLOTS];
    char cmd[CMD_SLOTS][CMD_CAP];   /* (the command last played on each slot) */
    char strs[NA_STRS][NA_STR];     /* (the blackboard's strings last put on it) */
    char worn[GEAR_KINDS][64];      /* (what it was last given to wear, by equip slot kind) */
    int64_t gear_at[GEAR_KINDS];    /* (when each kind was last asked for) */
    int gear_tries[GEAR_KINDS];     /* (asks for the piece now wanted: 3 at most, never an actor made each second for ever) */
    int64_t off_since[GEAR_KINDS];  /* (its player has not worn what it wears since; 0 not) */
    int64_t gear_read_at;           /* (when its player's gear was last put on it) */
    int64_t asked_at, said_at, failed_at;
    float pos[3], rot[9];   /* (where it is shown now) */
} Slot;
static Slot slots[SLOTS];
static char map_now[96];
static int64_t map_since;

static int ok(uint64_t a, uint64_t n) { return a >= 0x10000 && hos_guest_range(a, n); }   /* (the image's data as well as the heap) */
static uint64_t ld64(uint64_t a) { return ok(a, 8) ? *(const uint64_t *)GP(a) : 0; }
static uint32_t ld32(uint64_t a) { return ok(a, 4) ? *(const uint32_t *)GP(a) : 0; }

/* a game function called with x0..x6 (x7 0) and three zero stack arguments, from a frame of its own below ours */
static uint64_t call7(Ctx *c, uint64_t fn, uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3, uint64_t x4, uint64_t x5, uint64_t x6) {
    const A64Fn f = a64_lookup(fn);
    if (!f) return 0;
    const Ctx saved = *c;
    const uint64_t sp = (c->x[31] - 0x200) & ~15ULL;
    for (int i = 0; i < 4; i++) recomp_store64_sp(c, sp + 8 * (uint64_t)i, 0);
    c->x[31] = sp;
    c->x[0] = x0, c->x[1] = x1, c->x[2] = x2, c->x[3] = x3, c->x[4] = x4, c->x[5] = x5, c->x[6] = x6, c->x[7] = 0;
    f(c);
    const uint64_t r = c->x[0];
    *c = saved;
    return r;
}
static uint64_t call5(Ctx *c, uint64_t fn, uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3, uint64_t x4) {
    return call7(c, fn, x0, x1, x2, x3, x4, 0, 0);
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
static void ease(Slot *s, const float pos[3], const float rot[9]) {
    for (int k = 0; k < 3; k++) s->pos[k] += (pos[k] - s->pos[k]) * 0.35f;
    const float d = fabsf(pos[0] - s->pos[0]) + fabsf(pos[1] - s->pos[1]) + fabsf(pos[2] - s->pos[2]);
    if (d > 8.0f) memcpy(s->pos, pos, sizeof s->pos);   /* (a warp or a void-out: there at once) */
    memcpy(s->rot, rot, sizeof s->rot);
}

static uint64_t as_ctl(uint64_t actor) {
    const uint64_t c = ld64(actor + 0x270), a = c ? ld64(c + 0x40) : 0, b = a ? ld64(a + 0x18) : 0;
    return b ? ld64(b + 0x18) : 0;
}
static uint64_t as_slot(uint64_t ctl, int i) {
    const uint32_t n = ld32(ctl + 0x18);
    const uint64_t arr = ld64(ctl + 0x20);
    return i >= 0 && (uint32_t)i < n && arr ? ld64(arr + 0x48 * (uint64_t)i) : 0;
}
static const char *as_command(uint64_t slot) {
    const uint64_t p = ld64(slot + 0x10);
    return p && ok(p, 1) ? (const char *)GP(p) : "";
}

/* an actor's ASB (its component 8, +0x78, +0x10, each checked by its vtable, then +8), 0 none */
static uint64_t asb_of(uint64_t actor) {
    const uint64_t comps = ld64(actor + 0x270), c8 = comps ? ld64(comps + 8 * 8) : 0;
    const uint64_t bind = ld64(c8) == 0x84c7a9a8ULL ? ld64(c8 + 0x78) : 0, res = ld64(bind) == 0x84c49bf0ULL ? ld64(bind + 0x10) : 0;
    const uint64_t a = ld64(res) == 0x84c49eb8ULL ? ld64(res + 8) : 0;
    return a && ok(a, 0x64) && !memcmp(GP(a), "ASB ", 4) ? a : 0;
}
/* the blackboard's counts by type (strings, ints, -, floats, bools, the vector), from the ASB's blackboard section */
static int bb_counts(uint64_t asb, int n[6]) {
    const uint64_t sec = asb + ld32(asb + 0x38);
    if (!asb || !ok(sec, 48)) return 0;
    for (int k = 0; k < 6; k++) n[k] = *(const uint16_t *)GP(sec + 8 * (uint64_t)k);
    return 1;
}

/* an actor's animation now: its slots' commands and its blackboard (0: it has none) */
static int read_anim(uint64_t actor, int age, NetAnim *a) {
    const uint64_t ctl = as_ctl(actor), bb = ctl ? ld64(ctl + 0x40) : 0, asb = asb_of(actor);
    int n[6];
    if (!bb || ld64(bb) != 0x84c49818ULL || !bb_counts(asb, n)) return 0;
    memset(a, 0, sizeof *a);
    a->age = age;
    for (int i = 0; i < NA_SLOTS; i++) {
        const uint64_t sl = as_slot(ctl, i);
        if (sl) snprintf(a->cmd[i], NA_CMD, "%s", as_command(sl));
    }
    a->n_strs = n[0] < NA_STRS ? n[0] : NA_STRS, a->n_ints = n[1] < NA_INTS ? n[1] : NA_INTS;
    a->n_floats = n[3] < NA_FLOATS ? n[3] : NA_FLOATS, a->n_bools = n[4] < NA_BOOLS ? n[4] : NA_BOOLS, a->has_vec = n[5] > 0;
    const uint64_t ps = ld64(bb + 0x10), pi = ld64(bb + 0x18), pf = ld64(bb + 0x28), pb = ld64(bb + 0x30), pv = ld64(bb + 0x38);
    if (pi && ok(pi, 4 * (uint64_t)a->n_ints)) memcpy(a->ints, GP(pi), 4 * (size_t)a->n_ints);
    if (pf && ok(pf, 4 * (uint64_t)a->n_floats)) memcpy(a->floats, GP(pf), 4 * (size_t)a->n_floats);
    if (pb && ok(pb, (uint64_t)a->n_bools)) memcpy(a->bools, GP(pb), (size_t)a->n_bools);
    if (a->has_vec && pv && ok(pv, 12)) memcpy(a->vec, GP(pv), 12);
    for (int i = 0; ps && i < a->n_strs; i++) {
        const uint64_t t = ld64(ps + 8 * (uint64_t)i);
        if (t && ok(t, 1)) snprintf(a->strs[i], NA_STR, "%s", (const char *)GP(t));
    }
    a->valid = 1;
    return 1;
}

/* a blackboard string's text as a pointer into this actor's own ASB pool (the same strings in every game), 0 not there */
static uint64_t pool_string(uint64_t actor, uint64_t bb, const char *text) {
    const uint64_t pool = ld64(bb + 8), asb = asb_of(actor);
    const uint32_t size = asb ? ld32(asb + 0x60) : 0;
    const size_t n = strlen(text) + 1;
    if (!pool || !size || !ok(pool, size)) return 0;
    const char *p = (const char *)GP(pool);
    for (uint32_t i = 1; i + n <= size; i++)
        if (!p[i - 1] && !memcmp(p + i, text, n)) return pool + i;
    return 0;
}

/* a slot's command played on a puppet when it changed (its name kept in the puppet's block while the slot may read it) */
static void play_command(Ctx *c, Slot *s, int slot, const char *name, float rate) {
    if (slot >= CMD_SLOTS || !name[0] || !strncmp(s->cmd[slot], name, CMD_CAP - 1) || strlen(name) >= CMD_CAP) return;
    snprintf(s->cmd[slot], CMD_CAP, "%s", name);
    s->cmd_turn[slot] ^= 1;
    const uint64_t text = s->block + B_CMDS + (uint64_t)(slot * 2 + s->cmd_turn[slot]) * CMD_CAP, req = s->block + B_PLAY;
    snprintf((char *)GP(text), CMD_CAP, "%s", name);
    memset(GP(req), 0, 0x30);
    const float minus1 = -1.0f;
    memcpy(GP(req + 0x0), &s->actor, 8), memcpy(GP(req + 0x8), &text, 8);
    *(int32_t *)GP(req + 0x10) = slot;
    memcpy(GP(req + 0x14), &rate, 4), memcpy(GP(req + 0x18), &minus1, 4), memcpy(GP(req + 0x1c), &minus1, 4);
    call5(c, PLAY_FN, req, 0, 0, 0, 0);
}

/* a player's animation put on their puppet: the commands that changed played, the blackboard written (as many values as the
   puppet's own ASB has), its strings pointed at the puppet's own copies */
static void apply_anim(Ctx *c, Slot *s, const NetAnim *a) {
    const uint64_t ctl = as_ctl(s->actor), bb = ctl ? ld64(ctl + 0x40) : 0;
    int n[6];
    if (!a->valid || !bb || ld64(bb) != 0x84c49818ULL || !bb_counts(asb_of(s->actor), n)) return;
    char was0[CMD_CAP];
    snprintf(was0, sizeof was0, "%s", s->cmd[0]);
    for (int i = 0; i < NA_SLOTS; i++)
        if (a->cmd[i][0]) play_command(c, s, i, a->cmd[i], 1.0f);
    /* (the partial slots with no command of their own follow slot 0, as Link's AI keeps them: synced when slot 0's changed) */
    if (strcmp(was0, s->cmd[0])) {
        const uint32_t count = ld32(ctl + 0x18);
        for (uint32_t i = 1; i < count && i < NA_SLOTS; i++)
            if (!a->cmd[i][0]) call5(c, SYNC_FN, s->actor, 0, i, 0, 0);
    }
    const uint64_t ps = ld64(bb + 0x10), pi = ld64(bb + 0x18), pf = ld64(bb + 0x28), pb = ld64(bb + 0x30), pv = ld64(bb + 0x38);
    const int ni = a->n_ints < n[1] ? a->n_ints : n[1], nf = a->n_floats < n[3] ? a->n_floats : n[3], nb = a->n_bools < n[4] ? a->n_bools : n[4];
    if (pi && ok(pi, 4 * (uint64_t)ni)) memcpy(GP(pi), a->ints, 4 * (size_t)ni);
    if (pf && ok(pf, 4 * (uint64_t)nf)) memcpy(GP(pf), a->floats, 4 * (size_t)nf);
    if (pb && ok(pb, (uint64_t)nb)) memcpy(GP(pb), a->bools, (size_t)nb);
    if (a->has_vec && n[5] > 0 && pv && ok(pv, 12)) memcpy(GP(pv), a->vec, 12);
    const int ns = a->n_strs < n[0] ? a->n_strs : n[0];
    for (int i = 0; ps && i < ns && i < NA_STRS; i++)
        if (strcmp(s->strs[i], a->strs[i])) {
            snprintf(s->strs[i], NA_STR, "%s", a->strs[i]);
            const uint64_t t = a->strs[i][0] ? pool_string(s->actor, bb, a->strs[i]) : 0;
            memcpy(GP(ps + 8 * (uint64_t)i), &t, 8);
        }
}

/* the game's equip slot kind (its 18: 0 Weapon, 1 SubWeapon, 2 ThirdWeapon, 3 Sheath, 4 Quiver, 5 Bow, 6 Shield, 7 to 10 the
   head, upper, lower and hand armor, 11 Tool, 12 SubTool, 13 to 16 the accessories, 17 Extra) of each of the EquipmentUser's
   slots as Link's hold his pieces (seen on young Link: sword 0, shield 4, a head piece 8, the sheath 12, the Ocarina 16, the
   Goron's Bracelet 17, the Stone of Agony 18, the Ocarina's holder 20); -1 one not sent: the hand slots 1 to 3 and 5 to 7 hold
   what is in hand (for later) */
static const int8_t slot_kind[24] = {0, -1, -1, -1, 6, -1, -1, -1, 7, 8, 9, 10, 3, 4, -1, -1, 13, 14, 15, 16, 17, -1, -1, -1};

/* the actor an EquipmentUser slot holds (its slots from +0x20, 0x18 each: +8 a holder, +0x10 the holder's number, -1 none),
   checked as the game's own take-off checks it (f_810cceb0): the holder's number (+0x48) still the slot's, its actor (+0x40)
   not going away (+0x2c 7 to 11); 0 none. An emptied slot keeps its old holder's address, where a holder made later for
   another piece (another slot's, another actor's) may be: read without the number, that piece looks worn in this slot */
static uint64_t slot_actor(uint64_t eu, int k) {
    const uint64_t slot = eu + 0x20 + 0x18 * (uint64_t)k, holder = ld64(slot + 8);
    const uint32_t id = ld32(slot + 0x10);
    if (id == 0xffffffffu || !holder || !ok(holder + 0x40, 0x10) || ld32(holder + 0x48) != id) return 0;
    const uint64_t a = ld64(holder + 0x40);
    const uint32_t st = ok(a + 0x2c, 4) ? ld32(a + 0x2c) : 7;
    return a && !(st >= 7 && st <= 11) ? a : 0;
}

/* what an actor wears: the pieces its EquipmentUser's slots hold, by slot kind (not the save's flags, which keep the other
   age's pieces). Our own Link's (mine): his head's piece and his boots only while their worn flags are set: the game keeps
   a mask, the Lens of Truth or boots taken off in their slot, hidden (host/radial_menu_game.c hos_oot_worn_bits) */
static void read_gear(uint64_t actor, char out[GEAR_KINDS][64], int mine) {
    int hos_oot_worn_bits(void);
    memset(out, 0, (size_t)GEAR_KINDS * 64);
    const uint64_t comps = ld64(actor + 0x270), eu = comps ? ld64(comps + 0x200) : 0;
    const int worn = mine ? hos_oot_worn_bits() : 3;
    for (int k = 0; eu && k < 24; k++) {
        const int kind = slot_kind[k];
        const uint64_t a = kind >= 0 ? slot_actor(eu, k) : 0, name = a ? ld64(a + 0x20) : 0;
        if (!name || !ok(name, 1) || (kind == 7 && !(worn & 1)) || (kind == 9 && !(worn & 2))) continue;
        snprintf(out[kind], 64, "%s", (const char *)GP(name));
    }
}
/* the EquipmentUser slot a slot kind's piece is worn in, -1 none */
static int kind_slot(int kind) {
    for (int k = 0; k < 24; k++)
        if (slot_kind[k] == kind) return k;
    return -1;
}
/* whether an actor's EquipmentUser is putting a piece on now: a request of its own pending (+0x10b0, one a slot kind, until the
   piece is made). The game's dressing takes the other pieces out of their slots meanwhile (the sheath, while a mask or boots
   go on): read then, they would look taken off */
static int dressing(uint64_t actor) {
    const uint64_t comps = ld64(actor + 0x270), eu = comps ? ld64(comps + 0x200) : 0;
    for (int k = 0; eu && k < GEAR_KINDS; k++)
        if (ld64(eu + 0x10b0 + 8 * (uint64_t)k)) return 1;
    return 0;
}
/* the actor the equip call is asked for to wear a piece: the piece's name as its actor reads it (+0x20: its ActorInfo row's
   ActorName), but the Stone of Agony's. Its actors, Armor_Child_AgonyStone and Armor_Adult_AgonyStone, both read as the
   pouch's item Item_AgonyStone, which is another actor (its get-item model): asked for that, a puppet's equip waits for ever */
static const char *equip_name(const char *piece, int child) {
    if (!strcmp(piece, "Item_AgonyStone")) return child ? "Armor_Child_AgonyStone" : "Armor_Adult_AgonyStone";
    return piece;
}

/* a player's gear put on their puppet, 4 times a second (GEAR_PERIOD_NS): each piece its slots do not hold (read back from the
   puppet itself, so a piece the game did not take, as when several are asked for at once, is asked for again) worn with the
   game's equip call, its name kept in the puppet's block, one try a second for each kind; each piece it holds that its player
   no longer wears taken off, one try a second: the game's own take-off for the slots from 8 on (the armor, the boots, the
   sheath, the accessories: UNEQUIP_FN, which the game's dressing from its save calls for a piece no longer in it), else (or
   still on after 3 s) the puppet made again without it */
static void apply_gear(Ctx *c, Slot *s, int id, char (*mine)[64]) {
    static const uint8_t kinds[] = {0, 6, 7, 8, 9, 10, 3, 4, 13, 14, 15, 16, 17};
    char want[GEAR_KINDS][64], has[GEAR_KINDS][64];
    const int64_t now = hos_now_ns();
    if (now - s->gear_read_at < GEAR_PERIOD_NS) return;
    s->gear_read_at = now;
    if (mine) memcpy(want, mine, sizeof want);   /* (the loopback's puppet: our own Link's gear) */
    else if (!hos_netplay_peer_gear(id, want, GEAR_KINDS)) return;
    const uint64_t comps = ld64(s->actor + 0x270), eu = comps ? ld64(comps + 0x200) : 0;
    if (!eu) return;
    read_gear(s->actor, has, 0);
    for (size_t k = 0; k < sizeof kinds; k++) {   /* (a piece its player no longer wears: off) */
        const int kind = kinds[k], slot = kind_slot(kind);
        if (want[kind][0] || !has[kind][0]) {
            s->off_since[kind] = 0;
            continue;
        }
        if (!s->off_since[kind]) s->off_since[kind] = now;
        /* (not before it has been off 0.4 s: the pouch's dressing takes a piece out of its slot for a moment as it makes the
           others again, as when a mask or boots go on, and the sheath would come off and on) */
        if (now - s->off_since[kind] < 400000000LL) continue;
        if (slot >= 8 && slot <= 20 && now - s->off_since[kind] < 3000000000LL) {
            if (now - s->gear_at[kind] < 1000000000LL) continue;
            s->gear_at[kind] = now;
            const uint64_t r = call5(c, UNEQUIP_FN, eu, slot == 8 ? UNEQUIP_HEAD : (uint64_t)(slot - 8), 0, 0, 0);
            hos_log("netplay: puppet %d takes off %s (slot kind %d, returned %#llx)", id, has[kind], kind, (unsigned long long)r);
            s->worn[kind][0] = 0;
        } else if (now - s->off_since[kind] > 1500000000LL) {   /* (no take-off known, or it did not take: made again without it) */
            hos_log("netplay: puppet %d: %s taken off: the puppet is made again without it", id, has[kind]);
            drop(c, s, id, "a piece taken off");
            return;
        }
    }
    for (size_t k = 0; k < sizeof kinds; k++) {
        const int kind = kinds[k];
        if (strcmp(s->worn[kind], want[kind])) s->gear_tries[kind] = 0;   /* (another piece wanted: its own 3 tries) */
        if (!want[kind][0] || !strcmp(want[kind], has[kind]) || now - s->gear_at[kind] < 1000000000LL) continue;
        if (s->gear_tries[kind] >= 3) {
            if (s->gear_tries[kind]++ == 3) hos_log("netplay: puppet %d: %s not taken in slot kind %d after 3 tries: left", id, want[kind], kind);
            continue;
        }
        s->gear_at[kind] = now, s->gear_tries[kind]++;
        const uint64_t text = s->block + B_GEAR + 0x40 * (uint64_t)kind, cell = s->block + B_GEAR_PTRS + 8 * (uint64_t)kind;
        snprintf((char *)GP(text), 0x40, "%s", equip_name(want[kind], s->age));
        memcpy(GP(cell), &text, 8);
        const uint64_t r = call7(c, EQUIP_FN, eu, (uint64_t)kind, cell, 2, (uint64_t)-1, 1, 0);
        if (strcmp(s->worn[kind], want[kind]))
            hos_log("netplay: puppet %d wears %s in slot kind %d (returned %#llx)", id, want[kind], kind, (unsigned long long)r);
        else
            hos_log("netplay: puppet %d: %s again in slot kind %d (the last one was not taken)", id, want[kind], kind);
        snprintf(s->worn[kind], sizeof s->worn[kind], "%s", want[kind]);
    }
}

/* the loopback: the puppet given Link's animation through the network's own form (encoded whole, read back), each frame
   (HOS_NETPLAY_LOOPBACK=1) */
static void loopback(Ctx *c, Slot *s, int age) {
    static NetAnim mine, back, blank;
    const uint64_t link = oot_link_actor();
    if (!link || !read_anim(link, age, &mine)) return;
    uint8_t buf[NP_MAX_PAYLOAD];
    const size_t len = na_encode(&mine, &blank, 1, buf, sizeof buf);
    const int good = len && na_decode(&back, buf, len);
    if (good) apply_anim(c, s, &back);
    static int64_t said;
    if (hos_now_ns() - said > 3000000000LL) {
        said = hos_now_ns();
        hos_log("netplay: loopback: slot 0 '%s' on Link, '%s' on the puppet; %d ints, %d floats, %d bools, %d strings; %zu bytes whole%s",
                mine.cmd[0], as_command(as_slot(as_ctl(s->actor), 0)), mine.n_ints, mine.n_floats, mine.n_bools, mine.n_strs, len,
                good ? "" : ", NOT READ BACK");
    }
}

/* f_82e16c80's head, the game's equip from the save (x0 an EquipmentUser, +0x18 its actor; w1 the slot): 1 for a puppet of
   ours, which then wears nothing of this save's (its player's gear is put on it from the network) */
int hos_netplay_equip_skip(Ctx *c) {
    /* (by its name, +0x20: the dressing runs on the create thread while it is made, before its create request names it) */
    const uint64_t actor = ld64(c->x[0] + 0x18), name = actor ? ld64(actor + 0x20) : 0;
    return name && ok(name, 10) && !memcmp(GP(name), "NetPuppet_", 10);
}

/* the frame's head (f_83b6e300), the game's thread, once a frame */
void hos_netplay_frame(Ctx *c) {
    static int checked;
    static const char *test_name;
    static int loop;
    if (!checked) checked = 1, test_name = getenv("HOS_NETPLAY_TEST_ACTOR"), loop = getenv("HOS_NETPLAY_LOOPBACK") && atoi(getenv("HOS_NETPLAY_LOOPBACK")) == 1;
    hos_netplay_autoconnect();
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
    hos_netplay_save_frame(c, event, map_since, np_scene_id(map_now));
    if (hos_netplay_anim_wanted()) {   /* (our Link's animation, for the network's tick) */
        NetAnim mine;
        const uint64_t me = oot_link_actor();
        if (me && read_anim(me, child ? 1 : 0, &mine)) hos_netplay_anim_local(&mine);
    }
    static int64_t gear_read_at, dressing_since;
    static char g[GEAR_KINDS][64];   /* (our Link's gear as last read: the loopback's puppet wears it too) */
    /* (what our Link wears, for our appearance (host/netplay.c sends it when it changed): read 4 times a second, in play alone,
       not in the pause menu; and not while his EquipmentUser is putting a piece on, but once it has been at it 2 s) */
    if (now - gear_read_at >= GEAR_PERIOD_NS && !oot_paused()) {
        const uint64_t me = oot_link_actor();
        const int busy = me && dressing(me);
        if (!busy) dressing_since = 0;
        else if (!dressing_since) dressing_since = now;
        if (me && (!busy || now - dressing_since > 2000000000LL)) gear_read_at = now, read_gear(me, g, 1), hos_netplay_gear_local(g, GEAR_KINDS);
    }
    for (int i = 0; i < SLOTS; i++) {
        Slot *s = &slots[i];
        if (s->phase == ASKED) poll_asked(c, s, i);
        if (s->phase == LIVE && !alive(s)) s->phase = FREE, s->actor = 0;   /* (the game deleted it: made again) */
        struct { float pos[3], rot[9]; } p;
        int64_t at = 0;
        int want, age = 0;
        if (i == 0) {   /* (the test actor, or the loopback's puppet) */
            int child = 1, ev = 0, ld = 0;
            hos_oot_discord_state(&ev, &ld, &child);
            const char *name = loop ? (child ? "NetPuppet_Child" : "NetPuppet_Adult") : test_name;
            want = name && *name && now - map_since > 3000000000LL;
            if (want && s->phase == FREE) {
                memcpy(p.pos, link, sizeof p.pos), p.pos[0] += loop ? 1.5f : 2.0f, memcpy(p.rot, link_rot, sizeof p.rot);
                memset(s->cmd, 0, sizeof s->cmd), memset(s->strs, 0, sizeof s->strs), memset(s->worn, 0, sizeof s->worn);
                memset(s->gear_at, 0, sizeof s->gear_at), memset(s->gear_tries, 0, sizeof s->gear_tries), memset(s->off_since, 0, sizeof s->off_since);
                ask(c, s, i, name, p.pos, p.rot);
            }
            if (s->phase == LIVE) {
                if (loop) {   /* (beside him wherever he goes, as he faces, and wearing what he wears) */
                    memcpy(s->pos, link, sizeof s->pos), s->pos[0] += 1.5f, memcpy(s->rot, link_rot, sizeof s->rot);
                    s->age = child;
                    loopback(c, s, child);
                    apply_gear(c, s, 0, g);
                    if (s->phase != LIVE) continue;   /* (made again without a piece) */
                }
                put_pose(s->actor, s->pos, s->rot);
            }
            continue;
        }
        want = hos_netplay_peer_pose(i, p.pos, p.rot, &age, &at) && now - at < 2000000000LL;
        if (!want) {
            if (s->phase == LIVE || s->phase == ASKED) drop(c, s, i, "no poses for 2 s");
            if (s->phase == FAILED) s->phase = FREE;
            continue;
        }
        if (s->phase == LIVE && s->age != age) drop(c, s, i, "another age");
        if (s->phase == FAILED && now - s->failed_at > 5000000000LL) s->phase = FREE;
        if (s->phase == FREE) {
            s->age = age;
            memset(s->cmd, 0, sizeof s->cmd), memset(s->strs, 0, sizeof s->strs), memset(s->worn, 0, sizeof s->worn);
            memset(s->gear_at, 0, sizeof s->gear_at), memset(s->gear_tries, 0, sizeof s->gear_tries), memset(s->off_since, 0, sizeof s->off_since);
            ask(c, s, i, age ? "NetPuppet_Child" : "NetPuppet_Adult", p.pos, p.rot);
            continue;
        }
        if (s->phase == LIVE) {
            ease(s, p.pos, p.rot);
            put_pose(s->actor, s->pos, s->rot);
            NetAnim an;
            if (hos_netplay_peer_anim(i, &an)) apply_anim(c, s, &an);
            apply_gear(c, s, i, NULL);
            if (now - s->said_at > 5000000000LL) {
                s->said_at = now;
                hos_log("netplay: puppet %d at %.2f %.2f %.2f", i, s->pos[0], s->pos[1], s->pos[2]);
            }
        }
    }
}
