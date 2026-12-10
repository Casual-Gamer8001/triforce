/* SPDX-License-Identifier: GPL-3.0-or-later
   ((Triforce) NetPlay, breaks) The rocks, boulders and cracked walls of a map broken in one game are broken in the other games
   of the same map too (the same scene and variant: netplay_proto.h np_place), whatever broke them (a bomb, another player's
   bomb's copy, the hammer, a bombchu), and given to a player who comes into the map later while anyone who saw them break is
   still in it (Amber, 12-07).
   A breakable: an actor named as one (BREAKABLES: Obj_BrokenRock_A_01, Death Mountain Trail's boulder, WallCrack, a lifted
   rock), with a placement (its hash, [+0x3d8] + 0x88: the map's Banc instance, the same in every game; ~0 one the game made
   itself, never shared). Broken: its life seen at 0 or below (read each frame: a rock a copy's blast broke was gone within a
   quarter second, the lab, 12-07), told a second later when every walk since still finds most of the map's actors (a map
   going away frees its actors: their lives may read 0 then). Gone from the list with its life above 0 is no break: the
   map's actors go before its name changes (the lab, 12-07: Kokiri Forest's eight rocks Link can lift were taken for breaks
   as Link left for Death Mountain Trail), and the game unloads and lifts things too. One with no life (Death Mountain Trail's
   boulder) is watched but never told: what breaks it is still to be found.
   Each game sends the breaks it saw (NP_EV_BREAK: NpObjs, then the keys), keeps the map's broken keys (its own and the
   others'), takes away any actor of those keys it has (the game's own delete, as a shot's copy is taken away: a life
   written 0 left two cracked walls and a rock standing, the lab, 12-08: the game breaks them on a hit alone; one with no
   life is left, and said), and sends the whole list again a second after another player comes into its scene
   (host/netplay.c hos_netplay_audience). One broken by a bomb while we watch breaks here the game's own way, blast and
   pieces, as the bomb's copy blows beside it (host/netplay_shots.c) before the word comes; the word takes away the rest
   (a newcomer's, the hammer's), with no pieces. All of it forgotten with the map: when nobody is left in it, its breaks
   come back as the game brings them back (the permanent ones are the save's flags, host/netplay_save.c).
   On the game's thread from the frame's head (host/netplay_puppet.c hos_netplay_frame, after the shots): the lives read each
   frame, the walk 4 times a second by the clock; nothing in the pause menu, no walk nor break put while an event plays (the
   words are kept). HOS_NETPLAY_BREAKS=0 keeps them (shared unless so); HOS_NETPLAY_BREAK_PROBE=1 logs the map's breakables,
   each break seen, told or not, heard, put, the lists given, and each breakable gone with its life above 0. */
#include "hos.h"
#include "netplay_proto.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int oot_paused(void);                 /* host/radial_menu_game.c */
int hos_netplay_save_session(void);   /* host/netplay.c */
int hos_netplay_objs_self(void);
uint32_t hos_netplay_audience(void);
int hos_netplay_breaks_out(int session, uint32_t scene, unsigned variant, const NpBreak *e, size_t n);
size_t hos_netplay_breaks_in(int session, uint32_t scene, unsigned variant, uint8_t *sender, NpBreak *out, size_t cap);

#define MANAGER_AT 0x84eb1888ULL
#define LISTS 0x118
#define LIST_HEAD 0x670
#define LIST_COUNT 0x10
#define NODE_OWNER 0x10
#define ACTOR_NODE 0x538
#define WALK_MOST 8192
#define ACTOR_VTABLE 0x84b45e18ULL   /* (main+0x4b25e18) */
#define FRAME_RARE_RETURN 0x80706ddcULL   /* (the frame head's second caller's return, main+0x6e6ddc) */
#define ACTOR_ID 0x458
#define LIFE 0x2b8
#define DELETE_FN 0x800c6490ULL
#define SCAN_NS 250000000LL      /* (the walk, 4 times a second) */
#define CONFIRM_NS 1000000000LL  /* (a break seen told this long after, when every walk since finds most of the map's actors) */
#define LIST_AFTER_NS 1000000000LL   /* (a newcomer given the list this long after it came: its map's actors made by then) */
#define WATCH_MOST 256
#define KEYS_MOST 512

/* (the breakables, by their names: what a bomb or the hammer breaks and the game brings back with the map) */
static const char *const BREAKABLES[] = {"BrokenRock", "CrackWall", "WallCrack", "CrackFloor", "BreakWall", "LiftRock"};

static int ok(uint64_t a, uint64_t n) { return a >= 0x10000 && hos_guest_range(a, n); }
static uint64_t ld64(uint64_t a) { return ok(a, 8) ? *(const uint64_t *)GP(a) : 0; }
static uint32_t ld32(uint64_t a) { return ok(a, 4) ? *(const uint32_t *)GP(a) : 0; }
static uint8_t ld8(uint64_t a) { return ok(a, 1) ? *(const uint8_t *)GP(a) : 0; }

/* a game function called with x0, from a frame of its own below ours (host/netplay_shots.c call5) */
static void call1(Ctx *c, uint64_t fn, uint64_t x0) {
    const A64Fn f = a64_lookup(fn);
    if (!f) return;
    const Ctx saved = *c;
    const uint64_t sp = (c->x[31] - 0x200) & ~15ULL;
    for (int i = 0; i < 4; i++) recomp_store64_sp(c, sp + 8 * (uint64_t)i, 0);
    c->x[31] = sp;
    c->x[0] = x0, c->x[1] = c->x[2] = c->x[3] = c->x[4] = c->x[5] = c->x[6] = c->x[7] = 0;
    f(c);
    *c = saved;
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
static int breakable(const char *name) {
    for (size_t i = 0; i < sizeof BREAKABLES / sizeof *BREAKABLES; i++)
        if (strstr(name, BREAKABLES[i])) return 1;
    return 0;
}
static uint64_t key_of(uint64_t actor) {   /* (its placement's hash; 0 or ~0 none: made by the game itself) */
    const uint64_t p = ld64(actor + 0x3d8), k = p ? ld64(p + 0x88) : 0;
    return k == ~0ULL ? 0 : k;
}
static uint64_t life_at(uint64_t actor) {   /* (its life's s32, 0 none) */
    const uint64_t comps = ld64(actor + 0x270), life = comps ? ld64(comps + LIFE) : 0, v = life ? ld64(life + 0x1c10) : 0;
    return v && ok(v + 8, 4) ? v + 8 : 0;
}
/* (the actor watched, still on the list: its own node, an actor's vtable, its id; going away (+0x2c 7 to 11) too, as one that
   broke is) */
static int on_list(uint64_t a, uint32_t id) {
    return a && ld64(a + ACTOR_NODE + NODE_OWNER) == a && ld64(a) == ACTOR_VTABLE && ld32(a + ACTOR_ID) == id;
}
static int present(uint64_t a) {   /* (present or asleep: not going away) */
    const uint32_t st = ld32(a + 0x2c);
    return st == 4 || st == 6;
}

typedef struct {
    uint64_t actor, key;
    uint32_t actor_id;
    int32_t life_was;   /* (its life as last read above 0; -1: it has none) */
    uint8_t put;        /* (broken here by the network's word: its break is not ours to tell) */
    uint8_t broke;      /* (0 not; 1 its life seen at 0 or below, to be told; 2 told, or not to be) */
    int baseline;       /* (the map's actors at the last walk before its break) */
    int64_t broke_at;
    char name[48];
} Watched;
static Watched watched[WATCH_MOST];
static int n_watched, walked_n;   /* (walked_n: the last whole walk's actors) */
static uint64_t broken[KEYS_MOST];
static int n_broken;
static NpBreak pending[KEYS_MOST];   /* (ours to send at the next step) */
static int n_pending;
static unsigned seen_n, heard_n, put_n, lists_n, no_life_n, fell_n, went_n;

static int is_broken(uint64_t key) {
    for (int i = 0; i < n_broken; i++)
        if (broken[i] == key) return 1;
    return 0;
}
/* a key broken in this map (1: new to us) */
static int add_broken(uint64_t key) {
    if (!key || is_broken(key) || n_broken == KEYS_MOST) return 0;
    broken[n_broken++] = key;
    return 1;
}
static void queue(uint64_t key, uint8_t flags) {
    if (n_pending == KEYS_MOST) return;
    memset(&pending[n_pending], 0, sizeof pending[n_pending]);
    pending[n_pending].key = key, pending[n_pending].flags = flags, n_pending++;
}

/* another player's word: the map's keys broken in their game (a break seen there, or their list given again) */
static void hear(uint8_t sender, const NpBreak *e, size_t n, int probe) {
    for (size_t i = 0; i < n; i++)
        if (add_broken(e[i].key)) {
            heard_n++;
            if (probe)
                hos_log("netplay: breaks: player %u says %016llx is broken%s", sender, (unsigned long long)e[i].key,
                        e[i].flags & NP_BREAK_LISTED ? " (its list)" : "");
        }
}

/* each frame: the watched breakables' lives; one at 0 or below broke (to be told once the walks agree, step), or was broken by
   the network's word (put: not ours to tell) */
static void poll(int64_t now) {
    for (int i = 0; i < n_watched; i++) {
        Watched *w = &watched[i];
        if (w->broke || w->life_was < 0 || !on_list(w->actor, w->actor_id)) continue;
        const uint64_t l = life_at(w->actor);
        if (!l) continue;
        const int32_t v = *(const int32_t *)GP(l);
        if (v > 0) w->life_was = v;
        else w->broke = w->put ? 2 : 1, w->broke_at = now, w->baseline = walked_n;
    }
}

/* the walk: the map's breakables watched, the ones the others broke taken away here, the breaks seen told (a second on, when
   every walk since found most of the map's actors), the ones gone let go */
static void step(Ctx *c, const uint64_t *actors, int n, int64_t now, int probe, int fresh) {
    for (int j = 0; j < n; j++) {
        const uint64_t a = actors[j];
        char name[48];
        name_of(a, name, sizeof name);
        if (!name[0] || !breakable(name)) continue;
        const uint64_t key = key_of(a);
        if (!key) continue;
        const uint32_t id = ld32(a + ACTOR_ID);
        Watched *w = NULL;
        for (int i = 0; i < n_watched && !w; i++)
            if (watched[i].actor == a && watched[i].actor_id == id) w = &watched[i];
        const uint64_t l = life_at(a);
        const int32_t v = l ? *(const int32_t *)GP(l) : -1;
        if (!w) {
            if (n_watched == WATCH_MOST || (l && v <= 0)) continue;   /* (one breaking already: no break of ours) */
            w = &watched[n_watched++];
            memset(w, 0, sizeof *w);
            w->actor = a, w->key = key, w->actor_id = id, w->life_was = l ? v : -1, snprintf(w->name, sizeof w->name, "%s", name);
            if (probe && fresh) {
                float p[3] = {0, 0, 0};
                if (ok(a + 0x31c, 12)) memcpy(p, GP(a + 0x31c), sizeof p);
                hos_log("netplay: breaks: the map has %s %016llx at %.2f %.2f %.2f%s", name, (unsigned long long)key, p[0], p[1], p[2],
                        l ? "" : " (no life)");
            }
        }
        if (!w->put && !w->broke && is_broken(key) && present(a)) {   /* (broken in another's game: taken away here) */
            w->put = 1;
            if (l && v > 0) {
                call1(c, DELETE_FN, a);
                put_n++;
                if (probe) hos_log("netplay: breaks: %s %016llx broken here: taken away", name, (unsigned long long)key);
            } else if (!l) {
                no_life_n++;
                if (probe) hos_log("netplay: breaks: %s %016llx has no life: left as it is here", name, (unsigned long long)key);
            }
        }
    }
    for (int i = 0; i < n_watched; i++) {
        Watched *w = &watched[i];
        if (w->broke == 1 && n * 10 < w->baseline * 6) {   /* (the map's actors fell away since: it is going, its lives read 0) */
            w->broke = 2, fell_n++;
            if (probe)
                hos_log("netplay: breaks: %s %016llx not told: the map's actors %d -> %d since its life read 0", w->name,
                        (unsigned long long)w->key, w->baseline, n);
        } else if (w->broke == 1 && now - w->broke_at >= CONFIRM_NS) {
            w->broke = 2;
            if (add_broken(w->key)) {
                queue(w->key, 0), seen_n++;
                if (probe) hos_log("netplay: breaks: %s %016llx broke here (its life %d -> 0)", w->name, (unsigned long long)w->key, (int)w->life_was);
            }
        }
        if (w->broke == 1 || on_list(w->actor, w->actor_id)) continue;
        if (!w->broke && !w->put && w->life_was >= 0) {   /* (gone with its life above 0: the map going, an unload, no break) */
            went_n++;
            if (probe)
                hos_log("netplay: breaks: %s %016llx went with its life at %d: not a break", w->name, (unsigned long long)w->key, (int)w->life_was);
        }
        watched[i--] = watched[--n_watched];
    }
    walked_n = n;
}
static void forget_map(void) { n_watched = 0, walked_n = 0; }   /* (another map: its actors went with the old one) */

/* host/netplay_puppet.c, the game's thread, once a frame while Link is in a steady map (event: one plays; map: when that map
   began; scene and variant: its place's np_scene_id, the map's np_place) */
void hos_netplay_breaks_frame(Ctx *c, int event, int64_t map, uint32_t scene, unsigned variant) {
    static int checked, share, probe;
    if (!checked) {
        checked = 1;
        share = !getenv("HOS_NETPLAY_BREAKS") || atoi(getenv("HOS_NETPLAY_BREAKS")) != 0;   /* (on unless =0) */
        probe = getenv("HOS_NETPLAY_BREAK_PROBE") && atoi(getenv("HOS_NETPLAY_BREAK_PROBE")) == 1;
        if (share) hos_log("netplay: breaks: a map's broken rocks and walls shared (HOS_NETPLAY_BREAKS=0: not)%s", probe ? ", probed" : "");
    }
    if (!share) return;
    const int64_t now = hos_now_ns();
    static int64_t ran_at;
    if (c->x[30] == FRAME_RARE_RETURN || (ran_at && now - ran_at < 2000000LL)) return;   /* (once a frame) */
    ran_at = now;
    const int session = hos_netplay_save_session(), self = session ? hos_netplay_objs_self() : 0;
    static int64_t map_was = -1, next_scan, list_at, said_at;
    static int session_was = -1, fresh;
    static uint32_t audience_was;
    if (map != map_was || session != session_was) {   /* (another map or join: its breaks forgotten) */
        if (map != map_was) forget_map(), fresh = 1;
        n_broken = n_pending = 0, list_at = 0, audience_was = 0;
        map_was = map, session_was = session, next_scan = now;
    }
    if (self) {   /* (the others' words of this map: kept in the pause menu too) */
        NpBreak in[NP_BREAKS_EVENT_MOST];
        uint8_t sender = 0;
        size_t got;
        for (int k = 0; k < 64 && (got = hos_netplay_breaks_in(session, scene, variant, &sender, in, NP_BREAKS_EVENT_MOST)); k++)
            if (sender != (uint8_t)self) hear(sender, in, got, probe);
        const uint32_t aud = hos_netplay_audience(), came = aud & ~audience_was & ~(1u << self);
        if (came && n_broken) list_at = now + LIST_AFTER_NS;   /* (another came into our scene: our list, a second on) */
        audience_was = aud;
        if (list_at && now >= list_at) {
            list_at = 0, lists_n++;
            for (int i = 0; i < n_broken; i++) queue(broken[i], NP_BREAK_LISTED);
            if (probe) hos_log("netplay: breaks: a player came into the map: our list of %d given", n_broken);
        }
    }
    if (!oot_paused()) {
        poll(now);
        if (!event && now >= next_scan) {
            next_scan = now + SCAN_NS;
            static uint64_t actors[WALK_MOST];
            int n = 0;
            if (walk(actors, WALK_MOST, &n)) step(c, actors, n, now, probe, fresh), fresh = 0;
        }
    }
    if (n_pending) {
        if (self) hos_netplay_breaks_out(session, scene, variant, pending, (size_t)n_pending);
        n_pending = 0;
    }
    if (probe && now - said_at >= 10000000000LL) {
        said_at = now;
        hos_log("netplay: breaks: %d watched, %d broken in this map (%u told from here, %u not as the map's actors fell, %u gone with "
                "their life above 0, %u heard, %u broken here by word, %u with no life), %u lists given", n_watched, n_broken, seen_n,
                fell_n, went_n, heard_n, put_n, no_life_n, lists_n);
    }
}
