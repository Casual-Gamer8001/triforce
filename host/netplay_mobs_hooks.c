/* SPDX-License-Identifier: GPL-3.0-or-later
   ((Triforce) NetPlay, the enemies' hooks) The host side of nx2/oot_enemies.py's two hooks in the game's C, called from any
   of the game's threads, so lock-free and with no logging per call.

   - H, the brain hold (after main+0x369dfc, 0x80389dfc): main+0x369df8 is `blr x8`, the call whose answer (w0) gives a BSA
     component (x21) its calc bits for the frame; hos_netplay_mobs_hold may change them. A copy's BSA component ([[actor +
     0x270] + 0xb0]) held gets the brain skip bit (bit 0, what QueryBsaIsBrainSkip reads: (bits & and) | or), so its own brain
     does not move it while its owner's samples do. The table is published by host/netplay_mobs.c once a frame on the
     game's thread and read here under a sequence lock (Squadala's coop_hold.h HostTable: one writer, a reader that meets a
     write leaves the bits as they are for that one call). The frame's head beats once a frame (hos_netplay_mobs_beat,
     host/netplay_puppet.c): a table not published in the last HOLD_BEATS beats holds nothing (a load, a stall: its
     components' memory may be another actor's by then).
   - D, the delete request (after main+0xa65d0, 0x800c65d0, reached once for an actor when its delete is accepted: x19 the
     actor, x20 the reason): kept in a ring (many writers, the game's thread reads it: hos_netplay_mobs_deletes), so the walk
     tells an enemy its game deleted (gone) from one only off the list a moment (away). Only while sharing is on.
   - S, P and R, the Life component's step (main+0x49d8c0; x19 the Life, its life the hook's C reads and gives), for a boss's
     copy (host/netplay_mobs.c publishes the Life components of the bosses' and their parts' copies once a frame, each held
     or let die: hos_netplay_mobs_life_set, a table of slots each its component's while the component is listed, read here
     with no lock):
     - S (after main+0x49dcb0, the frame's damage sum): a held copy never dies of its own hits: a sum of its life or more is cut
       to leave it 1 (Squadala's HeldLifeStep), and what was cut is kept for the game's thread (hos_netplay_mobs_life_cut:
       our hit, sent to its owner, whose game judges it). A copy let die (its owner's died) dies in its next step: its sum
       made its life at least, whatever the game took (the owner's death given through the game's own step, its drop and
       counters with it, even when the replayed hit is refused);
     - P (after main+0x49dcbc): that death goes past the copy's own life stops (Squadala's PassStops: its stops are its own
       game's state of a fight its owner runs; Gohma's copy kept a stop at 1 for good);
     - R (after main+0x49ed0c, life at 0 asking the revive check): no revive for a copy let die, and none for a later step
       of that death while it reads 0 (Squadala's KeptDeaths: the check is asked at every step ending at 0, and Gohma's
       answers 1 outside her stun); a step that reads it alive again, or a new map, forgets it.
     A table not published in the last HOLD_BEATS frame heads holds and lets die nothing (a load: the components' memory
     may be another actor's by then).

   Ported from Squadala's co-op mod (github.com/daurosk/oot-remake-multiplayer, lichii/hook/coop_hold.h HostTable, nearly as
   it is; coop_actor_events.h's Ring, PassStops, KeptDeaths and SkipRevive; coop_boss_native.cpp HeldLifeStep;
   hookshot/patches/0001-coop-bridge.patch and 0007-coop-actor-events.patch; GPL-3.0-or-later). */
#include <stddef.h>
#include <stdint.h>

#define HOLD_MOST 64
#define HOLD_BEATS 4u      /* (frame heads a published table holds: the head fires twice in some frames) */
#define DELETE_RING 4096u
#define LIFE_MOST 64       /* (copies' Life components held or let die at most) */
#define KEPT_MOST 16       /* (deaths kept past their revive: the newest) */
#define LIFE_FREED 1ULL    /* (a slot whose component was let go: no component, and not the end of a search) */

static uint32_t hold_seq, hold_count, hold_and = 0xffffffffu, hold_or, hold_at;
static uint64_t hold_list[HOLD_MOST];
static uint32_t beat;
static uint32_t held_calls;   /* (calls whose bits the hold changed: the probe's count) */
static uint32_t held_seen;    /* (calls for a held component, changed or not: the hook reaches the copies) */
static uint32_t hold_any;     /* (every call: the hook runs at all) */
static uint64_t hold_last[8]; /* (components it was called for lately, one in 64 calls: told from ours by the probe) */

/* the game's thread: the held components and what their bits become ((bits & and_mask) | or_mask); none, the table emptied */
void hos_netplay_mobs_hold_set(const uint64_t *components, size_t n, uint32_t and_mask, uint32_t or_mask) {
    const uint32_t s = __atomic_load_n(&hold_seq, __ATOMIC_RELAXED);
    __atomic_store_n(&hold_seq, s + 1, __ATOMIC_RELAXED);   /* (odd: a write is going on) */
    __atomic_thread_fence(__ATOMIC_RELEASE);
    uint32_t count = 0;
    for (size_t i = 0; i < n && count < HOLD_MOST; i++)
        if (components[i]) __atomic_store_n(&hold_list[count++], components[i], __ATOMIC_RELAXED);
    __atomic_store_n(&hold_count, count, __ATOMIC_RELAXED);
    __atomic_store_n(&hold_and, and_mask, __ATOMIC_RELAXED);
    __atomic_store_n(&hold_or, or_mask, __ATOMIC_RELAXED);
    __atomic_store_n(&hold_at, __atomic_load_n(&beat, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_store_n(&hold_seq, s + 2, __ATOMIC_RELEASE);
}

/* the frame's head, once a frame (host/netplay_puppet.c hos_netplay_frame, before anything else) */
void hos_netplay_mobs_beat(void) { __atomic_fetch_add(&beat, 1, __ATOMIC_RELAXED); }
/* the frame heads so far (host/netplay_boss_verbs.c: a table not published lately is let go, as the hold's) */
uint32_t hos_netplay_mobs_beats(void) { return __atomic_load_n(&beat, __ATOMIC_RELAXED); }

/* hook H, any thread: a BSA component's calc bits for this frame, changed when it is held */
uint32_t hos_netplay_mobs_hold(uint64_t component, uint32_t bits) {
    const uint32_t k = __atomic_fetch_add(&hold_any, 1, __ATOMIC_RELAXED);
    if (!(k & 63)) __atomic_store_n(&hold_last[(k >> 6) & 7], component, __ATOMIC_RELAXED);
    if (!component || !__atomic_load_n(&hold_count, __ATOMIC_RELAXED)) return bits;   /* (nothing held: at once) */
    const uint32_t s = __atomic_load_n(&hold_seq, __ATOMIC_ACQUIRE);
    if (s & 1) return bits;
    const uint32_t count = __atomic_load_n(&hold_count, __ATOMIC_RELAXED);
    int held = 0;
    for (uint32_t i = 0; i < count && i < HOLD_MOST && !held; i++) held = __atomic_load_n(&hold_list[i], __ATOMIC_RELAXED) == component;
    const uint32_t a = __atomic_load_n(&hold_and, __ATOMIC_RELAXED), o = __atomic_load_n(&hold_or, __ATOMIC_RELAXED);
    const uint32_t at = __atomic_load_n(&hold_at, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (!held || __atomic_load_n(&hold_seq, __ATOMIC_RELAXED) != s) return bits;
    if (__atomic_load_n(&beat, __ATOMIC_RELAXED) - at > HOLD_BEATS) return bits;   /* (not published lately: let go) */
    __atomic_fetch_add(&held_seen, 1, __ATOMIC_RELAXED);
    const uint32_t now = (bits & a) | o;
    if (now != bits) __atomic_fetch_add(&held_calls, 1, __ATOMIC_RELAXED);
    return now;
}

/* the probe's: calls whose bits the hold changed, since the start */
uint32_t hos_netplay_mobs_held_calls(void) { return __atomic_load_n(&held_calls, __ATOMIC_RELAXED); }
/* the probe's: calls for a held component, changed or not, since the start */
uint32_t hos_netplay_mobs_held_seen(void) { return __atomic_load_n(&held_seen, __ATOMIC_RELAXED); }
/* the probe's: every call since the start, and the components of a few lately (into last, at most cap) */
uint32_t hos_netplay_mobs_hold_any(uint64_t *last, size_t cap) {
    for (size_t i = 0; i < cap && i < 8; i++) last[i] = __atomic_load_n(&hold_last[i], __ATOMIC_RELAXED);
    return __atomic_load_n(&hold_any, __ATOMIC_RELAXED);
}

static struct {
    uint64_t actor;
    uint32_t seq;   /* (its write's number + 1: 0 none yet) */
} deleted[DELETE_RING];
static uint32_t deleted_w, deleted_r, deletes_on;

/* the game's thread: delete requests kept from now on (1) or not (0) */
void hos_netplay_mobs_watch(int on) { __atomic_store_n(&deletes_on, on ? 1u : 0u, __ATOMIC_RELAXED); }

/* hook D, any thread: the game accepted a request to delete this actor (reason: the request's) */
void hos_netplay_mobs_delete(uint64_t actor, uint64_t reason) {
    (void)reason;
    if (!actor || !__atomic_load_n(&deletes_on, __ATOMIC_RELAXED)) return;
    const uint32_t i = __atomic_fetch_add(&deleted_w, 1, __ATOMIC_RELAXED);
    __atomic_store_n(&deleted[i % DELETE_RING].actor, actor, __ATOMIC_RELAXED);
    __atomic_store_n(&deleted[i % DELETE_RING].seq, i + 1, __ATOMIC_RELEASE);
}

/* the game's thread: the actors whose delete was asked since the last take (at most cap; how many). One whose writer has not
   finished waits for the next take; more than the ring holds between two takes, the oldest are lost */
size_t hos_netplay_mobs_deletes(uint64_t *out, size_t cap) {
    const uint32_t w = __atomic_load_n(&deleted_w, __ATOMIC_ACQUIRE);
    uint32_t r = deleted_r;
    if (w - r > DELETE_RING) r = w - DELETE_RING;
    size_t n = 0;
    while (r != w && n < cap) {
        const uint32_t seq = __atomic_load_n(&deleted[r % DELETE_RING].seq, __ATOMIC_ACQUIRE);
        if (seq != r + 1) {
            if ((int32_t)(seq - (r + 1)) > 0) {   /* (written over by a later lap: lost) */
                r++;
                continue;
            }
            break;   /* (its writer not done yet) */
        }
        const uint64_t actor = __atomic_load_n(&deleted[r % DELETE_RING].actor, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&deleted[r % DELETE_RING].seq, __ATOMIC_RELAXED) == seq) out[n++] = actor;
        r++;
    }
    deleted_r = r;
    return n;
}

/* ---- S, P and R: the copies' Life components (a boss's and its parts') ---- */

/* (a slot: its component | 2 when let die; 0 never used, LIFE_FREED let go; what S cut off its sums since the last take) */
static uint64_t life_key[LIFE_MOST];
static int32_t life_cut[LIFE_MOST];
static uint32_t life_at;   /* (the frame head's beat it was published at) */
static uint32_t life_steps, life_held, life_killed, life_finished, stops_passed, revives_skipped, revives_kept;
static uint64_t kept[KEPT_MOST];
static uint32_t kept_next, kept_any;

static int life_used(uint64_t k) { return k != 0 && k != LIFE_FREED; }

/* the game's thread: the copies' Life components now (n of them; die[i] 1 for one whose owner's died, its death given). A slot
   is its component's while it is listed; one no longer listed is let go (what S cut of it since the last take lost) */
void hos_netplay_mobs_life_set(const uint64_t *lives, const uint8_t *die, size_t n) {
    for (int i = 0; i < LIFE_MOST; i++) {
        const uint64_t k = __atomic_load_n(&life_key[i], __ATOMIC_RELAXED);
        if (!life_used(k)) continue;
        int listed = 0;
        for (size_t j = 0; j < n && !listed; j++) listed = lives[j] == (k & ~7ULL);
        if (!listed) {   /* (the key first: no reader finds the slot while it is emptied) */
            __atomic_store_n(&life_key[i], LIFE_FREED, __ATOMIC_RELEASE);
            __atomic_store_n(&life_cut[i], 0, __ATOMIC_RELAXED);
        }
    }
    for (size_t j = 0; j < n; j++) {
        const uint64_t c = lives[j];
        if (!c || (c & 7)) continue;   /* (none, or not a component's place: never held) */
        const uint64_t want = c | (die && die[j] ? 2ULL : 0);
        int at = -1, room = -1;
        for (int i = 0; i < LIFE_MOST && at < 0; i++) {
            const uint64_t k = __atomic_load_n(&life_key[i], __ATOMIC_RELAXED);
            if (life_used(k) && (k & ~7ULL) == c) at = i;
            else if (!life_used(k) && room < 0) room = i;
        }
        if (at >= 0) {
            if (__atomic_load_n(&life_key[at], __ATOMIC_RELAXED) != want) __atomic_store_n(&life_key[at], want, __ATOMIC_RELEASE);
        } else if (room >= 0) {   /* (its cut emptied before the key names it) */
            __atomic_store_n(&life_cut[room], 0, __ATOMIC_RELAXED);
            __atomic_store_n(&life_key[room], want, __ATOMIC_RELEASE);
        }
    }
    __atomic_store_n(&life_at, __atomic_load_n(&beat, __ATOMIC_RELAXED), __ATOMIC_RELEASE);
}

/* (that Life component's slot as published lately, -1 none; *die: let die) */
static int life_find(uint64_t life, int *die) {
    *die = 0;
    if (!life || (life & 7)) return -1;
    if (__atomic_load_n(&beat, __ATOMIC_RELAXED) - __atomic_load_n(&life_at, __ATOMIC_ACQUIRE) > HOLD_BEATS) return -1;   /* (not lately) */
    for (int i = 0; i < LIFE_MOST; i++) {
        const uint64_t k = __atomic_load_n(&life_key[i], __ATOMIC_ACQUIRE);
        if (life_used(k) && (k & ~7ULL) == life) {
            *die = (k & 2ULL) != 0;
            return i;
        }
    }
    return -1;
}

static int kept_has(uint64_t life) {
    for (int i = 0; i < KEPT_MOST; i++)
        if (__atomic_load_n(&kept[i], __ATOMIC_ACQUIRE) == life) return 1;
    return 0;
}

/* ---- the lobby's scaling (NP_EV_LOBBY_PLAY, Amber's 12-11 rows): the Life components it applies to, as published once a frame
   by host/netplay_mobs.c: an enemy our game runs (its damage sum divided by its multiplier, a percent over 100, the rest carried
   to its next hit in hundredths: Squadala's coop_difficulty.cpp, its life scaled through the damage it takes, nothing written into
   it) or our Link (his multiplied, the rest carried the same). A component no longer listed is let go with its carry; a table not
   published lately scales nothing ---- */
#define SCALE_MOST 96
#define SCALE_PCT_MOST 4000   /* (a multiplier past 40x taken as a mistake: not scaled) */
#define SCALE_PCT_LEAST 5     /* (and one under 5%) */
static uint64_t scale_key[SCALE_MOST];      /* (its component | 1 when multiplied; 0 none) */
static uint32_t scale_pct[SCALE_MOST];      /* (its multiplier: a percent, not 100) */
static int32_t scale_carry[SCALE_MOST];
static uint32_t scale_at, scale_n, scale_steps, scale_cut, scale_raised;

/* the game's thread: the components scaled now (n of them; each one's percent, 5 to 4000 but 100 (under 100: an enemy's damage raised,
   our Link's cut); mul 1: multiplied, 0: divided) */
void hos_netplay_mobs_scale_set(const uint64_t *lives, const uint32_t *pct, const uint8_t *mul, size_t n) {
    uint32_t count = 0;
    for (size_t j = 0; j < n && count < SCALE_MOST; j++) {
        if (!lives[j] || (lives[j] & 7) || (pct[j] == 100 && !mul[j]) || pct[j] < SCALE_PCT_LEAST || pct[j] > SCALE_PCT_MOST) continue;   /* (our Link at 100% kept: a named attacker's own) */
        const uint64_t want = lives[j] | (mul[j] ? 1ULL : 0);
        if (__atomic_load_n(&scale_key[count], __ATOMIC_RELAXED) != want) {   /* (another's slot now: its carry starts at 0) */
            __atomic_store_n(&scale_key[count], 0, __ATOMIC_RELEASE);
            __atomic_store_n(&scale_carry[count], 0, __ATOMIC_RELAXED);
            __atomic_store_n(&scale_pct[count], pct[j], __ATOMIC_RELAXED);
            __atomic_store_n(&scale_key[count], want, __ATOMIC_RELEASE);
        } else __atomic_store_n(&scale_pct[count], pct[j], __ATOMIC_RELAXED);
        count++;
    }
    for (uint32_t i = count; i < SCALE_MOST; i++)
        if (__atomic_load_n(&scale_key[i], __ATOMIC_RELAXED)) __atomic_store_n(&scale_key[i], 0, __ATOMIC_RELEASE);
    __atomic_store_n(&scale_n, count, __ATOMIC_RELAXED);
    __atomic_store_n(&scale_at, __atomic_load_n(&beat, __ATOMIC_RELAXED), __ATOMIC_RELEASE);
}

/* (this frame's damage sum as the scaling has it: an enemy of ours divided, its remainder carried; our Link multiplied) */
static int32_t scale_step(uint64_t life, int32_t sum) {
    if (sum <= 0 || !life || (life & 7) || !__atomic_load_n(&scale_n, __ATOMIC_RELAXED)) return sum;
    if (__atomic_load_n(&beat, __ATOMIC_RELAXED) - __atomic_load_n(&scale_at, __ATOMIC_ACQUIRE) > HOLD_BEATS) return sum;   /* (not lately) */
    for (int i = 0; i < SCALE_MOST; i++) {
        const uint64_t k = __atomic_load_n(&scale_key[i], __ATOMIC_ACQUIRE);
        if (!k || (k & ~7ULL) != life) continue;
        int64_t p = (int64_t)__atomic_load_n(&scale_pct[i], __ATOMIC_RELAXED);
        if (k & 1ULL) {   /* ((Triforce) our Link: the named enemy that hit him, its own DMG (host/netplay_mobs.c) */
            uint32_t hos_netplay_attacker_pct(uint64_t life, uint32_t pct);
            p = (int64_t)hos_netplay_attacker_pct(life, (uint32_t)p);
        }
        if (p == 100 || p < SCALE_PCT_LEAST) return sum;
        __atomic_fetch_add(&scale_steps, 1, __ATOMIC_RELAXED);
        const int64_t carry = __atomic_load_n(&scale_carry[i], __ATOMIC_RELAXED);
        if (k & 1ULL) {   /* (our Link: more, the hundredths kept) */
            const int64_t total = (int64_t)sum * p + carry;
            __atomic_store_n(&scale_carry[i], (int32_t)(total % 100), __ATOMIC_RELAXED);
            __atomic_fetch_add(&scale_raised, 1, __ATOMIC_RELAXED);
            return total / 100 > INT32_MAX ? INT32_MAX : (int32_t)(total / 100);
        }
        const int64_t total = (int64_t)sum * 100 + carry;   /* (an enemy of ours: less, the rest kept in hundredths) */
        __atomic_store_n(&scale_carry[i], (int32_t)(total % p), __ATOMIC_RELAXED);
        __atomic_fetch_add(&scale_cut, 1, __ATOMIC_RELAXED);
        return (int32_t)(total / p);
    }
    return sum;
}

/* the probe's: steps scaled, of them divided (an enemy's) and multiplied (our Link's), since the start */
void hos_netplay_mobs_scale_counts(uint32_t out[3]) {
    out[0] = __atomic_load_n(&scale_steps, __ATOMIC_RELAXED), out[1] = __atomic_load_n(&scale_cut, __ATOMIC_RELAXED);
    out[2] = __atomic_load_n(&scale_raised, __ATOMIC_RELAXED);
}
static void kept_add(uint64_t life) {   /* (the newest KEPT_MOST: a new one takes the oldest's slot) */
    if (kept_has(life)) return;
    __atomic_store_n(&kept[__atomic_fetch_add(&kept_next, 1, __ATOMIC_RELAXED) % KEPT_MOST], life, __ATOMIC_RELEASE);
    __atomic_store_n(&kept_any, 1u, __ATOMIC_RELEASE);
}

/* hook S, any thread: this frame's damage sum for that Life component (now: its life before the step), changed for a copy */
int32_t hos_netplay_mobs_life_step(uint64_t life, int32_t now, int32_t sum) {
    __atomic_fetch_add(&life_steps, 1, __ATOMIC_RELAXED);
    sum = scale_step(life, sum);   /* (the lobby's scaling first: an enemy we run takes less, our Link more) */
    if (now > 0 && __atomic_load_n(&kept_any, __ATOMIC_ACQUIRE))   /* (alive again: a death kept before is over) */
        for (int i = 0; i < KEPT_MOST; i++) {
            uint64_t was = life;
            __atomic_compare_exchange_n(&kept[i], &was, 0, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
        }
    int die;
    const int at = life_find(life, &die);
    if (at < 0 || now <= 0) return sum;
    if (die) {   /* (its owner's died: this step ends it, whatever the game took) */
        if (sum < now) {
            __atomic_fetch_add(&life_finished, 1, __ATOMIC_RELAXED);
            return now;
        }
        __atomic_fetch_add(&life_killed, 1, __ATOMIC_RELAXED);
        return sum;
    }
    if (sum >= now) {   /* (held: never dies of its own; what is cut is our hit, for its owner's game to judge) */
        __atomic_fetch_add(&life_cut[at], sum - (now - 1), __ATOMIC_RELAXED);
        __atomic_fetch_add(&life_held, 1, __ATOMIC_RELAXED);
        return now - 1;
    }
    return sum;
}

/* hook P, any thread: 1 when this step's sum (now: the life before it) takes a copy let die past its own life stops */
int hos_netplay_mobs_life_stops(uint64_t life, int32_t now, int32_t sum) {
    int die;
    if (life_find(life, &die) < 0 || !die || now <= 0 || sum < now) return 0;
    __atomic_fetch_add(&stops_passed, 1, __ATOMIC_RELAXED);
    return 1;
}

/* hook R, any thread: 1 when a death at 0 is not to be revived: a copy let die (kept from then on), or a death kept before */
int hos_netplay_mobs_life_revive(uint64_t life) {
    int die;
    if (life_find(life, &die) >= 0 && die) {
        kept_add(life);
        __atomic_fetch_add(&revives_skipped, 1, __ATOMIC_RELAXED);
        return 1;
    }
    if (life && __atomic_load_n(&kept_any, __ATOMIC_ACQUIRE) && kept_has(life)) {
        __atomic_fetch_add(&revives_kept, 1, __ATOMIC_RELAXED);
        return 1;
    }
    return 0;
}

/* the game's thread: what S cut off that Life component's sums since the last take (a held copy's hits: ours) */
int32_t hos_netplay_mobs_life_cut(uint64_t life) {
    for (int i = 0; life && i < LIFE_MOST; i++) {
        const uint64_t k = __atomic_load_n(&life_key[i], __ATOMIC_ACQUIRE);
        if (life_used(k) && (k & ~7ULL) == life) return __atomic_exchange_n(&life_cut[i], 0, __ATOMIC_ACQ_REL);
    }
    return 0;
}

/* the game's thread, a new map or join: no component of the one before held, let die or kept */
void hos_netplay_mobs_life_forget(void) {
    hos_netplay_mobs_life_set(NULL, NULL, 0);
    for (int i = 0; i < KEPT_MOST; i++) __atomic_store_n(&kept[i], 0, __ATOMIC_RELEASE);
    __atomic_store_n(&kept_any, 0u, __ATOMIC_RELEASE);
}

/* the probe's: the steps S saw, the copies held, killed and finished, the stops passed, the revives skipped and kept skipped */
void hos_netplay_mobs_life_counts(uint32_t out[7]) {
    out[0] = __atomic_load_n(&life_steps, __ATOMIC_RELAXED), out[1] = __atomic_load_n(&life_held, __ATOMIC_RELAXED);
    out[2] = __atomic_load_n(&life_killed, __ATOMIC_RELAXED), out[3] = __atomic_load_n(&life_finished, __ATOMIC_RELAXED);
    out[4] = __atomic_load_n(&stops_passed, __ATOMIC_RELAXED), out[5] = __atomic_load_n(&revives_skipped, __ATOMIC_RELAXED);
    out[6] = __atomic_load_n(&revives_kept, __ATOMIC_RELAXED);
}