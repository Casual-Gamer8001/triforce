/* SPDX-License-Identifier: GPL-3.0-or-later
   ((Triforce) NetPlay, thrown things) A player's bombs, bombchus and boomerang shown in the other games of the same map (the
   same scene and variant: netplay_proto.h np_place), as Squadala's co-op mod shows them (github.com/daurosk/oot-remake-multiplayer,
   lichii/hook/coop_spawn.cpp, coop_projectiles.cpp, docs/spawns.md; GPL-3.0-or-later): each game sends its own (NP_EV_SHOT:
   where each is, 20 times a second while it moves and twice a second while still; blown; gone), and the others make the
   game's own actor for each (Item_Bomb, Item_Bombchu: a copy), put it where its thrower's is each frame while that moves, and
   blow it up where the thrower's blew up (its life 0: the game's own explosion; the copy, left asleep there by the game,
   taken away 1.5 s on). Its blast is a bomb's: a Link beside it is hurt in his own game (the lab, 12-07: our Link 0.6 m from
   a copy's blast lost half a heart with Double Defense, as from our own bombchu; at 1.2 m nothing).
   Enemies take nothing from a copy's blast (Amber's rule, 12-07: the thrower's game hits its own, and the enemy sync carries
   those hits; a copy's would count twice): the life step's first write (nx2/oot_patches.py patch_shot_guard) asks
   hos_netplay_shot_guard, any thread, which leaves an enemy's life (its Life's resource named Enemy_..., or one the walk
   found on an Enemy_ actor) as it was for a hit from a copy (the hit record's attacker is one, or the attacker's place is
   within a metre of one: a copy's place kept 1.5 s past its blast). Link and everything else take it as from any bomb.

   Ours: an Item_Bomb new since the map began that our Link held (his Lifter's held id, +0x1a8, its id +0x458; or right over
   his head) or that flew from beside him, within 1.5 s of being seen; an Item_Bombchu new and within 4 m of him; a
   Weapon_Boomerang new and within 4 m of him (not by another's puppet, whose hand shows theirs), said while it is away from
   him (1.5 m, back at 1 m: each throw a thing of its own). A copy is never ours, nor one appearing beside a copy being made.
   Blown: its life 0 when read; else gone, once it lived 1 s out of his hands (gone in his hands: put away).
   Copies: the game's own actor once their thrower's is out of his hands, placed by the game's setter (as the enemies' copies
   are) at the thrower's newest place, ahead by its speed (0.15 s at most), and left to the game once still; a bomb in its
   thrower's hands and a boomerang shown by their stand-ins (scripts/netplay/puppet_pack.py STAND_INS: the model alone,
   placed each frame: the game's own bomb placed in the air fell out of the hands between frames, and the game's own
   boomerang homed on and hit this game's enemies, Squadala's lessons), the bomb's swapped for the game's own when it is
   thrown (or blows in the hands); a build with no stand-in shows a held bomb once thrown and no boomerang. Gone when their
   thrower's is, or after 6 s with no word of it; forgotten with the map.

   On the game's thread from the frame's head (host/netplay_puppet.c hos_netplay_frame, after the enemies), never in the
   pause menu (the words are kept), no copy made or placed while an event plays. HOS_NETPLAY_SHOTS=0 keeps them (shared unless
   so); HOS_NETPLAY_SHOT_PROBE=1 logs ours and the copies as they go (how each was made, its blast, how far from our Link),
   the guard's counts every 10 s, whether each map's enemies' Lives name them (the guard's first test), and the map's rocks
   and cracked walls as they break. */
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
int hos_netplay_shots_out(int session, uint32_t scene, unsigned variant, const NpShot *e, size_t n);
size_t hos_netplay_shots_in(int session, uint32_t scene, unsigned variant, uint8_t *sender, NpShot *out, size_t cap);
uint64_t hos_netplay_puppet_actor(int id);   /* host/netplay_puppet.c */

#define MANAGER_AT 0x84eb1888ULL
#define LISTS 0x118
#define LIST_HEAD 0x670
#define LIST_COUNT 0x10
#define NODE_OWNER 0x10
#define ACTOR_NODE 0x538
#define WALK_MOST 8192
#define ACTOR_VTABLE 0x84b45e18ULL   /* (main+0x4b25e18) */
#define SET_MATRIX_FN 0x804e6580ULL  /* (main+0x4c6580) */
#define CREATE_FN 0x80392a70ULL
#define TAKE_FN 0x8038fbd0ULL
#define DROP_FN 0x8038fde0ULL
#define DELETE_FN 0x800c6490ULL
#define DEFAULT_STRING_AT 0x84c9dad0ULL
#define FRAME_RARE_RETURN 0x80706ddcULL   /* (the frame head's second caller's return, main+0x6e6ddc) */
#define FLAGS 0x4a8
#define WARP_BIT (1u << 23)
#define ACTOR_ID 0x458      /* (an actor's id, u32: the one a Lifter holds) */
#define LIFTER 0x2c8        /* (its component: its state +0x2b0, the id of the actor it holds +0x1a8) */
#define LIFE 0x2b8
#define HIT_HANDLE 0x240    /* (the hit record a Life is to take: its attacker's handle, the handle's id +0x248, the attacker's
                               place +0x2a0) */
#define HIT_HANDLE_ID 0x248
#define HIT_FROM 0x2a0
#define SCAN_NS 250000000LL      /* (the walk, 4 times a second) */
#define STEP_NS 50000000LL       /* (ours read, 20 times a second) */
#define RESEND_NS 500000000LL    /* (one still: said again twice a second) */
#define CLAIM_NS 1500000000LL    /* (a new bomb is ours if our Link held it, or it flew from him, this soon) */
#define BLOWN_MIN_NS 1000000000LL
#define SILENT_NS 6000000000LL   /* (a copy with no word of it this long goes) */
#define KEEP_NS 1500000000LL     /* (a blown copy's place kept for the guard) */
#define ENDED_NS 3000000000LL    /* (an ended copy's late words dropped this long) */
#define ASK_NS 5000000000LL
#define AHEAD_S 0.15f
#define NEAR_M 1.0f              /* (the guard: an attacker's place this near a copy's) */
#define SEEN_MOST 64
#define COPIES_MOST 24
#define LIVES_MOST 512
#define ASKS_A_FRAME 4
#define SETTLE_FRAMES 10         /* (a copy put where its thrower's lies still this many frames, then left to the game) */
#define BLOCK 0x200
#define BLAST_GONE_NS 1500000000LL   /* (a blown copy taken away this long after its blast: the game leaves it asleep there) */
enum { B_ARG = 0x0, B_NAME = 0x100, B_HANDLE = 0x110, B_TEXT = 0x120, TEXT_CAP = 0x40 };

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
static int shot_kind(const char *name) {
    return !strcmp(name, "Item_Bomb") ? NP_SHOT_BOMB : !strcmp(name, "Item_Bombchu") ? NP_SHOT_BOMBCHU
         : !strcmp(name, "Weapon_Boomerang") ? NP_SHOT_BOOMERANG : 0;
}
static const char *kind_name(int what) {
    return what == NP_SHOT_BOMBCHU ? "Item_Bombchu" : what == NP_SHOT_BOOMERANG ? "Weapon_Boomerang" : "Item_Bomb";
}
/* (a thing's stand-in, scripts/netplay/puppet_pack.py STAND_INS: its model alone; 0 none) */
static const char *stand_name(int what) { return what == NP_SHOT_BOMB ? "NetShot_Bomb" : what == NP_SHOT_BOOMERANG ? "NetShot_Boomerang" : NULL; }
static uint64_t component(uint64_t actor, uint64_t at) {
    const uint64_t comps = ld64(actor + 0x270);
    return comps ? ld64(comps + at) : 0;
}
static uint64_t life_at(uint64_t actor) {   /* (its life's s32, 0 none) */
    const uint64_t life = component(actor, LIFE), v = life ? ld64(life + 0x1c10) : 0;
    return v && ok(v + 8, 4) ? v + 8 : 0;
}
/* (Squadala's Alive: present or asleep, its own node on the list, an actor's vtable) */
static int alive(uint64_t a) {
    const uint32_t st = ld32(a + 0x2c);
    return a && (st == 4 || st == 6) && ld64(a + ACTOR_NODE + NODE_OWNER) == a && ld64(a) == ACTOR_VTABLE;
}
static void read_place(uint64_t a, float pos[3], float rot[4]) {
    float m[9];
    ldv(a + 0x31c, pos, 3), ldv(a + 0x328, m, 9);
    np_quat_of(m, rot);
}
/* (the game's handle for an actor, as a hit record names its attacker: +0x1b0, its id +0x18; 0 none) */
static void handle_of(uint64_t actor, uint64_t *handle, uint32_t *id) {
    *handle = 0, *id = 0xffffffffu;
    if (!actor || !ok(actor + 0x1b0, 8)) return;
    const uint64_t h = __atomic_load_n((const uint64_t *)GP(actor + 0x1b0), __ATOMIC_ACQUIRE);
    const uint32_t i = ld32(actor + 0x18);
    if (h && ok(h + 0x40, 0x10) && ld64(h + 0x40) == actor && ld32(h + 0x48) == i) *handle = h, *id = i;
}

/* ---- the guard's tables: the copies' marks and the enemies' Lives, published by the game's thread under a sequence lock
   (one writer; a reader meeting a write leaves the hit as it is) ---- */
typedef struct {
    uint64_t handle;
    uint32_t handle_id;
    float pos[3];
    int64_t until;
} Mark;
static Mark marks[COPIES_MOST];
static uint64_t lives[LIVES_MOST];
static uint32_t marks_seq, marks_n, lives_seq, lives_n;
static uint32_t guard_asked, guard_cancelled, guard_by_place, guard_not_enemy;

static void publish_marks(const Mark *m, uint32_t n) {
    const uint32_t s = __atomic_load_n(&marks_seq, __ATOMIC_RELAXED);
    __atomic_store_n(&marks_seq, s + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    for (uint32_t i = 0; i < n && i < COPIES_MOST; i++) {
        __atomic_store_n(&marks[i].handle, m[i].handle, __ATOMIC_RELAXED);
        __atomic_store_n(&marks[i].handle_id, m[i].handle_id, __ATOMIC_RELAXED);
        for (int k = 0; k < 3; k++) {
            uint32_t bits;
            memcpy(&bits, &m[i].pos[k], 4);
            __atomic_store_n((uint32_t *)&marks[i].pos[k], bits, __ATOMIC_RELAXED);
        }
        __atomic_store_n(&marks[i].until, m[i].until, __ATOMIC_RELAXED);
    }
    __atomic_store_n(&marks_n, n < COPIES_MOST ? n : COPIES_MOST, __ATOMIC_RELAXED);
    __atomic_store_n(&marks_seq, s + 2, __ATOMIC_RELEASE);
}
static void publish_lives(const uint64_t *l, uint32_t n) {
    const uint32_t s = __atomic_load_n(&lives_seq, __ATOMIC_RELAXED);
    __atomic_store_n(&lives_seq, s + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    for (uint32_t i = 0; i < n && i < LIVES_MOST; i++) __atomic_store_n(&lives[i], l[i], __ATOMIC_RELAXED);
    __atomic_store_n(&lives_n, n < LIVES_MOST ? n : LIVES_MOST, __ATOMIC_RELAXED);
    __atomic_store_n(&lives_seq, s + 2, __ATOMIC_RELEASE);
}
/* (a Life its resource names an enemy's: Enemy_..., inline at +88 as Link's names "Player", host/hos_main.c hos_oot_is_player) */
static int life_named_enemy(uint64_t life) {
    const uint64_t res = ld64(life + 16);
    return res && ok(res + 88, 6) && !memcmp(GP(res + 88), "Enemy_", 6);
}
static int life_listed(uint64_t life) {   /* (any thread: the walk found it on an Enemy_ actor) */
    const uint32_t s = __atomic_load_n(&lives_seq, __ATOMIC_ACQUIRE);
    if (s & 1) return 0;
    const uint32_t n = __atomic_load_n(&lives_n, __ATOMIC_RELAXED);
    int found = 0;
    for (uint32_t i = 0; i < n && i < LIVES_MOST && !found; i++) found = __atomic_load_n(&lives[i], __ATOMIC_RELAXED) == life;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    return found && __atomic_load_n(&lives_seq, __ATOMIC_RELAXED) == s;
}

/* nx2/oot_patches.py patch_shot_guard, any of the game's threads: the life step is about to take a hit off this Life (1: leave
   its life as it is, the hit a copy's on an enemy) */
int hos_netplay_shot_guard(Ctx *c, uint64_t life) {
    (void)c;
    if (!__atomic_load_n(&marks_n, __ATOMIC_RELAXED) || !ok(life + HIT_HANDLE, 0x70)) return 0;   /* (no copy: at once) */
    const uint32_t s = __atomic_load_n(&marks_seq, __ATOMIC_ACQUIRE);
    if (s & 1) return 0;
    Mark m[COPIES_MOST];
    const uint32_t n = __atomic_load_n(&marks_n, __ATOMIC_RELAXED);
    for (uint32_t i = 0; i < n && i < COPIES_MOST; i++) {
        m[i].handle = __atomic_load_n(&marks[i].handle, __ATOMIC_RELAXED);
        m[i].handle_id = __atomic_load_n(&marks[i].handle_id, __ATOMIC_RELAXED);
        for (int k = 0; k < 3; k++) {
            const uint32_t bits = __atomic_load_n((const uint32_t *)&marks[i].pos[k], __ATOMIC_RELAXED);
            memcpy(&m[i].pos[k], &bits, 4);
        }
        m[i].until = __atomic_load_n(&marks[i].until, __ATOMIC_RELAXED);
    }
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&marks_seq, __ATOMIC_RELAXED) != s) return 0;
    const uint64_t handle = ld64(life + HIT_HANDLE);
    const uint32_t handle_id = ld32(life + HIT_HANDLE_ID);
    float from[3];
    ldv(life + HIT_FROM, from, 3);
    const int64_t now = hos_now_ns();
    int how = 0;
    for (uint32_t i = 0; i < n && i < COPIES_MOST && !how; i++) {
        if (now > m[i].until) continue;
        if (handle && m[i].handle == handle && m[i].handle_id == handle_id) how = 1;
        else if (dist2(from, m[i].pos) < NEAR_M * NEAR_M) how = 2;
    }
    __atomic_fetch_add(&guard_asked, 1, __ATOMIC_RELAXED);
    if (!how) return 0;
    if (!life_named_enemy(life) && !life_listed(life)) {
        __atomic_fetch_add(&guard_not_enemy, 1, __ATOMIC_RELAXED);
        return 0;
    }
    __atomic_fetch_add(&guard_cancelled, 1, __ATOMIC_RELAXED);
    if (how == 2) __atomic_fetch_add(&guard_by_place, 1, __ATOMIC_RELAXED);
    return 1;
}

/* ---- ours ---- */
enum { S_OLD, S_WATCH, S_OURS, S_NOT, S_COPY };
typedef struct {
    uint64_t actor, life;
    uint32_t actor_id, id, seq;
    uint8_t what, state, held, sent_held, blown, missed, out;   /* (out: a boomerang away from Link, its words going) */
    int32_t life_now;
    int64_t seen_at, read_at, sent_at;
    float first[3], link_first[3], pos[3], rot[4], vel[3], sent_pos[3], sent_rot[4];
} Seen;
static Seen seen[SEEN_MOST];
static int n_seen;
static uint32_t next_id;
typedef struct {   /* (the probe's: a rock or cracked wall of the map, watched for its break) */
    uint64_t actor;
    uint32_t actor_id, state;
    float pos[3];
    char name[48];
} Watched;
static Watched breaks[16];
static int n_breaks;

/* ---- the copies ---- */
enum { C_FREE, C_WANT, C_ASKED, C_LIVE, C_ENDED };
typedef struct {
    uint8_t phase, sender, what, blow_due, gone_due, blown, settled;
    uint8_t held;    /* (its thrower's newest word says it is in their hands) */
    uint8_t stand;   /* (the actor asked for or out is its stand-in, not the game's own) */
    uint8_t said;    /* (the probe's: its state told once made) */
    uint32_t id, seq, actor_id;
    uint64_t actor, handle;
    uint32_t handle_id;
    int64_t heard_at, asked_at, made_at, ended_at, newest_at;
    float pos[3], rot[4], vel[3];   /* (its thrower's, as last heard) */
    float shown[3];                 /* (where it was last put) */
} Copy;
static Copy copies[COPIES_MOST];
static uint64_t blocks;
static unsigned copies_made, copies_blown, copies_failed, words_heard, words_lost, ours_sent;
static uint8_t stand_missing[4];   /* (by kind: its stand-in was not made once, so this build has none) */
/* (what a copy is to be now: its stand-in (1) while held or a boomerang, the game's own (0) to fly, lie and blow; -1 nothing
   (held, with no stand-in: shown once thrown)) */
static int wants_stand(const Copy *k) {
    if (k->what == NP_SHOT_BOOMERANG) return stand_missing[k->what] ? -1 : 1;
    if (k->blow_due || !k->held || k->what != NP_SHOT_BOMB) return 0;
    return stand_missing[k->what] ? -1 : 1;
}

static int is_copy(uint64_t a, uint32_t aid) {   /* (by its id too: an ended copy's place may be a new actor's by now) */
    for (int i = 0; i < COPIES_MOST; i++)
        if ((copies[i].phase == C_LIVE || copies[i].phase == C_ENDED) && copies[i].actor == a && copies[i].actor_id == aid) return 1;
    return 0;
}
static int asking_near(int what, const float p[3]) {   /* (a copy being made there: what appears there may be it) */
    for (int i = 0; i < COPIES_MOST; i++)
        if (copies[i].phase == C_ASKED && !copies[i].stand && copies[i].what == what && dist2(copies[i].shown, p) < 2.0f * 2.0f) return 1;
    return 0;
}

static void say_shot(const char *what, const NpShot *e) {
    hos_log("netplay: shots: %s %s #%u: %s at %.2f %.2f %.2f, speed %.2f%s", what, kind_name(e->what), (unsigned)e->id,
            e->step == NP_SHOT_BLOWN ? "blown" : e->step == NP_SHOT_GONE ? "gone" : "here", e->pos[0], e->pos[1], e->pos[2],
            sqrtf(e->vel[0] * e->vel[0] + e->vel[1] * e->vel[1] + e->vel[2] * e->vel[2]), e->flags & NP_SHOT_HELD ? ", held" : "");
}
static void entry_of(const Seen *e, uint8_t step, NpShot *out) {
    memset(out, 0, sizeof *out);
    out->id = e->id, out->what = e->what, out->step = step, out->flags = e->held ? NP_SHOT_HELD : 0;
    memcpy(out->pos, e->pos, sizeof out->pos), memcpy(out->rot, e->rot, sizeof out->rot), memcpy(out->vel, e->vel, sizeof out->vel);
}

/* the actor for a copy asked for where its thrower's is: the game's own, or its stand-in (1) */
static int ask(Ctx *c, Copy *k, int slot, int stand) {
    const uint64_t manager = ld64(MANAGER_AT), dflt = ld64(DEFAULT_STRING_AT);
    if (!manager || (!blocks && !(blocks = hos_region_alloc(BLOCK * COPIES_MOST, 0x1000)))) return 0;
    const uint64_t b = blocks + BLOCK * (uint64_t)slot;
    float rows[9];
    const float scale[3] = {1, 1, 1};
    np_rows_of(k->rot, rows);
    memset(GP(b), 0, BLOCK);
    memcpy(GP(b + B_ARG + 0x0), k->pos, 12), memcpy(GP(b + B_ARG + 0xc), rows, 36), memcpy(GP(b + B_ARG + 0x30), scale, 12);
    memcpy(GP(b + B_ARG + 0x40), &dflt, 8);
    *(uint8_t *)GP(b + B_ARG + 0x98) = 1;
    snprintf((char *)GP(b + B_TEXT), TEXT_CAP, "%s", stand ? stand_name(k->what) : kind_name(k->what));
    const uint64_t text = b + B_TEXT, cap = TEXT_CAP;
    memcpy(GP(b + B_NAME), &text, 8), memcpy(GP(b + B_NAME + 8), &cap, 8);
    call5(c, CREATE_FN, manager, b + B_NAME, b + B_ARG, b + B_HANDLE, 1);
    k->phase = C_ASKED, k->asked_at = hos_now_ns(), k->actor = 0, k->stand = (uint8_t)stand, k->settled = 0;
    memcpy(k->shown, k->pos, sizeof k->shown);
    return 1;
}
static void end_copy(Copy *k, int64_t now) { k->phase = C_ENDED, k->ended_at = now; }

static void put(Ctx *c, Copy *k, const float pos[3]) {   /* (the game's own: by its setter, as its physics has it) */
    float m[12];
    memcpy(m, pos, 12), np_rows_of(k->rot, m + 3);
    memcpy(GP(k->actor + 0x31c), m, sizeof m);
    call5(c, SET_MATRIX_FN, k->actor, 0, 0, 0, 0);
    memcpy(k->shown, pos, sizeof k->shown);
}
static void put_stand(Copy *k, const float pos[3]) {   /* (a stand-in, no physics: its place and the pending one, as a puppet's) */
    float m[12];
    memcpy(m, pos, 12), np_rows_of(k->rot, m + 3);
    memcpy(GP(k->actor + 0x31c), m, sizeof m), memcpy(GP(k->actor + 0x358), m, sizeof m);
    memcpy(k->shown, pos, sizeof k->shown);
}
static void blow(Ctx *c, Copy *k, int64_t now, int probe) {
    put(c, k, k->pos);
    const uint64_t l = life_at(k->actor);
    if (l) *(int32_t *)GP(l) = 0;   /* (the game's own explosion: its fire and sound) */
    k->blown = 1, copies_blown++;
    end_copy(k, now);
    if (probe || !l) {
        const uint64_t link = oot_link_actor();
        float at[3] = {0, 0, 0};
        if (link) ldv(link + 0x31c, at, 3);
        hos_log("netplay: shots: player %u's %s #%u blown at %.2f %.2f %.2f, %.2f m from our Link%s", k->sender, kind_name(k->what), (unsigned)k->id,
                k->pos[0], k->pos[1], k->pos[2], link ? sqrtf(dist2(at, k->pos)) : -1.0f, l ? "" : " (no life to set: not blown)");
    }
}
static void drop_copy(Ctx *c, Copy *k, int64_t now, const char *why, int probe) {
    if (k->phase == C_LIVE && alive(k->actor)) call5(c, DELETE_FN, k->actor, 0, 0, 0, 0);
    if (probe) hos_log("netplay: shots: player %u's %s #%u away (%s)", k->sender, kind_name(k->what), (unsigned)k->id, why);
    end_copy(k, now);
}

/* another player's word of one of theirs */
static void hear(uint8_t sender, const NpShot *w, int64_t now, int probe) {
    if (!w->what || w->what > NP_SHOT_BOOMERANG) return;
    words_heard++;
    Copy *k = NULL;
    for (int i = 0; i < COPIES_MOST && !k; i++)
        if (copies[i].phase != C_FREE && copies[i].sender == sender && copies[i].id == w->id) k = &copies[i];
    if (k && k->phase == C_ENDED) return;   /* (its end is had: late words) */
    if (!k) {
        const int held = w->step == NP_SHOT_MOVE && (w->flags & NP_SHOT_HELD);
        if (w->step == NP_SHOT_GONE || (held && stand_missing[w->what])) return;   /* (nothing to show yet) */
        for (int i = 0; i < COPIES_MOST && !k; i++)
            if (copies[i].phase == C_FREE) k = &copies[i];
        if (!k) {
            if (!words_lost++) hos_log("netplay: shots: no room for another copy (%d)", COPIES_MOST);
            return;
        }
        memset(k, 0, sizeof *k);
        k->phase = C_WANT, k->sender = sender, k->what = w->what, k->id = w->id;
        if (probe) say_shot("player's new", w);
    } else if (w->seq && k->seq && (int32_t)(w->seq - k->seq) <= 0) return;   /* (older than one had) */
    k->seq = w->seq, k->heard_at = k->newest_at = now, k->held = (w->flags & NP_SHOT_HELD) != 0;
    memcpy(k->pos, w->pos, sizeof k->pos), memcpy(k->rot, w->rot, sizeof k->rot), memcpy(k->vel, w->vel, sizeof k->vel);
    const float r = k->rot[0] * k->rot[0] + k->rot[1] * k->rot[1] + k->rot[2] * k->rot[2] + k->rot[3] * k->rot[3];
    if (!(r > 0.5f && r < 1.5f)) k->rot[0] = k->rot[1] = k->rot[2] = 0, k->rot[3] = 1;   /* (no rotation said: upright) */
    if (w->step == NP_SHOT_BLOWN && k->what != NP_SHOT_BOOMERANG) k->blow_due = 1;
    else if (w->step != NP_SHOT_MOVE) k->gone_due = 1;
}

/* each frame, out of the pause menu and events: the copies made, placed, blown and let go */
static void act(Ctx *c, int64_t now, int probe) {
    int asks = 0;
    for (int i = 0; i < COPIES_MOST; i++) {
        Copy *k = &copies[i];
        if (k->phase == C_ENDED && k->blown && k->actor) {   /* (a blown copy: taken away once its blast has played, as the game
                                                                leaves it asleep there) */
            const int there = alive(k->actor) && ld32(k->actor + ACTOR_ID) == k->actor_id;
            if (!there) {
                if (probe) hos_log("netplay: shots: player %u's %s #%u went %lld ms after its blast", k->sender, kind_name(k->what), (unsigned)k->id,
                                   (long long)((now - k->ended_at) / 1000000));
                k->actor = 0;
            } else if (now - k->ended_at >= BLAST_GONE_NS) {
                if (probe)
                    hos_log("netplay: shots: player %u's %s #%u taken away %lld ms after its blast (state %u, life %d)", k->sender, kind_name(k->what),
                            (unsigned)k->id, (long long)((now - k->ended_at) / 1000000), ld32(k->actor + 0x2c),
                            life_at(k->actor) ? *(const int32_t *)GP(life_at(k->actor)) : -1);
                call5(c, DELETE_FN, k->actor, 0, 0, 0, 0);
                k->actor = 0;
            }
        }
        const int want = wants_stand(k);
        switch (k->phase) {
        case C_WANT:
            if (k->gone_due || now - k->heard_at > SILENT_NS) k->phase = C_FREE;
            else if (want < 0) {   /* (held, with no stand-in: shown once thrown; a boomerang with none: never) */
                if (k->what == NP_SHOT_BOOMERANG) end_copy(k, now);
            } else if (asks < ASKS_A_FRAME && ask(c, k, i, want)) asks++;
            break;
        case C_ASKED: {
            const uint64_t req = ld64(blocks + BLOCK * (uint64_t)i + B_HANDLE);
            const uint32_t st = req ? ld32(req) & 0xffff : 0;
            if (st == 3) {
                k->actor = ld64(req + 8);
                call5(c, TAKE_FN, req, 1, 0, 0, 0);
                memset(GP(blocks + BLOCK * (uint64_t)i + B_HANDLE), 0, 8);
                k->phase = C_LIVE, k->made_at = now, k->actor_id = ld32(k->actor + ACTOR_ID), copies_made++;
                if (probe)
                    hos_log("netplay: shots: player %u's %s #%u made after %lld ms%s", k->sender, kind_name(k->what), (unsigned)k->id,
                            (long long)((now - k->asked_at) / 1000000), k->stand ? " (its stand-in)" : "");
            } else if (st == 4 || st == 5 || st == 6 || now - k->asked_at > ASK_NS) {
                if (st == 4) call5(c, DROP_FN, req, 0, 0, 0, 0);
                copies_failed++;
                hos_log("netplay: shots: player %u's %s #%u not made (request state %u%s)%s", k->sender, kind_name(k->what), (unsigned)k->id, st,
                        st ? "" : ", no answer in 5 s", k->stand ? ": no stand-in in this build, the game's own shown once thrown" : "");
                if (k->stand) stand_missing[k->what] = 1, k->phase = C_WANT;   /* (the game's own when it is not held) */
                else end_copy(k, now);
            }
            break;
        }
        default:
            break;
        }
        if (k->phase != C_LIVE) continue;
        if (!alive(k->actor)) {   /* (not yet present (a second at most); else blown by itself, or the game took it) */
            if (now - k->made_at < 1000000000LL) continue;
            if (probe) hos_log("netplay: shots: player %u's %s #%u went by itself", k->sender, kind_name(k->what), (unsigned)k->id);
            k->blown = !k->stand;   /* (most likely its own blast: its place kept for the guard) */
            end_copy(k, now);
            continue;
        }
        if (want >= 0 && want != k->stand) {   /* (thrown from the hands, or lifted again: the other actor) */
            call5(c, DELETE_FN, k->actor, 0, 0, 0, 0);
            if (probe)
                hos_log("netplay: shots: player %u's %s #%u %s", k->sender, kind_name(k->what), (unsigned)k->id,
                        want ? "lifted: its stand-in from now" : "out of the hands: the game's own from now");
            k->phase = C_WANT;
            continue;
        }
        if (k->stand) {   /* (a stand-in: placed each frame where its thrower's is, ahead by its speed) */
            if (k->gone_due) drop_copy(c, k, now, "its thrower's is gone", probe);
            else if (now - k->heard_at > SILENT_NS) drop_copy(c, k, now, "no word of it in 6 s", probe);
            else {
                float ahead = (float)(now - k->newest_at) / 1e9f, at[3];
                if (ahead > AHEAD_S) ahead = AHEAD_S;
                for (int j = 0; j < 3; j++) at[j] = k->pos[j] + k->vel[j] * ahead;
                put_stand(k, at);
            }
            continue;
        }
        handle_of(k->actor, &k->handle, &k->handle_id);
        if (probe && !k->said && now - k->made_at >= 100000000LL)   /* (the lab's: how the game made it) */
            k->said = 1, hos_log("netplay: shots: player %u's %s #%u: state %u, sleep reasons %#x, life %d", k->sender, kind_name(k->what),
                                 (unsigned)k->id, ld32(k->actor + 0x2c), ld32(k->actor + 0x30) & 0x3ff,
                                 life_at(k->actor) ? *(const int32_t *)GP(life_at(k->actor)) : -1);
        if (k->gone_due) drop_copy(c, k, now, "its thrower's is gone", probe);
        else if (k->blow_due) blow(c, k, now, probe);
        else if (now - k->heard_at > SILENT_NS) drop_copy(c, k, now, "no word of it in 6 s", probe);
        else {
            const float speed2 = k->vel[0] * k->vel[0] + k->vel[1] * k->vel[1] + k->vel[2] * k->vel[2];
            if (speed2 > 0.1f * 0.1f) {
                float ahead = (float)(now - k->newest_at) / 1e9f, at[3];
                if (ahead > AHEAD_S) ahead = AHEAD_S;
                for (int j = 0; j < 3; j++) at[j] = k->pos[j] + k->vel[j] * ahead;
                put(c, k, at), k->settled = 0;
            } else if (k->settled < SETTLE_FRAMES) {
                put(c, k, k->pos);
                if (++k->settled == SETTLE_FRAMES && ok(k->actor + FLAGS, 4))   /* (left to the game: the setter's mark cleared once) */
                    __atomic_fetch_and((uint32_t *)GP(k->actor + FLAGS), ~WARP_BIT, __ATOMIC_RELAXED);
            }
        }
    }
}

/* our Link holds it: his Lifter's held id is its id, or it is right over his head */
static int held_by(uint64_t link, uint64_t a, const float pos[3], const float link_pos[3]) {
    const uint64_t lifter = component(link, LIFTER);
    if (lifter && ok(lifter + 0x2b0, 4) && ld32(lifter + 0x2b0) && ld32(lifter + 0x1a8) == ld32(a + ACTOR_ID)) return 1;
    const float dx = pos[0] - link_pos[0], dy = pos[1] - link_pos[1], dz = pos[2] - link_pos[2];
    return dx * dx + dz * dz < 0.9f * 0.9f && dy > 0.3f && dy < 2.8f;
}
/* nearer another player's puppet (within 2 m) than our Link (host/netplay_puppet.c): what it holds is shown by our game, not
   thrown by us */
static int near_puppet(const float p[3], const float link_pos[3]) {
    const float ours = dist2(p, link_pos);
    for (int id = 1; id <= NP_MAX_PLAYERS; id++) {
        const uint64_t a = hos_netplay_puppet_actor(id);
        float q[3];
        if (!a || !ok(a + 0x31c, 12)) continue;
        ldv(a + 0x31c, q, 3);
        if (dist2(p, q) < 2.0f * 2.0f && dist2(p, q) < ours) return 1;
    }
    return 0;
}

static void send_ours(int session, uint32_t scene, unsigned variant, const NpShot *e, size_t n) {
    if (n && session) hos_netplay_shots_out(session, scene, variant, e, n), ours_sent += (unsigned)n;
}

/* host/netplay_puppet.c, the game's thread, once a frame while Link is in a steady map (event: one plays; map: when that map
   began; scene and variant: its place's np_scene_id, the map's np_place) */
void hos_netplay_shots_frame(Ctx *c, int event, int64_t map, uint32_t scene, unsigned variant) {
    static int checked, share, probe;
    if (!checked) {
        checked = 1;
        share = !getenv("HOS_NETPLAY_SHOTS") || atoi(getenv("HOS_NETPLAY_SHOTS")) != 0;   /* (on unless =0) */
        probe = getenv("HOS_NETPLAY_SHOT_PROBE") && atoi(getenv("HOS_NETPLAY_SHOT_PROBE")) == 1;
        if (share || probe)
            hos_log("netplay: shots: %s%s", share ? "bombs and bombchus shared (HOS_NETPLAY_SHOTS=0: not)" : "not shared",
                    probe ? ", probed (HOS_NETPLAY_SHOT_PROBE=1)" : "");
        next_id = (uint32_t)(hos_now_ns() / 1000000);   /* (a new run's ids are not an old run's, which the others may keep) */
    }
    if (!share && !probe) return;
    const int64_t now = hos_now_ns();
    static int64_t ran_at;
    if (c->x[30] == FRAME_RARE_RETURN || (ran_at && now - ran_at < 2000000LL)) return;   /* (once a frame) */
    ran_at = now;
    const int session = share ? hos_netplay_save_session() : 0, self = session ? hos_netplay_objs_self() : 0;
    static int64_t map_was = -1, next_scan, next_step, said_at;
    static int session_was = -1, fresh, named, unnamed, bombish;
    if (map != map_was || session != session_was) {   /* (another map or join: the old one's copies and ours forgotten) */
        for (int i = 0; i < COPIES_MOST; i++) {
            if (map == map_was && copies[i].phase == C_LIVE && alive(copies[i].actor)) call5(c, DELETE_FN, copies[i].actor, 0, 0, 0, 0);
            copies[i].phase = C_FREE;
        }
        publish_marks(NULL, 0), publish_lives(NULL, 0);
        if (map != map_was) n_seen = 0, n_breaks = 0, fresh = 1, named = unnamed = bombish = 0;
        else for (int i = 0; i < n_seen; i++) if (seen[i].state == S_OURS || seen[i].state == S_WATCH) seen[i].state = S_NOT;
        map_was = map, session_was = session, next_scan = next_step = now;
    }
    const int paused = oot_paused(), acting = !paused && !event;
    if (self) {   /* (the others' words of this map: kept in the pause menu too) */
        NpShot in[64];
        uint8_t sender = 0;
        size_t got;
        for (int k = 0; k < 64 && (got = hos_netplay_shots_in(session, scene, variant, &sender, in, 64)); k++)
            for (size_t i = 0; i < got; i++)
                if (sender != (uint8_t)self) hear(sender, &in[i], now, probe);
    }
    if (acting && self) act(c, now, probe);
    if (!paused && now >= next_step) {   /* (20 times a second: ours read and said, the walk 4 times a second) */
        next_step += STEP_NS;
        if (next_step < now) next_step = now + STEP_NS;
        const uint64_t link = oot_link_actor();
        float link_pos[3] = {0, 0, 0};
        if (link) ldv(link + 0x31c, link_pos, 3);
        if (probe) {   /* (the lab's: our Link's life as it changes, and each hit the guard took off) */
            static int32_t link_life_was = -1;
            static uint32_t cancelled_was;
            const uint64_t ll = link ? life_at(link) : 0;
            const int32_t life_now = ll ? *(const int32_t *)GP(ll) : -1;
            if (life_now >= 0 && life_now != link_life_was) {
                if (link_life_was >= 0) hos_log("netplay: shots: our Link's life %d -> %d", (int)link_life_was, (int)life_now);
                link_life_was = life_now;
            }
            const uint32_t cancelled = __atomic_load_n(&guard_cancelled, __ATOMIC_RELAXED);
            if (cancelled != cancelled_was)
                hos_log("netplay: shots: the guard took %u hit(s) off an enemy (%u by the attacker's place in all)", (unsigned)(cancelled - cancelled_was),
                        __atomic_load_n(&guard_by_place, __ATOMIC_RELAXED)), cancelled_was = cancelled;
        }
        NpShot out[SEEN_MOST];
        size_t n_out = 0;
        if (now >= next_scan) {
            next_scan = now + SCAN_NS;
            static uint64_t actors[WALK_MOST];
            static uint64_t found[LIVES_MOST];
            uint32_t n_found = 0;
            int n = 0;
            if (walk(actors, WALK_MOST, &n)) {
                for (int i = 0; i < n_seen; i++) seen[i].missed++;
                for (int j = 0; j < n; j++) {
                    const uint64_t a = actors[j];
                    char name[48];
                    name_of(a, name, sizeof name);
                    if (!strncmp(name, "Enemy_", 6)) {   /* (the guard's: the enemies' Lives) */
                        const uint64_t life = component(a, LIFE);
                        if (life && n_found < LIVES_MOST) {
                            found[n_found++] = life;
                            if (life_named_enemy(life)) named++;
                            else unnamed++;
                        }
                        continue;
                    }
                    if (probe && fresh && (strstr(name, "Bomb") || strstr(name, "Break") || strstr(name, "Rock") || strstr(name, "Crack")) &&
                        bombish++ < 32) {   /* (the map's bomb flowers, rocks and cracked walls, for the lab) */
                        float p[3];
                        ldv(a + 0x31c, p, 3);
                        hos_log("netplay: shots: the map has %s at %.2f %.2f %.2f", name, p[0], p[1], p[2]);
                        if (n_breaks < 16 && (strstr(name, "Crack") || strstr(name, "BrokenRock"))) {   /* (watched: does it break?) */
                            Watched *b = &breaks[n_breaks++];
                            b->actor = a, b->actor_id = ld32(a + ACTOR_ID), b->state = ld32(a + 0x2c);
                            memcpy(b->pos, p, sizeof p), snprintf(b->name, sizeof b->name, "%s", name);
                        }
                    }
                    const int what = shot_kind(name);
                    if (!what) continue;
                    const uint32_t aid = ld32(a + ACTOR_ID);
                    Seen *e = NULL;
                    for (int i = 0; i < n_seen && !e; i++)
                        if (seen[i].actor == a && seen[i].actor_id == aid && seen[i].what == what) e = &seen[i];
                    if (e) {
                        e->missed = 0;
                        continue;
                    }
                    float p[3], r[4];
                    read_place(a, p, r);
                    int state;
                    if (fresh) state = S_OLD;
                    else if (is_copy(a, aid)) state = S_COPY;
                    else if (asking_near(what, p)) continue;   /* (the next walk knows whether it is the copy) */
                    else state = S_WATCH;
                    if (n_seen == SEEN_MOST) continue;
                    e = &seen[n_seen++];
                    memset(e, 0, sizeof *e);
                    e->actor = a, e->actor_id = aid, e->what = (uint8_t)what, e->state = (uint8_t)state, e->seen_at = e->read_at = now;
                    e->life = life_at(a), e->life_now = e->life ? *(const int32_t *)GP(e->life) : 1;
                    memcpy(e->first, p, sizeof p), memcpy(e->pos, p, sizeof p), memcpy(e->rot, r, sizeof r), memcpy(e->link_first, link_pos, sizeof link_pos);
                    if (probe)
                        hos_log("netplay: shots: %s seen at %.2f %.2f %.2f, %.2f m from Link (%s)", name, p[0], p[1], p[2], sqrtf(dist2(p, link_pos)),
                                state == S_OLD ? "there when the map began" : state == S_COPY ? "a copy" : "new");
                }
                publish_lives(found, n_found);
                fresh = 0;
                for (int j = 0; probe && j < n_breaks; j++) {   /* (the lab's: a watched rock or cracked wall that broke or changed) */
                    Watched *b = &breaks[j];
                    const int there = alive(b->actor) && ld32(b->actor + ACTOR_ID) == b->actor_id;
                    const uint32_t st = there ? ld32(b->actor + 0x2c) : 0;
                    if (!there) {
                        hos_log("netplay: shots: %s at %.2f %.2f %.2f is gone (broken)", b->name, b->pos[0], b->pos[1], b->pos[2]);
                        breaks[j--] = breaks[--n_breaks];
                    } else if (st != b->state) {
                        hos_log("netplay: shots: %s at %.2f %.2f %.2f: state %u -> %u", b->name, b->pos[0], b->pos[1], b->pos[2], b->state, st);
                        b->state = st;
                    }
                }
            }
        }
        for (int i = 0; i < n_seen; i++) {   /* (ours and the new: read, claimed, said) */
            Seen *e = &seen[i];
            char name[48] = "";
            int there = alive(e->actor) && ld32(e->actor + ACTOR_ID) == e->actor_id && e->missed < 2;
            if (there) name_of(e->actor, name, sizeof name), there = shot_kind(name) == e->what;
            if (!there) {
                if (e->state == S_OURS && e->what == NP_SHOT_BOOMERANG) {   /* (caught, or gone: its copies go) */
                    if (e->out && n_out < SEEN_MOST) {
                        e->seq++, entry_of(e, NP_SHOT_GONE, &out[n_out]), out[n_out].seq = e->seq;
                        if (probe) say_shot("ours", &out[n_out]);
                        n_out++;
                    }
                } else if (e->state == S_OURS && !e->blown && n_out < SEEN_MOST) {
                    const int blown = e->life_now <= 0 || (!e->held && now - e->seen_at >= BLOWN_MIN_NS);
                    e->seq++, entry_of(e, blown ? NP_SHOT_BLOWN : NP_SHOT_GONE, &out[n_out]), out[n_out].seq = e->seq;
                    if (probe) say_shot("ours", &out[n_out]);
                    n_out++;
                }
                seen[i--] = seen[--n_seen];
                continue;
            }
            if (e->state != S_WATCH && e->state != S_OURS) continue;
            float p[3], r[4];
            read_place(e->actor, p, r);
            const float dt = (float)(now - e->read_at) / 1e9f;
            if (dt > 0.01f)
                for (int k = 0; k < 3; k++) e->vel[k] = (p[k] - e->pos[k]) / dt;
            memcpy(e->pos, p, sizeof p), memcpy(e->rot, r, sizeof r), e->read_at = now;
            e->life = life_at(e->actor), e->life_now = e->life ? *(const int32_t *)GP(e->life) : 1;
            e->held = e->what == NP_SHOT_BOMB && link && held_by(link, e->actor, p, link_pos);
            const float speed = sqrtf(e->vel[0] * e->vel[0] + e->vel[1] * e->vel[1] + e->vel[2] * e->vel[2]);
            if (e->state == S_WATCH) {
                const int near_link = dist2(e->first, e->link_first) < (e->what == NP_SHOT_BOMB ? 3.0f * 3.0f : 4.0f * 4.0f);
                const int puppet_s = e->what == NP_SHOT_BOOMERANG && near_puppet(e->first, e->link_first);   /* (a puppet's in its hand: its player's) */
                if (!puppet_s && (e->what != NP_SHOT_BOMB ? near_link : e->held || (near_link && speed > 1.5f))) {
                    e->state = S_OURS, e->id = ++next_id;
                    if (probe) hos_log("netplay: shots: our %s #%u (%s)", kind_name(e->what), (unsigned)e->id, e->held ? "held" : "from beside Link");
                } else if (e->what != NP_SHOT_BOMB || now - e->seen_at > CLAIM_NS) {
                    e->state = S_NOT;
                    if (probe) hos_log("netplay: shots: %s at %.2f %.2f %.2f not ours", kind_name(e->what), p[0], p[1], p[2]);
                    continue;
                }
            }
            if (e->state == S_OURS && e->what == NP_SHOT_BOOMERANG && n_out < SEEN_MOST) {   /* (said while away from Link's hand alone) */
                const float dx = p[0] - link_pos[0], dz = p[2] - link_pos[2], flat = dx * dx + dz * dz;
                const int away = e->out ? flat > 1.0f * 1.0f : flat > 1.5f * 1.5f;
                if (away && !e->out) e->out = 1, e->id = ++next_id, e->seq = 0, e->sent_at = 0;   /* (each throw a thing of its own) */
                else if (!away && e->out) {
                    e->out = 0, e->seq++, entry_of(e, NP_SHOT_GONE, &out[n_out]), out[n_out].seq = e->seq;
                    if (probe) say_shot("ours (back)", &out[n_out]);
                    n_out++;
                    continue;
                }
                if (!e->out) continue;
            }
            if (e->state != S_OURS || e->blown || n_out == SEEN_MOST) continue;
            if (e->what != NP_SHOT_BOOMERANG && e->life && e->life_now <= 0) {   /* (its blast: the game's, now) */
                e->blown = 1, e->seq++, entry_of(e, NP_SHOT_BLOWN, &out[n_out]), out[n_out].seq = e->seq;
                if (probe) say_shot("ours", &out[n_out]);
                n_out++;
                continue;
            }
            const float turn = fabsf(r[0] - e->sent_rot[0]) + fabsf(r[1] - e->sent_rot[1]) + fabsf(r[2] - e->sent_rot[2]) + fabsf(r[3] - e->sent_rot[3]);
            if (!e->sent_at || dist2(p, e->sent_pos) > 0.01f * 0.01f || turn > 0.02f || e->held != e->sent_held || now - e->sent_at >= RESEND_NS) {
                e->seq++, entry_of(e, NP_SHOT_MOVE, &out[n_out]), out[n_out].seq = e->seq;
                if (probe && !e->sent_at) say_shot("ours", &out[n_out]);
                n_out++;
                memcpy(e->sent_pos, p, sizeof p), memcpy(e->sent_rot, r, sizeof r), e->sent_held = e->held, e->sent_at = now;
            }
        }
        if (self) send_ours(session, scene, variant, out, n_out);
    }
    {   /* (the guard's marks: the copies out, and the blown ones' places a while) */
        Mark m[COPIES_MOST];
        uint32_t n = 0;
        for (int i = 0; i < COPIES_MOST; i++) {
            const Copy *k = &copies[i];
            if (k->phase == C_LIVE && !k->stand)
                m[n].handle = k->handle, m[n].handle_id = k->handle_id, memcpy(m[n].pos, k->shown, 12), m[n++].until = now + 300000000LL;
            else if (k->phase == C_ENDED && k->blown && now - k->ended_at < KEEP_NS)
                m[n].handle = k->handle, m[n].handle_id = k->handle_id, memcpy(m[n].pos, k->pos, 12), m[n++].until = k->ended_at + KEEP_NS;
        }
        static uint32_t published;
        if (n || published) publish_marks(m, n);
        published = n;
    }
    for (int i = 0; i < COPIES_MOST; i++)
        if (copies[i].phase == C_ENDED && now - copies[i].ended_at > ENDED_NS) copies[i].phase = C_FREE;
    if (probe && now - said_at >= 10000000000LL) {
        said_at = now;
        int live = 0;
        for (int i = 0; i < COPIES_MOST; i++) live += copies[i].phase == C_LIVE;
        hos_log("netplay: shots: %u of ours said; %u words heard (%u lost), %u copies made (%d out now), %u blown, %u not made; "
                "the guard asked %u times, %u hits taken off (%u by place), %u not an enemy's; enemies' Lives named %d of %d", ours_sent, words_heard,
                words_lost, copies_made, live, copies_blown, copies_failed, __atomic_load_n(&guard_asked, __ATOMIC_RELAXED),
                __atomic_load_n(&guard_cancelled, __ATOMIC_RELAXED), __atomic_load_n(&guard_by_place, __ATOMIC_RELAXED),
                __atomic_load_n(&guard_not_enemy, __ATOMIC_RELAXED), named, named + unnamed);
        named = unnamed = 0;
    }
}

/* host/netplay_puppet.c: a new map, or none (its actors went with the old one): the guard's tables emptied at once */
void hos_netplay_shots_forget(void) { publish_marks(NULL, 0), publish_lives(NULL, 0); }
