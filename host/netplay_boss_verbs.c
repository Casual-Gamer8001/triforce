/* SPDX-License-Identifier: GPL-3.0-or-later
   ((Triforce) NetPlay, the bosses' verbs: step 2 of the boss plan) The host side of nx2/oot_patches.py's two head hooks, called
   from any of the game's threads, so lock-free and with no logging per call:
   - f_806933b0 (main+0x6733b0), a BSA component's "set brain verb": x0 the BSA ([[actor + 0x270] + 0x188]), w1 the verb, w2
     its force, x3 the asking node; its callers read no answer (the boss's phase: Gohma's land battle, ceiling battle...);
   - f_800e08f0 (main+0xc08f0), its "request action verb": x0 the BSA, x1 the request (0x60 bytes on the asker's stack: the
     verb at +0x4c, the asking node at +0x58, a plug at +0x38 when the byte at +0x40 is 1, the places' kind at +0x34), w2 1 when
     the verb changed; 0 for a request taken (the boss's move: walk, attack, chance time, spawn the larvae).
   host/netplay_mobs.c publishes once a frame the BSAs of the bosses in our map: ours (each call told, for their copies in the
   other games) and our copies (their own calls skipped once their owner's verbs come, as a taken one: the owner's are put in
   through the same two functions by host/netplay_mobs.c, its call let through here). A copy's own action verb with the
   Interrupt attribute (its reaction to a hit of ours: Gohma's stun when a seed of ours finds her eye) runs, and is told, so
   its own reaction plays out here as it would in its owner's game (the stun, then its DAMAGE of 0 hands it to us); a copy
   runs all its own in our own events (an event sets verbs too: Gohma's intro waited for hers for good otherwise).
   Squadala's native boss sync (github.com/daurosk/oot-remake-multiplayer, docs/dungeons-boss.md "Native boss sync",
   lichii/hook/coop_boss_native.*, hookshot/patches/0013-coop-boss-wraps.patch: the functions, their arguments, the request's
   words; GPL-3.0-or-later). The attributes: [bsa + 0x1a40 + verb * 0x10 + 8] (282 verbs; any other reads the first), bit 1
   Interrupt (coop_boss_native.h kAttributeInterrupt). A table not published in the last VERB_BEATS frame heads skips nothing. */
#include "hos.h"
#include "netplay_proto.h"
#include <string.h>

#define VERB_BOSSES 16
#define VERB_BEATS 4u
#define VERB_RING 512u
#define ASK_RING 256u
#define REQ_SIZE 0x60u
#define REQ_PLACES_KIND 0x34u
#define REQ_PLUG 0x38u
#define REQ_HAS_PLUG 0x40u
#define REQ_VERB 0x4cu
#define REQ_NODE 0x58u
#define BSA_ATTRIBUTES 0x1a40u
#define ACTION_VERBS 282u
#define ATTRIBUTE_INTERRUPT 2u

enum { VR_NONE = 0, VR_OURS = 1, VR_COPY = 2, VR_COPY_OWN = 3 };

uint32_t hos_netplay_mobs_beats(void);   /* host/netplay_mobs_hooks.c */

static uint32_t tab_seq, tab_n, tab_at;
static uint64_t tab_bsa[VERB_BOSSES];
static uint8_t tab_role[VERB_BOSSES];
static uint64_t putting;   /* (the BSA the game's thread puts its owner's change into now: let through, not told) */

static struct {
    uint64_t bsa;
    uint8_t what, arg;
    int32_t verb;
    uint8_t request[REQ_SIZE];
    uint32_t seq;   /* (its write's number + 1: 0 none yet) */
} ours[VERB_RING];
static uint32_t ours_w, ours_r;

static struct {
    uint64_t bsa, node, plug;
    int32_t verb;
    uint32_t kind;
    uint8_t has_plug, reaction;
    uint32_t seq;
} asks[ASK_RING];
static uint32_t asks_w, asks_r;

static uint32_t calls_any, calls_told, calls_skipped, calls_reacted, calls_put;

static int readable(uint64_t a, uint64_t n) { return a >= 0x10000 && hos_guest_range(a, n); }
static uint64_t rd64(uint64_t a) {
    uint64_t v = 0;
    if (readable(a, 8)) memcpy(&v, GP(a), 8);
    return v;
}
static uint32_t rd32(uint64_t a) {
    uint32_t v = 0;
    if (readable(a, 4)) memcpy(&v, GP(a), 4);
    return v;
}

/* the game's thread: the bosses' BSAs in our map now and what each is to us (VR_*; n of them) */
void hos_netplay_boss_verbs_set(const uint64_t *bsa, const uint8_t *role, size_t n) {
    const uint32_t s = __atomic_load_n(&tab_seq, __ATOMIC_RELAXED);
    __atomic_store_n(&tab_seq, s + 1, __ATOMIC_RELAXED);   /* (odd: a write is going on) */
    __atomic_thread_fence(__ATOMIC_RELEASE);
    uint32_t count = 0;
    for (size_t i = 0; i < n && count < VERB_BOSSES; i++)
        if (bsa[i] && role[i]) {
            __atomic_store_n(&tab_bsa[count], bsa[i], __ATOMIC_RELAXED);
            __atomic_store_n(&tab_role[count], role[i], __ATOMIC_RELAXED);
            count++;
        }
    __atomic_store_n(&tab_n, count, __ATOMIC_RELAXED);
    __atomic_store_n(&tab_at, hos_netplay_mobs_beats(), __ATOMIC_RELAXED);
    __atomic_store_n(&tab_seq, s + 2, __ATOMIC_RELEASE);
}

/* the game's thread: around its own call that puts an owner's change into a copy (bsa; 0 after it) */
void hos_netplay_boss_verbs_putting(uint64_t bsa) {
    __atomic_store_n(&putting, bsa, __ATOMIC_RELEASE);
    if (bsa) __atomic_fetch_add(&calls_put, 1, __ATOMIC_RELAXED);
}

static uint8_t role_of(uint64_t bsa) {
    if (!bsa || !__atomic_load_n(&tab_n, __ATOMIC_RELAXED)) return VR_NONE;
    const uint32_t s = __atomic_load_n(&tab_seq, __ATOMIC_ACQUIRE);
    if (s & 1) return VR_NONE;
    const uint32_t n = __atomic_load_n(&tab_n, __ATOMIC_RELAXED);
    uint8_t role = VR_NONE;
    for (uint32_t i = 0; i < n && i < VERB_BOSSES && !role; i++)
        if (__atomic_load_n(&tab_bsa[i], __ATOMIC_RELAXED) == bsa) role = __atomic_load_n(&tab_role[i], __ATOMIC_RELAXED);
    const uint32_t at = __atomic_load_n(&tab_at, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&tab_seq, __ATOMIC_RELAXED) != s) return VR_NONE;
    if (hos_netplay_mobs_beats() - at > VERB_BEATS) return VR_NONE;   /* (not published lately: let go) */
    return role;
}

/* the hooks, any thread (what: 0 a brain verb set, 1 an action verb asked): 1 when the call is skipped (the patch then gives
   x0 0, a taken request), 0 when it runs */
int hos_netplay_boss_verb(Ctx *c, int what) {
    const uint64_t bsa = c->x[0];
    __atomic_fetch_add(&calls_any, 1, __ATOMIC_RELAXED);
    if (!bsa || __atomic_load_n(&putting, __ATOMIC_ACQUIRE) == bsa) return 0;   /* (ours, put in now) */
    const uint8_t role = role_of(bsa);
    if (role == VR_NONE || role == VR_COPY_OWN) return 0;
    const uint64_t req = what ? c->x[1] : 0;
    if (what && !readable(req, REQ_SIZE)) return 0;
    const int32_t verb = what ? (int32_t)rd32(req + REQ_VERB) : (int32_t)(uint32_t)c->x[1];
    if (role == VR_OURS) {   /* (told, in order: the game's thread takes them each frame) */
        const uint32_t i = __atomic_fetch_add(&ours_w, 1, __ATOMIC_RELAXED);
        const uint32_t at = i % VERB_RING;
        __atomic_store_n(&ours[at].seq, 0, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_RELEASE);
        ours[at].bsa = bsa, ours[at].what = (uint8_t)what, ours[at].arg = (uint8_t)(c->x[2] & 1), ours[at].verb = verb;
        if (what) memcpy(ours[at].request, GP(req), REQ_SIZE);
        else memset(ours[at].request, 0, REQ_SIZE);
        __atomic_store_n(&ours[at].seq, i + 1, __ATOMIC_RELEASE);
        __atomic_fetch_add(&calls_told, 1, __ATOMIC_RELAXED);
        return 0;
    }
    /* (a copy's own: its asking node kept for the owner's ask of that verb; its reaction runs, the rest is skipped) */
    int reaction = 0;
    if (what) {
        const uint32_t v = (uint32_t)verb < ACTION_VERBS ? (uint32_t)verb : 0u;
        reaction = (rd64(bsa + BSA_ATTRIBUTES + (uint64_t)v * 0x10u + 8) & ATTRIBUTE_INTERRUPT) != 0;
        const uint32_t i = __atomic_fetch_add(&asks_w, 1, __ATOMIC_RELAXED);
        const uint32_t at = i % ASK_RING;
        __atomic_store_n(&asks[at].seq, 0, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_RELEASE);
        asks[at].bsa = bsa, asks[at].verb = verb, asks[at].node = rd64(req + REQ_NODE), asks[at].plug = rd64(req + REQ_PLUG);
        asks[at].has_plug = (uint8_t)(rd32(req + REQ_HAS_PLUG) & 0xff), asks[at].kind = rd32(req + REQ_PLACES_KIND);
        asks[at].reaction = (uint8_t)reaction;
        __atomic_store_n(&asks[at].seq, i + 1, __ATOMIC_RELEASE);
    }
    if (reaction) {
        __atomic_fetch_add(&calls_reacted, 1, __ATOMIC_RELAXED);
        return 0;
    }
    __atomic_fetch_add(&calls_skipped, 1, __ATOMIC_RELAXED);
    return 1;
}

/* the game's thread: our bosses' calls since the last take, in order (at most cap: their BSAs and verbs, the verbs' key, seq and
   epoch the caller's to fill; how many). One whose writer is not done waits for the next take; more than the ring holds between
   two takes, the oldest are lost (counted in *lost) */
size_t hos_netplay_boss_verbs_ours(uint64_t *bsa, NpBossVerb *out, size_t cap, uint32_t *lost) {
    const uint32_t w = __atomic_load_n(&ours_w, __ATOMIC_ACQUIRE);
    uint32_t r = ours_r;
    if (w - r > VERB_RING) *lost += w - r - VERB_RING, r = w - VERB_RING;
    size_t n = 0;
    while (r != w && n < cap) {
        const uint32_t at = r % VERB_RING, seq = __atomic_load_n(&ours[at].seq, __ATOMIC_ACQUIRE);
        if (seq != r + 1) {
            if ((int32_t)(seq - (r + 1)) > 0) {   /* (written over by a later lap: lost) */
                (*lost)++, r++;
                continue;
            }
            break;   /* (its writer not done yet) */
        }
        NpBossVerb v;
        memset(&v, 0, sizeof v);
        const uint64_t b = ours[at].bsa;
        v.what = ours[at].what, v.arg = ours[at].arg, v.verb = ours[at].verb;
        memcpy(v.request, ours[at].request, REQ_SIZE);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&ours[at].seq, __ATOMIC_RELAXED) == seq) bsa[n] = b, out[n++] = v;
        r++;
    }
    ours_r = r;
    return n;
}

/* the game's thread: our copies' own action verbs asked since the last take (each: its BSA, verb, asking node, plug, the places'
   kind, and 1 for a reaction let run; how many) */
size_t hos_netplay_boss_verbs_asks(uint64_t *bsa, int32_t *verb, uint64_t *node, uint64_t *plug, uint8_t *has_plug, uint32_t *kind,
                                   uint8_t *reaction, size_t cap) {
    const uint32_t w = __atomic_load_n(&asks_w, __ATOMIC_ACQUIRE);
    uint32_t r = asks_r;
    if (w - r > ASK_RING) r = w - ASK_RING;
    size_t n = 0;
    while (r != w && n < cap) {
        const uint32_t at = r % ASK_RING, seq = __atomic_load_n(&asks[at].seq, __ATOMIC_ACQUIRE);
        if (seq != r + 1) {
            if ((int32_t)(seq - (r + 1)) > 0) {
                r++;
                continue;
            }
            break;
        }
        bsa[n] = asks[at].bsa, verb[n] = asks[at].verb, node[n] = asks[at].node, plug[n] = asks[at].plug;
        has_plug[n] = asks[at].has_plug, kind[n] = asks[at].kind, reaction[n] = asks[at].reaction;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&asks[at].seq, __ATOMIC_RELAXED) == seq) n++;
        r++;
    }
    asks_r = r;
    return n;
}

/* the probe's: every call, ours told, copies' own skipped, their reactions let run, the owners' put in (since the start) */
void hos_netplay_boss_verbs_counts(uint32_t out[5]) {
    out[0] = __atomic_load_n(&calls_any, __ATOMIC_RELAXED), out[1] = __atomic_load_n(&calls_told, __ATOMIC_RELAXED);
    out[2] = __atomic_load_n(&calls_skipped, __ATOMIC_RELAXED), out[3] = __atomic_load_n(&calls_reacted, __ATOMIC_RELAXED);
    out[4] = __atomic_load_n(&calls_put, __ATOMIC_RELAXED);
}
