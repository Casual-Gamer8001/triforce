/* SPDX-License-Identifier: GPL-3.0-or-later
   ((Triforce) NetPlay, the bosses' table) Which enemies are bosses, which are a boss's parts and which root each part follows,
   with no game memory and no system call (every function static inline: tests/test_netplay_bosses.py compiles it alone);
   host/netplay_mobs.c and host/netplay_mobs_sync.c use it when HOS_NETPLAY_BOSSES=1.

   Ported from Squadala's co-op mod (github.com/daurosk/oot-remake-multiplayer, lichii/hook/coop_objects_sync.cpp: PartRules
   395-479, PartOf 483, PackFamily 668-689, IsBossOrPart 702, IsGroupRoot 726, IsBossPart 734, IsBoss 739, GroupsOf 769-875,
   IsHatchingEgg 877, IsHatchling 881, MinionMaker 945-968, SceneSpawnId 1180; coop_objects_sync.h MiddleBossPair 701,
   kGroupKeep 844; GPL-3.0-or-later), its bosses' rules alone (its plain enemies' packs and broods come later):
   - a part rule: a member's exact name, the roots it follows (the first of them found within reach) and its reach (any, or
     40 m for what a boss calls up in its fight);
   - a boss (NPB_ROOT): an Enemy_DungeonBoss_ or Enemy_MiddleBoss_ actor, Enemy_DeadHand or a rule's first root (Twinrova's
     battle manager) that is no part, and not the picture book's (_Dictionary). The part rules come first: a rule by the
     name's start alone made King Dodongo's _Attention_RollingCenter a boss of its own (Squadala's row 149). Twinrova is a
     root (Koume's and Kotake's while her battle manager is not loaded) and her battle manager's member at once; Volvagia has
     no parts (her fire and rocks are shots); Dead Hand's hands are no part of him (row 232: placed enemies of their own);
   - a part (NPB_PART): a rule's member that is no root, made by its boss's game as the boss loads (the Attention actors,
     Barinade's arms and jellyfish, Morpha's tentacle, Phantom Ganon's riders): every game has its own; one with no placement
     hash is keyed by the order it came in (npb_spawn_key);
   - a minion: a member its boss makes in the fight (Gohma's eggs and larvae, King Dodongo's babies and their spawner, Big
     Octo's bubbles, Meg's decoys: MinionMaker, IsHatchingEgg, IsHatchling): a part by the rules, but each game's own for now
     (Squadala shares its boss owner's alone), so NPB_NONE;
   - a group (npb_group): each member's root, the nearest of its rule's first root name within reach (on a tie the lower key,
     so every game picks the same), else of the next; the root it was linked to stays while within 1.25 times the reach
     (kGroupKeep), so a part near the edge does not flip. The Lizalfos pair of Dodongo's Cavern (MiddleBossPair) is one group
     at any distance, its lowest key the root. */
#ifndef NETPLAY_BOSSES_H
#define NETPLAY_BOSSES_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "netplay_proto.h"

#define NPB_ANY 0.0f         /* (a part's reach: any distance) */
#define NPB_SUMMONED 40.0f   /* (what a boss calls up stays near it: metres) */
#define NPB_KEEP 1.25f       /* (a root linked before stays out to this many times the reach) */
#define NPB_MOST 64          /* (a map's boss objects grouped at most: the rest are on their own) */
#define NPB_MANAGER "Enemy_KotakeKoumeBattleManager"   /* (Twinrova's battle manager: NP_GROUP_MANAGER) */

enum { NPB_NONE, NPB_ROOT, NPB_PART };   /* (npb_kind: not a boss's, a boss, a part its boss's game made as it loaded) */

typedef struct {
    const char *member;      /* (its exact name) */
    const char *roots[2];    /* (followed in this order: the first found within reach; NULL none) */
    float reach;             /* (metres from its root; NPB_ANY any) */
} NpbRule;

/* the part rules (PartRules, its bosses' alone): how many into *n */
static inline const NpbRule *npb_rules(size_t *n) {
    static const NpbRule rules[] = {
        {"Enemy_DungeonBoss_Gohma_Egg", {"Enemy_DungeonBoss_Gohma", NULL}, NPB_SUMMONED},
        {"Enemy_Gohma_Egg", {"Enemy_DungeonBoss_Gohma", NULL}, NPB_SUMMONED},
        {"Enemy_Gohma_Larva", {"Enemy_DungeonBoss_Gohma", NULL}, NPB_SUMMONED},
        {"Enemy_DungeonBoss_Dodongo_Attention", {"Enemy_DungeonBoss_Dodongo", NULL}, NPB_ANY},
        {"Enemy_DungeonBoss_Dodongo_Attention_RollingCenter", {"Enemy_DungeonBoss_Dodongo", NULL}, NPB_ANY},
        {"Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo", {"Enemy_DungeonBoss_Dodongo", NULL}, NPB_ANY},
        {"Enemy_BabyDodongo", {"Enemy_DungeonBoss_Dodongo", NULL}, NPB_SUMMONED},
        {"Enemy_DungeonBoss_Barinade_Arm", {"Enemy_DungeonBoss_Barinade", NULL}, NPB_ANY},
        {"Enemy_DungeonBoss_Barinade_Attention", {"Enemy_DungeonBoss_Barinade", NULL}, NPB_ANY},
        {"Enemy_DungeonBoss_Barinade_Beam", {"Enemy_DungeonBoss_Barinade", NULL}, NPB_ANY},
        {"Enemy_DungeonBoss_Barinade_Jellyfish", {"Enemy_DungeonBoss_Barinade", NULL}, NPB_ANY},
        /* (his painting show, the real rider and the imitation, is his fight: row 114) */
        {"Enemy_PhantomGanonHorse", {"Enemy_DungeonBoss_PhantomGanon", NULL}, NPB_ANY},
        {"Enemy_GhostPicturePerformer_PhantomGanon", {"Enemy_DungeonBoss_PhantomGanon", NULL}, NPB_ANY},
        {"Enemy_GhostPicturePerformer_PhantomGanonHorse", {"Enemy_DungeonBoss_PhantomGanon", NULL}, NPB_ANY},
        {"Enemy_GhostPicturePerformer_PhantomGanonImitation", {"Enemy_DungeonBoss_PhantomGanon", NULL}, NPB_ANY},
        {"Enemy_GhostPicturePerformer_PhantomGanonHorse_Imitation", {"Enemy_DungeonBoss_PhantomGanon", NULL}, NPB_ANY},
        {"Enemy_DungeonBoss_Morpha_Attention", {"Enemy_DungeonBoss_Morpha", NULL}, NPB_ANY},
        {"Enemy_DungeonBoss_Morpha_Attention_Spin", {"Enemy_DungeonBoss_Morpha", NULL}, NPB_ANY},
        {"Enemy_DungeonBoss_Morpha_Tentacle", {"Enemy_DungeonBoss_Morpha", NULL}, NPB_ANY},
        {"Enemy_DungeonBoss_BongoBongo_LeftHand", {"Enemy_DungeonBoss_BongoBongo", NULL}, NPB_ANY},
        {"Enemy_DungeonBoss_BongoBongo_RightHand", {"Enemy_DungeonBoss_BongoBongo", NULL}, NPB_ANY},
        {"Enemy_DungeonBoss_Ganon_Attention", {"Enemy_DungeonBoss_Ganon", NULL}, NPB_ANY},
        {"Enemy_DungeonBoss_Ganon_Crystal", {"Enemy_DungeonBoss_Ganon", NULL}, NPB_ANY},
        {"Enemy_DungeonBoss_Ganon_LegAttention", {"Enemy_DungeonBoss_Ganon", NULL}, NPB_ANY},
        {"Enemy_DungeonBoss_Ganon_SecondHalfBattle", {"Enemy_DungeonBoss_Ganon", NULL}, NPB_ANY},
        /* (Twinrova: the two witches follow her battle manager while it is loaded, else her; she follows the manager) */
        {"Enemy_DungeonBoss_Kotake", {NPB_MANAGER, "Enemy_DungeonBoss_Twinrova"}, NPB_ANY},
        {"Enemy_DungeonBoss_Koume", {NPB_MANAGER, "Enemy_DungeonBoss_Twinrova"}, NPB_ANY},
        {"Enemy_DungeonBoss_Twinrova", {NPB_MANAGER, NULL}, NPB_ANY},
        /* (the mini-bosses) */
        {"Enemy_MiddleBoss_BigOcto_Attention", {"Enemy_MiddleBoss_BigOcto", NULL}, NPB_ANY},
        {"Enemy_Shabom_BigOctoChild", {"Enemy_MiddleBoss_BigOcto", NULL}, NPB_SUMMONED},
        {"Enemy_MiddleBoss_DarkLink_EffectLocater", {"Enemy_MiddleBoss_DarkLink", NULL}, NPB_ANY},
        {"Enemy_MiddleBoss_FlareDancer_FireBody", {"Enemy_MiddleBoss_FlareDancer", NULL}, NPB_ANY},
        {"Enemy_MiddleBoss_Poe_Meg_Dummy", {"Enemy_MiddleBoss_Poe_Meg", NULL}, NPB_ANY},
    };
    *n = sizeof rules / sizeof *rules;
    return rules;
}

/* a member's rule (PartOf), NULL none */
static inline const NpbRule *npb_root_rule(const char *part) {
    size_t n;
    const NpbRule *r = npb_rules(&n);
    for (size_t i = 0; part && i < n; i++)
        if (!strcmp(r[i].member, part)) return &r[i];
    return NULL;
}
/* (IsGroupRoot: some rule's root) */
static inline int npb_root_name(const char *name) {
    size_t n;
    const NpbRule *r = npb_rules(&n);
    for (size_t i = 0; name && i < n; i++)
        for (int k = 0; k < 2; k++)
            if (r[i].roots[k] && !strcmp(r[i].roots[k], name)) return 1;
    return 0;
}
static inline int npb_starts(const char *name, const char *start) { return !strncmp(name, start, strlen(start)); }
/* (IsBossOrPart: a boss or a part by its name) */
static inline int npb_boss_or_part(const char *name) {
    if (!name || strstr(name, "_Dictionary")) return 0;
    if (npb_starts(name, "Enemy_DungeonBoss_") || npb_starts(name, "Enemy_MiddleBoss_") || !strcmp(name, "Enemy_DeadHand")) return 1;
    size_t n;
    const NpbRule *r = npb_rules(&n);
    for (size_t i = 0; i < n; i++)
        if (!strcmp(r[i].roots[0], name)) return 1;
    return 0;
}
/* a boss's part: a rule's member that is no root itself (IsBossPart: a minion is one too) */
static inline int npb_is_part(const char *name) { return npb_root_rule(name) && !npb_root_name(name); }
/* a boss: a boss or a part by its name that is no part (IsBoss: Twinrova is one, King Dodongo's _Attention_RollingCenter not) */
static inline int npb_is_boss(const char *name) { return npb_boss_or_part(name) && !npb_is_part(name); }
/* one its boss makes in the fight (MinionMaker, IsHatchingEgg, IsHatchling): each game's own for now */
static inline int npb_is_minion(const char *name) {
    static const char *const minions[] = {"Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo", "Enemy_BabyDodongo", "Enemy_Shabom_BigOctoChild",
                                          "Enemy_DungeonBoss_Gohma_Egg", "Enemy_Gohma_Egg", "Enemy_Gohma_Larva", "Enemy_MiddleBoss_Poe_Meg_Dummy"};
    for (size_t k = 0; name && k < sizeof minions / sizeof *minions; k++)
        if (!strcmp(name, minions[k])) return 1;
    return 0;
}
/* (12-11, Amber: "making the larva duplicate a set per player and syncing all of them") the minions shared as each player's set:
   the hatchlings each game's boss makes (Gohma's larvae; a copy of her lays her own eggs too, on her owner's verbs). Their eggs
   stay each game's own: every game's Gohma lays hers at the same place, so another's eggs would only double them. Its index
   in this table, -1 none */
static inline const char *npb_set_minion_name(int k) {
    static const char *const minions[] = {"Enemy_Gohma_Larva"};
    return k >= 0 && k < (int)(sizeof minions / sizeof *minions) ? minions[k] : NULL;
}
static inline int npb_set_minion(const char *name) {
    for (int k = 0; name && npb_set_minion_name(k); k++)
        if (!strcmp(name, npb_set_minion_name(k))) return k;
    return -1;
}
/* such a minion's key on the network (its placement's, as a dungeon set's enemy has): a tag, its index and its maker's count, which
   no placement hash is but by a 1 in 2^24 chance (and our walk's own placements are looked up first) */
#define NPB_MINION_TAG 0xa5e7000000000000ULL
static inline uint64_t npb_minion_key(int k, uint64_t count) {
    return NPB_MINION_TAG | ((uint64_t)(k & 0xff) << 40) | (count & 0xffffffffffULL);
}
static inline int npb_minion_of(uint64_t key) {   /* (its index, -1 no minion's key) */
    const int k = (int)((key >> 40) & 0xff);
    return (key & 0xffff000000000000ULL) == NPB_MINION_TAG && npb_set_minion_name(k) ? k : -1;
}/* how it is followed: NPB_ROOT a boss, NPB_PART a part its boss's game made as it loaded, NPB_NONE neither (a minion too) */
static inline int npb_kind(const char *name) {
    return npb_is_boss(name) ? NPB_ROOT : npb_is_part(name) && !npb_is_minion(name) ? NPB_PART : NPB_NONE;
}
/* (the Lizalfos pair of Dodongo's Cavern: PackFamily's "middleboss_lizalfos", MiddleBossPair) */
static inline int npb_pair(const char *name) {
    return name && npb_starts(name, "Enemy_MiddleBoss_Lizalfos") && !strstr(name, "_Dictionary") && !strstr(name, "_Haribote");
}

/* (12-17, Amber's #3) a boss's intro movie, NULL none known: the flow its own appear setting plays (Squadala's table, read from
   the RomFS's Event/EventFlow and RSDB EventSetting: lichii/hook/coop_boss_scenes.cpp kBosses, GPL-3.0-or-later; Gohma's
   InsideTheDekuTree_BossAppear plays Dm_Deku_BossIn, a timeline that moves no fight of its own), for another player's game to
   play by its name while the boss's owner plays its intro; in_room the flag that player's own game sets once its Link is past
   the boss door (a player's own: scripts/netplay/sync_list.py PER_PLAYER). A room with no such flag known has no movie here:
   one asked of a Link still on the way in shut him out (Squadala's issue 148). battle: the flags the appear setting raises for
   the fight in its own game (the room's battle light), which the movie alone leaves down: set in ours once it follows */
typedef struct {
    const char *boss, *movie, *in_room, *battle[2];
} NpbIntro;
static inline const NpbIntro *npb_intro(const char *boss) {
    static const NpbIntro intros[] = {
        {"Enemy_DungeonBoss_Gohma", "Dm_Deku_BossIn", "InsideTheDekuTree_BossArea_ShutIn",
         {"InsideTheDekuTree_BossArea_ChangeENVForBoss", "Gohma_IsLightingForBattle"}},
    };
    for (size_t i = 0; boss && i < sizeof intros / sizeof *intros; i++)
        if (!strcmp(boss, intros[i].boss)) return &intros[i];
    return NULL;
}

/* the key of a part its boss's game made as it loaded, which has no placement hash (SceneSpawnId): FNV-1a 64 over its map's
   scene (np_scene_id, 4 bytes, the low first) and its name, each closed by a 0xff no name has, then its order among the parts
   of that name the map made (4 bytes, the low first), with the top bit set, as Squadala marks them. The same in every game
   whose walk met them in the same order */
static inline uint64_t npb_spawn_key(uint32_t scene, const char *name, unsigned order) {
    uint64_t h = 0xcbf29ce484222325ULL;
    for (int i = 0; i < 4; i++) h = (h ^ ((scene >> (8 * i)) & 0xffu)) * 0x100000001b3ULL;
    h = (h ^ 0xffu) * 0x100000001b3ULL;
    for (const char *c = name ? name : ""; *c; c++) h = (h ^ (uint8_t)*c) * 0x100000001b3ULL;
    h = (h ^ 0xffu) * 0x100000001b3ULL;
    for (int i = 0; i < 4; i++) h = (h ^ ((order >> (8 * i)) & 0xffu)) * 0x100000001b3ULL;
    return h | 1ULL << 63;
}

/* a boss object of a walk, grouped */
typedef struct {
    uint64_t key;      /* (its key: its placement's hash, or its npb_spawn_key) */
    const char *name;
    float pos[3];
    uint64_t root;     /* (in: the root it was linked to, 0 none; out: its root now, 0 none) */
    uint8_t flags;     /* (out: NP_GROUP_BOSS with a root; NP_GROUP_MANAGER too when that is Twinrova's battle manager) */
} NpbMember;

static inline float npb_d2(const float *a, const float *b) {
    float d2 = 0.0f;
    for (int k = 0; k < 3; k++) d2 += (a[k] - b[k]) * (a[k] - b[k]);
    return d2;
}
static inline int npb_at(const NpbMember *m, int n, uint64_t key, int but) {   /* (the member of that key, not but: -1 none) */
    for (int k = 0; key && k < n; k++)
        if (k != but && m[k].key == key) return k;
    return -1;
}
/* each member's root (GroupsOf), from what all n were given (NPB_MOST at most: the rest on their own): every game given the
   same walk picks the same. A member with no rule (a boss but the pair's) has none */
static inline void npb_group(NpbMember *m, int n) {
    uint64_t root[NPB_MOST];
    uint8_t flags[NPB_MOST];
    for (int i = NPB_MOST; i < n; i++) m[i].root = 0, m[i].flags = 0;
    if (n > NPB_MOST) n = NPB_MOST;
    for (int i = 0; i < n; i++) {
        const NpbRule *rule = npb_root_rule(m[i].name);
        const int was = npb_at(m, n, m[i].root, i);
        const float was_d2 = was >= 0 ? npb_d2(m[was].pos, m[i].pos) : 0.0f;
        int r = -1;
        if (rule) {
            const float keep = rule->reach * NPB_KEEP;
            if (was >= 0 && isfinite(was_d2) && (rule->reach <= 0.0f || was_d2 <= keep * keep)) r = was;
            for (int t = 0; r < 0 && t < 2 && rule->roots[t]; t++) {
                float best = 0.0f;
                for (int k = 0; k < n; k++) {
                    if (k == i || !m[k].name || strcmp(m[k].name, rule->roots[t])) continue;
                    const float d2 = npb_d2(m[k].pos, m[i].pos);
                    if (!isfinite(d2) || (rule->reach > 0.0f && d2 > rule->reach * rule->reach)) continue;
                    if (r < 0 || d2 < best || (d2 == best && m[k].key < m[r].key)) r = k, best = d2;
                }
            }
        } else if (npb_pair(m[i].name)) {   /* (the pair: one linked before kept while its key is the lower, else the lowest) */
            if (was >= 0 && npb_pair(m[was].name) && !(m[i].key < m[was].key) && isfinite(was_d2)) r = was;
            if (r < 0) {
                int low = i;
                for (int k = 0; k < n; k++)
                    if (m[k].key < m[low].key && npb_pair(m[k].name) && isfinite(npb_d2(m[k].pos, m[i].pos))) low = k;
                if (low != i) r = low;
            }
        }
        root[i] = r >= 0 ? m[r].key : 0;
        flags[i] = r >= 0 ? (uint8_t)(NP_GROUP_BOSS | (!strcmp(m[r].name, NPB_MANAGER) ? NP_GROUP_MANAGER : 0)) : 0;
    }
    for (int i = 0; i < n; i++) m[i].root = root[i], m[i].flags = flags[i];
}

#endif
