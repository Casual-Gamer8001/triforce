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

   Ported from Squadala's co-op mod (github.com/daurosk/oot-remake-multiplayer, lichii/hook/coop_hold.h HostTable, nearly as
   it is; coop_actor_events.h's Ring; hookshot/patches/0001-coop-bridge.patch and 0007-coop-actor-events.patch;
   GPL-3.0-or-later). */
#include <stddef.h>
#include <stdint.h>

#define HOLD_MOST 64
#define HOLD_BEATS 4u      /* (frame heads a published table holds: the head fires twice in some frames) */
#define DELETE_RING 4096u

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
