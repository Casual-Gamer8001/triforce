/* SPDX-License-Identifier: GPL-3.0-or-later
   ((Triforce) NetPlay, the enemies' rules) What each game does with a map's shared enemies (netplay_proto.h NP_EV_OBJ_*),
   with no game memory and no system call, so a test drives it alone (tests/test_netplay_mobs.py: time is given, in ns).
   host/netplay_mobs.c reads the game and does what these say; host/netplay.c carries the events.

   Ported from Squadala's co-op mod (github.com/daurosk/oot-remake-multiplayer, lichii/hook/coop_objects_sync.{h,cpp}: its
   Tick, Apply, Flush, Lower, Poses, Holds and Plays; coop_objects.cpp's NewHits; coop_hit_taken.h; docs/objects.md;
   GPL-3.0-or-later): its first version's part, the placed enemies.

   - An enemy is its placement's hash (NpObj kind 0), the same in every game of its map (the scene and the variant).
   - Its owner is the server's word (OWNER, from NP_SERVER_ID alone): ours (our game runs it and samples it), another's
     (ours is a copy that follows its samples) or nobody's (not decided yet, or an old server that never names one: ours
     runs as it would alone). An older epoch is late and dropped (SAMPLE: only the owner's, at its epoch); an enemy off our
     walk takes its owner with it (the server starts a forgotten one at epoch 0 again).
   - The owner samples it 20 times a second while it moves, turns, or changes animation, life or state; once a second still.
   - A copy is shown its owner's place 100 ms late, between the two samples around then (samples that came together are
     taken 20 ms apart), carried on by the last velocity 150 ms at most past the last, let go 2.5 s after it; its animation
     the owner's slot 0 (not the owner's LOD stand-in nor a hide), its frame run on as late; held (its brain) while shown, and
     never while it dies here. Its life follows the owner's: lower at once (the hit replayed through its game, one at a
     time, asked again after 400 ms untaken), higher only with no hit of ours in flight (1 s after our DAMAGE; written up,
     never above its most, once a second at most). Our replay's take is told from our game's own hits by the copy the Life
     step keeps of the record it took last (its fingerprint: the game side makes ours differ from the one there).
   - A fall of a copy's life that is not our replay is our hit: summed 100 ms from the first, then DAMAGE to its owner, with
     the record this game's Life step took; the owner replays it as its own hit. A kill of ours the owner's samples do not
     show is sent again (twice at most, 5 s).
   - Our own enemy's life read falling to 0 is its death: REMOVE dead, once (an enemy first read at 0 never dies so). Another's
     REMOVE dead (its owner's, a late kill relayed) makes it nobody's and kills ours (the lethal hit replayed: the game's own
     death, drop and room counters); still here 3 s on, it is deleted. One whose REMOVE dead comes before any owner or sample
     of it was killed before we came (the server keeps a map's dead while anyone is in it and gives them to whoever lists
     them later): it is taken away at once, as the breaks are (host/netplay_breaks.c), with no death or drop of its own
     (Amber, 12-10: a late joiner saw it come and die; 12-11: "u werent there for the drop"); a boss's or a part's is killed
     as before (its own death ends its room), and so is one a locked room counts (NpmRead.counted: an Obj_EnemyCounter names
     it, host/netplay_mob_counted.h), so the counter counts it and the room stays cleared.
   - HERE lists what we follow (awake, in a fight: a change of life or a hit within 12 s) and our status, on a change (twice a
     second at most; our status at once) and every 2 s; one off the walk two walks in a row, alive, owned and with no delete
     asked is away: listed 2 s more (or it comes back as it was). One the game asked to delete is gone at its first miss. The
     dead are never listed (the game side says a death before the HERE that drops it).
   - ASK: our STATE at once (its life with every hit given to us in it). A new owner takes over from the STATE it was given:
     the lower life of the two (our hit not sent yet taken off), its own place, its own brain; a hit of ours that crossed the
     hand-over (DAMAGE back from the server) is taken within 2 s when its old owner's life was the one taken.
   - The bosses (HOS_NETPLAY_BOSSES=1: NpmSync.bosses; host/netplay_bosses.h, Squadala's boss rules): a boss and the parts its
     game made as it loaded are followed as the placed enemies are (with no life too), a boss flagged NP_OBJ_BOSS in HERE.
     Each walk groups them (npb_group: a part's root); GROUP goes right after HERE, with every HERE and when a part's root
     changed (one linked before and on its own now: once, itself its root). Never for a boss or a part: a kill of ours sent
     again, a life written up, a delete from outside while its boss is here and alive (Squadala's Barinade crash:
     HeldByItsBoss, coop_objects_sync.cpp 1759-1774, 3363-3377; a boss itself is never deleted so: its own death ends it);
     its owner's death is given through its game once. A boss's minions stay each game's own.
     A boss's or a part's copy is held by its game's own Life step (npm_lives; host/netplay_mobs_hooks.c, the hooks S, P and R
     of nx2/oot_enemies.py; Squadala's HeldLifeStep, PassStops and KeptDeaths): it never dies of its own hits, what the step
     cut of a killing hit is ours (npm_life_cut) and goes to its owner with the rest of our hits, whose game judges it; the
     owner's death (its REMOVE dead) lets it die in its next step, past its own life stops and its revive. Its owner's fall
     to 0 in a sample is not replayed: the REMOVE dead that follows ends it.
   - A copy's own stun (its game played a stun its owner's enemy is not in: npm_own_anim, Squadala's issue 150 and ai-stuns)
     is shown (the owner's animation not put back over it) and said to its owner as a DAMAGE of 0, once in NPM_STUN_NS at
     most: the server hands the enemy to us, whose enemy is the stunned one (a boss as its rules allow).

   - A dungeon's sets (Amber, 12-11; host/netplay_mobs.c says which enemies): each player's own set of a map's enemies, made
     ones on the network (kind 1, maker the player, key the placement's), kept here under a key of each maker's own
     (npm_set_key). Ours: walked with NpmRead.maker ours, listed and sampled as made ones of ours, owned by us for good (the
     server never asks them over). Another's: its OWNER from the server wants a copy of ours (npm_wants, once a sample says
     where: the game side makes it with the game's create and walks it under that key), then a copy as any, its hits to its
     maker; never listed by us; NPM_SET_COPIES at most; its maker's set gone (REMOVE gone, the server's: its maker left the
     map) takes our copy away (a delete) and forgets it.

   Not yet (Squadala has them): made enemies outside a dungeon's sets (OBJECT_SPAWN, made ids), the rolled Stalchild, packs, the bosses' minions,
   verbs, cutscenes, heart and scaling, drops kept once, enemy shots, the kill count's gate, difficulty's scaling, the brain
   path (its verb wraps 4 and 5), a hit with no fall said as a stun, REMOVE gone (an enemy the owner's game deleted with no
   death), a hit given through the Life step when its replay is refused (LifeTable), a copy's life raised through the step,
   the chase flag (TARGETING), kill credit. */
#include "netplay_mobs_sync.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
static void note(NpmSync *s, const char *fmt, ...) {
    if (s->n_notes >= NPM_NOTES) return;
    va_list a;
    va_start(a, fmt);
    vsnprintf(s->notes[s->n_notes++], NPM_NOTE, fmt, a);
    va_end(a);
}

static int older(uint16_t e, uint16_t ours) {   /* (u16, wrapping: e before ours) */
    const uint16_t d = (uint16_t)(ours - e);
    return d >= 1 && d <= 0x7fff;
}
static int finite_n(const float *v, int n) {
    for (int i = 0; i < n; i++)
        if (!isfinite(v[i])) return 0;
    return 1;
}
static unsigned long long hex(uint64_t key) { return (unsigned long long)key; }
static int dead(const NpmObj *o) { return o->dead_at || o->dead_said || (o->ever_alive && o->r.has_life && o->r.life <= 0); }
static NpObj entry(const NpmObj *o, uint8_t who) {
    NpObj e;
    memset(&e, 0, sizeof e);
    e.key = o->maker ? o->placed : o->key, e.kind = o->maker ? 1 : 0, e.maker = o->maker;   /* (a set's: kind 1, its maker's) */
    e.epoch = o->owner_known ? o->epoch : 0, e.who = who;
    return e;
}

int npm_find(const NpmSync *s, uint64_t key) {
    for (int i = 0; i < s->n; i++)
        if (s->o[i].key == key) return i;
    return -1;
}
static void forget(NpmSync *s, int i) {
    if (i >= 0 && i < s->n) s->o[i] = s->o[--s->n];
}
/* (another's set enemy, told us: a copy of ours to make, held under its maker's key; NPM_SET_COPIES at most) */
static int want(NpmSync *s, uint64_t key, uint64_t placed, uint8_t maker) {
    int theirs = 0;
    for (int i = 0; i < s->n; i++) theirs += s->o[i].maker && s->o[i].maker != s->self;
    if (s->n >= NPM_MOST || theirs >= NPM_SET_COPIES) return -1;
    const int i = s->n++;
    memset(&s->o[i], 0, sizeof s->o[i]);
    s->o[i].key = key, s->o[i].placed = placed, s->o[i].maker = maker, s->o[i].want = 1;
    return i;
}

void npm_reset(NpmSync *s, uint32_t scene, unsigned variant, uint8_t self) {
    memset(s, 0, sizeof *s);
    s->scene = scene, s->variant = variant, s->self = self;
}

float npm_frame_after(float frame, float rate, int64_t age) {
    if (!isfinite(frame) || !isfinite(rate)) return 0.0f;
    const float after = frame + rate * 30.0f * (float)age / 1e9f;
    return isfinite(after) && after > 0.0f ? after : 0.0f;
}

int npm_lod_or_hide(const char *name) {
    static const char *const lod[] = {"_ModelOnlyLOD", "_LOD"};
    const size_t n = strlen(name);
    for (size_t k = 0; k < sizeof lod / sizeof *lod; k++) {
        const size_t m = strlen(lod[k]);
        if (n > m && !strcmp(name + n - m, lod[k])) return 1;
    }
    for (const char *at = strstr(name, "Visible_Off"); at; at = strstr(at + 1, "Visible_Off"))
        if (at == name || at[-1] == '_') return 1;
    return 0;
}

/* ---- what the game side read ---- */

static void take_read(NpmSync *s, NpmObj *o, const NpmRead *r, int64_t now) {
    NpmRead in = *r;
    in.anim[NPM_NAME - 1] = 0;
    if (!finite_n(in.pos, 3) || !finite_n(in.rows, 9)) {   /* (a place that is no number: the last one kept) */
        memcpy(in.pos, o->r.pos, sizeof in.pos), memcpy(in.rows, o->r.rows, sizeof in.rows);
        if (!o->has_read) memset(in.rows, 0, sizeof in.rows), in.rows[0] = in.rows[4] = in.rows[8] = 1.0f;
    }
    if (!isfinite(in.frame)) in.frame = 0.0f;
    if (!isfinite(in.rate)) in.rate = 1.0f;
    /* (its velocity: the change of place since the last read, when that was recent) */
    if (o->has_read && now > o->read_at && now - o->read_at < 500000000LL) {
        const float dt = (float)(now - o->read_at) / 1e9f;
        for (int k = 0; k < 3; k++) o->vel[k] = (in.pos[k] - o->r.pos[k]) / dt;
        if (!finite_n(o->vel, 3)) memset(o->vel, 0, sizeof o->vel);
    } else memset(o->vel, 0, sizeof o->vel);
    /* (what its Life step took since the last read: our replay, whose copy we know, or a hit of this game's own) */
    const int moved = in.has_print && o->print_known && in.print != o->print_was;
    int replay = moved && o->our_print && in.print == o->our_print;
    if (moved && !replay && o->hurt_left > 0 && o->has_our_copy && in.has_taken) {
        /* (a take while our replay waits whose copy is not ours bit for bit. The game sets some words again as it takes a hit
           (the lab, 12-07: its kind +0x250 and +0x254, and +0x2b8 to +0x2d0, the same words in every take): ours when its two
           places, the hit's +0x27c and the attacker's +0x2a0, are ours bit for bit (the attacker place's z made ours to the
           ulp); a hit of our game's own has places of its own. The probe says which words differed, theirs and ours) */
        char diff[160] = "";
        int differ = 0, placed = 0, shown_n = 0;
        for (int w = 0; w < NPM_TAKEN; w++) {
            if (in.taken[w] == o->our_copy[w]) continue;
            differ++, placed += (w >= 11 && w < 14) || (w >= 20 && w < 23);   /* (the record's +0x27c and +0x2a0) */
            const size_t at = strlen(diff);
            if (shown_n++ < 4 && at + 24 < sizeof diff)
                snprintf(diff + at, sizeof diff - at, "%s%d:%08x(%08x)", at ? " " : "", w, (unsigned)in.taken[w], (unsigned)o->our_copy[w]);
        }
        replay = !placed;
        if (s->verbose)
            note(s, "%s %016llx: a take while our replay of %d waited: %s; %d of %d words not ours: %s%s", o->name, hex(o->key),
                 (int)o->hurt_left, replay ? "ours" : "our game's own hit", differ, NPM_TAKEN, diff[0] ? diff : "-", shown_n > 4 ? " ..." : "");
    }
    const int own = moved && !replay;
    if (replay) o->hurt_until = 0;   /* (taken: its fall is read now or at the next read) */
    if (own) memcpy(o->seen_record, in.record, sizeof o->seen_record), o->record_at = now ? now : 1;
    if (now >= o->hurt_keep) o->hurt_left = 0;
    if (in.has_life && o->has_read && o->r.has_life) {
        int32_t drop = o->r.life - in.life;
        if (drop) o->fight_until = now + NPM_FIGHT_NS;
        if (drop > 0 && o->hurt_left > 0 && (replay || !own)) {   /* (our replay's fall first) */
            const int32_t rep = drop < o->hurt_left ? drop : o->hurt_left;
            o->hurt_left -= rep, drop -= rep;
        }
        /* (a boss's copy: held at 1 or more by its game's Life step (hook S, main+0x49dcb0, 0x804bdcb0; npm_lives), what the step
           cut of a hit that would have killed it given back as ours (npm_life_cut); the rest of its fall is read here) */
        if (drop > 0 && o->role == NPM_COPY) {   /* (the rest: our game's own hit on another's enemy) */
            if (!o->hit_sum) o->hit_since = now, o->hit_has_record = 0;
            o->hit_sum += drop;
            if (o->record_at && now - o->record_at <= 300000000LL)
                memcpy(o->hit_record, o->seen_record, sizeof o->hit_record), o->hit_has_record = 1;
            if (in.life <= 0 && !o->killed_at) o->killed_at = now ? now : 1, o->resent = 0;
        }
    }
    if (in.has_life && in.life > 0) o->killed_at = 0;
    /* (ours dies here: its life read falling to 0) */
    if (o->role == NPM_OWNER && in.has_life && in.life <= 0 && o->ever_alive && !o->dead_said) o->dead_due = 1;
    if (in.has_life && in.life > 0) o->ever_alive = 1;
    if (in.has_print) o->print_was = in.print, o->print_known = 1;
    o->r = in, o->has_read = 1, o->read_at = now;
}

void npm_walk_begin(NpmSync *s) {
    for (int i = 0; i < s->n; i++) s->o[i].seen = 0;
}

int npm_walk_seen(NpmSync *s, uint64_t key, uint64_t actor, const char *name, const NpmRead *r, int64_t now) {
    if (!key || key == ~0ULL || !actor) return -1;   /* (no placement: one the game made, not shared) */
    int i = npm_find(s, key);
    if (i >= 0 && s->o[i].seen) return i;   /* (a second actor of one placement in a walk: the first followed) */
    if (i < 0) {
        if (s->n >= NPM_MOST) return -1;
        i = s->n++;
        memset(&s->o[i], 0, sizeof s->o[i]);
        s->o[i].key = key;
    }
    NpmObj *o = &s->o[i];
    if (o->actor != actor) {   /* (another actor of it: what was read of the last one is not its) */
        o->actor = actor, o->has_read = o->print_known = o->showing = 0;
        o->our_print = 0, o->has_our_copy = 0, o->hurt_left = 0, o->hurt_until = 0, o->deleted_at = 0;
    }
    snprintf(o->name, sizeof o->name, "%s", name ? name : "");
    o->boss = s->bosses ? npb_kind(o->name) : NPB_NONE;
    o->seen = 1, o->missed = 0, o->away_until = 0, o->counted = r->counted;
    o->want = 0;
    if (r->maker) o->maker = r->maker, o->placed = r->placed;
    take_read(s, o, r, now);
    return i;
}

/* (the bosses' groups, from this walk: each boss and part listed (here, or away and still listed; not dead) given to
   host/netplay_bosses.h npb_group with the root it had, its root now back; the dead and those past the table's room on their
   own) */
static void group_walk(NpmSync *s, int64_t now) {
    NpbMember m[NPB_MOST];
    int at[NPB_MOST], n = 0;
    for (int i = 0; i < s->n; i++) {
        NpmObj *o = &s->o[i];
        if (!o->boss) continue;
        if (n == NPB_MOST || dead(o) || (o->away_until && now >= o->away_until)) {
            o->root = 0, o->group_flags = 0;
            continue;
        }
        memset(&m[n], 0, sizeof m[n]);
        m[n].key = o->key, m[n].name = o->name, m[n].root = o->root;
        memcpy(m[n].pos, o->r.pos, sizeof m[n].pos);
        at[n++] = i;
    }
    npb_group(m, n);
    for (int k = 0; k < n; k++) {
        NpmObj *o = &s->o[at[k]];
        if (s->verbose && m[k].root != o->root)
            note(s, "%s %016llx: %s %016llx", o->name, hex(o->key), m[k].root ? "follows its boss" : "on its own again, was",
                 hex(m[k].root ? m[k].root : o->root));
        o->root = m[k].root, o->group_flags = m[k].flags;
    }
}

void npm_walk_end(NpmSync *s, int64_t now) {
    for (int i = s->n - 1; i >= 0; i--) {   /* (backwards: one forgotten takes the last one's place, already looked at) */
        NpmObj *o = &s->o[i];
        if (o->seen) continue;
        if (o->maker && o->maker != s->self && o->want && !o->actor) continue;   /* (another's set: none made of it yet) */
        if (o->away_until) {
            if (now >= o->away_until) {
                if (s->verbose) note(s, "%s %016llx: off our walk %d s: gone, its owner forgotten", o->name, hex(o->key), (int)(NPM_AWAY_NS / 1000000000LL));
                forget(s, i);
            }
            continue;
        }
        const int deleted = o->deleted_at && now - o->deleted_at <= NPM_GONE_NS;
        if (!deleted && ++o->missed < NPM_MISSED) continue;
        if (!deleted && !dead(o) && o->role != NPM_NONE) {   /* (alive, owned, no delete asked: away, listed a while; one of our set 30 s) */
            o->away_until = now + (o->maker && o->maker == s->self ? NPM_SET_AWAY_NS : NPM_AWAY_NS);
            continue;
        }
        if (s->verbose) note(s, "%s %016llx gone (%s)", o->name, hex(o->key), deleted ? "its game deleted it" : dead(o) ? "dead" : "nobody's");
        forget(s, i);
    }
    if (s->bosses) group_walk(s, now);
    s->walked = 1;
}

void npm_deleted(NpmSync *s, uint64_t actor, int64_t now) {
    for (int i = 0; actor && i < s->n; i++)
        if (s->o[i].actor == actor && !s->o[i].away_until) s->o[i].deleted_at = now ? now : 1;
}

void npm_read(NpmSync *s, int i, const NpmRead *r, int64_t now) {
    if (i >= 0 && i < s->n) take_read(s, &s->o[i], r, now);
}

/* ---- the network's ---- */

/* (a STATE given us at a hand-over, taken with its OWNER: the lower life of the two; our hit not sent yet comes off theirs) */
static void take_state(NpmSync *s, NpmObj *o, int64_t now) {
    int32_t theirs = o->state.life;
    o->has_state = 0;
    if (theirs < 0 || !o->r.has_life) return;
    if (o->hit_sum > 0) {
        note(s, "%s %016llx is ours with a hit of ours not sent yet (%d): taken off its old owner's life %d", o->name, hex(o->key),
             (int)o->hit_sum, (int)theirs);
        theirs = theirs > o->hit_sum ? theirs - o->hit_sum : 0;
        o->hit_sum = 0, o->hit_has_record = 0;
    }
    o->handed_until = now + NPM_HANDED_NS;
    o->handed_took = theirs < o->r.life;
    if (o->handed_took) o->dmg_in += o->r.life - theirs, o->dmg_from = 0, o->dmg_has_record = 0;
}

static void apply_owner(NpmSync *s, NpmObj *o, uint8_t who, uint16_t epoch, int64_t now) {
    if (o->owner_known && older(epoch, o->epoch)) {   /* (an older change, late) */
        s->counts.stale++;
        return;
    }
    const int was = o->role;
    const uint8_t before = o->owner_known ? o->owner : 0;
    const int role = !who ? NPM_NONE : who == s->self ? NPM_OWNER : NPM_COPY;
    o->owner_known = 1, o->owner = who, o->epoch = epoch, o->role = role;
    if (role == NPM_OWNER && o->has_state && o->state_epoch == epoch) take_state(s, o, now);
    if (who == before && role == was) return;   /* (the same owner, told again) */
    if (was == NPM_OWNER) o->dmg_in = 0, o->ask_due = 0;   /* (a hit given to us as its owner is the new owner's to give) */
    o->rx_n = 0, o->rx_real = 0, o->has_owner_life = 0;
    if (role == NPM_OWNER) {   /* (ours, where it stands: nothing pulls it, its brain runs; a hit of ours not sent is in its life) */
        o->hit_sum = 0, o->hit_has_record = 0, o->sent_once = 0, o->killed_at = 0;
        if (was == NPM_COPY) s->counts.takeovers++;
        if (s->verbose || was == NPM_COPY) note(s, "%s %016llx is ours (epoch %u%s)", o->name, hex(o->key), (unsigned)epoch, was == NPM_COPY ? ", was a copy" : "");
    } else if (role == NPM_COPY) {
        if (before && o->has_read) {   /* (a hand-over: ours starts where it stands, as late as the new owner's are shown) */
            NpmSample *k = &o->rx[0];
            k->t = now - NPM_BEHIND_NS;
            memcpy(k->pos, o->r.pos, sizeof k->pos), np_quat_of(o->r.rows, k->rot), memset(k->vel, 0, sizeof k->vel);
            o->rx_n = 1, o->rx_at = now;
            memset(&o->rx_last, 0, sizeof o->rx_last), o->rx_last.life = -1;
        }
        if (s->verbose) note(s, "%s %016llx is player %u's (epoch %u)", o->name, hex(o->key), (unsigned)who, (unsigned)epoch);
    } else if (s->verbose) note(s, "%s %016llx is nobody's (epoch %u)", o->name, hex(o->key), (unsigned)epoch);
}

static void take_sample(NpmSync *s, NpmObj *o, const NpObjPose *in, int64_t now) {
    NpObjPose p = *in;
    (void)s;
    if (!finite_n(p.pos, 3)) return;
    float len = finite_n(p.rot, 4) ? sqrtf(p.rot[0] * p.rot[0] + p.rot[1] * p.rot[1] + p.rot[2] * p.rot[2] + p.rot[3] * p.rot[3]) : 0.0f;
    if (!(len > 1e-6f)) p.rot[0] = p.rot[1] = p.rot[2] = 0.0f, p.rot[3] = len = 1.0f;
    for (int k = 0; k < 4; k++) p.rot[k] /= len;
    if (!finite_n(p.vel, 3)) memset(p.vel, 0, sizeof p.vel);
    if (!isfinite(p.frame)) p.frame = 0.0f;
    if (!isfinite(p.rate)) p.rate = 1.0f;
    if (p.anim_n > sizeof p.anim) p.anim_n = 0;
    if (o->rx_real && (int32_t)(p.seq - o->rx_last.seq) <= 0) return;   /* (not newer than one taken) */
    if (o->rx_n && now - o->rx_at > NPM_STALE_NS) o->rx_n = 0;   /* (after a silence: from this one, not from the last before it) */
    int64_t t = now;
    if (o->rx_n) {
        const int64_t prev = o->rx[o->rx_n - 1].t;
        if (t < prev + NPM_SPREAD_NS) t = prev + NPM_SPREAD_NS;
        if (t > now + NPM_BEHIND_NS - NPM_SPREAD_NS) t = now + NPM_BEHIND_NS - NPM_SPREAD_NS;
        if (t < prev) t = prev;
    }
    if (o->rx_n == NPM_KEEP) memmove(o->rx, o->rx + 1, (NPM_KEEP - 1) * sizeof *o->rx), o->rx_n--;
    NpmSample *k = &o->rx[o->rx_n++];
    k->t = t;
    memcpy(k->pos, p.pos, sizeof k->pos), memcpy(k->rot, p.rot, sizeof k->rot), memcpy(k->vel, p.vel, sizeof k->vel);
    if (o->has_owner_life && p.life != o->owner_life) o->fight_until = now + NPM_FIGHT_NS;
    if (p.life >= 0) o->owner_life = p.life, o->has_owner_life = 1;
    o->rx_last = p, o->rx_at = now, o->rx_real = 1;
}

void npm_event(NpmSync *s, uint8_t sender, unsigned kind, unsigned count, const void *entries, int64_t now) {
    const size_t es = np_obj_entry(kind);
    if (!es || kind == NP_EV_OBJ_HERE || kind == NP_EV_OBJ_GROUP) return;   /* (HERE and GROUP are the server's alone: an old server relays them) */
    for (unsigned k = 0; k < count; k++) {
        const uint8_t *at = (const uint8_t *)entries + k * es;
        NpObj e;
        memcpy(&e, at, sizeof e);
        if (e.kind > 1 || (e.kind == 1) != (e.maker != 0)) continue;
        const uint64_t key = npm_set_key(e.key, e.kind ? e.maker : 0);   /* (a set's under its maker's key) */
        int i = npm_find(s, key);
        if (i < 0 && e.kind == 1 && e.maker != s->self && kind == NP_EV_OBJ_OWNER && sender == NP_SERVER_ID && e.who == e.maker)
            i = want(s, key, e.key, e.maker);   /* (another's set: a copy of ours to make) */
        if (i < 0) continue;   /* (not on our walk: its owner is not ours to keep) */
        NpmObj *o = &s->o[i];
        if (kind == NP_EV_OBJ_REMOVE && o->maker && o->maker != s->self && e.who == NP_REMOVE_GONE &&
            (sender == NP_SERVER_ID || sender == o->maker)) {   /* (its maker's set left: our copy goes too) */
            o->gone_due = 1;
            continue;
        }
        switch (kind) {
        case NP_EV_OBJ_OWNER:
            if (sender == NP_SERVER_ID) apply_owner(s, o, e.who, e.epoch, now);
            break;
        case NP_EV_OBJ_ASK:
            if (sender == NP_SERVER_ID && o->role == NPM_OWNER && o->epoch == e.epoch) o->ask_due = 1, o->ask_epoch = e.epoch;
            break;
        case NP_EV_OBJ_STATE:
            if (sender != NP_SERVER_ID) break;
            if (o->owner_known && older(e.epoch, o->epoch)) {
                s->counts.stale++;
                break;
            }
            o->has_state = 1, o->state_epoch = e.epoch, memcpy(&o->state, at + sizeof e, sizeof o->state);
            if (o->role == NPM_OWNER && o->epoch == e.epoch) take_state(s, o, now);
            break;
        case NP_EV_OBJ_SAMPLE: {
            if (o->role != NPM_COPY || sender != o->owner || e.epoch != o->epoch) {   /* (only its owner's, at its epoch) */
                if (o->owner_known && older(e.epoch, o->epoch)) s->counts.stale++;
                break;
            }
            NpObjPose p;
            memcpy(&p, at + sizeof e, sizeof p);
            take_sample(s, o, &p, now);
            break;
        }
        case NP_EV_OBJ_REMOVE:
            if (o->owner_known && older(e.epoch, o->epoch)) {
                s->counts.stale++;
                break;
            }
            if (e.who == NP_REMOVE_DEAD) {   /* (dead in its owner's game, or before we came: ours dies too; nobody's now) */
                if (!o->dead_at && !o->dead_said) {
                    o->dead_at = now ? now : 1;
                    const int before = !o->owner_known && !o->rx_n && !o->has_owner_life;   /* (no owner, no sample of it ever) */
                    o->before_came = before && !o->counted;
                    note(s, "%s %016llx died in %s game: ours %s", o->name, hex(o->key),
                         sender == NP_SERVER_ID ? "another's (before we came)" : "its owner's",
                         o->before_came ? "taken away (killed before we came)"
                         : before       ? "dies too (killed before we came, but a locked room counts it)"
                                        : "dies too");
                }
                o->hit_sum = 0, o->hit_has_record = 0, o->dmg_in = 0, o->ask_due = 0;
                o->owner_known = 0, o->owner = 0, o->role = NPM_NONE, o->rx_n = 0, o->rx_real = 0, o->has_owner_life = 0;
            } else if (o->role == NPM_COPY && sender == o->owner) {   /* (gone in its owner's game: nobody's) */
                o->owner_known = 0, o->owner = 0, o->role = NPM_NONE, o->rx_n = 0, o->rx_real = 0, o->has_owner_life = 0;
            }
            break;
        case NP_EV_OBJ_DAMAGE: {
            NpObjHit h;
            memcpy(&h, at + sizeof e, sizeof h);
            if (h.amount <= 0 || o->role != NPM_OWNER) break;   /* (a stun: to come; not ours: its owner's to take) */
            if (sender == s->self) {   /* (our own hit as a copy, back from the server: it crossed the hand-over) */
                if (!o->handed_took || now >= o->handed_until) break;
                note(s, "%s %016llx: our hit of %d crossed the hand-over: taken off the life its old owner gave", o->name, hex(o->key), (int)h.amount);
            }
            o->dmg_in += h.amount, o->dmg_from = sender == s->self ? 0 : sender;
            o->dmg_has_record = 0;
            for (int w = 0; w < NPM_RECORD && !o->dmg_has_record; w++) o->dmg_has_record = h.record[w] != 0;
            if (o->dmg_has_record) memcpy(o->dmg_record, h.record, sizeof o->dmg_record);
            o->fight_until = now + NPM_FIGHT_NS;
            s->counts.damages_in++;
            break;
        }
        default: break;
        }
    }
}

/* ---- the step ---- */

static void pose_of(const NpmObj *o, int64_t now, NpObjPose *p) {
    memset(p, 0, sizeof *p);
    memcpy(p->pos, o->r.pos, sizeof p->pos), np_quat_of(o->r.rows, p->rot), memcpy(p->vel, o->vel, sizeof p->vel);
    p->life = o->r.has_life ? o->r.life : -1, p->most = o->r.has_life ? o->r.most : 0;
    p->frame = o->r.frame, p->rate = o->r.rate;
    p->state = (uint8_t)((now < o->fight_until ? NP_OBJ_STATE_FIGHT : 0) | (o->r.state == 6 ? NP_OBJ_STATE_ASLEEP : 0));
    const size_t n = strlen(o->r.anim);
    if (n <= sizeof p->anim) memcpy(p->anim, o->r.anim, n), p->anim_n = (uint8_t)n;
}
static int changed(const NpObjPose *a, const NpObjPose *b) {
    for (int k = 0; k < 3; k++)
        if (fabsf(a->pos[k] - b->pos[k]) > 0.01f) return 1;
    const float dot = a->rot[0] * b->rot[0] + a->rot[1] * b->rot[1] + a->rot[2] * b->rot[2] + a->rot[3] * b->rot[3];
    return fabsf(dot) < 0.99995f || a->life != b->life || a->state != b->state || a->anim_n != b->anim_n ||
           memcmp(a->anim, b->anim, a->anim_n);   /* (a degree turned; another animation) */
}
static void add_life(NpmOut *out, const NpmObj *o, int raise, int32_t amount, int lethal, uint8_t hitter, const uint32_t *record) {
    NpmLife *l = &out->life[out->n_life++];
    memset(l, 0, sizeof *l);
    l->key = o->key, l->actor = o->actor, l->raise = raise, l->amount = amount, l->lethal = lethal, l->hitter = hitter;
    if (record) l->has_record = 1, memcpy(l->record, record, sizeof l->record);
}
static void start_hurt(NpmObj *o, int32_t amount, int64_t now) {   /* (a hit replayed: its fall waited for, nothing more asked meanwhile) */
    o->hurt_left = amount, o->hurt_target = o->r.life > amount ? o->r.life - amount : 0;
    o->hurt_until = now + NPM_HURT_NS, o->hurt_keep = now + NPM_HURT_KEEP_NS;
}

static void owner_step(NpmSync *s, NpmObj *o, int64_t now, int act, NpmOut *out) {
    if (o->ask_due && out->n_states < NPM_OUT_MOST) {   /* (asked to hand it over: how it is now, at once) */
        o->ask_due = 0;
        if (o->epoch == o->ask_epoch && o->has_read) {
            NpObj e = entry(o, 0);
            NpObjPose p;
            pose_of(o, now, &p);
            p.seq = ++o->seq;
            if (p.life >= 0 && o->dmg_in > 0) p.life = p.life > o->dmg_in ? p.life - o->dmg_in : 0;   /* (every hit given us is in it) */
            if (p.life >= 0 && o->hurt_until && o->hurt_target < p.life) p.life = o->hurt_target;
            memcpy(out->states[out->n_states], &e, sizeof e), memcpy(out->states[out->n_states] + sizeof e, &p, sizeof p);
            out->n_states++, s->counts.states++;
        }
    }
    if (o->dmg_in > 0 && (!o->r.has_life || o->r.life <= 0 || o->dead_said)) o->dmg_in = 0;   /* (nothing left to take it off) */
    if (act && o->dmg_in > 0 && !o->hurt_until && out->n_life < NPM_OUT_MOST) {   /* (hits given to us: our game's own hits) */
        add_life(out, o, 0, o->dmg_in, o->dmg_in >= o->r.life, o->dmg_from, o->dmg_has_record ? o->dmg_record : NULL);
        start_hurt(o, o->dmg_in, now);
        o->dmg_in = 0, o->dmg_has_record = 0;
    }
    if (o->has_read && !o->dead_said && out->n_samples < NPM_MOST) {   /* (its samples: 20 a second while it changes, 1 still) */
        NpObjPose p;
        pose_of(o, now, &p);
        const int due = !o->sent_once || now - o->sent_at >= NPM_STILL_NS || (now - o->sent_at >= NPM_SAMPLE_NS && changed(&p, &o->sent));
        if (due) {
            NpObj e = entry(o, 0);
            p.seq = ++o->seq;
            memcpy(out->samples[out->n_samples], &e, sizeof e), memcpy(out->samples[out->n_samples] + sizeof e, &p, sizeof p);
            out->n_samples++, s->counts.samples++;
            o->sent = p, o->sent_at = now, o->sent_once = 1;
        }
    }
    if (o->dead_due && !o->dead_said && out->n_removes < NPM_OUT_MOST) {   /* (its death here, said once) */
        NpObj e = entry(o, NP_REMOVE_DEAD);
        NpObjWhere w;
        memset(&w, 0, sizeof w), memcpy(w.at, o->r.pos, sizeof w.at);
        memcpy(out->removes[out->n_removes], &e, sizeof e), memcpy(out->removes[out->n_removes] + sizeof e, &w, sizeof w);
        out->n_removes++, s->counts.removes++;
        o->dead_said = 1, o->dead_due = 0;
        if (o->boss == NPB_ROOT) snprintf(out->boss_died, sizeof out->boss_died, "%s", o->name);
        note(s, "our %s %016llx died: said to the others", o->name, hex(o->key));
    }
}

static void copy_step(NpmSync *s, NpmObj *o, int64_t now, int act, NpmOut *out) {
    if (o->hit_sum > 0 && now - o->hit_since >= NPM_DAMAGE_NS && out->n_damages < NPM_OUT_MOST) {   /* (our hits, to its owner) */
        NpObj e = entry(o, 0);
        NpObjHit h;
        memset(&h, 0, sizeof h);
        h.amount = o->hit_sum;
        memcpy(h.at, o->r.pos, sizeof h.at);
        if (o->hit_has_record) {
            float place[3];
            memcpy(place, &o->hit_record[15], sizeof place);   /* (the record's +0x27c: where the hit landed) */
            if (finite_n(place, 3) && (place[0] || place[1] || place[2])) memcpy(h.at, place, sizeof h.at);
            memcpy(h.record, o->hit_record, sizeof h.record);
        }
        memcpy(out->damages[out->n_damages], &e, sizeof e), memcpy(out->damages[out->n_damages] + sizeof e, &h, sizeof h);
        out->n_damages++, s->counts.damages++;
        o->ours_until = now + NPM_OURS_NS;
        o->hit_sum = 0, o->hit_has_record = 0;
    }
    if (o->stun_due && out->n_damages < NPM_OUT_MOST) {   /* (our copy's own stun, to its owner: a DAMAGE of 0, the server's to judge) */
        NpObj e = entry(o, 0);
        NpObjHit h;
        memset(&h, 0, sizeof h);
        memcpy(h.at, o->r.pos, sizeof h.at);
        if (o->record_at && now - o->record_at <= 300000000LL) memcpy(h.record, o->seen_record, sizeof h.record);   /* (our hit's, if one) */
        memcpy(out->damages[out->n_damages], &e, sizeof e), memcpy(out->damages[out->n_damages] + sizeof e, &h, sizeof h);
        out->n_damages++, s->counts.damages++, s->counts.stuns++;
        o->stun_due = 0, o->stun_at = now ? now : 1, o->fight_until = now + NPM_FIGHT_NS;
        note(s, "%s %016llx stunned here, said to its owner (player %u)", o->name, hex(o->key), (unsigned)o->owner);
    }
    /* (a boss's never: Squadala sends none for a boss or a part, whose kill its own Life step is to end: hook S, a later step) */
    if (!o->boss && o->killed_at && now - o->killed_at < NPM_KILLED_NS && o->r.has_life && o->r.life <= 0 && o->has_owner_life &&
        o->owner_life > 0 && !o->hit_sum && now >= o->ours_until && o->resent < NPM_RESEND_MOST && !o->dead_at) {
        o->resent++;   /* (killed here, its owner's still lives: the DAMAGE lost or crossing a hand-over: sent again) */
        o->hit_sum = o->owner_life, o->hit_since = now - NPM_DAMAGE_NS, o->hit_has_record = 0;
        note(s, "%s %016llx: killed here, its owner's still shows life %d: our kill sent again (%d)", o->name, hex(o->key),
             (int)o->owner_life, o->resent);
    }
    /* (its life follows its owner's: lower at once, higher only with no hit of ours in flight. A boss's copy: its owner's fall
       is a replayed hit, which its own Life step holds at 1 or more (hook S: npm_lives); its owner's fall to 0 is not replayed,
       the REMOVE dead that follows lets it die through its own step (hooks S, P and R); never written up) */
    if (!act || o->hurt_until || o->dead_at || !o->has_owner_life || o->owner_life < 0 || !o->r.has_life || o->r.life <= 0 ||
        now - o->rx_at > NPM_STALE_NS || out->n_life >= NPM_OUT_MOST)
        return;
    if (o->owner_life < o->r.life && !(o->boss && o->owner_life <= 0)) {
        const int32_t amount = o->r.life - o->owner_life;
        add_life(out, o, 0, amount, o->owner_life <= 0, o->owner, NULL);
        start_hurt(o, amount, now);
        o->react_until = now + NPM_REACT_NS;   /* (its own reaction shows: the owner's animation of now waits) */
        snprintf(o->react_anim, sizeof o->react_anim, "%.*s", o->rx_last.anim_n < NPM_NAME ? (int)o->rx_last.anim_n : 0, o->rx_last.anim);
    } else if (!o->boss && o->owner_life > o->r.life && !o->hit_sum && now >= o->ours_until && now - o->raised_at >= NPM_RAISE_NS && !o->hurt_left) {
        /* (a boss's life is never written: Gohma holds hers at 1 against a write, a phase refills it) */
        const int32_t to = o->r.most > 0 && o->owner_life > o->r.most ? o->r.most : o->owner_life;
        if (to > o->r.life) add_life(out, o, 1, to, 0, 0, NULL), o->raised_at = now, s->counts.raises++;
    }
}

/* (what holds a boss's object off a delete from outside, or NULL: a part, any boss its rule names (here, not dead by its life,
   no death said or seen for it: Squadala deleted Barinade's parts under her and her game crashed; HeldByItsBoss,
   coop_objects_sync.cpp 1759-1774, 3363-3377, rows 257/258); a boss, itself (Triforce): alive here its kill is not taken,
   dead here its own death runs, its room's end with it, which a delete would cut) */
static const NpmObj *held_by(const NpmSync *s, const NpmObj *o) {
    if (o->boss == NPB_ROOT) return o;
    const NpbRule *rule = npb_root_rule(o->name);
    for (int i = 0; rule && i < s->n; i++) {
        const NpmObj *b = &s->o[i];
        if (b == o || !b->boss || b->away_until || b->dead_at || b->dead_said || (b->r.has_life && b->r.life <= 0) ||
            (b->has_owner_life && b->owner_life == 0))
            continue;
        if ((rule->roots[0] && !strcmp(b->name, rule->roots[0])) || (rule->roots[1] && !strcmp(b->name, rule->roots[1]))) return b;
    }
    return NULL;
}

static void dead_step(NpmSync *s, NpmObj *o, int64_t now, int act, NpmOut *out) {
    if (!o->dead_at || !act || o->away_until) return;
    if (o->before_came && o->boss == NPB_NONE) {   /* (killed before we came: taken away at once, as a break is; no death, no drop) */
        if (!o->delete_asked && out->n_deletes < NPM_OUT_MOST) {
            out->deletes[out->n_deletes].key = o->key, out->deletes[out->n_deletes].actor = o->actor, out->n_deletes++;
            o->delete_asked = 1, s->counts.deletes++;
            note(s, "%s %016llx was killed before we came: taken away (life %d)", o->name, hex(o->key), o->r.has_life ? (int)o->r.life : -1);
        }
        return;
    }
    if (o->r.has_life && o->r.life > 0 && !o->hurt_until && !o->kill_given && out->n_life < NPM_OUT_MOST) {   /* (the kill, through its game) */
        add_life(out, o, 0, o->r.life, 1, 0, NULL);
        start_hurt(o, o->r.life, now);
        s->counts.kills++;
        o->kill_given = o->boss != NPB_NONE;   /* (a boss's once: one its phase stops refuse is not given again and again) */
    }
    const NpmObj *b = o->boss ? held_by(s, o) : NULL;
    if (b && !o->delete_asked && now - o->dead_at >= NPM_DEAD_NS) {   /* (held: not deleted, noted once) */
        if (!o->held_said && b == o)
            note(s, "%s %016llx dead in its owner's game and still here %d s on: a boss, not deleted (its own death ends it; life %d)",
                 o->name, hex(o->key), (int)(NPM_DEAD_NS / 1000000000LL), o->r.has_life ? (int)o->r.life : -1);
        else if (!o->held_said)
            note(s, "%s %016llx dead in its owner's game and still here %d s on: held by its boss %s %016llx, not deleted (life %d)",
                 o->name, hex(o->key), (int)(NPM_DEAD_NS / 1000000000LL), b->name, hex(b->key), o->r.has_life ? (int)o->r.life : -1);
        o->held_said = 1;
        return;
    }
    if (!o->delete_asked && now - o->dead_at >= NPM_DEAD_NS && out->n_deletes < NPM_OUT_MOST) {   /* (still here after the grace) */
        out->deletes[out->n_deletes].key = o->key, out->deletes[out->n_deletes].actor = o->actor, out->n_deletes++;
        o->delete_asked = 1, s->counts.deletes++;
        note(s, "%s %016llx dead in its owner's game and still here %d s on: deleted (life %d)", o->name, hex(o->key),
             (int)(NPM_DEAD_NS / 1000000000LL), o->r.has_life ? (int)o->r.life : -1);
    }
}

static int key_order(const void *a, const void *b) {
    const uint64_t x = ((const NpObj *)a)->key, y = ((const NpObj *)b)->key;
    return x < y ? -1 : x > y;
}
static int member_order(const void *a, const void *b) {
    const uint64_t x = ((const NpObjGroup *)a)->member.key, y = ((const NpObjGroup *)b)->member.key;
    return x < y ? -1 : x > y;
}
/* (GROUP, with the HERE just made: each listed boss object with a root, and one linked before and on its own now, once:
   itself its root (Squadala's GroupsOf, coop_objects_sync.cpp 854-865: a part never linked sends nothing, so it cannot undo
   another game's link). Its NP_GROUP_BOSS (and NP_GROUP_MANAGER) with a root; on its own, a boss's alone) */
static void group_out(NpmSync *s, int64_t now, NpmOut *out) {
    int n = 0;
    for (int i = 0; i < s->n; i++) {
        NpmObj *o = &s->o[i];
        if (!o->boss || (!o->root && !o->root_sent)) continue;
        if ((o->away_until && now >= o->away_until) || dead(o) || n == NPB_MOST) {   /* (not listed: nothing to link) */
            o->root_sent = 0;
            continue;
        }
        NpObjGroup *g = &out->group_e[n++];
        memset(g, 0, sizeof *g);
        g->member.key = o->key, g->root.key = o->root ? o->root : o->key;
        g->flags = o->root ? o->group_flags : (uint8_t)(o->boss == NPB_ROOT ? NP_GROUP_BOSS : 0);
        o->root_sent = o->root;
    }
    qsort(out->group_e, (size_t)n, sizeof *out->group_e, member_order);
    out->n_group = n;
}
static void here_step(NpmSync *s, int64_t now, uint8_t status, NpmOut *out) {
    int regroup = 0;   /* (a boss's part whose root changed: HERE and GROUP now) */
    for (int i = 0; s->bosses && i < s->n; i++) regroup |= s->o[i].boss && s->o[i].root != s->o[i].root_sent;
    if (s->here_once && !s->walked && status == s->status_sent && now - s->here_at < NPM_HERE_NS) return;
    if (s->here_once && status == s->status_sent && now - s->here_at < NPM_HERE_GAP_NS) return;   /* (looked at again next step) */
    s->walked = 0;
    int n = 0;
    for (int i = 0; i < s->n && n < (int)NPM_HERE_MOST; i++) {   /* (all we follow: one missed once is listed, an away one 2 s) */
        const NpmObj *o = &s->o[i];
        if ((o->away_until && now >= o->away_until) || dead(o) || (o->maker && o->maker != s->self)) continue;   /* (not another's set) */
        out->here_e[n++] = entry(o, (uint8_t)((o->r.state == 4 ? NP_OBJ_AWAKE : 0) | (now < o->fight_until ? NP_OBJ_IN_FIGHT : 0) |
                                              (o->boss == NPB_ROOT ? NP_OBJ_BOSS : 0)));
    }
    qsort(out->here_e, (size_t)n, sizeof *out->here_e, key_order);
    if (s->here_once && !regroup && n == s->n_here_sent && !memcmp(out->here_e, s->here_sent, (size_t)n * sizeof(NpObj)) &&
        status == s->status_sent && now - s->here_at < NPM_HERE_NS)
        return;
    out->here = 1, out->n_here = n, out->status = status;
    memcpy(s->here_sent, out->here_e, (size_t)n * sizeof(NpObj));
    s->n_here_sent = n, s->status_sent = status, s->here_at = now, s->here_once = 1, s->counts.heres++;
    if (s->bosses) group_out(s, now, out);
}

void npm_tick(NpmSync *s, int64_t now, uint8_t status, int act, NpmOut *out) {
    out->here = 0, out->n_here = 0, out->n_group = 0, out->n_samples = out->n_states = out->n_removes = out->n_damages = out->n_life = out->n_deletes = 0;
    out->boss_died[0] = 0;
    for (int i = s->n - 1; i >= 0; i--) {   /* (another's set left (its maker gone from the map): our copy taken away, then forgotten) */
        NpmObj *o = &s->o[i];
        if (!o->gone_due) continue;
        if (o->actor && !o->delete_asked) {
            if (out->n_deletes >= NPM_OUT_MOST) continue;
            out->deletes[out->n_deletes].key = o->key, out->deletes[out->n_deletes].actor = o->actor, out->n_deletes++, s->counts.deletes++;
            note(s, "%s %016llx: player %u's set left the map: our copy taken away", o->name, hex(o->placed), (unsigned)o->maker);
        }
        forget(s, i);
    }
    for (int i = 0; i < s->n; i++) {
        NpmObj *o = &s->o[i];
        if (o->want && !o->actor) continue;   /* (another's set: none made of it yet) */
        if (o->hurt_until && now >= o->hurt_until) o->hurt_until = 0;   /* (not taken in time: asked again if still wanted) */
        if (o->role == NPM_OWNER) owner_step(s, o, now, act, out);
        else if (o->role == NPM_COPY) copy_step(s, o, now, act, out);
        else o->hit_sum = 0, o->dmg_in = 0;   /* (nobody's: our own enemy, nothing shared) */
        dead_step(s, o, now, act, out);
    }
    here_step(s, now, status, out);
}

void npm_life_done(NpmSync *s, uint64_t key, int ok, uint64_t print, int64_t now) {
    const int i = npm_find(s, key);
    (void)now;
    if (i < 0) return;
    NpmObj *o = &s->o[i];
    if (!ok) {   /* (not written: its actor not there now) */
        o->hurt_until = 0, o->hurt_left = 0;
        return;
    }
    if (print) o->our_print = print;
    o->has_our_copy = 0;
    s->counts.replays++;
}

void npm_life_copy(NpmSync *s, uint64_t key, const uint32_t copy[NPM_TAKEN]) {
    const int i = npm_find(s, key);
    if (i < 0 || !copy) return;
    memcpy(s->o[i].our_copy, copy, sizeof s->o[i].our_copy), s->o[i].has_our_copy = 1;
}

/* ---- the frame: the copies shown ---- */

static void place(const NpmObj *o, int64_t t, float pos[3], float q[4]) {
    const NpmSample *a = &o->rx[0], *b = &o->rx[o->rx_n - 1];
    if (t >= b->t) {   /* (past the last: carried on by its velocity a while) */
        const int64_t ahead = t - b->t < NPM_AHEAD_NS ? t - b->t : NPM_AHEAD_NS;
        const float sec = (float)ahead / 1e9f;
        for (int k = 0; k < 3; k++) pos[k] = b->pos[k] + b->vel[k] * sec;
        memcpy(q, b->rot, 16);
        return;
    }
    if (t <= a->t) {
        memcpy(pos, a->pos, 12), memcpy(q, a->rot, 16);
        return;
    }
    int k = 1;
    while (o->rx[k].t <= t) k++;   /* (the two around t: rx[k - 1] at or before it, rx[k] after) */
    const NpmSample *x = &o->rx[k - 1], *y = &o->rx[k];
    const float f = y->t > x->t ? (float)(t - x->t) / (float)(y->t - x->t) : 1.0f;
    for (int j = 0; j < 3; j++) pos[j] = x->pos[j] + (y->pos[j] - x->pos[j]) * f;
    const float dot = x->rot[0] * y->rot[0] + x->rot[1] * y->rot[1] + x->rot[2] * y->rot[2] + x->rot[3] * y->rot[3];
    const float sign = dot < 0 ? -1.0f : 1.0f;   /* (the short way round) */
    float len = 0;
    for (int j = 0; j < 4; j++) q[j] = x->rot[j] + (sign * y->rot[j] - x->rot[j]) * f, len += q[j] * q[j];
    len = sqrtf(len);
    if (len > 1e-6f)
        for (int j = 0; j < 4; j++) q[j] /= len;
    else memcpy(q, y->rot, 16);
}

void npm_frame(NpmSync *s, int64_t now, NpmFrame *f) {
    f->n_show = f->n_release = 0;
    for (int i = 0; i < s->n; i++) {
        NpmObj *o = &s->o[i];
        const int show = o->role == NPM_COPY && o->actor && !o->away_until && o->rx_n && now - o->rx_at <= NPM_STALE_NS && !o->dead_at &&
                         !(o->r.has_life && o->r.life <= 0);   /* (never while it dies here: its own death runs) */
        if (!show) {
            if (o->showing && o->actor && !o->away_until) f->release[f->n_release].key = o->key, f->release[f->n_release++].actor = o->actor;
            o->showing = 0;
            continue;
        }
        NpmShow *w = &f->show[f->n_show++];
        o->showing = 1;
        w->key = o->key, w->actor = o->actor;
        float q[4];
        place(o, now - NPM_BEHIND_NS, w->pos, q);
        np_rows_of(q, w->rows);
        w->anim[0] = 0, w->frame = 0.0f, w->rate = 1.0f;
        const NpObjPose *p = &o->rx_last;
        if (!o->rx_real || !p->anim_n || p->anim_n >= NPM_NAME) continue;
        char name[NPM_NAME];
        memcpy(name, p->anim, p->anim_n), name[p->anim_n] = 0;
        if (npm_lod_or_hide(name) || (now < o->react_until && !strcmp(name, o->react_anim))) continue;
        const float rate = isfinite(p->rate) && p->rate > 0.0f ? p->rate : 1.0f;
        int64_t age = now - o->rx[o->rx_n - 1].t - NPM_BEHIND_NS;   /* (as late as its place, no further ahead) */
        if (age < -NPM_BEHIND_NS) age = -NPM_BEHIND_NS;
        if (age > NPM_AHEAD_NS) age = NPM_AHEAD_NS;
        memcpy(w->anim, name, (size_t)p->anim_n + 1);
        w->frame = npm_frame_after(p->frame, rate, age), w->rate = rate;
    }
}

int npm_wants(const NpmSync *s, int64_t now, NpmWant *out, int cap) {
    int n = 0;
    for (int i = 0; i < s->n && n < cap; i++) {
        const NpmObj *o = &s->o[i];
        if (!o->want || o->actor || o->gone_due || o->role != NPM_COPY || !o->rx_n || o->dead_at || now - o->rx_at > NPM_STALE_NS ||
            !finite_n(o->rx_last.pos, 3))
            continue;
        out[n].key = o->key, out[n].placed = o->placed, out[n].maker = o->maker;
        memcpy(out[n].pos, o->rx_last.pos, sizeof out[n].pos), n++;
    }
    return n;
}
void npm_set_lost(NpmSync *s, uint64_t key) {
    const int i = npm_find(s, key);
    if (i < 0 || !s->o[i].maker || s->o[i].maker == s->self || s->o[i].dead_at) return;
    NpmObj *o = &s->o[i];
    o->actor = 0, o->want = 1, o->showing = 0, o->has_read = 0, o->away_until = 0, o->missed = 0, o->hit_sum = 0, o->hurt_until = 0;
}

int npm_release_all(NpmSync *s, NpmActor *out, int cap) {
    int n = 0;
    for (int i = 0; i < s->n; i++) {
        NpmObj *o = &s->o[i];
        if (o->showing && o->actor && !o->away_until && n < cap) out[n].key = o->key, out[n++].actor = o->actor;
        o->showing = 0;
    }
    return n;
}

int npm_take_notes(NpmSync *s, char (*out)[NPM_NOTE], int cap) {
    const int n = s->n_notes < cap ? s->n_notes : cap;
    memcpy(out, s->notes, (size_t)n * NPM_NOTE);
    s->n_notes = 0;
    return n;
}

/* ---- a boss's copy held by its Life step, our copies' own stuns ---- */

int npm_lives(const NpmSync *s, NpmActor *out, uint8_t *die, int cap) {
    int n = 0;
    for (int i = 0; i < s->n && n < cap; i++) {
        const NpmObj *o = &s->o[i];
        if (o->boss == NPB_NONE || !o->actor || o->away_until || !(o->role == NPM_COPY || o->dead_at)) continue;
        out[n].key = o->key, out[n].actor = o->actor, die[n] = o->dead_at != 0, n++;
    }
    return n;
}

void npm_life_cut(NpmSync *s, uint64_t key, int32_t amount, int64_t now) {
    const int i = npm_find(s, key);
    if (i < 0 || amount <= 0) return;
    NpmObj *o = &s->o[i];
    if (o->role != NPM_COPY || o->dead_at) return;   /* (a copy's alone: its owner's game judges the hit) */
    if (!o->hit_sum) o->hit_since = now, o->hit_has_record = 0;
    o->hit_sum += amount;
    if (o->record_at && now - o->record_at <= 300000000LL) memcpy(o->hit_record, o->seen_record, sizeof o->hit_record), o->hit_has_record = 1;
    o->fight_until = now + NPM_FIGHT_NS;
    s->counts.cuts++;
    note(s, "%s %016llx: our hit would have killed it here: held at 1, %d more of it to its owner", o->name, hex(o->key), (int)amount);
}

static int starts(const char *s, const char *p) { return !strncmp(s, p, strlen(p)); }

int npm_stun_anim(const char *name, int boss) {
    if (!name || !name[0]) return 0;
    char base[NPM_NAME], first[NPM_NAME];
    snprintf(base, sizeof base, "%s", name);
    static const char *const lod[] = {"_ModelOnlyLOD", "_LOD"};   /* (its LOD stand-in's: its own name) */
    const size_t n = strlen(base);
    for (size_t k = 0; k < sizeof lod / sizeof *lod; k++) {
        const size_t m = strlen(lod[k]);
        if (n > m && !strcmp(base + n - m, lod[k])) {
            base[n - m] = 0;
            break;
        }
    }
    const char *u = strchr(base, '_');
    const size_t fn = u ? (size_t)(u - base) : strlen(base);
    memcpy(first, base, fn), first[fn] = 0;
    if (!boss) return starts(first, "Stun") || !strcmp(first, "ShortStun") || !strcmp(first, "Paralysis") || !strcmp(first, "Faint");
    /* (Squadala's rows 169 and 211: the bosses' chance times and downs, Ganondorf's and Ganon's light knockdowns, Dark Link's
       chance, a Deku Nut's and an ice arrow's; not their own moves: Gohma's ChanceAfterAttack, Morpha's SpinChance, the Gerudo
       Thief's BigChance, Twinrova's Tired) */
    return starts(first, "Stun") || !strcmp(first, "ShortStun") || !strcmp(first, "Down") || !strcmp(first, "Fall") || !strcmp(first, "Faint") ||
           !strcmp(first, "Chance") || starts(first, "ChanceTime") || starts(first, "DownTimeReaction") || !strcmp(first, "LightBallDamage") ||
           !strcmp(first, "LightArrowDown") || !strcmp(first, "LightArrowDamage") || !strcmp(first, "Lightarrow") || starts(base, "Dark_Chance") ||
           starts(first, "DarkChance") || !strcmp(first, "Paralysis") || starts(first, "Freeze") || starts(base, "Tail_Chance");
}

int npm_event_anim(const char *name) {
    if (!name || !name[0]) return 0;
    if (starts(name, "AS-") || strstr(name, "Dm_")) return 1;
    if (name[0] != 'C' || name[1] < '0' || name[1] > '9') return 0;
    size_t k = 1;
    while (name[k] >= '0' && name[k] <= '9') k++;
    return name[k] == '-' || name[k] == '_';
}

int npm_wait_anim(const char *name) { return name && (!strcmp(name, "Sleep") || starts(name, "Pre_Battle_")); }

void npm_owner_anim(const NpmObj *o, char out[NPM_NAME]) {
    out[0] = 0;
    if (o && o->rx_real && o->rx_last.anim_n && o->rx_last.anim_n < NPM_NAME) memcpy(out, o->rx_last.anim, o->rx_last.anim_n), out[o->rx_last.anim_n] = 0;
}

int npm_boss_follows(const char *owner, int intro) {
    if (!owner || !owner[0]) return intro != 0;
    return !npm_wait_anim(owner) && !npm_event_anim(owner);
}

int npm_boss_movie_due(const char *owner, int intro, int ready, int in_room) { return in_room && !intro && !ready && npm_event_anim(owner); }

int npm_own_anim(NpmSync *s, uint64_t key, const char *anim, int64_t now) {
    const int i = npm_find(s, key);
    if (i < 0) return 0;
    NpmObj *o = &s->o[i];
    const int boss = o->boss != NPB_NONE;
    char was[NPM_NAME];
    snprintf(was, sizeof was, "%s", o->own_anim);
    snprintf(o->own_anim, sizeof o->own_anim, "%s", anim ? anim : "");
    if (boss && o->role == NPM_COPY && !o->dead_at && npm_event_anim(anim)) {
        /* (its own intro here while its owner's boss still waits for its fight: our game woke it (12-11 lab: the owner's Link
           elsewhere, the other player looked up at Gohma, and no fight began in either game). Said to its owner as a stun, which
           the server's rules hand a boss over by; our intro shown meanwhile, its owner's waiting pose not put over it) */
        char theirs[NPM_NAME] = "";
        if (o->rx_real && o->rx_last.anim_n && o->rx_last.anim_n < NPM_NAME) memcpy(theirs, o->rx_last.anim, o->rx_last.anim_n), theirs[o->rx_last.anim_n] = 0;
        if (npm_wait_anim(theirs)) {
            if (!npm_event_anim(was)) {
                o->fight_until = now + NPM_FIGHT_NS;
                if (!o->stun_at || now - o->stun_at >= NPM_STUN_NS) o->stun_due = 1;
                note(s, "%s %016llx began its own fight here (%s) while its owner's waits (%s): asked for", o->name, hex(o->key),
                     o->own_anim, theirs);
            }
            o->own_stun = 0;
            return 1;
        }
    }
    if (o->role != NPM_COPY || o->dead_at || !npm_stun_anim(anim, boss)) {
        o->own_stun = 0;
        return 0;
    }
    if (!o->own_stun) {   /* (a stun begun now: ours only when its owner's enemy is in none, and it was in none a frame before) */
        char theirs[NPM_NAME] = "";
        if (o->rx_real && o->rx_last.anim_n && o->rx_last.anim_n < NPM_NAME) memcpy(theirs, o->rx_last.anim, o->rx_last.anim_n), theirs[o->rx_last.anim_n] = 0;
        if (npm_stun_anim(was, boss) || npm_stun_anim(theirs, boss)) return 0;
        o->own_stun = 1, o->own_stun_at = now ? now : 1, o->fight_until = now + NPM_FIGHT_NS;
        if (!o->stun_at || now - o->stun_at >= NPM_STUN_NS) o->stun_due = 1;
    }
    return boss && now - o->own_stun_at <= NPM_STUN_SHOW_NS;   /* (a boss's shown a moment; a plain enemy's owner's animation at once) */
}