"""NetPlay's spawns for everyone: the enemies a game makes on its own (the field's Stalchildren and Poes, the Peahat's larvae)
made as free copies in the other games of the place (host/netplay_spawns.c the game, host/netplay.c the network,
host/netplay_proto.h NP_EV_SPAWN; no game).

- The protocol: NP_EV_SPAWN is an event kind of its own (not an enemies' one: a server with the enemies' rules relays it to
  the whole lobby as any kind it does not know), its head an NpObjs (the map), its entries NpSpawn of 64 bytes; an event of
  32 fits a frame.
- The harness builds host/netplay_spawns.c itself against a stand-in for hos.h (guest memory an array, the game's actor list
  laid out in it): another's words make a copy of a kind we share (once; none of another kind, an unterminated name, a place
  not a number; 15 at most), its gone word takes it away made or not; the create's answer makes it live, a refusal fails it
  (three running and the kind is not made again in the map); none made with too little memory for its files unless its kind
  is in the map; two asked a frame; one waiting too long is dropped; one not yet present when the create gives it is still
  coming for a second (a copy by its actor alone until present); a word of one heard before in the map (a newcomer's list)
  is not made again, until a new map. Ours: an enemy of a spawn kind the game made (no
  placement) is said once, never a copy nor one appearing beside a copy being made; said gone when it left alive, not when
  it died; at most 8 a second, the rest dropped after 2 s. A facing goes and comes back as it was.
- The sources: the network keeps the others' of our place (either age) alone and sends ours at its tick while their map is
  the network's, and empties both with a join or a map; the game side is on unless HOS_NETPLAY_SPAWNS=0, runs once a frame
  after the enemies, and makes nothing in the pause menu or an event.
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / "host"

failures = []


def check(ok, what):
    if not ok:
        failures.append(what)
        print("FAIL:", what)


STUB = r'''
#pragma once
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct { uint64_t x[32]; uint32_t vreg[32][4]; } Ctx;
typedef void (*A64Fn)(Ctx *);
#define GUEST_BASE 0x80000000ULL
#define GUEST_SIZE 0x5000000ULL   /* (the actor manager's pointer, 0x84eb1888, inside it) */
static uint8_t guest_mem[GUEST_SIZE];
static int64_t fake_now = 1000000000LL;
#define GP(a) ((void *)(guest_mem + ((uint64_t)(a) - GUEST_BASE)))
static inline int hos_guest_range(uint64_t a, uint64_t n) { return a >= GUEST_BASE && a + n <= GUEST_BASE + GUEST_SIZE; }
static inline int64_t hos_now_ns(void) { return fake_now; }
static inline void hos_log(const char *fmt, ...) { (void)fmt; }
static inline A64Fn a64_lookup(uint64_t fn) { (void)fn; return 0; }
static inline void recomp_store64_sp(Ctx *c, uint64_t a, uint64_t v) { (void)c, (void)a, (void)v; }
static inline uint64_t hos_region_alloc(size_t n, size_t align) { (void)n, (void)align; return GUEST_BASE + 0x100000ULL; }
int oot_paused(void) { return 0; }
uint64_t oot_link_actor(void) { return 0; }
int hos_netplay_save_session(void) { return 1; }
int hos_netplay_objs_self(void) { return 1; }
'''

HARNESS = r'''
#include <math.h>
#include "netplay_spawns.c"

static NpSpawn said_e[256];
static int n_said_e;
int hos_netplay_spawns_out(int session, uint32_t scene, unsigned variant, const NpSpawn *e, size_t n) {
    (void)session, (void)scene, (void)variant;
    for (size_t i = 0; i < n && n_said_e < 256; i++) said_e[n_said_e++] = e[i];
    return 1;
}
size_t hos_netplay_spawns_in(int session, uint32_t scene, uint8_t *sender, uint8_t *variant, NpSpawn *out, size_t cap) {
    (void)session, (void)scene, (void)sender, (void)variant, (void)out, (void)cap;
    return 0;
}
static uint64_t free_now = ~0ull;
uint64_t hos_netplay_game_free_now(void) { return free_now; }
static uint32_t audience_now;
uint32_t hos_netplay_audience(void) { return audience_now; }

static int failures;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); failures++; } } while (0)

static void put64(uint64_t a, uint64_t v) { memcpy(GP(a), &v, 8); }
static void put32(uint64_t a, uint32_t v) { memcpy(GP(a), &v, 4); }
#define ACTORS (GUEST_BASE + 0x200000ULL)
#define ACTOR_SPAN 0x4000ULL
#define MANAGER (GUEST_BASE + 0x108000ULL)
#define LISTS_AT (GUEST_BASE + 0x110000ULL)
#define REQUEST (GUEST_BASE + 0x118000ULL)
static uint64_t actor_at(int i) { return ACTORS + ACTOR_SPAN * (uint64_t)i; }
/* an actor as the game has one: its vtable, state, name, node, placement (hash 0: none, one the game made), id, life (-1 none) and place */
static void make_actor(int i, const char *name, uint32_t state, uint64_t hash, uint32_t id, int life, float x, float z) {
    const uint64_t a = actor_at(i);
    memset(GP(a), 0, ACTOR_SPAN);
    put64(a, ACTOR_VTABLE), put32(a + 0x2c, state);
    memcpy(GP(a + 0x1000), name, strlen(name) + 1), put64(a + 0x260, a + 0x1000);
    put64(a + ACTOR_NODE + NODE_OWNER, a);
    if (hash) put64(a + 0x3d8, a + 0x3800), put64(a + 0x3800 + 0x88, hash);
    put32(a + ACTOR_ID, id);
    if (life >= 0) put64(a + 0x270, a + 0x1100), put64(a + 0x1100 + LIFE, a + 0x1200), put64(a + 0x1200 + 0x1c10, a + 0x3000), put32(a + 0x3008, (uint32_t)life);
    const float pos[3] = {x, 0, z}, rows[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    memcpy(GP(a + 0x31c), pos, 12), memcpy(GP(a + 0x328), rows, 36);
}
static void list_of(const int *idx, int n) {   /* (the actor list: those actors' nodes in that order) */
    put64(MANAGER_AT, MANAGER), put64(MANAGER + LISTS, LISTS_AT);
    const uint64_t head = LISTS_AT + LIST_HEAD;
    uint64_t prev = head;
    for (int k = 0; k < n; k++) {
        const uint64_t node = actor_at(idx[k]) + ACTOR_NODE;
        put64(prev, node), prev = node;
    }
    put64(prev, head), put32(head + LIST_COUNT, (uint32_t)n);
}
static NpSpawn word(uint32_t id, uint8_t step, const char *name, float x, float z, float yaw) {
    NpSpawn w;
    memset(&w, 0, sizeof w);
    w.id = id, w.step = step, w.pos[0] = x, w.pos[2] = z, w.yaw = yaw;
    snprintf(w.name, sizeof w.name, "%s", name);
    return w;
}
static void answer(Copy *k, uint32_t state, int actor) {   /* (the create's request, as the game fills it in) */
    put32(REQUEST, state), put64(REQUEST + 8, actor >= 0 ? actor_at(actor) : 0);
    put64(blocks + BLOCK * (uint64_t)(k - copies) + B_HANDLE, REQUEST);
}
static int phase_count(int phase) {
    int n = 0;
    for (int i = 0; i < COPIES_MOST; i++) n += copies[i].phase == phase;
    return n;
}

int main(void) {
    Ctx ctx;
    memset(&ctx, 0, sizeof ctx);
    list_of(NULL, 0);   /* (the actor manager there, its list empty) */
    /* the protocol */
    CHECK(sizeof(NpSpawn) == 64 && NP_EV_SPAWN == 13 && np_obj_entry(NP_EV_SPAWN) == 0);
    CHECK(3 + sizeof(NpObjs) + NP_SPAWNS_EVENT_MOST * sizeof(NpSpawn) <= NP_MAX_PAYLOAD);

    /* the names */
    char got[TESTS_MOST][NP_SPAWN_NAME];
    CHECK(names_load(" Enemy_A , Enemy_B,,Enemy_C ", got, TESTS_MOST) == 3 && !strcmp(got[0], "Enemy_A") && !strcmp(got[1], "Enemy_B") &&
          !strcmp(got[2], "Enemy_C"));
    char long_name[80];
    memset(long_name, 'x', 60), long_name[60] = 0;
    CHECK(names_load(long_name, got, TESTS_MOST) == 0);   /* (longer than a name sent) */
    kinds_load("Enemy_X");
    CHECK(n_kinds == 1 && kind_of("Enemy_X") == 0 && kind_of("Enemy_Stalchild") < 0);
    kinds_load(NULL);
    CHECK(n_kinds == 5 && kind_of("Enemy_Stalchild") == 0 && kind_of("Enemy_Poe") == 2 && kind_of("Enemy_Peahat_Larva") == 4);

    /* a facing, there and back */
    make_actor(0, "Enemy_Stalchild", 4, 0, 1, 2, 0, 0);
    float m[9];
    rows_of_yaw(0.7f, m), memcpy(GP(actor_at(0) + 0x328), m, 36);
    CHECK(fabsf(yaw_of(actor_at(0)) - 0.7f) < 1e-5f);
    rows_of_yaw(-2.5f, m), memcpy(GP(actor_at(0) + 0x328), m, 36);
    CHECK(fabsf(yaw_of(actor_at(0)) + 2.5f) < 1e-5f);

    /* another's words */
    NpSpawn w = word(5, NP_SPAWN_MADE, "Enemy_Stalchild", 1.0f, 3.0f, 0.5f);
    hear(2, &w, fake_now, 0);
    Copy *k = copy_of(2, 5);
    CHECK(k && k->phase == C_WANT && k->kind == 0 && k->pos[0] == 1.0f && k->pos[2] == 3.0f && k->yaw == 0.5f && !strcmp(k->name, "Enemy_Stalchild"));
    hear(2, &w, fake_now, 0);
    CHECK(copies_now() == 1);   /* (once) */
    w = word(6, NP_SPAWN_MADE, "Enemy_Octorok", 0, 0, 0);
    hear(2, &w, fake_now, 0);
    CHECK(!copy_of(2, 6) && counts.not_ours == 1);   /* (a kind we do not share) */
    w = word(7, NP_SPAWN_MADE, "Item_Bomb", 0, 0, 0);
    hear(2, &w, fake_now, 0);
    CHECK(!copy_of(2, 7));   /* (no enemy) */
    w = word(8, NP_SPAWN_MADE, "Enemy_Poe", 0, 0, 0);
    memset(w.name, 'E', sizeof w.name);
    hear(2, &w, fake_now, 0);
    CHECK(!copy_of(2, 8));   /* (its name not terminated) */
    w = word(9, NP_SPAWN_MADE, "Enemy_Poe", 0, 0, 0);
    w.pos[1] = NAN;
    hear(2, &w, fake_now, 0);
    CHECK(!copy_of(2, 9));   /* (no place) */
    w = word(5, NP_SPAWN_GONE, "Enemy_Stalchild", 1.0f, 3.0f, 0.5f);
    hear(2, &w, fake_now, 0);
    CHECK(!copy_of(2, 5) && counts.gone_by_word == 1);   /* (gone before it was made: never made) */
    for (uint32_t id = 100; id < 120; id++) {
        w = word(id, NP_SPAWN_MADE, "Enemy_Poe", (float)id, 0, 0);
        hear(3, &w, fake_now, 0);
    }
    CHECK(copies_now() == SPAWN_MOST_DEFAULT && counts.capped == 20 - SPAWN_MOST_DEFAULT);   /* (15 at most) */
    memset(copies, 0, sizeof copies);

    /* the copies made: the create's answer */
    w = word(20, NP_SPAWN_MADE, "Enemy_Poe", 50.0f, 50.0f, 0);
    hear(4, &w, fake_now, 0);
    k = copy_of(4, 20);
    act(&ctx, fake_now, 0);
    CHECK(k && k->phase == C_ASKED && blocks);
    act(&ctx, fake_now, 0);
    CHECK(k->phase == C_ASKED);   /* (no answer yet) */
    make_actor(1, "Enemy_Poe", 4, 0, 777, 3, 50.0f, 50.0f);
    answer(k, 3, 1);
    act(&ctx, fake_now, 0);
    CHECK(k->phase == C_LIVE && k->actor == actor_at(1) && k->actor_id == 777 && counts.made == 1);
    CHECK(is_copy(actor_at(1), 777) && !is_copy(actor_at(1), 778));   /* (by its id too) */
    w.step = NP_SPAWN_GONE;
    hear(4, &w, fake_now, 0);
    CHECK(k->gone_due && k->phase == C_LIVE);
    act(&ctx, fake_now, 0);
    CHECK(k->phase == C_FREE && counts.gone_by_word == 2);   /* (its maker's went alive: deleted) */
    w = word(21, NP_SPAWN_MADE, "Enemy_Poe", 50.0f, 50.0f, 0);
    hear(4, &w, fake_now, 0);
    k = copy_of(4, 21);
    act(&ctx, fake_now, 0);
    answer(k, 3, 1);
    act(&ctx, fake_now, 0);
    CHECK(k->phase == C_LIVE);
    put32(actor_at(1) + 0x2c, 8);   /* (killed in our game: going) */
    act(&ctx, fake_now, 0);
    CHECK(k->phase == C_FREE && counts.went == 1);
    /* a copy not present yet when the create gives it (12-11 lab: every kind, for a frame or more): still coming for a
       second, a copy by its actor alone until present, its id read then; never present in that second: went */
    w = word(25, NP_SPAWN_MADE, "Enemy_Poe", 60.0f, 60.0f, 0);
    hear(4, &w, fake_now, 0);
    k = copy_of(4, 25);
    act(&ctx, fake_now, 0);
    make_actor(11, "Enemy_Poe", 1, 0, 0, 3, 60.0f, 60.0f);   /* (made, not present: no id yet) */
    answer(k, 3, 11);
    act(&ctx, fake_now, 0);
    CHECK(k->phase == C_LIVE && !k->present);
    fake_now += COMING_NS / 2;
    act(&ctx, fake_now, 0);
    CHECK(k->phase == C_LIVE && counts.went == 1);   /* (half a second on: still coming) */
    CHECK(is_copy(actor_at(11), 0) && is_copy(actor_at(11), 4242));
    put32(actor_at(11) + 0x2c, 4), put32(actor_at(11) + ACTOR_ID, 4242);
    act(&ctx, fake_now, 0);
    CHECK(k->phase == C_LIVE && k->present && k->actor_id == 4242 && is_copy(actor_at(11), 4242) && !is_copy(actor_at(11), 4243));
    fake_now += COMING_NS;
    act(&ctx, fake_now, 0);
    CHECK(k->phase == C_LIVE);   /* (present: kept) */
    k->phase = C_FREE;
    w = word(26, NP_SPAWN_MADE, "Enemy_Poe", 60.0f, 60.0f, 0);
    hear(4, &w, fake_now, 0);
    k = copy_of(4, 26);
    act(&ctx, fake_now, 0);
    make_actor(12, "Enemy_Poe", 1, 0, 0, 3, 60.0f, 60.0f);
    answer(k, 3, 12);
    act(&ctx, fake_now, 0);
    fake_now += COMING_NS + 1;
    act(&ctx, fake_now, 0);
    CHECK(k->phase == C_FREE && counts.went == 2);
    w = word(22, NP_SPAWN_MADE, "Enemy_Poe", 0, 0, 0);
    hear(4, &w, fake_now, 0);
    fake_now += WANT_NS + 1;
    act(&ctx, fake_now, 0);
    CHECK(!copy_of(4, 22) && counts.late == 1);   /* (waited too long: an event, the pause menu) */
    free_now = 50ull << 20;
    memset(kind_here, 0, sizeof kind_here);
    w = word(23, NP_SPAWN_MADE, "Enemy_Poe", 0, 0, 0);
    hear(4, &w, fake_now, 0);
    act(&ctx, fake_now, 0);
    CHECK(!copy_of(4, 23) && counts.no_room == 1);   /* (its files would load, with 50 MB free) */
    kind_here[kind_of("Enemy_Poe")] = 1;
    w = word(24, NP_SPAWN_MADE, "Enemy_Poe", 0, 0, 0);
    hear(4, &w, fake_now, 0);
    act(&ctx, fake_now, 0);
    CHECK(copy_of(4, 24) && copy_of(4, 24)->phase == C_ASKED);   /* (its kind in our map: its files are loaded) */
    free_now = ~0ull;
    memset(copies, 0, sizeof copies);
    for (uint32_t t = 0; t < FAILS_OFF; t++) {
        w = word(30 + t, NP_SPAWN_MADE, "Enemy_Poe", 0, 0, 0);
        hear(4, &w, fake_now, 0);
        k = copy_of(4, 30 + t);
        act(&ctx, fake_now, 0);
        answer(k, 5, -1);
        act(&ctx, fake_now, 0);
        CHECK(k->phase == C_FREE);
    }
    CHECK(kind_fails[kind_of("Enemy_Poe")] == FAILS_OFF && counts.kind_off == 1 && counts.failed == FAILS_OFF);
    w = word(40, NP_SPAWN_MADE, "Enemy_Poe", 0, 0, 0);
    hear(4, &w, fake_now, 0);
    CHECK(!copy_of(4, 40));   /* (not made again in this map) */
    memset(kind_fails, 0, sizeof kind_fails);
    for (uint32_t id = 50; id < 55; id++) {
        w = word(id, NP_SPAWN_MADE, "Enemy_Stalchild", (float)id, 0, 0);
        hear(5, &w, fake_now, 0);
    }
    act(&ctx, fake_now, 0);
    CHECK(phase_count(C_ASKED) == ASKS_A_FRAME && phase_count(C_WANT) == 5 - ASKS_A_FRAME);   /* (two a frame) */
    memset(copies, 0, sizeof copies);
    /* a word of one heard before in this map (a newcomer's list) is not made again: one killed here stays dead; a new map
       (or our coming into it) forgets them */
    n_heard_ids = 0;
    w = word(70, NP_SPAWN_MADE, "Enemy_Stalchild", 5.0f, 5.0f, 0);
    hear(6, &w, fake_now, 0);
    k = copy_of(6, 70);
    CHECK(k && k->phase == C_WANT);
    k->phase = C_FREE;   /* (killed here) */
    hear(6, &w, fake_now, 0);
    CHECK(!copy_of(6, 70) && counts.again == 1);
    hear(7, &w, fake_now, 0);   /* (another player's 70: its own) */
    CHECK(copy_of(7, 70) != NULL);
    for (uint32_t id = 1000; id < 1000 + HEARD_MOST; id++) {   /* (the oldest overwritten when more come) */
        w = word(id, NP_SPAWN_MADE, "Enemy_Octorok", 0, 0, 0);
        hear(8, &w, fake_now, 0);
    }
    w = word(70, NP_SPAWN_MADE, "Enemy_Stalchild", 5.0f, 5.0f, 0);
    hear(6, &w, fake_now, 0);
    CHECK(copy_of(6, 70) != NULL && counts.again == 1);
    memset(copies, 0, sizeof copies);
    n_heard_ids = 0;
    hear(6, &w, fake_now, 0);
    CHECK(copy_of(6, 70) != NULL);
    memset(copies, 0, sizeof copies);

    /* ours */
    fake_now += 10000000000LL;
    make_actor(2, "Enemy_Stalchild", 4, 0, 1002, 3, 10.0f, 10.0f);      /* (made by the game: ours) */
    make_actor(3, "Enemy_Octorok", 4, 0x1234, 1003, 2, 0, 0);          /* (placed, and no spawn kind) */
    make_actor(4, "Enemy_Stalchild", 4, 0xabcdefULL, 1004, 3, 5.0f, 5.0f);   /* (placed: the enemy sync's) */
    make_actor(5, "Item_Bomb", 4, 0, 1005, 1, 0, 0);
    make_actor(9, "Enemy_Stalchild", 6, 0, 1009, 3, 70.0f, 0);          /* (asleep: not new) */
    const int list1[] = {2, 3, 4, 5, 9};
    list_of(list1, 5);
    scan(1, 1, 0x1111, 1, fake_now, 0, 0);
    CHECK(n_said_e == 1 && said_e[0].step == NP_SPAWN_MADE && !strcmp(said_e[0].name, "Enemy_Stalchild") && said_e[0].pos[0] == 10.0f);
    fake_now += SCAN_NS;
    scan(1, 1, 0x1111, 1, fake_now, 0, 0);
    CHECK(n_said_e == 1);   /* (said once) */
    k = &copies[0];   /* (a copy is never ours) */
    k->phase = C_LIVE, k->actor = actor_at(6), k->actor_id = 1006, k->present = 1, k->kind = kind_of("Enemy_Poe");
    snprintf(k->name, sizeof k->name, "Enemy_Poe");
    make_actor(6, "Enemy_Poe", 4, 0, 1006, 3, 20.0f, 20.0f);
    Copy *asked = &copies[1];   /* (nor one appearing beside a copy being made under its name) */
    asked->phase = C_ASKED, asked->kind = kind_of("Enemy_Poe"), asked->pos[0] = 30.0f, asked->pos[2] = 30.0f;
    snprintf(asked->name, sizeof asked->name, "Enemy_Poe");
    make_actor(7, "Enemy_Poe", 4, 0, 1007, 3, 30.5f, 30.0f);
    make_actor(8, "Enemy_Poe", 4, 0, 1008, 3, 40.0f, 40.0f);   /* (far from it: ours) */
    const int list2[] = {2, 3, 4, 5, 6, 7, 8};
    list_of(list2, 7);
    fake_now += SCAN_NS;
    scan(1, 1, 0x1111, 1, fake_now, 0, 0);
    CHECK(n_said_e == 2 && said_e[1].pos[0] == 40.0f && !strcmp(said_e[1].name, "Enemy_Poe"));
    put32(actor_at(8) + 0x3008, 0);   /* (the Poe killed: its life 0 as last read) */
    fake_now += SCAN_NS;
    scan(1, 1, 0x1111, 1, fake_now, 0, 0);
    const int list3[] = {3, 4, 5, 6, 7};   /* (the Stalchild back underground, alive; the Poe gone, dead) */
    list_of(list3, 5);
    fake_now += SCAN_NS;
    scan(1, 1, 0x1111, 1, fake_now, 0, 0);
    CHECK(n_said_e == 2);   /* (one walk missed them: not yet) */
    fake_now += SCAN_NS;
    scan(1, 1, 0x1111, 1, fake_now, 0, 0);
    CHECK(n_said_e == 3 && said_e[2].step == NP_SPAWN_GONE && said_e[2].id == said_e[0].id && counts.said_gone == 1);
    memset(copies, 0, sizeof copies);

    /* at most 8 a second: the rest wait their turn 2 s, then are dropped */
    n_said_e = 0, n_ours = 0, tokens = SEND_RATE, tokens_at = 0;
    memset(&counts, 0, sizeof counts);
    int many[30];
    for (int i = 0; i < 30; i++) make_actor(10 + i, "Enemy_Stalchild", 4, 0, 2000 + (uint32_t)i, 3, 100.0f + 3.0f * (float)i, 0), many[i] = 10 + i;
    list_of(many, 30);
    fake_now += 1000000000LL;
    scan(1, 1, 0x1111, 1, fake_now, 0, 0);
    CHECK(n_said_e == SEND_RATE);
    for (int t = 0; t < 12; t++) fake_now += SCAN_NS, scan(1, 1, 0x1111, 1, fake_now, 0, 0);
    CHECK(n_said_e > SEND_RATE && n_said_e < 30 && counts.dropped_ours > 0 && n_said_e + (int)counts.dropped_ours == 30);
    for (int i = 1; i < n_said_e; i++) CHECK(said_e[i].id != said_e[i - 1].id);

    /* a newcomer given our list: the ones said and still had, as they were said (not one never said, not a new one twice) */
    n_said_e = 0, n_ours = 0, tokens = SEND_RATE, tokens_at = 0;
    memset(&counts, 0, sizeof counts);
    make_actor(41, "Enemy_Stalchild", 4, 0, 4001, 3, 1.0f, 0);
    make_actor(42, "Enemy_Poe", 4, 0, 4002, 3, 2.0f, 0);
    const int list5[] = {41, 42};
    list_of(list5, 2);
    fake_now += 1000000000LL;
    scan(1, 1, 0x1111, 1, fake_now, 0, 0);
    CHECK(n_said_e == 2 && counts.said == 2);
    ours[1].state = O_DROPPED;   /* (as one never said) */
    make_actor(43, "Enemy_Stalchild", 4, 0, 4003, 3, 3.0f, 0);   /* (new at this walk) */
    const int list6[] = {41, 42, 43};
    list_of(list6, 3);
    fake_now += SCAN_NS;
    scan(1, 1, 0x1111, 1, fake_now, 0, 1);
    CHECK(counts.listed == 1 && n_said_e == 4 && said_e[2].step == NP_SPAWN_MADE && said_e[2].id == said_e[0].id &&
          said_e[2].pos[0] == 1.0f && said_e[3].pos[0] == 3.0f && said_e[3].id != said_e[0].id);
    fake_now += SCAN_NS;
    scan(1, 1, 0x1111, 1, fake_now, 0, 0);
    CHECK(n_said_e == 4 && counts.listed == 1);   /* (once) */

    /* not sharing (spawns off, or no lobby): nothing said */
    n_said_e = 0, n_ours = 0;
    make_actor(40, "Enemy_Stalchild", 4, 0, 3000, 3, 0, 0);
    const int list4[] = {40};
    list_of(list4, 1);
    scan(0, 0, 0x1111, 1, fake_now, 0, 0);
    CHECK(n_said_e == 0 && n_ours == 0);
    printf("SPAWNS %d\n", failures);
    return failures != 0;
}
'''


def check_source():
    proto = (HOST / "netplay_proto.h").read_text(encoding="utf-8")
    net = (HOST / "netplay.c").read_text(encoding="utf-8")
    spawns = (HOST / "netplay_spawns.c").read_text(encoding="utf-8")
    pup = (HOST / "netplay_puppet.c").read_text(encoding="utf-8")
    chars = (HOST / "netplay_chars.c").read_text(encoding="utf-8")
    check("NP_EV_SPAWN = 13," in proto, "netplay_proto.h: NP_EV_SPAWN is not 13")
    entry = proto[proto.index("static inline size_t np_obj_entry"):]
    entry = entry[:entry.index("}")]
    check("NP_EV_SPAWN" not in entry, "netplay_proto.h: NP_EV_SPAWN is an enemies' event (a server with their rules would take it)")
    recv = net[net.index("(p[1] | p[2] << 8) == NP_EV_SPAWN"):]
    recv = recv[:recv.index("return 1;\n    case")]
    check("h.scene && h.scene == objs_in_scene)" in recv and "h.count > NP_SPAWNS_EVENT_MOST" in recv and
          "n != 3 + sizeof h + (size_t)h.count * sizeof(NpSpawn)" in recv and "spawns_in[at].variant = h.variant" in recv,
          "netplay.c: another's spawns are kept unchecked, or of another place, or without their map's age")
    send = net[net.index("(the enemies our game made on its own: as they came"):]
    send = send[:send.index("AcquireSRWLockExclusive(&objs_lock);   /* (HERE")]
    check("spawns_out[at].scene == scene_sent && spawns_out[at].variant == variant_sent" in send and "NP_EV_SPAWN" in send,
          "netplay.c: ours are sent while their map is not the network's")
    check("spawns_out_r = spawns_out_w, spawns_in_r = spawns_in_w;" in net, "netplay.c: a join's spawns are kept past it")
    change = net[net.index("if (objs_in_scene != sc || objs_in_variant != variant) {"):]
    change = change[:change.index("}")]
    check("spawns_in_r = spawns_in_w;" in change, "netplay.c: another map's spawns are kept past it")
    getter = net[net.index("size_t hos_netplay_spawns_in("):]
    getter = getter[:getter.index("\n}\n")]
    check("scene == objs_in_scene" in getter and "objs_in_variant" not in getter, "netplay.c: the others' spawns are taken of another place, or of our age alone")
    check('share = !getenv("HOS_NETPLAY_SPAWNS") || atoi(getenv("HOS_NETPLAY_SPAWNS")) != 0;' in spawns and
          "if (!share && !probe && !n_tests) return;" in spawns, "netplay_spawns.c: not on unless HOS_NETPLAY_SPAWNS=0")
    check("c->x[30] == FRAME_RARE_RETURN" in spawns, "netplay_spawns.c: twice in a frame when the frame's head fires twice")
    check("const int paused = oot_paused(), acting = !paused && !event" in spawns and "if (acting) {" in spawns and
          spawns.index("if (acting) {") < spawns.index("act(c, now, probe);"), "netplay_spawns.c: copies made in the pause menu or an event")
    check("#define CREATE_FN 0x80392a70ULL" in spawns and "hos_region_alloc(" in spawns, "netplay_spawns.c: a copy is not the game's own create's")
    check("if (sender != (uint8_t)self" in spawns, "netplay_spawns.c: our own words would make copies")
    check("if (placed(a)) continue;" in spawns and "if (is_copy(a, aid)) continue;" in spawns,
          "netplay_spawns.c: a placed enemy (the enemy sync's) or a copy is said as ours")
    check("if (!there && !k->present && now - k->made_at < COMING_NS) continue;" in spawns,
          "netplay_spawns.c: a copy not yet present when made is taken for gone (and then said as ours: an echo)")
    check("came = aud & ~audience_was & ~(1u << self);" in spawns and "list_at = now + LIST_AFTER_NS" in spawns and
          "n_ours = 0, n_heard_ids = 0, audience_was = 0, list_at = 0;" in spawns,
          "netplay_spawns.c: a player who comes into the map later is not given the spawns already there (or a new map keeps the old one's)")
    frame = pup[pup.index("void hos_netplay_frame(Ctx *c) {"):]
    check(frame.index("hos_netplay_mobs_frame(c, event, map_since, scene_now, variant_now);") <
          frame.index("hos_netplay_spawns_frame(c, event, map_since, scene_now, variant_now);"), "netplay_puppet.c: the spawns are not run after the enemies")
    check("uint64_t hos_netplay_game_free_now(void) { return game_free; }" in chars, "netplay_chars.c: the game's free memory is not given")


def cc_command(cc):
    if cc.endswith("zig") or cc.endswith("zig.exe"):
        return [cc, "cc"]
    return [cc]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default=os.environ.get("CC", "gcc"))
    a = p.parse_args()
    check_source()
    with tempfile.TemporaryDirectory(prefix="netplay-spawns-") as t:
        tmp = Path(t).resolve()
        (tmp / "hos.h").write_text(STUB, encoding="utf-8", newline="\n")
        shutil.copy(HOST / "netplay_spawns.c", tmp / "netplay_spawns.c")
        (tmp / "spawns_test.c").write_text(HARNESS, encoding="utf-8", newline="\n")
        exe = tmp / "spawns_test"
        windows = os.name == "nt"
        extra = {"creationflags": subprocess.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS} if windows else {}
        build = subprocess.run([*cc_command(a.cc), "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-I", str(tmp),
                                "-I", str(HOST), str(tmp / "spawns_test.c"), "-o", str(exe), "-lm"], **extra)
        check(build.returncode == 0, "the spawns harness did not compile: see the compiler's output above")
        if build.returncode == 0:
            run = subprocess.run([str(exe)], capture_output=True, text=True, encoding="utf-8", **extra)
            print(run.stderr, end="")
            check(run.returncode == 0 and "SPAWNS 0" in run.stdout, "the spawns harness's checks failed")
    if failures:
        print("FAILED: %d" % len(failures))
        sys.exit(1)
    print("PASS: netplay spawns: another's words make a free copy of a kind we share (once, 15 at most) and its gone word takes it; "
          "ours said once (never a copy), gone when left alive, 8 a second; the network keeps its place's alone")


if __name__ == "__main__":
    main()
