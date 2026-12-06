/* (Triforce) World-space UI in made frames: the marker's logic, apart from the game's memory so a test can compile it.

   A speech bubble (BalloonMessage_00, and its nested PaBalloonMessage_00; hos_ui_world_layout) is drawn by the game with the HUD,
   but it belongs to the scene: in a made frame it has to move with the scene, not stay where the last real frame had it. host/hos_ui_tag.c sets a
   per-thread flag (hos_ui_tag_now) while the game draws such a pane (nx2/oot_patches.py wraps the picture drawer's draw f_81550720
   and the text drawer's draw f_8155cd80: slot 5 of two sibling classes, x0 the drawer; each class's own pack, slot 4, says which
   drawer is a bubble's: the picture pack main+0x15306f4 and the text pack f_8155cbe0, main+0x153cd44, nx2/oot_wide.py. [drawer+8] of
   a text drawer is the text box's object, not a pane). The NVN draw
   recorders (host/nvn_native.c) write a NOP_UI_TAG record before a draw when the flag differs from the last one written in that
   recording; the replay (gpu/vk/vk_replay.cpp) keeps it in NvnState, and gpu/vk/vk_draw.cpp draws a tagged draw a second time
   into the HUD-free picture, where the learned HUD layer then sees the bubble as scene.

   With nothing tagged, ever, in this session (hos_ui_tag_ever stays 0: frame generation off, RX_VK_FG_WORLD_HUD=0, or no bubble
   yet) the recorders write nothing: the stream is upstream's. */
#pragma once
#include <stdint.h>
#include <string.h>
#include "../gpu/render/rx_nvn.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef __cplusplus
extern _Thread_local int hos_ui_tag_now;   /* (the flag: this thread's draws are a world-space UI's) */
#endif
extern volatile int hos_ui_tag_ever;       /* (set once the flag has been 1; until then the recorders do nothing) */

/* the layouts whose panes are world-space (by the layout file's name): a speech bubble and its nested part. A nested part reports its
   own name, so each part is listed. Every other layout (Pointer_00, PaReplaceIcon_00, DemoNickname_00, the rest of the HUD) stays
   fixed HUD: they show no visible jitter in made frames, and tagging Pointer_00 left afterimages of the hookshot reticle */
static inline int hos_ui_world_layout(const char *name) {
    static const char *const world[] = {"BalloonMessage_00", "PaBalloonMessage_00"};
    if (!name) return 0;
    for (unsigned i = 0; i < sizeof world / sizeof *world; i++)
        if (!strcmp(name, world[i])) return 1;
    return 0;
}

/* the record's size: header and payload */
#define HOS_UI_TAG_BYTES ((uint32_t)(sizeof(nvn_op_hdr) + sizeof(nvn_p_ui_tag)))

/* a record is needed when the flag differs from the one last written (0 at the start of a recording) */
static inline int hos_ui_tag_changed(int last, int now) { return (last != 0) != (now != 0); }

/* the record written at dst (HOS_UI_TAG_BYTES room) */
static inline void hos_ui_tag_write(uint8_t *dst, int tag) {
    const nvn_op_hdr h = {NOP_UI_TAG, HOS_UI_TAG_BYTES};
    const nvn_p_ui_tag t = {tag ? 1u : 0u, 0};
    memcpy(dst, &h, sizeof h);
    memcpy(dst + sizeof h, &t, sizeof t);
}

/* the record, if the flag changed: written at dst, *last updated, its size returned; else nothing written, 0 */
static inline uint32_t hos_ui_tag_emit(uint8_t *dst, int *last, int now) {
    if (!hos_ui_tag_changed(*last, now)) return 0;
    hos_ui_tag_write(dst, now);
    *last = now ? 1 : 0;
    return HOS_UI_TAG_BYTES;
}

/* the record at p read: 1 and its tag, or 0 when p is another op */
static inline int hos_ui_tag_parse(const uint8_t *p, uint32_t *tag) {
    nvn_op_hdr h;
    nvn_p_ui_tag t;
    memcpy(&h, p, sizeof h);
    if (h.op != NOP_UI_TAG || h.size != HOS_UI_TAG_BYTES) return 0;
    memcpy(&t, p + sizeof h, sizeof t);
    *tag = t.tag;
    return 1;
}

/* a picture's three packed words (what its drawer keeps at +0x48) as they were when the pack saw them: a drawer destroyed and
   rebuilt at the same address for another picture does not match */
static inline int hos_ui_record_matches(const uint64_t saved[3], const uint64_t now[3]) {
    return memcmp(saved, now, 3 * sizeof(uint64_t)) == 0;
}

/* The bubbles' drawers, shared by every thread. A drawer is packed rarely (when its picture is set up) and drawn every frame, and the
   game packs and draws on different worker threads, so a note has to outlive its thread and the frame. The table is set-associative:
   128 buckets of 8 ways, the bucket a multiplicative hash of the whole drawer address (not its low bits, which a heap's drawers share).
   A text drawer is noted only when its line is laid out again, so its note must survive a whole bubble line while picture drawers
   re-note far more often: a note takes its own way if it has one, else an empty way, else evicts the way least recently used (a per-way
   stamp set by a note and by a successful lookup). Each way is a seqlock: the pack side (rare) takes the table's spin lock and bumps
   the way's sequence to odd, writes, bumps it to even; the draw side takes no lock. It reads a bucket's eight drawer words first
   (relaxed loads: a miss, which is nearly every picture draw in the game, ends there, with no store), and only on a hit reads the
   three words between two reads of the sequence, refusing an odd or a changed one (a pack in flight reads as a miss for that one
   draw: the next frame has the note), then stamps the way with one relaxed store. All fields are touched with atomic accesses, so
   there is no data race, only the retry the sequence tells. */
#define HOS_UI_BUCKET_BITS 7
#define HOS_UI_BUCKETS (1u << HOS_UI_BUCKET_BITS)
#define HOS_UI_WAYS 8
#define HOS_UI_SLOTS (HOS_UI_BUCKETS * HOS_UI_WAYS)
typedef struct { uint32_t seq; uint64_t drawer, words[3], stamp; } HosUiSlot;
typedef struct { int lock; uint64_t clock; HosUiSlot slot[HOS_UI_SLOTS]; } HosUiDrawers;

static inline unsigned hos_ui_bucket_of(uint64_t drawer) { return (unsigned)((drawer * 0x9E3779B97F4A7C15ull) >> (64 - HOS_UI_BUCKET_BITS)); }
static inline HosUiSlot *hos_ui_bucket(HosUiDrawers *t, uint64_t drawer) { return &t->slot[hos_ui_bucket_of(drawer) * HOS_UI_WAYS]; }
static inline uint64_t hos_ui_tick(HosUiDrawers *t) { return __atomic_add_fetch(&t->clock, 1, __ATOMIC_RELAXED); }

static inline void hos_ui_cpu_relax(void) {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    __asm__ __volatile__("yield");
#endif
}

/* (test and test-and-set: the waiting spins on a plain load, so the lock's line is not fought over) */
static inline void hos_ui_drawers_lock(HosUiDrawers *t) {
    while (__atomic_exchange_n(&t->lock, 1, __ATOMIC_ACQUIRE))
        while (__atomic_load_n(&t->lock, __ATOMIC_RELAXED)) hos_ui_cpu_relax();
}
static inline void hos_ui_drawers_unlock(HosUiDrawers *t) { __atomic_store_n(&t->lock, 0, __ATOMIC_RELEASE); }

/* drawer noted with its words (in its own way, else an empty one, else replacing the least recently used way of its bucket); 1 when
   that evicted another live drawer */
static inline int hos_ui_drawers_note(HosUiDrawers *t, uint64_t drawer, const uint64_t words[3]) {
    HosUiSlot *b = hos_ui_bucket(t, drawer);
    hos_ui_drawers_lock(t);
    HosUiSlot *s = NULL, *empty = NULL, *lru = b;
    for (int i = 0; i < HOS_UI_WAYS; i++) {
        const uint64_t d = b[i].drawer;
        if (d == drawer) { s = &b[i]; break; }
        if (!d) { if (!empty) empty = &b[i]; }
        else if (__atomic_load_n(&b[i].stamp, __ATOMIC_RELAXED) < __atomic_load_n(&lru->stamp, __ATOMIC_RELAXED)) lru = &b[i];
    }
    int evicted = 0;
    if (!s) { s = empty ? empty : lru; evicted = !empty; }
    const uint32_t q = s->seq;
    __atomic_store_n(&s->seq, q + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    __atomic_store_n(&s->drawer, drawer, __ATOMIC_RELAXED);
    for (int k = 0; k < 3; k++) __atomic_store_n(&s->words[k], words[k], __ATOMIC_RELAXED);
    __atomic_store_n(&s->stamp, hos_ui_tick(t), __ATOMIC_RELAXED);
    __atomic_store_n(&s->seq, q + 2, __ATOMIC_RELEASE);
    hos_ui_drawers_unlock(t);
    return evicted;
}

/* drawer forgotten, if it is in its bucket (a pane that is not a bubble's was packed into it); only its own way is cleared */
static inline void hos_ui_drawers_forget(HosUiDrawers *t, uint64_t drawer) {
    HosUiSlot *b = hos_ui_bucket(t, drawer);
    if (!drawer) return;
    hos_ui_drawers_lock(t);
    for (int i = 0; i < HOS_UI_WAYS; i++) {
        HosUiSlot *s = &b[i];
        if (s->drawer != drawer) continue;
        const uint32_t q = s->seq;
        __atomic_store_n(&s->seq, q + 1, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_RELEASE);
        __atomic_store_n(&s->drawer, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&s->seq, q + 2, __ATOMIC_RELEASE);
        break;
    }
    hos_ui_drawers_unlock(t);
}

/* 1 and the drawer's noted words in out, when the drawer is noted and the read was coherent; else 0 */
static inline int hos_ui_drawers_get(HosUiDrawers *t, uint64_t drawer, uint64_t out[3]) {
    if (!drawer) return 0;
    HosUiSlot *b = hos_ui_bucket(t, drawer);
    for (int i = 0; i < HOS_UI_WAYS; i++) {
        HosUiSlot *s = &b[i];
        if (__atomic_load_n(&s->drawer, __ATOMIC_RELAXED) != drawer) continue;
        const uint32_t q = __atomic_load_n(&s->seq, __ATOMIC_ACQUIRE);
        if (q & 1) return 0;
        const uint64_t d = __atomic_load_n(&s->drawer, __ATOMIC_RELAXED);
        for (int k = 0; k < 3; k++) out[k] = __atomic_load_n(&s->words[k], __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (d != drawer || __atomic_load_n(&s->seq, __ATOMIC_RELAXED) != q) return 0;
        __atomic_store_n(&s->stamp, hos_ui_tick(t), __ATOMIC_RELAXED);
        return 1;
    }
    return 0;
}

/* a counter that asks for a log line at its first hit and every 4096th: hos_ui_count_add counts and returns the value its own atomic
   add made, hos_ui_count_logs says whether that value is one to log, hos_ui_count_hit is both (1 when this hit is one) */
typedef struct { uint64_t n; } HosUiCount;
static inline uint64_t hos_ui_count_add(HosUiCount *c) { return __atomic_add_fetch(&c->n, 1, __ATOMIC_RELAXED); }
static inline int hos_ui_count_logs(uint64_t k) { return k == 1 || k % 4096 == 0; }
static inline int hos_ui_count_hit(HosUiCount *c) { return hos_ui_count_logs(hos_ui_count_add(c)); }

#ifdef __cplusplus
}
#endif
