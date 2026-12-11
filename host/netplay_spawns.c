/* SPDX-License-Identifier: GPL-3.0-or-later
   ((Triforce) NetPlay, spawns for everyone) The enemies a game makes on its own that the enemy sync leaves to each game
   (host/netplay_mobs.c enemy(): the rolled ones, Hyrule Field's Stalchildren and Poes; the members of a group that cannot be
   one shared enemy, the Peahat's larvae) made in every game in the place (12-10): each game still rolls its own, and each one
   a game makes is also made in the others as a free copy of their own (hordes are fine: a cap keeps them bounded). A copy is
   that game's own from then on: it moves, fights, dies and drops as the game's own, and its death is not shared.

   Ours: an actor of a spawn kind (below), present (+0x2c 4), with no placement (its hash ~0 or none: one the game made, never
   a placed enemy, which the enemy sync shares), new to us, and not one of our copies (by its actor and its id +0x458, nor one
   appearing within NEAR_M of a copy being made under that name): said once (NP_SPAWN_MADE: its name, place and facing), at
   most SEND_RATE a second (more wait their turn WAIT_NS, then are dropped). Said gone (NP_SPAWN_GONE) when it left alive
   (MISSED_GONE walks missed it, its life above 0 when last read: a Stalchild back underground, a Poe faded away), so its
   copies go with it; one killed is not (its copies stay: each game's own fight). A player who comes into our place later is
   given the ones we said and still have (NP_SPAWN_MADE again, LIST_AFTER_NS after it came, its map's actors made by then).
   Theirs: the entries of our place (either age: a child's Stalchildren in an adult's field too; HOS_NETPLAY_SPAWN_SAME_AGE=1
   the same map alone) of a kind we share too, each made by the game's create (f_80392a70, as the puppets and the shots'
   copies are) at its place and facing, and kept by actor and id so it is never sent back (a copy not yet present when the
   create gives it, as most are for a frame or more, by its actor alone, its id read once present; one not present in
   COMING_NS went); a word of one heard before in this map (a list given to a newcomer) is not made again, so a copy
   killed here stays dead; at most HOS_NETPLAY_SPAWN_MOST
   (15) copies in the map at once (the rest dropped), ASKS_A_FRAME asked a frame, none while an event plays or in the pause
   menu (one waiting longer than WANT_NS is dropped), and one whose kind is not in our map now only while the game has
   ROOM_GAME free (its files load: a Poe in a child's game). A kind whose create failed FAILS_OFF times running is not made
   again in that map. A copy its maker said gone is deleted. A new map forgets them (the game deleted them); another join in
   the same map deletes them.

   HOS_NETPLAY_SPAWN_KINDS=<name>[,<name>...] (exact actor names) over the built-in kinds (below). HOS_NETPLAY_SPAWNS=0
   keeps them each game's own (shared unless so). HOS_NETPLAY_SPAWN_PROBE=1 logs every enemy the game makes on its own as it
   appears and goes (its name, place, state and life: what to share), and each copy's making.
   HOS_NETPLAY_SPAWN_TEST=<name>[,<name>...] (the lab): one copy of each in turn 3 m beside Link, every 8 s, as another's
   would be made (a test of the create of each kind alone, no other game needed). A line every 10 s while anything was said
   or made. On the game's thread from the frame's head (host/netplay_puppet.c hos_netplay_frame, after the enemies). */
#include "hos.h"
#include "netplay_proto.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int oot_paused(void);                 /* host/radial_menu_game.c */
uint64_t oot_link_actor(void);        /* host/vr_game.c */
int hos_netplay_save_session(void);   /* host/netplay.c */
int hos_netplay_objs_self(void);
int hos_netplay_spawns_out(int session, uint32_t scene, unsigned variant, const NpSpawn *e, size_t n);
size_t hos_netplay_spawns_in(int session, uint32_t scene, uint8_t *sender, uint8_t *variant, NpSpawn *out, size_t cap);
uint64_t hos_netplay_game_free_now(void);   /* host/netplay_chars.c: the game's root heap's free bytes (~0 not known) */
uint32_t hos_netplay_audience(void);        /* host/netplay.c: the players in our scene now, bit 1 << id */

#define MANAGER_AT 0x84eb1888ULL
#define LISTS 0x118
#define LIST_HEAD 0x670
#define LIST_COUNT 0x10
#define NODE_OWNER 0x10
#define ACTOR_NODE 0x538
#define WALK_MOST 8192
#define ACTOR_VTABLE 0x84b45e18ULL   /* (main+0x4b25e18) */
#define CREATE_FN 0x80392a70ULL
#define TAKE_FN 0x8038fbd0ULL
#define DROP_FN 0x8038fde0ULL
#define DELETE_FN 0x800c6490ULL
#define DEFAULT_STRING_AT 0x84c9dad0ULL
#define FRAME_RARE_RETURN 0x80706ddcULL   /* (the frame head's second caller's return, main+0x6e6ddc) */
#define ACTOR_ID 0x458           /* (an actor's id, u32) */
#define LIFE 0x2b8               /* (its Life component: its life's s32 at [+0x1c10] + 8) */
#define SCAN_NS 250000000LL      /* (the walk, 4 times a second) */
#define SEND_RATE 8              /* (ours said a second at most) */
#define WAIT_NS 2000000000LL     /* (one of ours not said this long: dropped) */
#define WANT_NS 5000000000LL     /* (a copy not asked for this long: dropped) */
#define ASK_NS 10000000000LL     /* (a create with no answer this long: failed) */
#define COMING_NS 1000000000LL   /* (a copy the create gave not present yet: a second at most, as the shots' copies) */
#define LIST_AFTER_NS 1000000000LL   /* (a newcomer given our list this long after it came: its map's actors made by then) */
#define HEARD_MOST 256           /* (the others' spawns heard of in this map, by sender and id: a list's not made again) */
#define TEST_NS 8000000000LL
#define SAY_NS 10000000000LL
#define NEAR_M 1.5f
#define OURS_MOST 64
#define COPIES_MOST 32
#define KINDS_MOST 16
#define TESTS_MOST 16
#define PROBED_MOST 64
#define ASKS_A_FRAME 2
#define MISSED_GONE 2
#define FAILS_OFF 3
#define SPAWN_MOST_DEFAULT 15
#define ROOM_GAME (100ull << 20)
#define BLOCK 0x200
enum { B_ARG = 0x0, B_NAME = 0x100, B_HANDLE = 0x110, B_TEXT = 0x120, TEXT_CAP = 0x40 };

/* the kinds shared when HOS_NETPLAY_SPAWN_KINDS names none: the ones the game rolls (host/netplay_mobs.c not_shared) and the
   Peahat's larvae (a brood: not one shared enemy) */
static const char *const kinds_built_in[] = {"Enemy_Stalchild", "Enemy_Stalchild_Big", "Enemy_Poe", "Enemy_Poe_Hyrule", "Enemy_Peahat_Larva"};

static int ok(uint64_t a, uint64_t n) { return a >= 0x10000 && hos_guest_range(a, n); }
static uint64_t ld64(uint64_t a) { return ok(a, 8) ? *(const uint64_t *)GP(a) : 0; }
static uint32_t ld32(uint64_t a) { return ok(a, 4) ? *(const uint32_t *)GP(a) : 0; }
static uint8_t ld8(uint64_t a) { return ok(a, 1) ? *(const uint8_t *)GP(a) : 0; }
static void ldv(uint64_t a, float *v, int n) {
    if (ok(a, 4 * (uint64_t)n)) memcpy(v, GP(a), 4 * (size_t)n);
    else memset(v, 0, 4 * (size_t)n);
}
static float dist2(const float a[3], const float b[3]) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return x * x + y * y + z * z;
}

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

/* the game's actor list's actors into out (at most cap; *n of them) (1); 0 a walk that met the list changing (host/netplay_mobs.c) */
static int walk(uint64_t *out_actors, int cap, int *n) {
    *n = 0;
    const uint64_t manager = ld64(MANAGER_AT), lists = manager ? ld64(manager + LISTS) : 0;
    if (!lists) return 0;
    const uint64_t head = lists + LIST_HEAD;
    const uint32_t count = ld32(head + LIST_COUNT);
    uint64_t node = ld64(head);
    uint32_t walked = 0;
    while (node && node != head && walked < WALK_MOST) {
        walked++;
        const uint64_t owner = ld64(node + NODE_OWNER);
        if (owner && owner + ACTOR_NODE == node && *n < cap) out_actors[(*n)++] = owner;
        node = ld64(node);
    }
    return node == head && walked == count;
}
static void name_of(uint64_t actor, char *out, size_t cap) {
    const uint64_t p = ld64(actor + 0x260);
    size_t i = 0;
    for (; p && i + 1 < cap && ok(p + i, 1) && ld8(p + i); i++) out[i] = (char)ld8(p + i);
    out[i] = 0;
}
static uint64_t life_at(uint64_t actor) {   /* (its life's s32, 0 none) */
    const uint64_t comps = ld64(actor + 0x270), life = comps ? ld64(comps + LIFE) : 0, v = life ? ld64(life + 0x1c10) : 0;
    return v && ok(v + 8, 4) ? v + 8 : 0;
}
/* (Squadala's Alive: present or asleep, its own node on the list, an actor's vtable) */
static int alive(uint64_t a) {
    const uint32_t st = ld32(a + 0x2c);
    return a && (st == 4 || st == 6) && ld64(a + ACTOR_NODE + NODE_OWNER) == a && ld64(a) == ACTOR_VTABLE;
}
static int placed(uint64_t a) {   /* (a placement's hash, the map's Banc instance: a placed enemy, the enemy sync's) */
    const uint64_t p = ld64(a + 0x3d8), h = p ? ld64(p + 0x88) : 0;
    return h && h != ~0ULL;
}
static float yaw_of(uint64_t a) {
    float m[9];
    ldv(a + 0x328, m, 9);
    const float y = atan2f(m[2], m[0]);
    return isfinite(y) ? y : 0.0f;
}
static void rows_of_yaw(float yaw, float m[9]) {   /* (upright, turned yaw about the up axis: yaw_of gives it back) */
    const float s = sinf(yaw), c = cosf(yaw);
    m[0] = c, m[1] = 0, m[2] = s, m[3] = 0, m[4] = 1, m[5] = 0, m[6] = -s, m[7] = 0, m[8] = c;
}

/* ---- the kinds ---- */
static char kinds[KINDS_MOST][NP_SPAWN_NAME];
static int n_kinds;
static uint8_t kind_here[KINDS_MOST];   /* (one of that kind was in our map at the last walk: its files are loaded) */
static uint8_t kind_fails[KINDS_MOST];  /* (its creates failed running; FAILS_OFF: not made again in this map) */
static char tests[TESTS_MOST][NP_SPAWN_NAME];
static int n_tests;

/* names from a list "a,b,c" (spaces around them skipped) into out; their count */
static int names_load(const char *list, char out[][NP_SPAWN_NAME], int most) {
    int n = 0;
    for (const char *q = list; q && *q && n < most;) {
        while (*q == ' ' || *q == ',') q++;
        const char *e = q;
        while (*e && *e != ',') e++;
        size_t len = (size_t)(e - q);
        while (len && q[len - 1] == ' ') len--;
        if (len && len < NP_SPAWN_NAME) memcpy(out[n], q, len), out[n][len] = 0, n++;
        q = e;
    }
    return n;
}
static void kinds_load(const char *list) {
    n_kinds = list && *list ? names_load(list, kinds, KINDS_MOST) : 0;
    if (!n_kinds)
        for (size_t k = 0; k < sizeof kinds_built_in / sizeof *kinds_built_in && n_kinds < KINDS_MOST; k++)
            snprintf(kinds[n_kinds++], NP_SPAWN_NAME, "%s", kinds_built_in[k]);
}
static int kind_of(const char *name) {
    for (int k = 0; k < n_kinds; k++)
        if (!strcmp(kinds[k], name)) return k;
    return -1;
}

/* ---- ours ---- */
enum { O_WAITING, O_SAID, O_DROPPED };
typedef struct {
    uint64_t actor;
    uint32_t actor_id, id;
    int32_t life;
    uint8_t has_life, state, missed, seen;
    int kind;
    int64_t seen_at;
    float pos[3], yaw;
} Ours;
static Ours ours[OURS_MOST];
static int n_ours;
static uint32_t next_id;
static float tokens = SEND_RATE;
static int64_t tokens_at;

/* ---- the copies ---- */
enum { C_FREE, C_WANT, C_ASKED, C_LIVE };
typedef struct {
    uint8_t phase, sender, gone_due, test, present;
    uint32_t id, actor_id;
    uint64_t actor;
    int kind;   /* (-1: a test's name not among the kinds) */
    char name[NP_SPAWN_NAME];
    int64_t heard_at, asked_at, made_at;
    float pos[3], yaw;
} Copy;
static Copy copies[COPIES_MOST];
static uint64_t blocks;
static int spawn_most = SPAWN_MOST_DEFAULT;
static struct {
    unsigned said, said_gone, dropped_ours, heard, made, failed, capped, no_room, late, kind_off, gone_by_word, went, not_ours, again,
        listed;
} counts, counts_said;
static struct {
    uint8_t sender;
    uint32_t id;
} heard_ids[HEARD_MOST];   /* (the others' spawns heard of in this map, the oldest overwritten) */
static unsigned n_heard_ids;
static int heard_before(uint8_t sender, uint32_t id) {   /* (1: heard of before in this map; else noted now) */
    const unsigned n = n_heard_ids < HEARD_MOST ? n_heard_ids : HEARD_MOST;
    for (unsigned i = 0; i < n; i++)
        if (heard_ids[i].sender == sender && heard_ids[i].id == id) return 1;
    const unsigned at = n_heard_ids++ % HEARD_MOST;
    heard_ids[at].sender = sender, heard_ids[at].id = id;
    return 0;
}

static int is_copy(uint64_t a, uint32_t aid) {   /* (one not yet present by its actor alone: its id may come with its presence) */
    for (int i = 0; i < COPIES_MOST; i++)
        if (copies[i].phase == C_LIVE && copies[i].actor == a && (!copies[i].present || copies[i].actor_id == aid)) return 1;
    return 0;
}
static int asking_near(const char *name, const float p[3]) {   /* (a copy being made there: what appears there may be it) */
    for (int i = 0; i < COPIES_MOST; i++)
        if (copies[i].phase == C_ASKED && !strcmp(copies[i].name, name) && dist2(copies[i].pos, p) < NEAR_M * NEAR_M) return 1;
    return 0;
}
static int copies_now(void) {
    int n = 0;
    for (int i = 0; i < COPIES_MOST; i++) n += copies[i].phase != C_FREE;
    return n;
}
static Copy *copy_of(uint8_t sender, uint32_t id) {
    for (int i = 0; i < COPIES_MOST; i++)
        if (copies[i].phase != C_FREE && copies[i].sender == sender && copies[i].id == id) return &copies[i];
    return NULL;
}
static Copy *copy_new(void) {
    if (copies_now() >= spawn_most) return NULL;
    for (int i = 0; i < COPIES_MOST; i++)
        if (copies[i].phase == C_FREE) return memset(&copies[i], 0, sizeof copies[i]);
    return NULL;
}

/* another player's word of one of theirs */
static void hear(uint8_t sender, const NpSpawn *w, int64_t now, int probe) {
    char name[NP_SPAWN_NAME];
    memcpy(name, w->name, sizeof name);
    if (!memchr(name, 0, sizeof name) || strncmp(name, "Enemy_", 6)) return;   /* (not terminated, or no enemy's) */
    counts.heard++;
    Copy *k = copy_of(sender, w->id);
    if (w->step == NP_SPAWN_GONE) {   /* (it left its maker's game alive: its copy goes too, made or not) */
        if (!k) return;
        if (k->phase == C_WANT) k->phase = C_FREE, counts.gone_by_word++;
        else k->gone_due = 1;
        return;
    }
    if (w->step != NP_SPAWN_MADE || k) return;   /* (a word had already) */
    if (heard_before(sender, w->id)) {   /* (a newcomer's list: one we made, saw killed, or dropped here already) */
        counts.again++;
        return;
    }
    const int kind = kind_of(name);
    if (kind < 0 || kind_fails[kind] >= FAILS_OFF) {   /* (a kind we do not share, or cannot make here) */
        counts.not_ours++;
        return;
    }
    for (int i = 0; i < 3; i++)
        if (!isfinite(w->pos[i]) || fabsf(w->pos[i]) > 100000.0f) return;
    if (!(k = copy_new())) {
        if (!counts.capped++) hos_log("netplay: spawns: %d copies in this map already: more are dropped", copies_now());
        return;
    }
    k->phase = C_WANT, k->sender = sender, k->id = w->id, k->kind = kind, k->heard_at = now;
    snprintf(k->name, sizeof k->name, "%s", name);
    memcpy(k->pos, w->pos, sizeof k->pos), k->yaw = isfinite(w->yaw) ? w->yaw : 0.0f;
    if (probe) hos_log("netplay: spawns: player %u's %s #%u at %.1f %.1f %.1f", sender, name, (unsigned)w->id, w->pos[0], w->pos[1], w->pos[2]);
}

/* the game's create for a copy at its place and facing (1); 0 no memory for its request */
static int ask(Ctx *c, Copy *k, int slot) {
    const uint64_t manager = ld64(MANAGER_AT), dflt = ld64(DEFAULT_STRING_AT);
    if (!manager || (!blocks && !(blocks = hos_region_alloc(BLOCK * COPIES_MOST, 0x1000)))) return 0;
    const uint64_t b = blocks + BLOCK * (uint64_t)slot;
    float rows[9];
    const float scale[3] = {1, 1, 1};
    rows_of_yaw(k->yaw, rows);
    memset(GP(b), 0, BLOCK);
    memcpy(GP(b + B_ARG + 0x0), k->pos, 12), memcpy(GP(b + B_ARG + 0xc), rows, 36), memcpy(GP(b + B_ARG + 0x30), scale, 12);
    memcpy(GP(b + B_ARG + 0x40), &dflt, 8);
    *(uint8_t *)GP(b + B_ARG + 0x98) = 1;
    snprintf((char *)GP(b + B_TEXT), TEXT_CAP, "%s", k->name);
    const uint64_t text = b + B_TEXT, cap = TEXT_CAP;
    memcpy(GP(b + B_NAME), &text, 8), memcpy(GP(b + B_NAME + 8), &cap, 8);
    call5(c, CREATE_FN, manager, b + B_NAME, b + B_ARG, b + B_HANDLE, 1);
    k->phase = C_ASKED, k->asked_at = hos_now_ns(), k->actor = 0;
    return 1;
}
static void failed(Copy *k, const char *why, uint32_t st) {
    counts.failed++;
    if (k->kind >= 0 && kind_fails[k->kind] < FAILS_OFF && ++kind_fails[k->kind] == FAILS_OFF)
        counts.kind_off++, hos_log("netplay: spawns: %s not made %d times running: not made again in this map", k->name, FAILS_OFF);
    hos_log("netplay: spawns: player %u's %s #%u not made (%s, request state %u)", k->sender, k->name, (unsigned)k->id, why, (unsigned)st);
    k->phase = C_FREE;
}
static void poll(Ctx *c, Copy *k, int slot, int64_t now, int probe) {
    const uint64_t b = blocks + BLOCK * (uint64_t)slot, req = ld64(b + B_HANDLE);
    const uint32_t st = req ? ld32(req) & 0xffff : 0;
    if (st == 3) {
        k->actor = ld64(req + 8);
        call5(c, TAKE_FN, req, 1, 0, 0, 0);
        memset(GP(b + B_HANDLE), 0, 8);
        k->phase = C_LIVE, k->made_at = now, k->present = (uint8_t)alive(k->actor), k->actor_id = ld32(k->actor + ACTOR_ID), counts.made++;
        if (k->kind >= 0) kind_fails[k->kind] = 0;
        if (probe || k->test)
            hos_log("netplay: spawns: player %u's %s #%u made after %lld ms", k->sender, k->name, (unsigned)k->id, (long long)((now - k->asked_at) / 1000000));
    } else if (st == 4) {
        call5(c, DROP_FN, req, 0, 0, 0, 0);
        failed(k, "dropped", st);
    } else if (st == 5 || st == 6) failed(k, "refused", st);
    else if (now - k->asked_at > ASK_NS) failed(k, "no answer in 10 s", st);
}

/* each frame, out of the pause menu and events: the copies asked for, taken and let go */
static void act(Ctx *c, int64_t now, int probe) {
    int asks = 0;
    const uint64_t room = hos_netplay_game_free_now();
    for (int i = 0; i < COPIES_MOST; i++) {
        Copy *k = &copies[i];
        if (k->phase == C_ASKED) poll(c, k, i, now, probe);
        if (k->phase == C_LIVE) {
            const int up = alive(k->actor);
            if (up && !k->present) k->present = 1, k->actor_id = ld32(k->actor + ACTOR_ID);   /* (its id as it stands, once present) */
            const int there = up && ld32(k->actor + ACTOR_ID) == k->actor_id;
            if (!there && !k->present && now - k->made_at < COMING_NS) continue;   /* (not present yet: a second at most) */
            if (there && k->gone_due) {
                call5(c, DELETE_FN, k->actor, 0, 0, 0, 0);
                counts.gone_by_word++;
                if (probe) hos_log("netplay: spawns: player %u's %s #%u gone, as in its game", k->sender, k->name, (unsigned)k->id);
                k->phase = C_FREE;
            } else if (!there) {   /* (killed, or gone, in our game: its own) */
                counts.went++;
                if (probe) hos_log("netplay: spawns: player %u's %s #%u went in our game", k->sender, k->name, (unsigned)k->id);
                k->phase = C_FREE;
            }
        } else if (k->phase == C_WANT) {
            if (now - k->heard_at > WANT_NS) {
                counts.late++, k->phase = C_FREE;
                continue;
            }
            if (asks >= ASKS_A_FRAME) continue;
            if (!k->test && !kind_here[k->kind] && room != ~0ull && room < ROOM_GAME) {   /* (its files would load: no room) */
                if (!counts.no_room++) hos_log("netplay: spawns: %s not made: %llu MB of the game's memory free", k->name, (unsigned long long)(room >> 20));
                k->phase = C_FREE;
                continue;
            }
            if (ask(c, k, i)) asks++;
            else failed(k, "no memory for its request", 0);
        }
    }
}

/* the lab's: one copy of the next test name, 3 m beside Link, as another's would be made */
static void test_next(int64_t now) {
    static int at;
    if (at >= n_tests) return;
    const uint64_t link = oot_link_actor();
    if (!link) return;
    Copy *k = copy_new();
    if (!k) return;
    k->phase = C_WANT, k->test = 1, k->sender = 0, k->id = (uint32_t)at, k->heard_at = now;
    snprintf(k->name, sizeof k->name, "%s", tests[at]);
    k->kind = kind_of(k->name);
    ldv(link + 0x31c, k->pos, 3), k->pos[0] += 3.0f, k->yaw = yaw_of(link);
    hos_log("netplay: spawns: test %d of %d: %s asked for at %.1f %.1f %.1f", at + 1, n_tests, k->name, k->pos[0], k->pos[1], k->pos[2]);
    at++;
}

/* ---- the probe's: every enemy the game makes on its own, as it appears and goes ---- */
typedef struct {
    uint64_t actor;
    uint32_t actor_id, state;
    int32_t life;
    int missed, seen;
    int64_t at;
    char name[48];
} Probed;
static Probed probed[PROBED_MOST];
static int n_probed;
static void probe_seen(uint64_t a, uint32_t aid, const char *name, const float pos[3], int kind, int64_t now) {
    const uint64_t l = life_at(a);
    const int32_t life = l ? *(const int32_t *)GP(l) : -1;
    const uint32_t st = ld32(a + 0x2c);
    for (int i = 0; i < n_probed; i++)
        if (probed[i].actor == a && probed[i].actor_id == aid && !strcmp(probed[i].name, name)) {
            probed[i].seen = 1, probed[i].missed = 0, probed[i].life = life, probed[i].state = st;
            return;
        }
    if (n_probed == PROBED_MOST) return;
    Probed *p = &probed[n_probed++];
    memset(p, 0, sizeof *p);
    p->actor = a, p->actor_id = aid, p->state = st, p->life = life, p->seen = 1, p->at = now;
    snprintf(p->name, sizeof p->name, "%s", name);
    hos_log("netplay: spawns: probe: %s appeared at %.1f %.1f %.1f (state %u, life %d; %s)", name, pos[0], pos[1], pos[2], (unsigned)st,
            (int)life, kind >= 0 ? "a kind shared" : "not shared");
}
static void probe_walked(int64_t now) {
    for (int i = 0; i < n_probed;) {
        if (!probed[i].seen && ++probed[i].missed >= MISSED_GONE) {
            hos_log("netplay: spawns: probe: %s gone after %.1f s (state %u, life %d when last read)", probed[i].name,
                    (double)(now - probed[i].at) / 1e9, (unsigned)probed[i].state, (int)probed[i].life);
            probed[i] = probed[--n_probed];
            continue;
        }
        probed[i].seen = 0;
        i++;
    }
}

static void entry_of(const Ours *o, uint8_t step, NpSpawn *out) {
    memset(out, 0, sizeof *out);
    out->id = o->id, out->step = step;
    snprintf(out->name, sizeof out->name, "%s", kinds[o->kind]);
    memcpy(out->pos, o->pos, sizeof out->pos), out->yaw = o->yaw;
}

/* the walk, 4 times a second: ours found, followed and said (sharing: in a lobby with spawns on), and the probe's; list: the
   ones we said and still have said again, for a newcomer */
static void scan(int sharing, int session, uint32_t scene, unsigned variant, int64_t now, int probe, int list) {
    static uint64_t actors[WALK_MOST];
    int n = 0;
    if (!walk(actors, WALK_MOST, &n)) return;   /* (the list changing: the next walk) */
    memset(kind_here, 0, sizeof kind_here);
    for (int i = 0; i < n_ours; i++) ours[i].seen = 0;
    for (int j = 0; j < n; j++) {
        const uint64_t a = actors[j];
        char name[48];
        name_of(a, name, sizeof name);
        if (strncmp(name, "Enemy_", 6) || strstr(name, "_Dictionary")) continue;
        const int kind = kind_of(name);
        if (kind >= 0 && alive(a)) kind_here[kind] = 1;
        if (placed(a)) continue;
        const uint32_t aid = ld32(a + ACTOR_ID);
        if (is_copy(a, aid)) continue;   /* (a copy is never ours) */
        float pos[3];
        ldv(a + 0x31c, pos, 3);
        if (probe) probe_seen(a, aid, name, pos, kind, now);
        if (!sharing || kind < 0) continue;
        Ours *o = NULL;
        for (int i = 0; i < n_ours && !o; i++)
            if (ours[i].actor == a && ours[i].actor_id == aid && ours[i].kind == kind) o = &ours[i];
        if (o) {   /* (still here: asleep too) */
            if (alive(a)) {
                const uint64_t l = life_at(a);
                o->seen = 1, o->has_life = l != 0, o->life = l ? *(const int32_t *)GP(l) : 0;
                memcpy(o->pos, pos, sizeof o->pos);
            }
            continue;
        }
        if (ld32(a + 0x2c) != 4 || !alive(a) || asking_near(name, pos)) continue;   /* (new ones present; not a copy being made) */
        if (n_ours == OURS_MOST) continue;
        o = &ours[n_ours++];
        memset(o, 0, sizeof *o);
        const uint64_t l = life_at(a);
        o->actor = a, o->actor_id = aid, o->id = next_id++, o->kind = kind, o->seen = 1, o->seen_at = now, o->state = O_WAITING;
        o->has_life = l != 0, o->life = l ? *(const int32_t *)GP(l) : 0, o->yaw = yaw_of(a);
        memcpy(o->pos, pos, sizeof o->pos);
        if (probe) hos_log("netplay: spawns: our %s #%u at %.1f %.1f %.1f", name, (unsigned)o->id, pos[0], pos[1], pos[2]);
    }
    if (probe) probe_walked(now);
    if (!sharing) {
        n_ours = 0;
        return;
    }
    NpSpawn out[2 * OURS_MOST];   /* (each of ours said gone, or said or listed: once a walk) */
    size_t n_out = 0;
    for (int i = 0; i < n_ours;) {   /* (gone: MISSED_GONE walks missed it; said gone when it left alive) */
        Ours *o = &ours[i];
        if (o->seen) o->missed = 0;
        else if (++o->missed >= MISSED_GONE) {
            if (o->state == O_SAID && o->has_life && o->life > 0) entry_of(o, NP_SPAWN_GONE, &out[n_out++]), counts.said_gone++;
            ours[i] = ours[--n_ours];
            continue;
        }
        i++;
    }
    if (list)   /* (before the new ones are said: not twice) */
        for (int i = 0; i < n_ours; i++)
            if (ours[i].state == O_SAID) entry_of(&ours[i], NP_SPAWN_MADE, &out[n_out++]), counts.listed++;
    tokens += (float)SEND_RATE * (float)(now - (tokens_at ? tokens_at : now)) / 1e9f;
    tokens = tokens > SEND_RATE ? SEND_RATE : tokens, tokens_at = now;
    for (int i = 0; i < n_ours; i++) {   /* (the new ones said, in the order they came) */
        Ours *o = &ours[i];
        if (o->state != O_WAITING) continue;
        if (now - o->seen_at > WAIT_NS) o->state = O_DROPPED, counts.dropped_ours++;
        else if (tokens >= 1.0f) entry_of(o, NP_SPAWN_MADE, &out[n_out++]), o->state = O_SAID, tokens -= 1.0f, counts.said++;
    }
    if (n_out) hos_netplay_spawns_out(session, scene, variant, out, n_out);
}

/* host/netplay_puppet.c, the game's thread, once a frame while Link is in a steady map (event: one plays; map: when that map
   began; scene and variant: its place's np_scene_id, the map's np_place) */
void hos_netplay_spawns_frame(Ctx *c, int event, int64_t map, uint32_t scene, unsigned variant) {
    static int checked, share, probe, same_age;
    if (!checked) {
        checked = 1;
        share = !getenv("HOS_NETPLAY_SPAWNS") || atoi(getenv("HOS_NETPLAY_SPAWNS")) != 0;   /* (on unless =0) */
        probe = getenv("HOS_NETPLAY_SPAWN_PROBE") && atoi(getenv("HOS_NETPLAY_SPAWN_PROBE")) == 1;
        same_age = getenv("HOS_NETPLAY_SPAWN_SAME_AGE") && atoi(getenv("HOS_NETPLAY_SPAWN_SAME_AGE")) == 1;
        if (getenv("HOS_NETPLAY_SPAWN_MOST")) spawn_most = atoi(getenv("HOS_NETPLAY_SPAWN_MOST"));
        spawn_most = spawn_most < 0 ? 0 : spawn_most > COPIES_MOST ? COPIES_MOST : spawn_most;
        kinds_load(getenv("HOS_NETPLAY_SPAWN_KINDS"));
        n_tests = names_load(getenv("HOS_NETPLAY_SPAWN_TEST"), tests, TESTS_MOST);
        next_id = (uint32_t)(hos_now_ns() / 1000000);   /* (a new run's ids are not an old run's, which the others may keep) */
        if (share || probe || n_tests) {
            char list[KINDS_MOST * NP_SPAWN_NAME];
            size_t at = 0;
            for (int k = 0; k < n_kinds && at < sizeof list; k++) at += (size_t)snprintf(list + at, sizeof list - at, "%s%s", k ? ", " : "", kinds[k]);
            hos_log("netplay: spawns: %s (%s), %d copies at most%s%s%s", share ? "shared (HOS_NETPLAY_SPAWNS=0: not)" : "not shared", list,
                    spawn_most, same_age ? ", the same age alone" : "", probe ? ", probed (HOS_NETPLAY_SPAWN_PROBE=1)" : "",
                    n_tests ? ", a test of the create (HOS_NETPLAY_SPAWN_TEST)" : "");
        }
    }
    if (!share && !probe && !n_tests) return;
    const int64_t now = hos_now_ns();
    static int64_t ran_at;
    if (c->x[30] == FRAME_RARE_RETURN || (ran_at && now - ran_at < 2000000LL)) return;   /* (once a frame) */
    ran_at = now;
    const int session = hos_netplay_save_session(), self = session ? hos_netplay_objs_self() : 0;
    static int64_t map_was = -1, next_scan, said_at, test_at, list_at;
    static int session_was = -1;
    static uint32_t audience_was;
    if (map != map_was || session != session_was) {   /* (another map or join: the old one's copies and ours forgotten) */
        for (int i = 0; i < COPIES_MOST; i++) {
            Copy *k = &copies[i];
            if (map == map_was && k->phase == C_LIVE &&
                (k->present ? alive(k->actor) && ld32(k->actor + ACTOR_ID) == k->actor_id : ld64(k->actor) == ACTOR_VTABLE))   /* (one still coming too) */
                call5(c, DELETE_FN, k->actor, 0, 0, 0, 0);
            k->phase = C_FREE;
        }
        n_ours = 0, n_heard_ids = 0, audience_was = 0, list_at = 0;
        if (map != map_was) n_probed = 0, memset(kind_fails, 0, sizeof kind_fails), memset(kind_here, 0, sizeof kind_here);
        map_was = map, session_was = session, next_scan = now, test_at = now + TEST_NS;
    }
    const int paused = oot_paused(), acting = !paused && !event, sharing = share && session && self;
    if (sharing) {   /* (the others' words of our place: kept in the pause menu too) */
        NpSpawn in[NP_SPAWNS_EVENT_MOST];
        uint8_t sender = 0, v = 0;
        size_t got;
        for (int k = 0; k < 64 && (got = hos_netplay_spawns_in(session, scene, &sender, &v, in, NP_SPAWNS_EVENT_MOST)); k++)
            for (size_t i = 0; i < got; i++)
                if (sender != (uint8_t)self && (!same_age || v == (uint8_t)variant)) hear(sender, &in[i], now, probe);
        const uint32_t aud = hos_netplay_audience(), came = aud & ~audience_was & ~(1u << self);
        if (came) {   /* (another came into our scene: the ones we said and still have, a second on, as host/netplay_breaks.c's list) */
            for (int i = 0; i < n_ours && !list_at; i++)
                if (ours[i].state == O_SAID) list_at = now + LIST_AFTER_NS;
        }
        audience_was = aud;
    }
    if (acting) {
        if (n_tests && now >= test_at) test_at = now + TEST_NS, test_next(now);
        act(c, now, probe);
    }
    if (!paused && now >= next_scan) {
        const int list = sharing && list_at && now >= list_at;
        const unsigned listed_was = counts.listed;
        if (list) list_at = 0;
        next_scan = now + SCAN_NS;
        scan(sharing, session, scene, variant, now, probe, list);
        if (list && probe) hos_log("netplay: spawns: a player came into the map: our %u said given again", counts.listed - listed_was);
    }
    if (now - said_at >= SAY_NS) {
        said_at = now;
        if (memcmp(&counts, &counts_said, sizeof counts)) {
            hos_log("netplay: spawns: %u said (%u gone, %u dropped waiting, %u given to newcomers); %u heard: %u made, %u failed, %u past the cap, "
                    "%u with no room, %u late, %u not shared here, %u had before, %u gone by word, %u gone in our game; %d copies now%s",
                    counts.said, counts.said_gone, counts.dropped_ours, counts.listed, counts.heard, counts.made, counts.failed, counts.capped,
                    counts.no_room, counts.late, counts.not_ours, counts.again, counts.gone_by_word, counts.went, copies_now(),
                    counts.kind_off ? " (a kind not made again in its map)" : "");
            counts_said = counts;
        }
    }
}
