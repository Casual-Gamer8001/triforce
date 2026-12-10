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

   A puppet per player whose poses come (the server sends them only while we share a place: its maps for either age are one
   scene, netplay_proto.h np_place), of their age, made 1 s after our map is steady, eased toward their newest pose each
   frame, deleted 2 s after their poses stop: a child's puppet in the adult's map and an adult's in the child's. A map change
   takes every puppet with it (the game deletes them) and they are made again in the new one.
   HOS_NETPLAY_TEST_ACTOR=<an actor's name>: one more, of that actor, 2 m beside Link, kept there (a test of the create).

   The animation (minimal data): a puppet runs Link's own AS (AS/Player_<Age>.root.asb), so what it needs is what drives it:
   each slot's command and the AS blackboard its commands read. AS controller ctl = [[[[actor+0x270]+0x40]+0x18]+0x18]:
   slot count at +0x18, slots at +0x20 (0x48 each, the slot's pointer first; its command's name at slot +0x10). Its blackboard
   [ctl+0x40]: the live values by type at +0x10 (7 string pointers), +0x18 (37 ints), +0x28 (100 floats), +0x30 (94 bools),
   +0x38 (a vector), in the same order in every game (the same ASB). A command is played with f_802222a0(request): +0 the
   actor, +8 its name, +0x10 the slot, +0x14 the rate, +0x18 and +0x1c -1, +0x20 skip if the slot plays it already.
   HOS_NETPLAY_LOOPBACK=1: a puppet of Link's age 1.5 m beside him, given his commands and blackboard each frame, and wearing and
   holding what he does (his gear and his hands as they are sent) */
#include "hos.h"
#include "netplay_proto.h"
#include "netplay_anim.h"
#include "../gpu/vk/vk_api.h"   /* (HOS_SHARE_NOTICE) */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint64_t oot_link_actor(void);
int oot_link_pose(float pos[3], float rot[9]);
int hos_oot_discord_map(char *out, size_t cap);
int hos_oot_discord_state(int *event, int *loading, int *child);
int hos_netplay_peer_pose(int id, float pos[3], float rot[9], int *age, int64_t *at);   /* host/netplay.c */
void hos_netplay_peer_hero(int id, char *out, size_t cap);
void hos_netplay_peer_name(int id, char *out, size_t cap);
const char *hos_netplay_char_missing(const char *hero);   /* host/netplay_chars.c */
void hos_netplay_game_free(uint64_t bytes);
int hos_netplay_room_other_age(int child);   /* host/netplay_chars.c */
void hos_save_share_say(int row, const char *text);   /* host/save_share.c: HOS_SHARE_NOTICE, the line at the foot of the screen */
const char *hos_netplay_char_local(void);   /* host/netplay_chars.c */
int hos_netplay_anim_wanted(void);
int hos_netplay_skel_on(void);   /* (host/netplay_skel.c: puppets posed by their players' skeletons, not animations) */
int hos_netplay_skel_bone(int slot, int bone);
void hos_netplay_anim_local(const NetAnim *a);
int hos_netplay_peer_anim(int id, NetAnim *out);
int hos_netplay_peer_gear(int id, char out[][64], int kinds);
void hos_netplay_gear_local(const char g[][64], int kinds);
size_t hos_netplay_peer_hands(int id, uint8_t *out, size_t cap, uint32_t *seq);
void hos_netplay_hands_local(const uint8_t *body, size_t n);
void hos_netplay_save_frame(Ctx *c, int event, int64_t map, uint32_t scene, unsigned variant);   /* host/netplay_save.c */
void hos_netplay_mobs_frame(Ctx *c, int event, int64_t map, uint32_t scene, unsigned variant);   /* host/netplay_mobs.c */
void hos_netplay_shots_frame(Ctx *c, int event, int64_t map, uint32_t scene, unsigned variant);  /* host/netplay_shots.c */
void hos_netplay_breaks_frame(Ctx *c, int event, int64_t map, uint32_t scene, unsigned variant); /* host/netplay_breaks.c */
void hos_netplay_sound_frame(Ctx *c, int event, int64_t map, uint32_t scene, unsigned variant);  /* host/netplay_sound.c */
void hos_netplay_tp_frame(Ctx *c, int event, const char *map_now, int child);                    /* host/netplay_tp.c */
void hos_netplay_shots_forget(void);
void hos_netplay_mobs_beat(void);   /* host/netplay_mobs_hooks.c: the frame's head, for the brain hold's table */
void hos_netplay_mobs_hold_set(const uint64_t *components, size_t n, uint32_t and_mask, uint32_t or_mask);
void hos_netplay_autoconnect(void);   /* host/netplay.c: connected again at the start when left connected */
int oot_paused(void);   /* host/radial_menu_game.c: the pause menu open (or the game's own pause before or after it) */
const char *hos_netplay_char_actor(int slot, int child, const char *hero, int ncols);   /* host/netplay_chars.c */
const char *hos_netplay_char_gear(const char *hero, const char *row);
int hos_netplay_colors_local(int child, NpColor *out, int cap);
int hos_netplay_peer_colors(int id, NpColor *out, int cap);   /* host/netplay.c */
/* (the actor for slot's puppet of that age playing hero: its character's while that is ready, else Link's) */
int hos_netplay_link_changed(void);
/* (the colours a slot's puppet shows: its player's, or for a loopback's puppet our own; with HOS_NETPLAY_TINT_TEST=RRGGBB[,...] (a
   test) each loopback puppet's tunic in its own, in turn: slot 0's first, then the last slots') */
static int slot_colors(int slot, int child, int loop_puppet, NpColor *cols) {
    int n = loop_puppet ? hos_netplay_colors_local(child, cols, NP_LOOK_COLORS_MAX) : hos_netplay_peer_colors(slot, cols, NP_LOOK_COLORS_MAX);
    const char *t = loop_puppet ? getenv("HOS_NETPLAY_TINT_TEST") : NULL;
    const int k = slot == 0 ? 0 : NP_MAX_PLAYERS + 1 - slot;   /* (SLOTS - slot: the loopback puppets' order) */
    unsigned rgb = 0;
    for (int j = 0; t && j < k && t; j++) t = strchr(t, ',') ? strchr(t, ',') + 1 : NULL;
    if (loop_puppet) {   /* (TEST: HOS_NETPLAY_COLORS_<n>=<part>=RRGGBB[,...], loopback puppet n's own colours over ours) */
        char key[32];
        snprintf(key, sizeof key, "HOS_NETPLAY_COLORS_%d", k);
        for (const char *q = getenv(key); q && *q; q = strchr(q, ',') ? strchr(q, ',') + 1 : NULL) {
            const char *eq = strchr(q, '=');
            unsigned v = 0;
            if (!eq || eq - q >= NP_LOOK_PART_MAX || sscanf(eq + 1, "%6x", &v) != 1) continue;
            int j = 0;
            while (j < n && (strncmp(cols[j].part, q, (size_t)(eq - q)) || cols[j].part[eq - q])) j++;
            if (j == n && n < NP_LOOK_COLORS_MAX) memcpy(cols[j].part, q, (size_t)(eq - q)), cols[j].part[eq - q] = 0, n++;
            if (j < n) cols[j].rgb[0] = (uint8_t)(v >> 16), cols[j].rgb[1] = (uint8_t)(v >> 8), cols[j].rgb[2] = (uint8_t)v;
        }
    }
    if (t && sscanf(t, "%6x", &rgb) == 1) {
        int j = 0;
        while (j < n && strcmp(cols[j].part, "kokiri")) j++;
        if (j == n && n < NP_LOOK_COLORS_MAX) n++, snprintf(cols[j].part, sizeof cols[j].part, "kokiri");
        if (j < n) cols[j].rgb[0] = (uint8_t)(rgb >> 16), cols[j].rgb[1] = (uint8_t)(rgb >> 8), cols[j].rgb[2] = (uint8_t)rgb;
    }
    return n;
}
static const char *puppet_actor(int slot, int child, const char *hero, int loop_puppet) {
    if ((!hero || !*hero) && hos_netplay_link_changed()) hero = "link";   /* (our mods change Link: his own, from the game's files) */
    NpColor cols[NP_LOOK_COLORS_MAX];
    const int n = slot_colors(slot, child, loop_puppet, cols);
    const char *a = hos_netplay_char_actor(slot, child, hero, n);
    return a ? a : child ? "NetPuppet_Child" : "NetPuppet_Adult";
}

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
/* (the game's sleep and wake, as Link's EquipmentUser puts what he puts away to sleep (f_82e1d1b0) and wakes what he takes out
   (f_82e1cdb0): an actor's +0x30 keeps why it sleeps, a bit a reason (its low 10). SLEEP_FN(actor, a reason's index) adds one
   (the EquipmentUser's: 0); WAKE_FN(actor, the reasons' bits, &its place) takes them away, and the actor wakes when none is
   left. Its place: the game's transform argument, PLACE_VT, the position at +0x8, the rows at +0x14, the scale at +0x38, +0x50 3) */
#define SLEEP_FN 0x800b9230ULL
#define WAKE_FN 0x800b4f30ULL
#define OWNER_FN 0x809575f0ULL   /* (an actor link resolved, as an aimed weapon finds its owner: the link, an actor or 0, 1) */
#define PLACE_VT 0x84998a58ULL
#define SCALE_ONE_AT 0x83f05008ULL
#define MANAGER_AT 0x84eb1888ULL
#define DEFAULT_STRING_AT 0x84c9dad0ULL
#define SLOTS (NP_MAX_PLAYERS + 1)   /* (a slot per player id; slot 0 the test actor) */
#define GEAR_PERIOD_NS 250000000LL   /* (the gear read, our Link's and put on each puppet: 4 times a second by the clock, at any frame rate) */

/* (a slot's block of guest memory: the argument, the name and its text, the handle slot) */
enum { B_ARG = 0x0, B_NAME = 0x100, B_HANDLE = 0x110, B_TEXT = 0x120, B_PLAY = 0x200, B_CMDS = 0x300, CMD_CAP = 0x40, CMD_SLOTS = 16,
       GEAR_KINDS = 18, B_GEAR = B_CMDS + CMD_CAP * CMD_SLOTS * 2, B_GEAR_PTRS = B_GEAR + 0x40 * GEAR_KINDS,
       B_WAKE = B_GEAR_PTRS + 8 * GEAR_KINDS, B_SIZE = B_WAKE + 0x60 };   /* (the commands' names, two buffers a slot in turn; the gear's
                                                                                names and their pointers; a wake's place) */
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
    uint32_t hands_seq;             /* (its player's hands as last put on it: their appearance's count) */
    int64_t hands_at;               /* (when they were last put on) */
    int64_t hand_at[24];            /* (by EquipmentUser slot: when its piece was last made, woken or put to sleep) */
    int hand_tries[24];             /* (makes of the piece now wanted there: 3 at most) */
    int oc_sent;                    /* (its player's hands have named their Ocarina: a build that sends it) */
    int64_t asked_at, said_at, failed_at;
    float pos[3], rot[9];   /* (where it is shown now) */
    char made_as[40];       /* (the actor asked for: NetPuppet_<Age>, or a character's slot actor) */
    char hero[NP_LOOK_ID_MAX];   /* (the character its player plays: its gear, host/netplay_chars.c) */
    uint64_t pal_sent[4], tint_actor;   /* (the renderer's dye: the palette's place it was last told, the actor and colours its dyes are) */
    uint32_t tint_hash;
} Slot;
static Slot slots[SLOTS];
/* (the actor a puppet wears for a gear row: its character's own, else the row) */
static const char *gear_actor(const Slot *s, const char *row) {
    const char *v = hos_netplay_char_gear(s->hero, row);
    return v ? v : row;
}
static char map_now[96];
static int64_t map_since;
static uint32_t scene_now;     /* (map_now's place's np_scene_id: the network's scene; 0 none) */
static unsigned variant_now;   /* (and its variant of the place, np_place: a one-off is the same map's alone) */
static volatile uint64_t placed[SLOTS][24];   /* (by player and EquipmentUser slot, the pieces their hands put (the sword, the
                                                 shield, the Ocarina): in_table) */
static volatile int held_any;
static float oc_m[SLOTS][12];   /* (and the placement and bone their player's hangs from, as they sent it: the game puts its
                                  worn placement back over a puppet's bind) */
static volatile int oc_bone[SLOTS];
static volatile uint64_t oc_skel[SLOTS][4];   /* (by player, their puppet's Ocarina's parts' skeletons while they play it:
                                                 hos_netplay_piece_place) */
static volatile uint64_t live_actor[SLOTS];   /* (by player, its puppet while it is LIVE: in_table, no_player, any thread) */
void hos_netplay_slot_hero(int slot, char *out, size_t cap) {   /* (host/netplay_skel.c: the character its player plays, "" Link) */
    snprintf(out, cap, "%s", slot >= 0 && slot < SLOTS ? slots[slot].hero : "");
}
int hos_netplay_slot_child(int slot) { return slot >= 0 && slot < SLOTS && slots[slot].age; }   /* (host/netplay_skel.c) */
uint64_t hos_netplay_live_actor(int slot) {   /* (host/netplay_skel.c) */
    return slot >= 0 && slot < SLOTS ? __atomic_load_n(&live_actor[slot], __ATOMIC_RELAXED) : 0;
}
static void let_go(int i) {   /* (a puppet's pieces left to the game again: it went, or another is made) */
    for (int k = 0; k < 24; k++) __atomic_store_n(&placed[i][k], 0, __ATOMIC_RELAXED);
}
static void went(int i) {   /* (a puppet gone, or about to be) */
    let_go(i);
    __atomic_store_n(&live_actor[i], 0, __ATOMIC_RELAXED);
}
/* (host/netplay_mobs.c: a player's puppet while it is LIVE, 0 none: the attacker a hit of theirs names when it is replayed) */
uint64_t hos_netplay_puppet_actor(int id) {
    return id >= 1 && id < SLOTS ? __atomic_load_n(&live_actor[id], __ATOMIC_RELAXED) : 0;
}

static int ok(uint64_t a, uint64_t n) { return a >= 0x10000 && hos_guest_range(a, n); }   /* (the image's data as well as the heap) */
static uint64_t ld64(uint64_t a) { return ok(a, 8) ? *(const uint64_t *)GP(a) : 0; }
static uint32_t ld32(uint64_t a) { return ok(a, 4) ? *(const uint32_t *)GP(a) : 0; }
static uint64_t call5(Ctx *c, uint64_t fn, uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3, uint64_t x4);
/* ((Triforce) the renderer's dye: host/netplay_chars.c) a live puppet's skinning palette's place, told when it
   moves (each of its model's parts' instance +0x1a8, a buffer whose +8 is the palette the frame's draws read; it takes turns with
   another), and its colours as dyes, told when they, its character, its age or its actor change */
int hos_netplay_char_tints(int slot, const char *hero, int child, const NpColor *cols, int ncols);
void hos_netplay_palette_say(int slot, uint64_t at);
static void recolor_frame(Ctx *c, Slot *s, int i, int loop_puppet) {
    if (!s->actor) return;
    const uint64_t model = call5(c, 0x80994de0ULL, s->actor, 0, 0, 0, 0), parts = model && ok(model + 0x28, 8) ? ld64(model + 0x28) : 0;
    const int np = parts ? (int)ld32(model + 0x20) : 0;
    for (int q = 0; q < 4 && q < np; q++) {   /* (each of its model's parts) */
        const uint64_t pk = ok(parts + (uint64_t)q * 8, 8) ? ld64(parts + (uint64_t)q * 8) : 0, inst = pk ? ld64(pk) : 0;
        const uint64_t w = inst && ok(inst + 0x1a8, 8) ? ld64(inst + 0x1a8) : 0, pal = w && ok(w + 8, 8) ? ld64(w + 8) : 0;
        if (pal && pal != s->pal_sent[q]) hos_netplay_palette_say(i, pal), s->pal_sent[q] = pal;
    }
    NpColor cols[NP_LOOK_COLORS_MAX];
    const int n = slot_colors(i, s->age, loop_puppet, cols);
    uint32_t h = 2166136261u;
    for (const char *q = s->hero; *q; q++) h = (h ^ (uint8_t)*q) * 16777619u;
    h = (h ^ (uint32_t)s->age) * 16777619u;
    for (int k = 0; k < n; k++) {
        for (const char *q = cols[k].part; *q; q++) h = (h ^ (uint8_t)*q) * 16777619u;
        for (int x = 0; x < 3; x++) h = (h ^ cols[k].rgb[x]) * 16777619u;
    }
    if (h == s->tint_hash && s->actor == s->tint_actor) return;
    if (!n || hos_netplay_char_tints(i, s->hero, s->age, cols, n) > 0) s->tint_hash = h, s->tint_actor = s->actor;
}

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
    snprintf(s->made_as, sizeof s->made_as, "%s", name);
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
        __atomic_store_n(&live_actor[i], s->actor, __ATOMIC_RELAXED);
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
    went(i);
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
        const char *n = (const char *)GP(name);
        if (!strncmp(n, "NetGear", 7) && n[7] >= '1' && n[7] <= '9' && n[8] == '_') n += 9;   /* (a character's own gear: its row's) */
        snprintf(out[kind], 64, "%s", n);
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
        /* (a character's own piece twice not taken: the game's own the third time, never the last piece left on) */
        const char *row = equip_name(want[kind], s->age);
        snprintf((char *)GP(text), 0x40, "%s", s->gear_tries[kind] >= 3 ? row : gear_actor(s, row));
        memcpy(GP(cell), &text, 8);
        const uint64_t r = call7(c, EQUIP_FN, eu, (uint64_t)kind, cell, 2, (uint64_t)-1, 1, 0);
        if (strcmp(s->worn[kind], want[kind]))
            hos_log("netplay: puppet %d wears %s in slot kind %d (returned %#llx)", id, want[kind], kind, (unsigned long long)r);
        else
            hos_log("netplay: puppet %d: %s again in slot kind %d (the last one was not taken)", id, want[kind], kind);
        snprintf(s->worn[kind], sizeof s->worn[kind], "%s", want[kind]);
    }
}

/* (Triforce) What is in hand. Link's pieces hang from his bones: a piece's first component has the bone's index in the top half
   of +0x138 and the piece's placement from that bone at +0x140 (a 3x4; drawn, the sword hangs from his hand's bone unturned). What
   he takes out sleeps while it is put away (its slot's number -1) and is woken in his hand. His EquipmentUser does this from his
   own actions alone: a puppet playing the same animation keeps its sword where it was made, on its back. So each awake piece of
   the hand slots is sent with the appearance (NP_APPEAR_HANDS: its bone, its placement when not unturned at it, and the name of
   what was taken out). A puppet's sword and shield are hung the same way (and the game's placing of a put-away piece is left
   undone for them: placed); what was taken out is made (hand_make: the Deku Stick, the Megaton Hammer) and held as the game
   holds Link's (hold), so its EquipmentUser hangs it in the hand itself, and put away again when its player puts it away */
static const uint8_t hand_slots[] = {0, 1, 2, 3, 4, 5, 6, 7};   /* (the sword's 0, the shield's 4; what is taken out 1 to 3, 5 to 7) */
/* (the Ocarina, worn in slot 16 (slot_kind): played, Link's EquipmentUser hangs it from his hands' bones as he plays (Amber,
   12-07: a puppet's player playing it is to be seen with it). Sent with the hands while it is awake, its bone and placement as the
   sword's; a puppet's is woken and hung the same way, and put to sleep again when its player's is no longer awake) */
#define OCARINA_SLOT 16
static const float unturned[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
static int hand_item(int slot) { return slot != 0 && slot != 4; }   /* (asleep while put away; the sword and the shield never) */
/* the equip slot kind a hand slot's piece is made with on a puppet; -1 none, such a piece is only woken and hung if the puppet
   has it. Slot 1's (kind 1: the Deku Stick, the Megaton Hammer) and slot 3's (kind 5: the Slingshot, the Bow, the Hookshot) */
static int hand_make(int slot) { return slot == 1 ? 1 : slot == 3 ? 5 : -1; }
/* the component of a hand item that says whether it is held (+0x98 bit 0, +0x9c 1) or put away (+0x9c 2), as the EquipmentUser's
   frame reads it (f_8022ec80): slot 3's (what is aimed: the Slingshot, the Bow, the Hookshot) at comps +0x180, the others' +0x458 */
static uint64_t hold_comp(uint64_t a, int slot) {
    const uint64_t comps = ld64(a + 0x270);
    return comps ? ld64(comps + (slot == 3 ? 0x180 : 0x458)) : 0;
}
static void row_name(uint64_t a, char out[48]) {   /* (a piece's ActorInfo row, +0x260: Weapon_DekuStick; its actor's +0x20 Item_DekuStick) */
    const uint64_t p = ld64(a + 0x260);
    int i = 0;
    for (; p && i < 47 && ok(p + (uint64_t)i, 1) && *(const char *)GP(p + (uint64_t)i); i++) out[i] = *(const char *)GP(p + (uint64_t)i);
    out[i] = 0;
    /* (a character's own gear, NetGear<v>_<row>: its row's, host/netplay_chars.c) */
    if (!strncmp(out, "NetGear", 7) && out[7] >= '1' && out[7] <= '9' && out[8] == '_') memmove(out, out + 9, strlen(out + 9) + 1);
}
static uint64_t bind_of(uint64_t a) {   /* (a piece's first component's bind: +0x138 the bone, +0x140 the placement) */
    const uint64_t c0 = ld64(ld64(a + 0x270));
    return c0 && ok(c0 + 0x138, 0x38) ? c0 + 0x138 : 0;
}

/* a placing's start (host/netplay_skel.c, the world pass's forms, before the mirror's: x0 the thing's skeleton, x1 its base), any
   thread: a puppet's Ocarina while its player plays it placed from its bind (its bone's place, its placement), as our Link's is.
   Its own placing keeps it as put away whatever bone it hangs from (it has no player's action of playing): the worn placement at
   the hand's bone. Not in the mirror's own placing of it (its reflection of this base, host/oot_right_handed.c) */
static uint64_t first_skeleton(Ctx *c, uint64_t actor, float origin[3]);
static int bone_world(uint64_t skel, int bone, const float origin[3], double w[3][4]);
int *oot_rh_placing(void);   /* host/oot_right_handed.c: this thread's own run of a placing under way */
void hos_netplay_piece_place(Ctx *c) {
    const uint64_t sk = c->x[0], base = c->x[1];
    if (!sk || !base) return;
    int i = 0, hit = 0;
    for (; i < SLOTS && !hit; i++)
        for (int q = 0; q < 4 && !hit; q++) hit = __atomic_load_n(&oc_skel[i][q], __ATOMIC_RELAXED) == sk;
    if (hit) i--;
    else i = SLOTS;
    if (i == SLOTS || *oot_rh_placing()) return;
    const uint64_t p = __atomic_load_n(&live_actor[i], __ATOMIC_RELAXED), a = __atomic_load_n(&placed[i][OCARINA_SLOT], __ATOMIC_RELAXED);
    const uint64_t bind = a ? bind_of(a) : 0;
    float o1[3], o2[3];
    double H[3][4];
    const uint64_t psk = p && bind ? first_skeleton(c, p, o1) : 0;
    if (!psk || oc_bone[i] < 0 || !first_skeleton(c, a, o2) || !bone_world(psk, oc_bone[i], o1, H) || !ok(base, 64)) return;
    const float *m = oc_m[i];   /* (rows of its 3x4, as its player sent it) */
    float *b = (float *)GP(base);   /* (columns of 4, the place last; relative to the thing's own origin) */
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 4; k++) {
            double v = k == 3 ? H[r][3] - o2[r] : 0;
            for (int q = 0; q < 3; q++) v += H[r][q] * m[q * 4 + k];
            b[k * 4 + r] = (float)v;
        }
}

/* our Link's hands as the appearance's section: u8 count, then {u8 slot, u8 flags (1 a placement follows, 2 a name), u16 the bone,
   [12 s16: the placement, in 1/4096], [u8 length, the name]} each */
/* (a model's first part's skeleton and its instance's origin, for its bones' places in the world: 0 none) */
static uint64_t first_skeleton(Ctx *c, uint64_t actor, float origin[3]) {
    const uint64_t model = actor ? call5(c, 0x80994de0ULL, actor, 0, 0, 0, 0) : 0;
    if (!model || !ok(model + 0x28, 8) || ld32(model + 0x20) < 1) return 0;
    const uint64_t parts = ld64(model + 0x28), pk = parts ? ld64(parts) : 0, inst = pk ? ld64(pk) : 0;
    if (!inst || !ok(inst + 0x2d0, 12) || !ok(inst + 0xf8, 8)) return 0;
    memcpy(origin, GP(inst + 0x2d0), 12);
    return ld64(inst + 0xf8);
}
/* (a bone's place in the world: its world entry's columns (16 bytes apart), its instance's origin added; rows of a 3x4) */
static int bone_world(uint64_t skel, int bone, const float origin[3], double w[3][4]) {
    const uint64_t worlds = skel && ok(skel + 0x20, 8) ? ld64(skel + 0x20) : 0;
    if (!worlds || !ok(worlds + (uint64_t)bone * 64, 64)) return 0;
    const float *e = (const float *)GP(worlds + (uint64_t)bone * 64);
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 4; k++) w[r][k] = e[k * 4 + r] + (k == 3 ? origin[r] : 0);
    return 1;
}
static size_t read_hands(uint64_t actor, uint8_t *out, size_t cap) {
    const uint64_t comps = ld64(actor + 0x270), eu = comps ? ld64(comps + 0x200) : 0;
    size_t n = 1;
    out[0] = 0;
    for (size_t i = 0; eu && i < sizeof hand_slots; i++) {
        const int k = hand_slots[i];
        const uint64_t a = slot_actor(eu, k), bind = a ? bind_of(a) : 0;
        if (!bind || ld32(a + 0x2c) != 4) continue;   /* (awake ones: what is put away sleeps) */
        float m[12];
        char name[48] = "";
        memcpy(m, GP(bind + 8), sizeof m);
        int moved = 0;
        for (int j = 0; j < 12; j++) moved |= fabsf(m[j] - unturned[j]) > 1.0f / 8192;
        if (hand_item(k)) row_name(a, name);
        const size_t nl = strlen(name);
        if (n + 4 + (moved ? 24 : 0) + (nl ? 1 + nl : 0) > cap) break;
        const uint16_t bone = (uint16_t)(ld32(bind) >> 16);
        out[n++] = (uint8_t)k, out[n++] = (uint8_t)((moved ? 1 : 0) | (nl ? 2 : 0)), out[n++] = (uint8_t)bone, out[n++] = (uint8_t)(bone >> 8);
        for (int j = 0; moved && j < 12; j++) {
            const float v = m[j] * 4096.0f;
            const int16_t q = (int16_t)(v > 32767.0f ? 32767 : v < -32767.0f ? -32767 : lrintf(v));
            out[n++] = (uint8_t)q, out[n++] = (uint8_t)((uint16_t)q >> 8);
        }
        if (nl) out[n++] = (uint8_t)nl, memcpy(out + n, name, nl), n += nl;
        out[0]++;
    }
    {   /* (the Ocarina while it is awake: its bone and placement, no name) */
        const uint64_t a = eu ? slot_actor(eu, OCARINA_SLOT) : 0, bind = a ? bind_of(a) : 0;
        if (bind && ld32(a + 0x2c) == 4 && n + 4 + 24 <= cap) {
            float m[12];
            memcpy(m, GP(bind + 8), sizeof m);
            int moved = 0;
            for (int j = 0; j < 12; j++) moved |= fabsf(m[j] - unturned[j]) > 1.0f / 8192;
            const uint16_t bone = (uint16_t)(ld32(bind) >> 16);
            out[n++] = OCARINA_SLOT, out[n++] = (uint8_t)(moved ? 1 : 0), out[n++] = (uint8_t)bone, out[n++] = (uint8_t)(bone >> 8);
            for (int j = 0; moved && j < 12; j++) {
                const float v = m[j] * 4096.0f;
                const int16_t q = (int16_t)(v > 32767.0f ? 32767 : v < -32767.0f ? -32767 : lrintf(v));
                out[n++] = (uint8_t)q, out[n++] = (uint8_t)((uint16_t)q >> 8);
            }
            out[0]++;
        }
    }
    return n;
}

typedef struct { int on; uint16_t bone; float m[12]; char name[48]; } HandWant;
static int hands_parse(const uint8_t *b, size_t n, HandWant w[24]) {
    memset(w, 0, sizeof(HandWant) * 24);
    size_t at = 1;
    for (int e = 0; n && e < b[0]; e++) {
        if (at + 4 > n) return 0;
        const uint8_t k = b[at], fl = b[at + 1];
        HandWant h = {1, (uint16_t)(b[at + 2] | b[at + 3] << 8), {0}, ""};
        memcpy(h.m, unturned, sizeof h.m);
        at += 4;
        if (fl & 1) {
            if (at + 24 > n) return 0;
            for (int j = 0; j < 12; j++) h.m[j] = (float)(int16_t)(b[at + 2 * j] | b[at + 2 * j + 1] << 8) / 4096.0f;
            at += 24;
        }
        if (fl & 2) {
            if (at + 1 > n || at + 1 + b[at] > n) return 0;
            const size_t l = b[at] < 47 ? b[at] : 47;
            memcpy(h.name, b + at + 1, l), h.name[l] = 0;
            at += 1 + (size_t)b[at];
        }
        if (k < 24) w[k] = h;
    }
    return n > 0;
}

/* a puppet's piece woken (from all its reasons; the EquipmentUser's alone, 1, when it reads none), at its own place */
static void wake(Ctx *c, Slot *s, uint64_t a, uint32_t why) {
    const uint64_t p = s->block + B_WAKE, vt = PLACE_VT;
    if (!ok(a + 0x31c, 0x30)) return;
    memset(GP(p), 0, 0x60);
    memcpy(GP(p), &vt, 8), memcpy(GP(p + 0x8), GP(a + 0x31c), 12), memcpy(GP(p + 0x14), GP(a + 0x328), 36);
    if (ok(SCALE_ONE_AT, 12)) memcpy(GP(p + 0x38), GP(SCALE_ONE_AT), 12);
    *(uint8_t *)GP(p + 0x50) = 3;
    call5(c, WAKE_FN, a, why ? why : 1, p, 0, 0);
}

/* (the sword and shield of the puppets that their players' hands put, by player and hand slot (0 none), read from any thread by
   the hook: a puppet has no actions of its own, so its sword's or shield's attach component would place it as put away each
   frame whatever bone it hangs from (f_802370a0); those are placed by the network alone. Link's own pieces are never in it. A
   piece the game deleted since (a sword swapped while the puppet stays) keeps its address here until the next put, a quarter
   second at most: one is taken only while it is still in that puppet's hand slot (slot_actor: the slot's id and its holder's
   agree), so an actor made since at a freed piece's address is never left unplaced) */
static int in_table(volatile uint64_t (*t)[24], uint64_t a) {
    if (!a || !__atomic_load_n(&held_any, __ATOMIC_RELAXED)) return 0;
    for (int i = 0; i < SLOTS; i++)
        for (int k = 0; k < 24; k++)
            if (__atomic_load_n(&t[i][k], __ATOMIC_RELAXED) == a) {
                const uint64_t p = __atomic_load_n(&live_actor[i], __ATOMIC_RELAXED), cp = p ? ld64(p + 0x270) : 0,
                               eu = cp ? ld64(cp + 0x200) : 0;
                if (eu && slot_actor(eu, k) == a) return 1;   /* (else stale: the address may be another puppet's piece now) */
            }
    return 0;
}
/* f_802370a0's head (nx2/oot_patches.py), any thread: x0 a piece's attach component, +0x18 its piece. 1: a puppet's sword or
   shield its player holds or carries, left where the network hung it */
int hos_netplay_place_skip(Ctx *c) {
    const uint64_t comp = c->x[0];
    return comp && ok(comp + 0x18, 8) && in_table(placed, ld64(comp + 0x18));
}

/* What is aimed asks its owner what item is in use: the owner's player component (comps +0x358, f_8084acc0) at +0x7d8, which a
   puppet has not. The Slingshot's update (f_82deee60) reads it with no check and faulted on a puppet; the Bow's does not. Its head
   (nx2/oot_patches.py), any thread, x0 the weapon's component: 1 when its owner, found as it finds it (OWNER_FN, an actor link),
   has no player component. Then it takes the game's own path for an owner with no item in use (f_82df1720). Asked only while a
   puppet is LIVE (none: 0 at once) */
static int no_player(Ctx *c, uint64_t link, uint64_t x1) {
    int any = 0;
    for (int i = 0; i < SLOTS && !any; i++) any = __atomic_load_n(&live_actor[i], __ATOMIC_RELAXED) != 0;
    if (!any || !ok(link + 0x10, 4) || ld32(link + 0x10) == 0xffffffffu) return 0;   /* (no owner: the game's own path) */
    const uint64_t owner = call5(c, OWNER_FN, link, x1, 1, 0, 0), cp = owner ? ld64(owner + 0x270) : 0;
    return owner && ok(owner + 0x270, 8) && (!cp || !ld64(cp + 0x358));
}
int hos_netplay_sling_skip(Ctx *c) {   /* (f_82deee60: its owner's link at x0 + 0x20, asked with the Slingshot, +0x18) */
    const uint64_t comp = c->x[0];
    return comp && ok(comp + 0x18, 0x20) && no_player(c, comp + 0x20, ld64(comp + 0x18));
}
/* (a Hookshot's or Longshot's component's frame (f_82e57c30, f_82e57cb0, f_82e57eb0, f_82e58080, f_82e58600) reads its owner's
   player component in many places with no check. At their heads (nx2/oot_patches.py), any thread, x0 the component: 1 when its
   owner (the Hookshot's comps +0x1d8, its link at +0x20) has none, a puppet; then that frame is not run. Letting go of the owner
   instead runs the game's own paths for one with no owner, which put it away each frame (its hold component's +0x9c 0): the
   EquipmentUser then never hangs it in the hand. Asked only while a puppet is LIVE) */
int hos_netplay_hookshot_skip(Ctx *c) {
    const uint64_t comp = c->x[0], w = comp && ok(comp + 0x18, 8) ? ld64(comp + 0x18) : 0, cp = w ? ld64(w + 0x270) : 0,
                   lc = cp ? ld64(cp + 0x1d8) : 0;
    return lc && no_player(c, lc + 0x20, 0);
}

/* an item a puppet's player holds, or has put away, as the game's own state says it for Link's: its hold component (hold_comp:
   +0x98 bits 0 and 1 set and +0x9c 1 held; +0x9c 2 put away), which the EquipmentUser's frame reads (f_8022ec80: held, it hangs
   the item in the hand), and its slot's record in the EquipmentUser (+0x4b0, 0xa8 a slot: +0xa0 bit 11, put away), which its
   item component reads (f_8023b950: put away, back to sleep, each frame); +0xa4 1 while held, else the piece is not drawn (its
   player's actions set it on Link) */
static void hold(uint64_t eu, int k, uint64_t a, int on) {
    const uint64_t hc = hold_comp(a, k), rec = eu + 0x4b0 + 0xa8 * (uint64_t)k + 0xa0;
    if (ok(rec + 4, 4) && ld32(rec + 4) != (uint32_t)(on ? 1 : 0)) {
        const uint32_t shown = on ? 1 : 0;
        memcpy(GP(rec + 4), &shown, 4);
    }
    if (hc && ok(hc + 0x98, 8)) {
        const uint8_t f = *(const uint8_t *)GP(hc + 0x98), to = on ? (uint8_t)(f | 3) : (uint8_t)(f & ~2);
        const uint32_t st = on ? 1 : 2;
        if (f != to) *(uint8_t *)GP(hc + 0x98) = to;
        if (ld32(hc + 0x9c) != st) memcpy(GP(hc + 0x9c), &st, 4);
    }
    if (ok(rec, 4)) {
        const uint32_t r = ld32(rec), to = on ? r & ~0x800u : r | 0x800u;
        if (r != to) memcpy(GP(rec), &to, 4);
    }
}

/* a player's hands put on their puppet: their sword and shield hung from the same bones the same way (and placed), what they
   took out made first when it may be (one try a second, 3 a take-out), held as the game holds Link's (woken, one try a quarter
   second), and what they put away let go and asleep */
static void apply_hands(Ctx *c, Slot *s, int id, const uint8_t *b, size_t n) {
    HandWant w[24];
    const uint64_t comps = ld64(s->actor + 0x270), eu = comps ? ld64(comps + 0x200) : 0;
    if (!eu || !hands_parse(b, n, w)) return;
    const int64_t now = hos_now_ns();
    for (size_t i = 0; i < sizeof hand_slots; i++) {
        const int k = hand_slots[i], item = hand_item(k);
        const HandWant *h = &w[k];
        const uint64_t a = slot_actor(eu, k), bind = a ? bind_of(a) : 0;
        char name[48] = "";
        if (a && item) row_name(a, name);
        const int same = a && (!item || !strcmp(name, h->name));
        __atomic_store_n(&placed[id][k], h->on && same && !item && bind ? a : 0, __ATOMIC_RELAXED);
        if (h->on && same && !item && bind) __atomic_store_n(&held_any, 1, __ATOMIC_RELAXED);
        if (!item) {   /* (the sword, the shield: hung as their player's) */
            if (!h->on || !bind) continue;
            const int bone = hos_netplay_skel_bone(id, h->bone);   /* (their bone in its own rig, by name: another rig's numbers differ) */
            if (bone < 0) continue;
            const uint32_t was = ld32(bind), to = (uint32_t)bone << 16 | (was & 0xffff);
            if (was != to) memcpy(GP(bind), &to, 4);
            if (memcmp(GP(bind + 8), h->m, sizeof h->m)) memcpy(GP(bind + 8), h->m, sizeof h->m);
            continue;
        }
        if (!h->on) {
            s->hand_tries[k] = 0;
            if (!a) continue;
            hold(eu, k, a, 0);
            if (ld32(a + 0x2c) == 4 && !(ld32(a + 0x30) & 1) && now - s->hand_at[k] >= 250000000LL) {
                s->hand_at[k] = now;
                call5(c, SLEEP_FN, a, 0, 0, 0, 0);
            }
            continue;
        }
        if (!same) {
            const int kind = hand_make(k);
            if (kind < 0 || !h->name[0] || s->hand_tries[k] >= 3 || now - s->hand_at[k] < 1000000000LL) continue;
            s->hand_at[k] = now, s->hand_tries[k]++;
            const uint64_t text = s->block + B_GEAR + 0x40 * (uint64_t)kind, cell = s->block + B_GEAR_PTRS + 8 * (uint64_t)kind;
            snprintf((char *)GP(text), 0x40, "%s", gear_actor(s, h->name));
            memcpy(GP(cell), &text, 8);
            const uint64_t r = call7(c, EQUIP_FN, eu, (uint64_t)kind, cell, 2, (uint64_t)-1, 1, 0);
            hos_log("netplay: puppet %d takes out %s (slot %d, returned %#llx)", id, h->name, k, (unsigned long long)r);
            continue;
        }
        hold(eu, k, a, 1);   /* (then the EquipmentUser hangs it in the hand, as Link's) */
        const uint32_t why = ld32(a + 0x30) & 0x3ff;
        if ((why || ld32(a + 0x2c) == 6) && now - s->hand_at[k] >= 250000000LL) s->hand_at[k] = now, wake(c, s, a, why);
        const int bone = bind ? hos_netplay_skel_bone(id, h->bone) : -1;   /* (their bone in its own rig, by name) */
        if (bone >= 0) {   /* (and from its player's bone: the hammer hangs from his other hand) */
            const uint32_t was = ld32(bind), to = (uint32_t)bone << 16 | (was & 0xffff);
            if (was != to) memcpy(GP(bind), &to, 4);
            if (memcmp(GP(bind + 8), h->m, sizeof h->m)) memcpy(GP(bind + 8), h->m, sizeof h->m);
        }
    }
    {   /* (the Ocarina: awake and hung as its player's while theirs is awake; asleep again after, once its player's build sent it) */
        const HandWant *h = &w[OCARINA_SLOT];
        const uint64_t a = slot_actor(eu, OCARINA_SLOT), bind = a ? bind_of(a) : 0;
        if (h->on) s->oc_sent = 1;
        __atomic_store_n(&placed[id][OCARINA_SLOT], h->on && bind ? a : 0, __ATOMIC_RELAXED);
        if (h->on && bind) memcpy(oc_m[id], h->m, sizeof oc_m[id]);
        {
            const uint64_t model = h->on && bind ? call5(c, 0x80994de0ULL, a, 0, 0, 0, 0) : 0;
            const uint64_t parts = model && ok(model + 0x28, 8) ? ld64(model + 0x28) : 0;
            const int np = parts ? (int)ld32(model + 0x20) : 0;
            for (int q = 0; q < 4; q++) {
                const uint64_t pk = q < np && ok(parts + (uint64_t)q * 8, 8) ? ld64(parts + (uint64_t)q * 8) : 0, inst = pk ? ld64(pk) : 0;
                __atomic_store_n(&oc_skel[id][q], inst && ok(inst + 0xf8, 8) ? ld64(inst + 0xf8) : 0, __ATOMIC_RELAXED);
            }
        }
        if (h->on && bind) {
            __atomic_store_n(&held_any, 1, __ATOMIC_RELAXED);
            const uint32_t why = ld32(a + 0x30) & 0x3ff;
            if ((why || ld32(a + 0x2c) == 6) && now - s->hand_at[OCARINA_SLOT] >= 250000000LL) s->hand_at[OCARINA_SLOT] = now, wake(c, s, a, why);
            const int bone = hos_netplay_skel_bone(id, h->bone);   /* (their bone in its own rig, by name) */
            oc_bone[id] = bone;   /* (hos_netplay_piece_place) */
            if (bone >= 0) {
                const uint32_t was = ld32(bind), to = (uint32_t)bone << 16 | (was & 0xffff);
                if (was != to) memcpy(GP(bind), &to, 4);
                if (memcmp(GP(bind + 8), h->m, sizeof h->m)) memcpy(GP(bind + 8), h->m, sizeof h->m);
            }
        } else if (a && s->oc_sent && ld32(a + 0x2c) == 4 && !(ld32(a + 0x30) & 1) && now - s->hand_at[OCARINA_SLOT] >= 250000000LL) {
            s->hand_at[OCARINA_SLOT] = now;
            call5(c, SLEEP_FN, a, 0, 0, 0, 0);
        }
    }
}
/* (on each new appearance of its player's, and again a quarter second on: a piece made again since is hung again) */
static void put_hands(Ctx *c, Slot *s, int id, const uint8_t *b, size_t n, uint32_t seq) {
    const int64_t now = hos_now_ns();
    if (seq == s->hands_seq && now - s->hands_at < GEAR_PERIOD_NS) return;
    s->hands_seq = seq, s->hands_at = now;
    apply_hands(c, s, id, b, n);
}

/* HOS_NETPLAY_HANDS_PROBE=1 (the lab's): an actor's Ocarina and its holder (slots 16 and 20) as they change: the piece, its state
   and sleep reasons, the bone it hangs from and its placement's first row (who: 0 our Link, 1 the loopback's puppet) */
static void probe_ocarina(int who, uint64_t actor) {
    static char was[2][2][160];
    const uint64_t comps = actor ? ld64(actor + 0x270) : 0, eu = comps ? ld64(comps + 0x200) : 0;
    static const int ks[2] = {OCARINA_SLOT, 20};
    for (int j = 0; j < 2; j++) {
        const uint64_t a = eu ? slot_actor(eu, ks[j]) : 0, bind = a ? bind_of(a) : 0, name = a ? ld64(a + 0x20) : 0;
        char line[160];
        float m[3] = {0, 0, 0};
        if (bind) memcpy(m, GP(bind + 8), sizeof m);
        if (!a) snprintf(line, sizeof line, "none");
        else
            snprintf(line, sizeof line, "%s, state %u, sleep %#x, bone %u, placement %.3f %.3f %.3f", name && ok(name, 1) ? (const char *)GP(name) : "?",
                     ld32(a + 0x2c), ld32(a + 0x30) & 0x3ff, bind ? ld32(bind) >> 16 : 0, m[0], m[1], m[2]);
        if (strcmp(line, was[who][j])) {
            hos_log("netplay: hands probe: %s's slot %d: %s", who ? "the loopback's puppet" : "our Link", ks[j], line);
            snprintf(was[who][j], sizeof was[who][j], "%s", line);
        }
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
    static int checked, hands_probe;
    static const char *test_name, *ghost;
    static int loop;
    if (!checked) checked = 1, test_name = getenv("HOS_NETPLAY_TEST_ACTOR"), loop = getenv("HOS_NETPLAY_LOOPBACK") && atoi(getenv("HOS_NETPLAY_LOOPBACK")) == 1,
                  ghost = getenv("HOS_NETPLAY_GHOST"),   /* (=<character>: the loopback's puppet plays it, netplay_chars.c) */
                  hands_probe = getenv("HOS_NETPLAY_HANDS_PROBE") && atoi(getenv("HOS_NETPLAY_HANDS_PROBE")) == 1;
    hos_netplay_mobs_beat();
    hos_netplay_autoconnect();
    char map[96] = "";
    int event = 0, loading = 0, child = 1;
    const int in_map = hos_oot_discord_map(map, sizeof map) && hos_oot_discord_state(&event, &loading, &child) && !loading && map[0];
    const int64_t now = hos_now_ns();
    if (!in_map || strcmp(map, map_now)) {   /* (a new map, or none: its actors went with the old one) */
        for (int i = 0; i < SLOTS; i++) slots[i].phase = FREE, slots[i].actor = 0, went(i);
        hos_netplay_mobs_hold_set(NULL, 0, ~0u, 0);   /* (no enemy held: their components went too) */
        hos_netplay_shots_forget();   /* (no copy's blast nor enemy's Life known: the same) */
        snprintf(map_now, sizeof map_now, "%s", in_map ? map : "");
        char place[96];
        variant_now = np_place(map_now, place, sizeof place), scene_now = in_map ? np_scene_id(place) : 0;
        map_since = now;
        return;
    }
    float link[3], link_rot[9];
    if (!oot_link_pose(link, link_rot) || now - map_since < 1000000000LL) return;   /* (the map steady a second first) */
    {   /* (the game's own memory left, once a second: its root heap, a sead heap (+0x20 its name, vtable +0x80 its free size, as
           host/oot_heap_retry.c reads them) at the place it has had in every run seen; anything else there and it is not known,
           ~0, and a character's puppet is made on the PC's RAM alone (host/netplay_chars.c room_for)) */
        static int64_t free_at;
        static int said;
        if (now - free_at >= 1000000000LL) {
            free_at = now;
            const uint64_t heap = 0x7fffff0020ULL, name = ld64(heap + 0x20), fn = ld64(ld64(heap) + 0x80);
            const int is_root = name && ok(name, 22) && !memcmp(GP(name), "NinVirtualAddressHeap", 22) && fn && a64_lookup(fn);
            hos_netplay_game_free(is_root ? call5(c, fn, heap, 0, 0, 0, 0) : ~0ULL);
            if (!is_root && !said++) hos_log("netplay: the game's root heap is not where it was: its free memory not known");
        }
    }
    hos_netplay_save_frame(c, event, map_since, scene_now, variant_now);
    hos_netplay_mobs_frame(c, event, map_since, scene_now, variant_now);
    hos_netplay_shots_frame(c, event, map_since, scene_now, variant_now);
    hos_netplay_breaks_frame(c, event, map_since, scene_now, variant_now);
    hos_netplay_sound_frame(c, event, map_since, scene_now, variant_now);
    hos_netplay_tp_frame(c, event, map_now, child);
    if (!hos_netplay_skel_on() && hos_netplay_anim_wanted()) {   /* (our Link's animation, for the network's tick) */
        NetAnim mine;
        const uint64_t me = oot_link_actor();
        if (me && read_anim(me, child ? 1 : 0, &mine)) hos_netplay_anim_local(&mine);
    }
    static int64_t gear_read_at, dressing_since;
    static char g[GEAR_KINDS][64];   /* (our Link's gear as last read: the loopback's puppet wears it too) */
    static uint8_t hands[NP_HANDS_MAX];   /* (and what is in his hands; the loopback's puppet's too) */
    static size_t hands_n;
    static uint32_t hands_seq;
    /* (what our Link wears and holds, for our appearance (host/netplay.c sends it when it changed): read 4 times a second, in play
       alone, not in the pause menu; and not while his EquipmentUser is putting a piece on, but once it has been at it 2 s) */
    if (now - gear_read_at >= GEAR_PERIOD_NS && !oot_paused()) {
        const uint64_t me = oot_link_actor();
        const int busy = me && dressing(me);
        if (!busy) dressing_since = 0;
        else if (!dressing_since) dressing_since = now;
        if (me && (!busy || now - dressing_since > 2000000000LL)) {
            gear_read_at = now, read_gear(me, g, 1), hos_netplay_gear_local(g, GEAR_KINDS);
            hands_n = read_hands(me, hands, sizeof hands), hands_seq++, hos_netplay_hands_local(hands, hands_n);
            if (hands_probe) probe_ocarina(0, me);
        }
    }
    for (int i = 0; i < SLOTS; i++) {
        Slot *s = &slots[i];
        if (s->phase == ASKED) poll_asked(c, s, i);
        if (s->phase == LIVE && !alive(s)) s->phase = FREE, s->actor = 0, went(i);   /* (the game deleted it: made again) */
        if (s->phase != LIVE && s->pal_sent[0]) hos_netplay_palette_say(i, 0), memset(s->pal_sent, 0, sizeof s->pal_sent), s->tint_hash = 0, s->tint_actor = 0;
        struct { float pos[3], rot[9]; } p;
        int64_t at = 0;
        int want, age = 0;
        /* (the loopback's puppets: slot 0's, and with HOS_NETPLAY_GHOSTS=<n> (a test, up to 4) more in the last slots, a row beside
           him, 1.2 m apart) */
        static const float ghost_x[4] = {1.2f, -1.2f, 2.4f, -2.4f};
        static int ghosts = -1;
        if (ghosts < 0) ghosts = getenv("HOS_NETPLAY_GHOSTS") ? atoi(getenv("HOS_NETPLAY_GHOSTS")) : 1, ghosts = ghosts < 1 ? 1 : ghosts > 4 ? 4 : ghosts;
        const int gk = i == 0 ? 0 : loop && i > SLOTS - ghosts ? SLOTS - i : -1;
        if (gk >= 0) {   /* (the test actor, or a loopback's puppet) */
            int child = 1, ev = 0, ld = 0;
            hos_oot_discord_state(&ev, &ld, &child);
            char gv[40];
            snprintf(gv, sizeof gv, "HOS_NETPLAY_GHOST_%d", gk);   /* (a loopback puppet's own character, over HOS_NETPLAY_GHOST) */
            const char *hero0 = loop && getenv(gv) ? getenv(gv) : ghost ? ghost : hos_netplay_char_local();
            const char *name = loop ? puppet_actor(i, child, hero0, 1) : test_name;
            snprintf(s->hero, sizeof s->hero, "%s", loop ? hero0 : "");
            if (loop && s->phase == LIVE && strcmp(s->made_as, name)) drop(c, s, i, "its character is ready");
            want = name && *name && now - map_since > 3000000000LL;
            if (s->phase == FAILED && now - s->failed_at > 5000000000LL) s->phase = FREE;
            if (want && s->phase == FREE) {
                memcpy(p.pos, link, sizeof p.pos), p.pos[0] += loop ? ghost_x[gk] : 2.0f, memcpy(p.rot, link_rot, sizeof p.rot);
                memset(s->cmd, 0, sizeof s->cmd), memset(s->strs, 0, sizeof s->strs), memset(s->worn, 0, sizeof s->worn);
                memset(s->gear_at, 0, sizeof s->gear_at), memset(s->gear_tries, 0, sizeof s->gear_tries), memset(s->off_since, 0, sizeof s->off_since);
                s->hands_seq = 0, s->hands_at = 0, memset(s->hand_at, 0, sizeof s->hand_at), memset(s->hand_tries, 0, sizeof s->hand_tries), s->oc_sent = 0;
                ask(c, s, i, name, p.pos, p.rot);
            }
            if (s->phase == LIVE) {
                if (loop) {   /* (beside him wherever he goes, as he faces, and wearing and holding what he does) */
                    memcpy(s->pos, link, sizeof s->pos), s->pos[0] += ghost_x[gk], memcpy(s->rot, link_rot, sizeof s->rot);
                    s->age = child;
                    if (!hos_netplay_skel_on()) loopback(c, s, child);   /* (else posed by our skeleton: host/netplay_skel.c) */
                    apply_gear(c, s, i, g);
                    if (s->phase != LIVE) continue;   /* (made again without a piece) */
                    put_hands(c, s, i, hands, hands_n, hands_seq);
                    if (hands_probe && i == 0) probe_ocarina(1, s->actor);
                }
                put_pose(s->actor, s->pos, s->rot);
                recolor_frame(c, s, i, loop);
            }
            continue;
        }
        want = hos_netplay_peer_pose(i, p.pos, p.rot, &age, &at) && now - at < 2000000000LL;
        if (!want) {
            if (s->phase == LIVE || s->phase == ASKED) drop(c, s, i, "no poses for 2 s");
            if (s->phase == FAILED) s->phase = FREE;
            continue;
        }
        char hero[NP_LOOK_ID_MAX];
        hos_netplay_peer_hero(i, hero, sizeof hero);
        const char *as = puppet_actor(i, age, hero, 0);
        snprintf(s->hero, sizeof s->hero, "%s", hero);
        {   /* (a character whose mod we have not: shown as Link, and said once a player and character at the foot of the screen) */
            static char told[NP_MAX_PLAYERS + 1][NP_LOOK_ID_MAX];
            const char *missing = hos_netplay_char_missing(hero);
            if (missing && strcmp(told[i], hero)) {
                char who[NP_NAME + 1], line[64];
                hos_netplay_peer_name(i, who, sizeof who);
                snprintf(line, sizeof line, "%s plays %s: get the mod from the Mods page", who[0] ? who : "A player", missing);
                hos_save_share_say(HOS_SHARE_NOTICE, line);
                hos_log("netplay: %s", line);
                snprintf(told[i], sizeof told[i], "%s", hero);
            }
        }
        if (s->phase == LIVE && s->age != age) drop(c, s, i, "another age");
        else if (s->phase == LIVE && strcmp(s->made_as, as)) drop(c, s, i, "another character");
        if (s->phase == FAILED && now - s->failed_at > 5000000000LL) s->phase = FREE;
        if (s->phase == FREE) {   /* (one of the age we are not: only while there is room for Link's files of that age) */
            static int told_room[NP_MAX_PLAYERS + 1];
            if (!age != !child && !hos_netplay_room_other_age(age)) {
                if (!told_room[i]) {
                    char who[NP_NAME + 1], line[64];
                    hos_netplay_peer_name(i, who, sizeof who);
                    snprintf(line, sizeof line, "%s is not shown: too little memory free", who[0] ? who : "A player");
                    hos_save_share_say(HOS_SHARE_NOTICE, line);
                    hos_log("netplay: %s", line);
                    told_room[i] = 1;
                }
                continue;
            }
            told_room[i] = 0;
            s->age = age;
            memset(s->cmd, 0, sizeof s->cmd), memset(s->strs, 0, sizeof s->strs), memset(s->worn, 0, sizeof s->worn);
            memset(s->gear_at, 0, sizeof s->gear_at), memset(s->gear_tries, 0, sizeof s->gear_tries), memset(s->off_since, 0, sizeof s->off_since);
            s->hands_seq = 0, s->hands_at = 0, memset(s->hand_at, 0, sizeof s->hand_at), memset(s->hand_tries, 0, sizeof s->hand_tries), s->oc_sent = 0;
            ask(c, s, i, as, p.pos, p.rot);
            continue;
        }
        if (s->phase == LIVE) {
            ease(s, p.pos, p.rot);
            put_pose(s->actor, s->pos, s->rot);
            recolor_frame(c, s, i, 0);
            NetAnim an;
            if (!hos_netplay_skel_on() && hos_netplay_peer_anim(i, &an)) apply_anim(c, s, &an);
            apply_gear(c, s, i, NULL);
            if (s->phase != LIVE) continue;
            uint8_t hb[NP_HANDS_MAX];
            uint32_t seq = 0;
            const size_t hn = hos_netplay_peer_hands(i, hb, sizeof hb, &seq);   /* (0: their build sends no hands; theirs left as made) */
            if (hn) put_hands(c, s, i, hb, hn, seq);
            if (now - s->said_at > 5000000000LL) {
                s->said_at = now;
                hos_log("netplay: puppet %d at %.2f %.2f %.2f", i, s->pos[0], s->pos[1], s->pos[2]);
            }
        }
    }
}
