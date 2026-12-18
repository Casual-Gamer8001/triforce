/* SPDX-License-Identifier: GPL-3.0-or-later
   ((Triforce) NetPlay, the enemies) A map's placed enemies shared by the players in it (the same scene and variant:
   netplay_proto.h np_place), as Squadala's co-op mod shares them: each has one owner, the server's choice, whose game runs it
   and samples it; every other game in the map shows a copy (its brain held, posed and played as its owner's samples say, its
   life following the owner's through the game's own damage step), sends the hits it takes to the owner, and dies when the
   owner's dies. The rules are host/netplay_mobs_sync.c's (no game memory there); here the game is read and written, on the
   game's thread from the frame's head (host/netplay_puppet.c hos_netplay_frame), never in the pause menu (copies are kept
   held there), and no place, play, hit or delete while an event plays. With a server that names no owner (an older one)
   nothing changes: every game keeps its own enemies.

   Ported from Squadala's co-op mod (github.com/daurosk/oot-remake-multiplayer, lichii/hook/coop_objects.cpp: the walk,
   the Mover's poses, plays, removes and holds, NewHits and ReadHitRecord; coop_hit_replay.h: the Replayer's write, its
   kHitTemplate as it is, Distinguish, AttackerHandle; coop_hit_taken.h: the fingerprint; docs/objects.md, docs/puppet.md;
   GPL-3.0-or-later), its addresses main + 0x80020000 here:
   - the actor list: [[0x84eb1888] + 0x118] + 0x670 its head ({next, prev}, its count at +0x10); each node {next, prev, owner
     +0x10}, an actor's own at actor + 0x538 (other objects share the list: passed over). Other threads change it while it is
     read: a walk whose length is not the head's count is dropped, and an enemy is off the walk after two walks miss it.
   - an actor: its vtable [a] 0x84b45e18 (every actor's); its name (char *) at +0x260; its state at +0x2c (4 present, 6 asleep:
     some 25 m or more from Link, 7 to 11 going); its place +0x31c and rotation's rows +0x328 (48 bytes), moved by the game's
     own setter 0x804e6580 (its vtable slot 0x218: (actor, 0); it marks bit 23 of +0x4a8 and hands the place to the physics; a
     plain write is undone within a frame); its placement's hash at [+0x3d8] + 0x88 (the map's Banc instance, the same in
     every game; ~0 one the game made itself, not shared), its key, but a twin's (the same enemy placed twice or more at the
     same spot, one made at a time by the map's own logic: host/netplay_mob_twins.h) is its group's, so two games that made
     different twins of one enemy share it; components [+0x270]: its BSA +0xb0 (the brain skip bit 0 of its
     u16 +0xc4: nx2/oot_enemies.py's hold, host/netplay_mobs_hooks.c), its Life +0x2b8 (life [+0x1c10] + 8, s32, its most
     [+0x1c18] + 8; the hit record it is to take at +0x240, 38 words: its present word +0x24c, its attack header at +0x1f8, the
     amount at +0x224; the copy its step keeps of the record it took last at +0x1b20, 34 words), its AS +0x40 (the controller
     [[+0x18] + 0x18], its slots' count +0x18 and array +0x20 (0x48 each, the slot first): slot 0's command (char *) +0x10, its
     rate +0xd4, its playing frame +0x10c (its timer since played: a place in the animation only near its start). A command is
     played with 0x802222a0(request: +0 the actor, +8 its name, +0x10 the slot, +0x14 the rate, +0x18 and +0x1c -1), a frame
     set with 0x837d5d70(controller, slot, s0 the frame); an actor deleted with 0x800c6490(actor, 0).
   - an enemy: Enemy_..., with a placement hash and a life; not a boss nor a boss's part (Enemy_DungeonBoss_, Enemy_MiddleBoss_,
     Enemy_DeadHand and its hands, Twinrova's battle manager, Phantom Ganon's riders, Big Octo's bubbles: their fights come
     later), not the picture book's (_Dictionary), not one the game rolls (Enemy_Stalchild, Enemy_Stalchild_Big, Enemy_Poe: host/netplay_spawns.c
     makes those in every game, as free copies),
     and each game's own, as Squadala keeps them (lichii/hook/coop_objects_sync.cpp IsOwnPuzzle, IsHatchingEgg, SplitsAtZero,
     PartRules): the order puzzles and shops (Enemy_Scrub_Deku_Brothers, Enemy_Scrub_ForestStage, Enemy_Scrub_Business: their
     order and sales are counted by each game's own hits and talks), Gohma's eggs and larvae, the Floormasters (life 0 splits
     them: no death), and the enemies with parts or a brood of their own (an _Attention part, the Anubis' field, the Guay
     flock, the Peahat's larvae, the Big Leever): groups come later.
   - a boss (HOS_NETPLAY_BOSSES=1, host/netplay_bosses.h npb_kind): a boss and the parts its game makes as it loads are enemies
     too, with no life as well (followed by their poses alone); a part with no placement hash is keyed by npb_spawn_key, its
     name and its order among that name's parts in the map, those first met in one walk taken by name, then x, then z
     (Squadala's fresh, coop_objects_sync.cpp 3109-3112, 3319). A boss's minions (Gohma's eggs and larvae, King Dodongo's
     babies, Big Octo's bubbles, Meg's decoys) and Dead Hand's hands (no part of him, row 232) stay each game's own.
   - a hit replayed (another player's on our enemy, or the owner's life on our copy): the template hit with the hitter's kind
     and strength, its attacker (by the game's own handle, actor +0x1b0 and its id +0x18) our Link for a killing hit (the
     game's death runs as for its own kills: one naming no one was refused eight times running in the lab, 12-07), else the
     hitter's puppet when known (host/netplay_puppet.c), else none: never our Link, whose hit this game would then take it for
     (sent back to the owner as ours: the lab, 12-07; Squadala's replay-handle-0122); at the enemy a metre above its feet,
     from the hitter's place (its puppet's, else our Link's); header, amount and record written in that order, its present
     word last; made to differ from the copy the step keeps (one ulp of the attacker place's z), so its take is told from this
     game's own hits: the step sets its kind and +0x2b8 to +0x2d0 again as it takes it, so its two places tell it.
   The walk 4 times a second by the clock (who is here, HERE), the enemies we own or copy read 20 times a second (samples, our
   hits), the rules' step 20 times a second; the copies placed, played and held each frame (they are transforms). The frame's
   head fires twice in some frames (main+0x6e6dd8 besides main+0x6e70f8): once a frame here.

   HOS_NETPLAY_MOBS=0 keeps them each game's own (shared unless so). HOS_NETPLAY_MOB_HOLD: 0 (as set) no hold, as Squadala has it (theirs is off
   and unproven too); 1 holds a copy's brain with the brain skip bit, 2 clears that bit instead. In the lab (12-07) the hook
   ran for other BSA components (some 300 a second in the Deku Tree and the villages, none in Death Mountain Trail or Hyrule
   Field), never once for a copy's, with 1 or 2 alike: the copies are kept by their pose each frame and the owner's animation
   put back over their own (that they drifted 0 to 7 mm a frame, and a few plays a 10 s were put back, the probe says).
   HOS_NETPLAY_MOB_PROBE=1 logs the map's enemies as they are read (seen, changed, gone), in a lobby or not, and with sharing
   every change of owner and a count every 10 s (samples, hits, replays, deletes, the hold's hook and the copies' drift).
   HOS_NETPLAY_BOSSES=0 leaves out the bosses (shared unless so): it shares the bosses and their parts too (above; host/netplay_mobs_sync.c's rules for
   them, GROUP sent with HERE): every game in the map needs it on, and a part keyed by its order is the same one only where
   the games made it alike.
   A killing replay its game refuses (a Deku Baba still in the ground, its Life step not running while no Link is near:
   Squadala's lane NEXT5b) leaves the copy to the delete 3 s on, with no death of its own.
   A boss's or a part's copy (the bosses on) is held by its own Life step: each frame its Life component ([+0x270] + 0x2b8)
   goes to host/netplay_mobs_hooks.c's table (npm_lives: held, or let die once its owner's died), the hooks S, P and R of
   nx2/oot_enemies.py read it, and each step what S cut off a hit of ours goes to the rules as ours (npm_life_cut). A copy's
   own stun, read on its slot 0 before the owner's animation is put back each frame, is left on it and said to its owner
   (npm_own_anim).
   A dungeon's sets (Amber, 12-11): each player's own set of a dungeon's enemies, synced to everyone (below).
   Not yet: see host/netplay_mobs_sync.c (made enemies outside a dungeon's sets, the rolled Stalchild, packs, the bosses' minions, verbs, cutscenes and
   heart, drops, shots, the kill gate, difficulty, the brain path, a hit given through the Life step when its replay is
   refused). */
#include "hos.h"
#include "netplay_proto.h"
#include "oot_targets.h"
#include "netplay_mobs_sync.h"
#include "netplay_mob_twins.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int oot_paused(void);              /* host/radial_menu_game.c */
uint64_t oot_link_actor(void);     /* host/vr_game.c */
int hos_netplay_save_session(void);   /* host/netplay.c */
int hos_netplay_objs_self(void);
int hos_oot_discord_map(char *out, size_t cap);   /* host/hos_main.c: the map Link is in */
int hos_netplay_objs_here(int session, uint32_t scene, unsigned variant, uint8_t status, const NpObj *e, size_t n);
int hos_netplay_objs_group(int session, uint32_t scene, unsigned variant, const NpObjGroup *e, size_t n);
int hos_netplay_objs_out(int session, unsigned kind, uint32_t scene, unsigned variant, const void *entries, size_t n);
size_t hos_netplay_objs_in(int session, uint32_t scene, unsigned variant, uint8_t *sender, unsigned *kind, void *entries, size_t cap);
unsigned hos_netplay_objs_lost(void);
uint64_t hos_netplay_puppet_actor(int id);   /* host/netplay_puppet.c */
void hos_netplay_mobs_hold_set(const uint64_t *components, size_t n, uint32_t and_mask, uint32_t or_mask);   /* host/netplay_mobs_hooks.c */
uint32_t hos_netplay_mobs_held_calls(void);
uint32_t hos_netplay_mobs_held_seen(void);
uint32_t hos_netplay_mobs_hold_any(uint64_t *last, size_t cap);
void hos_netplay_mobs_watch(int on);
size_t hos_netplay_mobs_deletes(uint64_t *out, size_t cap);
void hos_netplay_mobs_life_set(const uint64_t *lives, const uint8_t *die, size_t n);
int32_t hos_netplay_mobs_life_cut(uint64_t life);
void hos_netplay_mobs_life_forget(void);
void hos_netplay_mobs_life_counts(uint32_t out[7]);

#define MANAGER_AT 0x84eb1888ULL
#define LISTS 0x118
#define LIST_HEAD 0x670
#define LIST_COUNT 0x10
#define NODE_OWNER 0x10
#define ACTOR_NODE 0x538
#define WALK_MOST 8192
#define ACTOR_VTABLE 0x84b45e18ULL   /* (main+0x4b25e18) */
#define SET_MATRIX_FN 0x804e6580ULL  /* (main+0x4c6580) */
#define PLAY_FN 0x802222a0ULL
#define SET_FRAME_FN 0x837d5d70ULL
#define DELETE_FN 0x800c6490ULL
#define FRAME_RARE_RETURN 0x80706ddcULL   /* (the frame head's second caller's return, main+0x6e6ddc) */
#define FLAGS 0x4a8
#define WARP_BIT (1u << 23)
#define LIFE_HEADER 0x1f8
#define LIFE_AMOUNT 0x224
#define LIFE_RECORD 0x240
#define LIFE_TAKEN 0x1b20
#define SCAN_NS 250000000LL   /* (the walk, 4 times a second) */
#define STEP_NS 50000000LL    /* (the reads and the rules' step, 20 times a second) */
#define CELL 0x40             /* (an animation name's cell: written once and kept, as a slot may keep the pointer) */
#define CELLS 1024
#define B_PLAY 0x0            /* (the block: the play request, then the cells) */
#define B_CELLS 0x40
#define B_SIZE (B_CELLS + CELL * CELLS)
#define PLAYS_A_FRAME 32
#define PROBE_MOST 512
/* (a dungeon's sets: the game's create, as the puppets', the shots' and the spawns' copies are made) */
#define CREATE_FN 0x80392a70ULL
#define TAKE_FN 0x8038fbd0ULL
#define DROP_FN 0x8038fde0ULL
#define DEFAULT_STRING_AT 0x84c9dad0ULL
#define SET_BLOCK 0x200
#define SET_ASK_NS 10000000000LL     /* (a create with no answer this long: failed) */
#define SET_COMING_NS 1000000000LL   /* (a copy the create gave not present yet: a second at most) */
#define SET_FAILS_OFF 3              /* (a placement whose copy's create failed this many times: not asked again in this map) */
enum { SB_ARG = 0x0, SB_NAME = 0x100, SB_HANDLE = 0x110, SB_TEXT = 0x120, SB_TEXT_CAP = 0x40 };

/* the Kokiri Sword hit a ReDead took (Squadala's live dump, 2026-11-09: coop_hit_replay.h kHitTemplate), the Life's
   +0x240..+0x2d8: attacker handle +0x240, its id +0x248, present +0x24c, attack kind +0x250, the hit's place +0x27c, the
   attacker's place +0x2a0, the attack's id again +0x2c4, its strength +0x2d0 */
static const uint32_t hit_template[NPM_RECORD] = {
    0x472d7288, 0x00000021, 0x000000b9, 0x00000001,
    0x00060001, 0x40040000, 0x00000014, 0x00000000,
    0x00220000, 0x00001000, 0x0000000a, 0x00000000,
    0x00000200, 0x00000000, 0x00000000, 0xc21085f6,
    0x42c63e88, 0x40501269, 0x3e76ed80, 0xb3c00000,
    0xbf787210, 0x40588db0, 0xc1129418, 0xc0cb90a0,
    0xc210600c, 0x42c45791, 0x409352f5, 0xbdcc4eb0,
    0x3ecc555c, 0xc0d481b8, 0x000343ff, 0x00040000,
    0x00000004, 0x000000be, 0x00000002, 0x03000000,
    0x03010102, 0x00030000,
};
enum { REC_HANDLE_ID = 2, REC_PRESENT = 3, REC_KIND = 4, REC_PLACE = 15, REC_FROM = 24, REC_ID_AGAIN = 33, REC_STRENGTH = 36,
       TAKEN_WORDS = NPM_RECORD - REC_KIND };
_Static_assert(TAKEN_WORDS == NPM_TAKEN, "the step's copy: the record's +0x250 to its end");

static NpmSync sync;
static NpmOut out;
static NpmFrame shown;
static uint64_t block;
static char cells[CELLS][CELL];
static int n_cells, cells_full_said;
static int bosses;   /* (HOS_NETPLAY_BOSSES=1: the bosses and their parts shared too; read once with the others) */

/* the parts of ours with no placement hash (HOS_NETPLAY_BOSSES=1), keyed by npb_spawn_key: by actor and name while the walk
   meets them; each name's next order in this map */
typedef struct {
    uint64_t actor, key;
    char name[NPM_NAME];
    int seen, missed;
} Made;
typedef struct {
    uint64_t actor;
    char name[NPM_NAME];
    float x, z;
} Fresh;
static Made made[NPB_MOST];
static int n_made;
static struct {
    char name[NPM_NAME];
    unsigned next;
} made_order[NPB_MOST];
static int n_made_order;

static int ok(uint64_t a, uint64_t n) { return a >= 0x10000 && hos_guest_range(a, n); }
static uint64_t ld64(uint64_t a) { return ok(a, 8) ? *(const uint64_t *)GP(a) : 0; }
static uint32_t ld32(uint64_t a) { return ok(a, 4) ? *(const uint32_t *)GP(a) : 0; }
static uint8_t ld8(uint64_t a) { return ok(a, 1) ? *(const uint8_t *)GP(a) : 0; }
static float ldf(uint64_t a) {
    float f = 0.0f;
    if (ok(a, 4)) memcpy(&f, GP(a), 4);
    return f;
}

/* a game function called with x0 and x1 (and s0 when with_s0), from a frame of its own below ours */
static void call_at(Ctx *c, uint64_t fn, uint64_t x0, uint64_t x1, int with_s0, float s0) {
    const A64Fn f = a64_lookup(fn);
    if (!f) return;
    const Ctx saved = *c;
    const uint64_t sp = (c->x[31] - 0x200) & ~15ULL;
    for (int i = 0; i < 4; i++) recomp_store64_sp(c, sp + 8 * (uint64_t)i, 0);
    c->x[31] = sp;
    c->x[0] = x0, c->x[1] = x1, c->x[2] = c->x[3] = c->x[4] = c->x[5] = c->x[6] = c->x[7] = 0;
    if (with_s0) {
        uint32_t bits;
        memcpy(&bits, &s0, 4);
        c->vreg[0][0] = bits, c->vreg[0][1] = 0;
    }
    f(c);
    *c = saved;
}
static void call(Ctx *c, uint64_t fn, uint64_t x0, uint64_t x1) { call_at(c, fn, x0, x1, 0, 0.0f); }

/* the game's actor list's actors into out (at most cap; *n of them) (1); 0 a walk that met the list changing */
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

static void name_of(uint64_t actor, char *out_name, size_t cap) {   /* (its name, +0x260) */
    const uint64_t p = ld64(actor + 0x260);
    size_t i = 0;
    for (; p && i + 1 < cap && ok(p + i, 1) && ld8(p + i); i++) out_name[i] = (char)ld8(p + i);
    out_name[i] = 0;
}
/* an enemy's name into out (1); 0 not an enemy shared (no name, another kind of actor, a boss or its part unless
   HOS_NETPLAY_BOSSES=1 (npb_kind: its minions and Dead Hand's hands still not), one the game rolls, each game's own) */
static int enemy(uint64_t actor, char *out_name, size_t cap) {
    static const char *const starts[] = {   /* (by their names' start: a boss, its parts, each game's own) */
        "Enemy_DungeonBoss_", "Enemy_MiddleBoss_", "Enemy_DeadHand", "Enemy_KotakeKoumeBattleManager", "Enemy_PhantomGanonHorse",
        "Enemy_GhostPicturePerformer_", "Enemy_Shabom_BigOctoChild", "Enemy_Scrub_Deku_Brothers", "Enemy_Scrub_ForestStage",
        "Enemy_Scrub_Business", "Enemy_Gohma_", "Enemy_Floormaster", "Enemy_Anubis_MagicField", "Enemy_FlockGuayManager",
        "Enemy_Guay_Flock", "Enemy_Peahat_Larva", "Enemy_Leever_Big"};
    static const char *const not_shared[] = {"Enemy_Stalchild", "Enemy_Stalchild_Big", "Enemy_Poe"};   /* (rolled) */
    name_of(actor, out_name, cap);
    if (strncmp(out_name, "Enemy_", 6) || strstr(out_name, "_Dictionary")) return 0;
    if (bosses && npb_kind(out_name) != NPB_NONE) return 1;   /* (a boss, or a part its game made as it loaded: HOS_NETPLAY_BOSSES=1) */
    if (strstr(out_name, "_Attention")) return 0;
    for (size_t k = 0; k < sizeof starts / sizeof *starts; k++)
        if (!strncmp(out_name, starts[k], strlen(starts[k]))) return 0;
    for (size_t k = 0; k < sizeof not_shared / sizeof *not_shared; k++)
        if (!strcmp(out_name, not_shared[k])) return 0;
    return 1;
}
/* (a twin placement's hash to its group's key, the group's smallest hash: host/netplay_mob_twins.h, ascending; else itself) */
static uint64_t twin_key(uint64_t h) {
    size_t lo = 0, hi = sizeof mob_twins / sizeof *mob_twins;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (mob_twins[mid].hash == h) return mob_twins[mid].key;
        if (mob_twins[mid].hash < h) lo = mid + 1;
        else hi = mid;
    }
    return h;
}
static uint64_t hash_of(uint64_t actor) {
    const uint64_t p = ld64(actor + 0x3d8), h = p ? ld64(p + 0x88) : 0;
    return h && h != ~0ULL ? twin_key(h) : h;
}
/* (12-11, Amber: a late joiner's enemies killed before it came go quietly, "u werent there for the drop", and the locked rooms
   stay cleared: an enemy a room's Obj_EnemyCounter counts (its shutters open once they are dead) is still killed, the death
   replayed, so the counter counts it. By its placement hash, raw: the table is the Banc files' own) */
#include "netplay_mob_counted.h"
static int counted(uint64_t actor) {
    const uint64_t p = ld64(actor + 0x3d8), h = p ? ld64(p + 0x88) : 0;
    size_t lo = 0, hi = sizeof mob_counted / sizeof *mob_counted;
    while (h && lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (mob_counted[mid] == h) return 1;
        if (mob_counted[mid] < h) lo = mid + 1;
        else hi = mid;
    }
    return 0;
}
static uint64_t component(uint64_t actor, uint64_t at) {
    const uint64_t comps = ld64(actor + 0x270);
    return comps ? ld64(comps + at) : 0;
}
static uint64_t life_value(uint64_t actor, uint64_t at) {   /* (at 0x1c10 its life's, 0x1c18 its most's: the s32's place, 0 none) */
    const uint64_t life = component(actor, 0x2b8), v = life ? ld64(life + at) : 0;
    return v && ok(v + 8, 4) ? v + 8 : 0;
}
/* (Squadala's Alive: present, its own node on the list, an actor's vtable; asleep too when the caller says so) */
static int alive(uint64_t a, int asleep) {
    const uint32_t st = ld32(a + 0x2c);
    return a && (st == 4 || (asleep && st == 6)) && ld64(a + ACTOR_NODE + NODE_OWNER) == a && ld64(a) == ACTOR_VTABLE;
}
/* (a part of ours keyed by its order (HOS_NETPLAY_BOSSES=1): that actor, still under that name) */
static int made_is(uint64_t a, uint64_t key) {
    for (int i = 0; i < n_made; i++) {
        if (made[i].actor != a || made[i].key != key) continue;
        char name[NPM_NAME];
        name_of(a, name, sizeof name);
        return !strcmp(name, made[i].name);
    }
    return 0;
}

/* ---- a dungeon's sets (Amber, 12-11) ----
   In a dungeon's map each player has a set of its enemies of their own, synced to everyone: ours (each enemy the map places
   there but those below) on the network as made ones (kind 1) of ours, which the server lets us own for good; another's shown
   by a copy of ours, made with the game's create under the name our own of that placement has, at its maker's place, then
   held, posed and played as any copy. A set leaves the map with its maker (the server's REMOVE gone: our copies deleted). Not
   in a set (shared as before, one for everyone): a boss and its parts, an enemy a locked room counts (it stays cleared), and
   those that never leave their spot or are a collectible or a puzzle's (never_set) */
static int in_dungeon;   /* (this map a dungeon's, read at a new map) */
static int dungeon_map(void) {
    static const char *const dungeons[] = {"InsideTheDekuTree", "DodongoCavern", "InsideJabuJabuBelly", "ForestTemple", "FireTemple",
                                           "WaterTemple", "ShadowTemple", "SpiritTemple", "BottomOfTheWell", "IceCavern",
                                           "GerudoTrainingGround", "GanonCastle", "InsideGanonCastle"};
    char map[96] = "";
    if (!hos_oot_discord_map(map, sizeof map)) return 0;
    for (size_t k = 0; k < sizeof dungeons / sizeof *dungeons; k++)
        if (!strncmp(map, dungeons[k], strlen(dungeons[k]))) return 1;
    return 0;
}
/* (Amber: never a Beamos, which stands still; nor what never leaves its spot (a Deku Baba's root, a hanging or a wall's
   Skulltula, a fixed Freezard, Jabu-Jabu's tentacles, the traps that are enemies), a Gold Skulltula (its token is the save's,
   once), the Forest Temple's Poe sisters and their paintings (a puzzle's)) */
static int never_set(const char *name) {
    static const char *const starts[] = {"Enemy_Beamos", "Enemy_Dekubaba", "Enemy_Skulltula", "Enemy_Skullwalltula", "Enemy_Freezard_Fixed",
                                         "Enemy_Tentacle_", "Enemy_CrazyFloorTile", "Enemy_TrickyDoor", "Enemy_FlyingPot_", "Enemy_Spike",
                                         "Enemy_Poe_Beth", "Enemy_Poe_Joelle", "Enemy_Poe_Amy", "Enemy_Poe_Meg", "Enemy_GhostPicturePerformer_"};
    for (size_t k = 0; k < sizeof starts / sizeof *starts; k++)
        if (!strncmp(name, starts[k], strlen(starts[k]))) return 1;
    return 0;
}
static int in_set(const char *name, uint64_t actor, int boss) { return in_dungeon && !boss && !counted(actor) && !never_set(name); }
/* (each placement's enemy name in this map, as our walk met it, and when it last met it: another's set enemy's copy is made
   under that name, while our own of it is on our walk (its room loaded for us)) */
static struct {
    uint64_t placed;
    char name[NPM_NAME];
    int64_t seen_at;
} names[NPM_MOST];
static int n_names;
static void name_seen(uint64_t placed, const char *name, int64_t now) {
    for (int i = 0; i < n_names; i++)
        if (names[i].placed == placed) {
            names[i].seen_at = now;
            return;
        }
    if (n_names < NPM_MOST) names[n_names].placed = placed, snprintf(names[n_names].name, NPM_NAME, "%s", name), names[n_names].seen_at = now, n_names++;
}
static const char *name_for(uint64_t placed) {
    for (int i = 0; i < n_names; i++)
        if (names[i].placed == placed) return names[i].name;
    return NULL;
}
static int placed_here(uint64_t placed, int64_t now, int64_t within) {   /* (our own of that placement on our walk lately) */
    for (int i = 0; i < n_names; i++)
        if (names[i].placed == placed) return now - names[i].seen_at <= within;
    return 0;
}
#define SET_ROOM_NS 5000000000LL   /* (our own of a placement off our walk this long: our copy of another's of it taken away) */
/* (our copies of the others' set enemies: asked of the create, then live under that key while their actor is that one) */
enum { SC_FREE, SC_ASKED, SC_LIVE };
typedef struct {
    int phase, present, dying;
    uint64_t key, placed, actor;
    uint32_t actor_id;
    uint8_t maker;
    char name[NPM_NAME];
    int64_t asked_at, made_at;
} SetCopy;
static SetCopy set_copies[NPM_SET_COPIES];
static uint64_t set_blocks;
static struct {
    uint64_t key;
    int fails;
} set_fails[NPM_SET_COPIES];
static int n_set_fails;
static unsigned set_made, set_failed;
static int set_copy_is(uint64_t a, uint64_t key) {
    for (int i = 0; a && i < NPM_SET_COPIES; i++)
        if (set_copies[i].phase == SC_LIVE && set_copies[i].actor == a && set_copies[i].key == key &&
            (!set_copies[i].present || ld32(a + 0x458) == set_copies[i].actor_id))
            return 1;
    return 0;
}
static void set_copy_drop(uint64_t a) {
    for (int i = 0; a && i < NPM_SET_COPIES; i++)
        if (set_copies[i].phase == SC_LIVE && set_copies[i].actor == a) set_copies[i].phase = SC_FREE;
}
/* (one of our copies of the others' sets, or one the create just gave for one and not yet taken) */
static int set_copy_actor(uint64_t a) {
    for (int i = 0; a && i < NPM_SET_COPIES; i++) {
        const SetCopy *k = &set_copies[i];
        if (k->phase == SC_LIVE && k->actor == a) return 1;
        if (k->phase == SC_ASKED && set_blocks) {
            const uint64_t req = ld64(set_blocks + SET_BLOCK * (uint64_t)i + SB_HANDLE);
            if (req && (ld32(req) & 0xffff) == 3 && ld64(req + 8) == a) return 1;
        }
    }
    return 0;
}

/* ---- (12-11, Amber: "making the larva duplicate a set per player and syncing all of them") a boss's hatchlings as each
   player's set (host/netplay_bosses.h npb_set_minion): ours are the ones our game's boss made (its eggs hatched: a copy of the
   boss lays its own on its owner's verbs), each keyed by our own count (npb_minion_key) and listed as a dungeon set's enemy of
   ours; the others' are made here as copies, as a set's are, by the name their key holds ---- */
int hos_netplay_hatch_out(int session, uint32_t scene, unsigned variant, const NpHatch *e);   /* host/netplay.c */
size_t hos_netplay_hatch_in(int session, uint32_t scene, uint8_t *sender, NpHatch *out, size_t cap);
#define MINIONS_MOST 32
typedef struct {
    uint64_t actor, placed;
    uint32_t actor_id;
    int seen, from_hatch;   /* (from_hatch: made here on another's hatch, never said) */
} Minion;
static Minion minions[MINIONS_MOST];
static int n_minions;
static uint64_t minion_count;   /* (ours keyed: from the clock at a new map, so no key of ours is given twice) */
static unsigned minions_ours;
/* (the ones of ours made on another's hatch (NP_EV_MINION_HATCH): asked of the game's create, then live a moment, till the walk took them) */
#define HATCH_MAKES 8
#define HATCH_LIVE_NS 2000000000LL
enum { HM_FREE, HM_ASKED, HM_LIVE };
static struct {
    int phase;
    uint64_t actor;
    int64_t at;
} hatch_makes[HATCH_MAKES];
static uint64_t hatch_blocks;
static unsigned hatch_said, hatch_heard, hatch_made, hatch_failed, hatch_far;
static int hatch_made_is(uint64_t a) {
    for (int i = 0; a && i < HATCH_MAKES; i++) {
        if (hatch_makes[i].phase == HM_LIVE && hatch_makes[i].actor == a) return 1;
        if (hatch_makes[i].phase == HM_ASKED && hatch_blocks) {
            const uint64_t req = ld64(hatch_blocks + SET_BLOCK * (uint64_t)i + SB_HANDLE);
            if (req && (ld32(req) & 0xffff) == 3 && ld64(req + 8) == a) return 1;
        }
    }
    return 0;
}
static uint64_t minion_ours(uint64_t a, int k, int *fresh, int *from_hatch) {   /* (its key, a new one given at first; 0 no room) */
    const uint32_t id = ld32(a + 0x458);
    *fresh = 0;
    for (int i = 0; i < n_minions; i++)
        if (minions[i].actor == a && minions[i].actor_id == id) return *from_hatch = minions[i].from_hatch, minions[i].seen = 1, minions[i].placed;
    if (n_minions == MINIONS_MOST) return 0;
    Minion *m = &minions[n_minions++];
    m->actor = a, m->actor_id = id, m->seen = 1, m->placed = npb_minion_key(k, ++minion_count), minions_ours++;
    *fresh = 1, *from_hatch = m->from_hatch = hatch_made_is(a);
    return m->placed;
}
/* (a boss of that minion's ours: the first root of its rule, a boss we run) */
static int minion_boss_ours(const char *name) {
    const NpbRule *rule = npb_root_rule(name);
    for (int i = 0; rule && i < sync.n; i++)
        if (sync.o[i].boss == NPB_ROOT && sync.o[i].role == NPM_OWNER && !strcmp(sync.o[i].name, rule->roots[0])) return 1;
    return 0;
}
static void minions_walked(void) {   /* (off the walk: forgotten) */
    for (int i = 0; i < n_minions;) {
        if (!minions[i].seen) {
            minions[i] = minions[--n_minions];
            continue;
        }
        minions[i++].seen = 0;
    }
}
static int minion_is(uint64_t a, uint64_t key) {
    for (int i = 0; i < n_minions; i++)
        if (minions[i].actor == a && npm_set_key(minions[i].placed, sync.self) == key) return ld32(a + 0x458) == minions[i].actor_id;
    return 0;
}

/* (still that enemy: alive and its placement's (or, with no placement, the part of ours its key was given, or our copy of
   another's set enemy; ours in a dungeon's set under our key): an address the walk saw may be another actor's by now) */
static int is_enemy(uint64_t a, uint64_t key, int asleep) {
    if (!alive(a, asleep)) return 0;
    const uint64_t h = hash_of(a);
    return h == key || (in_dungeon && h && h != ~0ULL && npm_set_key(h, sync.self) == key) || set_copy_is(a, key) ||
           (n_made && (!h || h == ~0ULL) && made_is(a, key)) || (n_minions && (!h || h == ~0ULL) && minion_is(a, key));
}
static uint64_t as_ctl(uint64_t actor) {
    const uint64_t as = component(actor, 0x40), inner = as ? ld64(as + 0x18) : 0, ctl = inner ? ld64(inner + 0x18) : 0;
    return ctl && (int32_t)ld32(ctl + 0x18) >= 1 ? ctl : 0;
}
static uint64_t slot0(uint64_t ctl) {
    const uint64_t arr = ld64(ctl + 0x20);
    return arr ? ld64(arr) : 0;
}
static void slot_name(uint64_t slot, char *name, size_t cap) {
    const uint64_t p = ld64(slot + 0x10);
    size_t i = 0;
    for (; p && i + 1 < cap && ok(p + i, 1) && ld8(p + i); i++) name[i] = (char)ld8(p + i);
    name[i] = 0;
}

/* (FNV-1a over the words, their bytes little-endian: coop_hit_taken.h Fingerprint, one number a record's content) */
static uint64_t fingerprint(const uint32_t *w) {
    uint64_t h = 0xcbf29ce484222325ULL;
    for (int i = 0; i < TAKEN_WORDS; i++)
        for (int b = 0; b < 4; b++) h = (h ^ ((w[i] >> (8 * b)) & 0xffu)) * 0x100000001b3ULL;
    return h;
}

/* what is read of an enemy (has_life 0: no Life to read, not followed unless a boss's: HOS_NETPLAY_BOSSES=1) */
static void read_enemy(uint64_t a, NpmRead *r) {
    memset(r, 0, sizeof *r);
    if (ok(a + 0x31c, 48)) memcpy(r->pos, GP(a + 0x31c), 12), memcpy(r->rows, GP(a + 0x328), 36);
    r->state = ld32(a + 0x2c) & 0xffff;
    const uint64_t life = component(a, 0x2b8), lv = life_value(a, 0x1c10), mv = life_value(a, 0x1c18);
    if (lv) r->has_life = 1, r->life = (int32_t)ld32(lv), r->most = mv ? (int32_t)ld32(mv) : 0;
    if (life && ok(life + LIFE_TAKEN, 4 * TAKEN_WORDS) && ok(life + LIFE_RECORD, 4 * NPM_RECORD)) {
        /* (the copy its step keeps, its life, the copy again: a step that landed between, its life read after it) */
        uint32_t first[TAKEN_WORDS], again[TAKEN_WORDS];
        memcpy(first, GP(life + LIFE_TAKEN), sizeof first);
        if (lv) r->life = (int32_t)ld32(lv);
        memcpy(again, GP(life + LIFE_TAKEN), sizeof again);
        if (memcmp(first, again, sizeof first) && lv) r->life = (int32_t)ld32(lv);
        r->has_print = 1, r->print = fingerprint(again);
        r->has_taken = 1, memcpy(r->taken, again, sizeof r->taken);
        memcpy(r->record, GP(life + LIFE_RECORD), sizeof r->record);
        r->record[0] = r->record[1] = r->record[REC_PRESENT] = 0;   /* (the attacker and present are this game's own) */
    }
    const uint64_t ctl = as_ctl(a), slot = ctl ? slot0(ctl) : 0;
    if (slot) slot_name(slot, r->anim, sizeof r->anim), r->frame = ldf(slot + 0x10c), r->rate = ldf(slot + 0xd4);
    r->counted = counted(a);
}

/* ---- the game written ---- */

static uint64_t cell(const char *name) {   /* (the fixed cell holding name, written once; 0 no room) */
    if (!block && !(block = hos_region_alloc(B_SIZE, 0x1000))) return 0;
    for (int i = 0; i < n_cells; i++)
        if (!strcmp(cells[i], name)) return block + B_CELLS + CELL * (uint64_t)i;
    const size_t n = strlen(name);
    if (n_cells == CELLS || n >= CELL) {
        if (!cells_full_said++) hos_log("netplay: enemies: no room for another animation's name (%d kept)", n_cells);
        return 0;
    }
    const uint64_t at = block + B_CELLS + CELL * (uint64_t)n_cells;
    memset(GP(at), 0, CELL), memcpy(GP(at), name, n);
    snprintf(cells[n_cells++], CELL, "%s", name);
    return at;
}

static void put_pose(Ctx *c, const NpmShow *w) {
    float m[12];
    memcpy(m, w->pos, 12), memcpy(m + 3, w->rows, 36);
    memcpy(GP(w->actor + 0x31c), m, sizeof m);
    call(c, SET_MATRIX_FN, w->actor, 0);
}

/* the owner's slot 0 put on a copy when it shows another, started at the owner's frame near its start; the copy's own slot 0 told
   to the rules each frame first (npm_own_anim: a stun it began on its own, said to its owner; a boss's shown a moment) */
static int boss_verbs_take(uint64_t key);   /* (below: a boss copy taking its owner's verbs) */
static void boss_intro_seen(uint64_t key);  /* (below: a boss copy's own intro plays in our event) */
static int verbs_probe;                     /* (HOS_NETPLAY_MOB_PROBE=1: the bosses' verbs logged) */
static int put_play(Ctx *c, const NpmShow *w, int64_t now) {
    const uint64_t ctl = as_ctl(w->actor), slot = ctl ? slot0(ctl) : 0;
    char now_name[NPM_NAME];
    if (!slot) return 0;
    slot_name(slot, now_name, sizeof now_name);
    if (npm_own_anim(&sync, w->key, now_name, now) || !w->anim[0]) return 0;   /* (its own stun, or no animation of its owner's) */
    if (boss_verbs_take(w->key)) {   /* (a boss copy taking its owner's verbs: its own actions play the moves) */
        static uint64_t said_key;
        static char said_anim[NPM_NAME];
        if (verbs_probe && (said_key != w->key || strcmp(said_anim, now_name))) {   /* (the probe's: its own next to its owner's) */
            said_key = w->key, snprintf(said_anim, sizeof said_anim, "%s", now_name);
            hos_log("netplay: bosses: %016llx, our copy's own '%s' (its owner's '%s')", (unsigned long long)w->key, now_name, w->anim);
        }
        return 0;
    }
    if (!strcmp(now_name, w->anim)) return 0;   /* (it plays it already) */
    const uint64_t text = cell(w->anim), req = block + B_PLAY;
    if (!text) return 0;
    const float minus1 = -1.0f;
    const int32_t index = 0;
    memset(GP(req), 0, 0x30);
    memcpy(GP(req + 0x0), &w->actor, 8), memcpy(GP(req + 0x8), &text, 8), memcpy(GP(req + 0x10), &index, 4);
    memcpy(GP(req + 0x14), &w->rate, 4), memcpy(GP(req + 0x18), &minus1, 4), memcpy(GP(req + 0x1c), &minus1, 4);
    call(c, PLAY_FN, req, 0);
    if (w->frame > NPM_FRAME_SLACK && w->frame <= NPM_START_WINDOW) call_at(c, SET_FRAME_FN, ctl, 0, 1, w->frame);
    return 1;
}

/* (12-17, boss-x) a boss copy that waits for its fight while its owner's waits too (Sleep, Pre_Battle_...: both hang in the same
   place): left to its own AI, neither placed nor played, so it turns to our own Link, and our Link looking up at it wakes it here
   (its own intro begun while its owner's waits is said as a stun: the server hands it to us). Held to its owner's facing, it
   looked at the owner's Link, and only the owner could wake it. Its own slot 0 still told to the rules each frame */
static int boss_waits_here(const NpmShow *w, int64_t now) {
    const int i = npm_find(&sync, w->key);
    if (i < 0 || sync.o[i].boss != NPB_ROOT || !npm_wait_anim(w->anim)) return 0;
    const uint64_t ctl = as_ctl(w->actor), slot = ctl ? slot0(ctl) : 0;
    char own[NPM_NAME];
    if (!slot) return 0;
    slot_name(slot, own, sizeof own);
    if (!npm_wait_anim(own)) return 0;
    npm_own_anim(&sync, w->key, own, now);
    return 1;
}

/* in our own event, which moves and plays the copies itself: a boss copy's own slot 0 still told to the rules (npm_own_anim: its
   own intro begun here while its owner's boss waits is asked for), nothing put on it */
static void own_read(const NpmShow *w, int64_t now) {
    const int i = npm_find(&sync, w->key);
    if (i < 0 || sync.o[i].boss == NPB_NONE) return;
    const uint64_t ctl = as_ctl(w->actor), slot = ctl ? slot0(ctl) : 0;
    char now_name[NPM_NAME];
    if (!slot) return;
    slot_name(slot, now_name, sizeof now_name);
    if (!npm_event_anim(now_name)) return;
    npm_own_anim(&sync, w->key, now_name, now);   /* (its intro alone: no stun judged in an event) */
    boss_intro_seen(w->key);   /* (its own intro plays here: ready once our event is over) */
}

static uint64_t resolve(uint64_t handle, uint32_t id) {   /* (the actor a hit's attacker handle names, as the Life step finds it) */
    if (!handle || id == 0xffffffffu || !ok(handle + 0x40, 0x10) || ld32(handle + 0x48) != id) return 0;
    const uint64_t a = ld64(handle + 0x40);
    const uint32_t st = a ? ld32(a + 0x2c) : 0;
    return a && !(st >= 7 && st <= 11) ? a : 0;
}
static void attacker_handle(uint64_t actor, uint64_t *handle, uint32_t *id) {   /* (none: 0 and ~0, so no attacker is named) */
    *handle = 0, *id = 0xffffffffu;
    if (!actor || !ok(actor + 0x1b0, 8)) return;
    const uint64_t h = __atomic_load_n((const uint64_t *)GP(actor + 0x1b0), __ATOMIC_ACQUIRE);
    const uint32_t i = ld32(actor + 0x18);
    if (resolve(h, i) == actor) *handle = h, *id = i;
}
static uint32_t replay_strength(uint32_t theirs) {   /* (each byte of theirs that is an enum value, 1 to 15; else the template's) */
    uint32_t r = 0;
    for (unsigned shift = 0; shift < 32; shift += 8) {
        const uint32_t b = (theirs >> shift) & 0xffu, ours = (hit_template[REC_STRENGTH] >> shift) & 0xffu;
        r |= (b && b < 16 ? b : ours) << shift;
    }
    return r;
}

/* a hit written into the enemy's Life for its own damage step to take (1; *print and copy: what that step will keep of it) */
static int replay(const NpmLife *l, uint64_t link, uint64_t *print, uint32_t copy[NPM_TAKEN]) {
    const uint64_t life = component(l->actor, 0x2b8);
    if (!life || !ok(life + LIFE_HEADER, 0xe0) || !ok(life + LIFE_TAKEN, 4 * TAKEN_WORDS)) return 0;
    uint32_t rec[NPM_RECORD];
    memcpy(rec, hit_template, sizeof rec);
    if (l->has_record) {   /* (the hitter's game's hit kind, +0x250 up to its place, and its strength: nothing else of it) */
        for (int i = REC_KIND; i < REC_PLACE; i++) rec[i] = l->record[i];
        rec[REC_STRENGTH] = replay_strength(l->record[REC_STRENGTH]);
    }
    /* (the attacker named: a killing hit's our Link, so the game's death runs as it does for its own kills (a kill naming no
       one was refused eight times running in the lab, 12-07; Squadala's row 177: drops, room counters and kill flags may ask
       for the Player); another hit's the hitter's puppet when known, else none: never our Link, whose hit this game would
       then take it for, sent back to the owner as ours (Squadala's replay-handle-0122). A killing hit is never sent back:
       the owner's enemy is dead or dies) */
    uint64_t attacker = l->lethal ? link : l->hitter ? hos_netplay_puppet_actor(l->hitter) : 0;
    if (attacker && !alive(attacker, 1)) attacker = 0;
    uint64_t handle;
    uint32_t id;
    attacker_handle(attacker, &handle, &id);
    memcpy(&rec[0], &handle, 8), rec[REC_HANDLE_ID] = id;
    float at[3], from[3];   /* (the knock-back away from the hitter: its puppet's place, else our Link's) */
    memcpy(at, GP(l->actor + 0x31c), sizeof at), at[1] += 1.0f;
    const uint64_t by = attacker ? attacker : link;
    if (by && ok(by + 0x31c, 12)) memcpy(from, GP(by + 0x31c), sizeof from);
    else memcpy(from, at, sizeof from);
    memcpy(&rec[REC_PLACE], at, sizeof at), memcpy(&rec[REC_FROM], from, sizeof from);
    rec[REC_PRESENT] = 0;
    const uint32_t header[4] = {rec[REC_KIND], rec[REC_KIND + 1], rec[REC_ID_AGAIN], 2};
    const int32_t amount[2] = {4, l->amount};
    uint32_t step[TAKEN_WORDS];   /* (ours never the copy its step holds now: else its take could not be told) */
    float z;
    memcpy(step, GP(life + LIFE_TAKEN), sizeof step), memcpy(&z, &rec[REC_FROM + 2], 4);
    if (isfinite(z) && !memcmp(step, rec + REC_KIND, sizeof step)) rec[REC_FROM + 2] ^= 1u;
    memcpy(GP(life + LIFE_HEADER), header, sizeof header);
    memcpy(GP(life + LIFE_AMOUNT), amount, sizeof amount);
    memcpy(GP(life + LIFE_RECORD), rec, sizeof rec);
    __atomic_store_n((uint32_t *)GP(life + LIFE_RECORD + 4 * REC_PRESENT), 1u, __ATOMIC_RELEASE);   /* (present last) */
    *print = fingerprint(rec + REC_KIND);
    memcpy(copy, rec + REC_KIND, 4 * TAKEN_WORDS);
    return 1;
}

static void life_change(const NpmLife *l, uint64_t link, int64_t now, int probe) {
    if (!is_enemy(l->actor, l->key, 0)) {
        if (!l->raise) npm_life_done(&sync, l->key, 0, 0, now);
        return;
    }
    if (l->raise) {   /* (a copy's life up to its owner's, with no hit of ours in flight: never from 0, never past its most) */
        const uint64_t lv = life_value(l->actor, 0x1c10), mv = life_value(l->actor, 0x1c18);
        int32_t was = lv ? (int32_t)ld32(lv) : 0;
        const int32_t most = mv ? (int32_t)ld32(mv) : 0;
        if (lv && was > 0 && l->amount > was && (most <= 0 || l->amount <= most) &&
            __atomic_compare_exchange_n((int32_t *)GP(lv), &was, l->amount, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST) && probe)
            hos_log("netplay: enemies: %016llx: life written up %d -> %d (its owner's)", (unsigned long long)l->key, (int)was, (int)l->amount);
        return;
    }
    uint64_t print = 0;
    uint32_t copy[NPM_TAKEN];
    const uint64_t lc = component(l->actor, 0x2b8);   /* (the probe's: the record before still waiting, its step not run since) */
    const int waited = lc && ok(lc + LIFE_RECORD + 4 * REC_PRESENT, 4) && ld32(lc + LIFE_RECORD + 4 * REC_PRESENT) != 0;
    const uint64_t bsa = component(l->actor, 0xb0);
    const int skip = bsa && ok(bsa + 0xc4, 2) && (ld8(bsa + 0xc4) & 1u);
    const int done = replay(l, link, &print, copy);
    npm_life_done(&sync, l->key, done, print, now);
    if (done) npm_life_copy(&sync, l->key, copy);
    if (probe)
        hos_log("netplay: enemies: %016llx: a hit of %d replayed%s%s (from player %u; state %u, brain skip bit %d%s)",
                (unsigned long long)l->key, (int)l->amount, l->lethal ? ", lethal" : "", l->has_record ? ", the hitter's kind" : "",
                (unsigned)l->hitter, ld32(l->actor + 0x2c) & 0xffffu, skip, waited ? "; the record before still waiting" : "");
}

static void release(const NpmActor *a, int n) {   /* (no longer moved by us: the setter's mark cleared once) */
    for (int i = 0; i < n; i++)
        if (is_enemy(a[i].actor, a[i].key, 1) && ok(a[i].actor + FLAGS, 4))
            __atomic_fetch_and((uint32_t *)GP(a[i].actor + FLAGS), ~WARP_BIT, __ATOMIC_RELAXED);
}

/* ---- the probe's own list (HOS_NETPLAY_MOB_PROBE=1): the reads logged, in a lobby or not ---- */
typedef struct {
    uint64_t key, actor;
    char name[48];
    int32_t life, most;
    uint32_t state;
    int missed, seen;
} Probed;
static Probed probed[PROBE_MOST];
static int n_probed;
static float off_sum, off_max;   /* (the probe's: how far the copies' own frames took them, and the plays put on them) */
static unsigned off_n, plays_put;

static void probe_seen(uint64_t a, const char *name, uint64_t key, const NpmRead *r) {
    Probed *m = NULL;
    for (int i = 0; i < n_probed && !m; i++)
        if (probed[i].key == key) m = &probed[i];
    if (!m) {
        if (n_probed == PROBE_MOST) return;
        m = &probed[n_probed++];
        memset(m, 0, sizeof *m);
        m->key = key, m->actor = a, m->life = r->life, m->most = r->most, m->state = r->state;
        snprintf(m->name, sizeof m->name, "%s", name);
        hos_log("netplay: enemies: %s 0x%016llx seen: state %u, life %d of %d, at %.1f %.1f %.1f, slot 0 '%s'", name,
                (unsigned long long)key, r->state, (int)r->life, (int)r->most, r->pos[0], r->pos[1], r->pos[2], r->anim);
    } else if (r->life != m->life || r->state != m->state || a != m->actor) {
        hos_log("netplay: enemies: %s 0x%016llx: state %u -> %u, life %d -> %d%s", name, (unsigned long long)key, m->state, r->state,
                (int)m->life, (int)r->life, a != m->actor ? ", another actor" : "");
        m->actor = a, m->life = r->life, m->most = r->most, m->state = r->state;
    }
    m->seen = 1, m->missed = 0;
}

/* ---- the parts of ours with no placement hash (HOS_NETPLAY_BOSSES=1): keyed by npb_spawn_key ---- */
static uint64_t made_key(uint64_t a, const char *name) {   /* (the key that actor was given under that name; 0 none yet) */
    for (int i = 0; i < n_made; i++)
        if (made[i].actor == a && !strcmp(made[i].name, name)) {
            made[i].seen = 1;
            return made[i].key;
        }
    return 0;
}
static int fresh_order(const void *pa, const void *pb) {   /* (by name, then x, then z: Squadala's fresh, coop_objects_sync.cpp 3109-3112) */
    const Fresh *a = pa, *b = pb;
    const int c = strcmp(a->name, b->name);
    return c ? c : a->x != b->x ? (a->x < b->x ? -1 : 1) : a->z != b->z ? (a->z < b->z ? -1 : 1) : 0;
}
static uint64_t made_new(const Fresh *f, uint32_t scene) {   /* (a new one's key: its name's next order in this map; 0 no room) */
    int k = 0;
    while (k < n_made_order && strcmp(made_order[k].name, f->name)) k++;
    if (n_made == NPB_MOST || k == NPB_MOST) return 0;
    if (k == n_made_order) snprintf(made_order[k].name, sizeof made_order[k].name, "%s", f->name), made_order[k].next = 0, n_made_order++;
    Made *m = &made[n_made++];
    memset(m, 0, sizeof *m);
    m->actor = f->actor, m->key = npb_spawn_key(scene, f->name, made_order[k].next++), m->seen = 1;
    snprintf(m->name, sizeof m->name, "%s", f->name);
    return m->key;
}
static void made_walked(void) {   /* (a whole walk's end: one missed NPM_MISSED walks running forgotten, its order not given again) */
    for (int i = 0; i < n_made;) {
        if (!made[i].seen && ++made[i].missed >= NPM_MISSED) {
            made[i] = made[--n_made];
            continue;
        }
        if (made[i].seen) made[i].missed = 0;
        made[i].seen = 0;
        i++;
    }
}

/* host/netplay_puppet.c, the game's thread, once a frame while Link is in a steady map (event: one plays; map: when that map
   began; scene and variant: its place's np_scene_id, the map's np_place) */
/* the bosses' copies' Life components as last published to the Life step's hooks (host/netplay_mobs_hooks.c), with their keys */
static uint64_t lives[NPM_HELD_MOST], life_keys[NPM_HELD_MOST];
static uint8_t life_die[NPM_HELD_MOST];
static int n_lives;
static void lives_publish(void) {
    NpmActor a[NPM_HELD_MOST];
    uint8_t die[NPM_HELD_MOST];
    const int n = npm_lives(&sync, a, die, NPM_HELD_MOST);
    n_lives = 0;
    for (int i = 0; i < n; i++) {
        const uint64_t life = is_enemy(a[i].actor, a[i].key, 1) ? component(a[i].actor, 0x2b8) : 0;
        if (!life) continue;
        lives[n_lives] = life, life_keys[n_lives] = a[i].key, life_die[n_lives] = die[i], n_lives++;
    }
    hos_netplay_mobs_life_set(lives, life_die, (size_t)n_lives);
}

/* ---- a dungeon's sets: our copies of the others' made ---- */

/* (a game function called with x0..x4 and three zero stack arguments, from a frame of its own below ours: the create's) */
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
/* (one asked of the game's create, upright at its maker's place (its pose comes with its samples), as host/netplay_spawns.c
   asks: 1 asked; 0 no room for its request) */
static int create_ask(Ctx *c, uint64_t b, const char *name, const float pos[3]) {   /* (b: its request's block, SET_BLOCK bytes) */
    const uint64_t manager = ld64(MANAGER_AT), dflt = ld64(DEFAULT_STRING_AT);
    if (!manager) return 0;
    const float rows[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1}, scale[3] = {1, 1, 1};
    memset(GP(b), 0, SET_BLOCK);
    memcpy(GP(b + SB_ARG + 0x0), pos, 12), memcpy(GP(b + SB_ARG + 0xc), rows, 36), memcpy(GP(b + SB_ARG + 0x30), scale, 12);
    memcpy(GP(b + SB_ARG + 0x40), &dflt, 8);
    *(uint8_t *)GP(b + SB_ARG + 0x98) = 1;
    snprintf((char *)GP(b + SB_TEXT), SB_TEXT_CAP, "%s", name);
    const uint64_t text = b + SB_TEXT, cap = SB_TEXT_CAP;
    memcpy(GP(b + SB_NAME), &text, 8), memcpy(GP(b + SB_NAME + 8), &cap, 8);
    call5(c, CREATE_FN, manager, b + SB_NAME, b + SB_ARG, b + SB_HANDLE, 1);
    return 1;
}
static int set_ask(Ctx *c, int slot, const char *name, const float pos[3]) {
    if (!set_blocks && !(set_blocks = hos_region_alloc(SET_BLOCK * NPM_SET_COPIES, 0x1000))) return 0;
    return create_ask(c, set_blocks + SET_BLOCK * (uint64_t)slot, name, pos);
}
static int set_off(uint64_t key) {   /* (its creates failed SET_FAILS_OFF times in this map: not asked again) */
    for (int i = 0; i < n_set_fails; i++)
        if (set_fails[i].key == key) return set_fails[i].fails >= SET_FAILS_OFF;
    return 0;
}
static void set_fail(uint64_t key) {
    for (int i = 0; i < n_set_fails; i++)
        if (set_fails[i].key == key) {
            set_fails[i].fails++;
            return;
        }
    if (n_set_fails < NPM_SET_COPIES) set_fails[n_set_fails].key = key, set_fails[n_set_fails].fails = 1, n_set_fails++;
}
/* (each step out of the pause menu and events: the creates asked taken or failed; the others' set enemies wanted, a copy asked
   of each whose name our walk knows, two a step at most) */
static void set_copies_step(Ctx *c, int64_t now, int probe) {
    for (int i = 0; set_blocks && i < NPM_SET_COPIES; i++) {
        SetCopy *k = &set_copies[i];
        if (k->phase != SC_ASKED) continue;
        const uint64_t b = set_blocks + SET_BLOCK * (uint64_t)i, req = ld64(b + SB_HANDLE);
        const uint32_t st = req ? ld32(req) & 0xffff : 0;
        if (st == 3) {
            k->actor = ld64(req + 8);
            call5(c, TAKE_FN, req, 1, 0, 0, 0);
            memset(GP(b + SB_HANDLE), 0, 8);
            k->phase = SC_LIVE, k->made_at = now, k->present = alive(k->actor, 1), k->actor_id = ld32(k->actor + 0x458), set_made++;
            if (probe)
                hos_log("netplay: enemies: player %u's %s %016llx: our copy made after %lld ms", (unsigned)k->maker, k->name,
                        (unsigned long long)k->placed, (long long)((now - k->asked_at) / 1000000));
        } else if (st == 4 || st == 5 || st == 6 || now - k->asked_at > SET_ASK_NS) {
            if (st == 4) call5(c, DROP_FN, req, 0, 0, 0, 0);
            set_failed++, set_fail(k->key);
            hos_log("netplay: enemies: player %u's %s %016llx: our copy not made (request state %u)", (unsigned)k->maker, k->name,
                    (unsigned long long)k->placed, (unsigned)st);
            k->phase = SC_FREE;
        }
    }
    NpmWant w[NPM_SET_COPIES];
    const int n = npm_wants(&sync, now, w, NPM_SET_COPIES);
    for (int j = 0, asks = 0; j < n && asks < 2; j++) {
        int have = 0, slot = -1;
        for (int i = 0; i < NPM_SET_COPIES; i++) {
            if (set_copies[i].phase != SC_FREE && set_copies[i].key == w[j].key) have = 1;
            if (set_copies[i].phase == SC_FREE && slot < 0) slot = i;
        }
        const char *name = NULL;
        if (!have && slot >= 0 && !set_off(w[j].key)) {
            if ((name = name_for(w[j].placed)) && !placed_here(w[j].placed, now, SCAN_NS * 4)) name = NULL;
            else if (!name && bosses) name = npb_set_minion_name(npb_minion_of(w[j].placed));   /* (a boss's hatchling of another's set) */
        }
        if (!name) continue;   /* (one asked or live already, no room, failed, or our own of its placement not on our walk now) */
        SetCopy *k = &set_copies[slot];
        memset(k, 0, sizeof *k);
        k->key = w[j].key, k->placed = w[j].placed, k->maker = w[j].maker, k->asked_at = now;
        snprintf(k->name, sizeof k->name, "%s", name);
        if (set_ask(c, slot, name, w[j].pos)) k->phase = SC_ASKED, asks++;
    }
}
/* (12-11) the creates asked on the others' hatches taken or failed; then the others' hatches of our map (NP_EV_MINION_HATCH):
   one of our own made at each, of our set (the walk lists it, never said again), when our Link is within its boss's reach */
static void hatch_step(Ctx *c, int session, uint32_t scene, int64_t now, int probe) {
    for (int i = 0; hatch_blocks && i < HATCH_MAKES; i++) {
        if (hatch_makes[i].phase == HM_LIVE && now - hatch_makes[i].at > HATCH_LIVE_NS) hatch_makes[i].phase = HM_FREE;
        if (hatch_makes[i].phase != HM_ASKED) continue;
        const uint64_t b = hatch_blocks + SET_BLOCK * (uint64_t)i, req = ld64(b + SB_HANDLE);
        const uint32_t st = req ? ld32(req) & 0xffff : 0;
        if (st == 3) {
            hatch_makes[i].actor = ld64(req + 8);
            call5(c, TAKE_FN, req, 1, 0, 0, 0);
            memset(GP(b + SB_HANDLE), 0, 8);
            if (probe) hos_log("netplay: bosses: a hatchling of our own made on another's hatch after %lld ms", (long long)((now - hatch_makes[i].at) / 1000000));
            hatch_makes[i].phase = HM_LIVE, hatch_makes[i].at = now, hatch_made++;
        } else if (st == 4 || st == 5 || st == 6 || now - hatch_makes[i].at > SET_ASK_NS) {
            if (st == 4) call5(c, DROP_FN, req, 0, 0, 0, 0);
            hatch_makes[i].phase = HM_FREE, hatch_failed++;
            hos_log("netplay: bosses: a hatchling of our own not made on another's hatch (request state %u)", (unsigned)st);
        }
    }
    NpHatch e[NP_HATCH_EVENT_MOST];
    uint8_t sender = 0;
    const uint64_t link = oot_link_actor();
    const float at[3] = {link ? ldf(link + 0x31c) : 0.0f, link ? ldf(link + 0x320) : 0.0f, link ? ldf(link + 0x324) : 0.0f};
    size_t n;
    for (int k = 0; k < 8 && (n = hos_netplay_hatch_in(session, scene, &sender, e, NP_HATCH_EVENT_MOST)); k++)
        for (size_t j = 0; j < n; j++) {
            const char *name = npb_set_minion_name(e[j].minion);
            int slot = -1;
            hatch_heard++;
            if (!name || !link || !(npb_d2(e[j].pos, at) <= NPB_SUMMONED * NPB_SUMMONED)) {   /* (not one we know, or our Link far from it) */
                hatch_far++;
                continue;
            }
            for (int i = 0; i < HATCH_MAKES && slot < 0; i++)
                if (hatch_makes[i].phase == HM_FREE) slot = i;
            if (slot < 0 || (!hatch_blocks && !(hatch_blocks = hos_region_alloc(SET_BLOCK * HATCH_MAKES, 0x1000)))) {
                hatch_failed++;
                continue;
            }
            if (create_ask(c, hatch_blocks + SET_BLOCK * (uint64_t)slot, name, e[j].pos)) hatch_makes[slot].phase = HM_ASKED, hatch_makes[slot].at = now;
            if (probe) hos_log("netplay: bosses: player %u's boss made a %s at %.1f %.1f %.1f: one of our own asked", (unsigned)sender, name, e[j].pos[0], e[j].pos[1], e[j].pos[2]);
        }
}

/* ---- the bosses' verbs (step 2 of the boss plan: host/netplay_boss_verbs.c, NP_EV_BOSS_VERB) ----
   A boss we own: each brain verb set and action verb asked (the hooks tell them) is said once, in order, with its seq in this
   run of it (its epoch). A copy: once its owner's first verbs come, its own are skipped by the hooks (but its reactions to our
   hits: Interrupt), and the owner's are put in here each frame through the same two functions: every brain verb, then one
   action a frame (the game takes one request per action slot a frame), asked with the copy's own asking node for that verb
   (its own skipped asks name it; the owner's node is no pointer of ours), its plug and its places' kind (Squadala's rows 177
   and 222). While our own event plays, or 2 s from its own reaction, the copy runs its own (its event's verbs, its stun) and
   the owner's wait; after, the owner's state is put in again (its brain verb, then its last action). A copy that takes verbs
   is no longer played the owner's animation (its own actions play the moves), only placed where the owner's is.
   (12-17, Amber's #3) A copy of a boss in the intro table (npb_intro: Gohma) takes its owner's verbs once its owner's boss is in
   its fight (npm_boss_follows: its owner's animation neither a wait for it nor an event's), whether or not its own intro played
   here, so a second player's Gohma is in the owner's state from her first floor phase, and none of her own intro comes later
   (any other boss: once its own intro played here, as before). An action whose verb its own AI never
   asked waits BV_NODE_WAIT_NS for a node of its own, then goes in with node 0, as the game's own node-less ask does (f_800e3290's
   request at 0x800e3e4c: +0x58 zeroed; Squadala's 30 frames). While its owner plays its intro, a player whose Link is past the
   boss door is shown the intro movie (npb_intro: the flow the owner's own appear setting plays, asked of our game by its
   name; never the setting itself, which in another game waits for good: the 12-17 lab). */
#define BOSS_VERBS_MOST 16
#define BV_QUEUE 128
#define BV_NODES 24
#define BV_OWN_NS 2000000000LL           /* (a copy's own reaction runs this long: its stun, played out here) */
#define BV_STATE_NS 2000000000LL         /* (ours: its state said again this often: a copy that came late, or missed some, takes it) */
#define BV_NODE_WAIT_NS 500000000LL      /* (a copy's own AI named no node: the owner's actions go in with node 0 after this) */
#define BV_MOVIE_TRIES 2                 /* (the intro movie asked of our game at most this often a visit, BV_MOVIE_AGAIN_NS apart) */
#define BV_MOVIE_AGAIN_NS 6000000000LL
#define BV_ACTIONS 282                   /* (the action verbs a BSA's table holds: the probe's first ask of each) */
#define BSA_ATTRIBUTES 0x1a40u           /* (+ verb * 0x10 + 8: its attributes, bit 1 Interrupt: host/netplay_boss_verbs.c) */
#define BSA_BRAIN_VERB 0x28u             /* (the BSA's brain verb now, s32) */
#define BSA_ACTION_VERBS 0x54u           /* (its five action slots' verbs now, s32 each) */
#define BRAIN_VERB_FN 0x806933b0ULL      /* (main+0x6733b0) */
#define ACTION_VERB_FN 0x800e08f0ULL     /* (main+0xc08f0) */
enum { VR_NONE = 0, VR_OURS = 1, VR_COPY = 2, VR_COPY_OWN = 3 };
void hos_netplay_boss_verbs_set(const uint64_t *bsa, const uint8_t *role, size_t n);   /* host/netplay_boss_verbs.c */
void hos_netplay_boss_verbs_putting(uint64_t bsa);
size_t hos_netplay_boss_verbs_ours(uint64_t *bsa, NpBossVerb *out, size_t cap, uint32_t *lost);
size_t hos_netplay_boss_verbs_asks(uint64_t *bsa, int32_t *verb, uint64_t *node, uint64_t *plug, uint8_t *has_plug, uint32_t *kind,
                                   uint8_t *reaction, size_t cap);
void hos_netplay_boss_verbs_counts(uint32_t out[5]);
int hos_netplay_boss_verbs_out(int session, uint32_t scene, unsigned variant, const NpBossVerb *e, size_t n);   /* host/netplay.c */
size_t hos_netplay_boss_verbs_in(int session, uint32_t scene, uint8_t *sender, NpBossVerb *out, size_t cap);
typedef struct {
    uint64_t key, bsa;               /* (the boss's; its BSA this frame) */
    uint8_t role;                    /* (VR_* this frame) */
    uint8_t seen;                    /* (a copy: its owner's verbs came) */
    uint8_t intro, ready;            /* (a copy: its own intro played in our event; then ready: its own are skipped from then,
                                        the owner's put in: before, its own AI runs and its owner's pose is put on it, as before) */
    uint8_t owner, resync;           /* (the owner its verbs are of; the owner's state to be put in again) */
    uint16_t epoch, epoch_out;       /* (the run its queued verbs are of; ours: the run our said ones are of) */
    uint32_t seq_in, seq_out;        /* (a copy: the newest of its owner's taken; ours: the verbs of it said in this run) */
    NpBossVerb q[BV_QUEUE], brain, action;
    uint8_t qn, has_brain, has_action;
    int64_t own_until;               /* (a copy: its own reaction runs until) */
    int64_t state_at;                /* (ours: its brain verb and last action said again then, for a copy that missed them) */
    uint32_t already;                /* (the probe's: the owner's put in as it was already) */
    struct {
        int32_t verb;
        uint64_t node, plug;
        uint32_t kind;
        uint8_t has_plug;
    } nodes[BV_NODES];
    uint8_t n_nodes, next_node;
    uint64_t any_node;               /* (the asking node of its own last ask of any verb) */
    uint64_t actor;                  /* (the boss this frame) */
    int64_t node_since;              /* (a copy: the owner's action waiting for a node of its own since; 0 none waited yet) */
    uint8_t node0;                   /* (that wait over: the owner's actions asked with node 0 until its own AI names one) */
    uint8_t movie_tries;             /* (a copy: its intro movie asked of our game this visit, last at movie_at) */
    uint8_t lit, lit_tries;          /* (a copy that follows: its battle flags up in our game, or none to raise; raises asked) */
    int64_t where_at;                /* (the probe's: where it is, said last) */
    uint8_t waits;                   /* (ours: it waits for its fight (Sleep, Pre_Battle_...): its changes kept, not said, no copy
                                        takes them then (12-17 lab: ~95 a second on the ceiling); its state still said every 2 s) */
    uint32_t held_back;              /* (the probe's: ours not said while it waits) */
    int64_t movie_at;
    uint8_t verbs_seen[(BV_ACTIONS + 7) / 8];   /* (the probe's: the action verbs whose first ask it told) */
    uint32_t with_node0;             /* (the probe's: the owner's actions asked with node 0) */
    uint32_t put, waited, refused, busy, dropped, repeats, most;   /* (the probe's: put in; an action with no node of ours yet;
                                     refused by the game; its slot taken that frame; dropped from a full queue; ours not said again,
                                     as the one before; the most queued) */
} BossVerbs;
static BossVerbs bv[BOSS_VERBS_MOST];
static int n_bv, verbs_on = -1;
static uint64_t verb_block;          /* (the action request we put in: 0x60 bytes of the game's memory) */
static uint32_t verbs_said, verbs_taken, verbs_lost;

static BossVerbs *bv_of(uint64_t key, int make) {
    for (int i = 0; i < n_bv; i++)
        if (bv[i].key == key) return &bv[i];
    if (!make || n_bv == BOSS_VERBS_MOST) return NULL;
    BossVerbs *b = &bv[n_bv++];
    memset(b, 0, sizeof *b);
    b->key = key;
    return b;
}
static BossVerbs *bv_bsa(uint64_t bsa) {
    for (int i = 0; bsa && i < n_bv; i++)
        if (bv[i].bsa == bsa) return &bv[i];
    return NULL;
}
/* (a copy whose own actions play its moves now: the owner's animation not put on it) */
static int boss_verbs_take(uint64_t key) {
    const BossVerbs *b = verbs_on == 1 ? bv_of(key, 0) : NULL;
    return b && b->seen && b->ready && b->role != VR_OURS;
}
static void boss_intro_seen(uint64_t key) {
    BossVerbs *b = bv_of(key, 0);
    if (b) b->intro = 1;
}
static void bv_forget(void) {
    memset(bv, 0, sizeof bv), n_bv = 0;
    hos_netplay_boss_verbs_set(NULL, NULL, 0);
}

/* (an action's slot, as its request names it: 0 to 4; one put a frame each) */
static int verb_slot(const NpBossVerb *v) {
    int32_t s;
    memcpy(&s, v->request + 0x48, 4);
    return s >= 0 && s < 5 ? s : 0;
}/* one of the owner's changes put into our copy (1 done or not to be done again; 0 to try again next frame: no node yet, or
   its slot took a request this frame) */
static int boss_put(Ctx *c, BossVerbs *b, const NpBossVerb *v, int64_t now) {
    if (!b->bsa) return 1;
    /* (one unforced, unchanged, that the copy is in already: not put again (Squadala's state now: only when it is not so) */
    if (!v->arg && (int32_t)ld32(b->bsa + (v->what == NP_VERB_BRAIN ? BSA_BRAIN_VERB : BSA_ACTION_VERBS + 4u * (unsigned)verb_slot(v))) == v->verb) {
        b->already++;
        return 1;
    }
    if (v->what == NP_VERB_BRAIN) {
        hos_netplay_boss_verbs_putting(b->bsa);
        call5(c, BRAIN_VERB_FN, b->bsa, (uint64_t)(uint32_t)v->verb, v->arg, 0, 0);
        hos_netplay_boss_verbs_putting(0);
        b->put++;
        return 1;
    }
    uint64_t node = 0, plug = 0;
    uint32_t kind;
    uint8_t has_plug = 0;
    memcpy(&kind, v->request + 0x34, 4);
    for (int i = 0; i < b->n_nodes && !node; i++)
        if (b->nodes[i].verb == v->verb) node = b->nodes[i].node, plug = b->nodes[i].plug, has_plug = b->nodes[i].has_plug, kind = b->nodes[i].kind;
    if (!node) node = b->any_node;
    if (!node && !b->node0) {   /* (its own AI named none yet: a moment for one, then node 0, as the game's own node-less ask) */
        if (!b->node_since) b->node_since = now;
        if (now - b->node_since < BV_NODE_WAIT_NS) {
            b->waited++;
            return 0;
        }
        b->node0 = 1;
        if (verbs_probe)
            hos_log("netplay: bosses: %016llx: its own AI named no asking node in %.1f s: its owner's actions go in with node 0, as the "
                    "game's own node-less ask", (unsigned long long)b->key, (double)(now - b->node_since) / 1e9);
    }
    const int zero = !node;
    if (!verb_block && !(verb_block = hos_region_alloc(0x100, 0x1000))) return 1;
    memcpy(GP(verb_block), v->request, sizeof v->request);
    memcpy(GP(verb_block + 0x58), &node, 8), memcpy(GP(verb_block + 0x38), &plug, 8), memcpy(GP(verb_block + 0x34), &kind, 4);
    memcpy(GP(verb_block + 0x40), &has_plug, 1);
    hos_netplay_boss_verbs_putting(b->bsa);
    const uint64_t r = call5(c, ACTION_VERB_FN, b->bsa, verb_block, v->arg, 0, 0);
    hos_netplay_boss_verbs_putting(0);
    if (r == 3) {   /* (its slot took a request this frame) */
        b->busy++;
        return 0;
    }
    if (r) b->refused++;
    else b->put++, b->with_node0 += (uint32_t)zero;
    return 1;
}

/* (one of ours the same as the one said before it: a brain verb set again unforced, an action asked again with nothing
   changed, its slot, verb and flags as before; not said again (Squadala's repeated asks)) */
static int verb_repeat(const BossVerbs *b, const NpBossVerb *v) {
    if (v->what == NP_VERB_BRAIN) return b->has_brain && !v->arg && !b->brain.arg && b->brain.verb == v->verb;
    return b->has_action && !v->arg && b->action.verb == v->verb && verb_slot(&b->action) == verb_slot(v) &&
           !memcmp(b->action.request + 0x50, v->request + 0x50, 2);
}

/* (12-17) a boss's intro movie asked of our game: its name, for Link's update to ask by (host/hos_main.c, on another of the
   game's threads: a new ask told by its count) */
static const char *volatile movie_name;
static int movie_n;
int hos_netplay_boss_movie(char out[80]) {
    static int done;
    const int n = __atomic_load_n(&movie_n, __ATOMIC_ACQUIRE);
    if (n == done) return 0;
    done = n;
    const char *name = movie_name;
    snprintf(out, 80, "%s", name ? name : "");
    return out[0] != 0;
}
int oot_game_flag(const char *name);   /* host/oot_game.c: 1 set, 0 not, -1 no such flag or no save */
int oot_game_free_play(void);
/* (a flag to raise at Link's update (host/hos_main.c: through the game's own setter), as the movie) */
static const char *volatile flag_name;
static int flag_n;
int hos_netplay_boss_flag(char out[80]) {
    static int done;
    const int n = __atomic_load_n(&flag_n, __ATOMIC_ACQUIRE);
    if (n == done) return 0;
    done = n;
    const char *name = flag_name;
    snprintf(out, 80, "%s", name ? name : "");
    return out[0] != 0;
}
/* (a copy not following yet: its intro movie asked while its owner plays its intro and our Link is past the boss door, in free
   play; at most BV_MOVIE_TRIES a visit) */
static void boss_movie(const NpmObj *o, BossVerbs *b, const char *theirs, int64_t now) {
    const NpbIntro *in = npb_intro(o->name);
    if (!in || b->movie_tries >= BV_MOVIE_TRIES || (b->movie_at && now - b->movie_at < BV_MOVIE_AGAIN_NS)) return;
    if (!npm_boss_movie_due(theirs, b->intro, b->ready, oot_game_flag(in->in_room) == 1) || !oot_game_free_play()) return;
    b->movie_tries++, b->movie_at = now;
    movie_name = in->movie;
    __atomic_store_n(&movie_n, __atomic_load_n(&movie_n, __ATOMIC_RELAXED) + 1, __ATOMIC_RELEASE);
    hos_log("netplay: bosses: %016llx: its owner's intro plays ('%s') and our Link is past its door: its intro movie %s asked of "
            "our game (try %d)", (unsigned long long)b->key, theirs, in->movie, (int)b->movie_tries);
}
/* (a copy that follows its owner's fight: the battle flags its appear setting raises in the owner's game, raised in ours one a
   frame while down, if our Link is past its door (HOS_NETPLAY_BOSS_LIGHT=0: not)) */
static void boss_battle_flags(const NpmObj *o, BossVerbs *b) {
    static int on = -1;
    if (on < 0) on = !getenv("HOS_NETPLAY_BOSS_LIGHT") || atoi(getenv("HOS_NETPLAY_BOSS_LIGHT")) != 0;
    const NpbIntro *in = on && !b->lit ? npb_intro(o->name) : NULL;
    if (!in || oot_game_flag(in->in_room) != 1) return;
    for (int k = 0; k < 2 && b->lit_tries < 6; k++)   /* (a few tries in all: one the game lowers again is left to it) */
        if (in->battle[k] && oot_game_flag(in->battle[k]) == 0) {
            b->lit_tries++;
            flag_name = in->battle[k];
            __atomic_store_n(&flag_n, __atomic_load_n(&flag_n, __ATOMIC_RELAXED) + 1, __ATOMIC_RELEASE);
            hos_log("netplay: bosses: %016llx follows its owner's fight: %s raised in our game", (unsigned long long)b->key, in->battle[k]);
            return;
        }
    b->lit = 1;
}

/* (the probe's: the first ask of each action verb this visit, ours or our copy's own, with its attributes and the boss's slot 0
   then: which verb is its stun, and whether it is an Interrupt) */
static void verb_first(BossVerbs *b, int32_t verb, const char *how, const uint8_t *request) {
    if (verb < 0 || verb >= BV_ACTIONS || (b->verbs_seen[verb / 8] & (1u << (verb % 8))) || !b->bsa) return;
    b->verbs_seen[verb / 8] |= (uint8_t)(1u << (verb % 8));
    const uint64_t ctl = b->actor ? as_ctl(b->actor) : 0, slot = ctl ? slot0(ctl) : 0;
    char anim[NPM_NAME] = "";
    uint32_t words[3] = {0, 0, 0};   /* (ours: its request's +0x44, +0x48 (slot) and +0x50 (flags)) */
    if (slot) slot_name(slot, anim, sizeof anim);
    if (request) memcpy(&words[0], request + 0x44, 4), memcpy(&words[1], request + 0x48, 4), memcpy(&words[2], request + 0x50, 4);
    hos_log("netplay: bosses: %016llx: action verb %d first asked (%s): attributes %#llx, its slot 0 '%s'; request %#x %#x %#x",
            (unsigned long long)b->key, (int)verb, how, (unsigned long long)ld64(b->bsa + BSA_ATTRIBUTES + (uint64_t)verb * 0x10u + 8), anim,
            (unsigned)words[0], (unsigned)words[1], (unsigned)words[2]);
}

/* each frame, the game's thread, in a lobby (event: our own plays) */
static void boss_verbs_frame(Ctx *c, int session, int event, uint32_t scene, unsigned variant, int64_t now, int probe) {
    if (verbs_on < 0) {
        verbs_on = bosses && (!getenv("HOS_NETPLAY_BOSS_VERBS") || atoi(getenv("HOS_NETPLAY_BOSS_VERBS")) != 0);   /* (on unless =0) */
        hos_log("netplay: bosses: their verbs %s (HOS_NETPLAY_BOSS_VERBS=0: not)", verbs_on ? "shared" : "not shared");
    }
    if (!verbs_on) return;
    verbs_probe = probe;
    /* (the bosses of our map this frame, each's BSA and what it is to us) */
    uint64_t bsas[BOSS_VERBS_MOST];
    uint8_t roles[BOSS_VERBS_MOST];
    int n = 0;
    for (int i = 0; i < n_bv; i++) bv[i].bsa = 0, bv[i].role = VR_NONE;
    for (int i = 0; i < sync.n && n < BOSS_VERBS_MOST; i++) {
        const NpmObj *o = &sync.o[i];
        if (o->boss != NPB_ROOT || !o->actor || o->away_until || o->dead_at || !(o->role == NPM_OWNER || o->role == NPM_COPY)) continue;
        const uint64_t bsa = is_enemy(o->actor, o->key, 0) ? component(o->actor, 0x188) : 0;
        BossVerbs *b = bsa ? bv_of(o->key, 1) : NULL;
        if (!b) continue;
        b->bsa = bsa, b->actor = o->actor;
        if (o->role == NPM_OWNER) {
            b->role = VR_OURS, b->seen = 0, b->waits = npm_wait_anim(o->r.anim);
            if (b->epoch_out != o->epoch) b->epoch_out = o->epoch, b->seq_out = 0;
        } else if (!b->seen || !b->ready) {   /* (its owner's verbs not come, or its owner's boss not in its fight yet: its own run) */
            b->role = VR_NONE;
            char theirs[NPM_NAME];
            npm_owner_anim(o, theirs);
            /* (a boss of the intro table (tested: Gohma) follows its owner's fight; any other, once its own intro played here, as
               before: its intro's verbs are not yet known to stay out of a copy in no event of ours) */
            const int follows = npb_intro(o->name) ? npm_boss_follows(theirs, b->intro) : b->intro;
            if (b->seen && !event && follows) {   /* (ready: the owner's state put in) */
                b->ready = 1, b->resync = 1;
                if (probe)
                    hos_log("netplay: bosses: %016llx: its owner's boss is in its fight ('%s'%s): it takes its owner's verbs from now",
                            (unsigned long long)b->key, theirs, b->intro ? ", its own intro played here" : ", no intro of its own needed");
            } else if (!event)
                boss_movie(o, b, theirs, now);
        } else {
            const int own = event || now < b->own_until;
            b->role = own ? VR_COPY_OWN : VR_COPY;
            if (own) b->resync = 1;
            else boss_battle_flags(o, b);
        }
        bsas[n] = bsa, roles[n] = b->role, n++;
        if (probe && now - b->where_at >= 2000000000LL) {   /* (12-17, the lab: where the boss is, for a driver to stand by it) */
            b->where_at = now;
            hos_log("netplay: bosses: %016llx at %.2f %.2f %.2f ('%s', %s)", (unsigned long long)b->key, o->r.pos[0], o->r.pos[1], o->r.pos[2],
                    o->r.anim, o->role == NPM_OWNER ? "ours" : "a copy");
        }
    }
    hos_netplay_boss_verbs_set(bsas, roles, (size_t)n);
    /* (ours, said in order; its state said again every 2 s) */
    for (int i = 0; i < n_bv; i++) {
        BossVerbs *b = &bv[i];
        if (b->role != VR_OURS || now < b->state_at) continue;
        b->state_at = now + BV_STATE_NS;
        NpBossVerb st[2];
        int ns = 0;
        if (b->has_brain) st[ns] = b->brain, st[ns].arg = 0, ns++;
        if (b->has_action) st[ns] = b->action, st[ns].arg = 0, ns++;
        for (int k = 0; k < ns; k++) {
            st[k].epoch = b->epoch_out, st[k].seq = ++b->seq_out;
            if (hos_netplay_boss_verbs_out(session, scene, variant, &st[k], 1)) verbs_said++;
        }
    }
    uint64_t from[64];
    NpBossVerb vs[64];
    for (size_t got; (got = hos_netplay_boss_verbs_ours(from, vs, 64, &verbs_lost));)
        for (size_t k = 0; k < got; k++) {
            BossVerbs *b = bv_bsa(from[k]);
            if (!b || b->role != VR_OURS) continue;
            if (probe && vs[k].what == NP_VERB_ACTION) verb_first(b, vs[k].verb, "ours", vs[k].request);
            if (verb_repeat(b, &vs[k])) {
                b->repeats++;
                continue;
            }
            vs[k].key = b->key, vs[k].epoch = b->epoch_out, vs[k].seq = ++b->seq_out;
            if (vs[k].what == NP_VERB_BRAIN) b->brain = vs[k], b->has_brain = 1;
            else b->action = vs[k], b->has_action = 1;
            if (b->waits) {
                b->held_back++;
                continue;
            }
            if (hos_netplay_boss_verbs_out(session, scene, variant, &vs[k], 1)) verbs_said++;
        }
    /* (our copies' own asks: each verb's asking node; a reaction runs its own 2 s) */
    {
        uint64_t ab[64], an[64], ap[64];
        int32_t av[64];
        uint32_t ak[64];
        uint8_t ah[64], ar[64];
        for (size_t got; (got = hos_netplay_boss_verbs_asks(ab, av, an, ap, ah, ak, ar, 64));)
            for (size_t k = 0; k < got; k++) {
                BossVerbs *b = bv_bsa(ab[k]);
                if (b && probe) verb_first(b, av[k], ar[k] ? "our copy's own: its reaction, run" : "our copy's own: skipped", NULL);
                if (!b || !an[k]) continue;
                b->any_node = an[k];
                int at = -1;
                for (int i = 0; i < b->n_nodes && at < 0; i++)
                    if (b->nodes[i].verb == av[k]) at = i;
                if (at < 0) {
                    at = b->n_nodes < BV_NODES ? b->n_nodes++ : b->next_node++ % BV_NODES;
                    b->nodes[at].verb = av[k];
                }
                b->nodes[at].node = an[k], b->nodes[at].plug = ap[k], b->nodes[at].has_plug = ah[k], b->nodes[at].kind = ak[k];
                if (ar[k]) {
                    b->own_until = now + BV_OWN_NS, b->resync = 1;
                    if (probe) hos_log("netplay: bosses: %016llx: its own reaction here (action verb %d): it runs its own 2 s",
                                       (unsigned long long)b->key, (int)av[k]);
                }
            }
    }
    /* (the owners' verbs that came: kept for our copy of that run, in order) */
    {
        uint8_t sender = 0;
        static NpBossVerb in[NP_BOSS_VERBS_EVENT_MOST];
        for (size_t got; (got = hos_netplay_boss_verbs_in(session, scene, &sender, in, NP_BOSS_VERBS_EVENT_MOST));)
            for (size_t k = 0; k < got; k++) {
                const int i = npm_find(&sync, in[k].key);
                const NpmObj *o = i >= 0 ? &sync.o[i] : NULL;
                if (!o || o->boss != NPB_ROOT || o->role != NPM_COPY || o->owner != sender || o->epoch != in[k].epoch) continue;
                BossVerbs *b = bv_of(in[k].key, 1);
                if (!b) continue;
                if (b->owner != sender || b->epoch != in[k].epoch) b->owner = sender, b->epoch = in[k].epoch, b->seq_in = 0, b->qn = 0;
                if (in[k].seq <= b->seq_in) continue;
                b->seq_in = in[k].seq, verbs_taken++;
                if (!b->seen && probe) hos_log("netplay: bosses: %016llx: its owner's verbs came (player %u): its own are skipped from now",
                                               (unsigned long long)b->key, (unsigned)sender);
                b->seen = 1;
                if (in[k].what == NP_VERB_BRAIN) b->brain = in[k], b->has_brain = 1;
                else b->action = in[k], b->has_action = 1;
                if (b->qn == BV_QUEUE) memmove(b->q, b->q + 1, (BV_QUEUE - 1) * sizeof *b->q), b->qn--, b->dropped++;
                b->q[b->qn++] = in[k];
                if (b->qn > b->most) b->most = b->qn;
            }
    }
    /* (our copies: the owner's put in; in our event or its own time they wait, and after, its state again) */
    for (int i = 0; i < n_bv; i++) {
        BossVerbs *b = &bv[i];
        if (!b->bsa || !b->seen || !b->ready || b->role == VR_OURS) {
            if (!b->ready) b->qn = 0;   /* (not ready: the owner's changes not kept; its state put in when it is) */
            continue;
        }
        if (b->role == VR_COPY_OWN) {
            b->qn = 0;
            continue;
        }
        if (b->resync) {   /* (its own time over: the owner's brain verb, then its last action) */
            b->resync = 0, b->qn = 0;
            if (b->has_brain) boss_put(c, b, &b->brain, now);
            if (b->has_action && !boss_put(c, b, &b->action, now)) b->q[b->qn++] = b->action;
            continue;
        }
        unsigned slots = 0;   /* (the action slots that took one of ours this frame: one each, in the owner's order) */
        int k = 0;
        while (k < b->qn) {
            const int action = b->q[k].what == NP_VERB_ACTION, s = action ? verb_slot(&b->q[k]) : 0;
            if (action && (slots & (1u << s))) break;
            if (!boss_put(c, b, &b->q[k], now)) break;
            if (action) slots |= 1u << s;
            k++;
        }
        if (k) memmove(b->q, b->q + k, (size_t)(b->qn - k) * sizeof *b->q), b->qn = (uint8_t)(b->qn - k);
    }
    static int64_t said;
    if (probe && now - said >= 10000000000LL) {
        said = now;
        uint32_t cn[5];
        hos_netplay_boss_verbs_counts(cn);
        hos_log("netplay: bosses: verbs: %u said, %u taken, %u lost; the hooks: %u calls, %u ours told, %u own skipped, %u reactions run, "
                "%u put in", verbs_said, verbs_taken, verbs_lost, cn[0], cn[1], cn[2], cn[3], cn[4]);
        for (int i = 0; i < n_bv; i++)
            if (bv[i].bsa)
                hos_log("netplay: bosses: %016llx (%s): %u said (%u repeats not, %u held back while it waited), %u put in (%u as it was already, "
                        "%u with node 0), %u waited for a node, %u slot busy, %u refused, %u queued (%u at most, %u dropped), %u nodes known",
                        (unsigned long long)bv[i].key, bv[i].role == VR_OURS ? "ours" : bv[i].ready ? "a copy taking verbs" : bv[i].seen ?
                        "a copy, not following yet" : "a copy", bv[i].seq_out, bv[i].repeats, bv[i].held_back, bv[i].put, bv[i].already,
                        bv[i].with_node0, bv[i].waited, bv[i].busy, bv[i].refused, (unsigned)bv[i].qn, bv[i].most, bv[i].dropped,
                        (unsigned)bv[i].n_nodes);
        for (int i = 0; i < n_bv; i++) {   /* (12-17: the room's flags in our game, for the lab: which one lights the fight) */
            const int k = bv[i].bsa ? npm_find(&sync, bv[i].key) : -1;
            const NpbIntro *in = k >= 0 ? npb_intro(sync.o[k].name) : NULL;
            if (in)
                hos_log("netplay: bosses: %016llx's room in our game: %s %d, %s %d, %s %d", (unsigned long long)bv[i].key, in->in_room,
                        oot_game_flag(in->in_room), in->battle[0], oot_game_flag(in->battle[0]), in->battle[1], oot_game_flag(in->battle[1]));
        }
    }
}

/* ---- the lobby's scaling (NP_EV_LOBBY_PLAY: its maker's six rows, Amber's 12-12 rule: each row's multiplier 100% + its setting x
   100% x the players in the map, 0 the game's own; settings in tenths, for a decimal slider) ---- An enemy our game runs takes its
   damage divided by its HP multiplier (a boss by the boss row's),
   so it lasts that many times as long, nothing written into its life (Squadala's way); a hit on a copy goes to its owner and
   is scaled there once. Our Link takes his damage multiplied by the damage factor: the boss row's while a boss of the map is
   awake (in no wait of its own: Sleep, Pre_Battle_...), else the enemy row's. Speed: an enemy we run plays its animations at its
   speed row's factor times their rate (rates_frame: the moves they carry come faster too; not while an event of ours plays), and
   its character controller's forward speed is scaled the same (host/hos_main.c hos_oot_cct_speed).
   Each frame, in a lobby */
int hos_netplay_lobby_play(uint8_t out[6], uint8_t modes[6]);   /* host/netplay.c */
uint32_t hos_netplay_audience(void);
void hos_netplay_mobs_scale_set(const uint64_t *lives, const uint32_t *pct, const uint8_t *mul, size_t n);   /* host/netplay_mobs_hooks.c */
void hos_netplay_mobs_scale_counts(uint32_t out[3]);
void hos_oot_enemy_speed_set(const uint64_t *controllers, const uint32_t *percent, size_t n);   /* host/hos_main.c */
void hos_oot_difficulty_lobby(void);   /* host/oot_difficulty.c */
uint32_t hos_oot_enemy_speed_scaled(void);
#define SCALED_MOST 96
#define CCT_VTABLE 0x84c54f10ULL   /* (a character controller's, as host/hos_main.c finds Link's) */
/* (an actor's character controller: [[[[its components + 80] + 32] + 16] + 8], as host/hos_main.c oot_player_speed finds Link's; 0 none) */
static uint64_t cct_of(uint64_t actor) {
    uint64_t p = ld64(actor + 0x270);
    static const unsigned offsets[] = {80, 32, 16, 8};
    for (unsigned i = 0; p && i < 4; i++) p = ld64(p + offsets[i]);
    return p && ld64(p) == CCT_VTABLE ? p : 0;
}
/* (its animations' rate: each AS slot's rate +0xd4, as the game set it, times its factor (its moves that the animation carries come
   faster too: the lab's Gohma walked and ran at the same pace with her controller's speeds scaled alone); the game's own kept, put
   back once it is no longer sped up (a row back to Default, another owner, an event of ours playing): only while it is still
   that enemy and the rate still ours) */
#define RATES_MOST 256
#define AS_SLOTS_MOST 8
typedef struct {
    uint64_t actor, key, slot;
    float base, wrote;
} Rate;
static Rate rates[RATES_MOST];
static int n_rates;
static unsigned rates_written;
static void rates_frame(const uint64_t *actors, const uint64_t *keys, const float *factor, int n) {
    static Rate next[RATES_MOST];
    int m = 0;
    for (int i = 0; i < n; i++) {
        const uint64_t ctl = as_ctl(actors[i]), arr = ctl ? ld64(ctl + 0x20) : 0;
        const int32_t count = ctl ? (int32_t)ld32(ctl + 0x18) : 0;
        for (int k = 0; arr && k < count && k < AS_SLOTS_MOST && m < RATES_MOST; k++) {
            const uint64_t slot = ld64(arr + 0x48 * (uint64_t)k);
            if (!slot || !ok(slot + 0xd4, 4)) continue;
            const float cur = ldf(slot + 0xd4);
            float base = cur;
            for (int j = 0; j < n_rates; j++)
                if (rates[j].slot == slot && rates[j].actor == actors[i]) {
                    if (cur == rates[j].wrote) base = rates[j].base;   /* (still the rate we wrote: the game's own was base) */
                    break;
                }
            if (!isfinite(base) || fabsf(base) > 8.0f) continue;
            const float w = base * factor[i];
            if (w != cur) memcpy(GP(slot + 0xd4), &w, 4), rates_written++;
            next[m].actor = actors[i], next[m].key = keys[i], next[m].slot = slot, next[m].base = base, next[m].wrote = w, m++;
        }
    }
    for (int j = 0; j < n_rates; j++) {
        int kept = 0;
        for (int i = 0; i < m && !kept; i++) kept = next[i].slot == rates[j].slot && next[i].actor == rates[j].actor;
        if (!kept && is_enemy(rates[j].actor, rates[j].key, 1) && ldf(rates[j].slot + 0xd4) == rates[j].wrote)
            memcpy(GP(rates[j].slot + 0xd4), &rates[j].base, 4);
    }
    memcpy(rates, next, sizeof *next * (size_t)m), n_rates = m;
}
/* (a row's multiplier in percent from its setting v (twentieths: 20 is 1.00) by its mode (Amber's 12-12 Enemy Scale and Boss Scale
   rows, NP_PLAY_MODE_*), P the players in the map: Static 100% + v x 100%; Add Per Player 100% + v x 100% x (P - 1), a solo player
   the game's own; Times Player 100% + v x 100% x P. Her example, 0.2 for 1, 2, 3 players: Static 120% each, Add Per Player 100%,
   120%, 140%, Times Player 120%, 140%, 160%. 0 the game's own (100) in every mode; 4000% at most) */
static uint32_t row_pct(uint8_t steps, unsigned mode, int players) {
    const uint32_t p = (uint32_t)(players > 0 ? players : 1), v = 5u * steps;   /* (v: the setting in percent) */
    const uint32_t pct = 100u + (mode == NP_PLAY_MODE_STATIC ? v : mode == NP_PLAY_MODE_TIMES_PLAYER ? v * p : v * (p - 1u));
    return pct > 4000u ? 4000u : pct;
}
static int boss_here;
static int64_t boss_here_at;
/* ((Triforce) each named enemy's and boss's DMG as the lobby has it now (0: its kind's own, none of its own), for the hit on our
   Link that it made (hos_netplay_attacker_pct, hook S) */
static uint32_t tgt_dmg_pct[OOT_TARGET_COUNT];
/* hook S, any thread: our Link's step's multiplier: the one of the named enemy his Life's hit record names (its handle's actor:
   the record's own id is left ~0 on his side, the handle's is right, 12-14), else pct, the category's */
uint32_t hos_netplay_attacker_pct(uint64_t life, uint32_t pct) {
    if (!life || !ok(life + LIFE_RECORD, 16)) return pct;
    uint64_t handle;
    memcpy(&handle, GP(life + LIFE_RECORD), 8);
    const uint64_t a = handle && ok(handle + 0x40, 0x10) ? ld64(handle + 0x40) : 0;
    const uint32_t st = a && ok(a + 0x2c, 4) ? ld32(a + 0x2c) : 0;
    const uint64_t np = a && !(st >= 7 && st <= 11) && ok(a + 0x20, 8) ? ld64(a + 0x20) : 0;
    char name[64];
    size_t k = 0;
    for (; np && k + 1 < sizeof name && ok(np + k, 1) && (name[k] = *(const char *)GP(np + k)); k++) {}
    if (!np || !k) return pct;
    name[k] = 0;
    const int t = oot_target_of(name);
    const uint32_t own = t >= 0 ? __atomic_load_n(&tgt_dmg_pct[t], __ATOMIC_RELAXED) : 0;
    return own ? own : pct;
}
static void scaling_frame(int event, int64_t now, int probe) {
    static uint64_t lives[SCALED_MOST], ctls[SCALED_MOST], sped[SCALED_MOST], sped_keys[SCALED_MOST];
    static uint8_t mul[SCALED_MOST];
    static uint32_t pct[SCALED_MOST], pcts[SCALED_MOST];
    static float sped_by[SCALED_MOST];
    uint8_t s[6], md[6] = {0};
    int n = 0, nc = 0, ns = 0, players = 1, boss_awake = 0;
    const int have = hos_netplay_lobby_play(s, md);   /* (each row's own mode, NP_PLAY_* order) */
    {   /* ((Triforce) a living boss in our map: host/oot_death.c's boss room) */
        int boss = 0;
        for (int i = 0; i < sync.n && !boss; i++)
            boss = sync.o[i].boss == NPB_ROOT && sync.o[i].actor && !sync.o[i].dead_at && !sync.o[i].away_until;
        __atomic_store_n(&boss_here, boss, __ATOMIC_RELAXED), __atomic_store_n(&boss_here_at, now, __ATOMIC_RELAXED);
    }
    /* ((Triforce) the named enemies and bosses: each one's own HP, DMG and Speed modifiers where set (not Default), its kind's else
       (a mini-boss's: the mini-bosses' one set); counted by its kind's Scale rows, NetPlay's Difficulty page (its own modes unused) */
    int hos_netplay_lobby_targets(uint8_t *logic, uint8_t steps[][3], uint8_t modes[][3], uint8_t mini_steps[3], uint8_t mini_modes[3]);
    static uint8_t tl, ts[OOT_TARGET_COUNT][3], tm[OOT_TARGET_COUNT][3], mss[3], mmd[3];
    const int thave = have && hos_netplay_lobby_targets(&tl, ts, tm, mss, mmd);
    int awake_t = -1;   /* (the boss awake: its named entry, for the damage it deals) */
    /* (a named one's kind's Scale row for its row r (OOT_TGT_HP, _DMG, _SPEED)) */
#define KIND_MODE(kind, r) ((kind) == OOT_TGT_MINI ? mmd[r] : md[((kind) == OOT_TGT_BOSS ? NP_PLAY_BOSS_HP : NP_PLAY_ENEMY_HP) + (r)])
    {   /* ((Triforce) the probe (HOS_DEATH_PROBE=1): who hit our Link, as his Life's hit record names them, at each fall of his life */
        static int probe_on = -1;
        static int32_t was = -1;
        if (probe_on < 0) probe_on = getenv("HOS_DEATH_PROBE") != NULL;
        const uint64_t link = probe_on ? oot_link_actor() : 0, lv = link ? life_value(link, 0x1c10) : 0, life = link ? component(link, 0x2b8) : 0;
        const int32_t now_life = lv ? (int32_t)ld32(lv) : -1;
        if (now_life >= 0 && was >= 0 && now_life < was && life && ok(life + LIFE_RECORD, 4 * NPM_RECORD)) {
            uint32_t rec[NPM_RECORD];
            memcpy(rec, GP(life + LIFE_RECORD), sizeof rec);
            uint64_t handle;
            memcpy(&handle, rec, 8);
            const uint64_t a = resolve(handle, rec[REC_HANDLE_ID]);
            const uint64_t np = a && ok(a + 0x20, 8) ? ld64(a + 0x20) : 0;
            char name[64] = "";
            if (np && ok(np, 1))
                for (size_t k = 0; k + 1 < sizeof name && ok(np + k, 1) && (name[k] = *(const char *)GP(np + k)); k++) name[k + 1] = 0;
            hos_log("death probe: Link hit for %d (%d -> %d): attacker %s (handle %#llx id %u, present %u), kind %08x %08x, strength %08x, "
                    "named entry %d", (int)(was - now_life), (int)was, (int)now_life, a ? (name[0] ? name : "(no name)") : "none",
                    (unsigned long long)handle, rec[REC_HANDLE_ID], rec[REC_PRESENT], rec[REC_KIND], rec[REC_KIND + 1],
                    rec[REC_STRENGTH], name[0] ? oot_target_of(name) : -1);
            {   /* (the handle's actor whatever its id; the record's words) */
                const uint64_t ha = handle && ok(handle + 0x40, 0x10) ? ld64(handle + 0x40) : 0, hn = ha && ok(ha + 0x20, 8) ? ld64(ha + 0x20) : 0;
                char nm[64] = "";
                for (size_t k = 0; hn && k + 1 < sizeof nm && ok(hn + k, 1) && (nm[k] = *(const char *)GP(hn + k)); k++) nm[k + 1] = 0;
                hos_log("death probe:   handle's actor %#llx %s (its id %u); record:", (unsigned long long)ha, nm[0] ? nm : "-",
                        handle && ok(handle + 0x48, 4) ? ld32(handle + 0x48) : 0);
                for (int w = 0; w < NPM_RECORD; w += 8)
                    hos_log("death probe:   +%02x: %08x %08x %08x %08x %08x %08x %08x %08x", w * 4, rec[w], rec[w + 1], rec[w + 2], rec[w + 3],
                            w + 4 < NPM_RECORD ? rec[w + 4] : 0, w + 5 < NPM_RECORD ? rec[w + 5] : 0, w + 6 < NPM_RECORD ? rec[w + 6] : 0,
                            w + 7 < NPM_RECORD ? rec[w + 7] : 0);
            }
        }
        was = now_life;
    }
    if (have) {
        players = 1 + __builtin_popcount(hos_netplay_audience());   /* (the others in our map, as the server tells: and us) */
        const uint32_t hp_enemy = row_pct(s[NP_PLAY_ENEMY_HP], md[NP_PLAY_ENEMY_HP], players),
                       hp_boss = row_pct(s[NP_PLAY_BOSS_HP], md[NP_PLAY_BOSS_HP], players);
        for (int i = 0; i < sync.n; i++) {
            const NpmObj *o = &sync.o[i];
            if (!o->actor || o->dead_at || o->away_until) continue;
            if (o->boss == NPB_ROOT && o->r.anim[0] && !npm_wait_anim(o->r.anim)) boss_awake = 1, awake_t = oot_target_of(o->name);
            const int boss = o->boss != NPB_NONE;
            uint32_t hp = boss ? hp_boss : hp_enemy, sp = row_pct(s[boss ? NP_PLAY_BOSS_SPEED : NP_PLAY_ENEMY_SPEED], md[boss ? NP_PLAY_BOSS_SPEED : NP_PLAY_ENEMY_SPEED], players);
            if (thave) {   /* (its own while its Use Override is On; a mini-boss's kind's one set else) */
                const int t = oot_target_of(o->name), kind = t >= 0 ? oot_target_kind(t) : -1;
                if (t >= 0 && (tm[t][OOT_TGT_HP] & OOT_TGT_OVERRIDE)) hp = row_pct(ts[t][OOT_TGT_HP], KIND_MODE(kind, OOT_TGT_HP), players);
                else if (kind == OOT_TGT_MINI) hp = row_pct(mss[OOT_TGT_HP], mmd[OOT_TGT_HP], players);
                if (t >= 0 && (tm[t][OOT_TGT_SPEED] & OOT_TGT_OVERRIDE)) sp = row_pct(ts[t][OOT_TGT_SPEED], KIND_MODE(kind, OOT_TGT_SPEED), players);
                else if (kind == OOT_TGT_MINI) sp = row_pct(mss[OOT_TGT_SPEED], mmd[OOT_TGT_SPEED], players);
            }
            if (o->role == NPM_OWNER && sp != 100 && nc < SCALED_MOST) {   /* (its speed: its controller's forward speed, scaled in host/hos_main.c) */
                const uint64_t ctl = cct_of(o->actor);
                if (ctl) ctls[nc] = ctl, pcts[nc] = sp, nc++;
            }
            /* (and its animations' rate: ours, and a boss copy that takes its owner's verbs (its own actions play the moves); another
               copy is played its owner's animation at its owner's rate, sped up there) */
            if (sp != 100 && !event && ns < SCALED_MOST && (o->role == NPM_OWNER || (o->boss == NPB_ROOT && boss_verbs_take(o->key))))
                sped[ns] = o->actor, sped_keys[ns] = o->key, sped_by[ns] = (float)sp / 100.0f, ns++;
            if (o->role != NPM_OWNER || hp == 100 || n >= SCALED_MOST - 1) continue;
            const uint64_t life = component(o->actor, 0x2b8);
            if (life) lives[n] = life, pct[n] = hp, mul[n] = 0, n++;
        }
        const int drow = boss_awake ? NP_PLAY_BOSS_DAMAGE : NP_PLAY_ENEMY_DAMAGE;
        uint32_t d = row_pct(s[drow], md[drow], players);
        if (thave && awake_t >= 0) {   /* (a boss or mini-boss awake: its own DMG while its Use Override is On, a mini-boss's kind's else) */
            const int kind = oot_target_kind(awake_t);
            if (tm[awake_t][OOT_TGT_DMG] & OOT_TGT_OVERRIDE) d = row_pct(ts[awake_t][OOT_TGT_DMG], KIND_MODE(kind, OOT_TGT_DMG), players);
            else if (kind == OOT_TGT_MINI) d = row_pct(mss[OOT_TGT_DMG], mmd[OOT_TGT_DMG], players);
        }
        for (int t = 0; t < OOT_TARGET_COUNT; t++) {   /* (each named one's DMG, for the hit it makes on our Link: hook S) */
            const int kind = oot_target_kind(t);
            uint32_t own = 0;
            if (thave && (tm[t][OOT_TGT_DMG] & OOT_TGT_OVERRIDE)) own = row_pct(ts[t][OOT_TGT_DMG], KIND_MODE(kind, OOT_TGT_DMG), players);
            else if (thave && kind == OOT_TGT_MINI) own = row_pct(mss[OOT_TGT_DMG], mmd[OOT_TGT_DMG], players);
            __atomic_store_n(&tgt_dmg_pct[t], own, __ATOMIC_RELAXED);
        }
        const uint64_t link = oot_link_actor(), life = link ? component(link, 0x2b8) : 0;   /* (always: a named one's may differ) */
        if (life) lives[n] = life, pct[n] = d, mul[n] = 1, n++;
    }
    hos_netplay_mobs_scale_set(lives, pct, mul, (size_t)n);
    if (have) hos_oot_difficulty_lobby(), hos_oot_enemy_speed_set(ctls, pcts, (size_t)nc);   /* (the Difficulty's own not applied meanwhile) */
    rates_frame(sped, sped_keys, sped_by, ns);
    static int64_t said;
    static uint8_t said_s[6], said_modes[6];
    static int said_players = -1, said_have = -1;
    if (probe && (now - said >= 10000000000LL || have != said_have || players != said_players || (have && (memcmp(s, said_s, 6) || memcmp(md, said_modes, 6))))) {
        said = now, said_have = have, said_players = players, memcpy(said_modes, md, 6);
        if (have) memcpy(said_s, s, 6);
        uint32_t cn[3];
        hos_netplay_mobs_scale_counts(cn);
        if (have)
            hos_log("netplay: scaling: %d player(s) in the map; enemy HP %u%%, damage %u%%, speed %u%%; boss HP %u%%, damage %u%%, speed %u%%; "
                    "%d scaled now (a boss awake: %s); steps scaled %u (%u enemies' cut, %u of our Link's raised); %d sped up (%u speeds scaled; "
                    "%d animation slots at another rate, %u rates written)", players, row_pct(s[0], md[0], players),
                    row_pct(s[1], md[1], players), row_pct(s[2], md[2], players), row_pct(s[3], md[3], players),
                    row_pct(s[4], md[4], players), row_pct(s[5], md[5], players), n, boss_awake ? "yes" : "no",
                    cn[0], cn[1], cn[2], nc, hos_oot_enemy_speed_scaled(), n_rates, rates_written);
        else hos_log("netplay: scaling: none heard from the lobby (the game's own)");
    }
}
/* ((Triforce) a living boss in our map, as the scaling frame saw it in the last second (host/oot_death.c) */
int hos_netplay_boss_here(void) { return __atomic_load_n(&boss_here, __ATOMIC_RELAXED) && hos_now_ns() - __atomic_load_n(&boss_here_at, __ATOMIC_RELAXED) < 1000000000LL; }
void hos_netplay_mobs_frame(Ctx *c, int event, int64_t map, uint32_t scene, unsigned variant) {    static int checked, share, probe, hold_mode = 0;
    if (!checked) {
        checked = 1;
        share = !getenv("HOS_NETPLAY_MOBS") || atoi(getenv("HOS_NETPLAY_MOBS")) != 0;   /* (on unless =0) */
        probe = getenv("HOS_NETPLAY_MOB_PROBE") && atoi(getenv("HOS_NETPLAY_MOB_PROBE")) == 1;
        bosses = !getenv("HOS_NETPLAY_BOSSES") || atoi(getenv("HOS_NETPLAY_BOSSES")) != 0;   /* (on unless =0) */
        if (getenv("HOS_NETPLAY_MOB_HOLD")) hold_mode = atoi(getenv("HOS_NETPLAY_MOB_HOLD"));
        hos_netplay_mobs_watch(share);
        if (share || probe)
            hos_log("netplay: enemies: %s%s%s; the brain hold %s", share ? "shared (HOS_NETPLAY_MOBS=0: not)" : "not shared",
                    probe ? ", probed (HOS_NETPLAY_MOB_PROBE=1)" : "", bosses ? ", the bosses too (HOS_NETPLAY_BOSSES=0: not)" : "",
                    hold_mode == 1 ? "sets the brain skip bit" : hold_mode == 2 ? "clears the brain skip bit" : "off");
    }
    if (!share && !probe) return;
    const int64_t now = hos_now_ns();
    static int64_t ran_at;
    if (c->x[30] == FRAME_RARE_RETURN || (ran_at && now - ran_at < 2000000LL)) return;   /* (once a frame) */
    ran_at = now;
    const int session = share ? hos_netplay_save_session() : 0, self = session ? hos_netplay_objs_self() : 0;
    static int64_t map_was = -1, next_scan, next_step, said_at;
    static int session_was = -1;
    static unsigned walks, dropped;
    if (map != map_was || session != session_was || (uint8_t)self != sync.self) {   /* (another map, join or id) */
        NpmActor let[NPM_MOST];
        const int n = npm_release_all(&sync, let, NPM_MOST);
        if (map == map_was) release(let, n);   /* (the same map: its copies let go; another map's actors went with it) */
        for (int i = 0; map == map_was && i < NPM_SET_COPIES; i++)   /* (the same map: our copies of the others' sets taken away) */
            if (set_copies[i].phase == SC_LIVE && alive(set_copies[i].actor, 1)) call(c, DELETE_FN, set_copies[i].actor, 0);
        memset(set_copies, 0, sizeof set_copies), n_names = 0, n_set_fails = 0;
        n_minions = 0, minions_ours = 0, minion_count = ((uint64_t)(now / 1000000) & 0xffffffffULL) << 8;
        for (int i = 0; map == map_was && i < HATCH_MAKES; i++)   /* (the same map: one asked and not yet taken given up) */
            if (hatch_makes[i].phase == HM_ASKED && hatch_blocks) {
                const uint64_t req = ld64(hatch_blocks + SET_BLOCK * (uint64_t)i + SB_HANDLE);
                if (req && (ld32(req) & 0xffff) == 4) call5(c, DROP_FN, req, 0, 0, 0, 0);
            }
        memset(hatch_makes, 0, sizeof hatch_makes);
        in_dungeon = dungeon_map();
        hos_netplay_mobs_hold_set(NULL, 0, ~0u, 0);
        hos_netplay_mobs_life_forget(), n_lives = 0;
        bv_forget();
        npm_reset(&sync, scene, variant, (uint8_t)self), sync.verbose = probe;
        sync.bosses = bosses;
        if (map != map_was) n_probed = 0, walks = dropped = 0, n_made = n_made_order = 0;
        if (probe) {
            static uint32_t hook_was;
            uint64_t last[8];
            const uint32_t any = hos_netplay_mobs_hold_any(last, 8);
            hos_log("netplay: enemies: %s (scene %08x, variant %u%s%s); the hold's hook ran %u times since the last", map != map_was ? "a new map" : "another join",
                    scene, variant, session ? "" : ", in no lobby", in_dungeon ? ", a dungeon's: each player's set" : "", (unsigned)(any - hook_was));
            hook_was = any;
        }
        map_was = map, session_was = session, next_scan = next_step = now;
    }
    const int paused = oot_paused(), act = !paused && !event;
    static uint64_t held[NPM_HELD_MOST];
    static size_t n_held;
    static uint32_t hold_and = ~0u, hold_or;
    if (paused) {   /* (nothing in the pause menu but the copies kept held) */
        if (session) {
            hos_netplay_mobs_hold_set(held, n_held, hold_and, hold_or);
            hos_netplay_mobs_life_set(lives, life_die, (size_t)n_lives);
        }
        if (!session || now < next_step) return;
    }
    if (session) {   /* (the deletes the game asked for, and the network's events of this map) */
        uint64_t gone[64];
        for (size_t got; (got = hos_netplay_mobs_deletes(gone, 64));)
            for (size_t i = 0; i < got; i++) npm_deleted(&sync, gone[i], now);
        static uint8_t ev[NP_MAX_PAYLOAD];
        uint8_t sender = 0;
        unsigned kind = 0;
        size_t count;
        for (int k = 0; k < 256 && (count = hos_netplay_objs_in(session, scene, variant, &sender, &kind, ev, sizeof ev)); k++)
            npm_event(&sync, sender, kind, (unsigned)count, ev, now);
    }
    const uint64_t link = oot_link_actor();
    if (now >= next_step) {   /* (20 times a second: the reads, the walk 4 times a second, the rules' step) */
        next_step += STEP_NS;
        if (next_step < now) next_step = now + STEP_NS;
        if (!paused && (session || probe) && now >= next_scan) {
            next_scan = now + SCAN_NS;
            static uint64_t actors[WALK_MOST];
            int n = 0;
            walks++;
            if (!walk(actors, WALK_MOST, &n)) dropped++;
            else {
                static Fresh fresh[NPB_MOST];
                int n_fresh = 0;
                if (session) npm_walk_begin(&sync);
                for (int i = 0; i < n_probed; i++) probed[i].seen = 0;
                for (int k = 0; k < n; k++) {
                    const uint64_t a = actors[k];
                    char name[NPM_NAME];
                    if (!enemy(a, name, sizeof name)) {
                        int mk;
                        if (session && bosses && in_dungeon && (mk = npb_set_minion(name)) >= 0 && !set_copy_actor(a)) {
                            int fresh = 0, from_hatch = 0;
                            const uint64_t h = hash_of(a), placed = !h || h == ~0ULL ? minion_ours(a, mk, &fresh, &from_hatch) : 0;   /* (one our game made: ours) */
                            if (placed) {
                                NpmRead r;
                                read_enemy(a, &r);
                                r.maker = (uint8_t)self, r.placed = placed;
                                npm_walk_seen(&sync, npm_set_key(placed, (uint8_t)self), a, name, &r, now);
                                if (probe) probe_seen(a, name, placed, &r);
                                if (fresh && !from_hatch && minion_boss_ours(name)) {   /* (our boss's: every other game near makes one of its own) */
                                    NpHatch e;
                                    memset(&e, 0, sizeof e);
                                    e.minion = (uint8_t)mk, memcpy(e.pos, r.pos, sizeof e.pos);
                                    hatch_said += hos_netplay_hatch_out(session, scene, variant, &e);
                                }
                            }
                        }
                        continue;
                    }
                    const int boss = bosses ? npb_kind(name) : NPB_NONE;
                    uint64_t key = hash_of(a);
                    NpmRead r;
                    if (boss == NPB_PART && (!key || key == ~0ULL) && !(key = made_key(a, name))) {   /* (a new part with no placement: keyed below) */
                        if (n_fresh < NPB_MOST) {
                            Fresh *f = &fresh[n_fresh++];
                            f->actor = a, f->x = ldf(a + 0x31c), f->z = ldf(a + 0x324);
                            if (!isfinite(f->x)) f->x = 0.0f;
                            if (!isfinite(f->z)) f->z = 0.0f;
                            snprintf(f->name, sizeof f->name, "%s", name);
                        }
                        continue;
                    }
                    if (!key || key == ~0ULL) continue;
                    read_enemy(a, &r);
                    if (!r.has_life && !boss) continue;
                    name_seen(key, name, now);
                    const uint64_t placed = key;
                    if (session && in_set(name, a, boss)) r.maker = (uint8_t)self, r.placed = key, key = npm_set_key(key, (uint8_t)self);   /* (ours in our set) */
                    if (session) npm_walk_seen(&sync, key, a, name, &r, now);
                    if (probe) probe_seen(a, name, placed, &r);
                }
                qsort(fresh, (size_t)n_fresh, sizeof *fresh, fresh_order);
                for (int f = 0; f < n_fresh; f++) {   /* (keyed in that order: every game that made them alike gives the same keys) */
                    const uint64_t key = made_new(&fresh[f], scene);
                    NpmRead r;
                    if (!key) continue;
                    read_enemy(fresh[f].actor, &r);
                    if (session) npm_walk_seen(&sync, key, fresh[f].actor, fresh[f].name, &r, now);
                    if (probe) probe_seen(fresh[f].actor, fresh[f].name, key, &r);
                }
                if (bosses) made_walked(), minions_walked();
                for (int i = 0; session && i < NPM_SET_COPIES; i++) {   /* (our copies of the others' set enemies, on no placement) */
                    SetCopy *k = &set_copies[i];
                    if (k->phase != SC_LIVE) continue;
                    const int up = alive(k->actor, 1);
                    if (up && !k->present) k->present = 1, k->actor_id = ld32(k->actor + 0x458);
                    if (!up || ld32(k->actor + 0x458) != k->actor_id) {
                        if (!k->present && now - k->made_at < SET_COMING_NS) continue;   /* (not present yet: a second at most) */
                        const uint64_t lv = up ? life_value(k->actor, 0x1c10) : 0;
                        if (!k->dying && !(lv && (int32_t)ld32(lv) <= 0)) npm_set_lost(&sync, k->key);   /* (gone in our game, not by its death) */
                        k->phase = SC_FREE;
                        continue;
                    }
                    NpmRead r;
                    read_enemy(k->actor, &r);
                    k->dying = r.has_life && r.life <= 0;
                    if (npb_minion_of(k->placed) < 0 && !placed_here(k->placed, now, SET_ROOM_NS)) {   /* (our own of its placement long off our walk: its room left behind) */
                        call(c, DELETE_FN, k->actor, 0);
                        npm_set_lost(&sync, k->key);
                        k->phase = SC_FREE;
                        continue;
                    }
                    r.maker = k->maker, r.placed = k->placed;
                    npm_walk_seen(&sync, k->key, k->actor, k->name, &r, now);
                }
                if (session) npm_walk_end(&sync, now);
                for (int i = 0; i < n_probed;) {   /* (gone: two walks in a row missed it) */
                    if (!probed[i].seen && ++probed[i].missed >= NPM_MISSED) {
                        hos_log("netplay: enemies: %s 0x%016llx gone (life %d)", probed[i].name, (unsigned long long)probed[i].key, (int)probed[i].life);
                        probed[i] = probed[--n_probed];
                        continue;
                    }
                    i++;
                }
            }
        } else if (!paused && session)   /* (between walks: the ones we own or copy) */
            for (int i = 0; i < sync.n; i++) {
                const NpmObj *o = &sync.o[i];
                NpmRead r;
                if (o->role == NPM_NONE || o->away_until || !is_enemy(o->actor, o->key, 1)) continue;
                read_enemy(o->actor, &r);
                if (probe && o->role == NPM_COPY)   /* (how far its own frame took a copy from where we put it: the hold's work) */
                    for (int k = 0; k < shown.n_show; k++) {
                        if (shown.show[k].key != o->key) continue;
                        const float dx = r.pos[0] - shown.show[k].pos[0], dy = r.pos[1] - shown.show[k].pos[1], dz = r.pos[2] - shown.show[k].pos[2];
                        const float d = sqrtf(dx * dx + dy * dy + dz * dz);
                        if (isfinite(d)) off_sum += d, off_n++, off_max = d > off_max ? d : off_max;
                        break;
                    }
                if (r.has_life || o->boss) npm_read(&sync, i, &r, now);   /* (a boss's with no life: its pose alone) */
            }
        if (session) {
            uint8_t status = (uint8_t)((paused ? NP_PLAYER_PAUSED : 0) | (event ? NP_PLAYER_EVENT : 0));
            const uint64_t lv = !paused && link ? life_value(link, 0x1c10) : 0;
            if (lv && (int32_t)ld32(lv) <= 0) status |= NP_PLAYER_DEAD;
            for (int i = 0; i < n_lives; i++) {   /* (what hook S cut off our hits on a boss's copy: ours, to its owner) */
                const int32_t cut = hos_netplay_mobs_life_cut(lives[i]);
                if (cut > 0) npm_life_cut(&sync, life_keys[i], cut, now);
            }
            npm_tick(&sync, now, status, act, &out);
            if (out.here) hos_netplay_objs_here(session, scene, variant, out.status, out.here_e, (size_t)out.n_here);
            if (out.n_group) hos_netplay_objs_group(session, scene, variant, out.group_e, (size_t)out.n_group);   /* (after its HERE) */
            if (out.n_samples) hos_netplay_objs_out(session, NP_EV_OBJ_SAMPLE, scene, variant, out.samples, (size_t)out.n_samples);
            if (out.n_states) hos_netplay_objs_out(session, NP_EV_OBJ_STATE, scene, variant, out.states, (size_t)out.n_states);
            if (out.n_removes) hos_netplay_objs_out(session, NP_EV_OBJ_REMOVE, scene, variant, out.removes, (size_t)out.n_removes);
            if (out.boss_died[0]) {   /* ((Triforce) our boss beaten: its dungeon's clearing told to the whole lobby) */
                void hos_netplay_say_cleared(int target);
                const int t = oot_target_of(out.boss_died);
                if (t >= 0) hos_netplay_say_cleared(t);
            }
            if (out.n_damages) hos_netplay_objs_out(session, NP_EV_OBJ_DAMAGE, scene, variant, out.damages, (size_t)out.n_damages);
            for (int i = 0; i < out.n_life; i++) life_change(&out.life[i], link, now, probe);
            for (int i = 0; i < out.n_deletes; i++)   /* (copies their owner saw die, still here after the grace; one killed before we
                                                         came at once: present or asleep, as a break is taken away; our copy of
                                                         another's set enemy, its set gone) */
                if (is_enemy(out.deletes[i].actor, out.deletes[i].key, 1)) call(c, DELETE_FN, out.deletes[i].actor, 0), set_copy_drop(out.deletes[i].actor);
            if (act && in_dungeon) set_copies_step(c, now, probe), hatch_step(c, session, scene, now, probe);
        }
    }
    if (session && !paused) {   /* (each frame: the copies placed, played and held; those let go) */
        npm_frame(&sync, now, &shown);
        if (bosses) boss_verbs_frame(c, session, event, scene, variant, now, probe);
        scaling_frame(event, now, probe);
        release(shown.release, shown.n_release);
        int plays = PLAYS_A_FRAME;
        n_held = 0;
        for (int i = 0; i < shown.n_show; i++) {
            const NpmShow *w = &shown.show[i];
            if (!is_enemy(w->actor, w->key, 0)) continue;
            if (!event) {
                if (!boss_waits_here(w, now)) {
                    put_pose(c, w);
                    if (plays && put_play(c, w, now)) plays--, plays_put++;
                }
            } else
                own_read(w, now);
            const uint64_t bsa = component(w->actor, 0xb0);
            if (n_held < NPM_HELD_MOST && bsa && ok(bsa + 0xc4, 2)) held[n_held++] = bsa;
        }
        hold_and = hold_mode == 2 ? ~1u : ~0u, hold_or = hold_mode == 1 ? 1u : 0u;
        if (hold_mode != 1 && hold_mode != 2) n_held = 0;
        hos_netplay_mobs_hold_set(held, n_held, hold_and, hold_or);
        lives_publish();
    }
    char notes[NPM_NOTES][NPM_NOTE];
    const int nn = npm_take_notes(&sync, notes, NPM_NOTES);
    for (int i = 0; i < nn; i++) hos_log("netplay: enemies: %s", notes[i]);
    if (probe && now - said_at > 10000000000LL) {
        said_at = now;
        int ours = 0, copies = 0, asked = 0, skip_ours = 0, skip_copies = 0;
        for (int i = 0; i < sync.n; i++) {
            const NpmObj *o = &sync.o[i];
            ours += o->role == NPM_OWNER, copies += o->role == NPM_COPY;
            const uint64_t bsa = o->role != NPM_NONE && is_enemy(o->actor, o->key, 1) ? component(o->actor, 0xb0) : 0;
            const int skip = bsa && ok(bsa + 0xc4, 2) && (ld8(bsa + 0xc4) & 1u);   /* (its game's own brain skip bit, as read now) */
            skip_ours += o->role == NPM_OWNER && skip, skip_copies += o->role == NPM_COPY && skip;
        }
        for (size_t i = 0; i < n_held; i++) asked += (ld8(held[i] + 0xc4) & 1u) == (hold_mode == 1 ? 1u : 0u);
        hos_log("netplay: enemies: %d read, %d followed (%d ours, %d copies, %d shown, %d held, the brain skip bit as asked on %d; "
                "%u holds made of %u held calls; the bit set on %d of ours, %d of the copies); %u walks, %u dropped as the list changed",
                n_probed, sync.n, ours, copies, shown.n_show, (int)n_held, asked, (unsigned)hos_netplay_mobs_held_calls(),
                (unsigned)hos_netplay_mobs_held_seen(), skip_ours, skip_copies, walks, dropped);
        if (session && (off_n || plays_put))   /* (the hold at work: small offsets, few plays put back over the copies' own) */
            hos_log("netplay: enemies: the copies' own frames took them %.3f m on average from where they were put (%.3f m at most, "
                    "%u reads); %u plays put on them", off_n ? off_sum / (float)off_n : 0.0f, off_max, off_n, plays_put);
        if (n_held || !session) {   /* (the hold's hook: does it run, and for which components: ours among them?) */
            uint64_t last[8];
            const uint32_t any = hos_netplay_mobs_hold_any(last, 8);
            hos_log("netplay: enemies: the hold's hook ran %u times; lately for %llx %llx %llx %llx; ours held %llx %llx %llx",
                    (unsigned)any, (unsigned long long)last[0], (unsigned long long)last[1], (unsigned long long)last[2],
                    (unsigned long long)last[3], (unsigned long long)(n_held ? held[0] : 0), (unsigned long long)(n_held > 1 ? held[1] : 0),
                    (unsigned long long)(n_held > 2 ? held[2] : 0));
        }
        off_sum = off_max = 0.0f, off_n = 0, plays_put = 0;
        if (session)
            hos_log("netplay: enemies: sent %u samples, %u states, %u deaths, %u hits (%u stuns, %u cut by the Life step); %u hits given us; "
                    "%u replays, %u raises, %u kills, %u deletes, %u takeovers, %u late dropped, %u HERE; %u events found no room",
                    sync.counts.samples, sync.counts.states, sync.counts.removes, sync.counts.damages, sync.counts.stuns, sync.counts.cuts,
                    sync.counts.damages_in, sync.counts.replays, sync.counts.raises, sync.counts.kills, sync.counts.deletes,
                    sync.counts.takeovers, sync.counts.stale, sync.counts.heres, hos_netplay_objs_lost());
        if (session && bosses) {
            uint32_t lc[7];
            hos_netplay_mobs_life_counts(lc);
            hos_log("netplay: enemies: the Life step's hooks: %u steps seen; %d copies' Lives held now; %u held at 1, %u killed and %u "
                    "finished as their owner's died, %u past their stops, %u revives skipped (%u again)", lc[0], n_lives, lc[1], lc[2],
                    lc[3], lc[4], lc[5], lc[6]);
        }
        if (session && in_dungeon) {
            int live = 0, asked = 0, ours = 0;
            for (int i = 0; i < NPM_SET_COPIES; i++) live += set_copies[i].phase == SC_LIVE, asked += set_copies[i].phase == SC_ASKED;
            for (int i = 0; i < sync.n; i++) ours += sync.o[i].maker == sync.self;
            hos_log("netplay: enemies: a dungeon's sets: %d of ours; our copies of the others' %d now (%d asked), %u made, %u not made; "
                    "a boss's hatchlings of ours %d now (%u listed since the map came); hatches said %u, heard %u: %u made here, %u not, %u too far", ours, live, asked,
                    set_made, set_failed, n_minions, minions_ours, hatch_said, hatch_heard, hatch_made, hatch_failed, hatch_far);
        }
    }
}
