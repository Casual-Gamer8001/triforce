/* (Triforce, the radial menus) Ocarina of Time 1.1.1's game data and Link's actor read straight from guest memory, on the
   renderer's side (gpu/vk/radial_menu.cpp) and the host's (host/radial_menu_game.c, host/oot_game.c and the gameplay features,
   VR's side, host/vr_game.c: oot_data_host_mem). Reads only: what the game is changed by
   goes through its own setters, on the host's side. C and C++, header-only: each side passes the memory it may read
   (OotDataMem).

   A read lands only in the two ranges of the guest window that are always readable: the game's heap (HOS_HEAP_BASE and its
   size, committed as it is touched: host/hos_mem.c) and the program image (hos_image_base .. hos_image_end); anywhere else,
   or a range that runs past them, answers 0. host/oot_sprint.c readable() reads Link's pointers the same way, and not with
   VirtualQuery, which took about 1 ms a call in this address space (gpu/vk/vk_memory.cpp, oot_sprint.c: 350 ms a frame with
   a dozen calls an update). The contributed version (v0.6.0) asked VirtualQuery for each new region a read fell in.

   The game data's manager is **[main+0x4c7e180] (OOT_GAMEDATA_SLOT in host/hos_main.c): a section of 0x60 bytes for each
   kind (the kind's number times 0x60: +0x10 the entries' count, +0x18 the entries, +0x20 the {hash, index} table probed
   from hash % size, +0x2c its size). Kinds: 0 bool (0x18 bytes, its bit at +0x16), 2 int (0x28, at +0x1c), 6 enum (0x38,
   the value's name's hash at +0x1c), 16 a 64-character text (0x108, its pointer at +0x68), 32 a struct (0x20). The game's
   own setters read the same sections (f_806a2b20 bool: +0x20/+0x2c; f_80400980 enum: +0x260/+0x26c; f_80464840 a struct's
   text member: +0x620/+0x62c). A name is known to the game by its MurmurHash3 alone (oot_name_hash). (The contribution found
   Link through main+0x4e371d0, a slot the game's code loads at one place only, f_80eb7240, as something else: whether Link
   plays is the host's, when his update last ran, hos_main.c hos_oot_player_seen_ns.) */
#ifndef OOT_GAME_DATA_H
#define OOT_GAME_DATA_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "oot_debug_link.h"   /* (oot_name_hash) */

#ifdef __cplusplus
extern "C" {
#endif

#define OOT_DATA_MAIN 0x80020000ULL   /* main's place in the image (Eden's layout): main+X is OOT_DATA_MAIN + X */

/* the guest window's base and the ranges a read may touch ([lo, hi) each; an empty one is 0, 0) */
typedef struct OotDataMem {
    const uint8_t *base;
    uint64_t heap_lo, heap_hi, image_lo, image_hi;
    /* (the host's side: any other range the runtime has handed the game, its address regions (the game's loaded resources: a
       screen's or a page's name), asked of host/hos_mem.c hos_mem_region; NULL on the renderer's side, which reads the game
       data alone) */
    int (*also)(uint64_t a, uint64_t n);
} OotDataMem;

static inline int oot_data_inside(uint64_t a, size_t n, uint64_t lo, uint64_t hi) {
    return a >= lo && a < hi && (uint64_t)n <= hi - a;
}
static inline int oot_data_rd(const OotDataMem *m, uint64_t a, void *out, size_t n) {
    if (!m || !m->base || !a || !n) return 0;
    if (!oot_data_inside(a, n, m->heap_lo, m->heap_hi) && !oot_data_inside(a, n, m->image_lo, m->image_hi) && !(m->also && m->also(a, n)))
        return 0;
    memcpy(out, m->base + a, n);
    return 1;
}
static inline uint64_t oot_data_ptr(const OotDataMem *m, uint64_t a) {
    uint64_t p = 0;
    return oot_data_rd(m, a, &p, 8) ? p : 0;
}

static inline uint32_t oot_data_hash(const char *name) { return oot_name_hash(name, strlen(name)); }

static inline uint64_t oot_data_gdm(const OotDataMem *m) {
    const uint64_t slot = oot_data_ptr(m, OOT_DATA_MAIN + 0x4c7e180);
    return slot ? oot_data_ptr(m, slot) : 0;
}

/* the entry of kind's name hash, 0 when the game has none */
static inline uint64_t oot_data_entry(const OotDataMem *m, int kind, uint32_t stride, uint32_t hash) {
    const uint64_t g = oot_data_gdm(m), sec = g + (uint64_t)kind * 0x60;
    const uint64_t table = g ? oot_data_ptr(m, sec + 0x20) : 0, entries = g ? oot_data_ptr(m, sec + 0x18) : 0;
    uint32_t count = 0, size = 0;
    if (!hash || !table || !entries || !oot_data_rd(m, sec + 0x10, &count, 4) || !oot_data_rd(m, sec + 0x2c, &size, 4) || !size ||
        size > (1u << 22))
        return 0;
    for (uint32_t i = hash % size, n = 0; n < size; i = i + 1 < size ? i + 1 : 0, n++) {
        uint32_t pr[2];
        if (!oot_data_rd(m, table + (uint64_t)i * 8, pr, 8) || !pr[0]) return 0;
        if (pr[0] == hash) return pr[1] < count ? entries + (uint64_t)pr[1] * stride : 0;
    }
    return 0;
}

static inline int oot_data_flag_hash(const OotDataMem *m, uint32_t hash, int *on) {
    const uint64_t e = oot_data_entry(m, 0, 0x18, hash);
    uint8_t b;
    if (!e || !oot_data_rd(m, e + 0x16, &b, 1)) return 0;
    *on = b & 1;
    return 1;
}
static inline int oot_data_flag(const OotDataMem *m, const char *name, int *on) {
    return oot_data_flag_hash(m, oot_data_hash(name), on);
}
static inline int oot_data_int(const OotDataMem *m, const char *name, int32_t *v) {
    const uint64_t e = oot_data_entry(m, 2, 0x28, oot_data_hash(name));
    return e && oot_data_rd(m, e + 0x1c, v, 4);
}
static inline int oot_data_enum(const OotDataMem *m, const char *name, uint32_t *value_hash) {
    const uint64_t e = oot_data_entry(m, 6, 0x38, oot_data_hash(name));
    return e && oot_data_rd(m, e + 0x1c, value_hash, 4);
}
static inline int oot_data_text(const OotDataMem *m, const char *name, char out[64]) {
    const uint64_t e = oot_data_entry(m, 16, 0x108, oot_data_hash(name)), text = e ? oot_data_ptr(m, e + 0x68) : 0;
    out[0] = 0;
    if (!text || !oot_data_rd(m, text, out, 63)) return 0;
    out[63] = 0;
    return 1;
}

/* the game paused by its own menus (its three pause steps' flags) */
static inline int oot_data_paused(const OotDataMem *m) {
    static const char *const names[3] = {"Sequence_IsPause", "Sequence_IsPreGamePause", "Sequence_IsPostGamePause"};
    for (int i = 0; i < 3; i++) {
        int on = 0;
        if (oot_data_flag(m, names[i], &on) && on) return 1;
    }
    return 0;
}

/* an event plays (a cutscene, a conversation): the event manager's singleton (main+0x4c7e090, OOT_EVENTMGR_SLOT in
   host/hos_main.c) holds the manager, whose +104 is the event running, 0 when none (hos_main.c reads the same) */
static inline int oot_data_event(const OotDataMem *m) {
    const uint64_t singleton = oot_data_ptr(m, OOT_DATA_MAIN + 0x4c7e090), events = singleton ? oot_data_ptr(m, singleton) : 0;
    return events && oot_data_ptr(m, events + 104) != 0;
}

/* Link's actor, 0 while there is none: [[main+0x4e371d0]+0x480], taken only when it is named "Player" */
static inline uint64_t oot_data_player(const OotDataMem *m) {
    const uint64_t manager = oot_data_ptr(m, OOT_DATA_MAIN + 0x4e371d0), actor = manager ? oot_data_ptr(m, manager + 0x480) : 0;
    const uint64_t np = actor ? oot_data_ptr(m, actor + 0x20) : 0;
    char name[7];
    return np && oot_data_rd(m, np, name, 7) && !memcmp(name, "Player", 7) ? actor : 0;
}

#ifdef HOS_HEAP_BASE
int hos_mem_region(uint64_t addr, uint64_t size);   /* (host/hos_mem.c: 0 none, else the class of memory it is wholly in) */
static inline int oot_data_host_also(uint64_t a, uint64_t n) { return hos_mem_region(a, n) != 0; }
/* the host's side (host/hos.h first): the guest memory the reads may touch, the heap (committed as it is touched) and the
   image, and any address region the game holds */
static inline OotDataMem oot_data_host_mem(void) {
    OotDataMem m;
    m.base = (const uint8_t *)GP(0);
    m.heap_lo = HOS_HEAP_BASE, m.heap_hi = HOS_HEAP_BASE + __atomic_load_n(&hos_heap_size, __ATOMIC_RELAXED);
    m.image_lo = hos_image_base, m.image_hi = hos_image_end;
    m.also = oot_data_host_also;
    return m;
}
#endif

#ifdef __cplusplus
}
#endif
#endif
