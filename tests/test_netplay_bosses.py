"""NetPlay's bosses (HOS_NETPLAY_BOSSES=1), step 1a: a map's bosses and the parts their games make as they load shared as
Squadala's co-op mod groups them (host/netplay_bosses.h the table, host/netplay_mobs_sync.c the rules, host/netplay_mobs.c
the game, host/netplay.c the network; no game).

A C harness builds host/netplay_bosses.h alone:
- which names are bosses, parts and neither (Squadala's own cases, objects_test.cpp 3924-3952 and row 149, 8345-8379): King
  Dodongo's _Attention_RollingCenter a part, Twinrova a boss with a rule of her own, her battle manager a boss, Koume and
  Kotake parts, Dead Hand a boss whose hands are none (row 232), Volvagia a boss with no parts, the minions (Gohma's eggs
  and larvae, the baby Dodongos, Big Octo's bubbles, Meg's decoys) parts by the rules but each game's own, the picture
  book's (_Dictionary) none; every rule's roots bosses, its reach any or 40 m;
- the groups (GroupsOf, coop_objects_sync.cpp 769-875; objects_test.cpp 4075-4128): the root by name, the nearest within
  reach, on a tie the lower key; a root linked before kept out to 1.25 times the reach; Twinrova's witches follow her
  battle manager, else her (NP_GROUP_MANAGER with the manager); the Lizalfos pair one group at any distance; a place that
  is no number has no root; past NPB_MOST, on their own;
- the keys of parts with no placement hash (npb_spawn_key): FNV-1a 64 over the scene, the name and the order, the top bit
  set, as this test computes it.
A second builds host/netplay_mobs_sync.c with the bosses on and off: off, a boss is a plain enemy (no NP_OBJ_BOSS, no
GROUP); on, HERE flags the bosses, GROUP goes with every HERE (objects_test.cpp 4130): each part and its root, by member
key; a part whose root went, once, itself its root (a boss's entry NP_GROUP_BOSS); a part's new root sends HERE and GROUP
at once; a boss's or a part's kill of ours is never sent again and its life never written up (lowered still), its owner's
death is given once, a boss is never deleted from outside, a part not while a boss its rule names is here and alive
(Squadala's Barinade crash), then it is; minions and Dead Hand's hands are plain to the rules; GROUP from the network is
dropped.
The rest is read from the source: the switch (read once, on unless 0), the enemy filter's order, the parts' keys and
walk, lifeless bosses followed, the network's GROUP slot, its order after HERE and its filters, the protocol's additions.
(12-17, Amber's #3) The table's intro movie (Gohma's Dm_Deku_BossIn, past her door's flag, a player's own flag) and the rules'
follow: a copy takes its owner's verbs once its owner's boss is in its fight (no wait, no event), its own intro played or not;
the movie is due while its owner plays its intro, our Link past the door, the copy neither in its own intro nor following.

    python -I -B tests/test_netplay_bosses.py [--cc gcc]
"""
import argparse
import os
import re
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "gcc"]

ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / "host"


def spawn_key(scene, name, order):
    """npb_spawn_key, written again: FNV-1a 64 over the scene (4 bytes, the low first), 0xff, the name, 0xff, the order (4
    bytes, the low first), the top bit set"""
    h = 0xcbf29ce484222325
    for b in [*scene.to_bytes(4, "little"), 0xff, *name.encode("ascii"), 0xff, *order.to_bytes(4, "little")]:
        h = ((h ^ b) * 0x100000001b3) & 0xffffffffffffffff
    return h | 1 << 63


TABLE = r"""
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "netplay_bosses.h"

static int failures;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); failures++; } } while (0)
#define SCENE 0x51ce0001u
#define BARINADE "Enemy_DungeonBoss_Barinade"
#define ARM "Enemy_DungeonBoss_Barinade_Arm"
#define JELLY "Enemy_DungeonBoss_Barinade_Jellyfish"

static void kind_is(int line, const char *name, int kind, int boss, int part) {
    if (npb_kind(name) == kind && npb_is_boss(name) == boss && npb_is_part(name) == part) return;
    fprintf(stderr, "FAIL %d: %s: kind %d, boss %d, part %d; not %d, %d, %d\n", line, name ? name : "(null)", npb_kind(name),
            npb_is_boss(name), npb_is_part(name), kind, boss, part);
    failures++;
}
#define KIND(name, kind, boss, part) kind_is(__LINE__, name, kind, boss, part)

static void kinds(void) {
    static const char *const roots[] = {   /* (row 149's roots of every boss fight, and the mini-bosses) */
        "Enemy_DungeonBoss_Gohma", "Enemy_DungeonBoss_Dodongo", BARINADE, "Enemy_DungeonBoss_PhantomGanon", "Enemy_DungeonBoss_Volvagia",
        "Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_Twinrova", NPB_MANAGER,
        "Enemy_DungeonBoss_Ganondorf", "Enemy_DungeonBoss_Ganon", "Enemy_MiddleBoss_DarkLink", "Enemy_MiddleBoss_BigOcto",
        "Enemy_DeadHand", "Enemy_MiddleBoss_FlareDancer", "Enemy_MiddleBoss_Poe_Meg", "Enemy_MiddleBoss_Lizalfos"};
    for (size_t k = 0; k < sizeof roots / sizeof *roots; k++) KIND(roots[k], NPB_ROOT, 1, 0);
    static const char *const parts[] = {   /* (their parts: no bosses of their own; the roll centre is row 149) */
        "Enemy_DungeonBoss_Dodongo_Attention_RollingCenter", "Enemy_DungeonBoss_Dodongo_Attention", ARM, JELLY,
        "Enemy_DungeonBoss_Barinade_Attention", "Enemy_DungeonBoss_Barinade_Beam", "Enemy_DungeonBoss_Morpha_Attention",
        "Enemy_DungeonBoss_Morpha_Attention_Spin", "Enemy_DungeonBoss_Morpha_Tentacle", "Enemy_DungeonBoss_BongoBongo_LeftHand",
        "Enemy_DungeonBoss_BongoBongo_RightHand", "Enemy_DungeonBoss_Kotake", "Enemy_DungeonBoss_Koume", "Enemy_DungeonBoss_Ganon_Crystal",
        "Enemy_DungeonBoss_Ganon_Attention", "Enemy_DungeonBoss_Ganon_LegAttention", "Enemy_DungeonBoss_Ganon_SecondHalfBattle",
        "Enemy_MiddleBoss_BigOcto_Attention", "Enemy_PhantomGanonHorse", "Enemy_GhostPicturePerformer_PhantomGanon",
        "Enemy_GhostPicturePerformer_PhantomGanonHorse_Imitation", "Enemy_MiddleBoss_DarkLink_EffectLocater",
        "Enemy_MiddleBoss_FlareDancer_FireBody"};
    for (size_t k = 0; k < sizeof parts / sizeof *parts; k++) KIND(parts[k], NPB_PART, 0, 1);
    static const char *const minions[] = {   /* (parts by the rules, made in the fight: each game's own for now) */
        "Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo", "Enemy_BabyDodongo", "Enemy_DungeonBoss_Gohma_Egg", "Enemy_Gohma_Egg",
        "Enemy_Gohma_Larva", "Enemy_Shabom_BigOctoChild", "Enemy_MiddleBoss_Poe_Meg_Dummy"};
    for (size_t k = 0; k < sizeof minions / sizeof *minions; k++) {
        KIND(minions[k], NPB_NONE, 0, 1);
        CHECK(npb_is_minion(minions[k]));
    }
    static const char *const neither[] = {   /* (Dead Hand's hands: placed enemies of their own, row 232; the picture book's) */
        "Enemy_DeadHand_Hand", "Enemy_DungeonBoss_Volvagia_Dictionary", "Enemy_DungeonBoss_Dodongo_Attention_RollingCenter_Dictionary",
        "Enemy_DungeonBoss_Barinade_Arm_Dictionary", "Enemy_Stalchild", "Enemy_Dodongo", "Enemy_Dodongo_Attention", "Enemy_Peahat_Larva",
        "Enemy_Test", ""};
    for (size_t k = 0; k < sizeof neither / sizeof *neither; k++) KIND(neither[k], NPB_NONE, 0, 0);
    KIND(NULL, NPB_NONE, 0, 0);
    /* (row 149: a rule by the name's start alone made the roll centre a boss of its own) */
    CHECK(npb_boss_or_part("Enemy_DungeonBoss_Dodongo_Attention_RollingCenter") && npb_is_part("Enemy_DungeonBoss_Dodongo_Attention_RollingCenter"));
    CHECK(!npb_boss_or_part("Enemy_Gohma_Larva") && npb_is_part("Enemy_Gohma_Larva"));   /* (objects_test.cpp 8375-8376) */
    CHECK(npb_boss_or_part(NPB_MANAGER) && !npb_boss_or_part("Enemy_DeadHand_Hand") && !npb_is_minion(ARM) && !npb_is_minion(NULL));
}

static void rules(void) {
    size_t n;
    const NpbRule *r = npb_rules(&n);
    CHECK(n == 33);
    for (size_t i = 0; i < n; i++) {
        CHECK(r[i].member && r[i].roots[0] && npb_root_rule(r[i].member) == &r[i]);   /* (one rule a member, by its exact name) */
        CHECK(npb_is_boss(r[i].roots[0]) && (!r[i].roots[1] || npb_is_boss(r[i].roots[1])));   /* (its roots are bosses) */
        CHECK(r[i].reach == NPB_ANY || r[i].reach == NPB_SUMMONED);
        CHECK(npb_kind(r[i].member) == (npb_is_minion(r[i].member) ? NPB_NONE : npb_root_name(r[i].member) ? NPB_ROOT : NPB_PART));
    }
    const NpbRule *arm = npb_root_rule(ARM), *baby = npb_root_rule("Enemy_BabyDodongo"), *koume = npb_root_rule("Enemy_DungeonBoss_Koume");
    const NpbRule *twin = npb_root_rule("Enemy_DungeonBoss_Twinrova"), *roll = npb_root_rule("Enemy_DungeonBoss_Dodongo_Attention_RollingCenter");
    CHECK(arm && !strcmp(arm->roots[0], BARINADE) && !arm->roots[1] && arm->reach == NPB_ANY);
    CHECK(baby && !strcmp(baby->roots[0], "Enemy_DungeonBoss_Dodongo") && baby->reach == NPB_SUMMONED && NPB_SUMMONED == 40.0f);
    CHECK(koume && !strcmp(koume->roots[0], NPB_MANAGER) && koume->roots[1] && !strcmp(koume->roots[1], "Enemy_DungeonBoss_Twinrova"));
    CHECK(twin && !strcmp(twin->roots[0], NPB_MANAGER) && !twin->roots[1]);   /* (a boss, and her battle manager's member) */
    CHECK(roll && !strcmp(roll->roots[0], "Enemy_DungeonBoss_Dodongo") && roll != npb_root_rule("Enemy_DungeonBoss_Dodongo_Attention"));
    CHECK(!strcmp(NPB_MANAGER, "Enemy_KotakeKoumeBattleManager") && !npb_root_rule(NPB_MANAGER));
    CHECK(!npb_root_rule("Enemy_DungeonBoss_Volvagia") && !npb_root_name("Enemy_DungeonBoss_Volvagia"));   /* (no parts) */
    CHECK(!npb_root_rule("Enemy_DeadHand") && !npb_root_name("Enemy_DeadHand") && !npb_root_rule("Enemy_DeadHand_Hand"));
    CHECK(!npb_root_rule(NULL) && !npb_root_rule("Enemy_DungeonBoss_Barinade_Arm_Dictionary"));
    CHECK(npb_pair("Enemy_MiddleBoss_Lizalfos") && !npb_pair("Enemy_MiddleBoss_Lizalfos_Dictionary") && !npb_pair("Enemy_Lizalfos") &&
          !npb_pair(NULL));
}

static NpbMember mb(uint64_t key, const char *name, float x, uint64_t root) {
    NpbMember m;
    memset(&m, 0, sizeof m);
    m.key = key, m.name = name, m.pos[0] = x, m.root = root;
    return m;
}

static void groups(void) {
    NpbMember m[4];
    /* (objects_test.cpp 4075-4092: the root by name, at any distance; a boss with no rule, and a plain enemy, none) */
    m[0] = mb(1, "Enemy_DungeonBoss_BongoBongo", 0.0f, 0), m[1] = mb(2, "Enemy_DungeonBoss_BongoBongo_LeftHand", 500.0f, 0);
    m[2] = mb(7, "Enemy_Stalchild", 0.0f, 0);
    npb_group(m, 3);
    CHECK(m[0].root == 0 && m[0].flags == 0 && m[1].root == 1 && m[1].flags == NP_GROUP_BOSS && m[2].root == 0 && m[2].flags == 0);
    /* (the nearest; on a tie the lower key, so every game picks the same) */
    m[0] = mb(10, BARINADE, 5.0f, 0), m[1] = mb(3, BARINADE, -10.0f, 0), m[2] = mb(20, ARM, 0.0f, 0);
    npb_group(m, 3);
    CHECK(m[2].root == 10 && m[0].root == 0 && m[1].root == 0);
    m[0].pos[0] = 10.0f, m[2].root = 0;
    npb_group(m, 3);
    CHECK(m[2].root == 3);
    m[0].pos[0] = 1.0f;   /* (10 nearer now: the root it had stays, any reach) */
    npb_group(m, 3);
    CHECK(m[2].root == 3);
    m[1].key = 30;   /* (its root gone: the nearest again) */
    npb_group(m, 3);
    CHECK(m[2].root == 10);
    /* (what a boss calls up: within 40 m; linked before, kept out to 1.25 times that) */
    m[0] = mb(1, "Enemy_DungeonBoss_Dodongo", 0.0f, 0), m[1] = mb(2, "Enemy_BabyDodongo", 39.0f, 0);
    npb_group(m, 2);
    CHECK(m[1].root == 1 && m[1].flags == NP_GROUP_BOSS);
    m[1].pos[0] = 41.0f, m[1].root = 0;
    npb_group(m, 2);
    CHECK(m[1].root == 0 && m[1].flags == 0);
    m[1].root = 1;
    npb_group(m, 2);
    CHECK(m[1].root == 1);
    m[1].pos[0] = 50.0f;
    npb_group(m, 2);
    CHECK(m[1].root == 1);
    m[1].pos[0] = 50.5f;
    npb_group(m, 2);
    CHECK(m[1].root == 0);
    /* (objects_test.cpp 4104-4119: the battle manager over Twinrova for the witches; without it, Twinrova) */
    m[0] = mb(10, "Enemy_DungeonBoss_Twinrova", 0.0f, 0), m[1] = mb(11, "Enemy_DungeonBoss_Kotake", 0.0f, 0), m[2] = mb(12, NPB_MANAGER, 90.0f, 0);
    npb_group(m, 3);
    CHECK(m[0].root == 12 && m[0].flags == (NP_GROUP_BOSS | NP_GROUP_MANAGER) && m[1].root == 12 &&
          m[1].flags == (NP_GROUP_BOSS | NP_GROUP_MANAGER) && m[2].root == 0 && m[2].flags == 0);
    m[0].root = m[1].root = 0;
    npb_group(m, 2);
    CHECK(m[0].root == 0 && m[0].flags == 0 && m[1].root == 10 && m[1].flags == NP_GROUP_BOSS);
    npb_group(m, 3);   /* (the manager back: Kotake keeps the root she had, as in Squadala; Twinrova follows it) */
    CHECK(m[1].root == 10 && m[0].root == 12);
    /* (the Lizalfos pair: one group at any distance, its lower key the root) */
    m[0] = mb(7, "Enemy_MiddleBoss_Lizalfos", 0.0f, 0), m[1] = mb(4, "Enemy_MiddleBoss_Lizalfos", 300.0f, 0);
    npb_group(m, 2);
    CHECK(m[0].root == 4 && m[0].flags == NP_GROUP_BOSS && m[1].root == 0);
    npb_group(m, 1);
    CHECK(m[0].root == 0);
    /* (a place that is no number: no root, and one it had let go) */
    m[0] = mb(1, BARINADE, 0.0f, 0), m[1] = mb(2, ARM, NAN, 0);
    npb_group(m, 2);
    CHECK(m[1].root == 0);
    m[1].root = 1;
    npb_group(m, 2);
    CHECK(m[1].root == 0 && m[1].flags == 0);
    /* (past NPB_MOST: on their own) */
    static NpbMember many[NPB_MOST + 2];
    many[0] = mb(1, BARINADE, 0.0f, 0);
    for (int i = 1; i < NPB_MOST + 2; i++) many[i] = mb(100 + (uint64_t)i, ARM, (float)i, 7);
    npb_group(many, NPB_MOST + 2);
    int linked = 0;
    for (int i = 1; i < NPB_MOST + 2; i++) linked += many[i].root == 1;
    CHECK(linked == NPB_MOST - 1 && many[NPB_MOST].root == 0 && many[NPB_MOST + 1].root == 0 && many[NPB_MOST + 1].flags == 0);
}

static void spawn_keys(void) {
    const uint64_t k = npb_spawn_key(SCENE, ARM, 0);
    CHECK(k == npb_spawn_key(SCENE, ARM, 0) && (k >> 63) == 1);
    CHECK(k != npb_spawn_key(SCENE, ARM, 1) && k != npb_spawn_key(SCENE + 1, ARM, 0) && k != npb_spawn_key(SCENE, JELLY, 0));
    CHECK(npb_spawn_key(SCENE, ARM, 2) == SPAWN_VECTOR);   /* (as tests/test_netplay_bosses.py computes it) */
    CHECK(npb_spawn_key(SCENE, NULL, 0) == npb_spawn_key(SCENE, "", 0) && (npb_spawn_key(0, "", 0) >> 63) == 1);
    uint64_t keys[64];
    int n = 0, unique = 1;
    for (unsigned order = 0; order < 32; order++) keys[n++] = npb_spawn_key(SCENE, ARM, order), keys[n++] = npb_spawn_key(SCENE, JELLY, order);
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++) unique &= keys[i] != keys[j];
    CHECK(unique);
}

/* (12-11, Amber: a boss's hatchlings as each player's set: Gohma's larvae alone, their eggs each game's own; the key a tag, the
   index, the maker's count, and back) */
static void minion_sets(void) {
    CHECK(npb_set_minion("Enemy_Gohma_Larva") == 0 && !strcmp(npb_set_minion_name(0), "Enemy_Gohma_Larva") && !npb_set_minion_name(1));
    CHECK(npb_set_minion("Enemy_DungeonBoss_Gohma_Egg") < 0 && npb_set_minion("Enemy_Gohma_Egg") < 0 && npb_set_minion("Enemy_DungeonBoss_Gohma") < 0);
    CHECK(npb_set_minion(NULL) < 0 && npb_set_minion("") < 0 && !npb_set_minion_name(-1));
    for (int k = 0; npb_set_minion_name(k); k++) CHECK(npb_is_minion(npb_set_minion_name(k)) && npb_kind(npb_set_minion_name(k)) == NPB_NONE);
    const uint64_t key = npb_minion_key(0, 0x123456789aULL), next = npb_minion_key(0, 0x123456789bULL);
    CHECK(key >> 48 == 0xa5e7 && npb_minion_of(key) == 0 && npb_minion_of(next) == 0 && key != next);
    CHECK(npb_minion_key(0, 0x10000000001ULL) == npb_minion_key(0, 1));   /* (the count kept to 40 bits) */
    CHECK(npb_minion_of(npb_minion_key(1, 5)) < 0 && npb_minion_of(0) < 0 && npb_minion_of(~0ULL) < 0 && npb_minion_of(0x8000000000000001ULL) < 0);
    CHECK(npb_minion_of(npb_spawn_key(SCENE, ARM, 0)) < 0 || (npb_spawn_key(SCENE, ARM, 0) >> 48) == 0xa5e7);
}

/* (12-17, Amber's #3: a boss's intro movie, the flag its room's door sets and its fight's flags; none for a boss whose room has
   no such flag known) */
static void movies(void) {
    const NpbIntro *in = npb_intro("Enemy_DungeonBoss_Gohma");
    CHECK(in && !strcmp(in->movie, "Dm_Deku_BossIn") && !strcmp(in->in_room, "InsideTheDekuTree_BossArea_ShutIn") &&
          !strcmp(in->battle[0], "InsideTheDekuTree_BossArea_ChangeENVForBoss") && !strcmp(in->battle[1], "Gohma_IsLightingForBattle"));
    CHECK(!npb_intro("Enemy_DungeonBoss_Dodongo") && !npb_intro("Enemy_Gohma_Larva") && !npb_intro("Enemy_DungeonBoss_Gohma_Egg") &&
          !npb_intro(NULL) && !npb_intro(""));
}

int main(void) {
    kinds();
    rules();
    groups();
    spawn_keys();
    minion_sets();
    movies();
    printf("TABLE %d\n", failures);
    return failures ? 1 : 0;
}
"""

RULES = r"""
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "netplay_mobs_sync.h"

static int failures;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); failures++; } } while (0)
#define MS 1000000LL
#define SCENE 0x51ce0001u
#define VARIANT 1u
#define BARINADE "Enemy_DungeonBoss_Barinade"
#define ARM "Enemy_DungeonBoss_Barinade_Arm"
#define JELLY "Enemy_DungeonBoss_Barinade_Jellyfish"
#define KR 0x1000000000000001ULL   /* (Barinade) */
#define KA 0x2000000000000002ULL   /* (her arm) */
#define KJ 0x3000000000000003ULL   /* (a jellyfish: no life read) */
#define KP 0x4000000000000004ULL   /* (a plain enemy) */
#define K10 0x5000000000000010ULL  /* (Twinrova) */
#define K11 0x6000000000000011ULL  /* (Kotake) */
#define K12 0x7000000000000012ULL  /* (her battle manager) */

static NpmSync own, cop;   /* (the owner's game, player 1; a copy's game, player 2) */
static NpmOut out;

typedef struct {
    uint64_t key;
    const char *name;
    NpmRead r;
} Seen;

static NpmRead rd(float x, int has_life, int32_t life, uint64_t print) {
    NpmRead r;
    memset(&r, 0, sizeof r);
    r.pos[0] = x, r.rows[0] = r.rows[4] = r.rows[8] = 1.0f, r.state = 4, r.has_life = has_life;
    r.life = has_life ? life : 0, r.most = has_life ? 10 : 0;
    snprintf(r.anim, sizeof r.anim, "%s", "Wait");
    r.rate = 1.0f, r.has_print = 1, r.print = print;
    return r;
}
static Seen seen(uint64_t key, const char *name, NpmRead r) {
    Seen w;
    w.key = key, w.name = name, w.r = r;
    return w;
}
static uint64_t actor_of(uint64_t key) { return 0x1000000000ULL + (key & 0xffff) * 0x100; }
static void walk(NpmSync *s, const Seen *w, int n, long long now) {
    npm_walk_begin(s);
    for (int i = 0; i < n; i++) npm_walk_seen(s, w[i].key, actor_of(w[i].key), w[i].name, &w[i].r, now);
    npm_walk_end(s, now);
}
static void event(NpmSync *s, uint8_t sender, unsigned kind, uint64_t key, uint16_t epoch, uint8_t who, const void *tail, size_t n,
                  long long now) {
    uint8_t e[sizeof(NpObj) + sizeof(NpObjHit)];
    NpObj o;
    memset(&o, 0, sizeof o);
    o.key = key, o.epoch = epoch, o.who = who;
    memcpy(e, &o, sizeof o);
    if (n) memcpy(e + sizeof o, tail, n);
    npm_event(s, sender, kind, 1, e, now);
}
static void sample(NpmSync *s, uint8_t sender, uint64_t key, int32_t life, uint32_t seq, long long now) {
    NpObjPose p;
    memset(&p, 0, sizeof p);
    p.rot[3] = 1.0f, p.life = life, p.most = 10, p.seq = seq, p.rate = 1.0f;
    p.anim_n = 4, memcpy(p.anim, "Wait", 4);
    event(s, sender, NP_EV_OBJ_SAMPLE, key, 0, 0, &p, sizeof p, now);
}
static void died(NpmSync *s, uint8_t sender, uint64_t key, long long now) {
    NpObjWhere where;
    memset(&where, 0, sizeof where);
    event(s, sender, NP_EV_OBJ_REMOVE, key, 0, NP_REMOVE_DEAD, &where, sizeof where, now);
}
static NpmObj *obj(NpmSync *s, uint64_t key) {
    const int i = npm_find(s, key);
    return i < 0 ? NULL : &s->o[i];
}
static const NpObj *listed(const NpmOut *o, uint64_t key) {
    for (int i = 0; o->here && i < o->n_here; i++)
        if (o->here_e[i].key == key) return &o->here_e[i];
    return NULL;
}
static int flagged(const NpmOut *o, uint64_t key) { return listed(o, key) && (listed(o, key)->who & NP_OBJ_BOSS); }
static const NpObjGroup *grouped(const NpmOut *o, uint64_t key) {
    for (int i = 0; i < o->n_group; i++)
        if (o->group_e[i].member.key == key) return &o->group_e[i];
    return NULL;
}
static int linked(const NpmOut *o, uint64_t member, uint64_t root, uint8_t flags) {
    const NpObjGroup *g = grouped(o, member);
    return g && g->root.key == root && g->flags == flags && !g->member.kind && !g->member.maker && !g->root.kind && !g->root.epoch;
}
static int noted(NpmSync *s, const char *text) {   /* (a note since the last look holds text) */
    static char notes[NPM_NOTES][NPM_NOTE];
    const int n = npm_take_notes(s, notes, NPM_NOTES);
    int found = 0;
    for (int i = 0; i < n; i++) found |= strstr(notes[i], text) != NULL;
    return found;
}
static void a_copy(NpmSync *s, int bosses, uint64_t key, const char *name, int32_t life) {   /* (player 1's, at epoch 0) */
    npm_reset(s, SCENE, VARIANT, 2), s->bosses = bosses;
    const Seen w = seen(key, name, rd(0.0f, 1, life, 100));
    walk(s, &w, 1, 0);
    event(s, NP_SERVER_ID, NP_EV_OBJ_OWNER, key, 0, 1, NULL, 0, 0);
    sample(s, 1, key, life, 1, 0);
}

static void switch_off(void) {   /* (HOS_NETPLAY_BOSSES off: a boss is a plain enemy to the rules: never flagged nor grouped) */
    npm_reset(&own, SCENE, VARIANT, 1);
    const Seen w[] = {seen(KR, BARINADE, rd(0.0f, 1, 10, 1)), seen(KA, ARM, rd(3.0f, 1, 5, 1))};
    walk(&own, w, 2, 0);
    npm_tick(&own, 0, 0, 1, &out);
    CHECK(out.here && listed(&out, KR) && !flagged(&out, KR) && listed(&out, KA) && out.n_group == 0);
    CHECK(obj(&own, KR)->boss == NPB_NONE && obj(&own, KA)->boss == NPB_NONE && !obj(&own, KA)->root);
}

static void here_and_group(void) {
    npm_reset(&own, SCENE, VARIANT, 1), own.bosses = 1;
    const Seen w[] = {seen(KR, BARINADE, rd(0.0f, 1, 10, 1)), seen(KA, ARM, rd(3.0f, 1, 5, 1)), seen(KJ, JELLY, rd(500.0f, 0, 0, 0)),
                      seen(KP, "Enemy_Test", rd(1.0f, 1, 3, 1))};
    walk(&own, w, 4, 0);
    CHECK(obj(&own, KR)->boss == NPB_ROOT && obj(&own, KA)->boss == NPB_PART && obj(&own, KJ)->boss == NPB_PART &&
          obj(&own, KP)->boss == NPB_NONE);
    npm_tick(&own, 0, 0, 1, &out);
    CHECK(out.here && out.n_here == 4 && flagged(&out, KR));   /* (the boss flagged; its parts, one with no life, and the rest not) */
    CHECK(listed(&out, KA) && !flagged(&out, KA) && listed(&out, KJ) && !flagged(&out, KJ) && listed(&out, KP) && !flagged(&out, KP));
    CHECK(out.n_group == 2 && out.group_e[0].member.key == KA && out.group_e[1].member.key == KJ);   /* (by member key) */
    CHECK(linked(&out, KA, KR, NP_GROUP_BOSS) && linked(&out, KJ, KR, NP_GROUP_BOSS) && !grouped(&out, KR) && !grouped(&out, KP));
    walk(&own, w, 4, 600 * MS);
    npm_tick(&own, 600 * MS, 0, 1, &out);
    CHECK(!out.here && out.n_group == 0);   /* (nothing changed: with the next HERE) */
    walk(&own, w, 4, 2000 * MS);
    npm_tick(&own, 2000 * MS, 0, 1, &out);
    CHECK(out.here && out.n_group == 2 && linked(&out, KA, KR, NP_GROUP_BOSS));   /* (with every HERE: a server come since learns it) */
    obj(&own, KA)->root_sent = KJ;   /* (as if the last GROUP had said another root: a change) */
    walk(&own, w, 4, 2600 * MS);
    npm_tick(&own, 2600 * MS, 0, 1, &out);
    CHECK(out.here && out.n_here == 4 && out.n_group == 2 && linked(&out, KA, KR, NP_GROUP_BOSS));   /* (HERE and GROUP at once) */
    /* (its boss gone: each part on its own again, said once, itself its root) */
    walk(&own, w + 1, 3, 3000 * MS);
    walk(&own, w + 1, 3, 3200 * MS);
    CHECK(!obj(&own, KR) && !obj(&own, KA)->root && !obj(&own, KJ)->root);
    npm_tick(&own, 3200 * MS, 0, 1, &out);
    CHECK(out.here && !listed(&out, KR) && out.n_group == 2 && linked(&out, KA, KA, 0) && linked(&out, KJ, KJ, 0));
    walk(&own, w + 1, 3, 5200 * MS);
    npm_tick(&own, 5200 * MS, 0, 1, &out);
    CHECK(out.here && out.n_group == 0);   /* (once: no link since, nothing more) */
}

static void twinrova(void) {
    npm_reset(&own, SCENE, VARIANT, 1), own.bosses = 1;
    const Seen w[] = {seen(K10, "Enemy_DungeonBoss_Twinrova", rd(0.0f, 1, 10, 1)), seen(K11, "Enemy_DungeonBoss_Kotake", rd(2.0f, 1, 5, 1)),
                      seen(K12, NPB_MANAGER, rd(90.0f, 0, 0, 0))};
    walk(&own, w, 3, 0);
    npm_tick(&own, 0, 0, 1, &out);
    CHECK(flagged(&out, K10) && flagged(&out, K12) && listed(&out, K11) && !flagged(&out, K11));   /* (Twinrova and the manager bosses) */
    CHECK(out.n_group == 2 && linked(&out, K10, K12, NP_GROUP_BOSS | NP_GROUP_MANAGER) &&
          linked(&out, K11, K12, NP_GROUP_BOSS | NP_GROUP_MANAGER));
    walk(&own, w, 2, 1000 * MS);   /* (the manager gone: Twinrova on her own, a boss's entry; Kotake follows her) */
    walk(&own, w, 2, 1250 * MS);
    npm_tick(&own, 1250 * MS, 0, 1, &out);
    CHECK(out.here && out.n_group == 2 && linked(&out, K10, K10, NP_GROUP_BOSS) && linked(&out, K11, K10, NP_GROUP_BOSS));
}

static int kills_sent(int bosses, const char *name) {   /* (killed here by our hit, its owner's still lives: DAMAGE sent how often) */
    a_copy(&cop, bosses, KR, name, 2);
    NpmRead r = rd(0.0f, 1, 0, 101);
    snprintf(r.anim, sizeof r.anim, "%s", "Die");
    npm_read(&cop, npm_find(&cop, KR), &r, 50 * MS);
    int damages = 0;
    for (long long t = 50 * MS; t <= 6000 * MS; t += 50 * MS) {
        sample(&cop, 1, KR, 2, (uint32_t)(10 + t / MS), t);
        npm_tick(&cop, t, 0, 1, &out);
        damages += out.n_damages;
        CHECK(out.n_life == 0);
    }
    return damages;
}
static int raises(int bosses, const char *name) {   /* (its owner's life above ours, no hit of ours in flight: written up how often) */
    a_copy(&cop, bosses, KR, name, 8);
    int n = 0;
    for (long long t = 50 * MS; t <= 3000 * MS; t += 50 * MS) {
        sample(&cop, 1, KR, 10, (uint32_t)(10 + t / MS), t);
        npm_tick(&cop, t, 0, 1, &out);
        for (int i = 0; i < out.n_life; i++) n += out.life[i].raise;
    }
    return n;
}
static void copy_rules(void) {
    CHECK(kills_sent(0, BARINADE) == 1 + NPM_RESEND_MOST && kills_sent(1, "Enemy_Test") == 1 + NPM_RESEND_MOST);   /* (plain) */
    CHECK(kills_sent(1, BARINADE) == 1 && kills_sent(1, ARM) == 1);   /* (a boss's and a part's: the hit, never again) */
    CHECK(raises(0, BARINADE) >= 1 && raises(1, "Enemy_Test") >= 1);
    CHECK(raises(1, BARINADE) == 0 && raises(1, ARM) == 0);   /* (never written up: Gohma holds at 1 against a write) */
    a_copy(&cop, 1, KR, BARINADE, 10);   /* (lowered at once still: the owner's fall replayed as a hit) */
    sample(&cop, 1, KR, 7, 2, 50 * MS);
    npm_tick(&cop, 50 * MS, 0, 1, &out);
    CHECK(out.n_life == 1 && !out.life[0].raise && out.life[0].amount == 3 && !out.life[0].lethal && out.life[0].key == KR);
}

static int kills_given(int bosses, const char *name, int *deletes) {   /* (its owner's death given through our game, refused) */
    a_copy(&cop, bosses, KR, name, 10);
    died(&cop, 1, KR, 100 * MS);
    const Seen w = seen(KR, name, rd(0.0f, 1, 10, 100));   /* (its life stays: a phase stop refused the kill) */
    int kills = 0;
    *deletes = 0;
    for (long long t = 150 * MS; t <= 10000 * MS; t += 50 * MS) {
        if (t % (250 * MS) == 0) walk(&cop, &w, 1, t);
        npm_tick(&cop, t, 0, 1, &out);
        for (int i = 0; i < out.n_life; i++) kills += out.life[i].lethal, npm_life_done(&cop, KR, 1, 900 + (uint64_t)t, t);
        *deletes += out.n_deletes;
    }
    return kills;
}
static void deaths(void) {
    int deletes;
    CHECK(kills_given(1, "Enemy_Test", &deletes) > 1 && deletes == 1);   /* (a plain enemy's: asked again; deleted 3 s on) */
    CHECK(kills_given(1, BARINADE, &deletes) == 1 && deletes == 0);   /* (a boss's: once; never deleted from outside) */
    CHECK(noted(&cop, "a boss, not deleted"));
    CHECK(kills_given(0, BARINADE, &deletes) > 1 && deletes == 1);   /* (off: a plain enemy) */
    /* (a part: not deleted while a boss its rule names is here and alive; once that boss died, deleted) */
    npm_reset(&cop, SCENE, VARIANT, 2), cop.bosses = 1;
    Seen w[] = {seen(KR, BARINADE, rd(0.0f, 1, 10, 100)), seen(KA, ARM, rd(3.0f, 1, 5, 100))};
    walk(&cop, w, 2, 0);
    event(&cop, NP_SERVER_ID, NP_EV_OBJ_OWNER, KR, 0, 1, NULL, 0, 0);
    event(&cop, NP_SERVER_ID, NP_EV_OBJ_OWNER, KA, 0, 1, NULL, 0, 0);
    died(&cop, 1, KA, 100 * MS);
    int kills = 0, arm = 0, boss = 0;
    deletes = 0;
    for (long long t = 150 * MS; t <= 6000 * MS; t += 50 * MS) {
        if (t % (250 * MS) == 0) {
            if (t >= 500 * MS) w[1].r.life = 0;   /* (its kill taken) */
            walk(&cop, w, 2, t);
        }
        npm_tick(&cop, t, 0, 1, &out);
        kills += out.n_life, deletes += out.n_deletes;
    }
    CHECK(kills == 1 && deletes == 0 && noted(&cop, "held by its boss " BARINADE));
    died(&cop, 1, KR, 6000 * MS);   /* (the boss dies too) */
    for (long long t = 6050 * MS; t <= 12000 * MS; t += 50 * MS) {
        if (t % (250 * MS) == 0) walk(&cop, w, 2, t);
        npm_tick(&cop, t, 0, 1, &out);
        for (int i = 0; i < out.n_deletes; i++) arm += out.deletes[i].key == KA, boss += out.deletes[i].key == KR;
        if (t == 6050 * MS) CHECK(out.n_deletes == 1 && out.deletes[0].key == KA && out.deletes[0].actor == actor_of(KA));
    }
    CHECK(arm == 1 && boss == 0);
    /* (a part with no boss of its rule here: deleted 3 s on, as any other) */
    npm_reset(&cop, SCENE, VARIANT, 2), cop.bosses = 1;
    w[1].r.life = 5;
    walk(&cop, w + 1, 1, 0);
    event(&cop, NP_SERVER_ID, NP_EV_OBJ_OWNER, KA, 0, 1, NULL, 0, 0);
    died(&cop, 1, KA, 100 * MS);
    deletes = 0;
    for (long long t = 150 * MS; t <= 4000 * MS; t += 50 * MS) {
        if (t % (250 * MS) == 0) walk(&cop, w + 1, 1, t);
        npm_tick(&cop, t, 0, 1, &out);
        deletes += out.n_deletes;
    }
    CHECK(deletes == 1);
}

static int damage_amount(const NpmOut *o, int i) {
    NpObjHit h;
    memcpy(&h, o->damages[i] + sizeof(NpObj), sizeof h);
    return h.amount;
}
static void sample_as(NpmSync *s, uint8_t sender, uint64_t key, int32_t life, uint32_t seq, const char *anim, long long now) {
    NpObjPose p;
    memset(&p, 0, sizeof p);
    p.rot[3] = 1.0f, p.life = life, p.most = 10, p.seq = seq, p.rate = 1.0f;
    p.anim_n = (uint8_t)strlen(anim), memcpy(p.anim, anim, p.anim_n);
    event(s, sender, NP_EV_OBJ_SAMPLE, key, 0, 0, &p, sizeof p, now);
}

static void held_by_its_step(void) {   /* (step 1b: a boss's copy held by its own Life step, hooks S, P and R; the rules say which) */
    NpmActor a[8];
    uint8_t die[8];
    a_copy(&cop, 1, KR, BARINADE, 10);
    CHECK(npm_lives(&cop, a, die, 8) == 1 && a[0].key == KR && a[0].actor == actor_of(KR) && die[0] == 0);   /* (a boss's copy: held) */
    a_copy(&cop, 1, KA, ARM, 5);
    CHECK(npm_lives(&cop, a, die, 8) == 1 && a[0].key == KA);   /* (a part's too) */
    a_copy(&cop, 1, KP, "Enemy_Test", 10);
    CHECK(npm_lives(&cop, a, die, 8) == 0);   /* (a plain enemy's copy: never) */
    a_copy(&cop, 0, KR, BARINADE, 10);
    CHECK(npm_lives(&cop, a, die, 8) == 0);   /* (the bosses off: a plain enemy) */
    npm_reset(&own, SCENE, VARIANT, 1), own.bosses = 1;   /* (our own boss: our game judges it) */
    const Seen w = seen(KR, BARINADE, rd(0.0f, 1, 10, 1));
    walk(&own, &w, 1, 0);
    event(&own, NP_SERVER_ID, NP_EV_OBJ_OWNER, KR, 0, 1, NULL, 0, 0);
    CHECK(npm_lives(&own, a, die, 8) == 0);
    /* (what the step cut off our killing hit: ours, sent with the rest of our hits, to its owner) */
    a_copy(&cop, 1, KR, BARINADE, 10);
    npm_life_cut(&cop, KR, 6, 100 * MS);
    npm_life_cut(&cop, KR, 0, 100 * MS);
    npm_life_cut(&cop, KP, 6, 100 * MS);   /* (not followed: nothing) */
    npm_tick(&cop, 120 * MS, 0, 1, &out);
    CHECK(out.n_damages == 0);   /* (summed 100 ms first) */
    npm_tick(&cop, 250 * MS, 0, 1, &out);
    CHECK(out.n_damages == 1 && damage_amount(&out, 0) == 6 && cop.counts.cuts == 1 && noted(&cop, "held at 1"));
    /* (its owner's fall to 0 in a sample: not replayed, the REMOVE dead that follows ends it; a fall above 0 is) */
    a_copy(&cop, 1, KR, BARINADE, 10);
    sample(&cop, 1, KR, 0, 2, 50 * MS);
    npm_tick(&cop, 50 * MS, 0, 1, &out);
    CHECK(out.n_life == 0);
    a_copy(&cop, 1, KP, "Enemy_Test", 10);   /* (a plain enemy's: the lethal hit replayed as before) */
    sample(&cop, 1, KP, 0, 2, 50 * MS);
    npm_tick(&cop, 50 * MS, 0, 1, &out);
    CHECK(out.n_life == 1 && out.life[0].lethal);
    /* (its owner's death: let die, listed so until it is gone; a cut then is nobody's) */
    a_copy(&cop, 1, KR, BARINADE, 10);
    died(&cop, 1, KR, 100 * MS);
    CHECK(npm_lives(&cop, a, die, 8) == 1 && die[0] == 1);
    npm_life_cut(&cop, KR, 4, 150 * MS);
    npm_tick(&cop, 400 * MS, 0, 1, &out);
    CHECK(out.n_damages == 0);
}

static void stuns(void) {   /* (a copy's own stun: shown, said to its owner as a DAMAGE of 0: Squadala's issue 150, ai-stuns) */
    static const char *const boss_stuns[] = {"Down", "Down_Loop", "Fall", "Stun", "StunA", "ShortStun_L", "Faint", "Chance", "ChanceTime",
        "ChanceTime_Loop", "DownTimeReaction_Start", "LightBallDamage_Loop", "LightArrowDown_Start", "LightArrowDamage_End",
        "Lightarrow_Damage_Start", "Dark_Chance_St", "DarkChanceSt", "Paralysis_Start", "Freeze", "FreezeBreak", "Tail_Chance",
        "Stun_ModelOnlyLOD", "Down_LOD"};
    for (size_t k = 0; k < sizeof boss_stuns / sizeof *boss_stuns; k++) CHECK(npm_stun_anim(boss_stuns[k], 1));
    static const char *const boss_moves[] = {"Wait", "Damage", "SmallDamage", "ChanceAfterAttack", "Attack_Chance", "SpinChance_St",
        "BigChance", "Tired_Loop", "Ceiling_Spawn_Chance_St", "Repel_Down", "Dark_Wait", "DownStream", ""};
    for (size_t k = 0; k < sizeof boss_moves / sizeof *boss_moves; k++) CHECK(!npm_stun_anim(boss_moves[k], 1));
    CHECK(!npm_stun_anim(NULL, 1) && !npm_stun_anim(NULL, 0));
    CHECK(npm_stun_anim("Stun", 0) && npm_stun_anim("ShortStun_R", 0) && npm_stun_anim("Paralysis_Loop", 0) && npm_stun_anim("Faint", 0));
    CHECK(!npm_stun_anim("Down", 0) && !npm_stun_anim("Fall", 0) && !npm_stun_anim("Chance", 0) && !npm_stun_anim("Damage", 0));
    a_copy(&cop, 1, KP, "Enemy_Test", 10);
    CHECK(npm_own_anim(&cop, KP, "Wait", 50 * MS) == 0);
    CHECK(npm_own_anim(&cop, KP, "Stun", 100 * MS) == 0);   /* (a plain enemy's own stun: its owner's animation put back at once) */
    npm_tick(&cop, 150 * MS, 0, 1, &out);
    CHECK(out.n_damages == 1 && damage_amount(&out, 0) == 0 && cop.counts.stuns == 1 && noted(&cop, "stunned here"));
    CHECK(npm_own_anim(&cop, KP, "Stun", 1000 * MS) == 0);   /* (the same stun going on: said once) */
    npm_tick(&cop, 1050 * MS, 0, 1, &out);
    CHECK(out.n_damages == 0);
    CHECK(npm_own_anim(&cop, KP, "Wait", 2100 * MS) == 0 && npm_own_anim(&cop, KP, "Stun", 2200 * MS) == 0);   /* (a new one, 2 s on) */
    npm_tick(&cop, 2250 * MS, 0, 1, &out);
    CHECK(out.n_damages == 1 && damage_amount(&out, 0) == 0);
    CHECK(npm_own_anim(&cop, KP, "Wait", 2300 * MS) == 0 && npm_own_anim(&cop, KP, "Stun", 2400 * MS) == 0);   /* (another within 2 s) */
    npm_tick(&cop, 2450 * MS, 0, 1, &out);
    CHECK(out.n_damages == 0);
    CHECK(npm_own_anim(&cop, KP, "Down", 4600 * MS) == 0);   /* (a plain enemy's down: no stun) */
    npm_tick(&cop, 4650 * MS, 0, 1, &out);
    CHECK(out.n_damages == 0);
    /* (its owner's in a stun: the one put on our copy is the owner's, also once the owner's has ended and ours still plays it) */
    sample_as(&cop, 1, KP, 10, 3, "Stun", 4700 * MS);
    CHECK(npm_own_anim(&cop, KP, "Wait", 4750 * MS) == 0 && npm_own_anim(&cop, KP, "Stun", 4800 * MS) == 0);
    sample_as(&cop, 1, KP, 10, 4, "Walk", 5000 * MS);
    CHECK(npm_own_anim(&cop, KP, "Stun", 7000 * MS) == 0 && npm_own_anim(&cop, KP, "Stun", 7100 * MS) == 0);
    npm_tick(&cop, 7150 * MS, 0, 1, &out);
    CHECK(out.n_damages == 0 && cop.counts.stuns == 2);
    a_copy(&cop, 1, KR, BARINADE, 10);   /* (a boss's copy: its own Down a stun, shown 0.5 s over its owner's) */
    CHECK(npm_own_anim(&cop, KR, "Wait", 50 * MS) == 0 && npm_own_anim(&cop, KR, "Down_Start", 100 * MS) == 1);
    npm_tick(&cop, 150 * MS, 0, 1, &out);
    CHECK(out.n_damages == 1 && damage_amount(&out, 0) == 0);
    CHECK(npm_own_anim(&cop, KR, "Down_Start", 550 * MS) == 1 && npm_own_anim(&cop, KR, "Down_Loop", 700 * MS) == 0);
    died(&cop, 1, KR, 800 * MS);
    CHECK(npm_own_anim(&cop, KR, "Wait", 3000 * MS) == 0 && npm_own_anim(&cop, KR, "Down_Start", 3100 * MS) == 0);   /* (its owner's dead) */
    CHECK(npm_own_anim(&own, KR, "Stun", 100 * MS) == 0 && npm_own_anim(&cop, 0x9999, "Stun", 0) == 0);   /* (ours; not followed) */
}

static void own_wake(void) {   /* (12-11 lab: a boss's copy that begins its own intro here while its owner's still waits for its
                                  fight: our game woke it, so the fight is ours, said as a stun; our own intro shown meanwhile) */
    CHECK(npm_event_anim("C01-Enemy_DungeonBoss_Gohma-A-0") && npm_event_anim("C03_00-Enemy_DungeonBoss_Gohma-A-0") &&
          npm_event_anim("AS-C10-Dm_FireTemple_BossIn_Enemy_DungeonBoss_Volvagia-A-0") && npm_event_anim("Dm_Deku_BossIn") &&
          npm_event_anim("C12_Walk"));
    CHECK(!npm_event_anim("CeilingMove") && !npm_event_anim("Climb_All") && !npm_event_anim("C") && !npm_event_anim("C1") &&
          !npm_event_anim("C01") && !npm_event_anim("Chance") && !npm_event_anim("") && !npm_event_anim(NULL));
    CHECK(npm_wait_anim("Sleep") && npm_wait_anim("Pre_Battle_Ceiling_Wait") && npm_wait_anim("Pre_Battle_Ceiling_Find") &&
          !npm_wait_anim("Pre_Battle") && !npm_wait_anim("Sleep_End") && !npm_wait_anim("Walk") && !npm_wait_anim(NULL));
    a_copy(&cop, 1, KR, "Enemy_DungeonBoss_Gohma", 21);
    sample_as(&cop, 1, KR, 21, 2, "Pre_Battle_Ceiling_Wait", 50 * MS);
    CHECK(npm_own_anim(&cop, KR, "Pre_Battle_Ceiling_Wait", 60 * MS) == 0 && npm_own_anim(&cop, KR, "Pre_Battle_Ceiling_Find", 80 * MS) == 0);
    CHECK(npm_own_anim(&cop, KR, "C01-Enemy_DungeonBoss_Gohma-A-0", 100 * MS) == 1);   /* (our own intro: shown, asked for) */
    npm_tick(&cop, 150 * MS, 0, 1, &out);
    CHECK(out.n_damages == 1 && damage_amount(&out, 0) == 0 && noted(&cop, "began its own fight here"));
    CHECK(npm_own_anim(&cop, KR, "C02-Enemy_DungeonBoss_Gohma-A-0", 900 * MS) == 1);   /* (the same intro going on: asked once) */
    npm_tick(&cop, 950 * MS, 0, 1, &out);
    CHECK(out.n_damages == 0);
    CHECK(npm_own_anim(&cop, KR, "Walk_Start", 1000 * MS) == 0);   /* (after it, the owner's put back as before) */
    /* (its owner's game began the fight first, its intro in its samples: ours is no ask, and the owner's is put on ours) */
    a_copy(&cop, 1, KR, "Enemy_DungeonBoss_Gohma", 21);
    sample_as(&cop, 1, KR, 21, 2, "C01-Enemy_DungeonBoss_Gohma-A-0", 50 * MS);
    CHECK(npm_own_anim(&cop, KR, "C01-Enemy_DungeonBoss_Gohma-A-0", 100 * MS) == 0);
    sample_as(&cop, 1, KR, 21, 3, "Walk", 200 * MS);
    CHECK(npm_own_anim(&cop, KR, "C02-Enemy_DungeonBoss_Gohma-A-0", 300 * MS) == 0);   /* (nor while its owner fights) */
    npm_tick(&cop, 350 * MS, 0, 1, &out);
    CHECK(out.n_damages == 0 && cop.counts.stuns == 0);
    /* (a plain enemy in an event's animation: never; nor ours) */
    a_copy(&cop, 1, KP, "Enemy_Test", 10);
    sample_as(&cop, 1, KP, 10, 2, "Sleep", 50 * MS);
    CHECK(npm_own_anim(&cop, KP, "C01-Enemy_Test-A-0", 100 * MS) == 0);
    npm_tick(&cop, 150 * MS, 0, 1, &out);
    CHECK(out.n_damages == 0);
    CHECK(npm_own_anim(&own, KR, "C01-Enemy_DungeonBoss_Gohma-A-0", 100 * MS) == 0);
}

static void follows(void) {   /* (12-17, Amber's #3: a copy takes its owner's verbs once its owner's boss is in its fight, its own
                                 intro played here or not; it is shown the intro movie while its owner's intro plays, past the door) */
    CHECK(npm_boss_follows("Walk", 0) && npm_boss_follows("AttackWait", 0) && npm_boss_follows("Down_Start", 0) &&
          npm_boss_follows("CeilingMove", 1) && npm_boss_follows("Climb_All", 0));
    CHECK(!npm_boss_follows("Sleep", 0) && !npm_boss_follows("Pre_Battle_Ceiling_Wait", 1) && !npm_boss_follows("Pre_Battle_Ceiling_Find", 0) &&
          !npm_boss_follows("C01-Enemy_DungeonBoss_Gohma-A-0", 1) && !npm_boss_follows("C03_00-Enemy_DungeonBoss_Gohma-A-0", 0));
    CHECK(!npm_boss_follows("", 0) && npm_boss_follows("", 1) && !npm_boss_follows(NULL, 0) && npm_boss_follows(NULL, 1));
    CHECK(npm_boss_movie_due("C01-Enemy_DungeonBoss_Gohma-A-0", 0, 0, 1) && npm_boss_movie_due("AS-C10-Dm_Test-A-0", 0, 0, 1));
    CHECK(!npm_boss_movie_due("C01-Enemy_DungeonBoss_Gohma-A-0", 0, 0, 0) && !npm_boss_movie_due("C01-Enemy_DungeonBoss_Gohma-A-0", 1, 0, 1) &&
          !npm_boss_movie_due("C01-Enemy_DungeonBoss_Gohma-A-0", 0, 1, 1) && !npm_boss_movie_due("Pre_Battle_Ceiling_Find", 0, 0, 1) &&
          !npm_boss_movie_due("Walk", 0, 0, 1) && !npm_boss_movie_due("", 0, 0, 1) && !npm_boss_movie_due(NULL, 0, 0, 1));
    /* (its owner's slot 0 as its samples said it: none before one came) */
    char a[NPM_NAME];
    static NpmObj none;
    npm_owner_anim(&none, a);
    CHECK(a[0] == 0 && !npm_boss_follows(a, 0));
    a_copy(&cop, 1, KR, "Enemy_DungeonBoss_Gohma", 21);
    sample_as(&cop, 1, KR, 21, 2, "C01-Enemy_DungeonBoss_Gohma-A-0", 50 * MS);
    npm_owner_anim(obj(&cop, KR), a);
    CHECK(!strcmp(a, "C01-Enemy_DungeonBoss_Gohma-A-0") && !npm_boss_follows(a, 1) && npm_boss_movie_due(a, 0, 0, 1));
    sample_as(&cop, 1, KR, 21, 3, "Walk", 200 * MS);
    npm_owner_anim(obj(&cop, KR), a);
    CHECK(!strcmp(a, "Walk") && npm_boss_follows(a, 0) && !npm_boss_movie_due(a, 0, 0, 1));
    npm_owner_anim(NULL, a);
    CHECK(a[0] == 0);
}

static void plain_to_the_rules(void) {   /* (the minions and Dead Hand's hands: host/netplay_mobs.c never gives them; plain if given) */
    npm_reset(&own, SCENE, VARIANT, 1), own.bosses = 1;
    const Seen w[] = {seen(KR, "Enemy_DeadHand", rd(0.0f, 1, 10, 1)), seen(KA, "Enemy_DeadHand_Hand", rd(3.0f, 1, 5, 1)),
                      seen(KP, "Enemy_BabyDodongo", rd(1.0f, 1, 2, 1)), seen(KJ, "Enemy_DungeonBoss_Volvagia", rd(9.0f, 1, 10, 1))};
    walk(&own, w, 4, 0);
    CHECK(obj(&own, KR)->boss == NPB_ROOT && obj(&own, KA)->boss == NPB_NONE && obj(&own, KP)->boss == NPB_NONE &&
          obj(&own, KJ)->boss == NPB_ROOT);
    npm_tick(&own, 0, 0, 1, &out);
    CHECK(flagged(&out, KR) && flagged(&out, KJ) && listed(&out, KA) && !flagged(&out, KA) && listed(&out, KP) && !flagged(&out, KP));
    CHECK(out.n_group == 0);   /* (no parts: no GROUP) */
}

static void group_dropped(void) {   /* (GROUP is the server's alone: one relayed by an old server, or any, changes nothing) */
    static NpmSync before;
    npm_reset(&own, SCENE, VARIANT, 1), own.bosses = 1;
    const Seen w[] = {seen(KR, BARINADE, rd(0.0f, 1, 10, 1)), seen(KA, ARM, rd(3.0f, 1, 5, 1))};
    walk(&own, w, 2, 0);
    NpObjGroup g[2];
    memset(g, 0, sizeof g);
    g[0].member.key = KA, g[0].root.key = KP, g[0].flags = NP_GROUP_BOSS, g[1].member.key = KR, g[1].root.key = KA;
    memcpy(&before, &own, sizeof own);
    npm_event(&own, 3, NP_EV_OBJ_GROUP, 2, g, 100 * MS);
    npm_event(&own, NP_SERVER_ID, NP_EV_OBJ_GROUP, 2, g, 100 * MS);
    CHECK(!memcmp(&before, &own, sizeof own));
    CHECK(NP_EV_OBJ_GROUP == 12 && np_obj_entry(NP_EV_OBJ_GROUP) == sizeof(NpObjGroup) && sizeof(NpObjGroup) == 40 && NP_OBJ_BOSS == 8 &&
          NP_GROUP_BOSS == 1 && NP_GROUP_MANAGER == 2 && (int)NP_OBJS_MOST(NP_EV_OBJ_GROUP) >= NPB_MOST);
}

int main(void) {
    switch_off();
    here_and_group();
    twinrova();
    copy_rules();
    deaths();
    held_by_its_step();
    stuns();
    own_wake();
    follows();
    plain_to_the_rules();
    group_dropped();
    printf("RULES %d\n", failures);
    return failures ? 1 : 0;
}
"""


def check(ok, why):
    if not ok:
        raise SystemExit("FAIL: " + why)


def block(text, head):
    check(head in text, "no " + head.rstrip(" {"))
    start = text.index(head)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def check_source():
    proto = (HOST / "netplay_proto.h").read_text(encoding="utf-8")
    bosses = (HOST / "netplay_bosses.h").read_text(encoding="utf-8")
    net = (HOST / "netplay.c").read_text(encoding="utf-8")
    mobs = (HOST / "netplay_mobs.c").read_text(encoding="utf-8")
    sync = (HOST / "netplay_mobs_sync.c").read_text(encoding="utf-8")

    # (the protocol: a kind of its own, the boss flag, the entry; the version kept: a server before relays GROUP, harmless)
    check(re.search(r"NP_EV_OBJ_GROUP = 12,", proto) and "NP_OBJ_BOSS = 8 }" in proto and
          "_Static_assert(sizeof(NpObjGroup) == 40" in proto and "enum { NP_GROUP_BOSS = 1, NP_GROUP_MANAGER = 2 };" in proto and
          "kind == NP_EV_OBJ_GROUP ? sizeof(NpObjGroup) : 0;" in proto, "netplay_proto.h: GROUP, NP_OBJ_BOSS or NpObjGroup is not as tested")
    check("#define NP_PROTO_VERSION 10" in proto, "netplay_proto.h: NP_PROTO_VERSION changed: a server before still works with GROUP")

    # (the table: Squadala's, credited; no game memory, no host: it builds alone)
    check(bosses.startswith("/* SPDX-License-Identifier: GPL-3.0-or-later") and "github.com/daurosk/oot-remake-multiplayer" in bosses,
          "netplay_bosses.h: Squadala's port is not credited with its licence")
    check("hos_" not in bosses and "GP(" not in bosses and '#include "hos.h"' not in bosses and "windows.h" not in bosses.lower(),
          "netplay_bosses.h reaches the game or the host: it is to build alone")
    check(all(line.startswith("static inline ") for line in bosses.splitlines() if line.startswith("static ")),
          "netplay_bosses.h: a function that is not static inline")

    # (the game: the switch read once with the others, on unless 0; the rules told; the filter lets bosses in only with it)
    frame = block(mobs, "void hos_netplay_mobs_frame(Ctx *c, int event, int64_t map, uint32_t scene, unsigned variant) {")
    once = block(frame, "if (!checked) {")
    check('bosses = !getenv("HOS_NETPLAY_BOSSES") || atoi(getenv("HOS_NETPLAY_BOSSES")) != 0;' in once,
          "netplay_mobs.c: HOS_NETPLAY_BOSSES is not read once, on unless 0")
    check("npm_reset(&sync, scene, variant, (uint8_t)self), sync.verbose = probe;\n        sync.bosses = bosses;" in frame,
          "netplay_mobs.c: the rules are not told HOS_NETPLAY_BOSSES at every reset")
    check(len(re.findall(r"(?<![\w.>])bosses = ", mobs)) == 1 and "static int bosses;" in mobs, "netplay_mobs.c: the switch is set elsewhere")
    en = block(mobs, "static int enemy(uint64_t actor, char *out_name, size_t cap) {")
    boss_in = "if (bosses && npb_kind(out_name) != NPB_NONE) return 1;"
    check(boss_in in en and en.index('strstr(out_name, "_Dictionary")') < en.index(boss_in) < en.index('"_Attention"'),
          "netplay_mobs.c: a boss or its part is let in other than after the Enemy_ and _Dictionary test, before the refusals")
    for name in ("Enemy_DungeonBoss_", "Enemy_MiddleBoss_", "Enemy_DeadHand", "Enemy_Gohma_", "Enemy_KotakeKoumeBattleManager"):
        check('"%s"' % name in en, "netplay_mobs.c: %s no longer refused with the switch off" % name)
    # (a part with no placement keyed by its order, those of a walk taken by name, x, z; lifeless bosses followed by pose)
    check("if (boss == NPB_PART && (!key || key == ~0ULL) && !(key = made_key(a, name))) {" in frame and
          "qsort(fresh, (size_t)n_fresh, sizeof *fresh, fresh_order);" in frame and "if (!r.has_life && !boss) continue;" in frame and
          "if (r.has_life || o->boss) npm_read(&sync, i, &r, now);" in frame and "if (bosses) made_walked(), minions_walked();" in frame,
          "netplay_mobs.c: the parts with no placement, or the bosses with no life, are not walked as tested")
    # (12-11: a boss's hatchlings as each player's set: ours walked and listed as a set's enemy of ours under our count's key, unless
    # one of our copies of the others'; the others' made by the name their key holds, kept while their maker's lives)
    check("if (session && bosses && in_dungeon && (mk = npb_set_minion(name)) >= 0 && !set_copy_actor(a)) {" in frame and
          "placed = !h || h == ~0ULL ? minion_ours(a, mk, &fresh, &from_hatch) : 0;" in frame and
          "npm_walk_seen(&sync, npm_set_key(placed, (uint8_t)self), a, name, &r, now);" in frame and
          "(n_minions && (!h || h == ~0ULL) && minion_is(a, key))" in mobs and
          "else if (!name && bosses) name = npb_set_minion_name(npb_minion_of(w[j].placed));" in mobs and
          "if (npb_minion_of(k->placed) < 0 && !placed_here(k->placed, now, SET_ROOM_NS)) {" in frame and
          "n_minions = 0, minions_ours = 0, minion_count = ((uint64_t)(now / 1000000) & 0xffffffffULL) << 8;" in frame and
          "if (req && (ld32(req) & 0xffff) == 3 && ld64(req + 8) == a) return 1;" in mobs,
          "netplay_mobs.c: a boss's hatchlings are not each player's set as tested")
    # (and each player in the fight has a set: our boss's hatchlings said (NP_EV_MINION_HATCH), never one we made on another's; the
    # others' made here as ours when our Link is near, kept by the walk as ours)
    proto = (HOST / "netplay_proto.h").read_text(encoding="utf-8")
    net = (HOST / "netplay.c").read_text(encoding="utf-8")
    check("NP_EV_MINION_HATCH = 16," in proto and "_Static_assert(sizeof(NpHatch) == 16" in proto, "netplay_proto.h: no hatch event")
    check("if (fresh && !from_hatch && minion_boss_ours(name)) {" in frame and "hos_netplay_hatch_out(session, scene, variant, &e);" in frame and
          "*fresh = 1, *from_hatch = m->from_hatch = hatch_made_is(a);" in mobs and
          "npb_d2(e[j].pos, at) <= NPB_SUMMONED * NPB_SUMMONED" in mobs and
          "create_ask(c, hatch_blocks + SET_BLOCK * (uint64_t)slot, name, e[j].pos)" in mobs and
          "set_copies_step(c, now, probe), hatch_step(c, session, scene, now, probe);" in frame,
          "netplay_mobs.c: our boss's hatchlings are not said, or the others' not made here as ours, as tested")
    check("(p[1] | p[2] << 8) == NP_EV_MINION_HATCH" in net and "h.scene && h.scene == objs_in_scene && h.variant == objs_in_variant" in net and
          "m[0] = (uint8_t)NP_EV_MINION_HATCH" in net and "hatch_out_r = hatch_out_w, hatch_in_r = hatch_in_w;" in net and
          "hatch_in_r = hatch_in_w;" in net, "netplay.c: the hatch event is not sent and taken as the verbs are")
    check(frame.index("if (bosses) made_walked(), minions_walked();") < frame.index("if (session) npm_walk_end(&sync, now);"),
          "netplay_mobs.c: the parts' keys are aged after the rules' walk ends")
    check("m->key = npb_spawn_key(scene, f->name, made_order[k].next++)" in mobs and "n_made = n_made_order = 0" in frame,
          "netplay_mobs.c: a part's key is not npb_spawn_key by its name's order in this map")
    check("(n_made && (!h || h == ~0ULL) && made_is(a, key)) ||" in mobs and "return h == key ||" in mobs,
          "netplay_mobs.c: a part keyed by its order is not told its actor's still")
    here_at = frame.index("hos_netplay_objs_here(session, scene, variant, out.status, out.here_e, (size_t)out.n_here);")
    group_at = frame.index("if (out.n_group) hos_netplay_objs_group(session, scene, variant, out.group_e, (size_t)out.n_group);")
    check(here_at < group_at < frame.index("hos_netplay_objs_out(session, NP_EV_OBJ_SAMPLE"), "netplay_mobs.c: GROUP not given right after its HERE")

    # (the rules: bosses only with the switch; flagged, grouped, GROUP with HERE; no resend, no raise, the kill once, held deletes)
    check("o->boss = s->bosses ? npb_kind(o->name) : NPB_NONE;" in sync and "if (s->bosses) group_walk(s, now);" in sync and
          "if (s->bosses) group_out(s, now, out);" in sync and "(o->boss == NPB_ROOT ? NP_OBJ_BOSS : 0)" in sync,
          "netplay_mobs_sync.c: the bosses are not followed, flagged and grouped by the switch alone")
    check("if (!o->boss && o->killed_at && " in sync and "} else if (!o->boss && o->owner_life > o->r.life" in sync and
          "o->kill_given = o->boss != NPB_NONE;" in sync and "const NpmObj *b = o->boss ? held_by(s, o) : NULL;" in sync,
          "netplay_mobs_sync.c: a boss's resend, raise, kill or delete is not as tested")
    check("TODO, boss sync" not in sync and "(hook S, main+0x49dcb0, 0x804bdcb0; npm_lives)" in sync and
          "if (o->owner_life < o->r.life && !(o->boss && o->owner_life <= 0)) {" in sync,
          "netplay_mobs_sync.c: a boss copy's hold by its Life step (hooks S, P, R) is not said, or its owner's fall to 0 is replayed")
    check(frame.index("hos_netplay_mobs_life_cut(lives[i])") < frame.index("npm_tick(&sync, now, status, act, &out);") and
          "lives_publish();" in frame and "hos_netplay_mobs_life_forget(), n_lives = 0;" in frame and
          "hos_netplay_mobs_life_set(lives, life_die, (size_t)n_lives);" in frame,
          "netplay_mobs.c: the Life step's table is not published each frame (and paused), its cuts not taken before the step, "
          "or kept past a new map")
    publish = block(mobs, "static void lives_publish(void) {")
    check("is_enemy(a[i].actor, a[i].key, 1) ? component(a[i].actor, 0x2b8) : 0" in publish,
          "netplay_mobs.c: a copy's Life is published unchecked (not its actor, or gone)")
    check("if (!es || kind == NP_EV_OBJ_HERE || kind == NP_EV_OBJ_GROUP) return;" in sync, "netplay_mobs_sync.c: a GROUP relayed is taken")
    check("hos_" not in sync and "GP(" not in sync, "netplay_mobs_sync.c reaches the game or the host")

    # (12-17, Amber's #3: the intro movie asked only past the boss door, whose flag is each player's own (shared, it shut the door on
    # a player still outside: Squadala's issue 148); the copy follows once its owner's boss fights)
    sync_list = (ROOT / "scripts" / "netplay" / "sync_list.py").read_text(encoding="utf-8")
    per_player = sync_list[sync_list.index("PER_PLAYER = ("):]
    per_player = per_player[:per_player.index("\n)\n")]
    movies = block(bosses, "static inline const NpbIntro *npb_intro(const char *boss) {")
    rooms = re.findall(r'\{"Enemy_\w+", "\w+", "(\w+)",', movies)
    check(rooms and all('"%s"' % r in per_player for r in rooms), "netplay_bosses.h: a boss room's door flag is not a player's own")
    movie = block(mobs, "static void boss_movie(const NpmObj *o, BossVerbs *b, const char *theirs, int64_t now) {")
    check("npb_intro(o->name)" in movie and "oot_game_flag(in->in_room) == 1" in movie and "oot_game_free_play()" in movie and
          "b->movie_tries >= BV_MOVIE_TRIES" in movie and "npm_boss_movie_due(theirs, b->intro, b->ready," in movie,
          "netplay_mobs.c: the intro movie is asked unchecked (its room's flag, free play, its tries)")
    lit = block(mobs, "static void boss_battle_flags(const NpmObj *o, BossVerbs *b) {")
    check('getenv("HOS_NETPLAY_BOSS_LIGHT")' in lit and "oot_game_flag(in->in_room) != 1) return;" in lit and
          "oot_game_flag(in->battle[k]) == 0" in lit and "else boss_battle_flags(o, b);" in mobs,
          "netplay_mobs.c: a follower's battle flags are raised unchecked (its switch, past the door, down only, following)")
    # (boss-x: a copy waiting while its owner's waits is left to its own AI, so our Link's look-up wakes it here)
    waits = block(mobs, "static int boss_waits_here(const NpmShow *w, int64_t now) {")
    check("sync.o[i].boss != NPB_ROOT || !npm_wait_anim(w->anim)" in waits and "if (!npm_wait_anim(own)) return 0;" in waits and
          "npm_own_anim(&sync, w->key, own, now);" in waits and "if (!boss_waits_here(w, now)) {\n                    put_pose(c, w);" in mobs,
          "netplay_mobs.c: a waiting boss copy is still held to its waiting owner's pose, or no longer told to the rules")

    # (the network: a slot of its own, cleared at JOINED, sent right after its HERE, never queued, never taken from another)
    check("#define OBJ_GROUP_MOST ((NP_MAX_PAYLOAD - 3 - sizeof(NpObjs)) / sizeof(NpObjGroup))" in net and
          "NpObjGroup e[OBJ_GROUP_MOST];\n} objs_group;" in net, "netplay.c: no GROUP slot")
    check(re.search(r"objs_session = joined, [^\n]*\n\s*objs_group\.due = 0;", net), "netplay.c: GROUP not cleared at JOINED")
    check(re.search(r"kind == NP_EV_OBJ_HERE \|\|\s*kind == NP_EV_OBJ_GROUP\)\s*return 1;", net), "netplay.c: another's GROUP is taken")
    here_send = net.index("objs_head(m, NP_EV_OBJ_HERE, scene_sent")
    group_send = net.index("objs_head(m, NP_EV_OBJ_GROUP, scene_sent")
    check(here_send < group_send < net.index("(the samples: the oldest"), "netplay.c: GROUP not sent right after HERE, before the samples")
    tick = net[net.index("(HERE: the newest list"):group_send]
    check("objs_group.due = 0" in tick and tick.count("ReleaseSRWLockExclusive(&objs_lock);") == 1,
          "netplay.c: GROUP not taken with its HERE, in one hold of the lock")
    check("kind == NP_EV_OBJ_HERE || kind == NP_EV_OBJ_GROUP) return 0;" in net and
          "int hos_netplay_objs_group(int session, uint32_t scene, unsigned variant, const NpObjGroup *e, size_t n) {" in net,
          "netplay.c: GROUP queued with the other events, or not given its own call")


def build_and_run(cc, tmp, name, source, files):
    src, exe = tmp / (name + ".c"), tmp / name
    src.write_text(source, encoding="utf-8", newline="\n")
    windows = os.name == "nt"
    extra = {"creationflags": subprocess.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS} if windows else {}
    build = subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(HOST), str(src), *[str(f) for f in files],
                            "-o", str(exe), "-lm"], **extra)
    check(build.returncode == 0, f"{name} did not compile: see the compiler's output above")
    run = subprocess.run([str(exe)], capture_output=True, text=True, encoding="utf-8", **extra)
    print(run.stderr, end="")
    check(run.returncode == 0, f"{name}'s checks failed")
    return run.stdout


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default=os.environ.get("CC", "gcc"))
    a = p.parse_args()
    check_source()
    vector = "0x%016xULL" % spawn_key(0x51ce0001, "Enemy_DungeonBoss_Barinade_Arm", 2)
    with tempfile.TemporaryDirectory(prefix="netplay-bosses-") as t:
        tmp = Path(t).resolve()
        table = build_and_run(a.cc, tmp, "bosses_table", TABLE.replace("SPAWN_VECTOR", vector), [])
        rules = build_and_run(a.cc, tmp, "bosses_rules", RULES, [HOST / "netplay_mobs_sync.c"])
    check("TABLE 0" in table and "RULES 0" in rules, "a harness did not finish")
    print("PASS: netplay bosses: the table (bosses, parts, minions, rules, groups, spawn keys); the rules on and off (HERE's flag, "
          "GROUP with HERE and on a change, no resend or raise, the kill once, held deletes, a copy's own intro while its owner's "
          "waits asked for, GROUP dropped); the game, the network and the protocol")


if __name__ == "__main__":
    main()
